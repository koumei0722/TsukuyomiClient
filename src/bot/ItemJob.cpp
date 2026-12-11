#include "ItemJob.h"
#include <Windows.h>
#include "BotNet.h"
#include "BotScreen.h"
#include "BotSession.h"
#include "GamePath.h"
#include "GamePlayer.h"
#include "core/Logger.h"
#include "core/Strings.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/ReplyWait.h"
#include "game/ContainerUi.h"
#include "hooks/Detours.h"
#include "modules/ItemScroller.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <memory>

namespace tsukuyomi::bot {
namespace {
namespace cui = containerui;
const std::string kInventory = "inventory_items", kHotbar = "hotbar_items", kCursor = "cursor_items", kContainer = "container_items",
                  kGrid = "crafting_input_items";
constexpr std::uint64_t kWalkLimitMs = 60000, kOpenWaitMs = 4000, kHoldWaitMs = 1000, kSettleMs = 300, kConfirmMs = 5000,
                        kCraftLimitMs = 300000, kReopenWaitMs = 200, kRetryMs = 5000;
constexpr std::uint64_t kIdleLookMs = 250, kWaitNoteMs = 10000, kResendLimitMs = 15000, kSlowRoundMs = 15000;
constexpr int kMaxReopens = 3;
constexpr int kMaxRefusedOpens = 3;
constexpr int kClicksPerFrame = 16;

class BotContext {
public:
    explicit BotContext(void* player) : previous_(gameplayer::exchangeOverride(player)) { net::beginScreenSends(player); }
    ~BotContext()
    {
        net::endScreenSends();
        gameplayer::exchangeOverride(previous_);
    }
    BotContext(const BotContext&) = delete;
    BotContext& operator=(const BotContext&) = delete;
private:
    void* previous_;
};

std::string nameOf(const void* stack) { return !stack || cui::isEmpty(stack) ? std::string() : cui::itemName(stack); }
bool matches(const void* stack, const std::string& item)
{
    const auto name = nameOf(stack);
    return !name.empty() && (item.empty() || name == item);
}
int countIn(const std::string& coll, const std::string& item)
{
    int total = 0;
    const int size = cui::collectionSize(coll);
    for (int i = 0; i < size; ++i)
        if (const void* st = cui::stackAt(coll, i); matches(st, item)) total += cui::countOf(st);
    return total;
}
int playerCount(const std::string& item) { return countIn(kInventory, item) + countIn(kHotbar, item); }
int movableCount(const std::string& item, bool leaveOne)
{
    if (!leaveOne) return playerCount(item);
    int total = 0;
    for (const auto* coll : {&kInventory, &kHotbar})
        for (int i = 0, n = cui::collectionSize(*coll); i < n; ++i)
            if (const void* st = cui::stackAt(*coll, i); matches(st, item)) total += std::max(cui::countOf(st) - 1, 0);
    return total;
}
double distanceTo(protocol::Vec3 eye, const std::array<std::int32_t, 3>& block)
{
    return std::hypot(block[0] + 0.5 - eye.x, block[1] + 0.5 - eye.y, block[2] + 0.5 - eye.z);
}
std::uint8_t faceTowardOf(protocol::Vec3 eye, const std::array<std::int32_t, 3>& block)
{
    const double d[3] = {eye.x - (block[0] + 0.5), eye.y - (block[1] + 0.5), eye.z - (block[2] + 0.5)};
    const int axis = std::abs(d[1]) >= std::abs(d[0]) && std::abs(d[1]) >= std::abs(d[2]) ? 1 : std::abs(d[0]) >= std::abs(d[2]) ? 0 : 2;
    if (axis == 1) return d[1] > 0 ? 1 : 0;
    if (axis == 2) return d[2] > 0 ? 3 : 2;
    return d[0] > 0 ? 5 : 4;
}
bool g_knownSet = false;
std::uint64_t g_knownWorld = 0;
const void* blockAt(void* region, int x, int y, int z)
{
    void* const sub = blockwrite::findSubChunk(region, x, y, z);
    if (!sub) return nullptr;
    blockwrite::noteLiveSubChunk(sub);
    return blockwrite::readBlockOf(sub, 0, blockwrite::beIndexOf(x, y, z));
}
bool prepareReads()
{
    const auto world = blockwrite::worldGeneration();
    if (g_knownSet && g_knownWorld == world) return true;
    blocks::Table table;
    if (!blocks::resolve({}, table)) return false;
    std::vector<const void*> known;
    for (const auto& [name, block] : table) { (void)name; known.push_back(block); blocks::appendStateVariants(block, known); }
    blockwrite::setKnownBlocks(known.data(), known.size());
    g_knownSet = true; g_knownWorld = world;
    return true;
}
std::map<std::string, std::string> g_lastFailure;
std::string blockName(const void* block)
{
    char name[96]{};
    return block && blocks::nameOfBlock(block, name, sizeof(name)) ? std::string(name) : std::string();
}
using Position = std::array<std::int32_t, 3>;
class Reader {
public:
    explicit Reader(const ItemJob::BotWorld& world) : world_(world)
    {
        if (!world.other) {
            region_ = gamepath::clientRegion();
            ok_ = region_ && prepareReads();
        } else {
            ok_ = world.terrain.has_value();
        }
    }
    bool ok() const { return ok_; }
    std::vector<const void*> read(const std::vector<Position>& positions) const
    {
        std::vector<const void*> out(positions.size(), nullptr);
        if (!ok_ || positions.empty()) return out;
        if (!world_.other) {
            for (std::size_t i = 0; i < positions.size(); ++i) out[i] = blockAt(region_, positions[i][0], positions[i][1], positions[i][2]);
            return out;
        }
        const auto& t = *world_.terrain;
        static_assert(sizeof(Position) == sizeof(std::int32_t[3]));
        if (!gamepath::blocksIn(t.level, t.dimension, t.source, reinterpret_cast<const std::int32_t(*)[3]>(positions.data()), positions.size(), out.data()))
            return std::vector<const void*>(positions.size(), nullptr);
        std::map<std::pair<std::int32_t, std::int32_t>, bool> has;
        for (std::size_t i = 0; i < positions.size(); ++i) {
            const std::pair key{positions[i][0] >> 4, positions[i][2] >> 4};
            auto found = has.find(key);
            if (found == has.end()) found = has.emplace(key, gameterrain::hasChunk(key.first, key.second)).first;
            if (!found->second) out[i] = nullptr;
        }
        return out;
    }
    const void* read(const Position& at) const { return read(std::vector<Position>{at}).front(); }
private:
    const ItemJob::BotWorld& world_;
    void* region_ = nullptr;
    bool ok_ = false;
};
std::vector<Position> inReach(protocol::Vec3 eye)
{
    const auto radius = static_cast<int>(std::ceil(ItemJob::kServerReach));
    const int ex = static_cast<int>(std::floor(eye.x)), ey = static_cast<int>(std::floor(eye.y)), ez = static_cast<int>(std::floor(eye.z));
    std::vector<Position> out;
    for (int x = ex - radius; x <= ex + radius; ++x)
        for (int y = ey - radius; y <= ey + radius; ++y)
            for (int z = ez - radius; z <= ez + radius; ++z)
                if (const Position at{x, y, z}; distanceTo(eye, at) <= ItemJob::kServerReach) out.push_back(at);
    return out;
}
}

struct ItemJob::CraftState {
    itemscrollerlogic::Recipe recipe;
    ItemScroller::BotCraft state;
    std::map<std::string, int> before;
    int resultBefore = 0;
    ItemScroller::BotCraftStatus status = ItemScroller::BotCraftStatus::Working;
    bool putBack = false;
    bool timedOut = false;
};

ItemJob::ItemJob(std::string bot, Request request) : bot_(std::move(bot)), request_(std::move(request)) {}

std::uint8_t ItemJob::faceToward(protocol::Vec3 eye, const std::array<std::int32_t, 3>& block) { return faceTowardOf(eye, block); }

std::optional<std::array<std::int32_t, 3>> ItemJob::findCraftingTable(protocol::Vec3 eye, const BotWorld& world)
{
    const Reader reader(world);
    if (!reader.ok()) return std::nullopt;
    const auto positions = inReach(eye);
    const auto blocks = reader.read(positions);
    std::optional<std::array<std::int32_t, 3>> best;
    double bestDistance = 0;
    for (std::size_t i = 0; i < positions.size(); ++i) {
        const double d = distanceTo(eye, positions[i]);
        if ((best && d >= bestDistance) || blockName(blocks[i]) != "minecraft:crafting_table") continue;
        best = positions[i]; bestDistance = d;
    }
    return best;
}

std::vector<std::array<std::int32_t, 3>> ItemJob::findBlocks(protocol::Vec3 eye, const std::string& wanted, const BotWorld& world)
{
    const Reader reader(world);
    if (!reader.ok()) {
        log().info(L"Bot: cannot read the blocks around the bot to look for {}", toUtf16(wanted));
        return {};
    }
    const auto positions = inReach(eye);
    const auto blocks = reader.read(positions);
    struct Found { std::array<std::int32_t, 3> at; bool covered; double distance; };
    std::vector<Found> found;
    int unreadable = 0;
    for (std::size_t i = 0; i < positions.size(); ++i) {
        const auto& at = positions[i];
        if (!blocks[i]) { ++unreadable; continue; }
        if (blockName(blocks[i]) != wanted) continue;
        bool motion = true, liquid = false;
        const void* const above = reader.read(Position{at[0], at[1] + 1, at[2]});
        if (above && !blocks::materialFlags(above, motion, liquid)) motion = true;
        found.push_back({at, !above || motion, distanceTo(eye, at)});
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
        return a.covered != b.covered ? !a.covered : a.distance < b.distance;
    });
    std::vector<std::array<std::int32_t, 3>> out;
    for (const auto& f : found) out.push_back(f.at);
    if (out.empty()) log().info(L"Bot: no {} within {} of ({:.1f}, {:.1f}, {:.1f}) ({} blocks not loaded)", toUtf16(wanted), kServerReach,
                                eye.x, eye.y, eye.z, unreadable);
    return out;
}

