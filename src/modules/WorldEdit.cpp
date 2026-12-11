#include "modules/WorldEdit.h"

#include "bot/BotNet.h"
#include "bot/GamePath.h"
#include "bot/GameCodec.h"
#include "core/Logger.h"
#include "core/Strings.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/ChatCommandComplete.h"
#include "game/DebugLines.h"
#include "game/DebugScreenWorld.h"
#include "game/GameCommand.h"
#include "game/GameData.h"
#include "game/PlayerBlockPos.h"
#include "game/WorldIdentity.h"
#include "hooks/Detours.h"
#include "input/GameButtons.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "modules/FastBlockBreakLogic.h"
#include "modules/HandRestock.h"
#include "modules/Schematica.h"
#include "render/WorldMesh.h"
#include "replay/BedrockLang.h"

#include <Windows.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <cmath>
#include <exception>
#include <format>
#include <utility>

namespace tsukuyomi {
namespace {

using namespace worldedit;
using Reply = chatcommand::TextReply;

constexpr std::size_t kMaxInFlight = 16;
const modtext::Text kUsage{
    "tsukuyomi.cmd.we.usage",
    "/tk we pos1|pos2|hpos1|hpos2|chunk|clear|size|expand|contract|shift|outset|inset|set|walls|faces|center|line|"
    "replace|hollow|drain|fixwater|fixlava|sphere|hsphere|cyl|hcyl|pyramid|hpyramid|stack|move|copy|cut|paste|"
    "rotate|flip|count|distr|save|stop|wand"
};
constexpr std::size_t kMaxCommands = 20000;
constexpr int kMaxShapeRadius = 64;
constexpr int kMaxShapeHeight = 384;
constexpr int kMaxRepeat = 64;
constexpr std::uint64_t kMaxScanBlocks = 8'000'000;

Reply error(modtext::Text message) { return {{std::move(message)}, true}; }

std::optional<int> integer(std::string_view text)
{
    if (text.starts_with('+')) {
        text.remove_prefix(1);
        if (text.starts_with('-')) return std::nullopt;
    }
    if (text.empty()) return std::nullopt;
    int value = 0;
    const auto end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end) return std::nullopt;
    return value;
}

constexpr std::pair<std::string_view, Dir> kDirections[]{
    {"up", Dir::Up}, {"down", Dir::Down}, {"north", Dir::North}, {"south", Dir::South},
    {"east", Dir::East}, {"west", Dir::West}
};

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

std::string failureText(const bot::chat::Output& output)
{
    const auto line = std::ranges::find(output.lines, false, &bot::chat::OutputLine::success);
    if (line == output.lines.end()) return "The game reported zero successes";
    if (const auto lang = replay::loadLang()) {
        if (auto translated = lang->translate(line->key, line->params)) return std::move(*translated);
    }
    std::string text = line->key;
    for (const auto& param : line->params) text += " " + param;
    return text;
}

std::optional<Reply> checkBlocks(const std::vector<std::string>& names)
{
    blocks::Table table;
    const bool resolved = blocks::resolve(names, table);
    for (const auto& name : names)
        if (!table.contains(name)) return error(modtext::Text{"tsukuyomi.cmd.we.unknownBlock", "Unknown block: %s", {std::string(name)}});
    if (!resolved) return error(modtext::Text{"tsukuyomi.cmd.we.blockRegistryUnavailable", "WorldEdit: block registry is unavailable"});
    return std::nullopt;
}

void logResult(const std::string& line)
{
    static std::atomic<int> count{0};
    if (count.fetch_add(1) < 256) log().info(L"{}", toUtf16(line));
}

constexpr std::size_t kHitKind = 0x18;
constexpr std::size_t kHitBlockPos = 0x20;
constexpr std::int32_t kHitKindBlock = 0;

}

void worldedit::addTkCompletion(chatcommand::TkCommandSpec& spec, std::uint32_t firstEnumIndex,
                                std::optional<std::uint32_t> blockIndex)
{
    using chatcommand::CompletionEnum;
    using chatcommand::CompletionParam;
    using chatcommand::ParamType;

    const auto addEnum = [&](const char* param, const char* name, std::vector<std::string> values, bool optional = false) {
        const auto index = firstEnumIndex + static_cast<std::uint32_t>(spec.enums.size());
        spec.enums.push_back({name, std::move(values)});
        return CompletionParam{param, index, optional};
    };
    const auto sharedAction = [&](const char* value, const char* existing, const char* name) {
        const auto it = std::ranges::find(spec.enums, existing, &CompletionEnum::name);
        if (it == spec.enums.end()) return addEnum("action", name, {value});
        const auto index = firstEnumIndex + static_cast<std::uint32_t>(it - spec.enums.begin());
        if (it->values.size() == 1) return CompletionParam{"action", index, false};
        std::erase(it->values, value);
        const auto action = addEnum("action", name, {value});
        const auto count = spec.overloads.size();
        for (std::size_t i = 0; i < count; ++i) {
            auto overload = spec.overloads[i];
            const auto param = std::ranges::find_if(overload, [&](const auto& one) {
                return one.type == ParamType::Enum && one.enumIndex == index;
            });
            if (param != overload.end()) {
                param->enumIndex = action.enumIndex;
                spec.overloads.push_back(std::move(overload));
            }
        }
        return action;
    };
    const auto clear = sharedAction("clear", "TsukuyomiRestockPlain", "TsukuyomiClear");
    const auto stop = sharedAction("stop", "TsukuyomiBotSimpleAction", "TsukuyomiStop");
    const auto set = sharedAction("set", "TsukuyomiSet", "TsukuyomiSet");
    const auto we = addEnum("we", "TsukuyomiWE", {"we"});
    const auto simple = addEnum("action", "TsukuyomiWESimple",
                                {"pos1", "pos2", "hpos1", "hpos2", "chunk", "size", "distr", "cut", "paste", "wand",
                                 "drain", "fixwater", "fixlava"});
    const auto resize = addEnum("action", "TsukuyomiWEResize", {"expand", "contract", "shift"});
    const auto vert = addEnum("vert", "TsukuyomiWEVert", {"vert"});
    const auto outset = addEnum("action", "TsukuyomiWEOutset", {"outset", "inset"});
    const auto fill = addEnum("action", "TsukuyomiWEFill", {"walls", "faces", "center", "line"});
    const auto replace = addEnum("action", "TsukuyomiWEReplace", {"replace"});
    const auto copy = addEnum("action", "TsukuyomiWECopy", {"copy"});
    const auto entities = addEnum("entities", "TsukuyomiWEEntities", {"entities"}, true);
    const auto hollow = addEnum("action", "TsukuyomiWEHollow", {"hollow"});
    const auto stack = addEnum("action", "TsukuyomiWEStack", {"stack", "move"});
    const auto shape = addEnum("action", "TsukuyomiWEShape", {"sphere", "hsphere", "pyramid", "hpyramid"});
    const auto cyl = addEnum("action", "TsukuyomiWECyl", {"cyl", "hcyl"});
    const auto count = addEnum("action", "TsukuyomiWECount", {"count"});
    const auto rotate = addEnum("action", "TsukuyomiWERotate", {"rotate"});
    const auto flip = addEnum("action", "TsukuyomiWEFlip", {"flip"});
    const auto save = addEnum("action", "TsukuyomiWESave", {"save"});
    const auto axis = addEnum("axis", "TsukuyomiWEAxis", {"x", "z"}, true);
    const auto botFace = std::ranges::find(spec.enums, "TsukuyomiBotFace", &CompletionEnum::name);
    const auto direction = botFace != spec.enums.end()
        ? CompletionParam{"direction", firstEnumIndex + static_cast<std::uint32_t>(botFace - spec.enums.begin()), true}
        : addEnum("direction", "TsukuyomiWEDir", {"up", "down", "north", "south", "east", "west"}, true);

    const auto block = [&](const char* label) {
        return CompletionParam{label, blockIndex.value_or(0), false, blockIndex ? ParamType::Enum : ParamType::String};
    };
    const CompletionParam states{"states", 0, true, ParamType::BlockStates};
    auto& overloads = spec.overloads;
    overloads.push_back({we, simple});
    overloads.push_back({we, clear});
    overloads.push_back({we, stop});
    const CompletionParam amount{"amount", 0, false, ParamType::Int};
    const CompletionParam optionalAmount{"amount", 0, true, ParamType::Int};
    overloads.push_back({we, resize, amount, direction});
    overloads.push_back({we, resize, vert});
    overloads.push_back({we, outset, amount});
    overloads.push_back({we, copy, entities});
    overloads.push_back({we, hollow, {"thickness", 0, true, ParamType::Int}});
    overloads.push_back({we, stack, optionalAmount, direction});
    const auto blockForms = [&](auto add) {
        add(block("block"));
        if (blockIndex) add(CompletionParam{"block", 0, false, ParamType::String});
    };
    blockForms([&](CompletionParam b) {
        overloads.push_back({we, set, b, states});
        overloads.push_back({we, fill, b, states});
        overloads.push_back({we, shape, b, {"size", 0, false, ParamType::Int}});
        overloads.push_back({we, cyl, b, {"radius", 0, false, ParamType::Int}, {"height", 0, true, ParamType::Int}});
        overloads.push_back({we, count, b});
    });
    overloads.push_back({we, replace, block("from"), block("to"), states});
    if (blockIndex) {
        overloads.push_back({we, replace, {"from", 0, false, ParamType::String},
                             {"to", 0, false, ParamType::String}, states});
    }
    overloads.push_back({we, rotate, {"degrees", 0, false, ParamType::Int}});
    overloads.push_back({we, flip, axis});
    overloads.push_back({we, save, {"name", 0, false, ParamType::String}});
    overloads.push_back({we});
}

