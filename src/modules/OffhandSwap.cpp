#include <format>
#include <atomic>
#include "modules/OffhandSwap.h"

#include <Windows.h>

#include <cstring>
#include <utility>
#include <vector>

#include "config/Config.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockWrite.h"
#include "game/GameData.h"
#include "game/InventoryResync.h"
#include "game/ItemStackOps.h"
#include "game/LegacyTransaction.h"
#include "input/Foreground.h"
#include "memory/Memory.h"
#include "memory/Pattern.h"
#include "memory/Scanner.h"
#include "modules/HandRestock.h"

namespace tsukuyomi {

namespace {

int accessViolationFilter(unsigned long code)
{
    return (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR)
               ? EXCEPTION_EXECUTE_HANDLER
               : EXCEPTION_CONTINUE_SEARCH;
}

bool readPointerGuarded(const void* address, void*& value)
{
    __try {
        value = *static_cast<void* const*>(address);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

bool readIntGuarded(const void* address, int& value)
{
    __try {
        value = *static_cast<const int*>(address);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

bool readU8Guarded(const void* address, std::uint8_t& value)
{
    __try {
        value = *static_cast<const std::uint8_t*>(address);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

bool readI32Guarded(const void* address, std::int32_t& value)
{
    __try {
        value = *static_cast<const std::int32_t*>(address);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

struct ModuleRange {
    const std::byte* base = nullptr;
    std::size_t size = 0;

    bool contains(const void* address) const
    {
        const auto* const value = static_cast<const std::byte*>(address);
        return base != nullptr && value >= base && value < base + size;
    }
};

const ModuleRange& mainModule()
{
    static const ModuleRange range = [] {
        ModuleRange result;
        const auto* const base = reinterpret_cast<const std::byte*>(GetModuleHandleW(nullptr));
        if (base == nullptr) {
            return result;
        }
        const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
            return result;
        }
        const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) {
            return result;
        }
        result.base = base;
        result.size = nt->OptionalHeader.SizeOfImage;
        return result;
    }();
    return range;
}

constexpr std::uintptr_t kUserAddressLimit = 0x0000800000000000ULL;

bool looksLikeHeapObject(const void* value)
{
    const auto address = reinterpret_cast<std::uintptr_t>(value);
    return address != 0 && address % sizeof(void*) == 0 && address < kUserAddressLimit
           && !mainModule().contains(value);
}

bool callCanSwapGuarded(bool(__fastcall* fn)(void*), void* actor, bool& result)
{
    __try {
        result = fn(actor);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

}

OffhandSwap& OffhandSwap::instance()
{
    static OffhandSwap module;
    return module;
}

bool OffhandSwap::available() const
{
    return Scanner::instance().found(Target::SetSelectedSlot) && m_canSwap != nullptr && m_allowOffhandOffset != 0;
}

void OffhandSwap::onScansReady()
{
    ItemStackOps::instance().onScansReady();

    LegacyTransaction::instance().onScansReady();

    auto* const fn = Scanner::instance().address(Target::PlayerCanSwapOffhand);
    if (fn != nullptr) {
        static const auto shape = pattern::parse("0F B6 80 ? ? 00 00 24 03 3C 01 0F 94 C0");
        const auto* const begin = static_cast<const std::byte*>(fn);
        const std::byte* const at = shape ? pattern::find(begin, begin + 0x400, *shape) : nullptr;
        std::int32_t offset = 0;
        if (at != nullptr && memory::copyGuarded(at + 3, &offset, sizeof(offset)) && offset > 0 && offset < 0x1000) {
            m_canSwap = reinterpret_cast<CanSwapFn>(fn);
            m_allowOffhandOffset = offset;
            log().info(L"OffhandSwap: canSwapOffhand at {:#x}, allow_offhand flag at Item+{:#x}",
                       reinterpret_cast<std::uintptr_t>(fn) - reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)), offset);
        } else {
            notice::failOnce("OffhandSwap.flag", L"OffhandSwap: the allow_offhand check inside canSwapOffhand was not found; OffhandSwap is off",
                             "OffhandSwap is off: the allow_offhand check inside canSwapOffhand was not found");
        }
    }

}

void OffhandSwap::onAuthInputSent(void* packet)
{
    auto* const bits = static_cast<std::byte*>(packet) + kAuthInputHighBits;
    std::uint64_t high = 0;
    if (packet == nullptr || !memory::copyGuarded(bits, &high, sizeof(high))) {
        return;
    }
    const bool on = (high & kSwapOffhandBit) != 0;
    const bool wasOn = m_lastSwapBit.exchange(on, std::memory_order_relaxed);
    if (!on) {
        m_suppressing.store(false, std::memory_order_relaxed);
        return;
    }
    if (wasOn) {
        if (m_suppressing.load(std::memory_order_relaxed)) {
            const std::uint64_t cleared = high & ~kSwapOffhandBit;
            memory::writeGuarded(bits, &cleared, sizeof(cleared));
        }
        return;
    }

    const auto world = blockwrite::worldGeneration();
    void* holders[2] = {};
    HandRestock::instance().ownHolders(holders[0], holders[1]);
    Hands hands;
    const bool haveHands = resolve(holders[0], hands);
    bool takeOver = false;
    if (enabled() && available()) {
        const wchar_t* why = L"the hands could not be reached";
        if (haveHands) {
            if (m_waitForRecovery.load() && InventoryResync::instance().stale()) {
                why = L"the inventory is still recovering";
            } else {
                takeOver = refusedForItem(hands, why);
            }
        }
        static std::atomic<unsigned> logs{0};
        if (logs.fetch_add(1, std::memory_order_relaxed) < 100) {
            log().info(L"OffhandSwap: the offhand swap key was pressed: {}", takeOver ? L"swapping it here" : why);
        }
    }
    if (takeOver) {
        const std::uint64_t cleared = high & ~kSwapOffhandBit;
        if (!memory::writeGuarded(bits, &cleared, sizeof(cleared))) {
            notice::failOnce("OffhandSwap.input", L"OffhandSwap: could not clear the swap flag.",
                             modtext::Text{"tsukuyomi.notice.offhandSwap.input",
                                 "OffhandSwap: could not clear the swap flag."});
            takeOver = false;
        }
    }
    m_suppressing.store(takeOver, std::memory_order_relaxed);
    std::lock_guard lock(m_requestMutex);
    if (haveHands && (hands.heldView.count != 0 || hands.offhandView.count != 0)) {
        m_request = Request{hands, world, GetTickCount64(), takeOver};
    } else {
        m_request.reset();
    }
}

void OffhandSwap::onPlayerViewUpdate()
{
    if (m_waitForRecovery.load() && !InventoryResync::instance().stale()) m_waitForRecovery.store(false);
    std::optional<Request> request;
    {
        std::lock_guard lock(m_requestMutex);
        request = std::exchange(m_request, std::nullopt);
    }
    if (!request || GetTickCount64() - request->at > kStaleRequestMs
        || blockwrite::worldGeneration() != request->world) return;

    void* holders[2] = {};
    HandRestock::instance().ownHolders(holders[0], holders[1]);
    Hands hands;
    const Hands& before = request->hands;
    if (holders[0] != before.holder || !resolve(holders[0], hands)
        || hands.player != before.player || hands.container != before.container
        || hands.slots != before.slots || hands.selected != before.selected) return;

    if (request->takeOver) {
        if (enabled() && hands.heldView == before.heldView && hands.offhandView == before.offhandView) {
            swapHeld(hands);
        }
        return;
    }

    const auto sameContents = [](const StackView& a, const StackView& b) {
        return a.item == b.item && a.count == b.count;
    };
    if (sameContents(hands.heldView, before.offhandView) && sameContents(hands.offhandView, before.heldView)
        && !sameContents(before.heldView, before.offhandView)) {
        HandRestock::instance().noteDeliberateMove();
    } else if (hands.heldView == before.heldView && hands.offhandView == before.offhandView) {
        std::lock_guard lock(m_requestMutex);
        if (!m_request) m_request = request;
    }
}

void OffhandSwap::onInventoryContent(const void* payload)
{
    if (payload == nullptr || !memory::isReadable(payload, kPacketMinSize)) {
        return;
    }
    const auto* const base = static_cast<const std::byte*>(payload);
    const int containerId =
        static_cast<int>(*reinterpret_cast<const std::int8_t*>(base + kPacketContainerIdOffset));
    InventoryResync::instance().onInventoryContent(containerId, payload);
    GameData::instance().noteContainerContent(containerId);
}

bool OffhandSwap::readStack(const std::byte* stack, StackView& out) const
{
    if (stack == nullptr) {
        return false;
    }
    StackView view;
    if (!readPointerGuarded(stack, view.vtable)
        || !readPointerGuarded(stack + kStackItemOffset, view.item)
        || !readU8Guarded(stack + kStackCountOffset, view.count)
        || !readI32Guarded(stack + kStackNetValueOffset, view.netValue)) {
        return false;
    }
    out = view;
    return true;
}

bool OffhandSwap::looksLikeInventory(std::byte* slots) const
{
    if (slots == nullptr) {
        return false;
    }

    void* first = nullptr;
    if (!readPointerGuarded(slots, first)) {
        return false;
    }
    if (!mainModule().contains(first)) {
        return false;
    }

    for (int slot = 1; slot < kSlotCount; ++slot) {
        void* value = nullptr;
        if (!readPointerGuarded(slots + kSlotStride * slot, value) || value != first) {
            return false;
        }
    }
    return true;
}

bool OffhandSwap::resolve(void* holder, Hands& out) const
{
    if (holder == nullptr) {
        return false;
    }

    auto* const base = static_cast<std::byte*>(holder);

    int selected = -1;
    if (!readIntGuarded(base + kSelectedSlotOffset, selected) || selected < 0
        || selected >= kHotbarSlots) {
        return false;
    }

    void* container = nullptr;
    if (!readPointerGuarded(base + kContainerOffset, container)
        || !looksLikeHeapObject(container)) {
        return false;
    }

    void* slots = nullptr;
    if (!readPointerGuarded(static_cast<std::byte*>(container) + kSlotsOffset, slots)
        || !looksLikeHeapObject(slots)) {
        return false;
    }
    auto* const array = static_cast<std::byte*>(slots);
    if (!looksLikeInventory(array)) {
        return false;
    }

    void* player = nullptr;
    if (!readPointerGuarded(static_cast<std::byte*>(container) + kPlayerOffset, player)
        || !looksLikeHeapObject(player)) {
        return false;
    }

    auto* const playerBytes = static_cast<std::byte*>(player);
    std::byte* const offhand = playerBytes + kOffhandOffset;
    std::byte* const mainhand = playerBytes + kMainhandOffset;

    StackView selectedView;
    StackView mainhandView;
    if (!readStack(array + kSlotStride * selected, selectedView)
        || !readStack(mainhand, mainhandView)) {
        return false;
    }
    if (mainhandView.vtable != selectedView.vtable || mainhandView.item != selectedView.item
        || mainhandView.count != selectedView.count) {
        return false;
    }

    StackView offhandView;
    if (!readStack(offhand, offhandView) || offhandView.vtable != selectedView.vtable) {
        return false;
    }

    out.holder = holder;
    out.container = container;
    out.player = player;
    out.slots = array;
    out.offhand = offhand;
    out.selected = selected;
    out.heldView = selectedView;
    out.offhandView = offhandView;
    return true;
}

bool OffhandSwap::refusedForItem(const Hands& hands, const wchar_t*& why) const
{
    bool allowed = false;
    if (!callCanSwapGuarded(m_canSwap, hands.player, allowed)) {
        why = L"canSwapOffhand could not be called";
        return false;
    }
    if (allowed) {
        why = L"the game swaps it itself";
        return false;
    }
    StackView held;
    if (!readStack(hands.slots + kSlotStride * hands.selected, held)) {
        why = L"the held item could not be read";
        return false;
    }
    if (held.item == nullptr || held.count == 0) {
        why = L"the game refused with an empty hand (another reason)";
        return false;
    }
    void* item = nullptr;
    std::uint8_t flags = 0;
    if (!readPointerGuarded(held.item, item) || !looksLikeHeapObject(item)
        || !readU8Guarded(static_cast<const std::byte*>(item) + m_allowOffhandOffset, flags)) {
        why = L"the held item definition could not be read";
        return false;
    }
    if ((flags & 3) == 1) {
        why = L"the held item may go to the offhand, so the game refused for another reason";
        return false;
    }
    return true;
}

bool OffhandSwap::swapHeld(const Hands& hands)
{
    const int slot = hands.selected;
    std::byte* const stack = hands.slots + kSlotStride * slot;

    auto& resync = InventoryResync::instance();
    if (m_waitForRecovery.load() && resync.stale()) return false;

    if (!LegacyTransaction::instance().swap(hands.player, LegacyTransaction::inventorySlot(slot, stack),
                                            LegacyTransaction::offhand(hands.offhand))) {
        if (!LegacyTransaction::instance().available()) {
            notice::failOnce("OffhandSwap.legacy",
                             L"OffhandSwap: the legacy inventory path is unavailable, so swapping with the "
                             L"offhand is off",
                             "OffhandSwap cannot swap with the offhand: the legacy inventory path is unavailable");
        }
        notice::failOnce("OffhandSwap.failure445", std::format(L"OffhandSwap: the legacy swap for slot {} could not be sent; nothing changed", slot),
                         "OffhandSwap: the legacy swap could not be sent; nothing changed");
        return false;
    }

    const bool swapped = ItemStackOps::instance().swap(stack, hands.offhand);
    if (!swapped) m_waitForRecovery.store(true);
    resync.markStale();
    if (!swapped) {
        resync.onInventoryOpening();
        notice::failOnce("OffhandSwap.notice458", L"OffhandSwap: the server was told to swap but the client side "
           L"could not follow, the view may be stale until you reopen it", "OffhandSwap: the server was told to swap but the client side could not follow, the view may be stale until you reopen it");
        return false;
    }
    m_waitForRecovery.store(false);
    HandRestock::instance().noteDeliberateMove();
    ItemStackOps::instance().notifySlotChanged(hands.container, slot);

    static int logs = 0;
    if (logs < 200) {
        ++logs;
        log().success(L"OffhandSwap: swapped slot {} with the offhand through the legacy path", slot);
    }
    return true;
}

MenuItem OffhandSwap::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());

    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

}