std::string ItemJob::where() const
{
    return useBlock_ ? std::format("({}, {}, {})", request_.block[0], request_.block[1], request_.block[2]) : std::string("its 2x2 grid");
}

bool ItemJob::fail(const std::string& why, std::vector<std::string>& lines)
{
    release(L"the bot's job stopped");
    message_ = why;
    lines.push_back("Bot " + bot_ + ": " + why);
    if (std::string& last = g_lastFailure[bot_]; last != why) {
        last = why;
        log().info(L"Bot: {}: item job stopped: {}", toUtf16(bot_), toUtf16(why));
    }
    phase_ = Phase::Done;
    return true;
}
void ItemJob::release(const wchar_t* why)
{
    if (botscreen::expectingFor(screenPlayer_)) botscreen::cancel();
    if (hooks::botScreenHeld(screenPlayer_)) hooks::releaseBotScreen(screenPlayer_, why);
}
void ItemJob::abort(const std::string& why, std::vector<std::string>& lines)
{
    if (phase_ == Phase::Done) return;
    notable_ = false;
    fail("stopped (" + why + ")", lines);
}

bool ItemJob::phaseWaited(const BotSession& session, std::uint64_t minMs) const
{
    return phaseAt_ == 0 || replywait::overdue(replywait::Mark{phaseAlive_, phaseAt_}, session.serverAliveMs(), now_, minMs);
}

