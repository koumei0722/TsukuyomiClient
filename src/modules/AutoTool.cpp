#include <format>
#include <atomic>
#include "modules/AutoTool.h"
#include "input/GameButtons.h"

#include "config/Config.h"
#include "config/WriteSwitches.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "game/ContainerUi.h"
#include "game/LookPlacement.h"
#include "game/GameData.h"
#include "hooks/Detours.h"
#include "input/Foreground.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "modules/AutoToolLogic.h"
#include "modules/HandRestock.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <vector>

namespace tsukuyomi {

namespace {

constexpr int kSlotCount = 9;
constexpr ptrdiff_t kSelectedSlotOffset = 0x10;
constexpr ptrdiff_t kSlotStride = 0x98;

int accessViolationFilter(unsigned long code)
{
    return (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR)
               ? EXCEPTION_EXECUTE_HANDLER
               : EXCEPTION_CONTINUE_SEARCH;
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

bool writeIntGuarded(void* address, int value)
{
    __try {
        *static_cast<int*>(address) = value;
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

bool readByteGuarded(const void* address, unsigned char& value)
{
    __try {
        value = *static_cast<const unsigned char*>(address);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

bool probeSlotSpeeds(void** itemSlot, std::byte* slotZero, void* savedItem, void* rcx, void* rdx, void* r8, void* r9, float* speeds)
{
    __try {
        for (int slot = 0; slot < kSlotCount; ++slot) {
            *itemSlot = slotZero + kSlotStride * slot;
            speeds[slot] = hooks::callGetDestroySpeed(rcx, rdx, r8, r9);
        }
        *itemSlot = savedItem;
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        *itemSlot = savedItem;
        return false;
    }
}

void readTiedSilkTouch(const std::byte* slots, const float* speeds, bool* silk)
{
    const float best = autotool::fastestSpeed(speeds, kSlotCount);
    int tied = 0;
    for (int slot = 0; slot < kSlotCount; ++slot) {
        tied += autotool::isFastest(speeds[slot], best) ? 1 : 0;
    }
    if (tied < 2) {
        return;
    }
    for (int slot = 0; slot < kSlotCount; ++slot) {
        if (!autotool::isFastest(speeds[slot], best)) {
            continue;
        }
        int level = 0;
        if (!containerui::enchantLevel(slots + kSlotStride * slot, autotool::kSilkTouchEnchantId, level)) {
            notice::failOnce("AutoTool.silkTouch", L"AutoTool: the enchantments of a hotbar item could not be read; "
                             L"Prefer Silk Touch is skipped for that item",
                             "AutoTool: Prefer Silk Touch could not read the enchantments of a hotbar item");
            continue;
        }
        silk[slot] = level > 0;
    }
}

struct DamageParams {
    float base = 0.0f;
    bool attribute = false;
    bool item = true;
    bool enchant = true;
    bool effects = false;
};
static_assert(sizeof(DamageParams) == 8);

using DamageCalcFn = float(__fastcall*)(void* attacker, void* target, const DamageParams* params);

bool probeSlotDamages(void* calc, int* selected, int current, void* attacker, void* target, float* damages)
{
    const DamageParams params;
    __try {
        for (int slot = 0; slot < kSlotCount; ++slot) {
            *selected = slot;
            damages[slot] = reinterpret_cast<DamageCalcFn>(calc)(attacker, target, &params);
        }
        *selected = current;
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        *selected = current;
        return false;
    }
}

bool destroyTransactionGuarded(void* tx)
{
    __try {
        void** const vt = *static_cast<void***>(tx);
        using DeleteFn = void(__fastcall*)(void*, int);
        reinterpret_cast<DeleteFn>(vt[0])(tx, 1);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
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

bool readSlotValue(void* holder, int& slot)
{
    if (holder == nullptr) {
        return false;
    }
    const void* const field = static_cast<const std::byte*>(holder) + kSelectedSlotOffset;
    int value = -1;
    if (!readIntGuarded(field, value)) {
        return false;
    }
    if (value < 0 || value >= kSlotCount) {
        return false;
    }
    slot = value;
    return true;
}

}

bool AutoTool::looksLikeSlotArray(const std::byte* slotZero, bool* faulted)
{
    if (faulted != nullptr) {
        *faulted = false;
    }
    if (!memory::plausiblePointer(slotZero)) {
        if (faulted != nullptr && slotZero != nullptr) {
            *faulted = true;
        }
        return false;
    }

    void* first = nullptr;
    if (!readPointerGuarded(slotZero, first)) {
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
        if (!readPointerGuarded(slotZero + kSlotStride * slot, value)) {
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

void AutoTool::trackHolder(void* holder)
{
    if (holder == nullptr) {
        return;
    }
    const std::lock_guard<std::mutex> lock(m_holdersMutex);
    const unsigned long long seq = ++m_holderSeq;
    for (Tracked& one : m_holders) {
        if (one.holder == holder) {
            one.seenAt = seq;
            return;
        }
    }
    Tracked* victim = &m_holders[0];
    for (Tracked& one : m_holders) {
        if (one.holder == nullptr) {
            victim = &one;
            break;
        }
        if (one.seenAt < victim->seenAt) {
            victim = &one;
        }
    }
    victim->holder = holder;
    victim->seenAt = seq;
}

void AutoTool::forgetHolder(void* holder)
{
    if (holder == nullptr) {
        return;
    }
    {
        const std::lock_guard<std::mutex> lock(m_holdersMutex);
        for (Tracked& one : m_holders) {
            if (one.holder == holder) {
                one.holder = nullptr;
                one.seenAt = 0;
            }
        }
    }
    void* expected = holder;
    m_owner.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

std::size_t AutoTool::snapshotHolders(void** out, std::size_t capacity)
{
    Tracked copy[kHolderSlots];
    {
        const std::lock_guard<std::mutex> lock(m_holdersMutex);
        std::copy(std::begin(m_holders), std::end(m_holders), std::begin(copy));
    }
    std::sort(std::begin(copy), std::end(copy),
              [](const Tracked& a, const Tracked& b) { return a.seenAt > b.seenAt; });
    std::size_t count = 0;
    for (const Tracked& one : copy) {
        if (one.holder != nullptr && count < capacity) {
            out[count++] = one.holder;
        }
    }
    return count;
}

void* AutoTool::playerOfHolder(void* holder)
{
    void* container = nullptr;
    void* player = nullptr;
    if (!memory::plausiblePointer(holder)
        || !readPointerGuarded(static_cast<std::byte*>(holder) + kContainerOffset, container)
        || !memory::plausiblePointer(container)
        || !readPointerGuarded(static_cast<std::byte*>(container) + kContainerPlayerOffset, player)) {
        return nullptr;
    }
    return player;
}

bool AutoTool::canTellLive() const
{
    const std::ptrdiff_t inventory = m_attack.inventory;
    return m_attack.localPlayerVtable != nullptr && GameData::instance().knowsServerPlayer() && inventory > 0x100
           && inventory < 0x4000 && inventory % 8 == 0;
}

std::byte* AutoTool::contextPlayer(void* context, int* side) const
{
    if (side != nullptr) {
        *side = 0;
    }
    void* field = nullptr;
    if (!canTellLive() || !memory::plausiblePointer(context) || !readPointerGuarded(context, field)
        || !memory::plausiblePointer(field)) {
        return nullptr;
    }
    auto* const player = static_cast<std::byte*>(field) - kContextPlayerOffset;
    void* vtable = nullptr;
    if (!readPointerGuarded(player, vtable)) {
        return nullptr;
    }
    const int kind = vtable == m_attack.localPlayerVtable ? 1 : (GameData::instance().isServerPlayer(player) ? 2 : 0);
    if (kind == 0) {
        return nullptr;
    }
    if (side != nullptr) {
        *side = kind;
    }
    return player;
}

bool AutoTool::speedQueryIsForeign(void* context)
{
    int side = 0;
    std::byte* const player = contextPlayer(context, &side);
    if (player == nullptr) {
        restoreSlot();
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("AutoTool.context", L"AutoTool: this attack will not switch tools because its player context could not be verified.", "AutoTool: this attack will not switch tools because its player context could not be verified.");
            }
        } while (false);
        return true;
    }
    if (side != 2) {
        return false;
    }
    void* holder = nullptr;
    void* const own = m_ownClient.load(std::memory_order_acquire);
    std::byte* mine = nullptr;
    std::byte* theirs = nullptr;
    if (own == nullptr || !readPointerGuarded(player + m_attack.inventory, holder)
        || !resolveSlots(own, mine) || !resolveSlots(holder, theirs)) {
        return true;
    }
    std::int32_t a[kInventorySlots] = {};
    std::int32_t b[kInventorySlots] = {};
    if (!readServerNetIds(mine, a) || !readServerNetIds(theirs, b)) {
        return true;
    }
    return !compareNetIds(a, b, kInventorySlots).sameOwner();
}

bool AutoTool::readServerNetIds(const std::byte* slots, std::int32_t* out)
{
    for (int slot = 0; slot < kInventorySlots; ++slot) {
        const std::byte* const stack = slots + kSlotStride * slot;
        void* item = nullptr;
        unsigned char count = 0;
        unsigned char tag = 0xFF;
        int value = 0;
        if (!readPointerGuarded(stack + kItemOffset, item) || !readByteGuarded(stack + kCountOffset, count)
            || !readByteGuarded(stack + kNetTagOffset, tag) || !readIntGuarded(stack + kNetValueOffset, value)) {
            return false;
        }
        out[slot] = (item != nullptr && count > 0 && tag == 0) ? value : 0;
    }
    return true;
}

bool AutoTool::holderIsLive(void* holder, int* side) const
{
    if (side != nullptr) {
        *side = 0;
    }
    if (!canTellLive()) {
        return false;
    }
    const void* const localVtable = m_attack.localPlayerVtable;
    const std::ptrdiff_t inventory = m_attack.inventory;
    const GameData& game = GameData::instance();
    void* const player = playerOfHolder(holder);
    void* vtable = nullptr;
    void* back = nullptr;
    if (!memory::plausiblePointer(player) || !readPointerGuarded(player, vtable)) {
        return false;
    }
    const int kind = vtable == localVtable ? 1 : (game.isServerPlayer(player) ? 2 : 0);
    if (kind == 0 || !readPointerGuarded(static_cast<std::byte*>(player) + inventory, back) || back != holder) {
        return false;
    }
    if (side != nullptr) {
        *side = kind;
    }
    return true;
}

bool AutoTool::resolveSlots(void* holder, std::byte*& slots, bool* faulted)
{
    bool dummy = false;
    bool& bad = faulted != nullptr ? *faulted : dummy;
    bad = false;
    if (holder == nullptr) {
        return false;
    }
    void* container = nullptr;
    if (!readPointerGuarded(static_cast<std::byte*>(holder) + kContainerOffset, container)) {
        bad = true;
        return false;
    }
    if (container == nullptr) {
        return false;
    }
    if (!memory::plausiblePointer(container)) {
        bad = true;
        return false;
    }
    void* head = nullptr;
    if (!readPointerGuarded(static_cast<std::byte*>(container) + kSlotsOffset, head)) {
        bad = true;
        return false;
    }
    if (head == nullptr) {
        return false;
    }
    auto* const array = static_cast<std::byte*>(head);
    if (!looksLikeSlotArray(array, &bad)) {
        return false;
    }
    slots = array;
    return true;
}

bool AutoTool::findOwner(void* item, Owner& out)
{
    if (item == nullptr) {
        return false;
    }
    void* candidates[kHolderSlots + 2] = {};
    std::size_t count = 0;
    const auto add = [&candidates, &count](void* holder) {
        if (holder == nullptr) {
            return;
        }
        for (std::size_t i = 0; i < count; ++i) {
            if (candidates[i] == holder) {
                return;
            }
        }
        candidates[count++] = holder;
    };
    add(m_ownClient.load(std::memory_order_acquire));
    void* const cached = m_owner.load(std::memory_order_acquire);
    add(cached);
    void* tracked[kHolderSlots] = {};
    const std::size_t seen = snapshotHolders(tracked, kHolderSlots);
    for (std::size_t i = 0; i < seen; ++i) {
        add(tracked[i]);
    }

    const auto* const itemAt = static_cast<const std::byte*>(item);
    bool anyResolved = false;
    bool faultedAt[kHolderSlots + 2] = {};
    for (std::size_t i = 0; i < count; ++i) {
        std::byte* slots = nullptr;
        if (!resolveSlots(candidates[i], slots, &faultedAt[i])) {
            if (faultedAt[i]) {
                forgetHolder(candidates[i]);
            }
            continue;
        }
        anyResolved = true;
        const ptrdiff_t offset = itemAt - slots;
        if (offset < 0 || offset >= kSlotStride * kSlotCount || offset % kSlotStride != 0) {
            continue;
        }
        if (!holderIsLive(candidates[i])) {
            continue;
        }
        out.holder = candidates[i];
        out.slots = slots;
        out.slot = static_cast<int>(offset / kSlotStride);
        if (candidates[i] != cached) {
            m_owner.store(candidates[i], std::memory_order_release);
            noteOwnerOnce(candidates[i], seen);
        }
        return true;
    }
    if (anyResolved || count == 0) {
        m_unresolvedStreak.store(0, std::memory_order_relaxed);
        return false;
    }
    if (m_unresolvedStreak.fetch_add(1, std::memory_order_relaxed) + 1 == kUnresolvedNotice) {
        notice::failOnce("AutoTool.owner",
                         L"AutoTool: could not follow the inventory of any slot holder (" + std::to_wstring(count)
                             + L" candidate(s), " + std::to_wstring(kUnresolvedNotice)
                             + L" queries in a row); tools are not switched",
                         "AutoTool is not switching tools: the hotbar of the player could not be read");
    }
    return false;
}

void AutoTool::noteOwnerOnce(void* holder, std::size_t seen)
{
    for (void* const one : m_ownerLogged) {
        if (one == holder) {
            return;
        }
    }
    const int at = m_ownerLogs.fetch_add(1, std::memory_order_relaxed);
    if (at >= static_cast<int>(std::size(m_ownerLogged))) {
        return;
    }
    m_ownerLogged[at] = holder;
    log().info(L"AutoTool: the hotbar in use belongs to slot holder {:#x} ({} holder(s) seen)",
               reinterpret_cast<uintptr_t>(holder), seen);
}

AutoTool& AutoTool::instance()
{
    static AutoTool module;
    return module;
}

bool AutoTool::available() const
{
    const Scanner& scanner = Scanner::instance();
    return scanner.found(Target::GetDestroySpeed) && scanner.found(Target::SetSelectedSlot);
}

MenuItem AutoTool::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    {
        MenuItem attack = menu::toggle(
            L"Attack switch", [this] { return attackSwitch(); },
            [this] { m_attackSwitch.store(!attackSwitch(), std::memory_order_relaxed); });
        attack.hidden = writes::blocked("AutoTool:attack");
        children.push_back(std::move(attack));
    }
    children.push_back(menu::toggle(
        L"Prefer Silk Touch", [this] { return preferSilkTouch(); },
        [this] { m_preferSilkTouch.store(!preferSilkTouch(), std::memory_order_relaxed); }));

    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void AutoTool::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_attackSwitch.store(Config::getBool(section, "attackSwitch", kDefaultAttackSwitch), std::memory_order_relaxed);
    m_preferSilkTouch.store(Config::getBool(section, "preferSilkTouch", kDefaultPreferSilkTouch),
                            std::memory_order_relaxed);
}

void AutoTool::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["attackSwitch"] = attackSwitch();
    section["preferSilkTouch"] = preferSilkTouch();
}

void AutoTool::onScansReady()
{
    containerui::onScansReady();
    m_attackButton = GameButtons::instance().watchButton(gamebuttonlogic::button::destroyOrAttack);
    if (!available() && enabled()) {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("AutoTool.failure755", L"AutoTool: required functions not found, disabling", "AutoTool: required functions not found, disabling");
            }
        } while (false);
        setEnabled(false);
    }
    resolveAttack();
}

thread_local bool AutoTool::t_holdAttackTx = false;
thread_local void* AutoTool::t_holdPlayer = nullptr;

void AutoTool::resolveAttack()
{
    const Scanner& scanner = Scanner::instance();
    AttackApi api;
    api.damageCalc = scanner.address(Target::AttackDamageCalc);
    auto disp32 = [](const std::byte* at) {
        std::int32_t v = 0;
        std::memcpy(&v, at, 4);
        return static_cast<std::ptrdiff_t>(v);
    };
    if (const std::byte* site = scanner.address(Target::AnnouncedSlotSite);
        site != nullptr && memory::isReadable(site, 56)) {
        api.inventory = disp32(site + 3);
        api.announced = disp32(site + 52);
    }
    if (std::byte* ref = scanner.address(Target::PlayerVtableRef)) {
        api.localPlayerVtable = memory::ripTarget(ref, 3);
    }
    const bool fieldsOk = api.inventory > 0 && api.inventory < 0x4000 && api.inventory % 8 == 0
                          && api.announced > 0 && api.announced < 0x4000;
    api.ready = api.damageCalc != nullptr && fieldsOk && api.localPlayerVtable != nullptr
                && hooks::attackHooksInstalled() && !writes::blocked("AutoTool:attack");
    m_attack = api;
    if (!api.ready) {
        static std::atomic_bool told{false};
        if (!told.exchange(true)) {
            notice::failOnce("AutoTool.attackUnavailable", L"AutoTool: attack tool switching is unavailable because required functions, hooks or slot fields are missing.", "AutoTool: attack tool switching is unavailable because required functions, hooks or slot fields are missing.");
        }
    }
    log().info(L"AutoTool: attack switching {}", api.ready ? L"ready" : L"NOT usable");
}

bool AutoTool::onAttack(void* gameMode, void* target, bool direct, const void* hitPos)
{
    ShutdownGate::Guard entry(m_switchGate);
    if (!entry || !enabled() || !m_attack.ready || gameMode == nullptr || target == nullptr) {
        return hooks::callAttackCore(gameMode, target, direct, hitPos);
    }
    void* player = nullptr;
    void* playerVt = nullptr;
    if (!readPointerGuarded(static_cast<std::byte*>(gameMode) + 0x08, player) || player == nullptr
        || !readPointerGuarded(player, playerVt) || playerVt != m_attack.localPlayerVtable) {
        return hooks::callAttackCore(gameMode, target, direct, hitPos);
    }
    void* inventory = nullptr;
    if (!readPointerGuarded(static_cast<std::byte*>(player) + m_attack.inventory, inventory) || inventory == nullptr) {
        return hooks::callAttackCore(gameMode, target, direct, hitPos);
    }
    auto* const inv = static_cast<std::byte*>(inventory);
    int announced = -1;
    if (m_heldCount >= kMaxHeld || !readIntGuarded(static_cast<std::byte*>(player) + m_attack.announced, announced)) {
        restoreSlot();
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("AutoTool.attackState", L"AutoTool: this attack will not switch tools because the announced slot is unreadable or the held queue is full.", "AutoTool: this attack will not switch tools because the announced slot is unreadable or the held queue is full.");
            }
        } while (false);
        return hooks::callAttackCore(gameMode, target, direct, hitPos);
    }
    if (!direct || !attackSwitch()) {
        return callAttackHoldingIfUnannounced(gameMode, target, direct, hitPos, player, inv);
    }
    int current = -1;
    unsigned char containerId = 0xFF;
    if (!readSlotValue(inventory, current)
        || !readByteGuarded(inv + 0xB0, containerId) || containerId != 0) {
        return hooks::callAttackCore(gameMode, target, direct, hitPos);
    }
    float damages[kSlotCount] = {};
    if (!probeSlotDamages(m_attack.damageCalc, reinterpret_cast<int*>(inv + kSelectedSlotOffset), current, player,
                          target, damages)) {
        static std::atomic<int> told{0};
        if (told.fetch_add(1, std::memory_order_relaxed) < 3) {
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("AutoTool.failure840", L"AutoTool: computing the attack damage faulted; attacking without switching", "AutoTool: computing the attack damage faulted; attacking without switching");
                }
            } while (false);
        }
        return hooks::callAttackCore(gameMode, target, direct, hitPos);
    }
    constexpr float kEpsilon = 0.0001f;
    float best = damages[current];
    int bestSlot = current;
    for (int slot = 0; slot < kSlotCount; ++slot) {
        if (damages[slot] > best + kEpsilon) {
            best = damages[slot];
            bestSlot = slot;
        }
    }
    const unsigned long long now = GetTickCount64();
    m_lastAttackMs.store(now, std::memory_order_relaxed);
    if (bestSlot != current) {
        bool noRoom = false;
        {
            const std::lock_guard<std::mutex> lock(m_stateMutex);
            Switch* found = nullptr;
            Switch* empty = nullptr;
            for (Switch& one : m_switches) {
                if (one.owner == inventory) {
                    found = &one;
                    break;
                }
                if (one.owner == nullptr && empty == nullptr) {
                    empty = &one;
                }
            }
            if (found == nullptr && empty != nullptr) {
                empty->owner = inventory;
                empty->twin = nullptr;
                empty->originalSlot = current;
            } else if (found == nullptr) {
                noRoom = true;
            }
        }
        if (!noRoom && applySlot(inventory, nullptr, bestSlot)) {
            m_attackOwner.store(inventory, std::memory_order_release);
            m_attackSlot.store(bestSlot, std::memory_order_release);
            if (m_attackLogs.fetch_add(1, std::memory_order_relaxed) < 16) {
                log().info(L"AutoTool: attack: slot {} -> {} (damage {:.2f} -> {:.2f})", current + 1, bestSlot + 1,
                           damages[current], best);
            }
        }
    }
    return callAttackHoldingIfUnannounced(gameMode, target, direct, hitPos, player, inv);
}

bool AutoTool::callAttackHoldingIfUnannounced(void* gameMode, void* target, bool direct, const void* hitPos,
                                              void* player, std::byte* inv)
{
    int announced = -1;
    int nowSlot = -1;
    const bool readOk = readIntGuarded(static_cast<std::byte*>(player) + m_attack.announced, announced)
                        && readIntGuarded(inv + kSelectedSlotOffset, nowSlot);
    if (!readOk || m_heldCount >= kMaxHeld) {
        restoreSlot();
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("AutoTool.attackState", L"AutoTool: this attack will not switch tools because the announced slot is unreadable or the held queue is full.", "AutoTool: this attack will not switch tools because the announced slot is unreadable or the held queue is full.");
            }
        } while (false);
        return hooks::callAttackCore(gameMode, target, direct, hitPos);
    }
    if (announced == nowSlot) {
        return hooks::callAttackCore(gameMode, target, direct, hitPos);
    }
    t_holdAttackTx = true;
    t_holdPlayer = player;
    const bool result = hooks::callAttackCore(gameMode, target, direct, hitPos);
    t_holdAttackTx = false;
    t_holdPlayer = nullptr;
    return result;
}

