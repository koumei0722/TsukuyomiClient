#include <utility>
#include "replay/ReplayWorker.h"
#include "replay/JeTables.h"
#include "replay/BedrockTerrain.h"
#include "replay/JavaLight.h"
#include <chrono>
#include <map>
#include <tuple>
#include <stdexcept>
#include <memory>

namespace tsukuyomi::replay {
ReplayWorker::~ReplayWorker() { post(Stop{true}); wait(); }
void ReplayWorker::prepareSession()
{
    wait();
    issues_ = std::make_shared<RecordingIssues>();
    prepared_ = true;
}
bool ReplayWorker::launch(const std::filesystem::path& dir, const std::filesystem::path& zip, std::optional<Start> start)
{
    if (!finished()) return false;
    wait();
    std::lock_guard lock(mutex_);
    if (!prepared_) issues_ = std::make_shared<RecordingIssues>();
    prepared_ = false;
    events_.clear();
    stopRequested_.reset();
    queuedBytes_ = 0;
    if (start) { events_.emplace_back(std::move(*start)); queuedBytes_ = sizeof(Event); }
    hasResult_ = false; accepting_ = true; finished_.store(false, std::memory_order_release);
    try { thread_ = std::thread(&ReplayWorker::run, this, dir, zip); }
    catch (...) { accepting_ = false; finished_.store(true, std::memory_order_release); return false; }
    return true;
}
namespace {
std::size_t queuedSize(const ReplayWorker::Event& event)
{
    using Worker = ReplayWorker;
    std::size_t bytes = sizeof(event);
    if (const auto* column = std::get_if<Worker::ColumnEvent>(&event)) {
        bytes += column->column.sections.capacity() * sizeof(Section);
        for (const auto& section : column->column.sections)
            bytes += section.blocks.capacity() * sizeof(std::uint16_t) + section.sky.capacity() + section.block.capacity();
    } else if (const auto* blocks = std::get_if<Worker::Blocks>(&event)) {
        bytes += blocks->changes.capacity() * sizeof(BlockChange);
    } else if (const auto* terrain = std::get_if<Worker::Terrain>(&event)) {
        const auto& data = terrain->data;
        if (const auto* level = std::get_if<LevelChunkData>(&data))
            bytes += level->payload.capacity() + level->blobs.capacity() * sizeof(std::uint64_t);
        if (const auto* sub = std::get_if<SubChunkData>(&data)) {
            bytes += sub->entries.capacity() * sizeof(SubChunkEntry);
            for (const auto& entry : sub->entries) bytes += entry.payload.capacity();
        }
        if (const auto* blobs = std::get_if<std::vector<TerrainBlob>>(&data)) {
            bytes += blobs->capacity() * sizeof(TerrainBlob);
            for (const auto& blob : *blobs) bytes += blob.bytes.capacity();
        }
        if (const auto* updates = std::get_if<std::vector<TerrainUpdate>>(&data))
            bytes += updates->capacity() * sizeof(TerrainUpdate);
    }
    return bytes;
}
}

bool ReplayWorker::post(Event event)
{
    std::lock_guard lock(mutex_);
    if (!accepting_) return false;
    if (const auto* stop = std::get_if<Stop>(&event)) {
        stopRequested_ = stop->save;
        accepting_ = false;
    } else {
        const auto size = queuedSize(event);
        constexpr std::size_t limit = 256u * 1024 * 1024;
        if (size > limit - queuedBytes_) {
            stopRequested_ = true;
            accepting_ = false;
            wake_.notify_one();
            issues_->record("recording stopped", "worker queue memory limit");
            return false;
        }
        events_.push_back(std::move(event));
        queuedBytes_ += size;
    }
    wake_.notify_one();
    return true;
}
void ReplayWorker::wait() { if (thread_.joinable()) thread_.join(); }
bool ReplayWorker::accepting() { std::lock_guard lock(mutex_); return accepting_; }
bool ReplayWorker::takeResult(Result& out)
{
    std::lock_guard lock(mutex_);
    if (!hasResult_) return false;
    out = result_; hasResult_ = false; return true;
}
void ReplayWorker::run(std::filesystem::path dir, std::filesystem::path zip)
{
    Result result; result.path = zip;
    std::unique_ptr<FlashbackFile> file;
    try {
        struct Cached { Column column; int index = -1; bool dirty = true; };
        std::map<std::pair<int, int>, Cached> columns;
        std::map<std::tuple<int, int, int>, BlockChange> pending;
        Start start{};
        TerrainStore terrain;
        terrain.setIssues(issues_);
        std::map<std::tuple<int,int,int>,bedrock::BlockActorData> terrainActors;
        std::uint64_t terrainTicks = 0;
        auto nowMs = [] { return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); };
        std::unique_ptr<JavaWorld> world;
        PlayerPosition player, lastPlayer;
        std::optional<std::uint64_t> day;
        std::uint64_t ticks = 0, segmentTicks = 0;
        bool initialized = false, open = false, force = false, started = false;
        auto check = [&](bool ok) { if (!ok) throw std::runtime_error(file->error().empty() ? "could not write recording" : file->error()); };
        auto action = [&](int id, const Bytes& bytes) { check(file->action(id, bytes)); };
        auto writeActions = [&](const std::vector<Action>& actions) { for (const auto& a : actions) action(a.id, a.bytes); };
        auto chunk = [&](Cached& c) {
            if (c.dirty || c.index < 0) {
                if (start.terrainFromPackets) computeLight(c.column, [&](int x,int z) { return terrain.column(x,z); });
                c.index = file->cacheChunk(java::levelChunkWithLight(c.column)); check(c.index >= 0); c.dirty = false;
            }
            ByteWriter w; w.varint(c.index); action(5, w.data);
        };
        auto dirtyNeighbors = [&](int cx, int cz) {
            if (!start.terrainFromPackets) return;
            for (int dx = -1; dx <= 1; ++dx) for (int dz = -1; dz <= 1; ++dz) {
                const auto x = std::int64_t(cx) + dx, z = std::int64_t(cz) + dz;
                if (!std::in_range<int>(x) || !std::in_range<int>(z)) continue;
                const auto it = columns.find({static_cast<int>(x), static_cast<int>(z)});
                if (it != columns.end()) it->second.dirty = true;
            }
        };
        auto columnState = [&](const Column& column, int x, int y, int z) -> int {
            const auto s = (y >> 4) - dimensionInfo(column.dim).minSection;
            if (s < 0 || s >= static_cast<int>(column.sections.size())) return -1;
            const auto& values = column.sections[s].blocks;
            return values.size() == 4096 ? values[((y & 15) << 8) | ((z & 15) << 4) | (x & 15)] : 0;
        };
        auto cacheTerrain = [&](Column c) {
            const auto key=std::pair{c.cx,c.cz}; auto& cached=columns[key];
            std::erase_if(terrainActors, [&](const auto& actor) {
                const auto& pos = actor.second.position;
                if ((pos.x >> 4) != c.cx || (pos.z >> 4) != c.cz) return false;
                const int state = columnState(c, pos.x, pos.y, pos.z);
                return jetables::blockEntityType(state) < 0 || (!cached.column.sections.empty()
                    && columnState(cached.column, pos.x, pos.y, pos.z) != state);
            });
            cached={std::move(c),-1,true};
            dirtyNeighbors(key.first, key.second);
            std::erase_if(pending,[&](const auto& p) {return (p.second.x>>4)==key.first && (p.second.z>>4)==key.second;});
            if(initialized) {
                chunk(cached);
                for(const auto& [pos,actor]:terrainActors) { (void)pos;
                    if((actor.position.x>>4)==key.first && (actor.position.z>>4)==key.second) {std::vector<Action> actions;world->apply({false,actor},actions);writeActions(actions);}
                }
            }
        };
        auto snapshot = [&] {
            check(file->beginSegment()); open = true; segmentTicks = 0;
            const auto config = jetables::configPackets();
            for (std::size_t at = 0; at < config.size();) {
                std::uint32_t len = 0; unsigned shift = 0;
                for (;;) {
                    if (at == config.size() || shift >= 35) throw std::runtime_error("invalid configuration table");
                    const auto b = config[at++]; len |= (b & 127u) << shift;
                    if (!(b & 128)) break;
                    shift += 7;
                }
                if (len > config.size() - at) throw std::runtime_error("invalid configuration length");
                check(file->action(2, config.subspan(at, len))); at += len;
            }
            start.gamemode = world->localGameMode();
            if (start.gamemode < 0) throw std::runtime_error("local game mode is unknown; snapshot refused");
            java::Login login; login.dim = start.dim; login.gamemode = start.gamemode;
            action(1, java::login(login)); action(1, java::playerInfoAdd(start.uuid, start.localName, start.gamemode));
            if (day) action(1, java::setTime(ticks, *day));
            action(1, java::gameEventWaitChunks());
            action(3, java::createLocalPlayer(start.uuid, start.localName, start.gamemode, player)); lastPlayer = player;
            for (auto& [key, c] : columns) { (void)key; chunk(c); }
            std::vector<Action> actions; world->snapshot(actions); writeActions(actions);
            for(const auto& [pos,actor]:terrainActors) { (void)pos; actions.clear(); world->apply({false,actor},actions);writeActions(actions); }
            check(file->endSnapshot()); check(file->action(0));
            {
                std::vector<Action> after;
                after.push_back({4, java::moveEntities(dimensionInfo(start.dim).key, 1, player.x, player.y, player.z, player.yaw, player.pitch, player.yaw, player.onGround)});
                world->localInventory(after); writeActions(after);
            }
            world->advanceEffects(); ++ticks; ++segmentTicks;
        };
        auto flush = [&] {
            std::map<std::tuple<int, int, int>, std::vector<BlockChange>> groups;
            for (const auto& [key, b] : pending) { (void)key; groups[{b.x >> 4, b.y >> 4, b.z >> 4}].push_back(b); }
            for (const auto& [key, changes] : groups) {
                const auto [sx, sy, sz] = key;
                if (changes.size() == 1) { const auto& b = changes[0]; action(1, java::blockUpdate(b.x, b.y, b.z, b.state)); }
                else action(1, java::sectionBlocksUpdate(sx, sy, sz, changes));
            }
            pending.clear();
        };
        auto applyChanges = [&](std::span<const BlockChange> changes) {
            for (const auto& b : changes) {
                dirtyNeighbors(b.x >> 4, b.z >> 4);
                const auto it = columns.find({b.x >> 4, b.z >> 4});
                if (it == columns.end()) continue;
                const int s = (b.y >> 4) - dimensionInfo(start.dim).minSection;
                auto& c = it->second;
                if (s < 0 || s >= static_cast<int>(c.column.sections.size())) continue;
                auto& values = c.column.sections[s].blocks;
                if (values.empty()) values.resize(4096);
                auto& state = values[((b.y & 15) << 8) | ((b.z & 15) << 4) | (b.x & 15)];
                if (state != b.state) terrainActors.erase({b.x, b.y, b.z});
                state = b.state;
                c.dirty = true;
                if (initialized) pending[{b.x, b.y, b.z}] = b;
            }
        };
        bool done = false;
        while (!done) {
            Event event;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return !events_.empty() || stopRequested_.has_value(); });
                if (events_.empty()) event = Stop{*stopRequested_};
                else {
                    queuedBytes_ -= queuedSize(events_.front());
                    event = std::move(events_.front());
                    events_.pop_front();
                }
            }
            if (auto* e = std::get_if<Start>(&event)) {
                start = *e; terrain.reset(e->dim); started = true; player = e->playerPos; day = e->time;
                file = std::make_unique<FlashbackFile>(dir, e->uuid, "Bedrock " + zip.stem().string());
                if (start.localName.empty()) throw std::runtime_error("local player name is unreadable; recording refused");
                if (start.gamemode < 0 || start.gamemode > 3) throw std::runtime_error("local game mode is unreadable; recording refused");
                start.localName = java::profileName(start.localName);
                std::uint64_t seed = 0; for (auto b : start.uuid) seed = seed * 31 + b;
                world = std::make_unique<JavaWorld>(JavaWorld::Options{start.dim, start.uuid, start.localName, start.lang, seed});
                world->setIssues(issues_);
                world->setLocalIds(start.localRuntime, start.localUnique);
                world->setBlockLookup([&](int x, int y, int z) -> int {
                    const auto it = columns.find({x >> 4, z >> 4}); if (it == columns.end()) return -1;
                    return columnState(it->second.column, x, y, z);
                });
                std::vector<Action> ignored; world->apply({false, bedrock::SetPlayerGameType{start.gamemode == 3 ? 6 : start.gamemode}}, ignored);
                for (const auto& packet : start.world) { ignored.clear(); world->apply(packet, ignored); }
            } else if (!started) {
                if (std::holds_alternative<Stop>(event)) done = true;
            } else if (auto* parsed = std::get_if<Terrain>(&event); parsed && start.terrainFromPackets) {
                auto& data = parsed->data;
                if (const auto* level = std::get_if<LevelChunkData>(&data)) {
                    if (!terrain.applyLevelChunk(*level, nowMs())) issues_->record("unreadable terrain packet", "LevelChunk");
                }
                else if (const auto* sub = std::get_if<SubChunkData>(&data)) {
                    if (!terrain.applySubChunk(*sub)) issues_->record("unreadable terrain packet", "SubChunk");
                }
                else if (const auto* blobs = std::get_if<std::vector<TerrainBlob>>(&data)) terrain.applyBlobs(*blobs);
                else if (std::holds_alternative<ForgetBlobs>(data)) terrain.forgetBlobs();
                else if (const auto* update = std::get_if<TerrainUpdate>(&data)) terrain.applyUpdateBlock(*update);
                else if (const auto* updates = std::get_if<std::vector<TerrainUpdate>>(&data)) {
                    for (const auto& u : *updates) terrain.applyUpdateBlock(u);
                } else if (const auto* publisher = std::get_if<PublisherData>(&data)) {
                        const int x = publisher->x >> 4, z = publisher->z >> 4, radius = static_cast<int>((publisher->radius + 15) / 16) + 2;
                        terrain.forgetOutside(x,z,radius);
                        auto outside = [&](int cx,int cz) { const auto dx=std::int64_t(cx)-x, dz=std::int64_t(cz)-z; return dx*dx+dz*dz>std::int64_t(radius)*radius; };
                        for (auto it = columns.begin(); it != columns.end();) {
                            if (outside(it->first.first,it->first.second)) {
                                dirtyNeighbors(it->first.first, it->first.second);
                                it = columns.erase(it);
                            } else ++it;
                        }
                        std::erase_if(pending,[&](const auto& p) { return outside(p.second.x>>4,p.second.z>>4); });
                        std::erase_if(terrainActors,[&](const auto& p) {return outside(p.second.position.x>>4,p.second.position.z>>4);});
                }
                for (auto& c : terrain.takeColumns(nowMs())) cacheTerrain(std::move(c));
                applyChanges(terrain.takeChanges());
                for (auto& actor : terrain.takeActors()) { terrainActors[{actor.position.x,actor.position.y,actor.position.z}]=actor; std::vector<Action> actions; world->apply({false,std::move(actor)},actions); if(initialized) writeActions(actions); }
            } else if (auto* packets = std::get_if<BedrockPackets>(&event)) {
                std::vector<Action> actions;
                for (const auto& packet : packets->packets) {
                    if(const auto* actor=std::get_if<bedrock::BlockActorData>(&packet.packet))terrainActors[{actor->position.x,actor->position.y,actor->position.z}]=*actor;
                    actions.clear(); world->apply(packet, actions); if (initialized) writeActions(actions);
                }
            } else if (auto* slots = std::get_if<LocalSlots>(&event)) {
                std::vector<Action> actions; world->applyLocalSlots(slots->slots, slots->selected, actions); if (initialized) writeActions(actions);
            } else if (auto* columnEvent = std::get_if<ColumnEvent>(&event)) {
                auto& c = columnEvent->column;
                if (c.dim == start.dim) {
                    cacheTerrain(std::move(c));
                }
            } else if (auto* forget = std::get_if<Forget>(&event)) {
                dirtyNeighbors(forget->cx, forget->cz);
                columns.erase({forget->cx, forget->cz});
                std::erase_if(terrainActors, [&](const auto& actor) {
                    return (actor.second.position.x >> 4) == forget->cx && (actor.second.position.z >> 4) == forget->cz;
                });
                std::erase_if(pending, [&](const auto& p) { return (p.second.x >> 4) == forget->cx && (p.second.z >> 4) == forget->cz; });
            } else if (auto* blocks = std::get_if<Blocks>(&event)) {
                applyChanges(blocks->changes);
            } else if (auto* p = std::get_if<Player>(&event)) player = p->pos;
            else if (auto* time = std::get_if<Time>(&event)) day = time->dayTicks;
            else if (std::holds_alternative<InitialDone>(event)) {
                if (!initialized) { initialized = true; snapshot(); }
            } else if (auto* dimension = std::get_if<DimensionEvent>(&event)) {
                if (open) { flush(); check(file->endSegment(ticks, force)); open = false; }
                start.dim = dimension->dim; terrain.reset(start.dim); terrainActors.clear(); columns.clear(); pending.clear(); initialized = false; force = true;
                world->setDimension(start.dim);
            } else if (std::holds_alternative<Tick>(event) && initialized) {
                flush();
                std::vector<Action> actions; world->endTick(player, !(player == lastPlayer), actions); writeActions(actions); lastPlayer = player;
                if (day && (ticks + 1) % 20 == 0) action(1, java::setTime(ticks + 1, *day));
                check(file->action(0)); world->advanceEffects(); ++ticks; ++segmentTicks;
                if (segmentTicks >= 6000) { check(file->endSegment(ticks, force)); force = false; snapshot(); }
            }
            if (start.terrainFromPackets && std::holds_alternative<Tick>(event) && ++terrainTicks % 100 == 0) {
                for (auto& c : terrain.takeColumns(nowMs(),true)) cacheTerrain(std::move(c));
            }
            result.unknownBlocks=terrain.unknownBlocks();
            const auto* stop = std::get_if<Stop>(&event);
            result.sizeLimit = file && file->bytesWritten() >= 7ull * 512 * 1024 * 1024;
            if (stop || result.sizeLimit) {
                { std::lock_guard lock(mutex_); accepting_ = false; events_.clear(); }
                if ((!stop || stop->save) && file) {
                    if(start.terrainFromPackets) for(auto& c:terrain.takeColumns(UINT64_MAX,true)) cacheTerrain(std::move(c));

                    if (!open) { initialized = true; snapshot(); }
                    flush(); check(file->endSegment(ticks, force)); open = false;
                    check(file->finish(zip)); result.saved = true;
                    std::error_code ec; result.bytes = std::filesystem::file_size(zip, ec);
                    if (ec) result.bytes = file->bytesWritten();
                } else if (file) file->abandon();
                result.ticks = ticks; done = true;
            }
        }
    } catch (const std::exception& e) { result.error = e.what(); }
      catch (...) { result.error = "unexpected recording failure"; }
    if (!result.error.empty()) issues_->record("recording stopped", result.error);
    issues_->finish();
    { std::lock_guard lock(mutex_); accepting_ = false; events_.clear(); result_ = std::move(result); hasResult_ = true; }
    finished_.store(true, std::memory_order_release);
}
}