bool ItemJob::go(BotSession& session, const gameplayer::Handle& player, std::uint64_t now, std::vector<std::string>& lines)
{
    const auto enter = [&](Phase phase) { phase_ = phase; phaseAt_ = now; phaseAlive_ = session.serverAliveMs(); };
    if (request_.kind == Kind::Craft) {
        useBlock_ = !ItemScroller::recipeFitsGrid(craft_->recipe, 4);
        if (useBlock_) {
            const auto table = findCraftingTable(session.position(), world_);
            if (!table)
                return fail(std::format("no crafting table within {} blocks (recipe {} does not fit the 2x2 grid)", kServerReach, request_.recipe),
                            lines);
            request_.block = *table;
        }
        log().info(L"Bot: {}: crafting recipe {} ({}) with {}{}", toUtf16(bot_), request_.recipe, toUtf16(craft_->recipe.result.name),
                   useBlock_ ? L"the crafting table at " : L"", toUtf16(where()));
    } else {
        const void* const block = Reader(world_).read(request_.block);
        if (!block)
            return fail("the block at " + where() + (world_.other ? std::string(" is not loaded around the bot yet")
                                                                  : std::string(" is not loaded on your client (the bot must be near you)")), lines);
        const auto name = blockName(block);
        const int used = blocks::usedByClick(block);
        const bool entity = blocks::hasBlockEntity(block);
        if (used != 1 || !entity) {
            if (reopenSince_ != 0 && now - reopenSince_ < kRetryMs) {
                phase_ = Phase::Reopening;
                return false;
            }
            if (name == "minecraft:air") return fail("there is no container at " + where(), lines);
            return fail(std::format("{} is {}, which does not open a screen (use handler {}, block entity {}); not clicking it", where(),
                                    name.empty() ? std::string("an unnamed block") : name, used, entity ? "yes" : "no"), lines);
        }
        log().info(L"Bot: {}: loading into {} at {}", toUtf16(bot_), toUtf16(name), toUtf16(where()));
    }
    if (useBlock_ && distanceTo(session.position(), request_.block) > kServerReach) {
        const protocol::Vec3 target{request_.block[0] + 0.5f, float(request_.block[1]), request_.block[2] + 0.5f};
        if (const auto reason = session.walkTo(target, WalkMode::Path)) return fail("cannot walk to " + where() + ": " + *reason, lines);
        enter(Phase::Walking);
        return false;
    }
    if (startOpening(session, player, lines)) return true;
    if (phase_ != Phase::Reopening) enter(Phase::Opening);
    return false;
}