WorldEdit& WorldEdit::instance()
{
    static WorldEdit module;
    return module;
}

void WorldEdit::onScansReady()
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
        log().warn(L"WorldEdit: local GameMode could not be resolved; wand clicks are unavailable");
    }
    auto& buttons = GameButtons::instance();
    m_buttons[0] = buttons.watchButton(gamebuttonlogic::button::destroyOrAttack);
    m_buttons[1] = buttons.watchButton(gamebuttonlogic::button::buildOrInteract);
    m_wandReady.store(m_localPlayerVtable != nullptr, std::memory_order_release);
    m_session = static_cast<std::uint16_t>(GetTickCount64());
    chatcommand::registerRawCommand({"we"}, kUsage,
        [this](const auto& args, const auto& raw) {
            auto reply = command(args, raw);
            for (const auto& line : reply.lines) logResult(line.english());
            return reply;
        }, {}, true);
}

std::string WorldEdit::wandItem() const
{
    std::lock_guard lock(m_settingsLock);
    return m_wandItem;
}

MenuItem WorldEdit::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(menu::text(L"Wand item", [this] { return toUtf16(wandItem()); }, [this](std::wstring text) {
        const std::array words{toUtf8(text)};
        if (auto item = parseBlock(words); item && item->states.empty()) {
            std::lock_guard lock(m_settingsLock);
            m_wandItem = std::move(item->name);
        }
    }, TextInputKind::FreeText));
    children.push_back(menu::number(L"Commands per tick", [this] { return static_cast<float>(m_commandsPerTick.load()); },
        [this](float value) {
            if (std::isfinite(value)) m_commandsPerTick.store(static_cast<int>(std::clamp(value, 1.0F, 64.0F)));
        },
        true, 1.0F, 64.0F));
    auto item = menu::submenu(name(), std::move(children));
    item.isOn = [this] { return enabled(); };
    return item;
}

void WorldEdit::loadConfig(const Json& section)
{
    auto base = section;
    base.erase("keys");
    Module::loadConfig(base);
    if (const auto it = section.find("wandItem"); it != section.end()) {
        const std::array words{it->is_string() ? it->get<std::string>() : std::string{}};
        if (auto item = parseBlock(words); item && item->states.empty()) {
            std::lock_guard lock(m_settingsLock);
            m_wandItem = std::move(item->name);
        } else rejectConfig("wandItem");
    }
    if (const auto it = section.find("commandsPerTick"); it != section.end()) {
        if (it->is_number_integer())
            m_commandsPerTick.store(static_cast<int>(std::clamp(it->get<double>(), 1.0, 64.0)));
        else rejectConfig("commandsPerTick");
    }
}

void WorldEdit::saveConfig(Json& section) const
{
    Module::saveConfig(section);
    section.erase("keys");
    section["wandItem"] = wandItem();
    section["commandsPerTick"] = m_commandsPerTick.load();
}

WorldEdit::World WorldEdit::currentWorld()
{
    if (const auto dimension = bot::gamepath::playerDimension()) m_dimension.store(*dimension);
    return {blockwrite::worldGeneration(), worldidentity::snapshot().entry, m_dimension.load()};
}

bool WorldEdit::isWand(void* gameMode) const
{
    if (!enabled()) return false;
    void* vtable = nullptr;
    return readPlayerVtable(gameMode, m_playerOffset, vtable) && vtable == m_localPlayerVtable
           && HandRestock::instance().mainHandItemName() == wandItem();
}

void WorldEdit::queueCorner(std::size_t index, const void* pos)
{
    if (!m_armed[index].load()) return;
    Point point{};
    if (!pos || !memory::copyGuarded(pos, point.data(), sizeof(point)) || !m_armed[index].exchange(false)) return;
    const auto world = currentWorld();
    std::lock_guard lock(m_cornerLock);
    m_pendingCorners.push_back({world, point, index});
}

bool WorldEdit::onBuildBlock(void* gameMode, const void* pos, bool& handled)
{
    handled = m_wandReady.load(std::memory_order_acquire) && m_buttons[1] >= 0 && isWand(gameMode);
    if (handled) queueCorner(1, pos);
    return false;
}

bool WorldEdit::onStartDestroyBlock(void* gameMode, const void* pos, bool* out)
{
    if (!m_wandReady.load(std::memory_order_acquire) || m_buttons[0] < 0 || !isWand(gameMode)) return false;
    clearDestroyResult(out);
    queueCorner(0, pos);
    static std::atomic_bool logged{false};
    if (!logged.exchange(true)) log().info(L"WorldEdit: wand left click consumed");
    return true;
}

std::optional<Box> WorldEdit::selection() const
{
    if (!m_corners[0] || !m_corners[1]) return std::nullopt;
    return normalize(*m_corners[0], *m_corners[1]);
}

