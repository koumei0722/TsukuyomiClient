#include "core/Notice.h"
#include "modules/TerrainCache.h"
#include "modules/ModuleManager.h"
#include "bot/BotNet.h"
#include "bot/GameCodec.h"
#include "bot/GameReplayCodec.h"
#include "bot/GamePath.h"
#include "bot/NetherNetLink.h"
#include "bot/Relog.h"
#include "bot/BotProtocol.h"
#include "core/Logger.h"
#include "core/Paths.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/ChunkMemory.h"
#include "game/ChunkResend.h"
#include "game/GameData.h"
#include "game/GameOptions.h"
#include "game/TerrainCacheCodec.h"
#include "game/TerrainCacheStore.h"
#include "memory/Memory.h"
#include "replay/BedrockTerrain.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <format>
#include <iterator>
#include <mutex>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace tsukuyomi {
namespace {
namespace tc = terraincache;
using Key = std::tuple<int, int, int>;
using Clock = std::uint64_t;
constexpr Clock kWaitingMs = 1000;
constexpr Clock kAnswerFreshMs = 5000;
using SubKey = std::tuple<int, int, int, int>;
using Signature = std::vector<std::tuple<void*, void*, std::int32_t>>;
struct BlockInfo { std::uint32_t id; bool air; };
int sectionCount(int dim) { return replay::bedrockSectionCount(static_cast<replay::Dimension>(dim)); }
int minSection(int dim) { return dim == 0 ? -4 : 0; }

class Worker {
public:
    struct Result {
        std::uint64_t token;
        Key key;
        bool dirty = false;
        std::optional<std::string> body;
        std::uint32_t count = 0;
        bool split = false;
        std::vector<bot::gamereplay::SubChunkSection> sections;
    };
    void open(std::filesystem::path root, std::uint64_t token, int dimension, std::uint32_t air) {
        std::lock_guard lock(mutex_);
        if (!thread_.joinable()) { stopping_ = false; thread_ = std::thread([this] { run(); }); }
        token_ = token; dimension_ = dimension;
        openResult_.reset();
        mapJobs_.clear();
        mapResults_.clear();
        Job job; job.kind = Kind::Open; job.root = std::move(root); job.token = token; job.air = air;
        jobs_.push_back(std::move(job)); wake_.notify_one();
    }
    std::optional<bool> takeOpen(std::uint64_t token) {
        std::lock_guard lock(mutex_);
        if (token != token_) return std::nullopt;
        return std::exchange(openResult_, std::nullopt);
    }
    void capture(const Key& key, tc::CapturedColumn column) {
        std::lock_guard lock(mutex_);
        Job job; job.kind = Kind::Capture; job.key = key; job.token = token_; job.column = std::move(column);
        jobs_.push_back(std::move(job)); wake_.notify_one();
    }
    void load(const Key& key, bool split = false) {
        std::lock_guard lock(mutex_);
        Job job; job.kind = split ? Kind::Sections : Kind::Load; job.key = key; job.token = token_;
        if (split) {
            auto boundary = std::find_if(jobs_.rbegin(), jobs_.rend(), [](const Job& pending) { return pending.kind == Kind::Open; });
            jobs_.insert(boundary.base(), std::move(job));
        } else jobs_.push_back(std::move(job));
        wake_.notify_one();
    }
    void tapSubChunk(replay::SubChunkData value) {
        Job job; job.kind = Kind::Tap; job.id = 0xae; job.tapped = std::move(value);
        std::lock_guard lock(mutex_);
        if (!thread_.joinable() || stopping_) return;
        job.token = token_; job.key = {dimension_,0,0};
        jobs_.push_back(std::move(job)); wake_.notify_one();
    }
    void tap(std::uint16_t id, const std::uint8_t* bytes, std::size_t size) {
        Job job; job.kind = Kind::Tap; job.id = id;
        const std::span<const std::uint8_t> body(bytes,size);
        if (id == 0x38) { auto value = bot::gamereplay::readBlockActorData(body); if (!value) return; job.tapped = std::move(*value); }
        else if (id == 0x6e) { auto value = bot::gamereplay::readUpdateBlockSynced(body); if (!value) return; job.tapped = *value; }
        else if (id == 0x15) { auto value = bot::gamereplay::readUpdateBlock(body); if (!value) return; job.tapped = std::vector{*value}; }
        else if (id == 0xac) { auto value = bot::gamereplay::readUpdateSubChunkBlocks(body); if (!value) return; job.tapped = std::move(*value); }
        else return;
        std::lock_guard lock(mutex_);
        if (!thread_.joinable() || stopping_) return;
        job.token = token_; job.key = {dimension_,0,0};
        jobs_.push_back(std::move(job)); wake_.notify_one();
    }
    void mapRead(const Key& key, std::uint64_t world, int maxY, std::shared_ptr<const std::vector<std::uint32_t>> skip) {
        std::lock_guard lock(mutex_);
        Job job; job.kind = Kind::MapRead; job.world = world; job.key = key; job.token = token_; job.maxY = maxY; job.skip = std::move(skip);
        mapJobs_.push_back(std::move(job)); wake_.notify_one();
    }
    std::vector<TerrainCache::MapColumn> takeMap() {
        std::lock_guard lock(mutex_); std::vector<TerrainCache::MapColumn> out; out.swap(mapResults_); return out;
    }
    std::size_t mapPending() { std::lock_guard lock(mutex_); return mapJobs_.size() + mapResults_.size(); }
    void mapList(int dimension) {
        std::lock_guard lock(mutex_);
        Job job; job.kind = Kind::MapList; job.key = Key{dimension,0,0}; job.token = token_;
        listDimension_ = dimension; listToken_ = token_;
        listStatus_ = TerrainCache::MapListStatus::Pending;
        mapJobs_.push_front(std::move(job)); wake_.notify_one();
    }
    TerrainCache::MapListStatus takeList(int dimension, std::vector<std::pair<int, int>>& out) {
        std::lock_guard lock(mutex_);
        if (listDimension_ != dimension || listToken_ != token_) return TerrainCache::MapListStatus::Failed;
        const auto status = listStatus_;
        if (status == TerrainCache::MapListStatus::Ready) {
            out = std::move(list_);
            listStatus_ = TerrainCache::MapListStatus::Failed;
        }
        return status;
    }
    std::size_t pending() { std::lock_guard lock(mutex_); return jobs_.size(); }
    std::deque<Result> take() {
        std::lock_guard lock(mutex_); std::deque<Result> out; out.swap(results_); return out;
    }
    void stop() {
        { std::lock_guard lock(mutex_); stopping_ = true; wake_.notify_one(); }
        if (thread_.joinable()) thread_.join();
        std::lock_guard lock(mutex_); results_.clear(); mapJobs_.clear(); mapResults_.clear();
    }
    ~Worker() { stop(); }
private:
    enum class Kind { Open, Capture, Load, Sections, Tap, MapRead, MapList };
    struct Job {
        Kind kind = Kind::Open;
        std::uint64_t token = 0;
        Key key{};
        std::filesystem::path root;
        tc::CapturedColumn column;
        std::uint16_t id = 0;
        std::uint32_t air = 0;
        std::variant<std::monostate, replay::SubChunkData, bot::gamereplay::BlockActor, replay::bedrock::BlockPos, std::vector<replay::TerrainUpdate>> tapped;
        std::uint64_t world = 0;
        int maxY = 0;
        std::shared_ptr<const std::vector<std::uint32_t>> skip;
    };
    struct ActorChanges {
        std::set<int> replace;
        std::map<tc::BlockPosKey, std::optional<std::string>> edits;
    };
    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread thread_;
    bool stopping_ = false;
    std::uint64_t token_ = 0;
    int dimension_ = 0;
    std::deque<Job> jobs_;
    std::deque<Result> results_;
    std::deque<Job> mapJobs_;
    std::vector<TerrainCache::MapColumn> mapResults_;
    std::vector<std::pair<int, int>> list_;
    TerrainCache::MapListStatus listStatus_ = TerrainCache::MapListStatus::Failed;
    std::optional<bool> openResult_;
    int listDimension_ = 0;
    std::uint64_t listToken_ = 0;
    tc::TerrainStore store_;
    std::map<Key, ActorChanges> actors_;
    std::uint32_t air_ = 0;
    unsigned failures_ = 0;
    void result(Result r) { std::lock_guard lock(mutex_); results_.push_back(std::move(r)); }
    void completeOpen(std::uint64_t token, bool success) {
        std::lock_guard lock(mutex_);
        if (token == token_) openResult_ = success;
    }
    void completeList(const Job& job, std::optional<std::vector<std::pair<int, int>>> found) {
        std::lock_guard lock(mutex_);
        if (job.token != token_ || job.token != listToken_ || std::get<0>(job.key) != listDimension_) return;
        if (found) list_ = std::move(*found);
        listStatus_ = found ? TerrainCache::MapListStatus::Ready : TerrainCache::MapListStatus::Failed;
    }
    void failure() {
        if (failures_++ < 8) do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("TerrainCache.failure139", L"TerrainCache: could not read or write terrain storage", "TerrainCache: could not read or write terrain storage");
            }
        } while (false);
    }
    void applyActors(const Key& key, tc::StoredColumn& column) {
        const auto it = actors_.find(key); if (it == actors_.end()) return;
        for (const int section : it->second.replace)
            std::erase_if(column.actors, [section](const auto& e) { return (e.first.y >> 4) == section; });
        for (const auto& [pos, raw] : it->second.edits) {
            if (raw) column.actors[pos] = *raw; else column.actors.erase(pos);
        }
    }
    void dirty(const Job& job, const Key& key) { result({job.token, key, true, std::nullopt}); }
    void nbtList(std::span<const std::uint8_t> bytes, ActorChanges& changes) {
        while (!bytes.empty()) {
            std::size_t used = 0;
            const auto nbt = replay::bedrock::readNetworkNbt(bytes, used);
            if (!nbt || !used) break;
            const auto* x = nbt->find("x"); const auto* y = nbt->find("y"); const auto* z = nbt->find("z");
            if (x && y && z && x->type == 3 && y->type == 3 && z->type == 3) {
                const tc::BlockPosKey pos{static_cast<int>(x->integer), static_cast<int>(y->integer), static_cast<int>(z->integer)};
                changes.edits[pos] = std::string(reinterpret_cast<const char*>(bytes.data()), used);
            }
            bytes = bytes.subspan(used);
        }
    }
    void tapJob(const Job& job) {
        const int dim = std::get<0>(job.key);
        if (const auto* sub = std::get_if<replay::SubChunkData>(&job.tapped)) {
            if (sub->dim != dim) return;
            for (const auto& entry : sub->entries) if (entry.result == 1) {
                const Key key{dim,sub->x + entry.dx,sub->z + entry.dz};
                const int section = sub->y + entry.dy;
                std::span<const std::uint8_t> payload(entry.payload);
                if (!sub->cache) {
                    std::size_t used = 0;
                    if (!replay::decodeSection(payload,&used)) continue;
                    payload = payload.subspan(used);
                }
                auto& changes = actors_[key]; changes.replace.insert(section);
                std::erase_if(changes.edits,[section](const auto& e) { return (e.first.y >> 4) == section; });
                nbtList(payload,changes); dirty(job,key);
            }
        } else if (const auto* actor = std::get_if<bot::gamereplay::BlockActor>(&job.tapped)) {
            const auto& p = actor->position; const Key key{dim,p.x >> 4,p.z >> 4};
            actors_[key].edits[{p.x,p.y,p.z}] = std::string(actor->nbt.begin(),actor->nbt.end()); dirty(job,key);
        } else if (const auto* pos = std::get_if<replay::bedrock::BlockPos>(&job.tapped)) {
            dirty(job,Key{dim,pos->x >> 4,pos->z >> 4});
        } else if (const auto* updates = std::get_if<std::vector<replay::TerrainUpdate>>(&job.tapped)) {
            for (const auto& u : *updates) {
                const Key key{dim,u.x >> 4,u.z >> 4}; actors_[key].edits[{u.x,u.y,u.z}] = std::nullopt; dirty(job,key);
            }
        }
    }
    void run() {
        std::optional<std::uint64_t> opened;
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex_); wake_.wait(lock, [this] { return stopping_ || !jobs_.empty() || !mapJobs_.empty(); });
                if (jobs_.empty() && (stopping_ || mapJobs_.empty())) break;
                if (!jobs_.empty()) { job = std::move(jobs_.front()); jobs_.pop_front(); }
                else { job = std::move(mapJobs_.front()); mapJobs_.pop_front(); }
            }
            try {
                const auto [dim,x,z] = job.key;
                if (job.kind == Kind::Open) {
                    opened.reset();
                    flushActors();
                    air_ = job.air;
                    const bool success = store_.open(job.root);
                    if (success) opened = job.token;
                    else failure();
                    completeOpen(job.token, success);
                }
                else if (opened != job.token) {
                    if (job.kind == Kind::Load || job.kind == Kind::Sections) {
                        Result missing{job.token, job.key, false, std::nullopt};
                        missing.split = job.kind == Kind::Sections;
                        result(std::move(missing));
                    }
                    if (job.kind == Kind::MapList) completeList(job, std::nullopt);
                    continue;
                }
                else if (job.kind == Kind::Tap) tapJob(job);
                else if (job.kind == Kind::MapList) {
                    completeList(job, store_.list(dim));
                }
                else if (job.kind == Kind::MapRead) {
                    if (const auto column = store_.load(dim,x,z)) {
                        TerrainCache::MapColumn out; out.world = job.world; out.dimension = dim; out.x = x; out.z = z; out.maxY = job.maxY;
                        if (minimap::readSavedColumn(*column, *job.skip, job.maxY, out.cells)) {
                            std::lock_guard lock(mutex_); if (token_ == job.token) mapResults_.push_back(std::move(out));
                        }
                    }
                }
                else if (job.kind == Kind::Capture) {
                    const auto previous = store_.load(dim,x,z);
                    auto column = tc::mergeColumn(previous ? &*previous : nullptr, job.column);
                    applyActors(job.key, column);
                    if (store_.save(dim,x,z,column)) actors_.erase(job.key); else failure();
                } else if (job.kind == Kind::Sections) {
                    auto column = store_.load(dim,x,z);
                    Result out{job.token, job.key, false, std::nullopt}; out.split = true;
                    if (column) {
                        applyActors(job.key, *column);
                        for (std::size_t i = 0; i < column->sections.size(); ++i) {
                            if (column->sections[i].empty()) continue;
                            const int y = column->minSectionY + static_cast<int>(i);
                            bot::gamereplay::SubChunkSection section{y, column->sections[i]};
                            for (const auto& [pos, raw] : column->actors) if ((pos.y >> 4) == y) section.payload += raw;
                            out.sections.push_back(std::move(section));
                        }
                    }
                    result(std::move(out));
                } else {
                    auto column = store_.load(dim,x,z);
                    if (!column) { result({job.token, job.key, false, std::nullopt}); continue; }
                    applyActors(job.key, *column);
                    std::array<std::uint32_t,4096> air; air.fill(air_);
                    const auto isAir = [&](const std::string& s, int y) { return s.empty() || s == tc::encodeSection(y, air, {}); };
                    auto sections = std::move(column->sections);
                    while (sections.size() > 1 && isAir(sections.back(), column->minSectionY + static_cast<int>(sections.size()) - 1)) sections.pop_back();
                    if (sections.empty()) sections.resize(1);
                    for (std::size_t i = 0; i < sections.size(); ++i) if (sections[i].empty()) sections[i] = tc::encodeSection(column->minSectionY + static_cast<int>(i), air, {});
                    std::string rawActors; for (const auto& [p, raw] : column->actors) rawActors += raw;
                    result({job.token, job.key, false, tc::encodeLevelChunkPayload(sections,column->biomes,rawActors), static_cast<std::uint32_t>(sections.size())});
                }
            } catch (const std::exception&) {
                failure();
                if (job.kind == Kind::Open) completeOpen(job.token, false);
                if (job.kind == Kind::MapList) completeList(job, std::nullopt);
                if (job.kind == Kind::Load) result({job.token,job.key,false,std::nullopt});
                if (job.kind == Kind::Sections) { Result out{job.token,job.key,false,std::nullopt}; out.split = true; result(std::move(out)); }
            }
        }
        try { flushActors(); } catch (const std::exception&) { failure(); }
    }
    void flushActors() {
        for (const auto& [key, changes] : actors_) {
            const auto [dim,x,z] = key;
            if (auto column = store_.load(dim,x,z)) { applyActors(key,*column); if (!store_.save(dim,x,z,*column)) failure(); }
        }
        actors_.clear();
    }
};
}

