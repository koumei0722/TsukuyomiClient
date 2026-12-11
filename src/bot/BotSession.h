#pragma once
#include "core/DisplayText.h"
#include "game/ReplyWait.h"
#include "BotCodec.h"
#include "ChatPacket.h"
#include "GuestLogin.h"
#include <array>
#include <deque>
#include <random>
#include <set>
#include <vector>

namespace tsukuyomi::bot {
enum class State { Idle, Preparing, LoggingIn, Spawning, Spawned, Disconnected };
displaytext::Literal stateLabel(State);
const char* stateName(State);
struct PathNode {
    std::int32_t x = 0, y = 0, z = 0;
    bool operator==(const PathNode&) const = default;
};
enum class WalkMode { Straight, Path };
class BotSession {
public:
    static constexpr std::uint64_t kTickMs = 50;
    static constexpr std::uint64_t kDeferredLimitMs = 15000;
    void prepare();
    void begin(std::uint8_t sub, const guest::Login& login);
    void beginPrimary();
    void onPacket(std::uint16_t id, protocol::Bytes body);
    void onTick(std::uint64_t nowMs);
    std::vector<std::string> takeOutgoing();
    std::vector<std::string> takeEvents();
    std::vector<std::string> takeNotes();
    void reset();
    void fail(std::string reason);
    State state() const { return state_; }
    void attach(std::uint8_t sub);
    std::uint8_t sub() const { return sub_; }
    std::optional<std::uint64_t> runtimeId() const { return runtimeId_; }
    std::int64_t uniqueId() const { return uniqueId_; }
    protocol::Vec3 position() const { return position_; }
    protocol::Vec3 feet() const;
    std::optional<std::int32_t> dimension() const { return dimension_; }
    std::optional<std::int32_t> gameMode() const { return gameMode_; }
    float pitch() const { return pitch_; }
    float yaw() const { return yaw_; }
    std::uint64_t tick() const { return tick_; }
    std::uint64_t spawnSerial() const { return spawnSerial_; }
    void setInvincible(bool value) { invincible_ = value; }
    void setRecording(bool value) { recording_ = value; }
    void setChunkRadius(std::int32_t value) { chunkRadius_ = value; }
    void setGameContext(bool value) { gameContext_ = value; }
    bool onGround() const { return onGround_; }
    bool invincible() const { return invincible_; }
    bool canAct() const;
    std::optional<std::string> walkTo(protocol::Vec3 target, WalkMode mode = WalkMode::Straight);
    std::optional<std::string> follow();
    bool following() const { return following_; }
    bool walking() const { return walkTarget_.has_value(); }
    std::uint64_t containerCloses() const { return containerCloses_; }
    std::uint64_t gameClosedOpens() const { return gameClosedOpens_; }
    void noteGameClosedOpen() { ++gameClosedOpens_; }
    void noteOwnClose(protocol::Bytes body);
    int openContents() const { return openContents_; }
    int uiContents() const { return uiContents_; }
    void noteStackRequests(protocol::Bytes body);
    bool stackRequestsAnswered() const { return stackResponses_ >= stackRequests_; }
    void resetStackRequests() { stackRequests_ = 0; stackResponses_ = 0; }
    bool syncPending() const { return mismatchAt_.has_value() || pickupStaleAt_.has_value(); }
    void noteInventoryResent();
    std::uint64_t serverAliveMs() const { return serverClock_.aliveMs(); }
    void noteSharedReceive(std::uint64_t steadyMs)
    {
        if (steadyMs && state_ != State::Idle && state_ != State::Preparing && state_ != State::Disconnected) serverClock_.notePacket(steadyMs);
    }
    std::uint64_t lastStackResponseTick() const { return lastStackResponseAt_; }
    void setLeader(std::optional<protocol::Vec3> feet, std::optional<std::int32_t> dimension);
    static constexpr double kFollowStart = 3.0, kFollowStop = 2.0;
    struct PathRequest {
        std::uint64_t serial = 0;
        protocol::Vec3 feet;
        PathNode target;
        float radius = 0;
        bool inLiquid = false;
    };
    std::optional<PathRequest> pathRequest() const;
    void pathFound(std::uint64_t serial, std::vector<PathNode> nodes, bool complete);
    void pathFailed(std::uint64_t serial, const std::string& reason);
    bool wantsSurroundings() const { return canAct() && (walkTarget_.has_value() || following_); }
    void setInLiquid(std::optional<bool> value);
    static constexpr double kFloatChance = 0.8;
    bool requestSubChunks(std::int32_t dimension, std::int32_t radius, std::int32_t down, std::int32_t up);
    void stopActions();
    std::optional<std::string> build(protocol::Vec3 block, std::uint8_t face, double reach = 6, bool aim = true, bool itemJob = false);
    std::optional<std::string> useItem(bool eat);
    static constexpr std::uint64_t kInventoryResponseWaitTicks = 20;
    struct InventorySnapshot {
        std::array<Item, 36> slots;
        std::array<Item, 4> armor;
        Item offhand, cursor;
        std::uint8_t selected;
        std::uint64_t serial;
    };
    InventorySnapshot inventory() const;
    std::optional<std::string> selectSlot(std::uint8_t slot);
    bool sendPacket(std::string packet, const char* name);
    std::optional<std::string> chat(const std::string& source, const std::string& message, const std::string& xuid);
    std::optional<std::string> command(const std::string& gameBody);
    std::vector<chat::Output> takeCommandOutputs();
    struct GamePacket {
        std::uint16_t id;
        std::string body;
        bool inventoryContent() const { return id == 0x31 && !body.empty() && body.front() == 0; }
    };
    std::vector<GamePacket> takeGamePackets() { return std::exchange(gamePackets_, {}); }
    std::optional<std::string> takeLateOpen() { return std::exchange(lateOpen_, std::nullopt); }
    void setScreen(bool wanted, bool open) {
        if (screenOpen_ && !open) screenClosedAt_ = tick_;
        if (screenWanted_ && !wanted && !open) gaveUpOpenAt_ = tick_;
        screenWanted_ = wanted; screenOpen_ = open;
    }
    void applyGameInventory(const GameInventory& before, const GameInventory& after, bool content);
    bool openInventoryOnServer();
private:
    void spawnIfReady();
    bool sendInput();
    bool send(std::string packet, const char* name);
    bool sendAll(std::vector<std::string> packets, const char* name, bool emptyOk = false);
    void requestChunkRadius();
    void clearActions();
    void sendActions();
    void lookAt(protocol::Vec3 point);
    void releaseUse(bool finished);
    std::array<Item, 36> inventory_{};
    std::array<Item, 4> armor_{};
    Item offhand_, cursor_;
    std::uint64_t inventorySerial_ = 0, lastStackResponseAt_ = 0, lastPickupAt_ = 0;
    bool resyncWanted_ = false;
    std::vector<GamePacket> gamePackets_;
    std::optional<std::string> lateOpen_;
    std::optional<std::uint64_t> gaveUpOpenAt_;
    bool screenWanted_ = false, screenOpen_ = false;
    std::optional<std::uint64_t> screenClosedAt_;
    std::uint64_t containerCloses_ = 0;
    std::uint64_t gameClosedOpens_ = 0;
    replywait::Clock serverClock_;
    std::uint8_t openWindow_ = 0xff;
    std::uint8_t closedWindow_ = 0xfe;
    int openContents_ = 0, uiContents_ = 0;
    std::uint64_t stackRequests_ = 0, stackResponses_ = 0;
    int rejectNotes_ = 0;
    void noteRejected(std::int32_t requestId, std::int32_t status);
    std::optional<std::uint64_t> mismatchAt_, lastRejectAt_;
    static constexpr std::uint64_t kPickupSyncGapTicks = 10;
    std::optional<std::uint64_t> pickupStaleAt_, pickupSyncedAt_;
    bool pickupAgain_ = false;
    std::uint64_t resyncAskedAt_ = 0;
    int pickupSyncs_ = 0;
    void notePickupInScreen();
    std::uint64_t rejectSummaryAt_ = 0;
    int rejectUnreported_ = 0, mismatchResends_ = 0;
    std::string rejectStatuses_;
    std::uint8_t selectedSlot_ = 0;
    bool inventoryStale_ = false;
    std::optional<std::uint64_t> resyncSentAt_;
    std::optional<protocol::Vec3> walkTarget_;
    std::uint64_t walkStarted_ = 0, walkChecked_ = 0;
    double walkLimit_ = 0, walkDistance_ = 0;
    static constexpr int kMaxPathRequests = 8;
    WalkMode walkMode_ = WalkMode::Straight;
    PathNode pathTarget_;
    std::vector<PathNode> path_;
    std::size_t pathIndex_ = 0;
    bool pathComplete_ = false, pathWaiting_ = false;
    std::uint64_t pathSerial_ = 0, pathRequestedAt_ = 0, jumpReadyAt_ = 0;
    std::size_t pathCheckedIndex_ = 0;
    int pathRequests_ = 0;
    double pathBest_ = 0;
    bool pathAnnounced_ = false;
    static constexpr double kPathLeg = 48;
    mutable bool requestShortened_ = false;
    std::uint64_t pathRetryAt_ = 0;
    static constexpr std::uint64_t kNavigationCheckTicks = 100;
    static constexpr double kNavigationCheckDistance = 1.5;
    std::uint64_t navigationCheckedAt_ = 0;
    protocol::Vec3 navigationCheckedFeet_;
    bool liquidKnown_ = true;
    bool inLiquid_ = false, jumpHeld_ = false;
    std::minstd_rand floatRandom_{20261013};
    bool following_ = false;
    std::optional<protocol::Vec3> leader_;
    std::optional<std::int32_t> leaderDimension_;
    std::uint64_t followRetryAt_ = 0;
    bool followWaitingNoted_ = false;
    std::vector<std::string> notes_;
    double targetDistance(protocol::Vec3 feet) const;
    void requestPath(bool counted);
    void startPath(protocol::Vec3 target);
    void updateFollow();
    void finishWalk(const std::string& text, bool arrived);
    const char* followPath(protocol::AuthInput& input, bool aiming);
    enum class Action { Build, StartUse, Stop };
    struct PendingAction {
        Action kind;
        protocol::Vec3 point;
        UseItem use;
        std::string label;
        bool eat = false;
        bool itemJob = false;
        bool aim = true;
    };
    std::deque<PendingAction> actions_;
    struct UsingItem { std::uint8_t slot; Item held; bool eat; std::uint64_t releaseAt; };
    std::optional<UsingItem> usingItem_;
    std::set<std::string> cannotBuild_;
    int emptyAuthInputs_ = 0;
    State state_ = State::Idle;
    std::uint8_t sub_ = 1;
    std::optional<std::uint64_t> runtimeId_, startedAt_;
    std::int64_t uniqueId_ = 0;
    bool spawnReceived_ = false, loginReceived_ = false, chunkUnreadable_ = false;
    std::vector<std::string> outgoing_, events_;
    std::vector<chat::Output> commandOutputs_;
    bool movable_ = false, onGround_ = false, teleported_ = false, dead_ = false;
    protocol::Vec3 position_;
    std::optional<std::int32_t> dimension_, gameMode_;
    float pitch_ = 0, yaw_ = 0;
    std::uint64_t tick_ = 0, nextTickAt_ = 0;
    std::optional<std::uint64_t> respawnAt_;
    int respawnPresses_ = 0;
    std::uint64_t spawnSerial_ = 0;
    bool invincible_ = false, recording_ = false;
    bool gameContext_ = true;
    std::int32_t chunkRadius_ = 4;
    int chunkRadiusTries_ = 0;
    bool dimensionDonePending_ = false;
    std::optional<std::uint32_t> dimensionScreenId_;
    struct Deferred {
        enum class Kind : std::uint8_t { Respawn, Spawned, Initialized, LoadingEnd } kind;
        std::string body;
        bool respawned = false;
    };
    std::vector<Deferred> deferred_;
    std::uint64_t deferredSince_ = 0;
    bool deferToGamePlayer() const { return !invincible_ && (!gameContext_ || !deferred_.empty()); }
    void buildDeferred(const Deferred& item);
    void respawnHandled(protocol::Bytes body, bool respawned, const char* name, bool emptyOk);
    static std::uint64_t nextSpawnSerial() { static std::uint64_t serial = 0; return ++serial; }
};
}