bool AutoTool::onSendTransaction(void* player, void** transaction)
{
    if (m_unloadStage.load() != 0 || !t_holdAttackTx || player != t_holdPlayer || transaction == nullptr || *transaction == nullptr) {
        return false;
    }
    if (m_heldCount >= kMaxHeld) {
        restoreSlot();
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("AutoTool.heldOverflow", L"AutoTool: this switched attack stopped because the held transaction queue is full.", "AutoTool: this switched attack stopped because the held transaction queue is full.");
            }
        } while (false);
        destroyTransactionGuarded(*transaction);
        *transaction = nullptr;
        return true;
    }
    int slot = -1;
    void* inventory = nullptr;
    if (!readPointerGuarded(static_cast<std::byte*>(player) + m_attack.inventory, inventory) || inventory == nullptr
        || !readSlotValue(inventory, slot)) {
        restoreSlot();
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("AutoTool.transactionSlot", L"AutoTool: this switched attack stopped because its inventory slot could not be read.", "AutoTool: this switched attack stopped because its inventory slot could not be read.");
            }
        } while (false);
        destroyTransactionGuarded(*transaction);
        *transaction = nullptr;
        return true;
    }
    Held& held = m_held[m_heldCount++];
    held.tx = *transaction;
    held.player = player;
    held.slot = slot;
    held.atMs = GetTickCount64();
    held.atInput = lookplace::inputsSent();
    *transaction = nullptr;
    return true;
}

