#include "core/Notice.h"
#include "replay/ReplayCapture.h"
#include "replay/JeTables.h"
#include "replay/BedrockLang.h"
#include "replay/BedrockPackets.h"
#include "replay/BedrockWorld.h"
#include "replay/JavaWorld.h"
#include "replay/PacketTap.h"
#include "bot/BotProtocol.h"
#include "bot/GameCodec.h"
#include "bot/GameReplayCodec.h"
#include "bot/LocalPlayerIds.h"
#include "bot/PlayerInteract.h"
#include "core/Logger.h"
#include "core/Paths.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/ChunkMemory.h"
#include "game/ChunkResend.h"
#include "game/GameData.h"
#include "game/GameModeState.h"
#include "game/LookPlacement.h"
#include "game/SubChunkTable.h"
#include "modules/ModuleManager.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <random>
#include <exception>
#include <iterator>

namespace tsukuyomi::replay {
namespace {
subchunks::Table g_subs;
std::atomic<bool> g_recording{false};
struct Write { int x, y, z; unsigned index; void* sub; };
std::mutex g_writesMutex;
std::vector<Write> g_writes;
std::uint64_t g_overflow = 0;
void resetPointers()
{
    std::lock_guard lock(g_writesMutex);
    g_subs.clear(); g_writes.clear(); g_overflow = 0;
}
std::string timestamp()
{
    const auto now = std::time(nullptr); std::tm local{}; localtime_s(&local, &now);
    char out[32]{}; std::strftime(out, sizeof(out), "%Y%m%d-%H%M%S", &local); return out;
}
Uuid randomUuid()
{
    std::random_device random;
    Uuid uuid{}; for (auto& byte : uuid) byte = static_cast<std::uint8_t>(random());
    uuid[6] = (uuid[6] & 15) | 64; uuid[8] = (uuid[8] & 63) | 128;
    return uuid;
}
using Pair = std::pair<const void*, const void*>;
struct PairHash {
    std::size_t operator()(const Pair& p) const { return std::hash<const void*>{}(p.first) ^ (std::hash<const void*>{}(p.second) << 1); }
};
bool dimensionOf(const chunkmem::ChunkShape& shape, Dimension& dim)
{
    if (shape.minY == -64 && shape.maxY == 319) dim = Dimension::Overworld;
    else if (shape.minY == 0 && shape.maxY == 127) dim = Dimension::Nether;
    else if (shape.minY == 0 && shape.maxY == 255) dim = Dimension::End;
    else return false;
    return true;
}
void transposeLight(const std::uint8_t* source, Bytes& out)
{
    out.assign(2048, 0);
    for (unsigned x = 0; x < 16; ++x) for (unsigned z = 0; z < 16; ++z) for (unsigned y = 0; y < 16; ++y) {
        const unsigned be = (x << 8) | (z << 4) | y, je = (y << 8) | (z << 4) | x;
        const auto nibble = (source[be / 2] >> ((be & 1) * 4)) & 15;
        out[je / 2] |= static_cast<std::uint8_t>(nibble << ((je & 1) * 4));
    }
}
}
void onSubChunkWrite(void* self, unsigned int layer, unsigned int index)
{
    if (!g_recording.load(std::memory_order_acquire) || layer > 1 || index >= 4096) return;
    std::lock_guard lock(g_writesMutex);
    if (!g_recording.load(std::memory_order_relaxed)) return;
    const auto i = g_subs.findByPointer(self); const auto* slot = g_subs.slot(i);
    if (!slot || i == subchunks::Table::kNone) return;
    if (g_writes.size() >= 65536) { ++g_overflow; return; }
    g_writes.push_back({slot->baseX.load(), slot->baseY.load(), slot->baseZ.load(), index, self});
}
struct ReplayCapture::Impl {
    ReplayWorker worker;
    bool active = false, launched = false, initialDone = false, initialListed = false;
    std::uint64_t initialListedAt = 0;
    std::size_t initialCount = 0;
    bool toldHeight = false;
    Dimension dim = Dimension::Overworld;
    std::optional<Dimension> pendingDimension;
    std::uint64_t generation = 0, settleUntil = 0, lastScan = 0, lastTime = 0;
    std::uint64_t tickInput = 0;
    void* region = nullptr; void* source = nullptr;
    struct Signature {
        void* chunk = nullptr; std::uint8_t* table = nullptr;
        std::vector<std::array<const void*, 4>> pointers;
        std::int64_t status = 0;
        bool operator==(const Signature&) const = default;
    };
    struct Tracked { chunkmem::ChunkRef ref{}; Signature signature; std::uint64_t stableSince = 0, loadingSince = 0, askedAt = 0; int asks = 0; bool pending = true, loading = false, read = false, missingReported = false; };
    std::map<std::pair<int, int>, Tracked> columns;
    std::set<std::pair<int, int>> initial;
    std::unordered_map<Pair, std::pair<std::uint16_t, std::string>, PairHash> blockCache;
    std::unordered_map<const void*, std::pair<int, std::string>> biomeCache;
    std::map<std::tuple<int, int, int>, BlockChange> changes;
    BedrockWorld world;
    std::uint64_t worldSeen = 0, idsAt = 0, inventoryAt = 0;
    int selected = 0, sentSelected = -1;
    std::array<std::optional<bedrock::ItemInstance>, 41> slotKeys{};
    std::array<bot::gamereplay::StackKey, 41> stackKeys{};
    unsigned parseFailures = 0;
    bool inventoryTold = false;
    void pump()
    {
        const auto now = GetTickCount64();
        if (const auto worldGeneration = blockwrite::worldGeneration(); worldGeneration != worldSeen) {
            worldSeen = worldGeneration; world.reset(); selected = 0; sentSelected = -1; slotKeys.fill({}); stackKeys.fill({});
        }
        if (!world.localRuntime() && now - idsAt >= 1000) {
            idsAt = now;
            if (const auto ids = bot::readLocalPlayerIds()) world.setLocal(ids->runtimeId, ids->uniqueId);
        }
        auto taken = PacketTap::instance().take();
        if (const auto lost = PacketTap::instance().takeDropped(); lost && active)
            worker.issues()->record("packet tap overflow", "packets", lost);
        if (taken.empty()) return;
        std::vector<bedrock::Received> batch;
        for (auto& tapped : taken) {
            bool nothing = false;
            auto parsed = bedrock::parse(tapped.id, tapped.body, tapped.sent, &nothing);
            if (!parsed) {
                if (nothing) continue;
                if (active) worker.issues()->record("unreadable packet", std::to_string(tapped.id));
                if (parseFailures++ < 8)
                    log().warn(L"Replay: cannot read {} packet {:#x} ({} bytes)", tapped.sent ? L"sent" : L"received", tapped.id, tapped.body.size());
                continue;
            }
            if (const auto* change = std::get_if<bedrock::ChangeDimension>(&*parsed);
                active && !tapped.sent && change && change->dimension >= 0 && change->dimension <= 2) {
                const auto target = static_cast<Dimension>(change->dimension);
                if (!launched || target != dim) {
                    pendingDimension = target;
                    settleUntil = now + 1000;
                    if (launched) {
                        flushChanges();
                        resetDimension(target);
                    }
                }
            }
            if (const auto* equipment = std::get_if<bedrock::MobEquipment>(&*parsed); equipment && tapped.sent && equipment->window == 0)
                selected = equipment->hotBarSlot;
            if (const auto* hotbar = std::get_if<bedrock::PlayerHotBar>(&*parsed); hotbar && !tapped.sent && hotbar->window == 0 && hotbar->select)
                selected = static_cast<int>(hotbar->selected);
            bedrock::Received received{tapped.sent, std::move(*parsed)};
            if (received.sent && std::holds_alternative<bedrock::PlayerAuthInputHead>(received.packet)) world.advanceEffects(1);
            world.apply(received);
            if (active && launched) batch.push_back(std::move(received));
        }
        if (!batch.empty()) worker.post(ReplayWorker::BedrockPackets{std::move(batch)});
    }
    void sampleInventory(std::uint64_t now)
    {
        if (now - inventoryAt < 250) return;
        inventoryAt = now;
        void* actor = GameData::instance().player();
        if (!actor || !bot::playerinteract::layoutReady()) {
            if (!std::exchange(inventoryTold, true)) notice::failOnce("Replay.inventory", L"Replay: inventory is unreadable; no local item values are recorded", "Replay: your inventory could not be read");
            return;
        }
        ReplayWorker::LocalSlots out;
        const auto previousSlots = slotKeys;
        const auto previousKeys = stackKeys;
        struct Visit { Impl* self; ReplayWorker::LocalSlots* out; } visit{this,&out};
        if (!bot::playerinteract::visitStacks(actor, [](void* context, int index, const void* stack) {
            auto& v = *static_cast<Visit*>(context);
            const auto key = bot::gamereplay::stackKey(stack);
            if (key.valid && v.self->slotKeys[index] && v.self->stackKeys[index] == key) return;
            auto item = bot::gamereplay::itemFromStack(stack);
            if (!item || !key.valid) {
                v.self->worker.issues()->record("unreadable item", std::to_string(index));
                return;
            }
            if (v.self->slotKeys[index] == *item) return;
            v.self->stackKeys[index] = key;
            v.self->slotKeys[index] = *item;
            v.out->slots.push_back({index,std::move(*item)});
        }, &visit)) {
            slotKeys = previousSlots; stackKeys = previousKeys;
            notice::failOnce("Replay.inventory", L"Replay: inventory is unreadable; local item changes omitted", "Replay: your inventory could not be read");
            return;
        }
        if (out.slots.empty() && selected == sentSelected) return;
        out.selected = selected; sentSelected = selected;
        worker.post(std::move(out));
    }
    void forgetPointers(int cx, int cz)
    {
        const auto& info = dimensionInfo(dim);
        std::lock_guard lock(g_writesMutex);
        for (int s = 0; s < info.sections; ++s) {
            const auto i = g_subs.find(cx * 16, (s + info.minSection) * 16, cz * 16);
            if (auto* slot = g_subs.slot(i)) slot->ptr[0].store(nullptr);
        }
    }
    void forgetChanges(int cx, int cz)
    {
        std::erase_if(changes, [=](const auto& change) { return (change.second.x >> 4) == cx && (change.second.z >> 4) == cz; });
    }
    void clearColumns()
    {
        resetPointers(); columns.clear(); initial.clear(); changes.clear(); initialDone = false; initialListed = false;
    }
    void resetDimension(Dimension next)
    {
        clearColumns(); blockCache.clear(); biomeCache.clear(); dim = next; lastScan = 0;
    }
    void stop(bool save)
    {
        if (!launched && save) ModuleManager::instance().postNotice(modtext::Text{"tsukuyomi.chat.replay.stoppedBeforeInitialWorldRead",
            "Replay: stopped before the initial world read; no recording saved"});
        if (askedSubChunks > 0) {
            static std::atomic<int> logged{0};
            if (logged.fetch_add(1, std::memory_order_relaxed) < 32)
                log().info(L"Replay: asked the server for {} chunk sections the game left unrequested ({} chunk asks) during the recording",
                           askedSubChunks, askedColumns);
        }
        for (const auto& [key, column] : columns) {
            if (column.pending && !column.missingReported)
                worker.issues()->record("missing chunk", std::to_string(key.first) + "," + std::to_string(key.second));
        }
        if (save && launched) flushChanges();
        active = false; g_recording.store(false, std::memory_order_release); clearColumns();
        blockCache.clear(); biomeCache.clear();
        if (launched) worker.post(ReplayWorker::Stop{save});
        else worker.issues()->finish();
    }
    std::optional<std::uint16_t> state(const void* block, const void* extra)
    {
        const Pair key{block, extra};
        if (const auto it = blockCache.find(key); it != blockCache.end()) {
            if (!it->second.second.empty()) worker.issues()->record("unknown block/state", it->second.second);
            return it->second.first;
        }
        char name[256]{};
        std::vector<structure::StateValue> values;
        if (!block || !blocks::nameOfBlock(block, name, sizeof(name)) || !blocks::typedStatesOfBlock(block, values)) {
            notice::failOnce("Replay.blockStateRead", L"Replay: block name or state is unreadable; chunk is not recorded", "Replay: a chunk was skipped because a block could not be read");
            return std::nullopt;
        }
        std::vector<std::pair<std::string, std::string>> states;
        std::string description = name;
        for (const auto& v : values) {
            states.emplace_back(v.name, v.normalized());
            description += "|" + v.name + "=" + v.normalized();
        }
        bool substituted = false;
        int javaState = jetables::bedrockToJava(name, states, &substituted);
        char extraName[256]{};
        if (extra && !blocks::nameOfBlock(extra, extraName, sizeof(extraName))) {
            notice::failOnce("Replay.extraBlockRead", L"Replay: extra block name is unreadable; chunk is not recorded", "Replay: a chunk was skipped because an extra block could not be read");
            return std::nullopt;
        }
        if (extra && (std::string_view(extraName) == "minecraft:water" || std::string_view(extraName) == "minecraft:flowing_water")) {
            if (jetables::stateFlags(javaState) & 1) javaState = jetables::bedrockToJava("minecraft:water", {{"liquid_depth", "0"}});
            else if (const int wet = jetables::waterlogged(javaState); wet >= 0) javaState = wet;
        }
        const auto result = static_cast<std::uint16_t>(javaState);
        blockCache.emplace(key, std::pair{result, substituted ? description : std::string{}});
        if (substituted) worker.issues()->record("unknown block/state", description);
        return result;
    }
    bool signature(const chunkmem::ChunkRef& ref, Signature& sig, bool& loading)
    {
        chunkmem::ChunkShape shape{};
        if (!chunkmem::shapeOf(ref.chunk, shape)) return false;
        Dimension shapeDim;
        if (!dimensionOf(shape, shapeDim) || shapeDim != dim) return false;
        sig.chunk = ref.chunk; sig.table = shape.table; loading = false;
        for (int i = 0; i < shape.subCount; ++i) {
            chunkmem::SubView view{};
            if (!chunkmem::viewSub(shape.table + i * chunkmem::kSubChunkBytes, view)) return false;
            sig.pointers.push_back({view.storage[0], view.storage[1], view.sky, view.block});
            sig.status += view.status;
            if (view.status >= 2 && view.status <= 6) loading = true;
        }
        return true;
    }
    bool read(Tracked& tracked)
    {
        chunkmem::ChunkShape shape{}; if (!chunkmem::shapeOf(tracked.ref.chunk, shape)) return false;
        const auto& info = dimensionInfo(dim);
        Column column{dim, tracked.ref.cx, tracked.ref.cz, {}}; column.sections.resize(info.sections);
        std::vector<std::uint8_t*> pointers(info.sections);
        for (int s = 0; s < info.sections; ++s) {
            auto& section = column.sections[s]; section.biomes.fill(static_cast<std::uint16_t>(info.biome));
            const int y = (s + info.minSection) * 16;
            if (y > shape.maxY) continue;
            bool aboveTop = false;
            auto* sub = static_cast<std::uint8_t*>(chunkmem::subChunkInChunk(static_cast<std::uint8_t*>(tracked.ref.chunk), y, aboveTop));
            if (!sub && !aboveTop) return false;
            if (sub) {
                chunkmem::SubView view{}; if (!chunkmem::viewSub(sub, view)) return false;
                if (view.status >= 2 && view.status <= 6) return false;
                if (view.storage[0]) {
                    const void* base[4096]{}; const void* extra[4096]{};
                    if (!chunkmem::readStorage(view.storage[0], base) || (view.storage[1] && !chunkmem::readStorage(view.storage[1], extra))) return false;
                    section.blocks.resize(4096);
                    for (unsigned x = 0; x < 16; ++x) for (unsigned z = 0; z < 16; ++z) for (unsigned ly = 0; ly < 16; ++ly) {
                        const unsigned be = (x << 8) | (z << 4) | ly, je = (ly << 8) | (z << 4) | x;
                        const auto converted = state(base[be], extra[be]);
                        if (!converted) return false;
                        section.blocks[je] = *converted;
                    }
                }
                std::uint8_t light[2048]{};
                if (view.sky) { if (!chunkmem::copyLight(view.sky, light)) return false; transposeLight(light, section.sky); }
                if (view.block) { if (!chunkmem::copyLight(view.block, light)) return false; transposeLight(light, section.block); }
                pointers[s] = sub;
            }
            const void* biomes[64]{};
            if (!chunkmem::readBiomes(tracked.ref.chunk, s, biomes)) {
                notice::failOnce("Replay.biomeStorageRead", L"Replay: biome storage is unreadable; chunk is not recorded", "Replay: a chunk was skipped because biomes could not be read");
                return false;
            }
            for (unsigned i = 0; i < 64; ++i) {
                auto it = biomeCache.find(biomes[i]);
                if (it == biomeCache.end()) {
                    char name[256]{}; int id = -1;
                    if (!chunkmem::biomeName(biomes[i], name, sizeof(name))) {
                        notice::failOnce("Replay.biomeNameRead", L"Replay: biome name is unreadable; chunk is not recorded", "Replay: a chunk was skipped because a biome name could not be read");
                        return false;
                    }
                    id = jetables::biomeOf(name);
                    it = biomeCache.emplace(biomes[i], std::pair{id, std::string(name)}).first;
                }
                if (it->second.first >= 0) section.biomes[i] = static_cast<std::uint16_t>(it->second.first);
                else worker.issues()->record("unknown biome", it->second.second);
            }
        }
        if (dim == Dimension::Overworld) {
            int lowest = -1, highest = -1;
            for (int s = 0; s < info.sections; ++s) {
                if (column.sections[s].sky.size() != 2048) continue;
                if (lowest < 0) lowest = s;
                highest = s;
            }
            for (int s = 0; lowest >= 0 && s < highest; ++s) {
                auto& section = column.sections[s];
                if (section.sky.size() == 2048) continue;
                const bool allAir = std::all_of(section.blocks.begin(), section.blocks.end(),
                                                [](std::uint16_t v) { return (jetables::stateFlags(v) & 1) != 0; });
                if (s < lowest || !allAir) section.sky.assign(2048, 0);
            }
        }
        {
            std::lock_guard lock(g_writesMutex);
            for (int s = 0; s < info.sections; ++s) {
                const int bx = column.cx * 16, by = (s + info.minSection) * 16, bz = column.cz * 16;
                auto i = g_subs.find(bx, by, bz);
                if (i == subchunks::Table::kNone) i = g_subs.add(bx, by, bz);
                auto* slot = g_subs.slot(i);
                if (!slot) return false;
                if (slot->ptr[0].exchange(pointers[s]) != pointers[s] && !g_subs.notePointer(pointers[s], i)) return false;
            }
        }
        worker.post(ReplayWorker::ColumnEvent{std::move(column)}); tracked.read = true; tracked.pending = false;
        initial.erase({tracked.ref.cx, tracked.ref.cz}); return true;
    }
    void drain()
    {
        std::vector<Write> writes;
        { std::lock_guard lock(g_writesMutex); writes.swap(g_writes); }
        for (const auto& w : writes) {
            const auto it = columns.find({w.x >> 4, w.z >> 4});
            if (it == columns.end() || !it->second.read || it->second.pending) continue;
            const auto i = g_subs.find(w.x, w.y, w.z); auto* slot = g_subs.slot(i);
            if (!slot || slot->ptr[0].load() != w.sub) continue;
            chunkmem::SubView view{}; if (!chunkmem::viewSub(static_cast<std::uint8_t*>(w.sub), view)) continue;
            const auto* base = chunkmem::storageGet(view.storage[0], w.index);
            const auto* extra = view.storage[1] ? chunkmem::storageGet(view.storage[1], w.index) : nullptr;
            if (!base || (view.storage[1] && !extra)) continue;
            const int x = w.x + static_cast<int>(w.index >> 8), y = w.y + static_cast<int>(w.index & 15), z = w.z + static_cast<int>((w.index >> 4) & 15);
            if (const auto converted = state(base, extra)) changes[{x, y, z}] = {x, y, z, *converted};
            else worker.issues()->record("unreadable block update", std::to_string(x) + "," + std::to_string(y) + "," + std::to_string(z));
        }
        if (!initialDone && !changes.empty()) flushChanges();
    }
    void flushChanges()
    {
        if (changes.empty()) return;
        ReplayWorker::Blocks blocks;
        for (const auto& [key, b] : changes) { (void)key; blocks.changes.push_back(b); }
        worker.post(std::move(blocks)); changes.clear();
    }
    void scan(std::uint64_t now)
    {
        std::vector<chunkmem::ChunkRef> refs;
        if (!chunkmem::listChunks(region, refs)) return;
        std::uint64_t overflow = 0;
        { std::lock_guard lock(g_writesMutex); overflow = std::exchange(g_overflow, std::uint64_t{0}); }
        if (overflow) worker.issues()->record("block update tap overflow", "updates", overflow);
        std::set<std::pair<int, int>> found;
        for (const auto& ref : refs) {
            Signature sig; bool loading = false;
            if (!signature(ref, sig, loading)) continue;
            const auto key = std::pair{ref.cx, ref.cz}; found.insert(key);
            auto [it, added] = columns.try_emplace(key);
            auto& col = it->second; col.ref = ref;
            if (added || overflow || !(col.signature == sig)) {
                forgetPointers(ref.cx, ref.cz);
                forgetChanges(ref.cx, ref.cz);
                col.signature = std::move(sig); col.stableSince = now; col.pending = true; col.asks = 0;
            }
            if (loading && !col.loading) col.loadingSince = now;
            col.loading = loading;
        }
        for (auto it = columns.begin(); it != columns.end();) {
            if (found.contains(it->first)) { ++it; continue; }
            const auto key = it->first;
            worker.post(ReplayWorker::Forget{key.first, key.second}); forgetPointers(key.first, key.second);
            forgetChanges(key.first, key.second);
            initial.erase(key); it = columns.erase(it);
        }
        if (!initialListed) {
            initialListed = true; initialListedAt = now;
            for (const auto& [key, col] : columns) { (void)col; initial.insert(key); }
            initialCount = initial.size();
            ModuleManager::instance().postNotice(modtext::Text{"tsukuyomi.chat.replay.readingChunks",
                "Replay: reading %s chunks...", {std::to_string(initialCount)}});
        }
        askPendingSubChunks(now);
    }
    std::uint64_t askedSubChunks = 0, askedColumns = 0;

