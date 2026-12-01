#include <format>
#include <atomic>
#include "modules/HandRestock.h"
#include "modules/AutoTool.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "config/Config.h"
#include "core/Logger.h"
#include "game/GameData.h"
#include "game/BlockRegistry.h"
#include "game/ChatCommand.h"
#include "game/ChatCommandParse.h"
#include "game/ContainerUi.h"
#include "game/EasyPlaceLogic.h"
#include "game/UiProbe.h"
#include "game/ItemStackOps.h"
#include "game/InventoryResync.h"
#include "game/LegacyTransaction.h"
#include "core/Notice.h"
#include "input/Foreground.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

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

bool readU16Guarded(const void* address, std::uint16_t& value)
{
    __try {
        value = *static_cast<const std::uint16_t*>(address);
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

using SwapSlotsRaw = void(__fastcall*)(void*, int, int);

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

bool callSwapGuarded(SwapSlotsRaw fn, void* container, int slotA, int slotB,
                     const void** faultPc, const void** faultAddress)
{
    __try {
        fn(container, slotA, slotB);
        return true;
    } __except (faultFilter(GetExceptionInformation(), faultPc, faultAddress)) {
        return false;
    }
}

bool durabilityRaw(const void* stack, std::int32_t slot, void* damageValue, int& max, int& damage)
{
    __try {
        auto* const bytes = static_cast<const std::byte*>(stack);
        void* const weak = *reinterpret_cast<void* const*>(bytes + 0x08);
        void* const item = weak != nullptr ? *static_cast<void* const*>(weak) : nullptr;
        if (item == nullptr) {
            return false;
        }
        void** const vt = *static_cast<void***>(item);
        using MaxDamageFn = short(__fastcall*)(const void*);
        using DamageValueFn = short(__fastcall*)(const void*);
        max = reinterpret_cast<MaxDamageFn>(vt[slot / 8])(item);
        damage = max > 0 ? reinterpret_cast<DamageValueFn>(damageValue)(stack) : 0;
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

struct ModuleRange {
    const std::byte* base = nullptr;
    size_t size = 0;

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

}

HandRestock& HandRestock::instance()
{
    static HandRestock module;
    return module;
}

bool HandRestock::available() const
{
    return m_swapSlots != nullptr && localPlayerVtable() != nullptr && LegacyTransaction::instance().available();
}

void HandRestock::onScansReady()
{
    chatcommand::registerModuleCommand({"restock"},
        {"tsukuyomi.cmd.restock.usage", "/tk restock add|remove|list|clear [item]"},
        [this](const std::vector<std::string>& args) { return restockCommand(args); },
        [this](const std::vector<std::string>& words, std::size_t argument, std::string_view suggestion) {
            if (argument != 3 || words.size() < 3) return true;
            const std::string& action = words[2];
            if (action != "remove" && action != "rm" && action != "del") return true;
            const std::string name = chatcommand::normalizeItem(suggestion);
            std::lock_guard lock(m_excludedMutex);
            return m_excluded.contains(name);
        });
    m_swapSlots = Scanner::instance().addressAs<SwapSlotsFn>(Target::SwapSlots);
    if (m_swapSlots == nullptr) {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("HandRestock.notice206", L"HandRestock: swapSlots was not found, "
                   L"refilling is unavailable", "HandRestock: swapSlots was not found, refilling is unavailable");
            }
        } while (false);
    }

    LegacyTransaction::instance().onScansReady();

    ItemStackOps::instance().onScansReady();

    if (std::byte* const ref = Scanner::instance().address(Target::PlayerVtableRef); ref != nullptr) {
        m_localPlayerVtable.store(memory::ripTarget(ref, kLocalPlayerVtableDisp), std::memory_order_release);
    }
    if (const std::byte* const site = Scanner::instance().address(Target::AnnouncedSlotSite);
        site != nullptr && memory::isReadable(site, 7)) {
        std::int32_t disp = 0;
        std::memcpy(&disp, site + 3, sizeof(disp));
        m_inventoryDisp = (disp > 0x100 && disp < 0x4000 && disp % 8 == 0) ? disp : 0;
    }
    log().info(L"HandRestock: telling your inventory apart by {}", m_localPlayerVtable.load() != nullptr ? L"the LocalPlayer type" : L"nothing (the newest holder is used)");

    if (const std::byte* const at = Scanner::instance().address(Target::ItemMaxDamageSlotSite);
        at != nullptr && memory::isReadable(at + 6, 4)) {
        std::int32_t slot = 0;
        std::memcpy(&slot, at + 6, sizeof(slot));
        m_maxDamageSlot = slot > 0 && slot < 0x1000 && slot % 8 == 0 ? slot : 0;
    }
    m_damageValue = Scanner::instance().address(Target::ItemStackDamageValue);
    log().info(L"HandRestock: durability {}",
               m_maxDamageSlot != 0 && m_damageValue != nullptr ? L"ready" : L"missing");
}

MenuItem HandRestock::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    children.push_back(menu::toggle(
        L"Swap low durability tools", [this] { return m_swapLowDurability.load(std::memory_order_relaxed); },
        [this] {
            m_swapLowDurability.store(!m_swapLowDurability.load(std::memory_order_relaxed), std::memory_order_relaxed);
        }));
    children.push_back(menu::number(
        L"Durability threshold",
        [this] { return static_cast<float>(m_durabilityThreshold.load(std::memory_order_relaxed)); },
        [this](float value) {
            m_durabilityThreshold.store(std::clamp(static_cast<int>(std::lround(value)), kMinDurabilityThreshold,
                                                   kMaxDurabilityThreshold),
                                        std::memory_order_relaxed);
        },
        true, static_cast<float>(kMinDurabilityThreshold), static_cast<float>(kMaxDurabilityThreshold)));

    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void HandRestock::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_swapLowDurability.store(Config::getBool(section, "swapLowDurability", false), std::memory_order_relaxed);
    m_durabilityThreshold.store(std::clamp(Config::getInt(section, "durabilityThreshold", kDefaultDurabilityThreshold),
                                           kMinDurabilityThreshold, kMaxDurabilityThreshold),
                                std::memory_order_relaxed);
    std::set<std::string> names;
    if (const auto it = section.find("excluded"); it != section.end() && it->is_array()) {
        for (const auto& value : *it) {
            if (value.is_string()) names.insert(chatcommand::normalizeItem(value.get<std::string>()));
        }
    }
    std::lock_guard lock(m_excludedMutex);
    m_excluded = std::move(names);
}

void HandRestock::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    {
        std::lock_guard lock(m_excludedMutex);
        section["excluded"] = m_excluded;
    }
    section["swapLowDurability"] = m_swapLowDurability.load(std::memory_order_relaxed);
    section["durabilityThreshold"] = m_durabilityThreshold.load(std::memory_order_relaxed);
}