void AutoTool::flushHeld(bool dropAll)
{
    std::size_t lastReady = kMaxHeld;
    if (!dropAll) {
        for (std::size_t i = 0; i < m_heldCount; ++i) {
            int announced = -1;
            void* vt = nullptr;
            if (readPointerGuarded(m_held[i].player, vt) && vt == m_attack.localPlayerVtable
                && readIntGuarded(static_cast<std::byte*>(m_held[i].player) + m_attack.announced, announced)
                && announced == m_held[i].slot) {
                lastReady = i;
            }
        }
    }
    std::size_t kept = 0;
    for (std::size_t i = 0; i < m_heldCount; ++i) {
        const Held one = m_held[i];
        bool send = false;
        bool drop = dropAll;
        const unsigned long long waited = GetTickCount64() - one.atMs;
        if (!drop) {
            void* vt = nullptr;
            int announced = -1;
            const bool alive = readPointerGuarded(one.player, vt) && vt == m_attack.localPlayerVtable
                               && readIntGuarded(static_cast<std::byte*>(one.player) + m_attack.announced,
                                                 announced);
            if (!alive) {
                drop = true;
            } else if (announced == one.slot) {
                send = true;
            } else if ((lastReady != kMaxHeld && i < lastReady)
                       || (waited > kHeldTimeoutMs && lookplace::inputsSent() - one.atInput > kHeldTimeoutInputs)
                       || waited > kHeldCapMs) {
                drop = true;
            }
        }
        if (!send && !drop) {
            m_held[kept++] = one;
            continue;
        }
        void* tx = one.tx;
        if (send) {
            hooks::callSendComplexTx(one.player, &tx);
            if (m_attackLogs.load(std::memory_order_relaxed) < 16) {
                log().info(L"AutoTool: sent the held attack after the switch was announced ({} ms)", waited);
            }
        } else if (!dropAll) {
            static std::atomic<int> told{0};
            if (told.fetch_add(1, std::memory_order_relaxed) < 5) {
                do {
                    static std::atomic_bool nbTold{false};
                    if (!nbTold.exchange(true)) {
                        notice::failOnce("AutoTool.failure990", std::format(L"AutoTool: dropped a held attack (the slot switch was not announced; {} ms)", waited), "AutoTool: dropped a held attack (the slot switch was not announced in time)");
                    }
                } while (false);
            }
        }
        if (tx != nullptr) {
            destroyTransactionGuarded(tx);
        }
    }
    for (std::size_t i = kept; i < m_heldCount; ++i) {
        m_held[i] = Held{};
    }
    m_heldCount = kept;
}