modtext::Text WorldEdit::setCorner(std::size_t index, const Point& pos)
{
    m_linesDirty = m_linesDirty || m_corners[index] != pos;
    m_corners[index] = pos;
    std::vector<std::string> params{std::to_string(index + 1), std::to_string(pos[0]), std::to_string(pos[1]), std::to_string(pos[2])};
    if (const auto box = selection()) {
        params.push_back(std::to_string(volume(*box)));
        return {"tsukuyomi.cmd.we.cornerWithVolume", "pos%s set to (%s, %s, %s) (%s blocks)", std::move(params)};
    }
    return {"tsukuyomi.cmd.we.corner", "pos%s set to (%s, %s, %s)", std::move(params)};
}

void WorldEdit::syncWorld()
{
    const auto world = currentWorld();
    if (m_world == world) return;
    if (m_job) finishJob(JobEnd::WorldChanged);
    if (m_scan) {
        m_scan.reset();
        chatcommand::postNotice(modtext::Text{"tsukuyomi.chat.worldEdit.countingStoppedWorldChanged", "WorldEdit: counting stopped (world changed)"});
    }
    m_world = world;
    m_linesDirty = m_linesDirty || m_corners[0].has_value() || m_corners[1].has_value();
    m_corners = {};
    m_clipboard.reset();
    m_savedNames.clear();
}

void WorldEdit::applyCorners()
{
    std::vector<Corner> corners;
    {
        std::lock_guard lock(m_cornerLock);
        corners.swap(m_pendingCorners);
    }
    if (!enabled()) return;
    for (const auto& corner : corners)
        if (corner.world == m_world) chatcommand::postNotice(setCorner(corner.index, corner.pos));
}

void WorldEdit::updateLines()
{
    const bool on = enabled();
    if (!m_linesDirty && m_linesEnabled == on) return;
    std::vector<worldmesh::DebugLine> lines;
    if (on) {
        if (const auto box = selection()) {
            float lo[3]{}, hi[3]{};
            for (int a = 0; a < 3; ++a) {
                lo[a] = static_cast<float>(box->lo[a]);
                hi[a] = static_cast<float>(double(box->hi[a]) + 1);
            }
            constexpr float color[]{1.0F, 0.9F, 0.3F, 1.0F};
            debuglines::boxLines(lo, hi, color, lines, debuglines::kStrokeWidth);
        }
        for (std::size_t i = 0; i < m_corners.size(); ++i) {
            if (!m_corners[i]) continue;
            float lo[3]{}, hi[3]{};
            for (int a = 0; a < 3; ++a) {
                lo[a] = static_cast<float>(double((*m_corners[i])[a]) + 0.25);
                hi[a] = static_cast<float>(double((*m_corners[i])[a]) + 0.75);
            }
            const float color[]{i == 0 ? 1.0F : 0.2F, 0.2F, i == 0 ? 0.2F : 1.0F, 1.0F};
            debuglines::boxLines(lo, hi, color, lines, debuglines::kStrokeWidth);
        }
    }
    worldmesh::setDebugLines(worldmesh::LineSource::WorldEdit, std::move(lines));
    m_linesEnabled = on;
    m_linesDirty = false;
}

Reply WorldEdit::command(const std::vector<std::string>& args, const std::vector<std::string>& raw) try
{
    if (!enabled()) return error(modtext::Text{"tsukuyomi.cmd.we.disabled", "WorldEdit is disabled"});
    syncWorld();
    applyCorners();
    if (args.empty()) return error(kUsage);
    const auto& action = args[0];
    if (action == "stop") {
        if (m_scan) {
            m_scan.reset();
            return {{modtext::Text{"tsukuyomi.cmd.we.stoppedCounting", "WorldEdit: stopped counting"}}};
        }
        if (!m_job) return error(modtext::Text{"tsukuyomi.cmd.we.noCommandJobRunning", "WorldEdit: no command job is running"});
        m_job->end = JobEnd::Stopped;
        return {{modtext::Text{"tsukuyomi.cmd.we.stoppedSendingCommands", "WorldEdit: stopped sending commands"}}};
    }
    if (m_job || m_scan) return error(modtext::Text{"tsukuyomi.cmd.we.busyUseTkWeStop", "busy; use /tk we stop"});
    if (action == "pos1" || action == "pos2") {
        Point pos{};
        if (!playerpos::blockPos(pos[0], pos[1], pos[2])) return error(modtext::Text{"tsukuyomi.cmd.we.playerPositionUnavailable",
            "WorldEdit: player position is unavailable"});
        return {{setCorner(action == "pos1" ? 0 : 1, pos)}};
    }
    if (action == "hpos1" || action == "hpos2") {
        unsigned char hit[hooks::kHitResultBytes]{};
        std::int32_t kind = -1;
        Point pos{};
        if (!hooks::readHitResult(hit)) return error(modtext::Text{"tsukuyomi.cmd.we.crosshairTargetUnavailable",
            "WorldEdit: the crosshair target is unavailable"});
        std::memcpy(&kind, hit + kHitKind, sizeof(kind));
        std::memcpy(pos.data(), hit + kHitBlockPos, sizeof(pos));
        if (kind != kHitKindBlock) return error(modtext::Text{"tsukuyomi.cmd.we.notLookingAtBlock", "WorldEdit: not looking at a block"});
        return {{setCorner(action == "hpos1" ? 0 : 1, pos)}};
    }
    if (action == "chunk") {
        Point feet{};
        int minY = 0, maxY = 0;
        if (!playerpos::blockPos(feet[0], feet[1], feet[2])) return error(modtext::Text{"tsukuyomi.cmd.we.playerPositionUnavailable",
            "WorldEdit: player position is unavailable"});
        if (!debugworld::worldHeightAt(feet[0], feet[2], minY, maxY)) return error(modtext::Text{"tsukuyomi.cmd.we.worldHeightUnavailable",
            "WorldEdit: world height is unavailable"});
        const auto box = chunkBox(feet[0], feet[2], minY, maxY - 1);
        m_corners = {Point{box.lo[0], box.lo[1], box.lo[2]}, Point{box.hi[0], box.hi[1], box.hi[2]}};
        m_linesDirty = true;
        return {{modtext::Text{"tsukuyomi.cmd.we.chunkSelectedBlocks",
            "WorldEdit: chunk (%s, %s) selected (%s blocks)",
                {std::format("{}", box.lo[0] >> 4), std::format("{}", box.lo[2] >> 4), std::format("{}", volume(box))}}}};
    }
    if (action == "sphere" || action == "hsphere" || action == "cyl" || action == "hcyl" || action == "pyramid"
        || action == "hpyramid")
        return drawShape(action, std::span(args).subspan(1), std::span(raw).subspan(1));
    if (action == "clear") {
        m_linesDirty = m_linesDirty || m_corners[0].has_value() || m_corners[1].has_value();
        m_corners = {};
        return {{modtext::Text{"tsukuyomi.cmd.we.selectionCleared", "WorldEdit: selection cleared"}}};
    }
    if (action == "wand") {
        Job job;
        job.name = action;
        job.commands.push_back("/give @s " + wandItem());
        return startJob(std::move(job));
    }
    if (action == "paste" || action == "rotate" || action == "flip")
        return editClipboard(action, std::span(args).subspan(1));
    const auto box = selection();
    if (!box) return error(modtext::Text{"tsukuyomi.cmd.we.setBothCornersFirst", "WorldEdit: set both corners first"});
    if (action == "size") {
        const auto dimensions = size(*box);
        return {{modtext::Text{"tsukuyomi.cmd.we.xXBlocks",
            "%s x %s x %s (%s blocks)",
                {std::format("{}", dimensions[0]), std::format("{}", dimensions[1]), std::format("{}", dimensions[2]), std::format("{}", volume(*box))}}}};
    }
    if (action == "expand" || action == "contract" || action == "shift" || action == "outset" || action == "inset")
        return editSelection(action, *box, std::span(args).subspan(1));
    if (action == "set" || action == "replace" || action == "walls" || action == "faces" || action == "center"
        || action == "line")
        return fillSelection(action, *box, std::span(raw).subspan(1));
    if (action == "hollow") return reshapeSelection(action, *box, std::span(args).subspan(1));
    if (action == "drain" || action == "fixwater" || action == "fixlava") return liquidSelection(action, *box);
    if (action == "stack" || action == "move") return moveSelection(action, *box, std::span(args).subspan(1));
    if (action == "count" || action == "distr") {
        if ((action == "count") != (raw.size() == 2)) return error(action == "count" ? modtext::Text{"tsukuyomi.cmd.we.countBlock",
            "Usage: /tk we count <block>"} : modtext::Text{"tsukuyomi.cmd.we.distr",
            "Usage: /tk we distr"});
        return startScan(*box, std::span(raw).subspan(1));
    }
    if (action == "copy" || action == "cut") return copySelection(action, *box, std::span(args).subspan(1));
    if (action == "save" && raw.size() == 2) {
        std::string_view name = raw[1];
        if (name.size() >= 2 && name.front() == '"' && name.back() == '"') {
            name.remove_prefix(1);
            name.remove_suffix(1);
        }
        if (!Schematica::instance().requestBoxSave(box->lo, box->hi, toUtf16(std::string(name))))
            return error(modtext::Text{"tsukuyomi.cmd.we.schematicaAlreadySaving", "WorldEdit: Schematica is already saving"});
        return {};
    }
    return error(kUsage);
}
catch (const std::exception& e)
{
    return error(modtext::Text{"tsukuyomi.cmd.we.details", "WorldEdit: %s", {std::format("{}", e.what())}});
}