std::string HandRestock::mainHandItemName() const
{
    Inventory inventory;
    SlotView view;
    if (!resolveClient(inventory) || !readSlot(inventory.slots, inventory.hand, view)
        || view.item == nullptr || view.count == 0) return {};
    return containerui::itemName(inventory.slots + kSlotStride * inventory.hand);
}

chatcommand::TextReply HandRestock::restockCommand(const std::vector<std::string>& args)
{
    const auto parsed = chatcommand::restockAction(args);
    if (parsed == chatcommand::RestockAction::Invalid)
        return {{modtext::Text{"tsukuyomi.cmd.restock.addRemoveListClearItem", "Usage: /tk restock add|remove|list|clear [item]"}}, true};
    const std::string& action = args[0];
    if (action == "list") {
        std::vector<std::string> names;
        {
            std::lock_guard lock(m_excludedMutex);
            names.assign(m_excluded.begin(), m_excluded.end());
        }
        chatcommand::TextReply reply;
        if (names.empty()) return {{{"tsukuyomi.cmd.restock.noExclusions", "No items are excluded"}}};
        auto lines = chatcommand::listLines(names, false);
        reply.lines.push_back({"tsukuyomi.cmd.restock.exclusions", "HandRestock exclusions (%s): %s",
                               {std::to_string(names.size()), std::move(lines.front())}});
        for (std::size_t i = 1; i < lines.size(); ++i) reply.lines.push_back({{}, std::move(lines[i]), {}});
        return reply;
    }
    if (action == "clear") {
        std::size_t count;
        {
            std::lock_guard lock(m_excludedMutex);
            count = m_excluded.size();
            m_excluded.clear();
        }
        if (count != 0) uiprobe::markSettingsDirty();
        return {{modtext::Text{"tsukuyomi.cmd.restock.clearedExclusions", "Cleared %s exclusions", {std::to_string(count)}}}};
    }
    const std::string item = args.size() == 2 ? chatcommand::normalizeItem(args[1])
                                                : chatcommand::normalizeItem(mainHandItemName());
    if (item == "minecraft:") return {{modtext::Text{"tsukuyomi.cmd.restock.nothingYourMainHand", "Nothing in your main hand"}}, true};
    if (blocks::itemByName(item) == nullptr) return {{modtext::Text{"tsukuyomi.cmd.restock.unknownItem",
        "Unknown item: %s", {std::string(item)}}}, true};
    const bool adding = action == "add";
    bool changed;
    std::size_t count;
    {
        std::lock_guard lock(m_excludedMutex);
        changed = adding ? m_excluded.insert(item).second : m_excluded.erase(item) != 0;
        count = m_excluded.size();
    }
    if (changed) uiprobe::markSettingsDirty();
    if (adding) return {{changed ? modtext::Text{"tsukuyomi.cmd.restock.addedHandrestockExclusionsItems",
        "Added %s to the HandRestock exclusions (%s items)",
            {std::string(item), std::to_string(count)}} : modtext::Text{"tsukuyomi.cmd.restock.alreadyExcluded",
        "%s is already excluded", {std::string(item)}}}};
    return {{changed ? modtext::Text{"tsukuyomi.cmd.restock.removedFromHandrestockExclusions",
        "Removed %s from the HandRestock exclusions", {std::string(item)}} : modtext::Text{"tsukuyomi.cmd.restock.notExcluded",
        "%s is not excluded", {std::string(item)}}}};
}

void HandRestock::onEnabledChanged(bool )
{
    m_resetRequested.store(true, std::memory_order_release);
}

void HandRestock::onSetSelectedSlot(void* holder)
{
    if (holder == nullptr) {
        return;
    }

    if (holderIsLocal(holder)) {
        if (m_clientHolder.exchange(holder, std::memory_order_acq_rel) != holder) {
            m_faultedHolder.store(nullptr, std::memory_order_release);
        }
        return;
    }
    m_holders.record(holder);
}

void HandRestock::onPlayerViewUpdate()
{
    if (m_resetRequested.exchange(false, std::memory_order_acq_rel)) {
        for (int spot = 0; spot < kSpotCount; ++spot) {
            m_last[spot] = HandState{};
            m_pending[spot] = Pending{};
            m_refill[spot] = Refill{};
            m_refillRetries[spot] = 0;
            m_lastRefillSource[spot] = -1;
            m_lastRefillMark[spot] = replywait::Mark{};
        }
    }
    if (!enabled()) {
        for (int spot = 0; spot < kSpotCount; ++spot) {
            m_last[spot] = HandState{};
            m_pending[spot] = Pending{};
            m_refill[spot] = Refill{};
            m_refillRetries[spot] = 0;
            m_lastRefillSource[spot] = -1;
            m_lastRefillMark[spot] = replywait::Mark{};
        }
        return;
    }
    if (!input::isInGameplay()) {
        for (int spot = 0; spot < kSpotCount; ++spot) {
            if (m_pending[spot].active) {
                dropPending(static_cast<Spot>(spot),
                            L"not on the game screen (a menu or another screen is open)");
            }
            m_last[spot] = HandState{};
        }
        return;
    }

    servePending(kSpotHand);
    servePending(kSpotOffhand);

    Inventory inventory;
    if (!resolveClient(inventory)) {
        for (int spot = 0; spot < kSpotCount; ++spot) {
            m_last[spot] = HandState{};
        }
        return;
    }

    const bool clientSide = isClientSidePlayer(inventory.playerRaw);
    if (!m_loggedClientSide || clientSide != m_clientSideKnown) {
        m_loggedClientSide = true;
        m_clientSideKnown = clientSide;
        log().info(L"HandRestock: watching the {} inventory", clientSide
                       ? L"client-side"
                       : L"first reachable one (could not tell the client side apart)");
    }

    updateRefills(inventory);

    SlotView hand;
    if (readSlot(inventory.slots, inventory.hand, hand)) {
        watch(kSpotHand, inventory, hand);
    } else {
        m_last[kSpotHand] = HandState{};
    }

    SlotView offhand;
    if (inventory.offhand != nullptr && readStackAt(inventory.offhand, offhand)) {
        watch(kSpotOffhand, inventory, offhand);
    } else {
        m_last[kSpotOffhand] = HandState{};
    }

    checkDurability(inventory);
}

bool HandRestock::durabilityOf(const std::byte* stack, int& max, int& damage) const
{
    if (stack == nullptr || m_maxDamageSlot == 0 || m_damageValue == nullptr) {
        return false;
    }
    return durabilityRaw(stack, m_maxDamageSlot, m_damageValue, max, damage);
}

int HandRestock::findDurabilitySource(const Inventory& inventory, void* item, int keepSlot, int threshold) const
{
    int best = -1;
    int bestRemaining = threshold;
    const auto consider = [&](int slot) {
        SlotView view;
        if (slot == keepSlot || !readSlot(inventory.slots, slot, view) || view.item != item || view.count == 0) {
            return;
        }
        int max = 0;
        int damage = 0;
        if (!durabilityOf(inventory.slots + kSlotStride * slot, max, damage) || max <= 0) {
            return;
        }
        if (max - damage > bestRemaining) {
            best = slot;
            bestRemaining = max - damage;
        }
    };
    for (int slot = kHotbarSlots; slot < kSlotCount; ++slot) {
        consider(slot);
    }
    for (int slot = 0; slot < kHotbarSlots; ++slot) {
        consider(slot);
    }
    return best;
}

