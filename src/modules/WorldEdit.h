#pragma once

#include "game/ChatCommand.h"
#include "game/LookPlacement.h"
#include "game/WorldEditLogic.h"
#include "game/ReplyWait.h"
#include "modules/Module.h"

#include "bot/ChatPacket.h"
#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace tsukuyomi::chatcommand { struct TkCommandSpec; }

namespace tsukuyomi::worldedit {
inline bool confirmsStructure(std::string_view command, bool save, std::span<const bot::chat::OutputLine> lines)
{
    const std::string_view prefix = save ? "/structure save " : "/structure load ";
    if (!command.starts_with(prefix)) return false;
    command.remove_prefix(prefix.size());
    const std::string name(command.substr(0, command.find(' ')));
    if (name.empty()) return false;
    const auto key = save ? "commands.structure.save.success" : "commands.structure.load.success";
    return std::ranges::any_of(lines, [&](const auto& line) {
        return line.success && line.key == key && (std::ranges::find(line.params, name) != line.params.end()
            || std::ranges::find(line.params, "mystructure:" + name) != line.params.end());
    });
}

inline bool tilesFit(const Box& box, const Placement& step, std::uint64_t budget)
{
    const auto dimensions = size(box);
    for (std::size_t i = 0; i < dimensions.size(); ++i) {
        if (dimensions[i] <= 0 || step[i] <= 0) return false;
        const auto count = 1 + (dimensions[i] - 1) / step[i];
        budget /= static_cast<std::uint64_t>(count);
    }
    return budget != 0;
}

void addTkCompletion(chatcommand::TkCommandSpec& spec, std::uint32_t firstEnumIndex,
                     std::optional<std::uint32_t> blockIndex);
}

namespace tsukuyomi {

class WorldEdit final : public Module {
public:
    static WorldEdit& instance();
    const wchar_t* name() const override { return L"WorldEdit"; }
    void onScansReady() override;
    MenuItem buildMenu() override;
    void loadConfig(const Json& section) override;
    void saveConfig(Json& section) const override;

    bool onBuildBlock(void* gameMode, const void* pos, bool& handled);
    bool onStartDestroyBlock(void* gameMode, const void* pos, bool* out);
    void onPlayerViewUpdate();

private:
    struct World {
        std::uint64_t generation, entry;
        std::int32_t dimension;
        bool operator==(const World&) const = default;
    };
    struct Corner { World world; worldedit::Point pos; std::size_t index; };
    struct Tile { worldedit::Box box; std::string name; };
    struct Clipboard {
        std::vector<Tile> tiles;
        worldedit::Point origin{};
        worldedit::Transform transform;
        bool entities = false;
    };
    enum class JobEnd { Finished, Stopped, WorldChanged, FirstCommandFailed, StructureUnconfirmed, Disabled, ExecutionFailed };
    struct Job {
        std::string name;
        std::vector<std::string> commands;
        std::vector<std::string> oldNames;
        std::optional<Clipboard> draft;
        std::optional<worldedit::Box> moveTo;
        std::size_t saveEnd = 0, loadStart = 0, cleanupStart = 0;
        std::vector<std::optional<Tile>> recovery;
        std::size_t sent = 0, received = 0, failed = 0;
        std::uint64_t blocks = 0;
        bool unconfirmed = false;
        std::string firstFailure;
        JobEnd end = JobEnd::Finished;
        lookplace::InputStamp sentAt;
        replywait::Mark waitFrom{};
    };

    World currentWorld();
    std::atomic<std::int32_t> m_dimension{-1};
    std::string wandItem() const;
    bool isWand(void* gameMode) const;
    void queueCorner(std::size_t index, const void* pos);
    modtext::Text setCorner(std::size_t index, const worldedit::Point& pos);
    void syncWorld();
    void applyCorners();
    std::optional<worldedit::Box> selection() const;
    void updateLines();
    chatcommand::TextReply command(const std::vector<std::string>& args, const std::vector<std::string>& raw);
    chatcommand::TextReply editSelection(const std::string& action, const worldedit::Box& box,
                                    std::span<const std::string> args);
    chatcommand::TextReply fillSelection(const std::string& action, const worldedit::Box& box,
                                    std::span<const std::string> args);
    chatcommand::TextReply copySelection(const std::string& action, const worldedit::Box& box, std::span<const std::string> args);
    chatcommand::TextReply editClipboard(const std::string& action, std::span<const std::string> args);
    chatcommand::TextReply reshapeSelection(const std::string& action, const worldedit::Box& box,
                                       std::span<const std::string> args);
    chatcommand::TextReply liquidSelection(const std::string& action, const worldedit::Box& box);
    chatcommand::TextReply moveSelection(const std::string& action, const worldedit::Box& box,
                                    std::span<const std::string> args);
    chatcommand::TextReply drawShape(const std::string& action, std::span<const std::string> args,
                                std::span<const std::string> raw);
    chatcommand::TextReply startScan(const worldedit::Box& box, std::span<const std::string> raw);
    chatcommand::TextReply fillBoxes(std::string name, const std::vector<worldedit::Box>& boxes,
                                const worldedit::BlockSpec& block);
    void setSelection(const worldedit::Box& changed);
    std::string tempName();
    void stepScan();
    chatcommand::TextReply startJob(Job job);
    void readReplies(Job& job);
    void stepJob();
    void finishJob(JobEnd end = JobEnd::Finished);

    mutable std::mutex m_settingsLock;
    std::string m_wandItem = "minecraft:wooden_axe";
    std::atomic<int> m_commandsPerTick{8};

    void* m_localPlayerVtable = nullptr;
    std::size_t m_playerOffset = 0;
    std::array<int, 2> m_buttons{-1, -1};
    std::atomic_bool m_wandReady{false};
    std::array<std::atomic_bool, 2> m_armed{true, true};
    std::mutex m_cornerLock;
    std::vector<Corner> m_pendingCorners;

    World m_world{};
    std::array<std::optional<worldedit::Point>, 2> m_corners;
    bool m_linesDirty = false, m_linesEnabled = false;
    std::uint16_t m_session = 0;
    std::uint64_t m_nextTile = 0;
    std::vector<std::string> m_savedNames;
    std::optional<Clipboard> m_clipboard;
    std::optional<Job> m_job;

    struct Scan {
        worldedit::Box box;
        std::string filter;
        World world;
        std::vector<std::array<std::int32_t, 3>> sections;
        std::size_t next = 0;
        std::uint64_t cells = 0;
        std::unordered_map<const void*, std::string> names;
        std::unordered_map<std::string, std::uint64_t> counts;
    };
    std::optional<Scan> m_scan;
};

}