struct TerrainCache::State {
    std::mutex mutex;
    Worker worker;
    bool active = false, opening = false, stopped = false, checked = false, toldFailure = false;
    Clock nextOpen = 0;
    bool integrated = false;
    std::uint64_t generation = ~std::uint64_t{0}, generationAt = 0, token = 0;
    int dimension = -1, radius = 0;
    std::uint32_t airId = 0;
    Clock lastScan = 0, lastFeed = 0, lastRadius = 0;
    std::uint64_t captured = 0, handed = 0, recovered = 0, filled = 0;
    struct Tracked {
        chunkmem::ChunkRef ref{};
        Signature signature;
        Clock loadingSince = 0, askedAt = 0, retryAt = 0, changedAt = 0;
        std::uint64_t hash = 0;
        unsigned asks = 0;
        bool queued = false, changed = false, quiet = false, inCircle = false;
    };
    std::mutex seenMutex;
    std::map<Key, Clock> seen;
    struct Recover { Clock since = 0, at = 0; int tries = 0; };
    std::map<Key, Recover> recovering;
    std::size_t verifyCursor = 0;
    Clock lastVerify = 0;
    std::map<Key,Tracked> columns;
    std::set<Key> real, requested;
    std::vector<Key> grid;
    bool inGrid(const Key& key) const { return std::binary_search(grid.begin(), grid.end(), key); }
    std::map<Key, Clock> fed, absent, dirty;
    std::vector<Key> generated;
    std::set<Key> fedInside;
    std::map<Key, Clock> waiting;
    std::set<Key> splitRequested;
    std::deque<Worker::Result> readySplit;
    struct Injected { Clock at = 0; std::vector<std::pair<int, std::int8_t>> subs; };
    std::map<Key, Injected> injected;
    std::string subChunkSample;
    std::map<SubKey, Clock> answered;
    Clock lastSplitAsk = 0;
    std::deque<Key> reads;
    std::deque<Worker::Result> ready;
    std::unordered_map<const void*,BlockInfo> blocks;
    void clear() {
        columns.clear(); real.clear(); grid.clear(); requested.clear(); fed.clear(); absent.clear(); dirty.clear(); reads.clear(); ready.clear(); blocks.clear(); recovering.clear();
        generated.clear(); fedInside.clear(); waiting.clear(); splitRequested.clear(); readySplit.clear(); injected.clear();
        pass.active = false; pass.refs.clear(); pass.grid.clear(); pass.candidates.clear(); pass.real.clear(); pass.seenNow.clear(); pass.wanted.clear();
        feedOrder.clear(); feedCursor = 0;
        { std::lock_guard seenLock(seenMutex); seen.clear(); answered.clear(); subChunkSample.clear(); }
        lastScan = lastFeed = lastRadius = 0;
    }
    void deactivate(bool forge = true) {
        bot::net::setTerrainTap(nullptr);
        bot::net::setRadiusOverride(0);
        if (active) {
            if (forge) bot::net::forgeRadius(bot::net::serverRadius());
            static std::atomic<int> logs{0};
            if (logs.fetch_add(1, std::memory_order_relaxed) < 32) log().info(L"TerrainCache: read {} chunks, handed {} saved chunks to the game, filled {} waiting sub chunks, asked again for {} chunks", captured, handed, filled, recovered);
        }
        active = false; opening = false; nextOpen = 0;
        radius = 0; captured = handed = recovered = filled = 0;
    }
    const BlockInfo* info(const void* block) {
        if (!block) return nullptr;
        if (const auto it = blocks.find(block); it != blocks.end()) return &it->second;
        char name[256]{};
        if (!blocks::nameOfBlock(block,name,sizeof name)) return nullptr;
        return &blocks.emplace(block,BlockInfo{bot::gamecodec::blockNetworkId(block), std::string_view(name) == "minecraft:air"}).first->second;
    }
    bool genuine(void* chunk) const {
        chunkmem::ChunkShape shape{}; if (!chunkmem::shapeOf(chunk,shape)) return false;
        for (int i = 0; i < shape.subCount; ++i) {
            chunkmem::SubView sub{};
            if (chunkmem::viewSub(shape.table + i * chunkmem::kSubChunkBytes,sub) && sub.status > 0) return true;
        }
        return false;
    }
    void reopen(Injected& entry, const chunkmem::ChunkShape& shape) {
        std::erase_if(entry.subs, [&](const std::pair<int, std::int8_t>& sub) {
            if (sub.first >= shape.subCount) return true;
            auto* const at = shape.table + sub.first * chunkmem::kSubChunkBytes;
            chunkmem::SubView view{};
            if (!chunkmem::viewSub(at, view)) return true;
            if (view.status == 2) return false;
            if (view.status == 7) chunkresend::reopenSubChunk(at);
            return true;
        });
    }
    void inject(const Worker::Result& result, void* region, const std::string& sample, const std::map<SubKey, Clock>& answers, Clock now) {
        const auto [dim, x, z] = result.key;
        void* const chunk = chunkmem::gridChunkAt(region, x * 16, z * 16);
        chunkmem::ChunkShape shape{};
        if (!chunk || !chunkmem::shapeOf(chunk, shape) || !waiting.contains(result.key)) return;
        Injected entry; entry.at = now;
        std::vector<bot::gamereplay::SubChunkSection> send;
        for (int i = 0; i < shape.subCount; ++i) {
            chunkmem::SubView view{};
            if (!chunkmem::viewSub(shape.table + i * chunkmem::kSubChunkBytes, view) || view.status != 2) continue;
            const int y = (shape.minY >> 4) + i;
            if (const auto it = answers.find({dim, x, y, z}); it != answers.end() && now - it->second < kAnswerFreshMs) continue;
            const auto saved = std::find_if(result.sections.begin(), result.sections.end(), [&](const auto& s) { return s.y == y; });
            if (saved == result.sections.end()) continue;
            send.push_back(*saved); entry.subs.emplace_back(i, static_cast<std::int8_t>(y));
        }
        std::vector<std::string> packets;
        for (std::span<const bot::gamereplay::SubChunkSection> rest(send); !rest.empty();) {
            std::string packet;
            const auto used = bot::gamereplay::subChunkToGame(bot::protocol::bytes(sample), dim, x, z, rest, packet);
            if (!used) {
                packets.clear(); entry.subs.clear();
                { std::lock_guard seenLock(seenMutex); if (subChunkSample == sample) subChunkSample.clear(); }
                break;
            }
            packets.push_back(std::move(packet)); rest = rest.subspan(used);
        }
        for (auto& packet : packets) bot::net::schedule(std::move(packet), 0);
        filled += entry.subs.size();
        injected[result.key] = std::move(entry);
    }
    void results(Clock now) {
        for (auto& result : worker.take()) {
            if (result.token != token || std::get<0>(result.key) != dimension) continue;
            if (result.dirty) { dirty.try_emplace(result.key, now); continue; }
            if (result.split) {
                if (result.sections.empty()) { splitRequested.erase(result.key); absent[result.key] = now; } else readySplit.push_back(std::move(result));
                continue;
            }
            if (result.body) ready.push_back(std::move(result));
            else { requested.erase(result.key); absent[result.key] = now; }
        }
    }
    struct Pass {
        bool active = false;
        std::vector<chunkmem::ChunkRef> refs;
        std::size_t next = 0;
        std::vector<Key> grid, candidates;
        std::set<Key> real;
        bool hasFeet = false;
        int footX = 0, footZ = 0;
        std::int64_t circle = 0;
        std::map<Key, Clock> seenNow;
        int askBudget = 0;
        std::vector<std::pair<std::int64_t, Key>> wanted;
    } pass;
    std::vector<Key> feedOrder;
    std::size_t feedCursor = 0;
    static constexpr double kScanSliceMs = 1.5;
    void scanColumn(const chunkmem::ChunkRef& listed, Clock now, void* region, std::vector<chunkresend::PendingChunk>& batch, std::vector<Tracked*>& owners) {
        const Key key{dimension,listed.cx,listed.cz};
        void* const chunk = chunkmem::gridChunkAt(region, listed.cx * 16, listed.cz * 16);
        if (!chunk) return;
        const chunkmem::ChunkRef ref{listed.cx, listed.cz, chunk};
        pass.grid.push_back(key);
        chunkmem::ChunkShape shape{}; if (!chunkmem::shapeOf(ref.chunk,shape)) return;
        bool server = false, pending = false, valid = true;
        for (int i = 0; i < shape.subCount; ++i) {
            chunkmem::SubView sub{};
            if (!chunkmem::viewSub(shape.table + i * chunkmem::kSubChunkBytes,sub)) { valid = false; break; }
            if (sub.status < 0) { valid = false; break; }
            server = server || sub.status != 0; pending = pending || sub.status == 2;
        }
        if (valid && pending) waiting.try_emplace(key, now); else waiting.erase(key);
        if (const auto it = injected.find(key); it != injected.end() && valid) reopen(it->second, shape);
        if (server) { pass.real.insert(key); fed.erase(key); recovering.erase(key); }
        else if (valid && !fed.contains(key)) pass.candidates.push_back(key);
        const auto ddx = static_cast<std::int64_t>(ref.cx) - pass.footX, ddz = static_cast<std::int64_t>(ref.cz) - pass.footZ;
        const bool inCircle = pass.hasFeet && ddx*ddx + ddz*ddz <= pass.circle*pass.circle;
        if (valid && !server && pass.hasFeet && ddx*ddx + ddz*ddz <= static_cast<std::int64_t>(radius)*radius
            && !fed.contains(key) && !requested.contains(key) && !absent.contains(key) && !pass.seenNow.contains(key))
            pass.wanted.emplace_back(ddx*ddx + ddz*ddz, key);
        if (valid && !server && inCircle && ((fed.contains(key) && !fedInside.contains(key)) || pass.seenNow.contains(key))) {
            auto& recover = recovering[key];
            if (!recover.since) recover.since = now;
            if (now - recover.since >= 4000 && recover.tries < 3 && (!recover.at || now - recover.at >= 3000) && chunkresend::askColumn(ref.chunk,ref.cx,ref.cz)) {
                recover.at = now; ++recover.tries; ++recovered;
            }
        } else if (!server && !inCircle) recovering.erase(key);
        if (!valid || !server) return;
        Signature signature; signature.reserve(static_cast<std::size_t>(shape.subCount));
        for (int i = 0; i < shape.subCount && valid; ++i) {
            chunkmem::SubView sub{};
            valid = chunkmem::viewSub(shape.table + i * chunkmem::kSubChunkBytes,sub);
            if (valid) signature.emplace_back(sub.storage[0],sub.storage[1],sub.status);
        }
        if (!valid) return;
        auto& tracked = columns[key]; tracked.ref = ref;
        if (tracked.inCircle && !inCircle && !tracked.queued) { reads.push_back(key); tracked.queued = true; tracked.quiet = true; }
        tracked.inCircle = inCircle;
        const bool changed = tracked.signature != signature;
        if (changed) { tracked.signature = std::move(signature); tracked.asks = 0; tracked.askedAt = 0; tracked.changed = true; tracked.changedAt = now; }
        if (!pending) tracked.loadingSince = 0;
        else {
            if (!tracked.loadingSince) tracked.loadingSince = now;
            if (now - tracked.loadingSince >= 2000 && tracked.asks < 3 && (!tracked.askedAt || now - tracked.askedAt >= 3000)) {
                batch.push_back({ref.chunk,ref.cx,ref.cz,-1}); owners.push_back(&tracked);
            }
        }
        const auto marked = dirty.find(key);
        const bool dirtyReady = marked != dirty.end() && now - marked->second >= 1000;
        const bool settled = tracked.changed && now - tracked.changedAt >= 500;
        if (!tracked.queued && (settled || dirtyReady || (tracked.retryAt && now >= tracked.retryAt))) {
            reads.push_back(key); tracked.queued = true; tracked.retryAt = 0; tracked.changed = false; tracked.quiet = false;
            if (dirtyReady) dirty.erase(marked);
        }
    }
    void scan(Clock now, void* region) {
        if (!pass.active) {
            if (lastScan && now - lastScan < 200) return;
            if (!chunkmem::listChunks(region,pass.refs)) { lastScan = now; return; }
            pass.active = true; pass.next = 0; pass.askBudget = 256;
            pass.grid.clear(); pass.grid.reserve(pass.refs.size()); pass.candidates.clear(); pass.real.clear(); pass.wanted.clear();
            float fx = 0, fy = 0, fz = 0; pass.hasFeet = GameData::instance().playerFeet(fx,fy,fz);
            pass.footX = static_cast<int>(std::floor(fx)) >> 4; pass.footZ = static_cast<int>(std::floor(fz)) >> 4;
            pass.circle = static_cast<std::int64_t>(bot::net::serverRadius());
            std::lock_guard seenLock(seenMutex); pass.seenNow = seen;
        }
        LARGE_INTEGER begin{}, frequency{}; QueryPerformanceCounter(&begin); QueryPerformanceFrequency(&frequency);
        std::vector<chunkresend::PendingChunk> batch;
        std::vector<Tracked*> owners;
        for (unsigned done = 1; pass.next < pass.refs.size(); ++done) {
            scanColumn(pass.refs[pass.next++], now, region, batch, owners);
            if (done % 64 == 0) {
                LARGE_INTEGER t{}; QueryPerformanceCounter(&t);
                if (static_cast<double>(t.QuadPart - begin.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart) >= kScanSliceMs) break;
            }
        }
        if (!batch.empty() && pass.askBudget > 0 && chunkresend::askPending(batch.data(),batch.size(),pass.askBudget))
            for (std::size_t i = 0; i < batch.size(); ++i) {
                pass.askBudget -= batch[i].queued;
                if (batch[i].pending >= 0) { owners[i]->askedAt = now; if (batch[i].pending > 0) ++owners[i]->asks; }
            }
        if (pass.next < pass.refs.size()) return;
        finishPass(now);
    }
    void finishPass(Clock now) {
        pass.active = false; lastScan = now;
        std::sort(pass.grid.begin(), pass.grid.end());
        std::vector<Key> before; before.swap(grid);
        grid = std::move(pass.grid); real = std::move(pass.real);
        const int footX = pass.footX, footZ = pass.footZ; const auto circle = pass.circle;
        std::erase_if(fed,[&](const auto& entry) { return !inGrid(entry.first) && now - entry.second >= 3000; });
        std::erase_if(fedInside,[&](const Key& key) { return !fed.contains(key); });
        std::erase_if(waiting,[&](const auto& entry) { return !inGrid(entry.first); });
        std::erase_if(injected,[&](const auto& entry) { return !inGrid(entry.first) || now - entry.second.at >= 60000; });
        {
            std::lock_guard seenLock(seenMutex);
            std::erase_if(answered,[&](const auto& entry) { return now - entry.second >= 30000; });
        }
        std::sort(pass.candidates.begin(), pass.candidates.end());
        bot::net::dropArrivedLevelChunks(pass.candidates);
        generated = std::move(pass.candidates);
        const auto edge = (circle + 1) * (circle + 1);
        std::erase_if(pass.wanted, [&](const auto& w) { return w.first <= edge && !std::binary_search(generated.begin(), generated.end(), w.second); });
        std::sort(pass.wanted.begin(), pass.wanted.end());
        feedOrder.clear(); feedOrder.reserve(pass.wanted.size());
        for (const auto& w : pass.wanted) feedOrder.push_back(w.second);
        feedCursor = 0; pass.wanted.clear();
        std::vector<Key> gone;
        std::set_difference(before.begin(), before.end(), grid.begin(), grid.end(), std::back_inserter(gone));
        if (!gone.empty()) bot::net::forgetLevelChunks(gone);
        std::erase_if(columns,[&](const auto& entry) { return !inGrid(entry.first); });
        std::erase_if(absent,[&](const auto& entry) { return now - entry.second >= 30000; });
        std::erase_if(dirty,[&](const auto& entry) { return !inGrid(entry.first) && now - entry.second >= 10000; });
        std::erase_if(recovering,[&](const auto& entry) { return !inGrid(entry.first); });
        {
            std::lock_guard seenLock(seenMutex);
            std::erase_if(seen,[&](const auto& entry) {
                const auto dx = static_cast<std::int64_t>(std::get<1>(entry.first)) - footX, dz = static_cast<std::int64_t>(std::get<2>(entry.first)) - footZ;
                return real.contains(entry.first) || (now - entry.second >= 5000 && dx*dx + dz*dz > circle*circle);
            });
        }
    }
    void verify(Clock now) {
        if (now - lastVerify < 100) return;
        lastVerify = now;
        std::vector<Tracked*> inside;
        for (auto& [key, tracked] : columns) if (tracked.inCircle && !tracked.queued) inside.push_back(&tracked);
        if (inside.empty()) return;
        auto* const tracked = inside[verifyCursor++ % inside.size()];
        reads.push_back({dimension,tracked->ref.cx,tracked->ref.cz}); tracked->queued = true; tracked->quiet = true;
    }
    void capture(Clock now, void* region) {
        LARGE_INTEGER begin{}, frequency{}; QueryPerformanceCounter(&begin); QueryPerformanceFrequency(&frequency);

        while (!reads.empty() && worker.pending() < 128) {
            LARGE_INTEGER end{}; QueryPerformanceCounter(&end);
            if (static_cast<double>(end.QuadPart - begin.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart) >= 1.5) break;
            const Key key = reads.front(); reads.pop_front();
            const auto it = columns.find(key); if (it == columns.end()) continue;
            auto& tracked = it->second; tracked.queued = false;
            const auto [dim,x,z] = key;
            void* chunk = chunkmem::gridChunkAt(region,x * 16,z * 16);
            if (chunk != tracked.ref.chunk || !genuine(chunk)) continue;
            chunkmem::ChunkShape shape{};
            if (!chunkmem::shapeOf(chunk,shape) || (shape.minY >> 4) != minSection(dim) || shape.subCount > sectionCount(dim)) continue;
            tc::CapturedColumn column; column.minSectionY = shape.minY >> 4; column.airId = airId;
            column.sections.resize(sectionCount(dim)); column.biomes.resize(sectionCount(dim));
            std::array<std::uint16_t,64> previousBiome; previousBiome.fill(1);
            bool retry = false;
            for (int i = 0; i < sectionCount(dim); ++i) {
                auto& section = column.sections[i];
                const void* biomes[64]{};
                if (i < shape.subCount) {
                    if (!chunkmem::readBiomes(chunk,i,biomes)) { retry = true; break; }
                    bool biomeOk = true;
                    for (unsigned b = 0; b < 64; ++b) {
                        std::uint16_t id = 0;
                        if (!chunkmem::biomeNetworkId(biomes[b],id)) { biomeOk = false; break; }
                        previousBiome[b] = id;
                    }
                    if (!biomeOk) { retry = true; break; }
                }
                column.biomes[i] = previousBiome;
                if (i >= shape.subCount) { section.state = tc::SectionState::Air; continue; }
                chunkmem::SubView sub{};
                if (!chunkmem::viewSub(shape.table + i * chunkmem::kSubChunkBytes,sub)) { retry = true; continue; }
                if (sub.status >= 2 && sub.status <= 6) continue;
                section.state = tc::SectionState::Air; section.base.fill(airId);
                if (!sub.storage[0]) continue;
                const void* values[4096]{};
                if (!chunkmem::readStorage(sub.storage[0],values)) { section.state = tc::SectionState::Keep; retry = true; continue; }
                bool allAir = true, ok = true;
                for (int b = 0; b < 4096; ++b) {
                    const auto* block = info(values[b]); if (!block) { ok = false; break; }
                    section.base[b] = block->id; allAir = allAir && block->air;
                }
                if (ok && sub.storage[1]) {
                    if (!chunkmem::readStorage(sub.storage[1],values)) ok = false;
                    else {
                        section.extra.resize(4096); bool extraAir = true;
                        for (int b = 0; b < 4096; ++b) {
                            const auto* block = info(values[b]); if (!block) { ok = false; break; }
                            section.extra[b] = block->id; extraAir = extraAir && block->air;
                        }
                        if (extraAir) section.extra.clear(); else allAir = false;
                    }
                }
                section.state = !ok ? tc::SectionState::Keep : allAir ? tc::SectionState::Air : tc::SectionState::Blocks;
                retry = retry || !ok;
            }
            if (retry) { tracked.retryAt = now + 1000; continue; }
            std::uint64_t hash = 14695981039346656037ull;
            const auto mix = [&](const void* data, std::size_t size) {
                const auto* bytes = static_cast<const std::uint8_t*>(data);
                for (std::size_t n = 0; n < size; ++n) hash = (hash ^ bytes[n]) * 1099511628211ull;
            };
            for (const auto& section : column.sections) {
                mix(&section.state,sizeof section.state);
                if (section.state != tc::SectionState::Blocks) continue;
                mix(section.base.data(),sizeof section.base);
                if (!section.extra.empty()) mix(section.extra.data(),section.extra.size() * sizeof(std::uint32_t));
            }
            for (const auto& biome : column.biomes) mix(biome.data(),sizeof biome);
            const bool same = tracked.hash == hash; const bool quiet = tracked.quiet;
            tracked.hash = hash; tracked.quiet = false;
            if (quiet && same) continue;
            worker.capture(key,std::move(column)); ++captured;

        }
    }
    void pumpSplit(Clock now, void* region) {
        std::string sample; std::map<SubKey, Clock> answers;
        { std::lock_guard seenLock(seenMutex); if (readySplit.empty() && now - lastSplitAsk < 100) return; sample = subChunkSample; answers = answered; }
        if (sample.empty()) return;
        LARGE_INTEGER begin{}, frequency{}; QueryPerformanceCounter(&begin); QueryPerformanceFrequency(&frequency);
        const auto elapsed = [&] { LARGE_INTEGER t{}; QueryPerformanceCounter(&t); return static_cast<double>(t.QuadPart - begin.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart); };
        while (!readySplit.empty() && elapsed() < 1.0) {
            auto result = std::move(readySplit.front()); readySplit.pop_front(); splitRequested.erase(result.key);
            if (result.token != token || std::get<0>(result.key) != dimension || !waiting.contains(result.key)) continue;
            inject(result, region, sample, answers, now);
            { std::lock_guard seenLock(seenMutex); if (subChunkSample.empty()) return; }
        }
        if (now - lastSplitAsk < 100) return;
        lastSplitAsk = now;
        float fx = 0, fy = 0, fz = 0; if (!GameData::instance().playerFeet(fx,fy,fz)) return;
        const int cx = static_cast<int>(std::floor(fx)) >> 4, cz = static_cast<int>(std::floor(fz)) >> 4;
        std::vector<std::pair<std::int64_t, Key>> wanted;
        for (const auto& [key, since] : waiting) {
            if (now - since < kWaitingMs || splitRequested.contains(key) || injected.contains(key) || absent.contains(key)) continue;
            const auto dx = static_cast<std::int64_t>(std::get<1>(key)) - cx, dz = static_cast<std::int64_t>(std::get<2>(key)) - cz;
            wanted.emplace_back(dx*dx + dz*dz, key);
        }
        std::sort(wanted.begin(), wanted.end());
        for (std::size_t i = 0; i < (std::min)(wanted.size(), std::size_t{16}); ++i) { splitRequested.insert(wanted[i].second); worker.load(wanted[i].second, true); }
    }
    void feed(Clock now, void* region) {
        unsigned sent = 0;
        float fx = 0, fy = 0, fz = 0; if (!GameData::instance().playerFeet(fx,fy,fz)) return;
        const int cx = static_cast<int>(std::floor(fx)) >> 4, cz = static_cast<int>(std::floor(fz)) >> 4;
        const auto server = static_cast<std::int64_t>(bot::net::serverRadius()) + 1;
        std::map<Key, Clock> seenNow;
        { std::lock_guard seenLock(seenMutex); seenNow = seen; }
        const auto seedOnly = [&](const Key& key) { return std::binary_search(generated.begin(), generated.end(), key); };
        while (!ready.empty() && sent < 8) {
            auto result = std::move(ready.front()); ready.pop_front(); requested.erase(result.key);
            const auto [dim,x,z] = result.key;
            const auto hx = static_cast<std::int64_t>(x) - cx, hz = static_cast<std::int64_t>(z) - cz;
            const bool inside = hx*hx + hz*hz <= server*server;
            if ((inside && !seedOnly(result.key)) || seenNow.contains(result.key)) continue;
            if (result.token != token || dim != dimension || fed.contains(result.key) || !result.body || genuine(chunkmem::gridChunkAt(region,x*16,z*16))) continue;
            std::string packet = bot::gamereplay::levelChunkToGame(x,z,dim,result.count,*result.body);
            if (packet.empty()) continue;
            bot::net::schedule(std::move(packet),0); fed[result.key] = now; ++sent; ++handed;
            if (inside) fedInside.insert(result.key);
        }
        for (unsigned asked = 0; feedCursor < feedOrder.size() && asked < 64; ++feedCursor) {
            const Key& key = feedOrder[feedCursor];
            if (!inGrid(key) || real.contains(key) || fed.contains(key) || requested.contains(key) || absent.contains(key) || seenNow.contains(key)) continue;
            requested.insert(key); worker.load(key); ++asked;
        }
    }
};

