#pragma once

#include <string>

#include "game/ReplyWait.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace tsukuyomi {

struct PlayerView {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float pitch = 0.0f;
    float yaw = 0.0f;
};

class GameData {
public:
    static GameData& instance();
    static void* componentAddress(const void* actor, std::uint32_t typeId, std::size_t stride);
    static bool copyComponent(const void* actor, std::uint32_t typeId, std::size_t stride, void* out);
    static void* actorOfEntity(const void* registry, std::uint32_t id);

    void setPlayerView(const PlayerView& view);
    PlayerView playerView() const;
    bool hasPlayerView() const;

    unsigned long long msSinceView() const;

    struct Moment {
        std::uint64_t frame = 0;
        unsigned long long ms = 0;
    };
    void noteFrame();
    Moment now() const;
    bool elapsed(const Moment& at, std::uint64_t frames, unsigned long long ms) const;
    static constexpr std::uint64_t kViewLiveFrames = 10;
    static constexpr std::uint64_t kViewGoneFrames = 30;
    static constexpr std::uint64_t framesFor(unsigned long long ms) { return ms / 33; }
    bool uiPassed(unsigned long long atMs, std::uint64_t atFrame, unsigned long long ms) const;
    bool viewLost(std::uint64_t frames, unsigned long long ms) const;
    bool viewResumedAfter(std::uint64_t frames, unsigned long long ms) const;
    std::uint64_t viewGapFrames() const { return m_viewGapFrames.load(std::memory_order_relaxed); }
    void noteClientSession();
    unsigned long long msSinceClientSession() const;
    bool clientSessionLost(std::uint64_t frames, unsigned long long ms) const;
    void noteServerTick() { m_serverTicks.fetch_add(1, std::memory_order_relaxed); }
    std::uint64_t serverTicks() const { return m_serverTicks.load(std::memory_order_relaxed); }

    void notePacketReceived();
    std::uint64_t serverAliveMs() const { return m_serverClock.aliveMs(); }
    replywait::Mark replyMark() const;
    bool replyOverdue(const replywait::Mark& from, unsigned long long minMs) const;

    void noteContainerOpened() { m_containerOpens.fetch_add(1, std::memory_order_acq_rel); }
    void noteContainerContent(int containerId);
    unsigned long long containerContentArrivedAt() const;
    std::uint64_t inventoryContents() const { return m_inventoryContents.load(std::memory_order_acquire); }

    void setGameMode(void* gameMode);
    void* gameMode() const;
    void setPlayerGameModeOffset(std::size_t offset);
    std::size_t playerGameModeOffset() const { return m_playerGameModeOffset.load(std::memory_order_relaxed); }

    void setPlayer(void* player);
    void* player() const;
    unsigned long long playerSerial() const;

    bool setPlayerAlt(void* player, std::uint64_t expectedSerial);
    void* playerAlt() const;

    void onScansReady();
    bool knowsServerPlayer() const;
    bool isServerPlayer(const void* player) const;
    const void* serverPlayerVtable() const { return m_serverPlayerVtable.load(std::memory_order_acquire); }
    const void* playerVtable() const { return m_playerVtable.load(std::memory_order_acquire); }

    bool onLevelTick(const void* level, unsigned long thread, unsigned long clientThread);
    bool integratedServer() const;

    bool playerFeet(float& outX, float& outY, float& outZ) const;

    bool playerBoxFeet(float& outX, float& outY, float& outZ) const;

    static constexpr unsigned int kAabbShapeTypeId = 0xBAC1B3CFu;
    static constexpr std::size_t kAabbShapeStride = 0x20;

    bool rawPlayerPos(float& outX, float& outY, float& outZ) const;

    bool hasLivePlayer() const;
    bool adoptLocalPlayer(void* candidate);
    bool plausibleLocalPlayer(void* candidate) const;

    bool adoptPlayerFromEntity(void* entityContext);

    static bool rawPosOf(const void* player, float& outX, float& outY, float& outZ);
    static bool previousPosOf(const void* player, float& outX, float& outY, float& outZ);

    static constexpr float kEyeHeight = 1.62f;

    bool isPlayerEntity(const void* entityContext) const;

    static constexpr std::ptrdiff_t kPlayerPositionOffset = 0x5D4;
    static constexpr std::ptrdiff_t kPlayerPreviousPositionOffset = 0x5C8;

private:
    GameData() = default;
    void adoptPlayer(void* player);

    mutable std::mutex m_mutex;
    PlayerView m_view;
    bool m_valid = false;

    std::atomic<void*> m_droppedGameMode{nullptr};
    std::atomic<std::size_t> m_playerGameModeOffset{0};

    std::atomic<void*> m_player{nullptr};
    mutable std::mutex m_playerAltMutex;
    mutable void* m_playerAlt = nullptr;
    std::atomic<const void*> m_serverPlayerVtable{nullptr};
    std::atomic<const void*> m_playerVtable{nullptr};
    std::atomic<int> m_playerAltLogs{0};
    std::atomic<unsigned long long> m_playerSerial{0};
    std::atomic<unsigned long long> m_adoptAt{0};
    std::atomic<unsigned long long> m_viewAt{0};
    std::atomic<std::uint64_t> m_viewFrame{0};
    std::atomic<std::uint64_t> m_viewGapFrames{0};
    std::atomic<unsigned long long> m_viewGapMs{0};
    std::atomic<std::uint64_t> m_frames{0};
    std::atomic<unsigned long long> m_clientSessionAt{0};
    std::atomic<std::uint64_t> m_clientSessionFrame{0};
    std::atomic<std::uint64_t> m_serverTicks{0};
    replywait::Clock m_serverClock;
    std::atomic<std::uint64_t> m_containerOpens{0};
    std::atomic<std::uint64_t> m_containerContentOf{0};
    std::atomic<unsigned long long> m_containerContentMs{0};
    std::atomic<std::uint64_t> m_inventoryContents{0};
    std::atomic<const void*> m_tickLevels[2]{};
    std::atomic<unsigned long long> m_tickLevelAt[2]{};
    std::atomic<unsigned long long> m_tickLevelSince[2]{};
    std::atomic<int> m_tickLevelLogs{0};
};

}
