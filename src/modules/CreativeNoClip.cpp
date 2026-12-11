#include <format>
#include <atomic>
#include "core/Notice.h"
#include "modules/CreativeNoClip.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "game/Abilities.h"
#include "game/BlockRegistry.h"
#include "game/FlySpeedLogic.h"
#include "game/GameData.h"
#include "game/LookPlacement.h"
#include "game/SpectatorView.h"
#include "memory/Memory.h"
#include "memory/Patch.h"
#include "memory/Scanner.h"
#include "modules/DebugScreen.h"
#include "ui/Menu.h"

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <utility>

namespace tsukuyomi {

namespace {

constexpr std::size_t kRoomStanding = 0xc;

int accessFilter(unsigned long code)
{
    return code == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

bool swapByte(void* at, std::uint8_t from, std::uint8_t to)
{
    __try {
        auto* const byte = static_cast<volatile std::uint8_t*>(at);
        if (*byte != from) {
            return false;
        }
        *byte = to;
        return true;
    } __except (accessFilter(GetExceptionCode())) {
        return false;
    }
}

bool noClipOnPlayerLayer(std::byte* layered)
{
    return abilities::slotOf(layered, abilities::kNoClip)
        == abilities::at(layered, abilities::kPlayerLayer, abilities::kNoClip);
}

bool wantsSpectatorView(const void* ctx)
{
    return CreativeNoClip::instance().rendersAsNoCollision(ctx);
}

using PushMoveFn = std::uintptr_t(__fastcall*)(void* actor, const void* delta);
using PushSendFn = std::uintptr_t(__fastcall*)(void* movement, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4,
                                               std::uintptr_t a5);
PushMoveFn g_pushMove = nullptr;
PushSendFn g_pushSend = nullptr;
constexpr std::size_t kPushMoveCallAt = 7;
constexpr std::size_t kPushSendCallAt = 0x15;
constexpr std::ptrdiff_t kPushSendWithin = 0x200;

thread_local bool t_pushSkipped = false;

std::uintptr_t __fastcall shulkerPushMove(void* actor, const void* delta)
{
    t_pushSkipped = CreativeNoClip::instance().passesBlockPush(actor);
    if (t_pushSkipped) {
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true, std::memory_order_relaxed)) {
            log().info(L"CreativeNoClip: an open shulker box did not push a no-clip player");
        }
        return 0;
    }
    return g_pushMove(actor, delta);
}

std::uintptr_t __fastcall shulkerPushSend(void* movement, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4,
                                          std::uintptr_t a5)
{
    if (std::exchange(t_pushSkipped, false)) {
        return 0;
    }
    return g_pushSend(movement, a2, a3, a4, a5);
}

using PistonPushFn = std::uintptr_t(__fastcall*)(void* piston, void* actor, const void* delta);
PistonPushFn g_pistonPush = nullptr;
constexpr std::size_t kPistonPushCallAt = 0x1e;

std::uintptr_t __fastcall pistonPush(void* piston, void* actor, const void* delta)
{
    if (CreativeNoClip::instance().passesBlockPush(actor)) {
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true, std::memory_order_relaxed)) {
            log().info(L"CreativeNoClip: a piston did not push a no-clip player");
        }
        return 0;
    }
    return g_pistonPush(piston, actor, delta);
}

constexpr std::ptrdiff_t kBlockLegacy = 0x68;
constexpr std::ptrdiff_t kLegacyTypeKey = 0xe8;
constexpr std::ptrdiff_t kClosureEntity = 0x08;
constexpr std::ptrdiff_t kClosureSystemView = 0x10;
constexpr std::ptrdiff_t kViewToRegistry = -0x10;
constexpr std::ptrdiff_t kEntityRegistryToEntt = 0x30;

bool readBlockType(const void* block, std::uint64_t& type)
{
    __try {
        const auto* const legacy = *reinterpret_cast<const std::byte* const*>(static_cast<const std::byte*>(block) + kBlockLegacy);
        type = legacy != nullptr ? *reinterpret_cast<const std::uint64_t*>(legacy + kLegacyTypeKey) : 0;
        return type != 0;
    } __except (accessFilter(GetExceptionCode())) {
        return false;
    }
}