bool ItemJob::startOpening(BotSession& session, const gameplayer::Handle& player, std::vector<std::string>& lines)
{
    screenPlayer_ = player.get();
    if (botscreen::holds(screenPlayer_) && !botscreen::expectingFor(screenPlayer_)) return fail("another bot screen is open", lines);
    if (botscreen::expecting() || !botscreen::hasFreeScreen()) {
        phase_ = Phase::Reopening;
        phaseAt_ = now_; phaseAlive_ = session.serverAliveMs();
        closesAtOpen_ = session.containerCloses();
        return false;
    }
    phase_ = Phase::Opening;
    reopenSince_ = 0;
    session.resetStackRequests();
    botscreen::expect(player.get(), true);
    session.setScreen(true, false);
    closesAtOpen_ = session.containerCloses();
    gameClosedAtOpen_ = session.gameClosedOpens();
    std::optional<std::string> reason;
    if (useBlock_) {
        const auto eye = session.position();
        const protocol::Vec3 block{float(request_.block[0]), float(request_.block[1]), float(request_.block[2])};
        reason = session.build(block, faceTowardOf(eye, request_.block), kServerReach + 1, false, true);
        openedBlock_ = blockName(Reader(world_).read(request_.block));
    } else {
        gameplayer::CurrentScope scope(&player);
        if (!session.openInventoryOnServer()) reason = "cannot open its inventory on the server";
    }
    if (reason) {
        botscreen::cancel(); session.setScreen(false, false);
        return fail(*reason, lines);
    }
    return false;
}

bool ItemJob::hasWork() const
{
    if (request_.kind == Kind::Loader) return movableCount(request_.item, request_.leaveOne) > 0;
    std::map<std::string, int> need;
    for (const auto& ing : craft_->recipe.items) if (!ing.empty()) ++need[ing.name];
    for (const auto& [name, n] : need)
        if (movableCount(name, request_.leaveOne) + countIn(kGrid, name) + countIn(kCursor, name) < n) return false;
    return !need.empty();
}

void ItemJob::beginRound()
{
    inRound_ = true;
    reopens_ = 0;
    roundStartedAt_ = now_;
    waitingSince_ = 0;
    slowNoted_ = false; resendCounted_ = false; roundSyncs_ = 0; roundSyncMs_ = 0; startAfterRound_ = false;
    if (request_.kind == Kind::Loader) {
        before_ = playerCount(request_.item);
        return;
    }
    craft_->state = ItemScroller::BotCraft{};
    craft_->state.leaveOne = request_.leaveOne;
    craft_->status = ItemScroller::BotCraftStatus::Working;
    craft_->putBack = false;
    craft_->timedOut = false;
    craft_->before.clear();
    for (const auto& ing : craft_->recipe.items)
        if (!ing.empty() && !craft_->before.count(ing.name))
            craft_->before[ing.name] = playerCount(ing.name) + countIn(kGrid, ing.name) + countIn(kCursor, ing.name);
    craft_->resultBefore = playerCount(craft_->recipe.result.name);
}

void ItemJob::noteWaiting(BotSession& session, std::uint64_t now)
{
    if (waitingSince_ == 0) { waitingSince_ = now; waitNoted_ = false; return; }
    if (waitNoted_ || now - waitingSince_ < kWaitNoteMs) return;
    waitNoted_ = true;
    std::string what;
    if (request_.kind == Kind::Loader) {
        what = std::format("no {} to move", request_.item.empty() ? std::string("item") : request_.item);
    } else {
        std::map<std::string, int> need;
        for (const auto& ing : craft_->recipe.items) if (!ing.empty()) ++need[ing.name];
        for (const auto& [name, n] : need)
            what += std::format("{}{} {}/{}", what.empty() ? "" : ", ", name,
                                movableCount(name, request_.leaveOne) + countIn(kGrid, name) + countIn(kCursor, name), n);
    }
    int shown = 0, kept = 0;
    for (const auto* coll : {&kInventory, &kHotbar})
        for (int i = 0, n = cui::collectionSize(*coll); i < n; ++i) shown += cui::countOf(cui::stackAt(*coll, i));
    for (const auto& item : session.inventory().slots) if (!item.empty()) kept += item.count;
    log().info(L"Bot: {}: waiting for {} s with nothing to do ({}; the screen shows {} item(s), the bot's record {})", toUtf16(bot_),
               (now - waitingSince_) / 1000, toUtf16(what), shown, kept);
}