Reply WorldEdit::editSelection(const std::string& action, const Box& box, std::span<const std::string> args)
{
    if (args.size() == 1 && args[0] == "vert") {
        if (action != "expand") return error(modtext::Text{"tsukuyomi.cmd.we.expandVert", "Usage: /tk we expand vert"});
        Point feet{};
        int minY = 0, maxY = 0;
        if (!playerpos::blockPos(feet[0], feet[1], feet[2]) || !debugworld::worldHeightAt(feet[0], feet[2], minY, maxY))
            return error(modtext::Text{"tsukuyomi.cmd.we.worldHeightUnavailable", "WorldEdit: world height is unavailable"});
        const auto changed = verticalSpan(box, minY, maxY - 1);
        setSelection(changed);
        return {{modtext::Text{"tsukuyomi.cmd.we.expandVertBlocks", "WorldEdit: expand vert (%s blocks)", {std::format("{}", volume(changed))}}}};
    }
    const auto amount = args.empty() ? std::nullopt : integer(args[0]);
    if (!amount || *amount < 0 || args.size() > 2) return error(modtext::Text{"tsukuyomi.cmd.we.enterNonnegativeDistance",
        "WorldEdit: enter a nonnegative distance"});
    if (action == "outset" || action == "inset") {
        if (args.size() != 1) return error(modtext::Text{"tsukuyomi.cmd.we.amount", "Usage: /tk we %s <amount>", {std::format("{}", action)}});
        const auto changed = action == "outset" ? outset(box, *amount) : inset(box, *amount);
        setSelection(changed);
        return {{modtext::Text{"tsukuyomi.cmd.we.blocks",
            "WorldEdit: %s (%s blocks)", {std::format("{}", action), std::format("{}", volume(changed))}}}};
    }
    const auto view = GameData::instance().playerView();
    auto dir = dirFromView(view.yaw, view.pitch);
    if (args.size() == 2) {
        const auto found = std::ranges::find(kDirections, args[1], &std::pair<std::string_view, Dir>::first);
        if (found == std::end(kDirections)) return error(modtext::Text{"tsukuyomi.cmd.we.unknownDirection", "WorldEdit: unknown direction"});
        dir = found->second;
    }
    const auto changed = action == "expand" ? expand(box, *amount, dir)
                       : action == "contract" ? contract(box, *amount, dir) : shift(box, *amount, dir);
    setSelection(changed);
    return {{modtext::Text{"tsukuyomi.cmd.we.blocks", "WorldEdit: %s (%s blocks)", {std::format("{}", action), std::format("{}", volume(changed))}}}};
}

void WorldEdit::setSelection(const Box& changed)
{
    if (!m_corners[0] || !m_corners[1]) {
        m_corners = {Point{changed.lo[0], changed.lo[1], changed.lo[2]}, Point{changed.hi[0], changed.hi[1], changed.hi[2]}};
        m_linesDirty = true;
        return;
    }
    for (int a = 0; a < 3; ++a) {
        const auto axis = static_cast<std::size_t>(a);
        const bool reversed = (*m_corners[0])[axis] > (*m_corners[1])[axis];
        (*m_corners[0])[axis] = reversed ? changed.hi[a] : changed.lo[a];
        (*m_corners[1])[axis] = reversed ? changed.lo[a] : changed.hi[a];
    }
    m_linesDirty = true;
}

Reply WorldEdit::fillSelection(const std::string& action, const Box& box, std::span<const std::string> args)
{
    const bool replacing = action == "replace";
    if (replacing && args.size() < 2) return error(modtext::Text{"tsukuyomi.cmd.we.replaceFromStates", "Usage: /tk we replace <from> <to> [states]"});
    const auto from = replacing ? parseBlock(args.first(1)) : std::nullopt;
    const auto to = parseBlock(args.subspan(replacing ? 1 : 0));
    if (!to || (replacing && !from)) return error(modtext::Text{"tsukuyomi.cmd.we.invalidBlockSpecification",
        "WorldEdit: invalid block specification"});
    std::vector<std::string> names{to->name};
    if (from && from->name != to->name) names.push_back(from->name);
    if (auto failure = checkBlocks(names)) return std::move(*failure);
    if (!from) {
        std::vector<Box> boxes;
        if (action == "walls") boxes = walls(box);
        else if (action == "faces") boxes = faces(box);
        else if (action == "center") boxes = {centerBox(box)};
        else if (action == "line") {
            const auto dimensions = worldedit::size(box);
            if (std::ranges::max(dimensions) > 1000000) return error(modtext::Text{"tsukuyomi.cmd.we.lineExceedsOneMillionCell",
                "WorldEdit: line exceeds the one-million-cell scan budget"});
            boxes = lineBoxes(*m_corners[0], *m_corners[1]);
        }
        else boxes = {box};
        return fillBoxes(action, boxes, *to);
    }
    Job job;
    job.name = action;
    if (volume(box) > kMaxCommands * 32768ULL) return error(modtext::Text{"tsukuyomi.cmd.we.selectionExceedsCommandBudget",
        "WorldEdit: selection exceeds the command budget"});
    for (const auto& tile : splitFill(box)) job.commands.push_back(replaceCommand(tile, *to, *from));
    return startJob(std::move(job));
}