bool readInsideEntity(const void* closure, const void*& registry, std::uint32_t& id)
{
    __try {
        const auto* const base = static_cast<const std::byte*>(closure);
        const auto* const entity = *reinterpret_cast<const std::uint32_t* const*>(base + kClosureEntity);
        const auto* const view = *reinterpret_cast<const std::byte* const*>(base + kClosureSystemView);
        if (entity == nullptr || view == nullptr) {
            return false;
        }
        id = *entity;
        const auto* const holder = *reinterpret_cast<const std::byte* const*>(view + kViewToRegistry);
        if (holder == nullptr) {
            return false;
        }
        registry = holder + kEntityRegistryToEntt;
        return true;
    } __except (accessFilter(GetExceptionCode())) {
        return false;
    }
}

}

CreativeNoClip& CreativeNoClip::instance()
{
    static CreativeNoClip module;
    return module;
}

bool CreativeNoClip::available() const
{
    return !m_renderFailed.load() && spectatorview::ready() && Scanner::instance().found(Target::AbilitiesAccess);
}

MenuItem CreativeNoClip::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    children.push_back(menu::toggle(
        L"Only while flying", [this] { return m_onlyWhileFlying.load(std::memory_order_relaxed); },
        [this] { m_onlyWhileFlying.store(!m_onlyWhileFlying.load(std::memory_order_relaxed), std::memory_order_relaxed); }));
    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void CreativeNoClip::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_onlyWhileFlying.store(Config::getBool(section, "onlyWhileFlying", true), std::memory_order_relaxed);
    std::vector<std::string> others;
    if (const auto players = section.find("players"); players != section.end() && players->is_array()) {
        for (const auto& name : *players) {
            if (name.is_string()) {
                noclip::addName(others, name.get<std::string>());
            }
        }
    }
    std::lock_guard lock(m_othersMutex);
    m_otherModes = noclip::readPlayerModes(section, others);
    m_others = std::move(others);
    m_hasOthers.store(!m_others.empty(), std::memory_order_release);
}

void CreativeNoClip::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["onlyWhileFlying"] = m_onlyWhileFlying.load(std::memory_order_relaxed);
    std::lock_guard lock(m_othersMutex);
    section["players"] = m_others;
    section["playerModes"] = noclip::writePlayerModes(m_otherModes, m_others);
}

void CreativeNoClip::onScansReady()
{
    preparePushPatches();
    if (!spectatorview::prepare()) {
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("CreativeNoClip.renderFlag", L"CreativeNoClip: stopped because the render collision flag call is unavailable.", "CreativeNoClip: stopped because the render collision flag call is unavailable.");
            }
        } while (false);
        return;
    }
    if (enabled() && !spectatorview::acquire(spectatorview::User::CreativeNoClip, &wantsSpectatorView)) {
        m_renderFailed.store(true);
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("CreativeNoClip.renderPatch", L"CreativeNoClip: stopped because the render collision flag patch could not be applied.", "CreativeNoClip: stopped because the render collision flag patch could not be applied.");
            }
        } while (false);
    }
}

