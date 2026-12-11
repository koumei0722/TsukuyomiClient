#pragma once
#include "BotNet.h"
#include "ExtraConnection.h"
#include "GamePlayer.h"
#include "BotCommandSyntax.h"
#include "BotPageModel.h"
#include "BotSession.h"
#include "InventoryView.h"
#include "ItemJob.h"
#include "SkinPack.h"
#include "XboxAuth.h"
#include "game/ChatCommand.h"
#include "game/ReplyWait.h"
#include "replay/BotCapture.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace tsukuyomi::bot {
std::vector<std::string> savedAccountNames();
std::string readUserGamertag();
std::vector<std::string> completionNames();
void noteAccountCompletion();
struct StoredAccount;
class BotManager {
public:
    static BotManager& instance();
    void initialize();
    void shutdown();
    chatcommand::TextReply command(const std::vector<std::string>& args);
    chatcommand::TextReply skin(const std::vector<std::string>& args);
    void onPlayerViewUpdate(bool enabled);
    void onGameUpdate(void* game);
    page::State guiSnapshot();
    chatcommand::Reply guiCommand(const std::vector<std::string>& args);
    chatcommand::Reply guiSkin(const std::vector<std::string>& args);
    chatcommand::Reply guiAssignSkin(page::AssignKind kind, const std::string& name, const std::string& spec);
    void guiRefreshSkins();
    void guiNote(modtext::Text line, bool error);
    void guiNote(std::string line, bool error);
    chatcommand::Reply guiSay(const std::string& host, int sub, const std::string& text);
    void guiPreview(const std::string& spec, const std::string& player);
private:
    BotManager() = default;
    ~BotManager();
    enum class Work { Login, Accounts, Logout, JoinExtra, Foreign, Skin, SkinSave, LeaveSession, SkinList, SkinPreview };
    struct Job { Work work; std::string name; std::uint64_t generation = 0; std::string address; std::string key = {};
                 std::shared_ptr<const skin::Skin> skin = {}; std::uint64_t hostNetherNetId = 0; };
    enum class Delivery { Notice, SeatReady, Failed, RelogReady, RelogFailed, PreparedExtra, ForeignReady, ForeignFailed, SkinReady, SkinFailed, SkinList, SkinPreview };
    static Delivery failureFor(Work);
    struct Result { Delivery delivery; std::string text, name; std::uint64_t generation = 0;
                    std::string token; std::shared_ptr<crypto::EcKey> key; std::shared_ptr<const skin::Skin> skin = {}; std::string nonce = {};
                    guest::Login seat = {}; std::vector<page::Skin> skins = {};
                    std::string image = {};
                    modtext::Text message = {}; };
    void announceAccounts(const std::vector<StoredAccount>& accounts);
    struct AccountAnnouncement { void* connection; std::uint64_t login; std::vector<std::string> values; };
    std::optional<AccountAnnouncement> accountAnnouncement_;
    void worker();
    void run(const Job&);
    struct Extra;
    std::optional<guest::Login> guestLogin(const std::string& name, const Extra* host, std::string& error);
    void prepareSeat(bool relog, const std::string& name, std::uint64_t generation, const Extra* host);
    void post(Result);
    void postMessage(Delivery delivery, modtext::Text message, std::string name = {}, std::uint64_t generation = 0);
    void enqueue(Job);
    bool pauseUntil(std::chrono::steady_clock::time_point);
    std::mutex workMutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::vector<Result> results_;
    std::thread thread_;
    bool stopping_ = false, loginBusy_ = false;
    bool guiSkinListPending_ = false;
    std::map<std::string, AuthCache> authCache_;
    std::map<std::string, std::string> unsavedRefresh_;
    Cooldown httpCooldown_;
    std::chrono::steady_clock::time_point lastNetworkJob_{};
    struct Slot {
        std::string name;
        BotSession session;
        std::shared_ptr<replay::BotCapture> capture;
        std::uint64_t generation = 0;
        std::uint64_t received = 0;
        std::uint64_t fedSerial = 0, fedAt = 0, askedAt = 0;
        std::uint64_t liquidCheckedAt = 0;
        gameplayer::Handle gamePlayer;
        std::optional<std::int32_t> gamePlayerMode;
        bool gamePlayerModeFailed = false;
        bool abilitiesNoted = false;
        std::optional<std::uint8_t> pendingHotbar;
        bool itemTerrainHeld = false, itemTerrainReady = false, itemTerrainWasReady = false;
        std::pair<std::int32_t, std::int32_t> itemFedChunk{};
        std::uint64_t itemFedAt = 0;
        std::string itemTerrainError;
        bool itemTerrainShared = false, itemHasWork = false;
        std::uint64_t itemWantsAt = 0, itemTurnCheckedAt = 0;
        std::optional<std::string> retryOpen;
        int retryOpenTries = 0;
        std::uint64_t retryOpenAt = 0, retryOpenCloses = 0;
    };
    static bool occupied(const Slot& slot) { return slot.session.state() != State::Idle; }
    static bool online(const Slot& slot)
    {
        const auto state = slot.session.state();
        return state == State::LoggingIn || state == State::Spawning || state == State::Spawned;
    }
    Slot* findBot(const std::string& name);
    std::size_t botCount() const;
    void leaveSlot(std::uint8_t sub, bool send);
    void leaveAll(bool send);
    void releaseDisconnected();
    void markMainPlayer();
    bool mainPlayerReplaced();
    struct Extra {
        ExtraConnection connection;
        std::uint64_t hostNetherNetId = 0;
        std::array<Slot, net::kSubCount> slots;
        const std::string& name() const { return slots[0].name; }
        possess::StateKeeper keeper;
        bool user = false;
        std::string address;
        guest::Host guestHost;
    };
    std::vector<std::unique_ptr<Extra>> extras_;
    struct Lingering { std::unique_ptr<Extra> extra; std::uint64_t until = 0; };
    std::vector<Lingering> lingering_;
    void closeLingering(bool all);
    Extra* findExtra(const std::string& name);
    bool isActive(const std::string& name);
    chatcommand::TextReply joinExtra(std::string name);
    chatcommand::TextReply joinExtraSub(std::string name, Extra& host, std::uint8_t sub);
    chatcommand::TextReply joinSub(std::string name, std::uint8_t sub);
    chatcommand::TextReply joinSeat(const std::string& host, std::uint8_t sub);
    chatcommand::TextReply joinAccountCommand(const syntax::Command& command, bool busy);
    chatcommand::TextReply joinGuestCommand(const syntax::Command& command, bool busy);
    std::optional<chatcommand::TextReply> joinBlocked(bool busy);
    chatcommand::TextReply actionCommand(const syntax::Command& command);
    chatcommand::TextReply sayCommand(const syntax::Target& target, const std::string& text);
    Slot* findActingBot(const std::string& name);
    chatcommand::TextReply statusCommand();
    chatcommand::TextReply leaveAllCommand(bool busy);
    struct ResolvedTarget {
        std::string name;
        std::optional<chatcommand::TextReply> error;
    };
    ResolvedTarget resolveTarget(const syntax::Target& target);
    const std::string& userGamertag();
    std::map<std::string, syntax::JoinMode> joinModes_;
    syntax::JoinMode joinModeFor(const std::string& name) const;
    void setJoinMode(const std::string& name, syntax::JoinMode mode);
    void applyJoinMode(Slot& slot);
    void pumpCaptures(std::uint64_t now);
    void reapCaptures();
    std::vector<std::shared_ptr<replay::BotCapture>> captures_;
    const char* joinModeLabel(const std::string& name) const;
    std::optional<std::string> seatOccupant(const std::string& host, std::uint8_t sub);
    void leaveExtra(std::size_t index, bool send, bool keepSession = false);
    void leaveExtras(bool send);
    void leaveExtraSub(Extra& extra, std::uint8_t sub, bool send);
    void pumpExtras();
    void servePaths();
    std::vector<std::string> terrainExtra_;
    std::uint64_t terrainUsedAt_ = 0;
    bool terrainReleasePending_ = false;
    std::uint64_t itemTerrainSince_ = 0;
    std::set<std::pair<std::int32_t, std::int32_t>> terrainHanded_;
    const void* terrainHandedOwner_ = nullptr;
    std::int32_t terrainHandedDimension_ = -1;
    std::uint64_t mainGoneSince_ = 0;
    void watchMainGone();
    std::uint32_t viewThread_ = 0;
    bool gameUpdateChecked_ = false, gameUpdateUsable_ = false;
    std::string gameAccount_;
    std::uint64_t gameAccountHost_ = 0;
    void* game_ = nullptr;
    struct FriendRejoin {
        enum class Phase { None, Leave, Joining } phase = Phase::None;
        std::uint64_t netherNetId = 0, since = 0;
    } friendRejoin_;
    void friendRejoinTick(void* game, std::uint64_t nowMs);
    void failFriendRejoin(const std::string& why);
    void scheduleRejoin(std::string packet, std::uint64_t friendWorld);
    void rejoinTimeouts(std::uint64_t nowMs);
    std::optional<possess::Uuid> userUuid_;
    struct ExtraRelog {
        enum class Phase { None, Preparing, Leaving, Rejoining } phase = Phase::None;
        std::string target;
        std::string token;
        std::string key;
        std::string nonce;
        std::uint64_t host = 0;
        possess::Uuid targetUuid{};
        std::vector<std::string> rejoin;
        std::uint64_t generation = 0, since = 0, serial = 0;
        std::int64_t leavingUnique = 0;
        const Extra* leavingConnection = nullptr;
        std::string transfer, where;
        std::uint64_t friendWorld = 0;
        bool toBot() const { return !target.empty(); }
    };
    ExtraRelog extraRelog_;
    std::uint64_t extraRelogGeneration_ = 0;
    chatcommand::TextReply extraRelogSwitch(const std::string& target);
    std::optional<chatcommand::TextReply> extraRelogBlocked(std::string& key, bool returning = false);
    void rememberUserUuid(const Extra* to);
    chatcommand::TextReply combinedSwitch(const std::string& name, Extra& host, std::uint8_t sub);
    void startCombined();
    void onForeignPrepared(Result, bool enabled);
    void startExtraRelog();
    void rejoinAfterLeaving(std::uint64_t nowMs, bool timedOut);
    void extraRelogTick(std::uint64_t nowMs);
    Extra* userExtra();
    bool startUserExtra(std::string& error);
    struct Rider { std::string name, host; std::uint64_t since = 0; std::uint8_t sub = 1; };
    std::vector<Rider> riders_;
    struct Home { std::string name, host; };
    std::vector<Home> homes_;
    void setHome(const std::string& name, const std::string& host);
    std::string takeHome(const std::string& name);
    bool sendHome(const std::string& name, std::uint8_t sub, std::uint64_t nowMs);
    std::uint64_t ridersNotBefore_ = 0;
    void leaveRiders();
    void riderTick(std::uint64_t nowMs);
    struct PendingPossess { std::string name; std::uint64_t since = 0, uuidSince = 0; };
    PendingPossess pendingPossess_;
    chatcommand::TextReply moveThenPossess(const std::string& name);
    void possessTick(std::uint64_t nowMs);
    void endGameAccount();
    std::optional<std::pair<std::uint64_t, std::int64_t>> mainIds() const;
    std::mutex sessionMutex_;
    InventoryView inventoryView_;
    static constexpr std::uint64_t kScreenOpenWaitMs = 3000;
    replywait::Mark screenAsked_;
    bool screenPopAsked_ = false;
    Slot* slotOfPlayer(void* player);
    void pumpBotScreen();
    struct EnderOpen { std::string bot; std::vector<std::array<std::int32_t, 3>> chests; std::size_t next = 0; replywait::Mark tried; };
    std::optional<EnderOpen> enderOpen_;
    static constexpr std::uint64_t kEnderTryMs = 1500;
    std::optional<std::string> clickNextEnderChest(Slot& slot);
    struct ItemTask {
        std::string bot;
        ItemJob::Request request;
        std::uint64_t nextCheck = 0;
        std::uint64_t seenSerial = ~0ull;
        std::string lastError;
        int roundsSeen = 0;
    };
    std::vector<ItemTask> itemTasks_;
    std::size_t itemTaskCursor_ = 0;
    std::vector<ItemJob> itemJobs_;
    ItemJob* findItemJob(const std::string& bot);
    ItemTask* findItemTask(const std::string& bot);
    bool itemTaskHasWork(Slot& slot, const ItemTask& task);
    ItemJob::BotWorld itemWorld(const Slot& slot) const;
    bool terrainFeedable(const Slot& slot) const;
    void giveWorld(Slot& slot, bool screen);
    chatcommand::TextReply itemJobCommand(const syntax::Command& c, Slot& slot, const syntax::Origin& origin);
    void pumpItemJob();
    void abortItemJob(const std::string& why);
    void pumpInventoryView(std::uint64_t now);
    void pumpGamePlayers();
    void pumpGamePlayer(Slot& slot);
    void tickSession(Slot& slot, std::uint64_t now);
    bool gameContext_ = false;
    void pumpPlayerView(std::uint64_t now);
    std::array<Slot, net::kSubCount> slots_;
    std::string possessed_;
    std::uint64_t generation_ = 0, playerSerial_ = 0, dropped_ = 0;
    const void* mainPlayer_ = nullptr;
    std::uint64_t mainLogin_ = 0;
    unsigned loggedRegrab_ = 0;
    std::atomic<bool> running_{false};
    std::atomic<bool> leaveRequested_{false}, leaveDone_{false};
    bool possessing_ = false;
    std::uint8_t possessedSub_ = 1;
    chatcommand::TextReply relogSwitch(const std::string& target);
    void onRelogPrepared(Result, bool enabled);
    void startRelog();
    std::optional<std::pair<possess::Uuid, possess::Uuid>> relogUuids(const std::string& target) const;
    void rejoinMembers();
    void relogTick(std::uint64_t nowMs);
    void pump();
    static void pumpFromReceive();
    const gameplayer::Handle* gameScope(const Slot& slot) const;
    struct Relog {
        enum class Phase { None, Preparing, Rejoining } phase = Phase::None;
        std::string target;
        bool botLoginSent = false;
        struct Member { std::string name; guest::Login seat = {}; bool ready = false, failed = false; std::uint8_t sub = 1; };
        std::vector<Member> members;
        std::uint64_t generation = 0, since = 0, serial = 0, joinAt = 0;
        bool combined = false;
        std::string host;
        std::uint8_t viewSub = 1;
        std::optional<std::pair<possess::Uuid, possess::Uuid>> uuids;
        bool toBot() const { return !target.empty(); }
    };
    Relog relog_;
    std::uint64_t relogGeneration_ = 0;
    std::vector<modtext::Text> pendingChat_;
    struct CommandResult { std::string bot; chat::Output output; };
    std::vector<CommandResult> commandResults_;
    void collectCommandOutputs(Slot& slot);
    void flushCommandOutputs();
    void refreshCommandOutputLanguage();
    void guiRecord(modtext::Text line, bool error, std::optional<chat::OutputLine> output = {},
                   std::optional<std::string> translated = {});
    void guiPrint(const modtext::Text& line);
    struct GuiMessage {
        std::uint64_t id;
        modtext::Text line;
        bool error;
        std::optional<chat::OutputLine> output;
        std::optional<std::string> translated;
    };
    std::vector<GuiMessage> guiLog_;
    std::string guiLogLanguage_;
    std::uint64_t guiLogSerial_ = 0, guiAccountsAt_ = 0;
    bool guiAccountsRead_ = false;
    std::vector<std::string> guiAccounts_;
    std::vector<page::Skin> guiSkins_;
    page::Preview guiPreview_;
    std::atomic<std::uint64_t> previewSerial_{0};
    chatcommand::TextReply skinCommand(const std::vector<std::string>& args);
    chatcommand::TextReply stealSkin(const std::vector<std::string>& args);
    void saveStolenSkin(const Job&);
    bool loadSkinSettings(modtext::Text& message);
    std::string currentAccount() const;
    std::string resolveSkin(const std::string& key, std::uint8_t sub) const;
    void requestSkin(const std::string& spec);
    void onSkinResult(Result);
    void applySkins(std::uint64_t nowMs);
    skin::SkinConfig skinSettings_;
    std::string userGamertag_, userGamertagShown_;
    std::uint64_t userGamertagLogin_ = ~0ull;
    struct SkinBuild { bool ready = false, failed = false; std::shared_ptr<const skin::Skin> skin; std::string label, error; };
    std::map<std::string, SkinBuild> skinBuilds_;
    struct SkinSent { std::string stamp, spec, seenStamp; std::uint64_t seenAt = 0, generation = 0; };
    std::map<std::string, SkinSent> skinSent_;
    std::uint64_t skinGeneration_ = 0;
    std::set<std::string> skinReported_;
};
}