Reply WorldEdit::fillBoxes(std::string name, const std::vector<Box>& boxes, const BlockSpec& block)
{
    Job job;
    job.name = std::move(name);
    for (const auto& part : boxes) {
        const auto remaining = kMaxCommands - job.commands.size();
        if (volume(part) > remaining * 32768ULL) return error(modtext::Text{"tsukuyomi.cmd.we.selectionExceedsCommandBudget",
            "WorldEdit: selection exceeds the command budget"});
        const auto tiles = splitFill(part);
        if (tiles.size() > remaining) return error(modtext::Text{"tsukuyomi.cmd.we.selectionExceedsCommandBudget",
            "WorldEdit: selection exceeds the command budget"});
        for (const auto& tile : tiles) job.commands.push_back(fillCommand(tile, block));
    }
    return startJob(std::move(job));
}

Reply WorldEdit::reshapeSelection(const std::string& action, const Box& box, std::span<const std::string> args)
{
    const auto thickness = args.empty() ? std::optional<int>{1} : integer(args[0]);
    if (!thickness || *thickness < 1 || args.size() > 1) return error(modtext::Text{"tsukuyomi.cmd.we.hollowThickness",
        "Usage: /tk we hollow [thickness]"});
    const auto inner = interior(box, *thickness);
    if (!inner) return error(modtext::Text{"tsukuyomi.cmd.we.selectionHasNoInsideHollow", "WorldEdit: the selection has no inside to hollow out"});
    return fillBoxes(action, {*inner}, {"minecraft:air", {}});
}

Reply WorldEdit::liquidSelection(const std::string& action, const Box& box)
{
    const BlockSpec air{"minecraft:air", {}};
    std::vector<std::pair<BlockSpec, BlockSpec>> pairs;
    if (action == "drain") {
        for (const auto* name : {"minecraft:water", "minecraft:flowing_water", "minecraft:lava", "minecraft:flowing_lava"})
            pairs.push_back({air, {name, {}}});
    } else {
        const std::string liquid = action == "fixwater" ? "minecraft:water" : "minecraft:lava";
        const BlockSpec source{liquid, "[\"liquid_depth\"=0]"};
        pairs.push_back({source, {action == "fixwater" ? "minecraft:flowing_water" : "minecraft:flowing_lava", {}}});
        for (int depth = 1; depth <= 15; ++depth)
            pairs.push_back({source, {liquid, std::format("[\"liquid_depth\"={}]", depth)}});
    }
    Job job;
    job.name = action;
    if (volume(box) > kMaxCommands * 32768ULL / pairs.size()) return error(modtext::Text{"tsukuyomi.cmd.we.selectionExceedsCommandBudget",
        "WorldEdit: selection exceeds the command budget"});
    for (const auto& tile : splitFill(box))
        for (const auto& [to, from] : pairs) job.commands.push_back(replaceCommand(tile, to, from));
    return startJob(std::move(job));
}

std::string WorldEdit::tempName()
{
    return std::format("tkwe_{:04x}_t{}", m_session, m_nextTile++);
}

Reply WorldEdit::moveSelection(const std::string& action, const Box& box, std::span<const std::string> args)
{
    const auto amount = args.empty() ? std::optional<int>{1} : integer(args[0]);
    if (!amount || *amount < 1 || args.size() > 2) return error(modtext::Text{"tsukuyomi.cmd.we.countDirection",
        "Usage: /tk we %s [count] [direction]", {std::format("{}", action)}});
    if (action == "stack" && *amount > kMaxRepeat) return error(modtext::Text{"tsukuyomi.cmd.we.stackUpTimes",
        "WorldEdit: stack up to %s times", {std::format("{}", kMaxRepeat)}});
    const auto view = GameData::instance().playerView();
    auto dir = dirFromView(view.yaw, view.pitch);
    if (args.size() == 2) {
        const auto found = std::ranges::find(kDirections, args[1], &std::pair<std::string_view, Dir>::first);
        if (found == std::end(kDirections)) return error(modtext::Text{"tsukuyomi.cmd.we.unknownDirection", "WorldEdit: unknown direction"});
        dir = found->second;
    }
    Job job;
    job.name = action;
    if (!tilesFit(box, {64, 384, 64}, kMaxCommands) || (action != "stack" && volume(box) > kMaxCommands * 32768ULL)) return error(modtext::Text{"tsukuyomi.cmd.we.selectionExceedsCommandBudget",
        "WorldEdit: selection exceeds the command budget"});
    const auto tiles = structureTiles(box);
    if (tiles.size() > kMaxCommands / (action == "stack" ? static_cast<size_t>(*amount) + 2 : 3)) return error(modtext::Text{"tsukuyomi.cmd.we.selectionExceedsCommandBudget",
        "WorldEdit: selection exceeds the command budget"});
    std::vector<std::string> names;
    for (const auto& tile : tiles) {
        names.push_back(tempName());
        job.commands.push_back(saveCommand(names.back(), tile));
    }
    job.saveEnd = job.commands.size();
    const auto place = [&](const Placement& offset) {
        for (std::size_t i = 0; i < tiles.size(); ++i) {
            const Placement at{tiles[i].lo[0] + offset[0], tiles[i].lo[1] + offset[1], tiles[i].lo[2] + offset[2]};
            job.commands.push_back(loadCommand(names[i], at, {}));
        }
    };
    if (action == "stack") {
        for (int k = 1; k <= *amount; ++k) place(stackOffset(box, dir, k));
    } else {
        for (const auto& tile : splitFill(box)) job.commands.push_back(fillCommand(tile, {"minecraft:air", {}}));
        job.loadStart = job.commands.size();
        for (std::size_t i = 0; i < tiles.size(); ++i) job.recovery.emplace_back(Tile{tiles[i], names[i]});
        const auto step = unit(dir);
        place({std::int64_t(step[0]) * *amount, std::int64_t(step[1]) * *amount, std::int64_t(step[2]) * *amount});
        job.moveTo = shift(box, *amount, dir);
    }
    job.cleanupStart = job.commands.size();
    for (const auto& name : names) job.commands.push_back("/structure delete " + name);
    return startJob(std::move(job));
}

Reply WorldEdit::drawShape(const std::string& action, std::span<const std::string> args, std::span<const std::string> raw)
{
    const bool cylinder = action == "cyl" || action == "hcyl";
    const bool hollow = action.starts_with('h');
    const auto usage = cylinder ? modtext::Text{"tsukuyomi.cmd.we.shapeUsage",
        "Usage: /tk we %s <block> <radius> [height]", {std::format("{}", action)}} : modtext::Text{"tsukuyomi.cmd.we.shapeUsageDetails",
        "Usage: /tk we %s <block> <%s>", {std::format("{}", action), std::format("{}", action.ends_with("pyramid") ? "height" : "radius")}};
    if (args.size() < 2 || args.size() > (cylinder ? 3U : 2U)) return error(usage);
    const auto block = parseBlock(raw.first(1));
    const auto size = integer(args[1]);
    const auto height = args.size() == 3 ? integer(args[2]) : std::optional<int>{1};
    if (!block) return error(modtext::Text{"tsukuyomi.cmd.we.invalidBlockSpecification", "WorldEdit: invalid block specification"});
    if (!size || !height || *size < 1 || *height < 1) return error(usage);
    const bool pyramid = action.ends_with("pyramid");
    if ((!pyramid && *size > kMaxShapeRadius) || *size > kMaxShapeHeight || *height > kMaxShapeHeight)
        return error(modtext::Text{"tsukuyomi.cmd.we.radiusUpHeightUp",
            "WorldEdit: radius up to %s, height up to %s", {std::format("{}", kMaxShapeRadius), std::format("{}", kMaxShapeHeight)}});
    if (pyramid && *size > kMaxShapeRadius * 2) return error(modtext::Text{"tsukuyomi.cmd.we.pyramidHeightUp",
        "WorldEdit: pyramid height up to %s", {std::format("{}", kMaxShapeRadius * 2)}});
    if (auto failure = checkBlocks({block->name})) return std::move(*failure);
    Point feet{};
    if (!playerpos::blockPos(feet[0], feet[1], feet[2])) return error(modtext::Text{"tsukuyomi.cmd.we.playerPositionUnavailable",
        "WorldEdit: player position is unavailable"});
    const auto shape = action.ends_with("sphere") ? Shape::Sphere : cylinder ? Shape::Cylinder : Shape::Pyramid;
    return fillBoxes(action, shapeBoxes(shape, feet, *size, pyramid ? *size : *height, hollow), *block);
}