void CreativeNoClip::preparePushPatches()
{
    auto* const move = reinterpret_cast<std::uint8_t*>(Scanner::instance().address(Target::ShulkerPushMoveCall));
    auto* const send = reinterpret_cast<std::uint8_t*>(Scanner::instance().address(Target::ShulkerPushSendCall));
    const bool shaped = move != nullptr && send != nullptr && send > move && send - move < kPushSendWithin
        && move[kPushMoveCallAt] == 0xE8 && send[kPushSendCallAt] == 0xE8;
    void* moveOriginal = nullptr;
    void* sendOriginal = nullptr;
    Patch movePatch;
    Patch sendPatch;
    if (shaped) {
        movePatch = makeDirectCallPatch(move + kPushMoveCallAt, reinterpret_cast<const void*>(&shulkerPushMove),
                                        &moveOriginal, "CreativeNoClip.shulkerPush");
        sendPatch = makeDirectCallPatch(send + kPushSendCallAt, reinterpret_cast<const void*>(&shulkerPushSend),
                                        &sendOriginal, "CreativeNoClip.shulkerPushSend");
    }
    if (movePatch.valid() && sendPatch.valid() && memory::inGameModule(moveOriginal) && memory::inGameModule(sendOriginal)) {
        g_pushMove = reinterpret_cast<PushMoveFn>(moveOriginal);
        g_pushSend = reinterpret_cast<PushSendFn>(sendOriginal);
        if (sendPatch.apply() && movePatch.apply()) {
            m_pushMove = std::move(movePatch);
            m_pushSend = std::move(sendPatch);
        } else {
            movePatch.restore();
            sendPatch.restore();
        }
    }
    if (!m_pushMove.applied()) {
        notice::failOnce("CreativeNoClip.shulkerPush",
                         L"CreativeNoClip: open shulker boxes still push you (the push call was not found).",
                         "CreativeNoClip: open shulker boxes still push you (the push call was not found).");
    }

    auto* const piston = reinterpret_cast<std::uint8_t*>(Scanner::instance().address(Target::PistonPushCall));
    void* pistonOriginal = nullptr;
    Patch pistonPatch;
    if (piston != nullptr && piston[kPistonPushCallAt] == 0xE8) {
        pistonPatch = makeDirectCallPatch(piston + kPistonPushCallAt, reinterpret_cast<const void*>(&pistonPush),
                                          &pistonOriginal, "CreativeNoClip.pistonPush");
    }
    if (pistonPatch.valid() && memory::inGameModule(pistonOriginal)) {
        g_pistonPush = reinterpret_cast<PistonPushFn>(pistonOriginal);
        if (pistonPatch.apply()) {
            m_pistonPush = std::move(pistonPatch);
        }
    }
    if (!m_pistonPush.applied()) {
        notice::failOnce("CreativeNoClip.pistonPush",
                         L"CreativeNoClip: pistons still push you (the push call was not found).",
                         "CreativeNoClip: pistons still push you (the push call was not found).");
    }
}

bool CreativeNoClip::passesBlockPush(const void* actor) const
{
    if (!m_active.load(std::memory_order_relaxed) && !m_hasOthers.load(std::memory_order_relaxed)) {
        return false;
    }
    if (actor != nullptr && actor == GameData::instance().player()) {
        return m_clipping.load(std::memory_order_relaxed);
    }
    if (!GameData::instance().isServerPlayer(actor)) {
        return false;
    }
    auto* const layered = static_cast<std::byte*>(
        GameData::componentAddress(actor, abilities::kComponentType, abilities::kComponentSize));
    return layered != nullptr && abilities::looksValid(layered) && noClipOnPlayerLayer(layered)
        && abilities::readBool(layered, abilities::kNoClip);
}

bool CreativeNoClip::skipsInsideBlock(const void* closure, const void* block) const
{
    if (!m_active.load(std::memory_order_relaxed) && !m_hasOthers.load(std::memory_order_relaxed)) {
        return false;
    }
    const std::uint64_t honey = m_honeyType.load(std::memory_order_relaxed);
    std::uint64_t type = 0;
    if (honey == 0 || closure == nullptr || block == nullptr || !readBlockType(block, type) || type != honey) {
        return false;
    }
    const void* registry = nullptr;
    std::uint32_t id = 0;
    const void* const actor = readInsideEntity(closure, registry, id) ? GameData::actorOfEntity(registry, id) : nullptr;
    const bool skip = actor != nullptr && passesBlockPush(actor);
    if (skip) {
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true, std::memory_order_relaxed)) {
            log().info(L"CreativeNoClip: honey did not slow a no-clip player");
        }
    } else if (actor == nullptr) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true, std::memory_order_relaxed)) {
            log().warn(L"CreativeNoClip: could not find the actor inside a honey block (it may still slow you)");
        }
    }
    return skip;
}

void CreativeNoClip::onPlayerViewUpdate()
{
    constexpr int kTriesBeforeNotice = 3;
    if (m_honeyType.load(std::memory_order_relaxed) != 0
        || (!m_active.load(std::memory_order_relaxed) && !m_hasOthers.load(std::memory_order_relaxed))) {
        return;
    }
    const auto now = GetTickCount64();
    if (now < m_honeyRetryAt) return;
    m_honeyRetryAt = now + 1000;
    const bool report = m_honeyTries < kTriesBeforeNotice && ++m_honeyTries == kTriesBeforeNotice;
    blocks::Table table;
    std::uint64_t type = 0;
    if (blocks::resolve({"minecraft:honey_block"}, table)) {
        const auto found = table.find("minecraft:honey_block");
        if (found != table.end() && readBlockType(found->second, type) && type != 0) {
            m_honeyType.store(type, std::memory_order_relaxed);
            log().info(L"CreativeNoClip: honey block type key {:#x}", type);
            return;
        }
    }
    if (report) {
        notice::failOnce("CreativeNoClip.honey", L"CreativeNoClip: honey blocks still slow you (the honey block was not found).",
                         "CreativeNoClip: honey blocks still slow you (the honey block was not found).");
    }
}