void HandRestock::checkDurability(const Inventory& inventory)
{
    if (!m_swapLowDurability.load(std::memory_order_relaxed)) {
        return;
    }
    if (m_maxDamageSlot == 0 || m_damageValue == nullptr) {
        if (!m_warnedNoDurability) {
            m_warnedNoDurability = true;
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("HandRestock.failure491", L"HandRestock: the durability functions were not found, low durability tools are not swapped", "HandRestock: the durability functions were not found, low durability tools are not swapped");
                }
            } while (false);
        }
        return;
    }
    const int threshold = std::clamp(m_durabilityThreshold.load(std::memory_order_relaxed), kMinDurabilityThreshold,
                                     kMaxDurabilityThreshold);
    const Clock::time_point now = Clock::now();
    for (int i = 0; i < kSpotCount; ++i) {
        const Spot spot = static_cast<Spot>(i);
        if (m_pending[spot].active || now < m_nextDurabilityAt[spot]) {
            continue;
        }
        const std::byte* const stack =
            (spot == kSpotHand) ? (inventory.hand >= 0 && inventory.hand < kHotbarSlots
                                       ? inventory.slots + kSlotStride * inventory.hand
                                       : nullptr)
                                : inventory.offhand;
        SlotView view;
        if (stack == nullptr || !readStackAt(stack, view) || view.item == nullptr || view.count == 0) {
            m_noReplacementItem[spot] = nullptr;
            continue;
        }
        int max = 0;
        int damage = 0;
        if (!durabilityOf(stack, max, damage) || max <= 0) {
            continue;
        }
        const int remaining = max - damage;
        if (remaining > threshold) {
            m_noReplacementItem[spot] = nullptr;
            continue;
        }
        {
            std::lock_guard lock(m_excludedMutex);
            if (!m_last[spot].name.empty() && m_excluded.contains(chatcommand::normalizeItem(m_last[spot].name))) {
                continue;
            }
        }

        const int source = findDurabilitySource(inventory, view.item, inventory.hand, threshold);
        const wchar_t* const where = (spot == kSpotHand) ? L"hand" : L"offhand";
        if (source < 0) {
            if (m_noReplacementItem[spot] != view.item) {
                m_noReplacementItem[spot] = view.item;
                log().info(L"HandRestock: the {} has {} durability left but nothing with more than {} is left "
                           L"to swap in", where, remaining, threshold);
            }
            continue;
        }
        m_noReplacementItem[spot] = nullptr;

        int sourceMax = 0;
        int sourceDamage = 0;
        durabilityOf(inventory.slots + kSlotStride * source, sourceMax, sourceDamage);
        const int applied = applyRefill(spot, inventory.hand, source);
        if (applied == 0) {
            m_nextDurabilityAt[spot] = now + std::chrono::milliseconds(kRetryMs);
            return;
        }
        m_nextDurabilityAt[spot] = now + std::chrono::milliseconds(kDurabilityCooldownMs);
        static int logs1 = 0;
        if (logs1 < 200) {
            ++logs1;
            log().success(L"HandRestock: the {} had {} durability left, swapped it with slot {} ({} left)", where,
                          remaining, source, sourceMax - sourceDamage);
        }
        return;
    }
}

void HandRestock::noteDeliberateMove()
{
    const Clock::time_point until = Clock::now() + std::chrono::milliseconds(kIgnoreMoveMs);
    for (int spot = 0; spot < kSpotCount; ++spot) {
        m_ignoreUntil[spot] = until;

        m_pending[spot] = Pending{};
    }
}

void HandRestock::watch(Spot spot, const Inventory& inventory, const SlotView& view)
{

    const int slot = (spot == kSpotHand) ? inventory.hand : -1;

    const int total = (view.item != nullptr && view.count > 0)
                          ? countItem(inventory, view.item, view.aux)
                          : 0;

    if (total < 0) { do {
        static std::atomic_bool nbFixedTold{false};
        if (!nbFixedTold.exchange(true)) {
            notice::failOnce("HandRestock.itemCount", std::format(L"HandRestock: this refill check was skipped because {} could not be read.", m_countFailure), "HandRestock: this refill check was skipped because inventory or UI item counts could not be read.");
        }
    } while (false); return; }
    const HandState previous = m_last[spot];
    m_last[spot] = HandState{inventory.container, slot,     view.item,
                             view.aux, view.count,
                             total};
    if (view.item != nullptr && view.count > 0) {
        m_last[spot].name = previous.item == view.item && !previous.name.empty() ? previous.name
            : containerui::itemName(spot == kSpotHand ? inventory.slots + kSlotStride * slot
                                               : inventory.offhand);
    }

    const bool wentEmpty = previous.item != nullptr && previous.count > 0
                           && (view.item == nullptr || view.count == 0);
    const bool sameSpot = previous.container == inventory.container && previous.slot == slot;
    const bool ranOut = sameSpot && wentEmpty;
    if (!ranOut) {
        if (wentEmpty) {
            log().info(L"HandRestock: the {} went empty but the holder moved "
                       L"(container {:#x} -> {:#x}, slot {} -> {}), not counting it as used up",
                       (spot == kSpotHand) ? L"hand" : L"offhand",
                       reinterpret_cast<uintptr_t>(previous.container),
                       reinterpret_cast<uintptr_t>(inventory.container), previous.slot, slot);
        }
        return;
    }

    {
        std::lock_guard lock(m_excludedMutex);
        if (!previous.name.empty() && m_excluded.contains(chatcommand::normalizeItem(previous.name))) {
            dropPending(spot, L"the item is excluded");
            return;
        }
    }

    if (Clock::now() < m_ignoreUntil[spot]) {
        dropPending(spot, L"it was moved on purpose, not used up");
        return;
    }

    const Clock::time_point now = Clock::now();
    m_pending[spot] = Pending{};
    m_pending[spot].active = true;
    m_pending[spot].destSlot = slot;
    m_pending[spot].container = inventory.container;
    m_pending[spot].item = previous.item;
    m_pending[spot].aux = previous.aux;
    m_pending[spot].totalBefore = previous.total;
    m_pending[spot].at = now + std::chrono::milliseconds(kSettleMs);
    m_pending[spot].giveUpAt = now + std::chrono::milliseconds(kGiveUpMs);
    const replywait::Mark& refilledAt = m_lastRefillMark[spot];
    m_pending[spot].duringRefill = m_refill[spot].active
        || (refilledAt.ms != 0 && !GameData::instance().replyOverdue(refilledAt, kRecentRefillMs));
}