Reply WorldEdit::startScan(const Box& box, std::span<const std::string> raw)
{
    if (volume(box) > kMaxScanBlocks) return error(modtext::Text{"tsukuyomi.cmd.we.countUpBlocks",
        "WorldEdit: count up to %s blocks", {std::format("{}", kMaxScanBlocks)}});
    Scan scan;
    scan.box = box;
    scan.world = m_world;
    if (!raw.empty()) {
        const auto block = parseBlock(raw.first(1));
        if (!block || !block->states.empty()) return error(modtext::Text{"tsukuyomi.cmd.we.giveBlockNameWithoutStates",
            "WorldEdit: give a block name without states"});
        if (auto failure = checkBlocks({block->name})) return std::move(*failure);
        scan.filter = block->name;
    }
    int minY = 0, maxY = 0;
    if (debugworld::worldHeightAt(box.lo[0], box.lo[2], minY, maxY)) {
        scan.box.lo[1] = std::max(scan.box.lo[1], minY);
        scan.box.hi[1] = std::min(scan.box.hi[1], maxY - 1);
        if (scan.box.lo[1] > scan.box.hi[1]) return error(modtext::Text{"tsukuyomi.cmd.we.selectionOutsideWorldHeight",
            "WorldEdit: the selection is outside the world height"});
    }
    const auto section = [](std::int32_t v) { return static_cast<std::int32_t>(std::floor(v / 16.0)); };
    for (auto sx = section(scan.box.lo[0]); sx <= section(scan.box.hi[0]); ++sx)
        for (auto sy = section(scan.box.lo[1]); sy <= section(scan.box.hi[1]); ++sy)
            for (auto sz = section(scan.box.lo[2]); sz <= section(scan.box.hi[2]); ++sz)
                scan.sections.push_back({sx, sy, sz});
    const auto total = volume(scan.box);
    m_scan.emplace(std::move(scan));
    return {{modtext::Text{"tsukuyomi.cmd.we.countingBlocks", "WorldEdit: counting %s blocks", {std::format("{}", total)}}}};
}

void WorldEdit::stepScan()
{
    if (!m_scan) return;
    auto& scan = *m_scan;
    const auto fail = [&](modtext::Text message) {
        m_scan.reset();
        chatcommand::postNotice(std::move(message));
    };
    if (!enabled()) return fail(modtext::Text{"tsukuyomi.chat.worldEdit.countingStoppedDisabled", "WorldEdit: counting stopped (disabled)"});
    if (scan.world != m_world) return fail(modtext::Text{"tsukuyomi.chat.worldEdit.countingStoppedWorldChanged",
        "WorldEdit: counting stopped (world changed)"});
    void* const region = blockwrite::renderRegion();
    if (!region) return fail(modtext::Text{"tsukuyomi.chat.worldEdit.worldCannotRead", "WorldEdit: the world cannot be read"});
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4);
    while (scan.next < scan.sections.size() && std::chrono::steady_clock::now() < deadline) {
        const auto [sx, sy, sz] = scan.sections[scan.next];
        const int base[3]{sx * 16, sy * 16, sz * 16};
        void* const sub = blockwrite::findSubChunk(region, base[0], base[1], base[2]);
        const bool air = !sub && blockwrite::lastFindWasAboveTop();
        if (sub) blockwrite::noteSubChunkAt(base[0], base[1], base[2], sub);
        else if (!air) return fail(modtext::Text{"tsukuyomi.chat.worldEdit.someChunksNotLoadedMove",
            "WorldEdit: some chunks are not loaded; move closer and try again"});
        int lo[3]{}, hi[3]{};
        for (int a = 0; a < 3; ++a) {
            lo[a] = std::max(base[a], scan.box.lo[a]);
            hi[a] = std::min(base[a] + 15, scan.box.hi[a]);
        }
        const auto cells = std::uint64_t(hi[0] - lo[0] + 1) * (hi[1] - lo[1] + 1) * (hi[2] - lo[2] + 1);
        if (air) {
            scan.counts["minecraft:air"] += cells;
        } else {
            for (int x = lo[0]; x <= hi[0]; ++x)
                for (int y = lo[1]; y <= hi[1]; ++y)
                    for (int z = lo[2]; z <= hi[2]; ++z) {
                        const void* const block = blockwrite::readBlockOf(sub, 0, blockwrite::beIndexOf(x, y, z));
                        if (!block) return fail(modtext::Text{"tsukuyomi.chat.worldEdit.couldNotReadAllBlocks",
                            "WorldEdit: could not read all blocks; move closer and try again"});
                        auto [it, added] = scan.names.try_emplace(block);
                        if (added) {
                            char name[256]{};
                            if (!blocks::nameOfBlock(block, name, sizeof(name))) return fail(modtext::Text{"tsukuyomi.chat.worldEdit.couldNotReadBlockName",
                                "WorldEdit: could not read a block name"});
                            it->second = name;
                        }
                        ++scan.counts[it->second];
                    }
        }
        scan.cells += cells;
        ++scan.next;
    }
    if (scan.next < scan.sections.size()) return;
    std::vector<modtext::Text> lines;
    if (!scan.filter.empty()) {
        const auto it = scan.counts.find(scan.filter);
        const auto n = it == scan.counts.end() ? 0 : it->second;
        lines.push_back(modtext::Text{"tsukuyomi.chat.worldEdit.xBlocks",
            "WorldEdit: %s x %s in %s blocks", {std::format("{}", n), std::format("{}", scan.filter), std::format("{}", scan.cells)}});
    } else {
        std::vector<std::pair<std::string, std::uint64_t>> sorted(scan.counts.begin(), scan.counts.end());
        std::erase_if(sorted, [](const auto& one) { return one.first == "minecraft:air"; });
        std::ranges::sort(sorted, [](const auto& a, const auto& b) { return std::tie(b.second, a.first) < std::tie(a.second, b.first); });
        std::uint64_t solid = 0;
        for (const auto& one : sorted) solid += one.second;
        lines.push_back(modtext::Text{"tsukuyomi.chat.worldEdit.nonAirBlocksTypes",
            "WorldEdit: %s non-air blocks in %s (%s types)",
                {std::format("{}", solid), std::format("{}", scan.cells), std::format("{}", sorted.size())}});
        constexpr std::size_t kShown = 12;
        for (std::size_t i = 0; i < sorted.size() && i < kShown; ++i)
            lines.push_back(modtext::Text{"tsukuyomi.chat.worldEdit.detailsDetails",
                "  %s %s (%s%%)",
                    {std::format("{}", sorted[i].second), std::format("{}", sorted[i].first), std::format("{:.1f}", solid ? 100.0 * double(sorted[i].second) / double(solid) : 0.0)}});
        if (sorted.size() > kShown) lines.push_back(modtext::Text{"tsukuyomi.chat.worldEdit.moreTypes",
            "  ... %s more types", {std::format("{}", sorted.size() - kShown)}});
    }
    m_scan.reset();
    for (auto& line : lines) {
        logResult(line.english());
        chatcommand::postNotice(std::move(line));
    }
}