bool CreativeNoClip::rendersAsNoCollision(const void* entityContext) const
{
    if (!m_active.load(std::memory_order_relaxed) || !m_ownCanFly.load(std::memory_order_relaxed)) {
        return false;
    }
    const auto* const player = static_cast<const std::byte*>(GameData::instance().player());
    return player != nullptr && entityContext == player + 8;
}

std::vector<std::string> CreativeNoClip::otherPlayers() const
{
    std::lock_guard lock(m_othersMutex);
    return m_others;
}

bool CreativeNoClip::setOtherPlayer(std::string_view name, bool on, std::optional<bool> onlyWhileFlying)
{
    std::lock_guard lock(m_othersMutex);
    bool changed = on ? noclip::addName(m_others, name) : noclip::removeName(m_others, name);
    const auto mode = std::find_if(m_otherModes.begin(), m_otherModes.end(),
                                   [&](const auto& entry) { return flyspeed::equalNames(entry.first, name); });
    if (!on) {
        if (mode != m_otherModes.end()) m_otherModes.erase(mode);
    } else if (onlyWhileFlying) {
        if (mode == m_otherModes.end()) {
            m_otherModes.emplace_back(std::string(name), *onlyWhileFlying);
            changed = true;
        } else if (mode->second != *onlyWhileFlying) {
            mode->second = *onlyWhileFlying;
            changed = true;
        }
    }
    m_hasOthers.store(!m_others.empty(), std::memory_order_release);
    return changed;
}

void CreativeNoClip::clearOtherPlayers()
{
    std::lock_guard lock(m_othersMutex);
    m_others.clear();
    m_otherModes.clear();
    m_hasOthers.store(false, std::memory_order_release);
}

bool CreativeNoClip::otherOnlyWhileFlying(std::string_view name) const
{
    std::lock_guard lock(m_othersMutex);
    for (const auto& [other, value] : m_otherModes) {
        if (flyspeed::equalNames(other, name)) return value;
    }
    return onlyWhileFlying();
}

std::vector<CreativeNoClip::OtherPlayer> CreativeNoClip::otherPlayerSettings() const
{
    std::lock_guard lock(m_othersMutex);
    std::vector<OtherPlayer> out;
    out.reserve(m_others.size());
    for (const auto& name : m_others) {
        OtherPlayer player{name, onlyWhileFlying()};
        for (const auto& [other, value] : m_otherModes) {
            if (flyspeed::equalNames(other, name)) player.onlyWhileFlying = value;
        }
        out.push_back(std::move(player));
    }
    return out;
}

void CreativeNoClip::onAbilitiesAccess(const void* actor, std::byte* layered)
{
    if (!available() && !m_restorePending.load()) return;
    const bool active = m_active.load(std::memory_order_relaxed);
    const bool restoring = m_restorePending.load(std::memory_order_relaxed);
    if (!active && !restoring) {
        return;
    }

    const bool client = actor != nullptr && actor == GameData::instance().player();
    const bool server = !client && actor != nullptr && actor == m_ownServer.load(std::memory_order_relaxed);
    if (!client && !server) {
        return;
    }
    if (!abilities::looksValid(layered)) {
        return;
    }
    m_ledger.observeWorld(DebugScreen::worldEntry());

    const bool canFly = active && abilities::readBool(layered, abilities::kMayFly);
    const bool onlyWhileFlying = m_onlyWhileFlying.load(std::memory_order_relaxed);
    const bool forceFlying = canFly && !onlyWhileFlying;

    if (forceFlying) {
        abilities::setBool(layered, abilities::kFlying, true);
    }

    const unsigned generation = m_clipGeneration.load(std::memory_order_acquire);
    noclip::ClipState& clip = client ? m_clientClip : m_serverClip;
    unsigned& seen = client ? m_clientClipSeen : m_serverClipSeen;
    if (seen != generation) {
        seen = generation;
        clip = {};
    }
    const long long tick = static_cast<long long>(client ? lookplace::inputsSent() : GameData::instance().serverTicks());
    const bool noClipReady = noclip::stepClip(clip, canFly, abilities::readBool(layered, abilities::kFlying),
                                              onlyWhileFlying, tick, kFlyingLeadTicks);
    if (client) {
        m_clipping.store(clip.allowed, std::memory_order_relaxed);
        m_ownCanFly.store(canFly, std::memory_order_relaxed);
    }

    if (active) {
        if (canFly || noClipOnPlayerLayer(layered)) {
            m_ledger.note(layered);
            abilities::setBool(layered, abilities::kNoClip, noClipReady);
        }
        if (!m_active.load(std::memory_order_seq_cst)) {
            m_ledger.markDirty(layered);
        }
        return;
    }

    if (m_ledger.needsRestore(layered)
        && (!noClipOnPlayerLayer(layered) || abilities::setBool(layered, abilities::kNoClip, false))) {
        m_ledger.markClean(layered);
    }

    if (m_ledger.allClean() && m_restorePending.exchange(false, std::memory_order_relaxed)) {
        log().info(L"CreativeNoClip: restored (no-clip is off again)");
    }
}