void HandRestock::updateRefills(const Inventory& inventory)
{
    ++m_viewFrames;
    const GameData& game = GameData::instance();
    const std::uint64_t contents = game.inventoryContents();
    for (int spot = 0; spot < kSpotCount; ++spot) {
        Refill& refill = m_refill[spot];
        if (!refill.active) continue;
        if (contents != refill.contents) {
            refill.contents = contents;
            refill.quietSince = game.replyMark();
            if (refill.contentFrame == 0) refill.contentFrame = m_viewFrames;
        }
        SlotView held;
        const bool heldRead = spot == kSpotHand ? readSlot(inventory.slots, refill.destSlot, held)
                                                : readStackAt(inventory.offhand, held);
        SlotView back;
        const bool backRead = readSlot(inventory.slots, refill.sourceSlot, back);
        const bool handHas = heldRead && held.item == refill.item && held.aux == refill.aux && held.count > 0;
        const bool sourceBack = backRead && back.item == refill.item && back.aux == refill.aux && back.count > 0;
        if (refill.contentFrame != 0 && !handHas && sourceBack) {
            static int logs = 0;
            if (!refill.stale && logs < 40) {
                ++logs;
                log().info(L"HandRestock: the server sent the inventory from before the refill of the {} (slot {} holds it again); "
                           L"waiting for the server to catch up", spot == kSpotHand ? L"hand" : L"offhand", refill.sourceSlot);
            }
            refill.stale = true;
        }
        if (refill.contentFrame != 0 && m_viewFrames - refill.contentFrame >= kConfirmFrames && handHas) {
            refill = Refill{};
        } else if (game.replyOverdue(refill.quietSince, kServerQuietMs)) {
            refill = Refill{};
        }
    }
}

bool HandRestock::itemMovePending() const
{
    for (int spot = 0; spot < kSpotCount; ++spot) {
        if (m_refill[spot].active && m_refill[spot].stale) return true;
    }
    return false;
}

void HandRestock::dropPending(Spot spot, const wchar_t* why)
{
    log().info(L"HandRestock: gave up refilling the {} ({})",
               (spot == kSpotHand) ? L"hand" : L"offhand", why);
    m_pending[spot] = Pending{};
}

void HandRestock::servePending(Spot spot)
{
    if (!m_pending[spot].active) {
        return;
    }

    const Clock::time_point now = Clock::now();
    if (now < m_pending[spot].at) {
        return;
    }
    if (now >= m_pending[spot].giveUpAt) {
        dropPending(spot, L"timed out before it could be sent");
        return;
    }

    if (now < m_nextRefillAt[spot]) {
        return;
    }
    if (m_refill[spot].active) {
        m_pending[spot].giveUpAt = now + std::chrono::milliseconds(kGiveUpMs);
        return;
    }

    const Pending pending = m_pending[spot];

    Inventory inventory;
    if (!resolveClient(inventory)) {
        return;
    }

    if (pending.container != nullptr && inventory.container != pending.container) {
        dropPending(spot, L"your inventory is not the one it was found in (another world?)");
        return;
    }

    if (spot == kSpotHand && inventory.hand != pending.destSlot) {
        dropPending(spot, L"the selected hotbar slot changed while waiting");
        return;
    }
    if (spot == kSpotOffhand && inventory.offhand == nullptr) {
        return;
    }
    if (!emptyEverywhere(spot, pending.destSlot)) {
        dropPending(spot, pending.duringRefill ? L"the server's later inventory update filled it again"
                                               : L"the slot is not empty in every reachable container");
        return;
    }

    const int totalNow = countItem(inventory, pending.item, pending.aux);
    if (totalNow < 0) { do {
        static std::atomic_bool nbFixedTold{false};
        if (!nbFixedTold.exchange(true)) {
            notice::failOnce("HandRestock.itemCount", std::format(L"HandRestock: this refill check was skipped because {} could not be read.", m_countFailure), "HandRestock: this refill check was skipped because inventory or UI item counts could not be read.");
        }
    } while (false); return; }
    bool retry = false;
    if (totalNow >= pending.totalBefore && pending.duringRefill && m_lastRefillSource[spot] >= 0) {
        SlotView back;
        retry = readSlot(inventory.slots, m_lastRefillSource[spot], back) && back.item == pending.item
             && back.aux == pending.aux && back.count > 0;
        if (retry && m_refillRetries[spot] >= kMaxRefillRetries) {
            dropPending(spot, L"the server took the refill back again; not retrying any more");
            return;
        }
    }
    if (totalNow >= pending.totalBefore && !retry) {
        log().info(L"HandRestock: the {} went empty but the total did not drop ({} -> {}), "
                   L"treating it as a move, not a use",
                   (spot == kSpotHand) ? L"hand" : L"offhand", pending.totalBefore, totalNow);
        m_pending[spot] = Pending{};
        return;
    }
    if (retry) {
        log().info(L"HandRestock: the server took the refill of the {} back (slot {} holds it again), sending it again ({} of {})",
                   (spot == kSpotHand) ? L"hand" : L"offhand", m_lastRefillSource[spot], m_refillRetries[spot] + 1,
                   kMaxRefillRetries);
    }

    SlotView wanted;
    wanted.item = pending.item;
    wanted.aux = pending.aux;

    const int keepSlot = (spot == kSpotHand) ? pending.destSlot : inventory.hand;
    const int source = findSource(inventory, wanted, keepSlot);
    if (source < 0) {
        dropPending(spot, L"there is no matching stack left to refill from");
        return;
    }

    SlotView sourceView;
    readSlot(inventory.slots, source, sourceView);

    const int applied = applyRefill(spot, pending.destSlot, source);
    if (applied == 0) {
        m_nextRefillAt[spot] = now + std::chrono::milliseconds(kRetryMs);
        return;
    }

    m_pending[spot] = Pending{};
    m_nextRefillAt[spot] = now + std::chrono::milliseconds(kCooldownMs);
    m_refillRetries[spot] = retry ? m_refillRetries[spot] + 1 : 0;
    m_lastRefillSource[spot] = source;
    const GameData& game = GameData::instance();
    m_lastRefillMark[spot] = game.replyMark();
    m_refill[spot] = Refill{true, spot == kSpotHand ? pending.destSlot : -1, source, pending.item, pending.aux,
                            game.replyMark(), game.inventoryContents(), 0, false};
    SlotView refilled;
    const bool reread = (spot == kSpotHand)
                            ? readSlot(inventory.slots, pending.destSlot, refilled)
                            : readStackAt(inventory.offhand, refilled);
    if (reread) {
        m_last[spot] = HandState{inventory.container, pending.destSlot, refilled.item,
                                 refilled.aux, refilled.count};
        m_last[spot].name=containerui::itemName(spot==kSpotHand ? inventory.slots+kSlotStride*pending.destSlot : inventory.offhand);
    }

    const wchar_t* const where = (spot == kSpotHand) ? L"hand" : L"offhand";

    if (refilled.count == 0) {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("HandRestock.notice793", std::format(L"HandRestock: refilled the {} from slot {} but it still reads empty", where,
                   source), "HandRestock: refilled the hand but it still reads empty");
            }
        } while (false);
        return;
    }

    static int logs2 = 0;
    if (logs2 < 200) {
        ++logs2;
        log().success(L"HandRestock: the {} ran out, refilled from slot {} (x{})", where, source,
                      sourceView.count);
    }
}