bool AutoTool::hasSwitchFor(void* owner)
{
    const std::lock_guard<std::mutex> lock(m_stateMutex);
    for (const Switch& one : m_switches) {
        if (one.owner == owner) {
            return true;
        }
    }
    return false;
}

bool AutoTool::anySwitched()
{
    const std::lock_guard<std::mutex> lock(m_stateMutex);
    for (const Switch& one : m_switches) {
        if (one.owner != nullptr) {
            return true;
        }
    }
    return false;
}

bool AutoTool::applySlot(void* owner, void* twin, int slot)
{
    if (slot < 0 || slot >= kSlotCount) {
        return false;
    }

    void* const targets[] = {owner, twin};
    bool wrote = false;
    for (void* const holder : targets) {
        if (holder == nullptr) {
            continue;
        }
        int current = -1;
        if (!readSlotValue(holder, current)) {
            forgetHolder(holder);
            continue;
        }
        void* const field = static_cast<std::byte*>(holder) + kSelectedSlotOffset;
        if (writeIntGuarded(field, slot)) {
            wrote = true;
        } else {
            forgetHolder(holder);
        }
    }
    return wrote;
}

int AutoTool::selectedSlotAnnounced() const
{
    if (m_attack.inventory <= 0 || m_attack.announced <= 0) return -1;
    auto* const player = static_cast<std::byte*>(GameData::instance().player());
    void* inventory = nullptr;
    int announced = -1, selected = -1;
    if (player == nullptr || !readPointerGuarded(player + m_attack.inventory, inventory) || inventory == nullptr
        || !readIntGuarded(player + m_attack.announced, announced)
        || !readIntGuarded(static_cast<std::byte*>(inventory) + kSelectedSlotOffset, selected)) return -1;
    return announced == selected ? 1 : 0;
}