void ItemJob::endRound(BotSession& session, const std::string& text, bool error)
{
    inRound_ = false;
    reopens_ = 0;
    if (!error || text != roundError_) {
        const std::wstring took = error ? std::wstring() : std::format(L" in {:.1f} s", (now_ - roundStartedAt_) / 1000.0);
        const std::wstring synced = roundSyncs_ ? std::format(L" (waited for the server to resend the inventory {} time(s), {:.1f} s in all: pickups or rejections)",
                                                             roundSyncs_, roundSyncMs_ / 1000.0) : std::wstring();
        log().info(L"Bot: {}: {}{}{}", toUtf16(bot_), toUtf16(text), took, synced);
    }
    if (error) roundError_ = text;
    else { roundError_.clear(); ++rounds_; g_lastFailure.erase(bot_); }
    startAfterRound_ = !error && (request_.kind == Kind::Craft || roundSyncs_ > 0);
    idleSerial_ = session.inventory().serial;
    idleTriedAt_ = now_;
    idleLookedAt_ = now_;
    lookAfterRound_ = true;
    phase_ = Phase::Idle;
    phaseAt_ = now_; phaseAlive_ = session.serverAliveMs();
}

bool ItemJob::tick(BotSession& session, const gameplayer::Handle& player, std::uint64_t now, std::vector<std::string>& lines)
{
    now_ = now;
    if (phase_ == Phase::Done) return true;
    const std::string stopWhy = "stopped";
    if (stopWanted_ && (phase_ <= Phase::Holding || phase_ == Phase::Reopening)) {
        notable_ = false;
        if (phase_ == Phase::Walking) session.stopActions();
        return fail(stopWhy, lines);
    }
    if (!player.get()) return fail("has no game player", lines);
    if (!session.canAct() && (phase_ <= Phase::Opening || phase_ == Phase::Reopening)) return fail("cannot act now", lines);
    const auto enter = [&](Phase phase) { phase_ = phase; phaseAt_ = now; phaseAlive_ = session.serverAliveMs(); };
    switch (phase_) {
    case Phase::Start: {
        if (!botscreen::available()) return fail("the game's screens for bots are unavailable (see Tsukuyomi.log)", lines);
        if (request_.kind == Kind::Craft) {
            craft_ = std::make_shared<CraftState>();
            craft_->recipe = ItemScroller::instance().recipeByNumber(request_.recipe);
            if (craft_->recipe.empty()) return fail(std::format("ItemScroller has no recipe {}", request_.recipe), lines);
        }
        return go(session, player, now, lines);
    }
    case Phase::Reopening:
        if (session.containerCloses() != closesAtOpen_) { closesAtOpen_ = session.containerCloses(); phaseAt_ = now; phaseAlive_ = session.serverAliveMs(); return false; }
        if (botscreen::holds(screenPlayer_) || botscreen::expecting() || !botscreen::hasFreeScreen() || !phaseWaited(session, kReopenWaitMs)) return false;
        if (botscreen::localScreenOpen()) return false;
        return go(session, player, now, lines);
    case Phase::Walking:
        if (distanceTo(session.position(), request_.block) <= kServerReach - 1.0) session.stopActions();
        else if (session.walking()) {
            if (now - phaseAt_ > kWalkLimitMs) { session.stopActions(); return fail("took too long to walk to " + where(), lines); }
            return false;
        }
        if (distanceTo(session.position(), request_.block) > kServerReach)
            return fail(std::format("could not get within {} blocks of {} ({:.1f} away)", kServerReach, where(),
                                    distanceTo(session.position(), request_.block)), lines);
        if (startOpening(session, player, lines)) return true;
        if (phase_ != Phase::Reopening) enter(Phase::Opening);
        return false;
    case Phase::Opening:
        if (botscreen::alive(screenPlayer_)) { refusedOpens_ = 0; enter(Phase::Holding); return false; }
        if (!botscreen::expectingFor(screenPlayer_)) {
            if (session.gameClosedOpens() != gameClosedAtOpen_ && refusedOpens_ < kMaxRefusedOpens) {
                ++refusedOpens_;
                log().info(L"Bot: {}: the game closed the screen it was handed; opening {} again ({}/{})", toUtf16(bot_), toUtf16(where()),
                           refusedOpens_, kMaxRefusedOpens);
                closesAtOpen_ = session.containerCloses();
                enter(Phase::Reopening);
                reopenSince_ = now;
                return false;
            }
            return fail("the game did not make the screen for " + where() + " (see Tsukuyomi.log)", lines);
        }
        if (phaseWaited(session, kOpenWaitMs)) return fail("the server did not open " + where(), lines);
        return false;
    case Phase::Holding:
        if (!botscreen::alive(screenPlayer_)) return fail("the screen for " + where() + " closed", lines);
        if (botscreen::held(screenPlayer_)) { enter(Phase::Settling); return false; }
        if (now - phaseAt_ > kHoldWaitMs) {
            hooks::popTopScreen();
            return fail("the game showed the bot's screen instead of keeping it hidden; closed it", lines);
        }
        return false;
    case Phase::Settling:
    case Phase::Working:
    case Phase::Cleaning:
    case Phase::Confirming:
    case Phase::Idle: {
        if (!botscreen::held(screenPlayer_) || !botscreen::alive(screenPlayer_))
            return fail("interrupted (the bot's screen was closed)", lines);
        if (stopWanted_ && phase_ != Phase::Cleaning) {
            notable_ = false;
            if (request_.kind != Kind::Craft) return fail(stopWhy, lines);
            enter(Phase::Cleaning);
        }
        bool blockChanged = false;
        if (useBlock_ && now - blockCheckedAt_ >= 500) {
            blockCheckedAt_ = now;
            const auto name = blockName(Reader(world_).read(request_.block));
            blockChanged = !name.empty() && name != openedBlock_;
        }
        if (phase_ != Phase::Cleaning && (session.containerCloses() != closesAtOpen_ || blockChanged)) {
            release(L"the server closed the container");
            if (inRound_ && ++reopens_ > kMaxReopens) return fail("the server kept closing " + where(), lines);
            log().info(L"Bot: {}: {} {}; opening again", toUtf16(bot_), blockChanged ? L"the block changed at" : L"the server closed",
                       toUtf16(where()));
            closesAtOpen_ = session.containerCloses();
            if (craft_) {
                craft_->state = ItemScroller::BotCraft{};
                craft_->state.leaveOne = request_.leaveOne;
                craft_->putBack = false;
            }
            enter(Phase::Reopening);
            reopenSince_ = now;
            return false;
        }
        if (now - tickedAt_ >= 16) {
            tickedAt_ = now;
            std::uint32_t result = 0;
            if (!botscreen::tickHidden(screenPlayer_, result)) return fail("cannot tick the bot's screen (see Tsukuyomi.log)", lines);
            if (result & ~1u && !tickNoted_) {
                tickNoted_ = true;
                log().info(L"Bot: {}: the bot's screen tick returned {:#x}", toUtf16(bot_), result);
            }
        }
        if (phase_ == Phase::Settling && !phaseWaited(session, kSettleMs)
            && (request_.kind == Kind::Loader ? session.openContents() : session.uiContents()) == 0) return false;
        bool lookOnly = false;
        if (phase_ == Phase::Idle) {
            const auto serial = session.inventory().serial;
            const bool changed = serial != idleSerial_;
            const bool retry = !roundError_.empty() && now - idleTriedAt_ >= kRetryMs;
            lookOnly = !changed && !retry;
            if (lookOnly && ((waitingSince_ == 0 && !lookAfterRound_) || now - idleLookedAt_ < kIdleLookMs)) return false;
            idleLookedAt_ = now;
            if (!lookOnly) {
                idleSerial_ = serial;
                idleTriedAt_ = now;
            }
        }
        BotContext context(player.get());
        std::optional<cui::ForeignScreen> screen(std::in_place, botscreen::controller(screenPlayer_));
        const auto failScreen = [&](const std::string& reason) {
            screen.reset();
            return fail(reason, lines);
        };
        if (!screen->ok()) return failScreen("cannot read the bot's screen (see Tsukuyomi.log)");
        if (phase_ == Phase::Cleaning) {
            const bool clean = !craft_ || ItemScroller::instance().botCraftPutBack(craft_->recipe, craft_->state);
            if (!clean && now - phaseAt_ < 500) return false;
            return failScreen(clean ? stopWhy : stopWhy + "; could not put everything back from the grid");
        }
        std::string error;
        if (waitForResend(session, now, error)) {
            if (!error.empty()) return failScreen(error);
            if (phase_ == Phase::Idle) lookAfterRound_ = true;
            return phase_ == Phase::Done;
        }
        if (phase_ == Phase::Idle) {
            const bool afterRound = std::exchange(lookAfterRound_, false);
            if (!hasWork()) {
                noteWaiting(session, now);
                return false;
            }
            const bool startNow = std::exchange(startAfterRound_, false) && afterRound;
            if (lookOnly && afterRound && waitingSince_ == 0 && !startNow) return false;
            if (startNow) {
                if (lookOnly && againNotes_++ < 3)
                    log().info(L"Bot: {}: the last round left work (it arrived while the round was being confirmed); starting the next round", toUtf16(bot_));
            } else if (lookOnly && !lateNoted_) {
                lateNoted_ = true;
                log().info(L"Bot: {}: found work that the inventory change did not show yet (the screen caught up later)", toUtf16(bot_));
            }
            if (useBlock_ && distanceTo(session.position(), request_.block) > kServerReach) {
                screen.reset();
                release(L"the bot moved away from the container");
                closesAtOpen_ = session.containerCloses();
                enter(Phase::Reopening);
                reopenSince_ = now;
                return false;
            }
            beginRound();
            enter(Phase::Settling);
            phaseAt_ = 0;
        }
        if (phase_ == Phase::Settling) {
            if (request_.kind == Kind::Craft) {
                const int grid = ItemScroller::instance().craftingGridSize();
                if (grid == 0) return failScreen("the screen for " + where() + " is not a crafting grid");
                if (!ItemScroller::recipeFitsGrid(craft_->recipe, grid))
                    return failScreen(std::format("recipe {} does not fit the {}-slot grid", request_.recipe, grid));
            }
            if (!inRound_) {
                if (!hasWork()) {
                    noteWaiting(session, now);
                    inRound_ = false;
                    idleSerial_ = session.inventory().serial;
                    idleTriedAt_ = now;
                    enter(Phase::Idle);
                    return false;
                }
                beginRound();
            }
            if (request_.kind == Kind::Loader) {
                slots_.clear();
                for (const auto* coll : {&kHotbar, &kInventory})
                    for (int i = 0, n = cui::collectionSize(*coll); i < n; ++i) slots_.emplace_back(coll->c_str(), i);
                if (slots_.empty()) return failScreen("the screen for " + where() + " has no inventory slots");
            }
            enter(Phase::Working);
        }
        if (phase_ == Phase::Working) {
            if (!slowNoted_ && now - roundStartedAt_ >= kSlowRoundMs) {
                slowNoted_ = true;
                log().info(L"Bot: {}: this round has run for {} s (moves still unanswered: {}; requests answered: {})", toUtf16(bot_),
                           (now - roundStartedAt_) / 1000, pendingStacks() ? L"yes" : L"no", session.stackRequestsAnswered() ? L"yes" : L"no");
            }
            if (workStep(error)) {
                if (!error.empty()) return failScreen(error);
                enter(Phase::Confirming);
            }
            return false;
        }
        const bool answered = now > phaseAt_ && session.stackRequestsAnswered();
        const bool quiet = answered || (phaseWaited(session, kSettleMs) && session.tick() - session.lastStackResponseTick() >= 4);
        if ((pendingStacks() || !quiet) && !phaseWaited(session, kConfirmMs)) return false;
        if (pendingStacks()) return failScreen("the server did not confirm the moves");
        if (request_.kind == Kind::Loader) {
            const int after = playerCount(request_.item);
            const int moved = before_ - after;
            const int left = movableCount(request_.item, request_.leaveOne);
            const std::string what = request_.item.empty() ? "item(s)" : request_.item;
            const std::string kept = request_.leaveOne ? ", leaving 1 in each slot" : "";
            if (moved <= 0) endRound(session, "put nothing into " + where() + " (it may be full)", true);
            else endRound(session, std::format("put {} {} into {}{}{}", moved, what, where(), kept,
                                               left > 0 ? std::format(" ({} left: no room)", left) : std::string()), false);
            return false;
        }
        int sets = -1;
        std::map<std::string, int> perSet;
        for (const auto& ing : craft_->recipe.items) if (!ing.empty()) ++perSet[ing.name];
        for (const auto& [name, need] : perSet) {
            const int left = playerCount(name) + countIn(kGrid, name) + countIn(kCursor, name);
            const int used = craft_->before[name] - left;
            sets = sets < 0 ? used / need : std::min(sets, used / need);
        }
        sets = std::max(sets, 0);
        const int made = sets * std::max(craft_->recipe.resultCount, 1);
        if (made <= 0) endRound(session, "crafted nothing (the materials do not match recipe " + std::to_string(request_.recipe) + ")", true);
        else endRound(session, std::format("crafted and dropped {} {}{}{}", made, craft_->recipe.result.name,
                                           request_.leaveOne ? " (leaving 1 in each slot)" : "",
                                           craft_->timedOut ? " (stopped after 5 minutes; going on)" : ""), false);
        return false;
    }
    case Phase::Done: return true;
    }
    return false;
}