Reply WorldEdit::copySelection(const std::string& action, const Box& box, std::span<const std::string> args)
{
    const bool entities = args.size() == 1 && args[0] == "entities";
    if (args.size() > 1 || (!args.empty() && !entities) || (entities && action == "cut"))
        return error(modtext::Text{"tsukuyomi.cmd.we.copyEntitiesTkWeCut", "Usage: /tk we copy [entities] | /tk we cut"});
    Job job;
    job.name = action;
    auto& draft = job.draft.emplace();
    draft.entities = entities;
    if (!playerpos::blockPos(draft.origin[0], draft.origin[1], draft.origin[2]))
        return error(modtext::Text{"tsukuyomi.cmd.we.playerPositionUnavailable", "WorldEdit: player position is unavailable"});
    job.oldNames = m_savedNames;
    if (!tilesFit(box, {64, 384, 64}, kMaxCommands) || (action != "copy" && volume(box) > kMaxCommands * 32768ULL)) return error(modtext::Text{"tsukuyomi.cmd.we.selectionExceedsCommandBudget",
        "WorldEdit: selection exceeds the command budget"});
    for (const auto& tile : structureTiles(box)) {
        auto name = std::format("tkwe_{:04x}_{}", m_session, m_nextTile++);
        job.commands.push_back(saveCommand(name, tile, entities));
        draft.tiles.push_back({tile, std::move(name)});
    }
    job.saveEnd = job.commands.size();
    if (action == "cut") {
        const BlockSpec air{"minecraft:air", {}};
        for (const auto& tile : splitFill(box)) job.commands.push_back(fillCommand(tile, air));
    }
    job.cleanupStart = job.commands.size();
    for (const auto& name : job.oldNames) job.commands.push_back("/structure delete " + name);
    return startJob(std::move(job));
}

Reply WorldEdit::editClipboard(const std::string& action, std::span<const std::string> args)
{
    if (!m_clipboard) return error(modtext::Text{"tsukuyomi.cmd.we.clipboardEmpty", "WorldEdit: clipboard is empty"});
    auto& copy = *m_clipboard;
    if (action == "rotate") {
        const auto degrees = args.size() == 1 ? integer(args[0]) : std::nullopt;
        if (!degrees || *degrees % 90 != 0) return error(modtext::Text{"tsukuyomi.cmd.we.rotationMustMultiple",
            "WorldEdit: rotation must be a multiple of 90"});
        rotate(copy.transform, *degrees);
    } else if (action == "flip") {
        const auto dir = dirFromView(GameData::instance().playerView().yaw, 0);
        auto axis = dir == Dir::East || dir == Dir::West ? Axis::X : Axis::Z;
        if (!args.empty()) {
            if (args.size() != 1 || (args[0] != "x" && args[0] != "z")) return error(modtext::Text{"tsukuyomi.cmd.we.flipXZ",
                "Usage: /tk we flip [x|z]"});
            axis = args[0] == "x" ? Axis::X : Axis::Z;
        }
        flip(copy.transform, axis);
    } else {
        Point feet{};
        if (!playerpos::blockPos(feet[0], feet[1], feet[2])) return error(modtext::Text{"tsukuyomi.cmd.we.playerPositionUnavailable",
            "WorldEdit: player position is unavailable"});
        Job job;
        job.name = action;
        for (const auto& tile : copy.tiles)
            job.commands.push_back(loadCommand(tile.name, pastePlacement(tile.box, copy.origin, feet, copy.transform),
                                               copy.transform, copy.entities));
        return startJob(std::move(job));
    }
    return {{modtext::Text{"tsukuyomi.cmd.we.clipboard",
        "WorldEdit: clipboard %s %s", {std::format("{}", rotationName(copy.transform)), std::format("{}", mirrorName(copy.transform))}}}};
}

Reply WorldEdit::startJob(Job job)
{
    if (!gamecommand::available()) return error(modtext::Text{"tsukuyomi.cmd.we.gameCommandExecutionUnavailable",
        "WorldEdit: game command execution is unavailable"});
    if (bot::net::commandOutputTapActive()) return error(modtext::Text{"tsukuyomi.cmd.we.anotherModuleWaitingForCommand",
        "WorldEdit: another module is waiting for a command reply; try again"});
    if (job.commands.empty()) return error(modtext::Text{"tsukuyomi.cmd.we.nothingDo", "WorldEdit: nothing to do"});
    if (job.commands.size() > kMaxCommands)
        return error(modtext::Text{"tsukuyomi.cmd.we.tooManyCommandsMakeSmaller",
            "WorldEdit: too many commands (%s > %s); make it smaller", {std::format("{}", job.commands.size()), std::format("{}", kMaxCommands)}});
    auto message = modtext::Text{"tsukuyomi.cmd.we.jobQueued",
        "WorldEdit: %s queued (%s commands)", {std::format("{}", job.name), std::format("{}", job.commands.size())}};
    bot::net::setCommandOutputTap(true);
    m_job.emplace(std::move(job));
    return {{std::move(message)}};
}

void WorldEdit::readReplies(Job& job)
{
    if (job.unconfirmed) return;
    const auto unavailable = [&](std::wstring_view why) {
        job.unconfirmed = true;
        bot::net::setCommandOutputTap(false);
        static bool logged = false;
        if (!std::exchange(logged, true)) log().warn(L"WorldEdit: command replies are unavailable ({})", why);
    };
    auto replies = bot::net::takeCommandOutputs();
    if (bot::net::commandOutputTapDropped()) {
        unavailable(L"the command output tap dropped a packet");
        return;
    }
    if (job.sent == 0) return;
    for (const auto& body : replies) {
        if (job.received == job.sent) {
            unavailable(L"more outputs than commands sent");
            return;
        }
        const auto output = bot::gamecodec::readCommandOutput(bot::protocol::bytes(body));
        if (!output) {
            unavailable(L"the game could not decode command output");
            return;
        }
        const auto index = job.received;
        const bool save = index < job.saveEnd;
        const bool load = job.saveEnd && index < job.cleanupStart && job.commands[index].starts_with("/structure load ");
        if ((save || load) && output->successCount) {
            const auto& command = job.commands[index];
            const bool matches = worldedit::confirmsStructure(command, save, output->lines);
            if (!matches) {
                unavailable(L"the response does not identify the requested structure");
                return;
            }
        }
        ++job.received;
        bool fillLine = !output->lines.empty();
        for (const auto& line : output->lines) {
            if (line.key != "commands.fill.success") { fillLine = false; continue; }
            if (!line.params.empty())
                if (const auto count = integer(line.params[0]); count && *count > 0) job.blocks += static_cast<std::uint64_t>(*count);
        }
        if (output->successCount == 0 && (!fillLine || save || load)) {
            ++job.failed;
            if (job.firstFailure.empty()) job.firstFailure = failureText(*output);
            if (index == 0 && job.end == JobEnd::Finished) job.end = JobEnd::FirstCommandFailed;
        } else if (index >= job.cleanupStart) {
            const auto deleted = index - job.cleanupStart;
            if (deleted < job.oldNames.size()) std::erase(m_savedNames, job.oldNames[deleted]);
            if (deleted < job.recovery.size()) job.recovery[deleted].reset();
        } else if (job.draft && index < job.saveEnd) {
            m_savedNames.push_back(job.draft->tiles[index].name);
        }
        if (job.draft && job.received == job.saveEnd && !job.failed) {
            m_clipboard = std::move(*job.draft);
            job.draft.reset();
        }
        if (job.moveTo && job.received == job.cleanupStart && !job.failed) {
            setSelection(*job.moveTo);
            job.moveTo.reset();
        }
        job.waitFrom = GameData::instance().replyMark();
    }
    if (job.sent != job.received && GameData::instance().replyOverdue(job.waitFrom, 3000))
        unavailable(L"no command output for three seconds of server activity");
}