bool HandRestock::emptyEverywhere(Spot spot, int destSlot) const
{
    Own own;
    if (!resolveOwn(own, true)) {
        return false;
    }
    const Inventory* const inventories[2] = {&own.client, own.haveServer ? &own.server : nullptr};
    int seen = 0;
    for (const Inventory* const one : inventories) {
        if (one == nullptr) {
            continue;
        }
        const Inventory& inventory = *one;
        SlotView view;
        if (spot == kSpotHand) {
            if (!readSlot(inventory.slots, destSlot, view)) {
                return false;
            }
        } else {
            if (inventory.offhand == nullptr) {
                continue;
            }
            if (!readStackAt(inventory.offhand, view)) {
                return false;
            }
        }
        if (view.item != nullptr && view.count > 0) {
            return false;
        }
        ++seen;
    }
    return seen > 0;
}

bool HandRestock::forEachInventoryStack(const std::function<void(const void*, int)>& fn) const
{
    if (!fn) return false;
    Inventory inventory;
    if (!resolveClient(inventory) || inventory.slots == nullptr) return false;
    bool complete = true;
    for (int slot = 0; slot < kSlotCount; ++slot) {
        SlotView view;
        if (!readSlot(inventory.slots, slot, view)) { complete = false; continue; }
        if (view.item != nullptr && view.count > 0)
            fn(inventory.slots + kSlotStride * slot, static_cast<int>(view.count));
    }
    if (inventory.offhand != nullptr) {
        SlotView view;
        if (!readStackAt(inventory.offhand, view)) complete = false;
        else if (view.item != nullptr && view.count > 0)
            fn(inventory.offhand, static_cast<int>(view.count));
    }
    return complete;
}

const void* HandRestock::heldStack() const
{
    Inventory inventory;
    SlotView view;
    if (!resolveClient(inventory) || inventory.hand < 0 || inventory.hand >= kHotbarSlots
        || !readSlot(inventory.slots, inventory.hand, view) || !view.item || view.count == 0) return nullptr;
    return inventory.slots + kSlotStride * inventory.hand;
}
bool HandRestock::heldStackIdentity(const void* stack, std::int32_t& netId) const
{
    const void* const held = heldStack();
    if (!stack || !held) return false;
    SlotView view;
    SlotView heldView;
    if (!readStackAt(static_cast<const std::byte*>(stack), view) || view.netTag != 0 || view.netValue <= 0
        || !readStackAt(static_cast<const std::byte*>(held), heldView)) return false;
    if (view.item != heldView.item || view.aux != heldView.aux || heldView.netTag != 0
        || view.netValue != heldView.netValue) return false;
    netId = view.netValue;
    return true;
}

HandRestock::PickResult HandRestock::selectItem(const std::string& name, unsigned allowedSlots)
{
    if (name.empty()) return PickResult::Unavailable;
    Inventory inventory;
    if (!resolveClient(inventory)) return PickResult::Unavailable;
    unsigned emptyHotbar = 0;
    for (int slot = 0; slot < kSlotCount; ++slot) {
        SlotView view;
        if (!readSlot(inventory.slots, slot, view)) return PickResult::Unavailable;
        if (!view.item || view.count == 0) {
            if (slot < kHotbarSlots) emptyHotbar |= 1u << slot;
            continue;
        }
        if (containerui::itemName(inventory.slots + kSlotStride * slot) != name) continue;
        if (slot < kHotbarSlots)
            return AutoTool::instance().selectHotbarSlot(slot) ? PickResult::Selected : PickResult::Unavailable;
        const int dest = easyplace::pickTargetSlot(allowedSlots, inventory.hand, emptyHotbar);
        if (dest < 0) return PickResult::NoSlot;
        if (dest != inventory.hand && !AutoTool::instance().selectHotbarSlot(dest)) return PickResult::Unavailable;
        noteDeliberateMove();
        if (applyRefill(kSpotHand, dest, slot) == 0) return PickResult::Unavailable;
        return PickResult::Pending;
    }
    return PickResult::Missing;
}

int HandRestock::countItem(const Inventory& inventory, void* item, std::uint16_t aux) const
{
    if (item == nullptr) {
        return 0;
    }

    int total = 0;
    for (int slot = 0; slot < kSlotCount; ++slot) {
        SlotView view;
        if (!readSlot(inventory.slots, slot, view)) {
            m_countFailure = L"an inventory slot";
            return -1;
        }
        if (view.item == item && view.aux == aux) {
            total += view.count;
        }
    }

    SlotView offhandView;
    if (inventory.offhand == nullptr || !readStackAt(inventory.offhand, offhandView)) {
        m_countFailure = L"the offhand";
        return -1;
    }
    if (offhandView.item == item && offhandView.aux == aux) {
        total += offhandView.count;
    }

    const int ui = countUiItems(inventory, item, aux);
    if (ui < 0) return -1;
    total += ui;
    return total;
}

int HandRestock::countUiItems(const Inventory& inventory, void* item, std::uint16_t aux) const
{
    if (inventory.player == nullptr) {
        m_countFailure = L"the UI slots (no player)";
        return -1;
    }

    auto* const base = static_cast<std::byte*>(inventory.player);
    void* first = nullptr;
    void* last = nullptr;
    if (!readPointerGuarded(base + kUiSlotsFirstOffset, first)
        || !readPointerGuarded(base + kUiSlotsLastOffset, last)) {
        m_countFailure = L"the UI slots (pointers)";
        return -1;
    }
    if (first == last) {
        return 0;
    }
    if (first == nullptr || last == nullptr) {
        m_countFailure = L"the UI slots (one end is null)";
        return -1;
    }

    const auto span = static_cast<std::byte*>(last) - static_cast<std::byte*>(first);
    if (span < 0 || (span % kSlotStride) != 0) {
        m_countFailure = L"the UI slots (span)";
        return -1;
    }
    const auto count = span / kSlotStride;
    if (count > kUiSlotLimit) {
        m_countFailure = L"the UI slots (too many)";
        return -1;
    }

    int total = 0;
    for (std::ptrdiff_t i = 0; i < count; ++i) {
        SlotView view;
        if (!readStackAt(static_cast<std::byte*>(first) + kSlotStride * i, view)) {
            m_countFailure = L"a UI slot";
            return -1;
        }
        if (view.item == item && view.aux == aux) {
            total += view.count;
        }
    }
    return total;
}

