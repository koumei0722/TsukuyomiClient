#include "BotManager.h"
#include "GameCodec.h"
#include "GamePath.h"
#include "GameTerrain.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/GameData.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace tsukuyomi::bot {
namespace {
std::uint64_t steadyMs()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
constexpr std::int32_t kNearChunks = 4, kFedChunkRadius = 4;
constexpr std::uint64_t kFedWaitMs = 60000;
constexpr std::int32_t kSubChunksDown = 4, kSubChunksUp = 3;
constexpr std::uint64_t kAskAgainMs = 3000, kTerrainIdleMs = 10000;
constexpr std::uint64_t kLiquidCheckMs = 100;
constexpr std::uint64_t kItemTurnMs = 15000, kItemTurnCheckMs = 250;
constexpr std::int32_t kSharedSubChunks = 1;
}

void BotManager::servePaths()
{
    const auto now = steadyMs();
    const auto view = GameData::instance().playerView();
    const auto chunkOf = [](float value) { return static_cast<std::int32_t>(std::floor(value / 16.0f)); };
    {
        std::optional<protocol::Vec3> leader;
        if (float x = 0, y = 0, z = 0; GameData::instance().playerFeet(x, y, z)) leader = protocol::Vec3{x, y, z};
        const auto leaderDimension = leader ? gamepath::playerDimension() : std::nullopt;
        const auto give = [&](Slot& slot) { if (online(slot) && slot.session.following()) slot.session.setLeader(leader, leaderDimension); };
        for (auto& slot : slots_) give(slot);
        for (auto& extra : extras_) for (auto& slot : extra->slots) give(slot);
    }
    const auto slotOf = [&](const void* session) -> Slot* {
        for (auto& s : slots_) if (&s.session == session) return &s;
        for (auto& extra : extras_) for (auto& s : extra->slots) if (&s.session == session) return &s;
        return nullptr;
    };
    if (gameterrain::active()) {
        const auto* owner = slotOf(gameterrain::owner());
        if (terrainReleasePending_ || !owner || !online(*owner)) {
            gameterrain::end(true);
            net::setTerrainRoute(-1, false);
        }
    }
    terrainReleasePending_ = false;
    if (gameterrain::active()) {
        for (const auto& whole : net::takeTerrainPackets()) {
            const auto body=protocol::bytes(whole);const auto h=protocol::readHeader(body);
            if(h && h->id==0xae && h->recipient<net::kSubCount)if(auto& c=slots_[h->recipient].capture)c->onPacket(h->id,body.subspan(h->bodyOffset));
            gameterrain::handPacket(body);
        }
        for (const auto& whole : std::exchange(terrainExtra_, {})) gameterrain::handPacket(protocol::bytes(whole));
        gameterrain::pump();
        if (gameterrain::active() && now - terrainUsedAt_ > kTerrainIdleMs) gameterrain::end(true);
        if (!gameterrain::active()) net::setTerrainRoute(-1, false);
    } else terrainExtra_.clear();
    if (!gameterrain::active()) { terrainHanded_.clear(); terrainHandedOwner_ = nullptr; terrainHandedDimension_ = -1; }
    const auto hand = [&](Slot&, const auto& chunksNear, std::int32_t cx, std::int32_t cz, std::int32_t dimension) {
        auto* const codec = gamecodec::instance();
        auto cached = net::gameCachedBlobs();
        const auto mx = chunkOf(view.x), mz = chunkOf(view.z);
        if (const auto mine = gamepath::playerDimension())
            for (const auto& own : net::keeperChunksOf(0, mx, mz, *mine, 1))
                if (const auto blobs = codec ? codec->readLevelChunkBlobs(protocol::bytes(own)) : std::nullopt; blobs && blobs->size() == 1)
                    cached.push_back(blobs->front());
        const auto radius = net::gameRadius();
        const auto mainDimension = gamepath::playerDimension();
        if (radius <= 0 || !mainDimension) {
            notice::failOnce("BotManager.terrainView", L"Bot: main terrain radius or dimension is unknown; proxy feed skipped", "Bot terrain feed skipped: main view is unknown");
            return;
        }
        const auto mainSees = [&](std::int32_t x, std::int32_t z) {
            if (*mainDimension != dimension) return false;
            const auto dx = std::int64_t{x} - mx, dz = std::int64_t{z} - mz, inner = std::int64_t{radius} - 1;
            return dx * dx + dz * dz <= inner * inner;
        };
        for (const auto& chunk : chunksNear(cx, cz, dimension, kFedChunkRadius)) {
            protocol::Reader r(protocol::bytes(chunk));
            const auto x = r.varInt32(), z = r.varInt32();
            if (!x || !z) continue;
            if (gameterrain::hasChunk(*x, *z)) {
                if (mainSees(*x, *z) || terrainHanded_.contains({*x, *z})) continue;
            }
            const auto blobs = codec ? codec->readLevelChunkBlobs(protocol::bytes(chunk)) : std::nullopt;
            const bool unknown = blobs && blobs->size() == 1 && std::find(cached.begin(), cached.end(), blobs->front()) == cached.end();
            bool ok = false;
            const auto blob = unknown && !cached.empty() ? std::optional<std::uint64_t>(cached.front()) : std::nullopt;
            const auto packet = gamecodec::levelChunkToProxy(protocol::bytes(chunk), blob);
            if (const auto head = packet.empty() ? std::nullopt : protocol::readHeader(protocol::bytes(packet))) {
                ok = gameterrain::handLevelChunk(protocol::bytes(packet).subspan(head->bodyOffset));
            } else {
                gameterrain::end(true); net::setTerrainRoute(-1, false);
                notice::failOnce("BotManager.proxyChunk", L"Bot: proxy chunk conversion failed; terrain proxy stopped", "Bot terrain proxy stopped: chunk conversion failed");
                return;
            }
            if (ok) terrainHanded_.insert({*x, *z});
        }
    };
    const auto holdForItems = [&](Slot& slot, const auto& chunksNear, int routeSub, std::int32_t dimension) {
        const auto eye = slot.session.position();
        const protocol::Vec3 feet{eye.x, eye.y - 1.62f, eye.z};
        const auto cx = chunkOf(feet.x), cz = chunkOf(feet.z);
        const std::wstring name(slot.name.begin(), slot.name.end());
        const bool fresh = gameterrain::owner() != &slot.session || gameterrain::dimension() != dimension;
        terrainUsedAt_ = now;
        if (fresh || slot.itemFedChunk != std::pair{cx, cz}) {
            std::string error;
            if (!gameterrain::begin(&slot.session, dimension, feet, error)) {
                net::setTerrainRoute(-1, false);
                if (slot.itemTerrainError != error) {
                    slot.itemTerrainError = error;
                    log().info(L"Bot: {}: cannot hold the terrain around the bot for loader/craft: {}", name, std::wstring(error.begin(), error.end()));
                }
                return;
            }
            slot.itemTerrainError.clear();
            if (gameterrain::owner() != terrainHandedOwner_ || gameterrain::dimension() != terrainHandedDimension_) {
                terrainHanded_.clear(); terrainHandedOwner_ = gameterrain::owner(); terrainHandedDimension_ = gameterrain::dimension();
            }
            net::setTerrainRoute(routeSub, routeSub > 0);
            hand(slot, chunksNear, cx, cz, dimension);
            if (fresh) {
                slot.itemTerrainWasReady = false; slot.askedAt = 0;
                itemTerrainSince_ = now;
                log().info(L"Bot: {}: holding the terrain around the bot (dimension {}) for loader/craft", name, dimension);
            }
            slot.itemFedChunk = {cx, cz}; slot.itemFedAt = now;
        }
        slot.itemTerrainHeld = true;
        slot.itemTerrainShared = false; slot.itemWantsAt = 0;
        const auto cy = static_cast<std::int32_t>(std::floor(feet.y / 16.0f));
        const auto around = gameterrain::status(cx, cz, 1, cy - kSubChunksDown, cy + kSubChunksUp);
        const bool finished = around && around->chunks == 9 && around->finished == around->chunks;
        if (!finished && now - slot.itemFedAt >= kAskAgainMs) { hand(slot, chunksNear, cx, cz, dimension); slot.itemFedAt = now; }
        if (finished && around->waiting > 0 && (!slot.askedAt || now - slot.askedAt >= kAskAgainMs)) {
            gameplayer::CurrentScope scope(slot.gamePlayer.get() && gameplayer::authInputAvailable() ? &slot.gamePlayer : nullptr);
            slot.session.requestSubChunks(dimension, kFedChunkRadius, kSubChunksDown, kSubChunksUp);
            slot.askedAt = now;
        }
        slot.itemTerrainReady = finished && around->waiting == 0 && around->loading == 0;
        if (slot.itemTerrainReady && !slot.itemTerrainWasReady)
            log().info(L"Bot: {}: the terrain around the bot is loaded ({} chunks, {} sub-chunks)", name, around->chunks, around->loaded);
        slot.itemTerrainWasReady = slot.itemTerrainReady;
    };
    const auto shareTerrain = [&](Slot& slot, std::int32_t dimension) {
        const auto eye = slot.session.position();
        const std::int32_t cx = chunkOf(eye.x), cz = chunkOf(eye.z), cy = static_cast<std::int32_t>(std::floor((eye.y - 1.62f) / 16.0f));
        const auto around = gameterrain::dimension() == dimension
            ? gameterrain::status(cx, cz, 1, cy - kSharedSubChunks, cy + kSharedSubChunks) : std::nullopt;
        const bool covered = around && around->chunks == 9 && around->finished == 9 && around->waiting == 0 && around->loading == 0
            && around->unknown == 0 && around->loaded > 0;
        const std::wstring name(slot.name.begin(), slot.name.end());
        if (!covered) {
            if (slot.itemTerrainShared) log().info(L"Bot: {}: left the shared terrain (the blocks around the bot are not in it)", name);
            slot.itemTerrainShared = false;
            return false;
        }
        if (!slot.itemTerrainShared) log().info(L"Bot: {}: using the terrain another bot holds (dimension {}) for loader/craft", name, dimension);
        slot.itemTerrainShared = slot.itemTerrainHeld = slot.itemTerrainReady = true;
        slot.itemWantsAt = 0;
        terrainUsedAt_ = now;
        return true;
    };
    const auto waitForTurn = [&](Slot& slot, const auto& chunksNear, int routeSub, std::int32_t dimension) {
        if (now - slot.itemTurnCheckedAt < kItemTurnCheckMs) return;
        slot.itemTurnCheckedAt = now;
        const ItemTask* const task = findItemTask(slot.name);
        slot.itemHasWork = task && itemTaskHasWork(slot, *task);
        const std::wstring name(slot.name.begin(), slot.name.end());
        if (!slot.itemHasWork) { slot.itemWantsAt = 0; return; }
        if (!slot.itemWantsAt) {
            slot.itemWantsAt = now;
            log().info(L"Bot: {}: waiting for the terrain another bot holds (one area at a time for bots in another dimension)", name);
        }
        Slot* first = nullptr;
        const auto earlier = [&](Slot& s) { if (s.itemWantsAt && online(s) && (!first || s.itemWantsAt < first->itemWantsAt)) first = &s; };
        for (auto& s : slots_) earlier(s);
        for (auto& extra : extras_) for (auto& s : extra->slots) earlier(s);
        if (first != &slot) return;
        Slot* const owner = slotOf(gameterrain::owner());
        if (gameterrain::active() && (!owner || !online(*owner) || owner->session.pathRequest() || !findItemTask(owner->name))) return;
        if (owner) {
            const ItemTask* const ownerTask = findItemTask(owner->name);
            const bool ownerBusy = ownerTask && itemTaskHasWork(*owner, *ownerTask) && now - itemTerrainSince_ < kItemTurnMs;
            if (ItemJob* const job = findItemJob(owner->name)) {
                if (job->idle() && !ownerBusy) {
                    log().info(L"Bot: {}: handing the terrain over to {} (its turn)", std::wstring(owner->name.begin(), owner->name.end()), name);
                    job->requestStop();
                }
                return;
            }
            if (ownerBusy) return;
        }
        holdForItems(slot, chunksNear, routeSub, dimension);
    };
    const auto serve = [&](Slot& slot, const auto& chunksNear, int routeSub) {
        slot.itemTerrainHeld = slot.itemTerrainReady = false;
        if (!online(slot)) return;
        const auto mine = gamepath::playerDimension();
        const auto botDimension = slot.session.dimension();
        if (!botDimension && slot.session.state() != State::Spawned) return;
        if (!botDimension || !mine) {
            slot.session.setInLiquid(std::nullopt);
            if (const auto request = slot.session.pathRequest())
                slot.session.pathFailed(request->serial, "cannot tell which dimension the bot or main player is in");
            notice::failOnce("BotManager.pathDimension", L"Bot: dimension is unknown; path and surroundings refused", "Bot path refused: dimension is unknown");
            return;
        }
        const bool otherDimension = *botDimension != *mine;
        const auto isDistant = [&](protocol::Vec3 feet) {
            return GameData::instance().hasPlayerView()
                && (std::max)(std::abs(chunkOf(feet.x) - chunkOf(view.x)), std::abs(chunkOf(feet.z) - chunkOf(view.z))) > kNearChunks;
        };
        if (slot.session.wantsSurroundings() && now - slot.liquidCheckedAt >= kLiquidCheckMs) {
            slot.liquidCheckedAt = now;
            const auto position = slot.session.position();
            const protocol::Vec3 feet{position.x, position.y - 1.62f, position.z};
            std::optional<bool> liquid;
            if (!otherDimension && !isDistant(feet)) liquid = gamepath::inLiquid(feet);
            else if (gameterrain::owner() == &slot.session)
                if (const auto world = gameterrain::world()) liquid = gamepath::inLiquidIn(world->level, world->dimension, world->source, feet);
            slot.session.setInLiquid(liquid);
        }
        if (otherDimension && routeSub != 0 && findItemTask(slot.name)) {
            if (!gameterrain::active() || gameterrain::owner() == &slot.session) holdForItems(slot, chunksNear, routeSub, *botDimension);
            else if (!shareTerrain(slot, *botDimension)) waitForTurn(slot, chunksNear, routeSub, *botDimension);
        } else {
            slot.itemTerrainShared = false; slot.itemWantsAt = 0;
        }
        const auto request = slot.session.pathRequest();
        if (!request) return;
        const auto cx = chunkOf(request->feet.x), cz = chunkOf(request->feet.z);
        const bool distant = isDistant(request->feet);
        if (!otherDimension && !distant) {
            std::string error;
            if (auto found = gamepath::find(request->feet, request->target, request->radius, request->inLiquid, error))
                slot.session.pathFound(request->serial, std::move(found->nodes), found->complete);
            else slot.session.pathFailed(request->serial, error);
            return;
        }
        const std::int32_t dimension = *botDimension;
        if (dimension < 0) { notice::failOnce("BotManager.pathDimension", L"Bot: dimension is unknown; path refused", "Bot path refused: dimension is unknown"); slot.session.pathFailed(request->serial, "cannot tell which dimension the bot is in"); return; }
        if (routeSub == 0) {
            slot.session.pathFailed(request->serial, "path for this account works only near you in your dimension (straight works anywhere)");
            return;
        }
        const auto* owner = slotOf(gameterrain::owner());
        if (owner != &slot) {
            slot.fedSerial = 0; slot.fedAt = 0; slot.askedAt = 0;
            if (owner && owner->session.pathRequest()) return;
        }
        terrainUsedAt_ = now;
        if (slot.fedSerial != request->serial || gameterrain::dimension() != dimension) {
            if (gameterrain::active() && owner != &slot) {
                net::setTerrainRoute(-1, false);
                terrainExtra_.clear();
            }
            slot.fedSerial = request->serial; slot.fedAt = 0; slot.askedAt = 0;
            std::string error;
            if (!gameterrain::begin(&slot.session, dimension, request->feet, error)) {
                net::setTerrainRoute(-1, false);
                slot.session.pathFailed(request->serial, error);
                return;
            }
            if (gameterrain::owner() != terrainHandedOwner_ || gameterrain::dimension() != terrainHandedDimension_) {
                terrainHanded_.clear(); terrainHandedOwner_ = gameterrain::owner(); terrainHandedDimension_ = gameterrain::dimension();
            }
            net::setTerrainRoute(routeSub, routeSub > 0);
            hand(slot, chunksNear, cx, cz, dimension);
            slot.fedAt = now;
        }
        if (slot.fedAt) {
            const auto cy = static_cast<std::int32_t>(std::floor(request->feet.y / 16.0f));
            const auto feet = gameterrain::status(cx, cz, 1, cy - kSubChunksDown, cy + kSubChunksUp);
            const bool finished = feet && feet->chunks == 9 && feet->finished == feet->chunks;
            const bool ready = finished && feet->waiting == 0 && feet->loading == 0;
            if (finished && !ready && feet->waiting > 0 && (!slot.askedAt || now - slot.askedAt >= kAskAgainMs)) {
                gameplayer::CurrentScope scope(slot.gamePlayer.get() && gameplayer::authInputAvailable() ? &slot.gamePlayer : nullptr);
                slot.session.requestSubChunks(dimension, kFedChunkRadius, kSubChunksDown, kSubChunksUp);
                slot.askedAt = now;
            }
            if (!ready && now - slot.fedAt < kFedWaitMs) return;
            slot.fedAt = 0;
        }
        const auto world = gameterrain::owner() == &slot.session ? gameterrain::world() : std::nullopt;
        if (!world) { slot.session.pathFailed(request->serial, "the bot's terrain is not loaded"); return; }
        std::string error;
        if (auto found = gamepath::findIn(world->level, world->dimension, world->source, request->feet, request->target, request->radius,
                request->inLiquid, error))
            slot.session.pathFound(request->serial, std::move(found->nodes), found->complete);
        else slot.session.pathFailed(request->serial, error);
    };
    for (std::uint8_t sub = 0; sub < net::kSubCount; ++sub)
        serve(slots_[sub], [sub](std::int32_t x, std::int32_t z, std::int32_t d, std::int32_t r) { return net::keeperChunksOf(sub, x, z, d, r); }, sub);
    for (auto& extra : extras_)
        for (std::size_t sub = 0; sub < extra->slots.size(); ++sub)
            serve(extra->slots[sub], [&extra, sub](std::int32_t x, std::int32_t z, std::int32_t d, std::int32_t r) {
                return sub == 0 ? extra->keeper.chunksNear(x, z, d, r) : std::vector<std::string>{}; }, -1);
}