bool AutoTool::selectHotbarSlot(int slot)
{
    ShutdownGate::Guard entry(m_switchGate);
    if (!entry || slot < 0 || slot >= kSlotCount) return false;
    restoreSlot();
    void* client = nullptr; void* server = nullptr;
    HandRestock::instance().ownHolders(client, server);
    if (!client) return false;
    HandRestock::instance().noteDeliberateMove();
    return applySlot(client, server, slot);
}

void AutoTool::restoreSlot()
{
    Switch copies[kSwitchSlots];
    {
        const std::lock_guard<std::mutex> lock(m_stateMutex);
        for (std::size_t i = 0; i < kSwitchSlots; ++i) {
            copies[i] = m_switches[i];
            m_switches[i] = Switch{};
        }
    }

    int slot = -1;
    int holders = 0;
    for (const Switch& one : copies) {
        if (one.owner == nullptr || one.originalSlot < 0) {
            continue;
        }
        std::byte* slots = nullptr;
        if (!resolveSlots(one.owner, slots) || !holderIsLive(one.owner)) {
            continue;
        }
        void* twin = one.twin;
        if (twin != nullptr && (!resolveSlots(twin, slots) || !holderIsLive(twin))) {
            twin = nullptr;
        }
        if (applySlot(one.owner, twin, one.originalSlot)) {
            slot = one.originalSlot;
            ++holders;
        }
    }
    if (holders > 0) {
        static int logs1 = 0;
        if (logs1 < 200) {
            ++logs1;
            log().info(L"AutoTool: restored slot {} ({} holder(s))", slot + 1, holders);
        }
    }
}