bool ItemJob::workStep(std::string& error)
{
    return request_.kind == Kind::Loader ? loaderStep() : craftStep(error);
}

bool ItemJob::loaderStep()
{
    int clicks = 0;
    while (!slots_.empty() && clicks < kClicksPerFrame) {
        const auto [coll, index] = slots_.back();
        slots_.pop_back();
        const std::string name(coll);
        const void* const stack = cui::stackAt(name, index);
        if (!matches(stack, request_.item)) continue;
        if (request_.leaveOne) {
            if (cui::countOf(stack) <= 1) continue;
            clicks += ItemScroller::instance().botMoveAllButOne(name, index);
            continue;
        }
        cui::click(name, index, cui::Click::Shift);
        ++clicks;
    }
    return slots_.empty();
}

bool ItemJob::craftStep(std::string& error)
{
    auto& scroller = ItemScroller::instance();
    if (!craft_->putBack) {
        craft_->status = scroller.botCraftStep(craft_->recipe, craft_->state);
        if (craft_->status == ItemScroller::BotCraftStatus::Failed) {
            error = "mass crafting stopped (the server did not confirm, or the crafting hooks are unavailable; see Tsukuyomi.log)";
            return true;
        }
        if (craft_->status == ItemScroller::BotCraftStatus::Working) {
            if (now_ - roundStartedAt_ <= kCraftLimitMs) return false;
            craft_->timedOut = true;
        }
        craft_->putBack = true;
    }
    return scroller.botCraftPutBack(craft_->recipe, craft_->state);
}