int HandRestock::findSource(const Inventory& inventory, const SlotView& wanted,
                            int keepSlot) const
{
    if (wanted.item == nullptr) {
        return -1;
    }

    const auto matches = [&](const SlotView& view) {
        return view.item == wanted.item && view.aux == wanted.aux && view.count > 0;
    };

    for (int slot = kHotbarSlots; slot < kSlotCount; ++slot) {
        SlotView view;
        if (readSlot(inventory.slots, slot, view) && matches(view)) {
            return slot;
        }
    }

    for (int slot = 0; slot < kHotbarSlots; ++slot) {
        if (slot == keepSlot) {
            continue;
        }
        SlotView view;
        if (readSlot(inventory.slots, slot, view) && matches(view)) {
            return slot;
        }
    }
    return -1;
}

bool HandRestock::looksLikeInventory(std::byte* slots, bool* faulted) const
{
    if (faulted != nullptr) {
        *faulted = false;
    }
    if (!memory::plausiblePointer(slots)) {
        if (faulted != nullptr && slots != nullptr) {
            *faulted = true;
        }
        return false;
    }

    void* first = nullptr;
    if (!readPointerGuarded(slots, first)) {
        if (faulted != nullptr) {
            *faulted = true;
        }
        return false;
    }
    if (!mainModule().contains(first)) {
        return false;
    }

    for (int slot = 1; slot < kSlotCount; ++slot) {
        void* value = nullptr;
        if (!readPointerGuarded(slots + kSlotStride * slot, value)) {
            if (faulted != nullptr) {
                *faulted = true;
            }
            return false;
        }
        if (value != first) {
            return false;
        }
    }
    return true;
}

bool HandRestock::readStackAt(const std::byte* stack, SlotView& out) const
{
    if (stack == nullptr) {
        return false;
    }

    SlotView view;
    if (!readPointerGuarded(stack, view.vtable)
        || !readPointerGuarded(stack + kItemOffset, view.item)
        || !readPointerGuarded(stack + kBlockOffset, view.block)
        || !readU16Guarded(stack + kAuxOffset, view.aux)
        || !readU8Guarded(stack + kCountOffset, view.count)
        || !readIntGuarded(stack + kNetValueOffset, view.netValue)
        || !readU8Guarded(stack + kNetTagOffset, view.netTag)) {
        return false;
    }
    out = view;
    return true;
}

bool HandRestock::readSlot(std::byte* slots, int index, SlotView& out) const
{
    if (slots == nullptr || index < 0 || index >= kSlotCount) {
        return false;
    }
    return readStackAt(slots + kSlotStride * index, out);
}

bool HandRestock::alreadyChecked(void* holder, void* container, std::byte* slots) const
{
    for (const Checked& one : m_checked) {
        if (one.holder == holder && one.container == container && one.slots == slots) {
            return true;
        }
    }
    return false;
}

void HandRestock::rememberChecked(void* holder, void* container, std::byte* slots) const
{
    for (Checked& one : m_checked) {
        if (one.holder == holder) {
            one = Checked{holder, container, slots};
            return;
        }
    }
    m_checked[m_checkedNext] = Checked{holder, container, slots};
    m_checkedNext = (m_checkedNext + 1) % std::size(m_checked);
}

bool HandRestock::resolve(void* holder, Inventory& out, bool* faulted) const
{
    if (faulted != nullptr) {
        *faulted = false;
    }
    if (holder == nullptr) {
        return false;
    }
    const memory::ExpectFaults expect;
    const auto fault = [faulted] {
        if (faulted != nullptr) {
            *faulted = true;
        }
        return false;
    };

    auto* const base = static_cast<std::byte*>(holder);

    int hand = -1;
    if (!readIntGuarded(base + kSelectedSlotOffset, hand)) {
        return fault();
    }
    if (hand < 0 || hand >= kHotbarSlots) {
        return false;
    }

    void* container = nullptr;
    if (!readPointerGuarded(base + kContainerOffset, container)) {
        return fault();
    }
    if (container == nullptr) {
        return false;
    }
    if (!memory::plausiblePointer(container)) {
        return fault();
    }

    void* slots = nullptr;
    if (!readPointerGuarded(static_cast<std::byte*>(container) + kSlotsOffset, slots)) {
        return fault();
    }
    if (slots == nullptr) {
        return false;
    }
    if (!memory::plausiblePointer(slots)) {
        return fault();
    }

    auto* const array = static_cast<std::byte*>(slots);

    if (!alreadyChecked(holder, container, array)) {
        bool unreadable = false;
        if (!looksLikeInventory(array, &unreadable)) {
            return unreadable ? fault() : false;
        }
        rememberChecked(holder, container, array);
    }

    out = Inventory{};
    out.holder = holder;
    out.container = container;
    out.slots = array;
    out.hand = hand;

    void* player = nullptr;
    if (!readPointerGuarded(static_cast<std::byte*>(container) + kPlayerOffset, player)
        || !memory::plausiblePointer(player)) {
        return false;
    }

    out.playerRaw = player;

    auto* const playerBytes = static_cast<std::byte*>(player);
    SlotView selectedView;
    SlotView mainhandView;
    SlotView offhandView;
    if (!readSlot(array, hand, selectedView)
        || !readStackAt(playerBytes + kMainhandOffset, mainhandView)
        || !readStackAt(playerBytes + kOffhandOffset, offhandView)) {
        return false;
    }
    if (mainhandView.vtable != selectedView.vtable || offhandView.vtable != selectedView.vtable) {
        return false;
    }
    const bool linked = m_inventoryDisp != 0 && holderOfPlayer(player) == holder;
    const bool oneSideEmpty = (mainhandView.item == nullptr || mainhandView.count == 0)
                              != (selectedView.item == nullptr || selectedView.count == 0);
    if (!linked && !oneSideEmpty
        && (mainhandView.item != selectedView.item || mainhandView.netValue != selectedView.netValue)) {
        return false;
    }

    out.player = player;
    out.offhand = playerBytes + kOffhandOffset;
    return true;
}

bool HandRestock::knownNotLocalPlayer(void* player) const
{
    void* vtable = nullptr;
    void* const local = localPlayerVtable();
    return player != nullptr && local != nullptr && readPointerGuarded(player, vtable) && vtable != nullptr && vtable != local;
}

bool HandRestock::isClientSidePlayer(void* player) const
{
    if (player == nullptr) {
        return false;
    }
    void* vtable = nullptr;
    if (!readPointerGuarded(player, vtable) || vtable == nullptr) {
        return false;
    }
    void* const local = localPlayerVtable();
    return local != nullptr && vtable == local;
}

void* HandRestock::localPlayerVtable() const
{
    return m_localPlayerVtable.load(std::memory_order_acquire);
}