TerrainCache::TerrainCache() : state_(std::make_unique<State>()) {}
TerrainCache::~TerrainCache() = default;
TerrainCache& TerrainCache::instance() { static TerrainCache instance; return instance; }
void TerrainCache::tap(std::uint16_t id, const std::uint8_t* body, std::size_t size)
{
    auto& s = *instance().state_;
    if (id == 0xae) {
        auto value = bot::gamereplay::readSubChunk(std::span<const std::uint8_t>(body,size));
        if (!value) return;
        {
            std::lock_guard lock(s.seenMutex); const Clock now = GetTickCount64();
            for (const auto& e : value->entries) s.answered[SubKey{value->dim, value->x + e.dx, value->y + e.dy, value->z + e.dz}] = now;
            const bool uniform = !value->entries.empty() && std::all_of(value->entries.begin(), value->entries.end(), [&](const auto& e) { return e.hasPayload && e.result == value->entries[0].result; });
            if (uniform) s.subChunkSample.assign(reinterpret_cast<const char*>(body), size);
        }
        s.worker.tapSubChunk(std::move(*value)); return;
    }
    if (id != 0x3a) { s.worker.tap(id,body,size); return; }
    const auto position = bot::gamecodec::readChunkPosition(std::span<const std::uint8_t>(body,size));
    if (!position || !position->dimension) return;
    std::lock_guard lock(s.seenMutex); s.seen[Key{*position->dimension,position->x,position->z}] = GetTickCount64();
}
void TerrainCache::onEnabledChanged(bool value)
{
    std::lock_guard lock(state_->mutex);
    bot::net::trackLevelChunks(value);
    if (!value) { state_->deactivate(); state_->clear(); }
}
void TerrainCache::onScansReady() { onEnabledChanged(enabled()); }
bool TerrainCache::mapReadable(int dimension) const
{
    std::lock_guard lock(state_->mutex);
    return enabled() && state_->active && !state_->stopped && state_->generation == blockwrite::worldGeneration() && state_->dimension == dimension;
}
void TerrainCache::requestMapColumn(int dimension, int x, int z, int maxY, std::shared_ptr<const std::vector<std::uint32_t>> skip)
{
    std::lock_guard lock(state_->mutex);
    if (!state_->active || state_->stopped || state_->dimension != dimension) return;
    state_->worker.mapRead(Key{dimension,x,z}, state_->generation, maxY, std::move(skip));
}
std::vector<TerrainCache::MapColumn> TerrainCache::takeMapColumns() { return state_->worker.takeMap(); }
std::size_t TerrainCache::mapPending() const { return state_->worker.mapPending(); }
bool TerrainCache::requestMapList(int dimension)
{
    std::lock_guard lock(state_->mutex);
    if (!state_->active || state_->stopped || state_->dimension != dimension) return false;
    state_->worker.mapList(dimension);
    return true;
}
TerrainCache::MapListStatus TerrainCache::takeMapList(int dimension, std::vector<std::pair<int, int>>& out)
{
    return state_->worker.takeList(dimension, out);
}
void TerrainCache::shutdown()
{
    std::lock_guard lock(state_->mutex); state_->stopped = true; bot::net::trackLevelChunks(false); state_->deactivate(); state_->worker.stop(); state_->clear();
}
void TerrainCache::onPlayerViewUpdate()
{
    auto& s = *state_; std::unique_lock lock(s.mutex);
    if (s.stopped) return;
    const Clock now = GetTickCount64();
    const auto generation = blockwrite::worldGeneration();
    if (generation != s.generation) {
        s.deactivate(false); s.clear(); s.generation = generation; s.generationAt = now; s.dimension = -1; s.checked = false; s.integrated = false;
    }
    if (!s.integrated && GameData::instance().integratedServer()) s.integrated = true;
    if (!enabled() || !bot::net::available() || !bot::net::mainViewPlain() || chunkresend::subChunkStatusOffset() <= 0
        || now - s.generationAt < 3000 || s.integrated) {
        if (bot::net::available() && !bot::net::mainViewPlain()) {
            s.generationAt = now;
            static std::atomic_bool possessedTold{false};
            if (enabled() && !possessedTold.exchange(true)) log().info(L"TerrainCache: off while the screen is a bot's (switched to a bot)");
        } else if (enabled() && now - s.generationAt >= 30000 && !s.integrated) {
            do {
                static std::atomic_bool nbFixedTold{false};
                if (!nbFixedTold.exchange(true)) {
                    notice::failOnce("TerrainCache.waitReady", L"TerrainCache: cache display is still unavailable after thirty seconds; required network or chunk fields are missing.", "TerrainCache: cache display is still unavailable after thirty seconds; required network or chunk fields are missing.");
                }
            } while (false);
        }
        if (s.active || s.opening) { s.deactivate(); s.clear(); } return;
    }
    auto address = bot::net::serverAddress(); const auto start = bot::net::mainStartGame();
    if (!address && bot::nethernet::available())
        if (void* const peer = bot::net::mainPeer(); peer && bot::nethernet::isNetherNet(peer))
            if (const auto id = bot::nethernet::serverId(peer))
                address = bot::relog::ServerAddress{id->type == 2 ? std::format("nethernet-{:016x}{:016x}", id->id, id->extra) : std::format("nethernet-{}", id->id), 0};
    if (!address || !start || !start->dimension) {
        if (now - s.generationAt >= 30000) { do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("TerrainCache.worldIdentity", std::format(L"TerrainCache: cache stopped because {} unavailable; rejoin the server to use it.", !address ? L"the server address (host:port or NetherNet ID) is" : !start ? L"the StartGame (world seed) is" : L"the StartGame dimension is"), "TerrainCache: cache stopped because server address or world seed is unavailable; rejoin the server to use it.");
            }
        } while (false); }
        if (s.active || s.opening) { s.deactivate(); s.clear(); } return;
    }
    const auto dimension = bot::gamepath::playerDimension(); if (!dimension || *dimension < 0 || *dimension > 2) return;
    void* region = blockwrite::renderRegion(); if (!region || !blockwrite::regionIsAlive(region)) return;
    if (s.dimension != *dimension) {
        if (s.active || s.opening) { s.deactivate(); s.clear(); }
        s.dimension = *dimension;
        s.nextOpen = 0;
    }
    if (s.opening) {
        const auto opened = s.worker.takeOpen(s.token);
        if (!opened) return;
        s.opening = false;
        if (!*opened) {
            s.nextOpen = now + 1000;
            return;
        }
        s.active = true;
        bot::net::setTerrainTap(&TerrainCache::tap);
    }
    if (!s.active) {
        if (now < s.nextOpen) return;
        if (!bot::gamecodec::blockNetworkIdAvailable()) {
            if (!s.toldFailure) { s.toldFailure = true; do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("TerrainCache.failure560", L"TerrainCache: block network id field is unavailable", "TerrainCache: block network id field is unavailable");
                }
            } while (false); ModuleManager::instance().postNotice(modtext::Text{"tsukuyomi.chat.terrainCache.blockNetworkIdsUnavailableDisabled",
                "TerrainCache: block network IDs are unavailable; disabled"}); }
            lock.unlock(); setEnabled(false); return;
        }
        blocks::Table air;
        if (!blocks::resolve({"minecraft:air"},air) || !air.contains("minecraft:air")) return;
        s.airId = bot::gamecodec::blockNetworkId(air.at("minecraft:air"));
        if (!s.checked) {
            std::array<std::uint32_t,4096> base; base.fill(s.airId);
            std::vector<std::array<std::uint16_t,64>> biomes(24); for (auto& b : biomes) b.fill(1);
            const std::array sections{tc::encodeSection(-4,base,{})};
            const auto packet = bot::gamereplay::levelChunkToGame(0,0,0,static_cast<std::uint32_t>(sections.size()),tc::encodeLevelChunkPayload(sections,tc::encodeBiomes(biomes),{}));
            const auto header = bot::protocol::readHeader(bot::protocol::bytes(packet));
            if (!header || !bot::gamecodec::roundTrips(0x3a,bot::protocol::bytes(packet).subspan(header->bodyOffset))) {
                if (!s.toldFailure) { s.toldFailure = true; do {
                    static std::atomic_bool nbTold{false};
                    if (!nbTold.exchange(true)) {
                        notice::failOnce("TerrainCache.failure573", L"TerrainCache: LevelChunk read/write check failed", "TerrainCache: LevelChunk read/write check failed");
                    }
                } while (false); ModuleManager::instance().postNotice(modtext::Text{"tsukuyomi.chat.terrainCache.levelchunkFormatCheckFailedDisabled",
                    "TerrainCache: LevelChunk format check failed; disabled"}); }
                lock.unlock(); setEnabled(false); return;
            }
            s.checked = true;
        }
    }
    if (!s.active) {
        auto host = address->host;
        for (auto& c : host) if (static_cast<unsigned char>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) c = '_';
        const auto dir = paths::terrainDir();
        if (dir.empty()) {
            s.nextOpen = now + 1000;
            return;
        }
        const auto root = dir / std::format("{}_{}_{:016x}", host, address->port, start->seed);
        static std::atomic<int> logs{0};
        if (logs.fetch_add(1, std::memory_order_relaxed) < 32) log().info(L"TerrainCache: opening {}", root.wstring());
        s.worker.open(root, ++s.token, s.dimension, s.airId);
        s.opening = true;
        return;
    }
    if (!s.lastRadius || now - s.lastRadius >= 1000) {
        s.lastRadius = now; int radius = bot::net::requestedRadius();
        if (radius <= 0) {
            s.radius = 0;
            bot::net::setRadiusOverride(0);
            do {
                static std::atomic_bool nbFixedTold{false};
                if (!nbFixedTold.exchange(true)) {
                    notice::failOnce("TerrainCache.radius", L"TerrainCache: cached terrain display stopped because the requested radius is unknown; rejoin the world to use it.", "TerrainCache: cached terrain display stopped because the requested radius is unknown; rejoin the world to use it.");
                }
            } while (false);
        }
        if (radius > 0 && radius != s.radius) {
            s.radius = radius; bot::net::setRadiusOverride(radius);
            bot::net::forgeRadius((std::max)(radius,bot::net::serverRadius()));
        }
    }
    s.results(now);
    s.pumpSplit(now,region);
    s.scan(now,region);
    s.verify(now);
    s.capture(now,region);
    if (s.radius > 0 && (!s.lastFeed || now - s.lastFeed >= 100)) { s.lastFeed = now; s.feed(now,region); }
}
}