std::map<std::string, int> ItemJob::countsNow() const
{
    std::map<std::string, int> counts;
    if (request_.kind == Kind::Loader) {
        counts[request_.item] = playerCount(request_.item);
        return counts;
    }
    for (const auto& ing : craft_->recipe.items)
        if (!ing.empty() && !counts.count(ing.name)) counts[ing.name] = playerCount(ing.name) + countIn(kGrid, ing.name) + countIn(kCursor, ing.name);
    return counts;
}

bool ItemJob::waitForResend(BotSession& session, std::uint64_t now, std::string& error)
{
    if (session.syncPending()) {
        if (resendAt_ == 0) { resendAt_ = now; resendAlive_ = session.serverAliveMs(); }
        if (inRound_ && !pendingStacks()) { resendCounts_ = countsNow(); resendCounted_ = true; }
        if (replywait::overdue(replywait::Mark{resendAlive_, resendAt_}, session.serverAliveMs(), now, kResendLimitMs)) {
            resendAt_ = 0;
            error = "the server did not resend the bot's inventory (asked after a rejection or a pickup)";
        }
        return true;
    }
    if (resendAt_ == 0) return false;
    if (inRound_ && now >= resendAt_) roundSyncMs_ += now - resendAt_;
    resendAt_ = 0;
    if (inRound_ && resendCounted_) {
        for (const auto& [name, n] : countsNow()) {
            const auto was = resendCounts_.find(name);
            if (was == resendCounts_.end()) continue;
            if (request_.kind == Kind::Loader) before_ += n - was->second;
            else craft_->before[name] += n - was->second;
        }
    }
    resendCounted_ = false;
    if (inRound_) ++roundSyncs_;
    return false;
}

bool ItemJob::pendingStacks()
{
    for (const auto* coll : {&kInventory, &kHotbar, &kCursor, &kContainer, &kGrid})
        for (int i = 0, n = cui::collectionSize(*coll); i < n; ++i)
            if (cui::netTagOf(cui::stackAt(*coll, i)) > 0) return true;
    return false;
}

}
