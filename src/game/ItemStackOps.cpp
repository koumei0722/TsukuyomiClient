#include "game/ItemStackOps.h"
#include "game/InventoryResync.h"
#include <format>
#include <atomic>
#include "core/Notice.h"

#include <Windows.h>

#include <cstring>
#include <span>
#include <string_view>

#include "core/Logger.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

namespace tsukuyomi {

namespace {

using MakerCtorFn = void(__fastcall*)(void* stack);
using DeletingDtorFn = void(__fastcall*)(void* stack, int flags);
struct StackMaker {
    MakerCtorFn ctor = nullptr;
    void* vtable = nullptr;
    bool resolved = false;
};
StackMaker g_maker;

std::byte* findInFunction(std::byte* fn, std::string_view pattern)
{
    if (fn == nullptr) {
        return nullptr;
    }
    const std::size_t size = memory::functionSize(fn);
    if (size == 0 || !memory::isReadable(fn, size)) {
        return nullptr;
    }
    const ScanHit hit = scanRange(std::span<std::byte>(fn, size), pattern);
    return hit.count == 1 ? hit.address : nullptr;
}

void resolveMaker()
{
    if (g_maker.resolved) {
        return;
    }
    g_maker.resolved = true;
    std::byte* const contents = Scanner::instance().address(Target::ShulkerContentsText);
    if (std::byte* at = findInFunction(contents, "48 8D 4D C0 E8 ? ? ? ? 90 48 8D 4D C0 4C 89 ? E8 ? ? ? ?")) {
        void* const target = memory::ripTarget(at + 4, 1);
        g_maker.ctor = memory::inGameModule(target) ? reinterpret_cast<MakerCtorFn>(target) : nullptr;
    }
    if (std::byte* at = findInFunction(reinterpret_cast<std::byte*>(g_maker.ctor),
                                       "48 8D 05 ? ? ? ? 48 89 06 C7 86 80 00 00 00 00 00 00 00 C6 86 90 00 00 00 00")) {
        void* const vt = memory::ripTarget(at, 3);
        g_maker.vtable = memory::inGameModule(vt) ? vt : nullptr;
    }
}

bool makeStackGuarded(void* buf, std::size_t size)
{
    __try {
        std::memset(buf, 0, size);
        g_maker.ctor(buf);
        *static_cast<void**>(buf) = g_maker.vtable;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool destroyMadeGuarded(void* buf)
{
    __try {
        void** const vt = *static_cast<void***>(buf);
        reinterpret_cast<DeletingDtorFn>(vt[0])(buf, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int faultFilter(EXCEPTION_POINTERS* info, const void** faultPc, const void** faultAddress)
{
    const unsigned long code = info->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_IN_PAGE_ERROR) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    *faultPc = info->ExceptionRecord->ExceptionAddress;
    *faultAddress = info->ExceptionRecord->NumberParameters >= 2
                        ? reinterpret_cast<const void*>(
                              info->ExceptionRecord->ExceptionInformation[1])
                        : nullptr;
    return EXCEPTION_EXECUTE_HANDLER;
}

struct SwapPayload {
    void (__fastcall* copyCtor)(void*, const void*);
    void (__fastcall* assign)(void*, const void*);
    void (__fastcall* dtor)(void*);
    void (__fastcall* netIdAssign)(std::int64_t, void**, const void*);

    std::byte* a;
    std::byte* b;

    std::ptrdiff_t netIdOffset;
    std::ptrdiff_t netTagOffset;
    bool touched = false;
};

bool swapGuarded(SwapPayload& p, std::byte* temp, const void** faultPc,
                 const void** faultAddress)
{
    bool owned = false;
    __try {
        p.copyCtor(temp, p.a);
        owned = true;

        *reinterpret_cast<void**>(temp) = *reinterpret_cast<void* const*>(p.a);

        std::memset(temp + p.netIdOffset, 0, sizeof(std::int32_t));
        temp[p.netTagOffset] = std::byte{0};

        void* field = temp + p.netIdOffset;
        p.netIdAssign(static_cast<std::int64_t>(static_cast<std::uint8_t>(p.a[p.netTagOffset]))
                          + 1,
                      &field, p.a + p.netIdOffset);

        p.touched = true;
        p.assign(p.a, p.b);
        field = p.a + p.netIdOffset;
        p.netIdAssign(static_cast<std::int64_t>(static_cast<std::uint8_t>(p.b[p.netTagOffset]))
                          + 1,
                      &field, p.b + p.netIdOffset);

        p.assign(p.b, temp);
        field = p.b + p.netIdOffset;
        p.netIdAssign(static_cast<std::int64_t>(static_cast<std::uint8_t>(temp[p.netTagOffset]))
                          + 1,
                      &field, temp + p.netIdOffset);

        *reinterpret_cast<void**>(temp) = *reinterpret_cast<void* const*>(p.a);
        owned = false;
        p.dtor(temp);
        return true;
    } __except (faultFilter(GetExceptionInformation(), faultPc, faultAddress)) {
        if (owned) {
            __try { p.dtor(temp); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        return false;
    }
}

struct StashPayload {
    void (__fastcall* copyCtor)(void*, const void*);
    void (__fastcall* assign)(void*, const void*);
    void (__fastcall* dtor)(void*);
    void (__fastcall* netIdAssign)(std::int64_t, void**, const void*);

    std::byte* stash;
    std::byte* other;

    std::ptrdiff_t netIdOffset;
    std::ptrdiff_t netTagOffset;
};

bool stashGuarded(StashPayload& p, const void** faultPc, const void** faultAddress)
{
    __try {
        p.copyCtor(p.stash, p.other);
        *reinterpret_cast<void**>(p.stash) = *reinterpret_cast<void* const*>(p.other);

        std::memset(p.stash + p.netIdOffset, 0, sizeof(std::int32_t));
        p.stash[p.netTagOffset] = std::byte{0};

        void* field = p.stash + p.netIdOffset;
        p.netIdAssign(
            static_cast<std::int64_t>(static_cast<std::uint8_t>(p.other[p.netTagOffset])) + 1,
            &field, p.other + p.netIdOffset);
        return true;
    } __except (faultFilter(GetExceptionInformation(), faultPc, faultAddress)) {
        return false;
    }
}

bool assignBaseGuarded(void (__fastcall* assign)(void*, const void*), void* dst, const void* src,
                       const void** faultPc, const void** faultAddress)
{
    __try {
        assign(dst, src);
        return true;
    } __except (faultFilter(GetExceptionInformation(), faultPc, faultAddress)) {
        return false;
    }
}

bool discardGuarded(void (__fastcall* dtor)(void*), std::byte* stash, const void** faultPc,
                    const void** faultAddress)
{
    __try {
        dtor(stash);
        return true;
    } __except (faultFilter(GetExceptionInformation(), faultPc, faultAddress)) {
        return false;
    }
}

bool notifyGuarded(void* entry, void* container, int slot, const void** faultPc,
                   const void** faultAddress)
{
    __try {
        reinterpret_cast<void(__fastcall*)(void*, int)>(entry)(container, slot);
        return true;
    } __except (faultFilter(GetExceptionInformation(), faultPc, faultAddress)) {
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

int writeNetIdGuarded(std::byte* bytes, const std::byte* moduleBase, std::size_t moduleSize,
                      std::ptrdiff_t tagOffset, std::uint8_t supportedTag, std::ptrdiff_t idOffset,
                      std::int32_t value, const void** faultPc, const void** faultAddress)
{
    __try {
        const auto* const vtable = *reinterpret_cast<const std::byte* const*>(bytes);
        if (vtable == nullptr || moduleBase == nullptr || vtable < moduleBase || vtable >= moduleBase + moduleSize) {
            return 0;
        }
        if (static_cast<std::uint8_t>(bytes[tagOffset]) != supportedTag) {
            return 0;
        }
        std::memcpy(bytes + idOffset, &value, sizeof(value));
        return 1;
    } __except (faultFilter(GetExceptionInformation(), faultPc, faultAddress)) {
        return -1;
    }
}

}

ItemStackOps& ItemStackOps::instance()
{
    static ItemStackOps object;
    return object;
}

void ItemStackOps::onScansReady()
{
    if (m_scansReady) {
        return;
    }
    m_scansReady = true;

    const Scanner& scanner = Scanner::instance();
    m_copyCtor = scanner.addressAs<CopyCtorFn>(Target::ItemStackCopyCtor);
    m_assign = scanner.addressAs<AssignFn>(Target::ItemStackAssign);
    m_dtor = scanner.addressAs<DtorFn>(Target::ItemStackDtor);
    m_netIdAssign = scanner.addressAs<NetIdAssignFn>(Target::ItemStackNetIdAssign);

    if (!available()) {
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("ItemStackOps.swappingStacksAcrossContainersIsUnavailableCopyAssignDestroy", std::format(L"ItemStackOps: swapping stacks across containers is unavailable "
                   L"(copy {}, assign {}, destroy {}, net id {})",
                   m_copyCtor != nullptr, m_assign != nullptr, m_dtor != nullptr,
                   m_netIdAssign != nullptr), "ItemStackOps: swapping stacks across containers is unavailable");
        }
    }
}

bool ItemStackOps::available() const
{
    return m_copyCtor != nullptr && m_assign != nullptr && m_dtor != nullptr
           && m_netIdAssign != nullptr;
}

bool ItemStackOps::swap(void* a, void* b)
{
    auto& resync = InventoryResync::instance();
    if (m_partialSwap && resync.stale()) return false;
    m_partialSwap = false;
    if (a == nullptr || b == nullptr || a == b) {
        return false;
    }
    if (!available()) {
        if (!m_warnedMissing) {
            m_warnedMissing = true;
            {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) notice::failOnce("ItemStackOps.theStackSwapHelpersWereNotFoundTheClient", L"ItemStackOps: the stack swap helpers were not found, "
                       L"the client side cannot be kept in sync", "ItemStackOps: the stack swap helpers were not found, the client side cannot be kept in sync");
            }
        }
        return false;
    }

    auto* const first = static_cast<std::byte*>(a);
    auto* const second = static_cast<std::byte*>(b);
    if (!memory::isReadable(first, kStackSize) || !memory::isReadable(second, kStackSize)) {
        return false;
    }

    void* const vtable = *reinterpret_cast<void* const*>(first);
    if (vtable == nullptr || vtable != *reinterpret_cast<void* const*>(second)
        || !mainModule().contains(vtable)) {
        return false;
    }

    const auto tagA = static_cast<std::uint8_t>(first[kNetTagOffset]);
    const auto tagB = static_cast<std::uint8_t>(second[kNetTagOffset]);
    if (tagA != kSupportedTag || tagB != kSupportedTag) {
        if (!m_warnedTag) {
            m_warnedTag = true;
            {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) notice::failOnce("ItemStackOps.netIdTagsAndAreNotThePlainKind", std::format(L"ItemStackOps: net id tags {} and {} are not the plain kind, "
                       L"the swap is skipped",
                       tagA, tagB), "Inventory swap skipped: unexpected net id tags");
            }
        }
        return false;
    }

    SwapPayload payload{};
    payload.copyCtor = m_copyCtor;
    payload.assign = m_assign;
    payload.dtor = m_dtor;
    payload.netIdAssign = m_netIdAssign;
    payload.a = first;
    payload.b = second;
    payload.netIdOffset = kNetIdOffset;
    payload.netTagOffset = kNetTagOffset;

    std::byte temp[kStackSize]{};

    const void* faultPc = nullptr;
    const void* faultAddress = nullptr;
    if (!swapGuarded(payload, temp, &faultPc, &faultAddress)) {
        if (payload.touched) {
            m_partialSwap = true;
            resync.markStale();
            resync.onInventoryOpening();
        }
        const ModuleRange& module = mainModule();
        const auto rva = module.contains(faultPc)
                             ? static_cast<std::size_t>(
                                   static_cast<const std::byte*>(faultPc) - module.base)
                             : 0;
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("ItemStackOps.swappingTwoStacksFaultedPcRvaXTouchedX", std::format(L"ItemStackOps: swapping two stacks faulted "
                    L"(pc rva {:#x}, touched {:#x})",
                    rva, reinterpret_cast<std::uintptr_t>(faultAddress)), "ItemStackOps: swapping two stacks faulted");
        }
        return false;
    }
    return true;
}

bool ItemStackOps::notifySlotChanged(void* container, int slot)
{
    if (container == nullptr || slot < 0) {
        return false;
    }
    if (!memory::isReadable(container, sizeof(void*))) {
        return false;
    }

    auto* const vtable = *reinterpret_cast<std::byte* const*>(container);
    if (vtable == nullptr || !mainModule().contains(vtable)
        || !memory::isReadable(vtable, kContentChangedVtableOffset + sizeof(void*))) {
        return false;
    }

    void* const entry =
        *reinterpret_cast<void* const*>(vtable + kContentChangedVtableOffset);
    if (entry == nullptr || !mainModule().contains(entry)) {
        return false;
    }

    const void* faultPc = nullptr;
    const void* faultAddress = nullptr;
    if (!notifyGuarded(entry, container, slot, &faultPc, &faultAddress)) {
        const ModuleRange& module = mainModule();
        const auto rva = module.contains(faultPc)
                             ? static_cast<std::size_t>(
                                   static_cast<const std::byte*>(faultPc) - module.base)
                             : 0;
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("ItemStackOps.tellingTheContainerThatSlotChangedFaultedPcRva", std::format(L"ItemStackOps: telling the container that slot {} changed faulted "
                    L"(pc rva {:#x}, touched {:#x})",
                    slot, rva, reinterpret_cast<std::uintptr_t>(faultAddress)), "Inventory swap stopped: notifying the container faulted");
        }
        return false;
    }
    return true;
}

bool ItemStackOps::setNetIdValue(void* stack, std::int32_t value)
{
    if (stack == nullptr) {
        return false;
    }
    auto* const bytes = static_cast<std::byte*>(stack);
    if (!memory::isWritable(bytes, kStackSize)) {
        return false;
    }
    const ModuleRange& module = mainModule();
    const void* faultPc = nullptr;
    const void* faultAddress = nullptr;
    const int wrote = writeNetIdGuarded(bytes, module.base, module.size, kNetTagOffset, kSupportedTag, kNetIdOffset,
                                        value, &faultPc, &faultAddress);
    if (wrote < 0) {
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("ItemStackOps.writingANetIdFaultedTouchedXNothingWas", std::format(L"ItemStackOps: writing a net id faulted (touched {:#x}); nothing was written",
                   reinterpret_cast<std::uintptr_t>(faultAddress)), "ItemStackOps: writing a net id faulted");
        }
    }
    return wrote == 1;
}

bool ItemStackOps::cloneTo(void* dst, const void* src)
{
    if (!available() || dst == nullptr || src == nullptr) {
        return false;
    }

    auto* const target = static_cast<std::byte*>(dst);
    auto* const source = const_cast<std::byte*>(static_cast<const std::byte*>(src));
    if (!memory::isWritable(target, kStackSize) || !memory::isReadable(source, kStackSize)) {
        return false;
    }
    void* const vtable = *reinterpret_cast<void* const*>(source);
    if (vtable == nullptr || !mainModule().contains(vtable)) {
        return false;
    }
    if (static_cast<std::uint8_t>(source[kNetTagOffset]) != kSupportedTag) {
        return false;
    }

    StashPayload payload{};
    payload.copyCtor = m_copyCtor;
    payload.assign = m_assign;
    payload.dtor = m_dtor;
    payload.netIdAssign = m_netIdAssign;
    payload.stash = target;
    payload.other = source;
    payload.netIdOffset = kNetIdOffset;
    payload.netTagOffset = kNetTagOffset;

    const void* faultPc = nullptr;
    const void* faultAddress = nullptr;
    if (!stashGuarded(payload, &faultPc, &faultAddress)) {
        const ModuleRange& module = mainModule();
        const auto rva = module.contains(faultPc)
                             ? static_cast<std::size_t>(
                                   static_cast<const std::byte*>(faultPc) - module.base)
                             : 0;
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("ItemStackOps.keepingACopyOfAStackFaultedPcRva", std::format(L"ItemStackOps: keeping a copy of a stack faulted "
                    L"(pc rva {:#x}, touched {:#x})",
                    rva, reinterpret_cast<std::uintptr_t>(faultAddress)), "ItemStackOps: keeping a copy of a stack faulted");
        }
        return false;
    }
    return true;
}

void ItemStackOps::destroyClone(void* dst)
{
    if (dst == nullptr || m_dtor == nullptr) {
        return;
    }
    const void* faultPc = nullptr;
    const void* faultAddress = nullptr;
    if (!discardGuarded(m_dtor, static_cast<std::byte*>(dst), &faultPc, &faultAddress)) {
        const ModuleRange& module = mainModule();
        const auto rva = module.contains(faultPc)
                             ? static_cast<std::size_t>(
                                   static_cast<const std::byte*>(faultPc) - module.base)
                             : 0;
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("ItemStackOps.droppingACopiedStackFaultedPcRvaXTouched", std::format(L"ItemStackOps: dropping a copied stack faulted "
                    L"(pc rva {:#x}, touched {:#x})",
                    rva, reinterpret_cast<std::uintptr_t>(faultAddress)), "ItemStackOps: dropping a copied stack faulted");
        }
    }
}

bool ItemStackOps::assignBaseFrom(void* dst, const void* src)
{
    if (!available() || dst == nullptr || src == nullptr || dst == src) {
        return false;
    }
    if (!memory::isWritable(dst, kStackSize) || !memory::isReadable(src, kBaseBytes)) {
        return false;
    }
    return assignBaseChecked(dst, src);
}

bool ItemStackOps::assignBaseIntoOwned(void* dst, const void* src)
{
    if (!available() || dst == nullptr || src == nullptr || dst == src) {
        return false;
    }
    return assignBaseChecked(dst, src);
}

bool ItemStackOps::assignBaseChecked(void* dst, const void* src)
{
    void* dstVtable = nullptr;
    void* srcVtable = nullptr;
    std::uint8_t tag = 0;
    if (!memory::copyGuarded(dst, &dstVtable, sizeof(dstVtable)) || !memory::copyGuarded(src, &srcVtable, sizeof(srcVtable))
        || !memory::copyGuarded(static_cast<const std::byte*>(dst) + kNetTagOffset, &tag, sizeof(tag))) {
        return false;
    }
    if (!mainModule().contains(dstVtable) || !mainModule().contains(srcVtable) || tag != kSupportedTag) {
        return false;
    }
    const void* faultPc = nullptr;
    const void* faultAddress = nullptr;
    if (!assignBaseGuarded(m_assign, dst, src, &faultPc, &faultAddress)) {
        const ModuleRange& module = mainModule();
        const auto rva = module.contains(faultPc)
                             ? static_cast<std::size_t>(static_cast<const std::byte*>(faultPc) - module.base)
                             : 0;
        static std::atomic_bool told{false};
        if (!told.exchange(true)) {
            notice::failOnce("ItemStackOps.assignBaseFaulted",
                             std::format(L"ItemStackOps: copying an item into a stack faulted (pc rva {:#x}, touched {:#x})", rva,
                                         reinterpret_cast<std::uintptr_t>(faultAddress)),
                             "ItemStackOps: copying an item into a stack faulted");
        }
        return false;
    }
    return true;
}

bool ItemStackOps::canMake()
{
    resolveMaker();
    return g_maker.ctor != nullptr && g_maker.vtable != nullptr;
}

bool ItemStackOps::makeEmpty(void* dst, std::size_t size)
{
    if (dst == nullptr || size < kStackBytes || !canMake()) {
        return false;
    }
    return makeStackGuarded(dst, size);
}

bool ItemStackOps::destroyMade(void* dst)
{
    return dst != nullptr && destroyMadeGuarded(dst);
}

}