bool HandRestock::holderIsLocal(void* holder) const
{
    void* const local = localPlayerVtable();
    if (holder == nullptr || local == nullptr) {
        return false;
    }
    void* container = nullptr;
    void* player = nullptr;
    void* vtable = nullptr;
    return memory::plausiblePointer(holder)
           && readPointerGuarded(static_cast<std::byte*>(holder) + kContainerOffset, container)
           && memory::plausiblePointer(container)
           && readPointerGuarded(static_cast<std::byte*>(container) + kPlayerOffset, player)
           && memory::plausiblePointer(player) && readPointerGuarded(player, vtable) && vtable == local;
}

void* HandRestock::holderOfPlayer(void* player) const
{
    if (player == nullptr || m_inventoryDisp == 0) {
        return nullptr;
    }
    if (playerFaulted(player)) {
        return nullptr;
    }
    void* holder = nullptr;
    if (!memory::plausiblePointer(player)) {
        return nullptr;
    }
    if (!readPointerGuarded(static_cast<std::byte*>(player) + m_inventoryDisp, holder)) {
        notePlayerFaulted(player);
        return nullptr;
    }
    if (!memory::plausiblePointer(holder)) {
        return nullptr;
    }
    return holder;
}

bool HandRestock::playerFaulted(void* player) const
{
    const unsigned long long serial = GameData::instance().playerSerial();
    const unsigned long long now = GetTickCount64();
    for (const FaultedPlayer& one : m_faultedPlayers) {
        if (one.player.load(std::memory_order_acquire) == player && one.serial.load(std::memory_order_acquire) == serial
            && now - one.at.load(std::memory_order_acquire) < kFaultedPlayerForgetMs) {
            return true;
        }
    }
    return false;
}

void HandRestock::notePlayerFaulted(void* player) const
{
    if (player == nullptr) {
        return;
    }
    const unsigned long long serial = GameData::instance().playerSerial();
    FaultedPlayer& one = m_faultedPlayers[m_faultedPlayerNext.fetch_add(1, std::memory_order_relaxed) % 2];
    one.serial.store(serial, std::memory_order_release);
    one.at.store(GetTickCount64(), std::memory_order_release);
    one.player.store(player, std::memory_order_release);
}

bool HandRestock::resolveOwn(Own& out, bool wantServer) const
{
    out = Own{};

    if (localPlayerVtable() == nullptr || m_swapSlots == nullptr) {
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("HandRestock.identity", L"HandRestock: refilling stopped because LocalPlayer verification or swapSlots is unavailable.", "HandRestock: refilling stopped because LocalPlayer verification or swapSlots is unavailable.");
            }
        } while (false);
        return false;
    }

    const auto tryClient = [this, &out](void* holder, void* expectedPlayer, bool* faultedOut) {
        if (holder == nullptr || holder == m_faultedHolder.load(std::memory_order_acquire)) {
            return false;
        }
        Inventory inventory;
        bool faulted = false;
        if (!resolve(holder, inventory, &faulted)) {
            if (faultedOut != nullptr) {
                *faultedOut = faulted;
            }
            return false;
        }
        const bool client = isClientSidePlayer(inventory.playerRaw);
        if (!client || (expectedPlayer != nullptr && inventory.playerRaw != expectedPlayer)) {
            return false;
        }
        out.client = inventory;
        out.haveClient = true;
        return true;
    };
    if (void* const gamePlayer = GameData::instance().player(); gamePlayer != nullptr && gamePlayer != m_lastGamePlayer) {
        void* const holder = holderOfPlayer(gamePlayer);
        bool faulted = false;
        if (tryClient(holder, gamePlayer, &faulted)) {
            m_lastGamePlayer = gamePlayer;
            if (m_clientHolder.exchange(holder, std::memory_order_acq_rel) != holder) {
                m_faultedHolder.store(nullptr, std::memory_order_release);
            }
            m_holders.forget(holder);
            out = Own{};
        } else if (faulted) {
            notePlayerFaulted(gamePlayer);
        }
    }
    void* const seat = m_clientHolder.load(std::memory_order_acquire);
    bool seatFaulted = false;
    if (!tryClient(seat, nullptr, &seatFaulted)) {
        void* const player = GameData::instance().player();
        void* found = nullptr;
        bool gameFaulted = false;
        if (void* const holder = holderOfPlayer(player); tryClient(holder, player, &gameFaulted)) {
            found = holder;
        } else {
            if (gameFaulted) {
                notePlayerFaulted(player);
            }
            void* holders[HolderTable::kCapacity] = {};
            const std::size_t count = m_holders.snapshot(holders, HolderTable::kCapacity);
            for (std::size_t i = 0; i < count && found == nullptr; ++i) {
                bool faulted = false;
                if (tryClient(holders[i], nullptr, &faulted)) {
                    found = holders[i];
                } else if (faulted) {
                    m_holders.forget(holders[i]);
                }
            }
        }
        if (found != nullptr || seatFaulted) {
            void* expected = seat;
            m_clientHolder.compare_exchange_strong(expected, found, std::memory_order_acq_rel);
        }
        if (found != nullptr) {
            m_holders.forget(found);
        }
    }
    if (!out.haveClient) {
        return false;
    }
    if (!wantServer) {
        return true;
    }

    std::int32_t mine[kSlotCount] = {};
    for (int slot = 0; slot < kSlotCount; ++slot) {
        SlotView view;
        if (readSlot(out.client.slots, slot, view) && view.item != nullptr && view.count > 0 && view.netTag == 0) {
            mine[slot] = view.netValue;
        }
    }
    const auto tryServer = [this, &out, &mine](void* holder) {
        if (holder == nullptr || holder == out.client.holder) {
            return false;
        }
        Inventory inventory;
        bool faulted = false;
        if (!resolve(holder, inventory, &faulted)) {
            if (faulted) {
                m_holders.forget(holder);
            }
            return false;
        }
        if (inventory.container == out.client.container || isClientSidePlayer(inventory.playerRaw)) {
            return false;
        }
        const GameData& game = GameData::instance();
        if (!game.knowsServerPlayer() || !game.isServerPlayer(inventory.playerRaw)) {
            return false;
        }
        if (m_inventoryDisp != 0 && holderOfPlayer(inventory.playerRaw) != holder) {
            return false;
        }
        std::int32_t theirs[kSlotCount] = {};
        for (int slot = 0; slot < kSlotCount; ++slot) {
            SlotView view;
            if (readSlot(inventory.slots, slot, view) && view.item != nullptr && view.count > 0 && view.netTag == 0) {
                theirs[slot] = view.netValue;
            }
        }
        if (!compareNetIds(mine, theirs, kSlotCount).sameOwner()) {
            return false;
        }
        out.server = inventory;
        out.haveServer = true;
        return true;
    };
    if (!tryServer(holderOfPlayer(GameData::instance().playerAlt()))) {
        void* holders[HolderTable::kCapacity] = {};
        const std::size_t count = m_holders.snapshot(holders, HolderTable::kCapacity);
        for (std::size_t i = 0; i < count; ++i) {
            if (tryServer(holders[i])) {
                break;
            }
        }
        if (count > 0 && !m_loggedForeign) {
            m_loggedForeign = true;
            log().info(L"HandRestock: {} other slot holder(s) seen (other players, or the server-side copy in a local "
                       L"world); only your own inventory is used",
                       count);
        }
    }
    if (m_loggedServerCopy != (out.haveServer ? 1 : 0) && m_serverCopyLogs < 6) {
        m_loggedServerCopy = out.haveServer ? 1 : 0;
        ++m_serverCopyLogs;
        log().info(L"HandRestock: {}",
                   out.haveServer ? L"found the server-side copy of your inventory (local world)"
                                  : L"no server-side copy of your inventory (a remote server, or it could not be matched)");
    }
    return true;
}

