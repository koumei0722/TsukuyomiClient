#include "modules/DebugStick.h"
#include "core/Notice.h"

#include "bot/BotNet.h"
#include "bot/GameCodec.h"
#include "bot/GamePath.h"
#include "config/Config.h"
#include "core/Logger.h"
#include "core/Strings.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/ChatCommand.h"
#include "game/ClientChat.h"
#include "game/DebugStickLogic.h"
#include "game/GameCommand.h"
#include "game/GameData.h"
#include "game/PasteCommands.h"
#include "game/WorldEditLogic.h"
#include "game/WorldIdentity.h"
#include "hooks/Detours.h"
#include "input/Foreground.h"
#include "input/GameButtons.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "modules/FastBlockBreakLogic.h"
#include "modules/HandRestock.h"
#include "replay/BedrockLang.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <exception>
#include <format>

namespace tsukuyomi {
namespace {

constexpr std::size_t kMaxQueuedClicks = 16;
constexpr unsigned long long kReplyWaitMs = 3000;
constexpr std::size_t kHitKind = 0x18;
constexpr std::size_t kHitBlockPos = 0x20;
constexpr std::int32_t kHitKindBlock = 0;

bool readPlayerVtable(void* gameMode, std::size_t offset, void*& vtable)
{
    if (!memory::plausiblePointer(gameMode)) return false;
    __try {
        void* player = *reinterpret_cast<void**>(static_cast<std::byte*>(gameMode) + offset);
        if (!memory::plausiblePointer(player)) return false;
        vtable = *reinterpret_cast<void**>(player);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void clearDestroyResult(bool* out)
{
    if (!out || !memory::isWritable(out, sizeof(*out))) return;
    __try {
        *out = false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void show(modtext::Text text)
{
    if (!clientchat::showActionBar(text.resolve())) chatcommand::postNotice(std::move(text));
}

bool prepareReads(std::uint64_t& knownWorld, bool& knownSet)
{
    const auto world = blockwrite::worldGeneration();
    if (knownSet && knownWorld == world) return true;
    blocks::Table table;
    if (!blocks::resolve({}, table)) return false;
    std::vector<const void*> known;
    for (const auto& [name, block] : table) {
        (void)name;
        known.push_back(block);
        blocks::appendStateVariants(block, known);
    }
    blockwrite::setKnownBlocks(known.data(), known.size());
    knownSet = true;
    knownWorld = world;
    return true;
}

const void* blockAt(void* region, const std::array<std::int32_t, 3>& pos)
{
    void* const sub = blockwrite::findSubChunk(region, pos[0], pos[1], pos[2]);
    if (!sub) return nullptr;
    blockwrite::noteLiveSubChunk(sub);
    return blockwrite::readBlockOf(sub, 0, blockwrite::beIndexOf(pos[0], pos[1], pos[2]));
}

}

DebugStick& DebugStick::instance()
{
    static DebugStick module;
    return module;
}

void DebugStick::onScansReady()
{
    const auto& scanner = Scanner::instance();
    const auto* playerRef = scanner.address(Target::PlayerVtableRef);
    const auto* continueAt = scanner.address(Target::GameModeContinueDestroyBlock);
    const auto* stopAt = scanner.address(Target::GameModeStopDestroyBlock);
    fastblockbreak::Offsets offsets;
    if (playerRef && memory::isReadable(playerRef, 7) && memory::isReadable(continueAt, 94)
        && memory::isReadable(stopAt, 47) && fastblockbreak::readOffsets({continueAt, 94}, {stopAt, 47}, offsets)) {
        m_localPlayerVtable = memory::ripTarget(playerRef, 3);
        m_playerOffset = offsets.player;
    } else {
        log().warn(L"DebugStick: local GameMode could not be resolved; clicks are unavailable");
    }
    auto& buttons = GameButtons::instance();
    m_buttons[0] = buttons.watchButton(gamebuttonlogic::button::destroyOrAttack);
    m_buttons[1] = buttons.watchButton(gamebuttonlogic::button::buildOrInteract);
    m_sneak = buttons.watchButton(gamebuttonlogic::button::sneak);
    m_ready.store(m_localPlayerVtable != nullptr, std::memory_order_release);
}

std::string DebugStick::item() const
{
    std::lock_guard lock(m_settingsLock);
    return m_item;
}

MenuItem DebugStick::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(menu::text(L"Item", [this] { return toUtf16(item()); }, [this](std::wstring text) {
        const std::array words{toUtf8(text)};
        if (auto parsed = worldedit::parseBlock(words); parsed && parsed->states.empty()) {
            std::lock_guard lock(m_settingsLock);
            m_item = std::move(parsed->name);
        }
    }, TextInputKind::FreeText));
    children.push_back(menu::toggle(L"Block entities", [this] { return m_allowBlockEntities.load(); },
        [this] { m_allowBlockEntities.store(!m_allowBlockEntities.load()); }));
    auto menuItem = menu::submenu(name(), std::move(children));
    menuItem.isOn = [this] { return enabled(); };
    return menuItem;
}

void DebugStick::loadConfig(const Json& section)
{
    auto base = section;
    base.erase("keys");
    Module::loadConfig(base);
    if (const auto it = section.find("item"); it != section.end()) {
        const std::array words{it->is_string() ? it->get<std::string>() : std::string{}};
        if (auto parsed = worldedit::parseBlock(words); parsed && parsed->states.empty()) {
            std::lock_guard lock(m_settingsLock);
            m_item = std::move(parsed->name);
        } else rejectConfig("item");
    }
    m_allowBlockEntities.store(Config::getBool(section, "blockEntities", false));
}

void DebugStick::saveConfig(Json& section) const
{
    Module::saveConfig(section);
    section.erase("keys");
    section["item"] = item();
    section["blockEntities"] = m_allowBlockEntities.load();
}

DebugStick::World DebugStick::currentWorld()
{
    return {blockwrite::regionGeneration(), worldidentity::snapshot().entry};
}

bool DebugStick::holding(void* gameMode) const
{
    if (!enabled() || !m_ready.load(std::memory_order_acquire)) return false;
    void* vtable = nullptr;
    return readPlayerVtable(gameMode, m_playerOffset, vtable) && vtable == m_localPlayerVtable
           && HandRestock::instance().mainHandItemName() == item();
}

bool DebugStick::onBuildBlock(void* gameMode, const void* pos, bool& handled)
{
    (void)pos;
    handled = holding(gameMode);
    return handled;
}

bool DebugStick::onStartDestroyBlock(void* gameMode, const void* pos, bool* out)
{
    (void)pos;
    if (!holding(gameMode)) return false;
    clearDestroyResult(out);
    static std::atomic_bool logged{false};
    if (!logged.exchange(true)) log().info(L"DebugStick: left click consumed");
    return true;
}

void DebugStick::pollPresses()
{
    if (!m_ready.load(std::memory_order_acquire)) return;
    auto& buttons = GameButtons::instance();
    std::array<std::uint64_t, 2> seq{};
    for (std::size_t i = 0; i < seq.size(); ++i) seq[i] = buttons.buttonPressSeq(m_buttons[i]);
    const auto previous = std::exchange(m_seenPress, seq);
    if (!std::exchange(m_pressesSeen, true) || seq == previous || !enabled() || !input::isInGameplay()) return;
    if (HandRestock::instance().mainHandItemName() != item()) return;
    unsigned char hit[hooks::kHitResultBytes]{};
    std::int32_t kind = 0;
    Point pos{};
    if (!hooks::readHitResult(hit)) return;
    std::memcpy(&kind, hit + kHitKind, sizeof(kind));
    std::memcpy(pos.data(), hit + kHitBlockPos, sizeof(pos));
    if (kind != kHitKindBlock) return;
    const bool reverse = m_sneak >= 0 && buttons.buttonHeld(m_sneak);
    for (std::size_t i = 0; i < seq.size(); ++i) {
        for (auto n = seq[i] - previous[i]; n > 0 && m_clicks.size() < kMaxQueuedClicks; --n)
            m_clicks.push_back({m_world, pos, i == 1, reverse});
    }
}

void DebugStick::handle(const Click& click)
{
    void* const region = bot::gamepath::clientRegion();
    if (!region || !prepareReads(m_knownWorld, m_knownSet)) {
        show(modtext::Text{"tsukuyomi.actionbar.debugStick.cdebugstickWorldCannotRead", "\xC2\xA7" "cDebugStick: the world cannot be read"});
        return;
    }
    const void* const block = blockAt(region, click.pos);
    char name[256]{};
    std::vector<structure::StateValue> states;
    if (!block || !blocks::nameOfBlock(block, name, sizeof(name)) || !blocks::typedStatesOfBlock(block, states)) {
        show(modtext::Text{"tsukuyomi.actionbar.debugStick.cdebugstickCouldNotReadBlock", "\xC2\xA7" "cDebugStick: could not read the block"});
        return;
    }
    if (states.empty()) {
        show(modtext::Text{"tsukuyomi.actionbar.debugStick.hasNoProperties", "%s has no properties", {std::format("{}", name)}});
        return;
    }
    auto& selected = m_selected[name];
    if (!click.changeValue) {
        selected = debugstick::cycleProperty(states, selected, click.reverse ? -1 : 1);
        show(modtext::Text{"tsukuyomi.actionbar.debugStick.selected",
            "Selected \"%s\" (%s)", {std::format("{}", selected), std::format("{}", debugstick::valueOf(states, selected))}});
        return;
    }
    const auto property = debugstick::effectiveProperty(states, selected);
    selected = property;
    const bool hasBlockEntity = blocks::hasBlockEntity(block);
    std::vector<const void*> variants;
    blocks::appendStateVariants(block, variants);
    const auto self = std::ranges::find(variants, block);
    if (self == variants.end()) {
        show(modtext::Text{"tsukuyomi.actionbar.debugStick.cdebugstickBlockStateListCould",
            "\xC2\xA7" "cDebugStick: the block's state list could not be read"});
        return;
    }
    std::vector<debugstick::States> variantStates(variants.size());
    for (std::size_t i = 0; i < variants.size(); ++i)
        if (!blocks::typedStatesOfBlock(variants[i], variantStates[i])) variantStates[i].clear();
    const auto next = debugstick::nextVariant(variantStates, static_cast<std::size_t>(self - variants.begin()),
                                              property, click.reverse ? -1 : 1);
    if (!next) {
        show(modtext::Text{"tsukuyomi.actionbar.debugStick.hasNoOtherValues", "\"%s\" has no other values", {std::format("{}", property)}});
        return;
    }
    const auto message = modtext::Text{"tsukuyomi.actionbar.debugStick.details",
        "\"%s\" to %s", {std::format("{}", property), std::format("{}", debugstick::valueOf(variantStates[*next], property))}};
    if (!gamecommand::available()) {
        show(modtext::Text{"tsukuyomi.actionbar.debugStick.cdebugstickGameCommandExecutionUnavailable",
            "\xC2\xA7" "cDebugStick: game command execution is unavailable"});
        return;
    }
    if (bot::net::commandOutputTapActive()) {
        show(modtext::Text{"tsukuyomi.actionbar.debugStick.cdebugstickAnotherCommandJobRunning",
            "\xC2\xA7" "cDebugStick: another command job is running (WorldEdit)"});
        return;
    }
    if (hasBlockEntity && !m_allowBlockEntities.load()) {
        if (!debugstick::turnsWithStructure(states, property)) {
            show(modtext::Text{"tsukuyomi.actionbar.debugStick.cHasBlockEntityOnly",
                "\xC2\xA7" "c%s has a block entity; only its horizontal facing can be changed without clearing its contents (DebugStick: Block entities allows /setblock)",
                    {std::format("{}", name)}});
            return;
        }
        if (!m_structureDelete.empty()) {
            show(modtext::Text{"tsukuyomi.actionbar.debugStick.cleanupPending",
                              "DebugStick: a temporary structure still needs to be deleted"});
            return;
        }
        if (m_session == 0) m_session = (GetTickCount64() & 0xffff) | 0x10000;
        const auto structureName = std::format("tkds_{:x}_{}", m_session & 0xffff, m_nextStructure++);
        worldedit::Transform turn;
        turn.rotation = click.reverse ? 270 : 90;
        const worldedit::Box box{{click.pos[0], click.pos[1], click.pos[2]}, {click.pos[0], click.pos[1], click.pos[2]}};
        const auto save = worldedit::saveCommand(structureName, box);
        const auto load = worldedit::loadCommand(structureName, {click.pos[0], click.pos[1], click.pos[2]}, turn);
        m_structureDelete = "/structure delete " + structureName;
        m_structureWorld = click.world;
        m_cleanupAt = 0;
        const bool turned = sendCommand(save) && m_structureWorld == currentWorld() && sendCommand(load);
        deleteTemporaryStructure();
        if (!turned) return;
        Pending pending{click.pos, nullptr, {}, GameData::instance().replyMark(), Way::Structure};
        pending.before = block;
        pending.name = name;
        pending.property = property;
        pending.beforeStates = states;
        m_pending = std::move(pending);
        return;
    }
    std::string argument;
    if (!paste::blockArgument(name, variantStates[*next], argument)) {
        show(modtext::Text{"tsukuyomi.actionbar.debugStick.cdebugstickCouldNotWriteBlock", "\xC2\xA7" "cDebugStick: could not write the block states"});
        return;
    }
    if (!sendCommand(std::format("/setblock {} {} {} {}", click.pos[0], click.pos[1], click.pos[2], argument))) return;
    m_pending = Pending{click.pos, variants[*next], message, GameData::instance().replyMark()};
}

bool DebugStick::sendCommand(const std::string& command)
{
    bool handledByGame = false;
    if (!gamecommand::run(command, handledByGame)) {
        show(modtext::Text{"tsukuyomi.actionbar.debugStick.cdebugstickGameCommandExecutionFailed",
            "\xC2\xA7" "cDebugStick: game command execution failed"});
        return false;
    }
    static int logged = 0;
    if (logged < 4) {
        ++logged;
        log().info(L"DebugStick: command sent: {}", toUtf16(command));
    }
    return true;
}

void DebugStick::deleteTemporaryStructure()
{
    if (m_structureDelete.empty()) return;
    if (m_structureWorld != currentWorld()) {
        notice::failOnce("DebugStick.cleanupWorld", L"DebugStick: the world changed before the temporary structure could be deleted",
                         modtext::Text{"tsukuyomi.notice.DebugStick.cleanupWorld", "The world changed before DebugStick could delete a temporary structure."});
        m_structureDelete.clear();
        return;
    }
    const auto now = GetTickCount64();
    if (now < m_cleanupAt) return;
    bool handledByGame = false;
    if (!gamecommand::run(m_structureDelete, handledByGame)) {
        m_cleanupAt = now + 250;
        notice::failOnce("DebugStick.cleanupFailed", L"DebugStick: temporary structure deletion could not be sent",
                         modtext::Text{"tsukuyomi.notice.DebugStick.cleanupFailed", "DebugStick could not send the command to delete a temporary structure."});
        return;
    }
    m_structureDelete.clear();
}

void DebugStick::finishPending(modtext::Text message)
{
    m_pending.reset();
    if (!message.pattern.empty()) show(std::move(message));
}

void DebugStick::stepPending()
{
    if (!m_pending) return;
    auto& pending = *m_pending;
    const auto& game = GameData::instance();
    void* const region = bot::gamepath::clientRegion();
    const void* const now = region ? blockAt(region, pending.pos) : nullptr;
    if (pending.way == Way::Structure) {
        if (now && now != pending.before) {
            char name[256]{};
            std::vector<structure::StateValue> states;
            if (blocks::nameOfBlock(now, name, sizeof(name)) && pending.name == name && blocks::typedStatesOfBlock(now, states)
                && debugstick::onlyChanged(pending.beforeStates, states, pending.property)) {
                show(modtext::Text{"tsukuyomi.actionbar.debugStick.details",
                    "\"%s\" to %s", {std::format("{}", pending.property), std::format("{}", debugstick::valueOf(states, pending.property))}});
                m_pending.reset();
            } else {
                finishPending(modtext::Text{"tsukuyomi.actionbar.debugStick.cdebugstickStructureTurnedBlockInto",
                    "\xC2\xA7" "cDebugStick: /structure turned the block into %s (not only \"%s\")",
                        {std::format("{}", name), std::format("{}", pending.property)}});
            }
            return;
        }
        if (game.replyOverdue(pending.from, kReplyWaitMs))
            finishPending(modtext::Text{"tsukuyomi.actionbar.debugStick.cdebugstickBlockNotTurnedCheats",
                "\xC2\xA7" "cDebugStick: the block was not turned (cheats or operator permission may be missing)"});
        return;
    }
    if (now && now == pending.expected) {
        show(pending.message);
        m_pending.reset();
    } else if (game.replyOverdue(pending.from, kReplyWaitMs)) {
        finishPending(modtext::Text{"tsukuyomi.actionbar.debugStick.cdebugstickRequestedBlockStateNot",
            "\xC2\xA7" "cDebugStick: the requested block state was not confirmed"});
    }
}

void DebugStick::onPlayerViewUpdate() try
{
    const auto world = currentWorld();
    if (world != m_world) {
        finishPending({});
        m_world = world;
    }
    deleteTemporaryStructure();
    pollPresses();
    if (!enabled()) {
        finishPending({});
        m_clicks.clear();
        return;
    }
    stepPending();
    while (!m_pending && !m_clicks.empty()) {
        const auto click = m_clicks.front();
        m_clicks.erase(m_clicks.begin());
        if (click.world == m_world) handle(click);
    }
}
catch (const std::exception& e)
{
    finishPending({});
    chatcommand::postNotice(modtext::Text{"tsukuyomi.chat.debugStick.details", "DebugStick: %s", {std::format("{}", e.what())}});
}

}