void AutoTool::onSetSelectedSlot(void* rcx, void* rdx, void* r8, void* r9)
{
    trackHolder(rcx);
    if (rcx != nullptr && rcx == m_attackOwner.load(std::memory_order_acquire)) {
        const int slot = static_cast<int>(reinterpret_cast<std::uintptr_t>(rdx) & 0xFFFFFFFFu);
        if (slot != m_attackSlot.load(std::memory_order_acquire)) {
            {
                const std::lock_guard<std::mutex> lock(m_stateMutex);
                for (Switch& one : m_switches) {
                    if (one.owner == rcx) {
                        one = Switch{};
                    }
                }
            }
            m_attackOwner.store(nullptr, std::memory_order_release);
            log().info(L"AutoTool: slot {} chosen by hand after an attack switch; not restoring", slot + 1);
        }
    }
    hooks::callSetSelectedSlot(rcx, rdx, r8, r9);
}

float AutoTool::onGetDestroySpeed(void* rcx, void* rdx, void* r8, void* r9)
{
    ShutdownGate::Guard entry(m_switchGate);
    if (!entry) return hooks::callGetDestroySpeed(rcx, rdx, r8, r9);

    if (!enabled() || rcx == nullptr) {
        return hooks::callGetDestroySpeed(rcx, rdx, r8, r9);
    }
    if (!canTellLive()) {
        notice::failOnce("AutoTool.types",
                         L"AutoTool: the LocalPlayer / ServerPlayer types or the inventory field were not found; "
                         L"tools are not switched",
                         "AutoTool is not switching tools: the player types could not be found");
        return hooks::callGetDestroySpeed(rcx, rdx, r8, r9);
    }
    if (speedQueryIsForeign(rcx)) {
        return hooks::callGetDestroySpeed(rcx, rdx, r8, r9);
    }

    auto** const itemSlot =
        reinterpret_cast<void**>(static_cast<std::byte*>(rcx) + kItemPointerOffset);
    void* savedItem = nullptr;
    if (!readPointerGuarded(itemSlot, savedItem) || savedItem == nullptr) {
        return hooks::callGetDestroySpeed(rcx, rdx, r8, r9);
    }

    Owner owner;
    if (!findOwner(savedItem, owner)) {
        return hooks::callGetDestroySpeed(rcx, rdx, r8, r9);
    }
    const int currentSlot = owner.slot;

    m_lastSpeedQuery.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);

    float speeds[kSlotCount] = {};
    if (!probeSlotSpeeds(itemSlot, owner.slots, savedItem, rcx, rdx, r8,
                         r9, speeds)) {
        forgetHolder(owner.holder);
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("AutoTool.notice1250", L"AutoTool: probing the hotbar faulted inside the game; "
                   L"switch hotbar slots once to recover (the module stays on)", "AutoTool: probing the hotbar faulted inside the game; switch hotbar slots once to recover (the module stays on)");
            }
        } while (false);
        return hooks::callGetDestroySpeed(rcx, rdx, r8, r9);
    }

    bool silk[kSlotCount] = {};
    const bool preferSilk = preferSilkTouch();
    if (preferSilk) {
        readTiedSilkTouch(owner.slots, speeds, silk);
    }
    const int bestSlot = autotool::pickSlot(speeds, preferSilk ? silk : nullptr, kSlotCount, currentSlot);

    if (bestSlot != currentSlot) {
        void* twin = nullptr;
        if (!hasSwitchFor(owner.holder)) {
            void* client = nullptr;
            void* server = nullptr;
            HandRestock::instance().ownHolders(client, server);
            if (owner.holder == client) twin = server;
            else if (owner.holder == server) twin = client;
        }
        int fromSlot = -1;
        bool noRoom = false;
        {
            const std::lock_guard<std::mutex> lock(m_stateMutex);
            Switch* found = nullptr;
            Switch* empty = nullptr;
            for (Switch& one : m_switches) {
                if (one.owner == owner.holder) {
                    found = &one;
                    break;
                }
                if (one.owner == nullptr && empty == nullptr) {
                    empty = &one;
                }
            }
            if (found != nullptr) {
                twin = found->twin;
            } else if (empty != nullptr) {
                empty->owner = owner.holder;
                empty->twin = twin;
                empty->originalSlot = currentSlot;
                fromSlot = currentSlot;
            } else {
                noRoom = true;
            }
        }
        if (noRoom) {
            static std::atomic<int> told{0};
            if (told.fetch_add(1, std::memory_order_relaxed) < 3) {
                do {
                    static std::atomic_bool nbTold{false};
                    if (!nbTold.exchange(true)) {
                        notice::failOnce("AutoTool.notice1310", L"AutoTool: too many slot holders are switched at once; leaving this "
                           L"one alone so it can always be restored", "AutoTool: too many slot holders are switched at once; leaving this one alone so it can always be restored");
                    }
                } while (false);
            }
            return speeds[currentSlot];
        }
        if (fromSlot >= 0) {
            static int logs2 = 0;
            if (logs2 < 200) {
                ++logs2;
                log().info(L"AutoTool: slot {} -> {} (speed {:.1f} -> {:.1f}{})", fromSlot + 1,
                           bestSlot + 1, speeds[currentSlot], speeds[bestSlot],
                           twin != nullptr ? L", server-side copy too" : L"");
            }
        }
        applySlot(owner.holder, twin, bestSlot);
    }

    return speeds[currentSlot];
}