int HandRestock::applyLegacyRefill(const Inventory& inventory, Spot spot, int destSlot, int sourceSlot)
{
    void* player = inventory.player;
    if (player == nullptr && inventory.playerRaw != nullptr && isClientSidePlayer(inventory.playerRaw)) {
        player = inventory.playerRaw;
    }
    if (player == nullptr) {
        return 0;
    }
    LegacyTransaction& legacy = LegacyTransaction::instance();
    if (!legacy.available()) {
        notice::failOnce("HandRestock.legacy",
                         L"HandRestock: the legacy inventory path is unavailable, so refilling on a server is off",
                         "HandRestock cannot refill on this server: the legacy inventory path is unavailable");
        return 0;
    }
    std::byte* const sourceStack = inventory.slots + kSlotStride * sourceSlot;
    const bool sent =
        (spot == kSpotOffhand)
            ? legacy.swap(player, LegacyTransaction::inventorySlot(sourceSlot, sourceStack),
                          LegacyTransaction::offhand(inventory.offhand))
            : legacy.swap(player, LegacyTransaction::inventorySlot(sourceSlot, sourceStack),
                          LegacyTransaction::inventorySlot(destSlot, inventory.slots + kSlotStride * destSlot));
    if (!sent) {
        if (!m_warnedNoRequest) {
            m_warnedNoRequest = true;
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("HandRestock.notice1487", std::format(L"HandRestock: could not send the legacy refill for the {}",
                       (spot == kSpotHand) ? L"hand" : L"offhand"), "HandRestock: the refill request could not be sent.");
                }
            } while (false);
        }
        return 0;
    }
    m_warnedNoRequest = false;
    InventoryResync::instance().markStale();
    if (!predictRefill(inventory, spot, destSlot, sourceSlot)) {
        if (!m_warnedNoPredict) {
            m_warnedNoPredict = true;
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("HandRestock.notice1498", std::format(L"HandRestock: the legacy refill for the {} went out but the client side could not be "
                       L"updated, the server will resend the inventory",
                       (spot == kSpotHand) ? L"hand" : L"offhand"), "HandRestock: client prediction failed after sending the refill; waiting for inventory resync.");
                }
            } while (false);
        }
        return 1;
    }
    m_warnedNoPredict = false;
    static int logs = 0;
    if (logs < 40) {
        ++logs;
        log().info(L"HandRestock: moved slot {} to the {} through the legacy path", sourceSlot,
                   (spot == kSpotHand) ? L"hand" : L"offhand");
    }
    return 1;
}

bool HandRestock::clientInventory(ClientInventory& out) const
{
    Inventory inventory;
    if (!resolveClient(inventory) || inventory.slots == nullptr) return false;
    out = ClientInventory{};
    out.slots = inventory.slots;
    out.hand = inventory.hand;
    out.player = inventory.player;
    if (out.player == nullptr && inventory.playerRaw != nullptr && isClientSidePlayer(inventory.playerRaw)) {
        out.player = inventory.playerRaw;
    }
    if (out.player == nullptr) return false;
    auto* const player = static_cast<std::byte*>(out.player);
    out.offhand = inventory.offhand != nullptr ? inventory.offhand : player + kOffhandOffset;
    out.mainhand = player + kMainhandOffset;
    return true;
}

bool HandRestock::resolveClient(Inventory& out) const
{
    Own own;
    if (!resolveOwn(own, false)) {
        return false;
    }
    out = own.client;
    return true;
}

void HandRestock::ownHolders(void*& client, void*& server) const
{
    client = nullptr;
    server = nullptr;
    Own own;
    if (!resolveOwn(own, true)) {
        return;
    }
    client = own.client.holder;
    server = own.haveServer ? own.server.holder : nullptr;
}

void* HandRestock::ownClientHolder() const
{
    Own own;
    return resolveOwn(own, false) ? own.client.holder : nullptr;
}

bool HandRestock::predictRefill(const Inventory& inventory, Spot spot, int destSlot,
                                int sourceSlot)
{
    if (spot == kSpotOffhand) {
        if (inventory.offhand == nullptr) {
            return false;
        }
        if (!ItemStackOps::instance().swap(inventory.slots + kSlotStride * sourceSlot,
                                           inventory.offhand)) {
            return false;
        }
        notifyRefilled(inventory.container, -1, sourceSlot);
        return true;
    }

    if (m_swapSlots == nullptr) {
        return false;
    }

    const void* faultPc = nullptr;
    const void* faultAddress = nullptr;
    if (callSwapGuarded(reinterpret_cast<SwapSlotsRaw>(m_swapSlots), inventory.container, destSlot,
                        sourceSlot, &faultPc, &faultAddress)) {
        notifyRefilled(inventory.container, destSlot, sourceSlot);
        return true;
    }

    const ModuleRange& module = mainModule();
    const auto rva = module.contains(faultPc)
                         ? static_cast<size_t>(static_cast<const std::byte*>(faultPc) - module.base)
                         : 0;
    do {
        static std::atomic_bool nbTold{false};
        if (!nbTold.exchange(true)) {
            notice::failOnce("HandRestock.notice1605", std::format(L"HandRestock: swapSlots faulted (pc rva {:#x}, touched {:#x}), dropping the holder",
                rva, reinterpret_cast<uintptr_t>(faultAddress)), "HandRestock: swapping slots faulted; the slot holder was dropped");
        }
    } while (false);

    m_holders.forget(inventory.holder);
    m_faultedHolder.store(inventory.holder, std::memory_order_release);
    void* expected = inventory.holder;
    m_clientHolder.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    return false;
}

void HandRestock::notifyRefilled(void* container, int destSlot, int sourceSlot)
{
    if (container == nullptr) {
        return;
    }
    if (destSlot >= 0) {
        ItemStackOps::instance().notifySlotChanged(container, destSlot);
    }
    if (sourceSlot >= 0) {
        ItemStackOps::instance().notifySlotChanged(container, sourceSlot);
    }
}

int HandRestock::applyRefill(Spot spot, int destSlot, int sourceSlot)
{
    Inventory inventory;
    if (!resolveClient(inventory)) {
        return 0;
    }
    if (spot == kSpotOffhand && inventory.offhand == nullptr) {
        return 0;
    }
    return applyLegacyRefill(inventory, spot, destSlot, sourceSlot);
}

}