    void askPendingSubChunks(std::uint64_t now)
    {
        constexpr int kBudget = 256, kMaxAsks = 3;
        constexpr std::uint64_t kAskIntervalMs = 3000, kGraceMs = 2000;
        std::vector<chunkresend::PendingChunk> batch;
        std::vector<Tracked*> owners;
        for (auto& [key, col] : columns) {
            if (!col.loading || now - col.loadingSince < kGraceMs || col.asks >= kMaxAsks
                || (col.askedAt != 0 && now - col.askedAt < kAskIntervalMs)) continue;
            chunkresend::PendingChunk c;
            c.chunk = col.ref.chunk; c.chunkX = key.first; c.chunkZ = key.second; c.pending = -1;
            batch.push_back(c); owners.push_back(&col);
        }
        if (batch.empty()) return;
        if (!chunkresend::askPending(batch.data(), batch.size(), kBudget)) {
            worker.issues()->record("section request failed", "pending sections", batch.size());
            return;
        }
        int queued = 0, columnsQueued = 0;
        for (std::size_t i = 0; i < batch.size(); ++i) {
            const auto& c = batch[i];
            if (c.pending < 0) continue;
            Tracked& col = *owners[i];
            col.askedAt = now;
            if (c.pending > 0) ++col.asks;
            if (c.queued > 0) { col.loadingSince = now; queued += c.queued; ++columnsQueued; }
        }
        askedSubChunks += static_cast<std::uint64_t>(queued); askedColumns += static_cast<std::uint64_t>(columnsQueued);
        static std::atomic<int> logged{0};
        if (queued > 0 && logged.fetch_add(1, std::memory_order_relaxed) < 8)
            log().info(L"Replay: asked the server for {} chunk sections the game left unrequested in {} chunks", queued, columnsQueued);
    }
    void view()
    {
        if (!active) return;
        const auto now = GetTickCount64();
        void* newRegion = blockwrite::renderRegion();
        if (!newRegion || !blockwrite::regionIsAlive(newRegion)) return;
        void* newSource = chunkmem::chunkSource(newRegion);
        if (newRegion != region || newSource != source) {
            region = newRegion; source = newSource; settleUntil = now + 1000;
            blockCache.clear(); biomeCache.clear();
        }
        if (now < settleUntil || !source) { tickInput = lookplace::inputsSent(); return; }
        float fx = 0, fy = 0, fz = 0;
        if (!GameData::instance().playerFeet(fx, fy, fz) || !GameData::instance().hasPlayerView()) {
            notice::failOnce("Replay.playerPosition", L"Replay: player position is unreadable; this frame is not recorded", "Replay: player position could not be read");
            return;
        }
        const auto view = GameData::instance().playerView();
        const PlayerPosition position{fx, fy, fz, view.yaw, view.pitch, false};
        chunkmem::ChunkShape feetShape{}; Dimension newDim;
        void* feetChunk = chunkmem::gridChunkAt(region, static_cast<int>(std::floor(fx)), static_cast<int>(std::floor(fz)));
        if (!chunkmem::shapeOf(feetChunk, feetShape)) { tickInput = lookplace::inputsSent(); return; }
        if (!dimensionOf(feetShape, newDim)) {
            if (!toldHeight) { toldHeight = true; ModuleManager::instance().postNotice(modtext::Text{"tsukuyomi.chat.replay.thisDimensionHeightNotSupported",
                "Replay: this dimension's height is not supported; waiting"}); }
            tickInput = lookplace::inputsSent(); return;
        }
        if (pendingDimension && newDim != *pendingDimension) { tickInput = lookplace::inputsSent(); return; }
        pendingDimension.reset();
        std::int32_t dayTime = 0;
        const bool haveTime = chunkmem::readDayTime(region, dayTime);
        if (!haveTime) {
            notice::failOnce("Replay.dayTime", L"Replay: world time is unreadable; no time is recorded and startup is refused",
                             "Replay: world time could not be read");
            if (!launched) { stop(false); return; }
        }
        if (!launched) {
            const auto stamp = timestamp(); const auto dir = paths::replaysDir(); auto zip = dir / ("Replay-" + stamp + ".zip");
            std::error_code ec; unsigned suffix = 0;
            while (std::filesystem::exists(zip, ec)) zip = dir / ("Replay-" + stamp + "-" + std::to_string(++suffix) + ".zip");
            const auto uuid = randomUuid();
            int mode = GameModeState::instance().currentMode();
            if (mode != 6 && (mode < 0 || mode > 2)) {
                notice::failOnce("Replay.gameModeAsSurvival", std::format(L"Replay: game mode {} has no Java equivalent; recorded as survival", mode),
                                 "Replay: the game mode was recorded as survival (no Java equivalent)");
                mode = 0;
            }
            mode = mode == 6 ? 3 : mode;
            dim = newDim;
            ReplayWorker::Start start{dim, uuid, mode, static_cast<std::uint64_t>(dayTime), position};
            start.world = world.snapshot();
            start.localRuntime = world.localRuntime(); start.localUnique = world.localUnique();
            for (const auto& received : start.world)
                if (const auto* list = std::get_if<bedrock::PlayerList>(&received.packet))
                    for (const auto& row : list->entries)
                        if (row.add && start.localUnique && row.uniqueId == *start.localUnique) start.localName = row.name;
            start.lang = loadLang();
            if (start.lang->empty()) log().warn(L"Replay: no Bedrock language file under {}; chat translations stay as keys", (paths::dataDir().parent_path() / "data" / "resource_packs").wstring());
            if (!worker.launch(dir / (".recording-" + stamp + "-" + uuidString(uuid)), zip, std::move(start))) {
                ModuleManager::instance().postNotice(modtext::Text{"tsukuyomi.chat.replay.couldNotStartRecordingWorker",
                    "Replay: could not start recording worker"}); stop(false); return;
            }
            launched = true;
        } else if (newDim != dim) {
            worker.post(ReplayWorker::DimensionEvent{newDim}); resetDimension(newDim);
        }
        if (now - lastScan >= 100) { scan(now); lastScan = now; }
        LARGE_INTEGER begin{}, frequency{}; QueryPerformanceCounter(&begin); QueryPerformanceFrequency(&frequency);
        for (auto& [key, col] : columns) {
            (void)key;
            if (!col.pending || now - col.stableSince < 500) continue;
            if (col.loading) {
                if (now - col.loadingSince >= 3000 && !col.missingReported) {
                    col.missingReported = true;
                    worker.issues()->record("loading chunk omitted", std::to_string(col.ref.cx) + "," + std::to_string(col.ref.cz));
                }
                continue;
            }
            if (!read(col)) col.stableSince = now;
            LARGE_INTEGER end{}; QueryPerformanceCounter(&end);
            if ((end.QuadPart - begin.QuadPart) * 1000 >= frequency.QuadPart * 3) break;
        }
        drain();
        sampleInventory(now);
        if (!initialDone && initialListed && (initial.empty() || now - initialListedAt >= 15000)) {
            worker.post(ReplayWorker::Player{position}); worker.post(ReplayWorker::InitialDone{}); initialDone = true; tickInput = lookplace::inputsSent();
            const auto read = initialCount - std::min(initialCount, initial.size());
            ModuleManager::instance().postNotice(initial.empty() ? modtext::Text{"tsukuyomi.chat.replay.readAllChunksRecording",
                "Replay: read all %s chunks; recording",
                    {std::to_string(initialCount)}} : modtext::Text{"tsukuyomi.chat.replay.readChunksRecordingRestAdded",
                "Replay: read %s of %s chunks in 15 s; recording (the rest are added as they load)",
                    {std::to_string(read), std::to_string(initialCount)}});
        }
        if (haveTime && now - lastTime >= 1000) { worker.post(ReplayWorker::Time{static_cast<std::uint64_t>(dayTime)}); lastTime = now; }
        if (!initialDone) return;
        const std::uint64_t inputs = lookplace::inputsSent();
        if (tickInput > inputs || inputs - tickInput > 20) tickInput = inputs == 0 ? 0 : inputs - 1;
        while (tickInput < inputs) {
            flushChanges(); worker.post(ReplayWorker::Player{position}); worker.post(ReplayWorker::Tick{}); ++tickInput;
        }
    }
};
ReplayCapture::ReplayCapture() : impl_(std::make_unique<Impl>()) {}
ReplayCapture::~ReplayCapture() { stop(); wait(); }
bool ReplayCapture::start()
{
    auto& i = *impl_; if (i.active || !i.worker.finished()) return false;
    i.worker.prepareSession(); i.clearColumns(); i.blockCache.clear(); i.biomeCache.clear();
    i.active = true; i.launched = false; i.toldHeight = false; i.region = nullptr; i.source = nullptr;
    i.pendingDimension.reset();
    i.generation = blockwrite::worldGeneration();
    i.settleUntil = i.lastScan = i.lastTime = 0; i.tickInput = 0;
    i.slotKeys.fill({}); i.stackKeys.fill({}); i.sentSelected = -1; i.inventoryAt = 0;
    i.askedSubChunks = i.askedColumns = 0;
    g_recording.store(true, std::memory_order_release); return true;
}
void ReplayCapture::stop(bool save) { if (impl_->active) impl_->stop(save); }
void ReplayCapture::onPlayerViewUpdate()
{
    try { impl_->pump(); impl_->view(); }
    catch (const std::exception& e) {
        ModuleManager::instance().postNotice(modtext::Text{"tsukuyomi.chat.replay.couldNotCapture",
            "Replay: could not capture: %s", {std::string(e.what())}});
        impl_->stop(true);
    }
}
void ReplayCapture::poll()
{
    auto& i = *impl_;
    if (!i.active) return;
    if ((i.launched && !i.worker.accepting()) || blockwrite::worldGeneration() != i.generation) { i.stop(true); return; }
    const auto& game = GameData::instance();
    const auto sinceSession = game.msSinceClientSession();
    if (sinceSession != ~0ULL && game.clientSessionLost(GameData::kViewGoneFrames, 3000)
        && game.viewLost(GameData::kViewGoneFrames, 3000) && !blockwrite::renderRegion()) {
        log().info(L"Replay: left the world (no client session tick for {} ms, no view for {} ms); saving the recording",
                   sinceSession, game.msSinceView());
        i.stop(true);
    }
}
void ReplayCapture::wait() { impl_->worker.wait(); }
bool ReplayCapture::recording() const { return impl_->active; }
bool ReplayCapture::busy() const { return impl_->active || !impl_->worker.finished(); }
bool ReplayCapture::takeResult(ReplayWorker::Result& out) { return impl_->worker.takeResult(out); }
}
