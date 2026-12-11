#include "modules/BlockEntityOptimizer.h"
#include "modules/BlockEntityOptimizerInternal.h"

#include "bot/BotNet.h"
#include "bot/GameReplayCodec.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockRegistry.h"
#include "hooks/HookManager.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tsukuyomi {

namespace beoptimizer {
std::atomic<bool> g_freeze{false};
}

namespace {
using beoptimizer::findPattern;
using beoptimizer::g_freeze;
using beoptimizer::readImm32;

using ChunkTickFn = void(__fastcall*)(void* chunk, void* source);
ChunkTickFn g_chunkTick = nullptr;
std::ptrdiff_t g_pendingBegin = 0, g_pendingEnd = 0;
std::ptrdiff_t g_subChunksBegin = 0, g_subChunksEnd = 0;
constexpr std::size_t kWriteSlots = 256;
constexpr std::uint64_t kWakeMs = 2000;
constexpr int kFastForwardTicks = 20;
constexpr std::uint64_t kBusyMs = 1000;
constexpr int kMaxFastForwards = 3;
constexpr std::uint32_t kSlotCells = 8;
constexpr std::size_t kMaxCells = 64;
struct RecentWrite {
    std::atomic<std::uintptr_t> subChunk{0};
    std::atomic<std::uint64_t> at{0};
    std::atomic<std::uint64_t> seq{0};
    std::atomic<std::uint64_t> cellAt[kSlotCells]{};
    std::atomic<std::uint64_t> overflowAt{0};
    std::atomic<std::uint32_t> cells{0};
    std::atomic<std::uint16_t> cell[kSlotCells] = {};
};
RecentWrite g_writes[kWriteSlots];
std::atomic<std::uint32_t> g_writeNext{0};
std::atomic<std::uint64_t> g_lastWriteAt{0};
std::atomic<std::uint64_t> g_writeSeq{0};
struct FastForwarded {
    std::uint64_t seq = 0;
    std::uint64_t at = 0;
    std::uint64_t windowStart = 0;
    int count = 0;
    bool busy = false;
};
std::unordered_map<const void*, FastForwarded> g_fastForwarded;
int g_wakeLogs = 0;
struct CellPos {
    std::uint8_t x = 0, z = 0;
    std::int16_t y = 0;
};
static_assert(sizeof(CellPos) == 4);
std::uint32_t packCell(const CellPos& c)
{
    std::uint32_t v = 0;
    std::memcpy(&v, &c, sizeof(v));
    return v;
}
struct ListEntry {
    CellPos pos;
    std::uint32_t pad = 0;
    void* be = nullptr;
};
static_assert(sizeof(ListEntry) == 16);
using GetBlockEntityFn = void*(__fastcall*)(const void* chunk, const CellPos* pos);
using VirtualPtrFn = void*(__fastcall*)(void* self);
using StorageGetBlockFn = const void*(__fastcall*)(const void* storage, unsigned int index);
using TypeOfLegacyFn = std::uint8_t(__fastcall*)(const void* legacy);
using TypeOfBeFn = std::uint8_t(__fastcall*)(const void* be);
using BeTickFn = void(__fastcall*)(void* be, void* source);
bool g_cellTicksReady = false;
GetBlockEntityFn g_getBlockEntity = nullptr;
TypeOfLegacyFn g_typeOfLegacy = nullptr;
std::ptrdiff_t g_beListBegin = 0, g_beListEnd = 0;
std::ptrdiff_t g_chunkPosOffset = 0;
std::ptrdiff_t g_subChunkStride = 0;
std::ptrdiff_t g_storageOffset = 0;
std::ptrdiff_t g_storageGetSlot = 0;
std::ptrdiff_t g_legacyOffset = 0;
std::ptrdiff_t g_unwrapSlot = 0;
std::ptrdiff_t g_beTypeSlot = 0;
std::ptrdiff_t g_beTickSlot = 0;
struct NeighborCell {
    CellPos pos;
    int ticks = 0;
    std::uint64_t at = 0;
};
std::unordered_map<std::uint64_t, std::vector<NeighborCell>> g_neighborCells;
struct WaitingBe {
    ListEntry entry;
    std::uint64_t since = 0;
};
struct KnownList {
    std::vector<ListEntry> entries;
    std::unordered_set<const void*> done;
    std::vector<WaitingBe> waiting;
    std::uint64_t seenAt = 0;
};
std::unordered_map<const void*, KnownList> g_knownLists;
std::uint64_t g_knownSweptAt = 0;
constexpr std::uint64_t kKnownForgetMs = 10000;
constexpr std::uint64_t kNewRetryMs = 10000;
constexpr std::uint64_t kKnownGapMs = 1000;
int g_newLogs = 0;
struct EventCell {
    int x = 0, y = 0, z = 0;
    std::uint64_t at = 0;
};
std::mutex g_eventMutex;
std::vector<EventCell> g_eventQueue;
std::atomic<bool> g_eventQueued{false};
std::unordered_map<std::uint64_t, std::vector<EventCell>> g_eventCells;
constexpr std::uint64_t kEventDelaysMs[] = {150, 500, 1500};
constexpr std::size_t kMaxEvents = 256;
int g_eventLogs = 0;

bool pendingEmpty(const void* chunk)
{
    __try {
        const auto* const c = static_cast<const std::byte*>(chunk);
        return *reinterpret_cast<void* const*>(c + g_pendingBegin) == *reinterpret_cast<void* const*>(c + g_pendingEnd);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool readSubChunkRange(const void* chunk, std::uintptr_t& begin, std::uintptr_t& end)
{
    __try {
        const auto* const c = static_cast<const std::byte*>(chunk);
        begin = *reinterpret_cast<const std::uintptr_t*>(c + g_subChunksBegin);
        end = *reinterpret_cast<const std::uintptr_t*>(c + g_subChunksEnd);
        return begin != 0 && end > begin;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::uint64_t newestWrite(const void* chunk, std::uint64_t now)
{
    if (now - g_lastWriteAt.load(std::memory_order_relaxed) > kWakeMs) return 0;
    std::uintptr_t begin = 0, end = 0;
    if (!readSubChunkRange(chunk, begin, end)) return ~0ULL;
    std::uint64_t newest = 0;
    for (const RecentWrite& w : g_writes) {
        const std::uintptr_t sub = w.subChunk.load(std::memory_order_relaxed);
        if (sub >= begin && sub < end && now - w.at.load(std::memory_order_relaxed) <= kWakeMs)
            newest = std::max(newest, w.seq.load(std::memory_order_relaxed));
    }
    return newest;
}

bool readChunkPos(const void* chunk, std::int32_t& x, std::int32_t& z)
{
    __try {
        const auto* const c = static_cast<const std::byte*>(chunk) + g_chunkPosOffset;
        x = *reinterpret_cast<const std::int32_t*>(c);
        z = *reinterpret_cast<const std::int32_t*>(c + 4);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::uint64_t chunkKey(std::int32_t x, std::int32_t z)
{
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(z);
}

bool collectWrittenCells(const void* chunk, std::uint64_t now, std::vector<CellPos>& out)
{
    std::uintptr_t begin = 0, end = 0;
    if (!readSubChunkRange(chunk, begin, end)) return false;
    const auto stride = static_cast<std::uintptr_t>(g_subChunkStride);
    for (const RecentWrite& w : g_writes) {
        const std::uintptr_t sub = w.subChunk.load(std::memory_order_relaxed);
        if (sub < begin || sub >= end || now - w.at.load(std::memory_order_relaxed) > kWakeMs) continue;
        const std::uint32_t n = w.cells.load(std::memory_order_relaxed);
        if ((sub - begin) % stride != 0 || (w.overflowAt.load() != 0 && now - w.overflowAt.load() <= kWakeMs)) return false;
        const int y0 = static_cast<int>((sub - begin) / stride) * 16;
        for (std::uint32_t i = 0; i < n; ++i) {
            if (now - w.cellAt[i].load() > kWakeMs) continue;
            const unsigned int c = w.cell[i].load(std::memory_order_relaxed);
            out.push_back({static_cast<std::uint8_t>(c >> 8), static_cast<std::uint8_t>((c >> 4) & 15), static_cast<std::int16_t>(y0 + (c & 15))});
        }
        if (out.size() > kMaxCells) return false;
    }
    return true;
}

template <class Fn>
Fn virtualAt(const void* object, std::ptrdiff_t slot)
{
    return *reinterpret_cast<const Fn*>(*reinterpret_cast<const std::byte* const*>(object) + slot);
}

BeTickFn prepareCellTick(const void* chunk, const ListEntry& entry)
{
    __try {
        void* const value = g_getBlockEntity(chunk, &entry.pos);
        if (value == nullptr) return nullptr;
        void* const be = virtualAt<VirtualPtrFn>(value, g_unwrapSlot)(value);
        if (be == nullptr || be != entry.be || entry.pos.y < 0) return nullptr;
        const auto* const c = static_cast<const std::byte*>(chunk);
        const auto begin = *reinterpret_cast<const std::uintptr_t*>(c + g_subChunksBegin);
        const auto end = *reinterpret_cast<const std::uintptr_t*>(c + g_subChunksEnd);
        const std::uintptr_t sub = begin + static_cast<std::uintptr_t>(entry.pos.y >> 4) * static_cast<std::uintptr_t>(g_subChunkStride);
        if (begin == 0 || sub + static_cast<std::uintptr_t>(g_subChunkStride) > end) return nullptr;
        const void* const storage = *reinterpret_cast<void* const*>(sub + g_storageOffset);
        if (storage == nullptr) return nullptr;
        const unsigned int index = (static_cast<unsigned int>(entry.pos.x) << 8) | (static_cast<unsigned int>(entry.pos.z) << 4)
                                   | static_cast<unsigned int>(entry.pos.y & 15);
        const auto* const block = static_cast<const std::byte*>(virtualAt<StorageGetBlockFn>(storage, g_storageGetSlot)(storage, index));
        if (block == nullptr) return nullptr;
        const void* const legacy = *reinterpret_cast<void* const*>(block + g_legacyOffset);
        if (g_typeOfLegacy(legacy) != virtualAt<TypeOfBeFn>(be, g_beTypeSlot)(be)) return nullptr;
        return virtualAt<BeTickFn>(be, g_beTickSlot);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool copyBeList(const void* chunk, std::vector<ListEntry>& out)
{
    out.clear();
    const auto* const c = static_cast<const std::byte*>(chunk);
    const std::byte* begin = nullptr;
    const std::byte* end = nullptr;
    if (!memory::copyGuarded(c + g_beListBegin, &begin, sizeof(begin)) || !memory::copyGuarded(c + g_beListEnd, &end, sizeof(end))) return false;
    if (begin == end) return true;
    if (begin == nullptr || end < begin || static_cast<std::size_t>(end - begin) % sizeof(ListEntry) != 0) return false;
    const std::size_t n = static_cast<std::size_t>(end - begin) / sizeof(ListEntry);
    if (n > (1u << 20)) return false;
    out.resize(n);
    return memory::copyGuarded(begin, out.data(), n * sizeof(ListEntry));
}

int tickCells(void* chunk, void* source, const std::unordered_set<std::uint32_t>& cells, int ticks)
{
    static std::vector<ListEntry> list;
    if (!copyBeList(chunk, list)) return -1;
    std::vector<ListEntry> picked;
    for (const ListEntry& e : list)
        if (cells.contains(packCell(e.pos))) picked.push_back(e);
    int count = 0;
    for (int i = 0; i < ticks; ++i) {
        for (const ListEntry& e : picked) {
            if (const BeTickFn tick = prepareCellTick(chunk, e)) {
                tick(e.be, source);
                ++count;
            }
        }
    }
    return count;
}

void tickNewBlockEntities(void* chunk, void* source, std::uint64_t now)
{
    if (now - g_knownSweptAt > kKnownForgetMs) {
        g_knownSweptAt = now;
        std::erase_if(g_knownLists, [now](const auto& e) { return now - e.second.seenAt > kKnownForgetMs; });
    }
    KnownList& known = g_knownLists[chunk];
    if (now - known.seenAt > kKnownGapMs) known = KnownList{};
    known.seenAt = now;
    {
        static std::vector<ListEntry> list;
        if (!copyBeList(chunk, list)) return;
        const bool unchanged = std::equal(list.begin(), list.end(), known.entries.begin(), known.entries.end(),
            [](const ListEntry& a, const ListEntry& b) { return a.be == b.be && packCell(a.pos) == packCell(b.pos); });
        if (!unchanged) {
            known.entries.assign(list.begin(), list.end());
            static std::vector<const void*> present;
            present.clear();
            for (const ListEntry& e : list) present.push_back(e.be);
            const std::less<const void*> order;
            std::sort(present.begin(), present.end(), order);
            const auto isGone = [&](const void* be) { return !std::binary_search(present.begin(), present.end(), be, order); };
            std::erase_if(known.done, isGone);
            std::erase_if(known.waiting, [&](const WaitingBe& w) { return isGone(w.entry.be); });
            for (const ListEntry& e : list) {
                if (known.done.contains(e.be)) continue;
                const auto it = std::find_if(known.waiting.begin(), known.waiting.end(),
                    [&](const WaitingBe& w) { return w.entry.be == e.be; });
                if (it == known.waiting.end()) known.waiting.push_back({e, now});
                else it->entry = e;
            }
        }
    }
    if (known.waiting.empty()) return;
    std::vector<ListEntry> ready;
    std::erase_if(known.waiting, [&](const WaitingBe& w) {
        if (prepareCellTick(chunk, w.entry) != nullptr) {
            ready.push_back(w.entry);
        } else if (now - w.since <= kNewRetryMs) {
            return false;
        }
        known.done.insert(w.entry.be);
        return true;
    });
    if (ready.empty()) return;
    int count = 0;
    for (int i = 0; i < kFastForwardTicks; ++i) {
        for (const ListEntry& e : ready) {
            if (const BeTickFn tick = prepareCellTick(chunk, e)) {
                tick(e.be, source);
                ++count;
            }
        }
    }
    if (g_newLogs < 3 && count > 0) {
        ++g_newLogs;
        log().info(L"BlockEntityOptimizer: fast-forwarded {} block entities that appeared in a chunk while animations are off ({} ticks)",
                   ready.size(), kFastForwardTicks);
    }
}

void onBlockEvent(const std::uint8_t* body, std::size_t size)
{
    if (!g_freeze.load(std::memory_order_relaxed)) return;
    const auto event = bot::gamereplay::readBlockEvent(std::span<const std::uint8_t>(body, size));
    if (!event || event->data != 0) return;
    std::lock_guard lock(g_eventMutex);
    if (g_eventQueue.size() < kMaxEvents) g_eventQueue.push_back({event->position.x, event->position.y, event->position.z, GetTickCount64()});
    g_eventQueued.store(true, std::memory_order_release);
}

void takeEvents()
{
    std::vector<EventCell> taken;
    {
        std::lock_guard lock(g_eventMutex);
        taken.swap(g_eventQueue);
        g_eventQueued.store(false, std::memory_order_relaxed);
    }
    for (const EventCell& e : taken) {
        std::uint64_t keys[3] = {};
        int n = 0;
        static constexpr int kSides[5][2] = {{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        for (const auto& d : kSides) {
            const std::uint64_t key = chunkKey((e.x + d[0]) >> 4, (e.z + d[1]) >> 4);
            if (std::find(keys, keys + n, key) == keys + n && n < 3) keys[n++] = key;
        }
        for (int i = 0; i < n; ++i) {
            std::vector<EventCell>& cells = g_eventCells[keys[i]];
            for (const std::uint64_t delay : kEventDelaysMs)
                if (cells.size() < kMaxCells) cells.push_back({e.x, e.y, e.z, e.at + delay});
        }
    }
}

void runEventCells(void* chunk, void* source, std::uint64_t now)
{
    std::int32_t cx = 0, cz = 0;
    if (!readChunkPos(chunk, cx, cz)) return;
    const auto it = g_eventCells.find(chunkKey(cx, cz));
    if (it == g_eventCells.end()) return;
    std::vector<EventCell> due;
    std::erase_if(it->second, [&](const EventCell& e) {
        if (now < e.at) return false;
        if (now - e.at > kWakeMs) return true;
        due.push_back(e);
        return true;
    });
    if (it->second.empty()) g_eventCells.erase(it);
    if (due.empty()) return;
    static std::vector<ListEntry> list;
    if (!copyBeList(chunk, list)) return;
    std::vector<ListEntry> picked;
    for (const ListEntry& entry : list) {
        int p[3] = {};
        if (!beoptimizer::readBlockActorPosition(entry.be, p)) continue;
        for (const EventCell& e : due) {
            if (std::abs(p[0] - e.x) + std::abs(p[1] - e.y) + std::abs(p[2] - e.z) <= 1) {
                picked.push_back(entry);
                break;
            }
        }
    }
    int count = 0;
    for (int i = 0; i < kFastForwardTicks; ++i) {
        for (const ListEntry& e : picked) {
            if (const BeTickFn tick = prepareCellTick(chunk, e)) {
                tick(e.be, source);
                ++count;
            }
        }
    }
    if (g_eventLogs < 3 && count > 0) {
        ++g_eventLogs;
        log().info(L"BlockEntityOptimizer: fast-forwarded {} block entities next to a closed container while animations are off ({} ticks)",
                   picked.size(), kFastForwardTicks);
    }
}

void queueNeighborCell(std::uint64_t key, const CellPos& pos, int ticks, std::uint64_t now)
{
    if (g_neighborCells.size() > 1024)
        std::erase_if(g_neighborCells, [now](const auto& e) { return e.second.empty() || now - e.second.back().at > kWakeMs; });
    std::vector<NeighborCell>& cells = g_neighborCells[key];
    for (NeighborCell& c : cells) {
        if (packCell(c.pos) == packCell(pos)) {
            c.ticks = std::max(c.ticks, ticks);
            c.at = now;
            return;
        }
    }
    if (cells.size() < kMaxCells) cells.push_back({pos, ticks, now});
}

void runNeighborCells(void* chunk, void* source, std::uint64_t now)
{
    std::int32_t x = 0, z = 0;
    if (!readChunkPos(chunk, x, z)) return;
    const auto it = g_neighborCells.find(chunkKey(x, z));
    if (it == g_neighborCells.end()) return;
    const std::vector<NeighborCell> queued = std::move(it->second);
    g_neighborCells.erase(it);
    std::unordered_set<std::uint32_t> cells;
    int ticks = 0;
    for (const NeighborCell& c : queued) {
        if (now - c.at > kWakeMs) continue;
        cells.insert(packCell(c.pos));
        ticks = std::max(ticks, c.ticks);
    }
    if (cells.empty()) return;
    tickCells(chunk, source, cells, ticks);
}

void tickWritten(void* chunk, void* source, std::uint64_t now, int ticks)
{
    std::vector<CellPos> written;
    std::int32_t cx = 0, cz = 0;
    std::uintptr_t begin = 0, end = 0;
    bool known = collectWrittenCells(chunk, now, written) && readChunkPos(chunk, cx, cz) && readSubChunkRange(chunk, begin, end);
    if (known) {
        const int height = static_cast<int>((end - begin) / static_cast<std::uintptr_t>(g_subChunkStride)) * 16;
        static constexpr int kSteps[7][3] = {{0, 0, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        std::unordered_set<std::uint32_t> cells;
        for (const CellPos& w : written) {
            for (const auto& d : kSteps) {
                const int x = w.x + d[0], y = w.y + d[1], z = w.z + d[2];
                if (y < 0 || y >= height) continue;
                const CellPos pos{static_cast<std::uint8_t>(x & 15), static_cast<std::uint8_t>(z & 15), static_cast<std::int16_t>(y)};
                if (x >= 0 && x < 16 && z >= 0 && z < 16) {
                    cells.insert(packCell(pos));
                } else {
                    queueNeighborCell(chunkKey(cx + (x < 0 ? -1 : x > 15 ? 1 : 0), cz + (z < 0 ? -1 : z > 15 ? 1 : 0)), pos, ticks, now);
                }
            }
        }
        const int n = tickCells(chunk, source, cells, ticks);
        known = n >= 0;
    }
    if (!known) {
        for (int i = 0; i < ticks; ++i) g_chunkTick(chunk, source);
    }
}

void __fastcall detourChunkTick(void* chunk, void* source)
{
    if (g_freeze.load(std::memory_order_relaxed) && chunk != nullptr) {
        const unsigned long sim = blocks::simThread();
        if (sim != 0 && GetCurrentThreadId() == sim) {
            const std::uint64_t now = GetTickCount64();
            if (!g_neighborCells.empty()) runNeighborCells(chunk, source, now);
            if (g_eventQueued.load(std::memory_order_acquire)) takeEvents();
            if (!g_eventCells.empty()) runEventCells(chunk, source, now);
            if (pendingEmpty(chunk)) {
                tickNewBlockEntities(chunk, source, now);
                const std::uint64_t newest = newestWrite(chunk, now);
                if (newest == ~0ULL) {
                    g_chunkTick(chunk, source);
                    return;
                }
                if (newest == 0) {
                    if (const auto it = g_fastForwarded.find(chunk); it != g_fastForwarded.end()) it->second.busy = false;
                    return;
                }
                if (g_fastForwarded.size() > 4096)
                    std::erase_if(g_fastForwarded, [now](const auto& e) { return now - e.second.at > kWakeMs; });
                FastForwarded& done = g_fastForwarded[chunk];
                if (newest > done.seq && !done.busy) {
                    if (now - done.windowStart > kBusyMs) {
                        done.windowStart = now;
                        done.count = 0;
                    }
                    if (done.count >= kMaxFastForwards) done.busy = true;
                }
                if (done.busy) {
                    done.seq = newest;
                    tickWritten(chunk, source, now, 1);
                    return;
                }
                if (newest <= done.seq) {
                    return;
                }
                done.seq = newest;
                done.at = now;
                ++done.count;
                if (g_wakeLogs < 3) {
                    ++g_wakeLogs;
                    log().info(L"BlockEntityOptimizer: fast-forwarding the block entities around changed blocks while animations are off ({} ticks)",
                               kFastForwardTicks);
                }
                tickWritten(chunk, source, now, kFastForwardTicks);
                return;
            }
        }
    }
    g_chunkTick(chunk, source);
}

}

namespace beoptimizer {

bool installChunkTick(const Scanner& scanner, HookManager& hooks)
{
    bool chunkFieldsReady = false;
    std::byte* const tickSite = scanner.address(Target::BeChunkTickSite);
    const std::byte* const tickFn = tickSite != nullptr ? memory::functionStart(tickSite) : nullptr;
    const auto findLast = [tickFn](const std::byte* from, const std::byte* to, std::initializer_list<int> pattern) -> const std::byte* {
        const std::byte* last = nullptr;
        for (const std::byte* p = std::max(from, tickFn); p + pattern.size() <= to;) {
            const std::byte* const hit = findPattern(p, to, pattern);
            if (hit == nullptr) break;
            last = hit;
            p = hit + 1;
        }
        return last;
    };
    const std::byte* const b = tickFn != nullptr ? findLast(tickSite - 0x180, tickSite - 0x20, {0x48, 0x8B, 0x96, -1, -1, -1, -1, 0x4C, 0x8B, 0x86, -1, -1, -1, -1}) : nullptr;
    const std::byte* const imul = b != nullptr ? findPattern(b, tickSite, {0x48, 0x6B, 0xC9, -1, 0x48, 0x8B, 0x4C, 0x0A, -1}) : nullptr;
    if (tickFn != nullptr && tickSite - tickFn < 0x1000 && std::to_integer<int>(tickFn[0]) == 0x55) {
        g_pendingBegin = readImm32(tickSite + 0x1a);
        g_pendingEnd = readImm32(tickSite + 0x21);
        const bool shape = b != nullptr && imul != nullptr;
        g_subChunksBegin = shape ? readImm32(b + 3) : 0;
        g_subChunksEnd = shape ? readImm32(b + 10) : 0;
        chunkFieldsReady = shape && g_subChunksEnd == g_subChunksBegin + 8
                           && g_pendingBegin > 0 && g_pendingBegin < 0x10000 && g_pendingEnd == g_pendingBegin + 8;
    }
    if (!chunkFieldsReady) {
        notice::failOnce("BlockEntityOptimizer.chunkTick", L"BlockEntityOptimizer: Animations is unavailable because the chunk tick hook could not be installed.",
                         "BlockEntityOptimizer: Animations is unavailable because the chunk tick hook could not be installed.");
        return false;
    }
    const std::size_t tickSize = memory::functionSize(tickFn);
    const std::byte* const list = tickSize != 0 && tickSize < 0x1000
                                      ? findPattern(tickFn, tickFn + std::min<std::size_t>(tickSize, 0x200), {0x4C, 0x8B, 0xB6, -1, -1, -1, -1, 0x4C, 0x8B, 0x86})
                                      : nullptr;
    const auto byteOf = [](const std::byte* at, int i) { return static_cast<std::ptrdiff_t>(std::to_integer<int>(at[i])); };
    const std::byte* const unwrap = b != nullptr ? findLast(b - 0x80, b, {0x48, 0x8B, 0x01, 0x48, 0x8B, 0x80, -1, -1, -1, -1}) : nullptr;
    const std::byte* const getSlot = imul != nullptr ? findPattern(imul + 4, tickSite, {0x48, 0x8B, 0x01, 0x48, 0x8B, 0x40, -1}) : nullptr;
    const std::byte* const legacy = findLast(tickSite - 0x60, tickSite, {0x48, 0x8B, 0x48, -1, 0xE8});
    const std::byte* const beType = findLast(tickSite - 0x40, tickSite, {0x48, 0x8B, 0x00, 0x48, 0x8B, 0x40, -1});
    const std::byte* const chunkPos = findPattern(tickSite, tickSite + 0x60, {0x48, 0x83, 0xC6, -1});
    const bool tickShape = findPattern(tickSite, tickSite + 7, {0x48, 0x8B, 0x01, 0x48, 0x8B, 0x40, -1}) != nullptr;
    const bool shape = list != nullptr && unwrap != nullptr && getSlot != nullptr && legacy != nullptr && beType != nullptr
                       && chunkPos != nullptr && tickShape && imul != nullptr;
    if (shape) {
        g_beListBegin = readImm32(list + 3);
        g_beListEnd = readImm32(list + 10);
        g_unwrapSlot = readImm32(unwrap + 6);
        g_storageOffset = byteOf(imul, 8);
        g_storageGetSlot = byteOf(getSlot, 6);
        g_legacyOffset = byteOf(legacy, 3);
        g_typeOfLegacy = reinterpret_cast<TypeOfLegacyFn>(memory::ripTarget(legacy + 4, 1));
        g_beTypeSlot = byteOf(beType, 6);
        g_beTickSlot = byteOf(tickSite, 6);
        g_chunkPosOffset = byteOf(chunkPos, 3);
        g_subChunkStride = byteOf(imul, 3);
        g_getBlockEntity = reinterpret_cast<GetBlockEntityFn>(scanner.address(Target::BeChunkGetBlockEntity));
    }
    g_cellTicksReady = shape && g_getBlockEntity != nullptr && g_typeOfLegacy != nullptr
                       && memory::inGameModule(reinterpret_cast<const void*>(g_typeOfLegacy)) && g_beListBegin > 0 && g_beListBegin < 0x10000
                       && g_beListEnd == g_beListBegin + 8 && g_unwrapSlot > 0 && g_unwrapSlot < 0x1000 && g_subChunkStride > 0;
    if (!g_cellTicksReady) {
        notice::failOnce("BlockEntityOptimizer.cellTick", L"BlockEntityOptimizer: Animations is unavailable because the per-block-entity tick fields could not be found.",
                         "BlockEntityOptimizer: Animations is unavailable because the per-block-entity tick fields could not be found.");
        return false;
    }
    if (!hooks.create(const_cast<std::byte*>(tickFn), reinterpret_cast<void*>(&detourChunkTick),
                      reinterpret_cast<void**>(&g_chunkTick), L"BlockEntityOptimizer.ChunkTick")) {
        g_cellTicksReady = false;
        notice::failOnce("BlockEntityOptimizer.chunkTick", L"BlockEntityOptimizer: Animations is unavailable because the chunk tick hook could not be installed.",
                         "BlockEntityOptimizer: Animations is unavailable because the chunk tick hook could not be installed.");
        return false;
    }
    bot::net::setBlockEventTap(&onBlockEvent);
    return true;
}

void removeEventTap()
{
    bot::net::setBlockEventTap(nullptr);
}

bool perBlockEntityTicks()
{
    return g_cellTicksReady;
}

}

void BlockEntityOptimizer::noteSubChunkWrite(const void* subChunk, unsigned int index)
{
    if (!g_freeze.load(std::memory_order_relaxed) || subChunk == nullptr) return;
    const auto sub = reinterpret_cast<std::uintptr_t>(subChunk);
    const std::uint64_t now = GetTickCount64();
    const std::uint64_t seq = g_writeSeq.fetch_add(1, std::memory_order_relaxed) + 1;
    const std::uint32_t last = g_writeNext.load(std::memory_order_relaxed);
    RecentWrite* slot = &g_writes[(last + kWriteSlots - 1) % kWriteSlots];
    if (slot->subChunk.load(std::memory_order_relaxed) != sub || now - slot->at.load() > kWakeMs) {
        slot = &g_writes[g_writeNext.fetch_add(1, std::memory_order_relaxed) % kWriteSlots];
        slot->overflowAt.store(0);
        slot->cells.store(0, std::memory_order_relaxed);
        slot->subChunk.store(sub, std::memory_order_relaxed);
    }
    const auto cell = static_cast<std::uint16_t>(index & 0xfff);
    const std::uint32_t n = slot->cells.load(std::memory_order_relaxed);
    std::uint32_t place = n;
    for (std::uint32_t i = 0; i < n; ++i) {
        if (slot->cell[i].load() == cell) { place = i; break; }
        if (now - slot->cellAt[i].load() > kWakeMs) place = i;
    }
    if (place < kSlotCells) {
        slot->cell[place].store(cell);
        slot->cellAt[place].store(now);
        if (place == n) slot->cells.store(n + 1);
    } else {
        slot->overflowAt.store(now);
    }
    slot->at.store(now, std::memory_order_relaxed);
    slot->seq.store(seq, std::memory_order_relaxed);
    g_lastWriteAt.store(now, std::memory_order_relaxed);
}

bool BlockEntityOptimizer::wantsBlockWriteHook() const
{
    return g_freeze.load(std::memory_order_relaxed);
}

}
