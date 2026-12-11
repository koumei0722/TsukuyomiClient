#pragma once

#include "game/ModText.h"
#include "game/ReplyWait.h"
#include "game/Structure.h"
#include "modules/Module.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace tsukuyomi {

class DebugStick final : public Module {
public:
    static DebugStick& instance();
    const wchar_t* name() const override { return L"DebugStick"; }
    void onScansReady() override;
    MenuItem buildMenu() override;
    void loadConfig(const Json& section) override;
    void saveConfig(Json& section) const override;

    bool onBuildBlock(void* gameMode, const void* pos, bool& handled);
    bool onStartDestroyBlock(void* gameMode, const void* pos, bool* out);
    void onPlayerViewUpdate();

private:
    struct World {
        std::uint64_t region, entry;
        bool operator==(const World&) const = default;
    };
    using Point = std::array<std::int32_t, 3>;
    struct Click { World world; Point pos; bool changeValue; bool reverse; };
    enum class Way { SetBlock, Structure };
    struct Pending {
        Point pos;
        const void* expected = nullptr;
        modtext::Text message;
        replywait::Mark from{};
        Way way = Way::SetBlock;
        const void* before = nullptr;
        std::string name;
        std::string property;
        std::vector<structure::StateValue> beforeStates;
    };

    static World currentWorld();
    std::string item() const;
    bool holding(void* gameMode) const;
    void pollPresses();
    void handle(const Click& click);
    void stepPending();
    void finishPending(modtext::Text message);
    bool sendCommand(const std::string& command);
    void deleteTemporaryStructure();

    mutable std::mutex m_settingsLock;
    std::string m_item = "minecraft:stick";
    std::atomic_bool m_allowBlockEntities{false};

    void* m_localPlayerVtable = nullptr;
    std::size_t m_playerOffset = 0;
    std::array<int, 2> m_buttons{-1, -1};
    int m_sneak = -1;
    std::atomic_bool m_ready{false};
    std::array<std::uint64_t, 2> m_seenPress{};
    bool m_pressesSeen = false;
    std::vector<Click> m_clicks;

    World m_world{};
    std::uint64_t m_knownWorld = 0;
    bool m_knownSet = false;
    std::unordered_map<std::string, std::string> m_selected;
    std::optional<Pending> m_pending;
    std::string m_structureDelete;
    World m_structureWorld{};
    std::uint64_t m_cleanupAt = 0;
    std::uint64_t m_session = 0;
    std::uint64_t m_nextStructure = 0;
};

}