ItemJob::BotWorld BotManager::itemWorld(const Slot& slot) const
{
    ItemJob::BotWorld world;
    const auto mine = gamepath::playerDimension();
    const auto theirs = slot.session.dimension();
    world.other = !mine || !theirs || *mine != *theirs;
    if (world.other && slot.itemTerrainHeld && slot.itemTerrainReady && gameterrain::dimension() == *theirs) world.terrain = gameterrain::world();
    return world;
}
bool BotManager::terrainFeedable(const Slot& slot) const
{
    for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub) if (&slots_[sub] == &slot) return true;
    for (const auto& extra : extras_) if (&extra->slots[0] == &slot) return true;
    return false;
}
void BotManager::giveWorld(Slot& slot, bool screen)
{
    const auto mine = gamepath::playerDimension();
    const auto theirs = slot.session.dimension();
    const bool same = mine && theirs && *mine == *theirs;
    void* dimension = nullptr;
    void* control = nullptr;
    if (!same && theirs && slot.itemTerrainHeld && gameterrain::dimension() == *theirs
        && gameterrain::dimensionRef(&dimension, &control) && gameplayer::setWorldTo(slot.gamePlayer, dimension, control))
        return;
    gameplayer::setWorld(slot.gamePlayer, screen || same);
}
}