void AutoTool::onUpdate()
{

    if (!anySwitched()) {
        return;
    }

    const auto lastQuery =
        Clock::time_point(Clock::duration(m_lastSpeedQuery.load(std::memory_order_relaxed)));

    const bool idle = (Clock::now() - lastQuery) > std::chrono::milliseconds(kIdleRestoreMs);
    const bool released = !GameButtons::instance().buttonHeld(m_attackButton);
    const bool unfocused = !input::isInGameplay();
    const bool fighting = attackedRecently();

    if (unfocused || ((idle || released) && !fighting)) {
        m_restoreWanted.store(true, std::memory_order_release);
    }
}

void AutoTool::onPlayerViewUpdate()
{
    ShutdownGate::Guard entry(m_switchGate);
    if (const int stage = m_unloadStage.load(std::memory_order_acquire); stage != 0) {
        int expected = 1;
        if (m_unloadStage.compare_exchange_strong(expected, 4, std::memory_order_acq_rel)) {
            if (m_heldCount > 0) {
                flushHeld(false);
                flushHeld(true);
            }
            m_attackOwner.store(nullptr, std::memory_order_release);
            restoreSlot();
            m_unloadStage.store(2, std::memory_order_release);
        }
        return;
    }
    if (!entry) return;
    m_ownClient.store(enabled() ? HandRestock::instance().ownClientHolder() : nullptr, std::memory_order_release);

    if (m_heldCount > 0) {
        flushHeld(false);
    }
    if (m_restoreWanted.exchange(false, std::memory_order_acq_rel)) {
        if (m_heldCount > 0) {
            m_restoreWanted.store(true, std::memory_order_release);
            return;
        }
        if (enabled() && input::isInGameplay() && attackedRecently()) {
            return;
        }
        m_attackOwner.store(nullptr, std::memory_order_release);
        restoreSlot();
    }
}

