#include "render/BlockShape.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockWrite.h"
#include "game/SchematicWorld.h"
#include "render/GhostMesh.h"
#include "render/MeshKit.h"
#include "render/TessellatorLayout.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace tsukuyomi::blockshape {

namespace {

using namespace tesslayout;

constexpr long long kBudgetUs = 3000;
constexpr int kSourceCount = static_cast<int>(Source::Count);

struct SectionKey {
    std::int32_t cx = 0, cy = 0, cz = 0;
    bool operator==(const SectionKey&) const = default;
};
struct SectionKeyHash {
    std::size_t operator()(const SectionKey& k) const
    {
        std::uint64_t h = 1469598103934665603ULL;
        for (const std::int32_t v : {k.cx, k.cy, k.cz}) h = (h ^ static_cast<std::uint32_t>(v)) * 1099511628211ULL;
        return static_cast<std::size_t>(h);
    }
};

struct Built {
    std::uint64_t signature = 0;
    std::vector<shapegeom::Quad> quads;
    std::vector<shapegeom::Edge> lines;
    std::size_t cells = 0;
    std::size_t substituted = 0;
};

struct State {
    std::mutex lock;
    bool hasPending = false;
    Request pending;
    bool hasResult = false;
    Result result;
    std::atomic<bool> clearAsked{false};
    bool hasJob = false;
    Request job;
    std::size_t next = 0;
    std::uint64_t cacheGeneration = ~0ULL;
    std::unordered_map<SectionKey, Built, SectionKeyHash> cache;
};

State g_state[kSourceCount];
std::atomic<bool> g_broken{false};

std::unordered_map<const void*, bool> g_hasShape;
std::uint64_t g_shapeGeneration = ~0ULL;
bool g_oddLogged = false;

struct CellOut {
    std::uint32_t begin = 0;
    std::uint32_t count = 0;
    std::int8_t probe = -1;
    bool pipeline = false;
};

void resetCache(unsigned char* b, void* region, const std::int32_t origin[3], const void* air)
{
    std::memcpy(b + kBtCacheRegion, &region, sizeof(region));
    const std::int32_t cacheOrigin[3] = {origin[0] - 2, origin[1] - 2, origin[2] - 2};
    std::memcpy(b + kBtCacheOrigin, cacheOrigin, sizeof(cacheOrigin));
    std::memset(b + kBtCacheFlags, 0xff, kBtCacheFlagsBytes);
    for (std::size_t i = 0; i < kBtCacheBlockBytes / sizeof(void*); ++i)
        std::memcpy(b + kBtCacheBlocks + i * sizeof(void*), &air, sizeof(air));
    std::memset(b + kBtCacheTail, 0, kBtCacheBlockBytes);
}

__declspec(noinline) bool tessellateSection(void* bt, void* tess, const Cell* cells, std::size_t count,
                                            const std::int32_t origin[3], const void* air, const std::uint8_t* needProbe,
                                            CellOut* out, bool& busy)
{
    bool began = false;
    __try {
        auto* const t = static_cast<unsigned char*>(tess);
        auto* const b = static_cast<unsigned char*>(bt);
        if (t[kBuilding] != 0 || t[kVoid] != 0) {
            busy = true;
            return false;
        }
        began = true;
        ghostmesh::beginBlocks(tess);
        void* region = nullptr;
        std::memcpy(&region, b + kBtRegion, sizeof(region));
        resetCache(b, region, origin, air);
        const float offset[3] = {-static_cast<float>(origin[0]), -static_cast<float>(origin[1]),
                                 -static_cast<float>(origin[2])};
        const float scale[3] = {1, 1, 1};
        std::memcpy(t + kOffset, offset, sizeof(offset));
        std::memcpy(t + kScale, scale, sizeof(scale));
        t[kUseMatrix] = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const Cell& cell = cells[i];
            const std::size_t before = ghostmesh::vertexCount(tess);
            out[i].begin = static_cast<std::uint32_t>(before);
            out[i].count = 0;
            out[i].probe = -1;
            out[i].pipeline = static_cast<const unsigned char*>(cell.block)[kBlockClientPipeline] == 1;
            if (out[i].pipeline) continue;
            const std::int32_t pos[3] = {cell.x, cell.y, cell.z};
            ghostmesh::tessellate(bt, tess, cell.block, pos);
            out[i].count = static_cast<std::uint32_t>(ghostmesh::vertexCount(tess) - before);
            if (out[i].count == 0 && needProbe[i] != 0) {
                resetCache(b, nullptr, origin, air);
                const std::size_t probeBefore = ghostmesh::vertexCount(tess);
                ghostmesh::tessellate(bt, tess, cell.block, pos);
                out[i].probe = ghostmesh::vertexCount(tess) > probeBefore ? 1 : 0;
                resetCache(b, region, origin, air);
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (began) meshkit::resetTessellator(tess);
        return false;
    }
}

__declspec(noinline) bool readBack(void* tess, float* out, std::size_t vertices)
{
    __try {
        auto* const t = static_cast<unsigned char*>(tess);
        const float* positions = nullptr;
        std::memcpy(&positions, t + kPosBegin, sizeof(positions));
        if (vertices != 0) {
            if (positions == nullptr || ghostmesh::vertexCount(tess) < vertices) {
                meshkit::resetTessellator(tess);
                return false;
            }
            std::memcpy(out, positions, vertices * 3 * sizeof(float));
        }
        const float zero[3]{};
        std::memcpy(t + kOffset, zero, sizeof(zero));
        ghostmesh::endBlocks(tess);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        meshkit::resetTessellator(tess);
        return false;
    }
}

__declspec(noinline) std::size_t vertexCountGuarded(void* tess)
{
    __try {
        return ghostmesh::vertexCount(tess);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void fail(const char* key, const wchar_t* text)
{
    g_broken.store(true, std::memory_order_release);
    notice::failOnce(key, text, "Color boxes in the block's own shape stopped (see the log)");
}

struct GroupStats {
    std::size_t substituted = 0;
};

bool tessellateGroup(void* ctx, void* tess, void* bt, const void* air, const std::int32_t origin[3], const Cell* cellList,
                     std::size_t count, std::uint32_t cellBase, const schematic::RenderSnapshot* window,
                     std::vector<shapegeom::Quad>& quads, GroupStats& stats, bool& busy)
{
    if (count == 0) return true;
    std::vector<std::uint8_t> needProbe(count, 0);
    for (std::size_t i = 0; i < count; ++i) needProbe[i] = g_hasShape.contains(cellList[i].block) ? 0 : 1;
    std::vector<CellOut> cells(count);
    meshkit::TessSaved saved{};
    if (!meshkit::saveState(ctx, tess, saved)) {
        busy = true;
        return false;
    }
    const schematicworld::BuildWindow buildWindow{window};
    if (window != nullptr) schematicworld::enterBuildWindow(&buildWindow);
    const bool tessellated = tessellateSection(bt, tess, cellList, count, origin, air, needProbe.data(), cells.data(), busy);
    if (window != nullptr) schematicworld::leaveBuildWindow();
    std::vector<float> positions;
    bool read = false;
    if (tessellated) {
        const std::size_t vertices = vertexCountGuarded(tess);
        try {
            positions.resize(vertices * 3);
        } catch (...) {
            meshkit::resetTessellator(tess);
            meshkit::restoreState(ctx, tess, saved);
            throw;
        }
        read = readBack(tess, positions.data(), vertices);
    }
    meshkit::restoreState(ctx, tess, saved);
    if (!tessellated || !read) {
        if (busy) return false;
        fail("BlockShape.build", L"BlockShape: tessellating the color box blocks raised an exception or could not be read back");
        return false;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const Cell& cell = cellList[i];
        const CellOut& c = cells[i];
        if (c.probe >= 0) {
            g_hasShape[cell.block] = c.probe == 1;
        } else if (c.count != 0) {
            g_hasShape[cell.block] = true;
        }
        const auto cellIndex = static_cast<std::uint32_t>(cellBase + i);
        const bool shapeless = c.pipeline || (c.count == 0 && !g_hasShape[cell.block]);
        if (shapeless) {
            shapegeom::cubeFaces(cell.x, cell.y, cell.z, cell.exposed, cellIndex, cell.tag, quads);
            ++stats.substituted;
            continue;
        }
        if (c.count % 4 != 0 && !g_oddLogged) {
            g_oddLogged = true;
            log().warn(L"BlockShape: a block gave {} vertices (not whole quads); the remainder is ignored", c.count);
        }
        for (std::uint32_t v = 0; v + 4 <= c.count; v += 4) {
            shapegeom::Quad q;
            bool complete = true;
            for (int corner = 0; corner < 4 && complete; ++corner) {
                const std::size_t at = (static_cast<std::size_t>(c.begin) + v + corner) * 3;
                if (at + 2 >= positions.size()) {
                    complete = false;
                    break;
                }
                for (int k = 0; k < 3; ++k) q.p[corner][k] = static_cast<double>(positions[at + k]) + origin[k];
            }
            if (!complete) break;
            q.cell = cellIndex;
            q.tag = cell.tag;
            if (cell.hidden != 0) {
                const int face = shapegeom::cubeFaceOf(q, cell.x, cell.y, cell.z);
                if (face >= 0 && (cell.hidden & (1u << face)) != 0) continue;
            }
            quads.push_back(q);
        }
    }
    return true;
}

bool shapeOf(void* ctx, void* tess, void* bt, const void* air, const std::int32_t origin[3], const std::vector<Cell>& cells,
             const schematic::RenderSnapshot* window, std::vector<shapegeom::Quad>& quads,
             std::vector<shapegeom::Edge>& lines, GroupStats& stats, bool& busy)
{
    std::vector<Cell> world;
    std::vector<Cell> planned;
    std::vector<Cell> unknown;
    for (std::size_t i = 0; i < cells.size(); ++i) {
        if (cells[i].block == nullptr) {
            unknown.push_back(cells[i]);
            continue;
        }
        if (cells[i].schematic && window != nullptr) {
            planned.push_back(cells[i]);
        } else {
            world.push_back(cells[i]);
        }
    }
    quads.clear();
    lines.clear();
    if (!tessellateGroup(ctx, tess, bt, air, origin, world.data(), world.size(), 0, nullptr, quads, stats, busy)) return false;
    if (!tessellateGroup(ctx, tess, bt, air, origin, planned.data(), planned.size(),
                         static_cast<std::uint32_t>(world.size()), window, quads, stats, busy)) {
        return false;
    }
    auto next = static_cast<std::uint32_t>(world.size() + planned.size());
    for (const Cell& cell : unknown) {
        shapegeom::cubeFaces(cell.x, cell.y, cell.z, cell.exposed, next++, cell.tag, quads);
        ++stats.substituted;
    }
    shapegeom::dropDuplicates(quads);
    lines = shapegeom::outline(quads);
    return true;
}

bool buildSection(void* ctx, void* tess, void* bt, const void* air, const Section& section, Built& out, bool& busy)
{
    const std::int32_t origin[3] = {section.cx * 16, section.cy * 16, section.cz * 16};
    out = Built{};
    out.signature = section.signature;
    out.cells = section.cells.size();
    GroupStats stats;
    if (!shapeOf(ctx, tess, bt, air, origin, section.cells, nullptr, out.quads, out.lines, stats, busy)) return false;
    out.substituted = stats.substituted;
    return true;
}

std::uint64_t mix(std::uint64_t h, std::uint64_t v)
{
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
}

std::int32_t floorDiv16(std::int32_t v)
{
    return v >= 0 ? v / 16 : -((-v + 15) / 16);
}

}

bool available()
{
    return ghostmesh::ready() && !g_broken.load(std::memory_order_acquire);
}

void submit(Source source, Request request)
{
    State& st = g_state[static_cast<int>(source)];
    std::lock_guard lock(st.lock);
    st.pending = std::move(request);
    st.hasPending = true;
}

bool take(Source source, Result& out)
{
    State& st = g_state[static_cast<int>(source)];
    std::lock_guard lock(st.lock);
    if (!st.hasResult) return false;
    out = std::move(st.result);
    st.hasResult = false;
    return true;
}

void clear(Source source)
{
    State& st = g_state[static_cast<int>(source)];
    {
        std::lock_guard lock(st.lock);
        st.hasPending = false;
        st.pending = Request{};
        st.hasResult = false;
        st.result = Result{};
    }
    st.clearAsked.store(true, std::memory_order_release);
}

void process(void* lrp, void* ctx)
{
    if (!available()) return;
    const std::uint64_t generation = blockwrite::regionGeneration();
    if (generation != g_shapeGeneration) {
        g_hasShape.clear();
        g_shapeGeneration = generation;
    }
    const auto started = std::chrono::steady_clock::now();
    void* tess = nullptr;
    void* bt = nullptr;
    const void* air = nullptr;
    bool borrowed = false;
    bool stop = false;
    for (State& st : g_state) {
        if (stop) break;
        if (st.clearAsked.exchange(false, std::memory_order_acq_rel)) {
            st.hasJob = false;
            st.cache.clear();
        }
        {
            std::lock_guard lock(st.lock);
            if (st.hasPending) {
                st.job = std::move(st.pending);
                st.pending = Request{};
                st.hasPending = false;
                st.hasJob = true;
                st.next = 0;
            }
        }
        if (!st.hasJob) continue;
        if (st.job.generation != generation) {
            st.hasJob = false;
            st.cache.clear();
            continue;
        }
        if (st.cacheGeneration != generation) {
            st.cache.clear();
            st.cacheGeneration = generation;
        }
        while (st.next < st.job.sections.size()) {
            const Section& section = st.job.sections[st.next];
            const SectionKey key{section.cx, section.cy, section.cz};
            if (const auto found = st.cache.find(key); found != st.cache.end() && found->second.signature == section.signature) {
                ++st.next;
                continue;
            }
            if (std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count()
                >= kBudgetUs) {
                stop = true;
                break;
            }
            if (!borrowed) {
                borrowed = true;
                if (!ghostmesh::borrow(lrp, ctx, tess, bt)) return;
                air = ghostmesh::cacheAir();
                if (air == nullptr) {
                    fail("BlockShape.air", L"BlockShape: the game's cache air lookup failed");
                    return;
                }
            }
            Built built;
            bool busy = false;
            if (!buildSection(ctx, tess, bt, air, section, built, busy)) {
                return;
            }
            st.cache[key] = std::move(built);
            ++st.next;
        }
        if (st.next < st.job.sections.size()) continue;
        Result result;
        result.version = st.job.version;
        std::unordered_map<SectionKey, bool, SectionKeyHash> wanted;
        for (const Section& section : st.job.sections) {
            const SectionKey key{section.cx, section.cy, section.cz};
            wanted[key] = true;
            const Built& b = st.cache[key];
            result.quads.insert(result.quads.end(), b.quads.begin(), b.quads.end());
            result.lines.insert(result.lines.end(), b.lines.begin(), b.lines.end());
            result.cells += b.cells;
            result.substituted += b.substituted;
        }
        std::erase_if(st.cache, [&wanted](const auto& entry) { return !wanted.contains(entry.first); });
        st.hasJob = false;
        st.job = Request{};
        std::lock_guard lock(st.lock);
        st.result = std::move(result);
        st.hasResult = true;
    }
}

ShapeStatus shapeCells(void* lrp, void* ctx, const std::int32_t origin[3], const std::vector<Cell>& cells,
                       const schematic::RenderSnapshot* window, std::vector<shapegeom::Quad>& quads,
                       std::vector<shapegeom::Edge>& lines)
{
    if (!available()) return ShapeStatus::Failed;
    const std::uint64_t generation = blockwrite::regionGeneration();
    if (generation != g_shapeGeneration) {
        g_hasShape.clear();
        g_shapeGeneration = generation;
    }
    void* tess = nullptr;
    void* bt = nullptr;
    if (!ghostmesh::borrow(lrp, ctx, tess, bt)) return ShapeStatus::Busy;
    const void* const air = ghostmesh::cacheAir();
    if (air == nullptr) {
        fail("BlockShape.air", L"BlockShape: the game's cache air lookup failed");
        return ShapeStatus::Failed;
    }
    GroupStats stats;
    bool busy = false;
    if (!shapeOf(ctx, tess, bt, air, origin, cells, window, quads, lines, stats, busy)) {
        return busy ? ShapeStatus::Busy : ShapeStatus::Failed;
    }
    return ShapeStatus::Done;
}

void RequestBuilder::reset(std::int32_t x0, std::int32_t y0, std::int32_t z0, std::int32_t sx, std::int32_t sy,
                           std::int32_t sz)
{
    m_x0 = x0;
    m_y0 = y0;
    m_z0 = z0;
    m_sx = std::max(sx, 0);
    m_sy = std::max(sy, 0);
    m_sz = std::max(sz, 0);
    m_grid.assign(static_cast<std::size_t>(m_sx) * m_sy * m_sz, Slot{});
    m_cells.clear();
}

const RequestBuilder::Slot* RequestBuilder::at(std::int32_t x, std::int32_t y, std::int32_t z) const
{
    const std::int32_t dx = x - m_x0, dy = y - m_y0, dz = z - m_z0;
    if (dx < 0 || dy < 0 || dz < 0 || dx >= m_sx || dy >= m_sy || dz >= m_sz) return nullptr;
    return &m_grid[(static_cast<std::size_t>(dx) * m_sz + dz) * m_sy + dy];
}

void RequestBuilder::setBlock(std::int32_t x, std::int32_t y, std::int32_t z, const void* block, const void* extra)
{
    if (const Slot* slot = at(x, y, z)) {
        auto* writable = const_cast<Slot*>(slot);
        writable->block = block;
        writable->extra = extra;
    }
}

void RequestBuilder::addCell(std::int32_t x, std::int32_t y, std::int32_t z, const void* block, std::uint32_t tag)
{
    if (block == nullptr) return;
    if (const Slot* slot = at(x, y, z)) const_cast<Slot*>(slot)->cell = true;
    Cell cell;
    cell.x = x;
    cell.y = y;
    cell.z = z;
    cell.block = block;
    cell.tag = tag;
    m_cells.push_back(cell);
}

Request RequestBuilder::build(std::uint64_t version, std::uint64_t generation,
                              const std::function<bool(const void*)>& solid) const
{
    Request request;
    request.version = version;
    request.generation = generation;
    std::unordered_map<SectionKey, std::size_t, SectionKeyHash> index;
    for (const Cell& c : m_cells) {
        const SectionKey key{floorDiv16(c.x), floorDiv16(c.y), floorDiv16(c.z)};
        auto [it, inserted] = index.try_emplace(key, request.sections.size());
        if (inserted) {
            Section section;
            section.cx = key.cx;
            section.cy = key.cy;
            section.cz = key.cz;
            request.sections.push_back(std::move(section));
        }
        Cell cell = c;
        static constexpr std::int32_t kDirs[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};
        for (int d = 0; d < 6; ++d) {
            const Slot* n = at(c.x + kDirs[d][0], c.y + kDirs[d][1], c.z + kDirs[d][2]);
            const auto bit = static_cast<std::uint8_t>(1u << d);
            if (m_cubes && n != nullptr && n->cell) {
                cell.hidden |= bit;
                continue;
            }
            if (n == nullptr || n->block == nullptr || !solid(n->block)) cell.exposed |= bit;
        }
        if (m_cubes) cell.block = m_standIn;
        request.sections[it->second].cells.push_back(cell);
    }
    std::sort(request.sections.begin(), request.sections.end(), [](const Section& a, const Section& b) {
        return std::tie(a.cx, a.cy, a.cz) < std::tie(b.cx, b.cy, b.cz);
    });
    for (Section& section : request.sections) {
        std::uint64_t h = 0x5bd1e995ULL;
        for (const Cell& c : section.cells) {
            h = mix(h, (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.x)) << 32) ^ static_cast<std::uint32_t>(c.z));
            h = mix(h, static_cast<std::uint32_t>(c.y));
            h = mix(h, reinterpret_cast<std::uintptr_t>(c.block));
            h = mix(h, c.tag);
            h = mix(h, (static_cast<std::uint64_t>(c.hidden) << 8) | c.exposed);
        }
        const std::int32_t ox = section.cx * 16, oy = section.cy * 16, oz = section.cz * 16;
        for (std::int32_t x = ox - 1; x <= ox + 16; ++x) {
            for (std::int32_t z = oz - 1; z <= oz + 16; ++z) {
                for (std::int32_t y = oy - 1; y <= oy + 16; ++y) {
                    const Slot* slot = at(x, y, z);
                    if (slot == nullptr) {
                        h = mix(h, 0xA5A5A5A5ULL);
                        continue;
                    }
                    h = mix(h, reinterpret_cast<std::uintptr_t>(slot->block));
                    h = mix(h, reinterpret_cast<std::uintptr_t>(slot->extra));
                }
            }
        }
        section.signature = h;
    }
    return request;
}

bool sameSections(const Request& a, const Request& b)
{
    if (a.generation != b.generation || a.sections.size() != b.sections.size()) return false;
    for (std::size_t i = 0; i < a.sections.size(); ++i) {
        const Section& x = a.sections[i];
        const Section& y = b.sections[i];
        if (x.cx != y.cx || x.cy != y.cy || x.cz != y.cz || x.signature != y.signature) return false;
    }
    return true;
}

}
