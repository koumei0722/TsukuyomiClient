#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "game/Abilities.h"
#include "game/NoClipLogic.h"
#include "game/FlySpeedLogic.h"
#include "memory/Patch.h"
#include "modules/Module.h"

namespace tsukuyomi::noclip {

using PlayerModes = std::vector<std::pair<std::string, bool>>;

inline PlayerModes readPlayerModes(const Json& section, const std::vector<std::string>& names)
{
    PlayerModes result;
    const auto modes = section.find("playerModes");
    if (modes == section.end() || !modes->is_object()) return result;
    for (const auto& name : names) {
        const auto mode = modes->find(name);
        if (mode != modes->end() && mode->is_boolean()) result.emplace_back(name, mode->get<bool>());
    }
    return result;
}

inline Json writePlayerModes(const PlayerModes& modes, const std::vector<std::string>& names)
{
    auto result = Json::object();
    for (const auto& name : names) {
        const auto mode = std::find_if(modes.begin(), modes.end(),
            [&](const auto& entry) { return flyspeed::equalNames(entry.first, name); });
        if (mode != modes.end()) result[name] = mode->second;
    }
    return result;
}

}

namespace tsukuyomi {

class CreativeNoClip : public Module {
public:
    static CreativeNoClip& instance();

    const wchar_t* name() const override { return L"CreativeNoClip"; }
    bool available() const override;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;
    void onScansReady() override;
    void shutdown() override;

    void onAbilitiesAccess(const void* actor, std::byte* layered);

    void setOwnServerPlayer(const void* actor) { m_ownServer.store(actor, std::memory_order_relaxed); }

    bool rendersAsNoCollision(const void* entityContext) const;

    std::vector<std::string> otherPlayers() const;
    bool hasOtherPlayers() const { return m_hasOthers.load(std::memory_order_acquire); }
    bool setOtherPlayer(std::string_view name, bool on, std::optional<bool> onlyWhileFlying = std::nullopt);
    void clearOtherPlayers();
    bool onlyWhileFlying() const { return m_onlyWhileFlying.load(std::memory_order_relaxed); }
    void setOnlyWhileFlying(bool value) { m_onlyWhileFlying.store(value, std::memory_order_relaxed); }
    bool otherOnlyWhileFlying(std::string_view name) const;
    struct OtherPlayer {
        std::string name;
        bool onlyWhileFlying = true;
    };
    std::vector<OtherPlayer> otherPlayerSettings() const;

    static constexpr long long kFlyingLeadTicks = 5;

    bool beforePoseDecision(void* room);
    void afterPoseDecision(void* room);

    bool passesBlockPush(const void* actor) const;

    bool skipsInsideBlock(const void* closure, const void* block) const;
    void onPlayerViewUpdate();

protected:
    void onEnabledChanged(bool enabled) override;

    bool persistEnabled() const override { return false; }

private:
    CreativeNoClip() = default;

    void preparePushPatches();

    std::atomic<bool> m_onlyWhileFlying{true};
    std::atomic<std::uint64_t> m_honeyType{0};
    int m_honeyTries = 0;
    unsigned long long m_honeyRetryAt = 0;

    std::atomic<bool> m_active{false};
    std::atomic<bool> m_restorePending{false};

    abilities::RestoreLedger m_ledger;

    noclip::ClipState m_clientClip;
    noclip::ClipState m_serverClip;
    unsigned m_clientClipSeen = 0;
    unsigned m_serverClipSeen = 0;
    std::atomic<unsigned> m_clipGeneration{1};

    std::atomic<bool> m_clipping{false};

    std::atomic<bool> m_ownCanFly{false};
    std::atomic<const void*> m_ownServer{nullptr};
    std::atomic<bool> m_renderFailed{false};

    Patch m_pushMove;
    Patch m_pushSend;
    Patch m_pistonPush;

    mutable std::mutex m_othersMutex;
    std::vector<std::string> m_others;
    noclip::PlayerModes m_otherModes;
    std::atomic<bool> m_hasOthers{false};

    bool m_reported = false;
};

}
