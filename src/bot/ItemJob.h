#pragma once
#include "BotProtocol.h"
#include "GameTerrain.h"
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace tsukuyomi::bot {
class BotSession;
namespace gameplayer { class Handle; }

class ItemJob {
public:
    enum class Kind : std::uint8_t { Loader, Craft };
    struct Request {
        Kind kind = Kind::Loader;
        std::array<std::int32_t, 3> block{};
        std::string item;
        int recipe = 0;
        bool leaveOne = false;
    };
    static constexpr double kServerReach = 5.6;
    struct BotWorld {
        bool other = false;
        std::optional<gameterrain::World> terrain;
    };

    ItemJob(std::string bot, Request request);
    const std::string& bot() const { return bot_; }
    const std::string& message() const { return message_; }
    bool notable() const { return notable_; }
    int rounds() const { return rounds_; }
    const std::string& roundError() const { return roundError_; }
    bool idle() const { return phase_ == Phase::Idle; }
    void requestStop() { stopWanted_ = true; }
    void setWorld(BotWorld world) { world_ = std::move(world); }
    const BotWorld& world() const { return world_; }
    bool tick(BotSession& session, const gameplayer::Handle& player, std::uint64_t nowMs, std::vector<std::string>& lines);
    void abort(const std::string& why, std::vector<std::string>& lines);
    static std::optional<std::array<std::int32_t, 3>> findCraftingTable(protocol::Vec3 eye, const BotWorld& world);
    static std::vector<std::array<std::int32_t, 3>> findBlocks(protocol::Vec3 eye, const std::string& name, const BotWorld& world);
    static std::uint8_t faceToward(protocol::Vec3 eye, const std::array<std::int32_t, 3>& block);

private:
    enum class Phase : std::uint8_t { Start, Walking, Opening, Holding, Settling, Working, Cleaning, Confirming, Idle, Reopening, Done };
    bool fail(const std::string& why, std::vector<std::string>& lines);
    void release(const wchar_t* why);
    bool go(BotSession& session, const gameplayer::Handle& player, std::uint64_t now, std::vector<std::string>& lines);
    bool startOpening(BotSession& session, const gameplayer::Handle& player, std::vector<std::string>& lines);
    bool hasWork() const;
    void beginRound();
    void noteWaiting(BotSession& session, std::uint64_t now);
    void endRound(BotSession& session, const std::string& text, bool error);
    bool workStep(std::vector<std::string>& lines);
    bool loaderStep();
    bool craftStep(std::vector<std::string>& lines);
    static bool pendingStacks();
    bool waitForResend(BotSession& session, std::uint64_t now, std::vector<std::string>& lines);
    std::map<std::string, int> countsNow() const;
    std::string where() const;

    std::string bot_;
    Request request_;
    BotWorld world_;
    void* screenPlayer_ = nullptr;
    Phase phase_ = Phase::Start;
    bool useBlock_ = true;
    std::uint64_t phaseAt_ = 0, roundStartedAt_ = 0, closesAtOpen_ = 0, now_ = 0, tickedAt_ = 0;
    std::uint64_t phaseAlive_ = 0;
    bool phaseWaited(const BotSession& session, std::uint64_t minMs) const;
    bool tickNoted_ = false;
    bool notable_ = true, stopWanted_ = false;
    bool inRound_ = false;
    std::string message_;
    int rounds_ = 0;
    std::string roundError_;
    int reopens_ = 0;
    std::string openedBlock_;
    std::uint64_t blockCheckedAt_ = 0;
    std::uint64_t idleSerial_ = ~0ull, idleTriedAt_ = 0;
    std::uint64_t idleLookedAt_ = 0, waitingSince_ = 0;
    bool waitNoted_ = false, lateNoted_ = false, lookAfterRound_ = false;
    bool startAfterRound_ = false;
    std::uint64_t gameClosedAtOpen_ = 0;
    int refusedOpens_ = 0;
    int againNotes_ = 0;
    std::uint64_t reopenSince_ = 0;
    std::uint64_t resendAt_ = 0, resendAlive_ = 0;
    std::map<std::string, int> resendCounts_;
    bool resendCounted_ = false, slowNoted_ = false;
    int roundSyncs_ = 0;
    std::uint64_t roundSyncMs_ = 0;
    int before_ = 0;
    std::vector<std::pair<const char*, int>> slots_;
    struct CraftState;
    std::shared_ptr<CraftState> craft_;
};
}