bool CreativeNoClip::beforePoseDecision(void* room)
{
    if (!m_clipping.load(std::memory_order_relaxed) || room == nullptr) {
        return false;
    }
    if (!swapByte(static_cast<std::byte*>(room) + kRoomStanding, 0, 1)) {
        return false;
    }
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true, std::memory_order_relaxed)) {
        log().info(L"CreativeNoClip: told the pose decision there is standing room (no auto sneak / crawl)");
    }
    return true;
}

void CreativeNoClip::afterPoseDecision(void* room)
{
    swapByte(static_cast<std::byte*>(room) + kRoomStanding, 1, 0);
}

void CreativeNoClip::onEnabledChanged(bool enabled)
{
    if (enabled && (!available() || !spectatorview::acquire(spectatorview::User::CreativeNoClip, &wantsSpectatorView))) {
        m_renderFailed.store(true);
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("CreativeNoClip.renderPatch", L"CreativeNoClip: stopped because the render collision flag patch could not be applied.", "CreativeNoClip: stopped because the render collision flag patch could not be applied.");
            }
        } while (false);
        enabled = false;
    }
    m_active.store(enabled, std::memory_order_seq_cst);
    if (!enabled) {
        m_clipping.store(false, std::memory_order_relaxed);
        m_ownCanFly.store(false, std::memory_order_relaxed);
    }
    if (!enabled) {
        spectatorview::release(spectatorview::User::CreativeNoClip);
    }

    if (enabled) {
        m_restorePending.store(false, std::memory_order_relaxed);
        m_ledger.clearDirty();

        m_clipGeneration.fetch_add(1, std::memory_order_acq_rel);
        if (!m_reported) {
            m_reported = true;
            log().info(L"CreativeNoClip: takes effect in creative only (spectator already passes through blocks)");
        }
        return;
    }

    m_reported = false;
    m_ledger.markAllDirty();
    m_restorePending.store(true, std::memory_order_relaxed);
}

void CreativeNoClip::shutdown()
{
    spectatorview::release(spectatorview::User::CreativeNoClip);
    m_pushMove.restore();
    m_pushSend.restore();
    m_pistonPush.restore();

    if (!m_active.load(std::memory_order_relaxed)
        && !m_restorePending.load(std::memory_order_relaxed)) {
        return;
    }

    m_active.store(false, std::memory_order_seq_cst);
    m_ledger.markAllDirty();
    m_restorePending.store(true, std::memory_order_relaxed);

    constexpr int kGiveUpMs = 2000;
    for (int waited = 0; waited < kGiveUpMs; waited += 10) {
        if (!m_restorePending.load(std::memory_order_relaxed)) {
            return;
        }
        Sleep(10);
    }
    do {
        static std::atomic_bool nbTold{false};
        if (!nbTold.exchange(true)) {
            notice::failOnce("CreativeNoClip.notice363", L"CreativeNoClip: gave up waiting for the restore (the game is not ticking)", "CreativeNoClip: gave up waiting for the restore (the game is not ticking)");
        }
    } while (false);
}

}