bool AutoTool::attackedRecently() const
{
    const unsigned long long lastAttack = m_lastAttackMs.load(std::memory_order_relaxed);
    return lastAttack != 0 && GetTickCount64() - lastAttack < kAttackRestoreMs;
}

void AutoTool::onEnabledChanged(bool enabled)
{
    if (enabled) {
        void* any[1] = {};
        if (snapshotHolders(any, 1) == 0) {
            notice::failOnce("AutoTool.activate", L"AutoTool: waiting for a hotbar slot change before tool switching can start.", "AutoTool: switch hotbar slots once to activate.");
        }
    } else {
        m_restoreWanted.store(true, std::memory_order_release);
    }
}

void AutoTool::shutdown()
{
    m_switchGate.close();
    {
        std::lock_guard lock(m_stateMutex);
        if (m_heldCount == 0 && std::none_of(std::begin(m_switches), std::end(m_switches),
                [](const auto& one) { return one.owner != nullptr; })) return;
    }
    m_unloadStage.store(1, std::memory_order_release);
    const auto since = GetTickCount64();
    bool told = false;
    while (m_unloadStage.load(std::memory_order_acquire) != 2) {
        if (!told && GetTickCount64() - since > 1000) {
            notice::failOnce("AutoTool.unload", L"AutoTool: waiting to settle the selected slot", "Unload is waiting for AutoTool");
            told = true;
        }
        Sleep(1);
    }
}

}