void WorldEdit::stepJob()
{
    if (!m_job) return;
    auto& job = *m_job;
    readReplies(job);
    const bool waiting = !job.unconfirmed && job.sent != job.received;
    if (job.end != JobEnd::Finished || job.sent == job.commands.size()) {
        if (!waiting) finishJob(job.end);
        return;
    }
    if (job.saveEnd && (job.unconfirmed || (job.failed && job.sent <= job.cleanupStart))) {
        finishJob(JobEnd::StructureUnconfirmed);
        return;
    }
    const auto boundary = [&](std::size_t index) {
        return index && (index == job.saveEnd || index == job.loadStart || index == job.cleanupStart);
    };
    if (boundary(job.sent) && waiting) return;
    if ((!job.unconfirmed && job.sent - job.received >= kMaxInFlight) || !job.sentAt.advanced(1000)) return;
    job.sentAt.mark();
    int budget = m_commandsPerTick.load();
    while (budget-- > 0 && job.sent < job.commands.size()) {
        if (!enabled()) { job.end = JobEnd::Disabled; return; }
        if (currentWorld() != m_world) { syncWorld(); return; }
        if ((!job.unconfirmed && job.sent - job.received >= kMaxInFlight)
            || (boundary(job.sent) && job.received != job.sent)) break;
        if (job.sent == job.received) job.waitFrom = GameData::instance().replyMark();
        bool handled = false;
        if (!gamecommand::run(job.commands[job.sent], handled)) {
            job.end = JobEnd::ExecutionFailed;
            if (job.sent == job.received || job.unconfirmed) finishJob(job.end);
            return;
        }
        ++job.sent;
    }
    if (job.unconfirmed && job.sent == job.commands.size()) finishJob();
}

void WorldEdit::finishJob(JobEnd end)
{
    const auto& job = *m_job;
    const auto unknown = job.sent - job.received;
    std::vector<std::string> counts{job.name, std::to_string(job.sent), std::to_string(job.received - job.failed), std::to_string(job.failed)};
    const auto completion = [&]() -> modtext::Text {
        switch (end) {
        case JobEnd::Finished:
            return {"tsukuyomi.chat.worldEdit.jobFinished",
                "WorldEdit: %s finished: %s commands, %s succeeded, %s failed", std::move(counts)};
        case JobEnd::Stopped:
            return {"tsukuyomi.chat.worldEdit.jobStopped",
                "WorldEdit: %s stopped: %s commands, %s succeeded, %s failed", std::move(counts)};
        case JobEnd::WorldChanged:
            return {"tsukuyomi.chat.worldEdit.jobWorldChanged",
                "WorldEdit: %s stopped (world changed): %s commands, %s succeeded, %s failed", std::move(counts)};
        case JobEnd::FirstCommandFailed:
            return {"tsukuyomi.chat.worldEdit.jobFirstCommandFailed",
                "WorldEdit: %s stopped (first command failed): %s commands, %s succeeded, %s failed", std::move(counts)};
        case JobEnd::StructureUnconfirmed:
            return {"tsukuyomi.chat.worldEdit.jobStructureUnconfirmed",
                "WorldEdit: %s stopped (structure operation was not confirmed): %s commands, %s succeeded, %s failed", std::move(counts)};
        case JobEnd::Disabled:
            return {"tsukuyomi.chat.worldEdit.jobDisabled",
                "WorldEdit: %s stopped (disabled): %s commands, %s succeeded, %s failed", std::move(counts)};
        case JobEnd::ExecutionFailed:
            return {"tsukuyomi.chat.worldEdit.jobExecutionFailed",
                "WorldEdit: %s stopped (game command execution failed): %s commands, %s succeeded, %s failed", std::move(counts)};
        }
        return {};
    };
    auto message = completion();
    std::vector<modtext::Text> suffix;
    if (job.blocks != 0) suffix.push_back({"tsukuyomi.chat.worldEdit.blocksChanged", ", %s blocks changed", {std::to_string(job.blocks)}});
    if (unknown) suffix.push_back({"tsukuyomi.chat.worldEdit.unconfirmedCount", ", %s unconfirmed", {std::to_string(unknown)}});
    if (job.unconfirmed) suffix.push_back({"tsukuyomi.chat.worldEdit.repliesUnavailable", ". Command replies unavailable; results are unconfirmed"});
    if (!job.firstFailure.empty()) suffix.push_back({"tsukuyomi.chat.worldEdit.firstFailure", ". First failure: %s", {job.firstFailure}});
    if (job.sent > job.saveEnd) {
        std::string recovery;
        for (const auto& tile : job.recovery) {
            if (!tile) continue;
            const auto& p = tile->box.lo;
            recovery += "\n" + loadCommand(tile->name, {p[0], p[1], p[2]}, {});
        }
        if (!recovery.empty()) {
            log().warn(L"WorldEdit recovery:{}", toUtf16(recovery));
            suffix.push_back({"tsukuyomi.chat.worldEdit.recoveryCommands", ". Recovery commands for the original positions are in the log"});
        }
    }
    bot::net::setCommandOutputTap(false);
    m_job.reset();
    auto english = message.english();
    for (const auto& part : suffix) english += part.english();
    logResult(english);
    chatcommand::postNotice(std::move(message), std::move(suffix));
}

void WorldEdit::onPlayerViewUpdate() try
{
    syncWorld();
    if (m_wandReady.load(std::memory_order_acquire)) {
        auto& buttons = GameButtons::instance();
        for (std::size_t i = 0; i < m_buttons.size(); ++i)
            if (m_buttons[i] >= 0 && !buttons.buttonHeld(m_buttons[i])) m_armed[i].store(true);
    }
    applyCorners();
    if (!enabled() && m_job && m_job->end == JobEnd::Finished) m_job->end = JobEnd::Disabled;
    stepJob();
    stepScan();
    updateLines();
}
catch (const std::exception& e)
{
    if (m_job) finishJob(JobEnd::Stopped);
    chatcommand::postNotice(modtext::Text{"tsukuyomi.chat.worldEdit.details", "WorldEdit: %s", {std::format("{}", e.what())}});
}

}
