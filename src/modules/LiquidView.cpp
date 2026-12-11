#include "modules/LiquidView.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/DebugScreenWorld.h"
#include "game/GameData.h"
#include "hooks/HookManager.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "modules/DebugKeys.h"
#include "render/BlockShape.h"
#include "render/WorldMesh.h"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <string>
#include <utility>

namespace tsukuyomi {

namespace {

using LayerLookupFn = std::uintptr_t(__fastcall*)(const void* block, void* context, void* pos);
using TessellateFn = std::uintptr_t(__fastcall*)(void* tessellator, void* tess, const void* block, const void* record,
                                                 bool chunk);

LayerLookupFn g_layerLookup = nullptr;
TessellateFn g_tessellate = nullptr;
const void* g_layerReturn = nullptr;
const void* g_tessReturn = nullptr;
std::int32_t g_legacyOffset = 0;
std::atomic<const void*> g_lavaLegacy[2] = {};
std::atomic<int> g_waterLayer{-1};
std::atomic<int> g_lavaAlpha{255};
std::atomic<bool> g_active{false};
std::atomic<bool> g_paintFailTold{false};

void notePaintFailure()
{
    if (!g_paintFailTold.exchange(true, std::memory_order_relaxed))
        log().warn(L"LiquidView: could not repaint the alpha of a lava face; that chunk stays opaque");
}

constexpr std::ptrdiff_t kTessellatorLayer = 0x80;
constexpr std::ptrdiff_t kTessColorBegin = 0x70;

const void* readLegacy(const void* block)
{
    __try {
        return *reinterpret_cast<const void* const*>(static_cast<const std::byte*>(block) + g_legacyOffset);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool isLava(const void* block)
{
    if (block == nullptr || g_legacyOffset == 0) return false;
    const void* const legacy = readLegacy(block);
    return legacy != nullptr
           && (legacy == g_lavaLegacy[0].load(std::memory_order_relaxed)
               || legacy == g_lavaLegacy[1].load(std::memory_order_relaxed));
}

bool readColorSpan(const void* tess, std::uintptr_t& begin, std::uintptr_t& end)
{
    __try {
        const auto* const t = static_cast<const std::byte*>(tess);
        std::memcpy(&begin, t + kTessColorBegin, sizeof(begin));
        std::memcpy(&end, t + kTessColorBegin + sizeof(void*), sizeof(end));
        if (begin == 0 && end == 0) return true;
        return begin != 0 && end >= begin;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int readTessellatorLayer(const void* tessellator)
{
    __try {
        std::uint32_t layer = 0;
        std::memcpy(&layer, static_cast<const std::byte*>(tessellator) + kTessellatorLayer, sizeof(layer));
        return static_cast<int>(layer);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

bool paintAlpha(const void* tess, std::size_t before, std::uint8_t alpha, std::size_t& painted)
{
    painted = 0;
    __try {
        std::uintptr_t begin = 0, end = 0;
        const auto* const t = static_cast<const std::byte*>(tess);
        std::memcpy(&begin, t + kTessColorBegin, sizeof(begin));
        std::memcpy(&end, t + kTessColorBegin + sizeof(void*), sizeof(end));
        if (begin == 0 && end == 0 && before == 0) return true;
        if (begin == 0 || end < begin || end - begin < before) return false;
        if (end - begin - before > (1u << 20)) return false;
        for (std::uintptr_t c = begin + before; c + 3 < end; c += 4) {
            reinterpret_cast<std::uint8_t*>(c)[3] = alpha;
            ++painted;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::uintptr_t __fastcall detourLayerLookup(const void* block, void* context, void* pos)
{
    const std::uintptr_t real = g_layerLookup(block, context, pos);
    if (!g_active.load(std::memory_order_relaxed) || _ReturnAddress() != g_layerReturn) return real;
    const int layer = g_waterLayer.load(std::memory_order_relaxed);
    if (layer < 0 || !isLava(block)) return real;
    return (real & ~static_cast<std::uintptr_t>(0xFF)) | static_cast<std::uintptr_t>(layer);
}

std::uintptr_t __fastcall detourTessellate(void* tessellator, void* tess, const void* block, const void* record,
                                           bool chunk)
{
    if (!g_active.load(std::memory_order_relaxed) || _ReturnAddress() != g_tessReturn || !isLava(block)) {
        return g_tessellate(tessellator, tess, block, record, chunk);
    }
    const int layer = g_waterLayer.load(std::memory_order_relaxed);
    if (layer < 0 || readTessellatorLayer(tessellator) != layer) return g_tessellate(tessellator, tess, block, record, chunk);
    std::uintptr_t begin = 0, end = 0;
    if (!readColorSpan(tess, begin, end)) {
        notePaintFailure();
        return g_tessellate(tessellator, tess, block, record, chunk);
    }
    const std::uintptr_t result = g_tessellate(tessellator, tess, block, record, chunk);
    std::size_t painted = 0;
    if (!paintAlpha(tess, end - begin, static_cast<std::uint8_t>(g_lavaAlpha.load(std::memory_order_relaxed)), painted))
        notePaintFailure();
    return result;
}

using LayerOfFn = std::uint8_t(__fastcall*)(const void* block);
bool callLayerOf(LayerOfFn fn, const void* block, int& out)
{
    __try {
        out = fn(block);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

constexpr float kWaterRgb[3] = {0.2F, 0.45F, 1.0F};
constexpr float kLavaRgb[3] = {1.0F, 0.95F, 0.1F};

const float* rgbOf(std::uint8_t color)
{
    return color == liquid::kLavaColor ? kLavaRgb : kWaterRgb;
}

}

LiquidView& LiquidView::instance()
{
    static LiquidView module;
    return module;
}

bool LiquidView::boxesAvailable() const
{
    const auto& scanner = Scanner::instance();
    return scanner.found(Target::NameTagStage) && blockshape::available();
}

bool LiquidView::lavaAvailable() const
{
    return m_lavaHooked && Scanner::instance().found(Target::BlockRenderLayerOf)
           && Scanner::instance().found(Target::SmoothLightingGetter);
}

bool LiquidView::available() const
{
    const auto& scanner = Scanner::instance();
    return scanner.found(Target::PlayerView) && scanner.found(Target::BeRenderLoop)
           && (boxesAvailable() || lavaAvailable());
}

MenuItem LiquidView::buildMenu()
{
    std::vector<MenuItem> children{enabledItem(), toggleKeyItem()};
    auto boxes = menu::toggle(
        L"Source boxes", [this] { return m_boxes.load(std::memory_order_relaxed); },
        [this] { m_boxes.store(!m_boxes.load(std::memory_order_relaxed), std::memory_order_relaxed); });
    boxes.available = [this] { return boxesAvailable(); };
    children.push_back(std::move(boxes));
    children.push_back(menu::number(
        L"Box opacity", [this] { return static_cast<float>(m_boxOpacity.load(std::memory_order_relaxed)); },
        [this](float value) {
            m_boxOpacity.store(std::clamp(static_cast<int>(std::lround(value)), 0, 100), std::memory_order_relaxed);
        },
        true, 0.0F, 100.0F));
    auto lava = menu::toggle(
        L"Translucent lava", [this] { return m_lava.load(std::memory_order_relaxed); },
        [this] { m_lava.store(!m_lava.load(std::memory_order_relaxed), std::memory_order_relaxed); });
    lava.available = [this] { return lavaAvailable(); };
    children.push_back(std::move(lava));
    auto opacity = menu::number(
        L"Lava opacity", [this] { return static_cast<float>(m_lavaOpacity.load(std::memory_order_relaxed)); },
        [this](float value) {
            m_lavaOpacity.store(std::clamp(static_cast<int>(std::lround(value)), kMinLavaOpacity, kMaxLavaOpacity),
                                std::memory_order_relaxed);
        },
        true, static_cast<float>(kMinLavaOpacity), static_cast<float>(kMaxLavaOpacity));
    opacity.available = [this] { return lavaAvailable(); };
    children.push_back(std::move(opacity));
    children.push_back(menu::number(
        L"Range", [this] { return static_cast<float>(m_range.load(std::memory_order_relaxed)); },
        [this](float value) {
            m_range.store(std::clamp(static_cast<int>(std::lround(value)), kMinRange, kMaxRange),
                          std::memory_order_relaxed);
        },
        true, static_cast<float>(kMinRange), static_cast<float>(kMaxRange)));
    children.push_back(menu::number(
        L"Vertical range", [this] { return static_cast<float>(m_vertical.load(std::memory_order_relaxed)); },
        [this](float value) {
            m_vertical.store(std::clamp(static_cast<int>(std::lround(value)), kMinVertical, kMaxVertical),
                             std::memory_order_relaxed);
        },
        true, static_cast<float>(kMinVertical), static_cast<float>(kMaxVertical)));
    auto item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void LiquidView::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_boxes.store(Config::getBool(section, "sourceBoxes", true), std::memory_order_relaxed);
    m_lava.store(Config::getBool(section, "translucentLava", true), std::memory_order_relaxed);
    m_boxOpacity.store(std::clamp(Config::getInt(section, "boxOpacity", kDefaultBoxOpacity), 0, 100),
                       std::memory_order_relaxed);
    m_lavaOpacity.store(
        std::clamp(Config::getInt(section, "lavaOpacity", kDefaultLavaOpacity), kMinLavaOpacity, kMaxLavaOpacity),
        std::memory_order_relaxed);
    m_range.store(std::clamp(Config::getInt(section, "range", kDefaultRange), kMinRange, kMaxRange),
                  std::memory_order_relaxed);
    m_vertical.store(std::clamp(Config::getInt(section, "vertical", kDefaultVertical), kMinVertical, kMaxVertical),
                     std::memory_order_relaxed);
}

void LiquidView::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["sourceBoxes"] = m_boxes.load(std::memory_order_relaxed);
    section["translucentLava"] = m_lava.load(std::memory_order_relaxed);
    section["boxOpacity"] = m_boxOpacity.load(std::memory_order_relaxed);
    section["lavaOpacity"] = m_lavaOpacity.load(std::memory_order_relaxed);
    section["range"] = m_range.load(std::memory_order_relaxed);
    section["vertical"] = m_vertical.load(std::memory_order_relaxed);
}

void LiquidView::installHooks(HookManager& hooks)
{
    const auto& scanner = Scanner::instance();
    const std::byte* const layerSite = scanner.address(Target::ChunkLayerLookupSite);
    const std::byte* const tessSite = scanner.address(Target::ChunkTessellateSite);
    if (layerSite == nullptr || tessSite == nullptr) {
        notice::failOnce("LiquidView.signature", L"LiquidView: the chunk mesh builder sites were not found; Translucent lava is unavailable",
                         "LiquidView: Translucent lava is unavailable (a signature was not found)");
        return;
    }
    void* const lookup = memory::ripTarget(layerSite, 15);
    void* const tessellate = memory::ripTarget(tessSite, 20);
    const void* const known = scanner.address(Target::BlockTessellate);
    const auto* const body = static_cast<const std::byte*>(lookup);
    std::int32_t legacyOffset = 0;
    if (lookup != nullptr && memory::isReadable(body + 0x15, 4) && body[0x15] == std::byte{0x48}
        && body[0x16] == std::byte{0x8B} && body[0x17] == std::byte{0x4B}) {
        legacyOffset = static_cast<std::int32_t>(std::to_integer<std::uint8_t>(body[0x18]));
    }
    if (lookup == nullptr || tessellate == nullptr || (known != nullptr && known != tessellate) || legacyOffset == 0) {
        notice::failOnce("LiquidView.shape",
                         std::format(L"LiquidView: the chunk mesh builder calls did not have the expected shape "
                                     L"(lookup {} / tessellate {} / known {} / legacy +{:#x}); Translucent lava is unavailable",
                                     lookup, tessellate, known, legacyOffset),
                         "LiquidView: Translucent lava is unavailable (the game code did not match)");
        return;
    }
    g_layerReturn = layerSite + 19;
    g_tessReturn = tessSite + 24;
    g_legacyOffset = legacyOffset;
    const bool a = hooks.create(lookup, reinterpret_cast<void*>(&detourLayerLookup),
                                reinterpret_cast<void**>(&g_layerLookup), L"LiquidLayerLookup", HookGroup::Liquid);
    const bool b = hooks.create(tessellate, reinterpret_cast<void*>(&detourTessellate),
                                reinterpret_cast<void**>(&g_tessellate), L"LiquidTessellate", HookGroup::Liquid);
    m_lavaHooked = a && b;
}

bool LiquidView::wantsLavaHooks() const
{
    return m_lavaHooked && enabled() && m_lava.load(std::memory_order_relaxed);
}

void LiquidView::onEnabledChanged(bool enabled)
{
    if (!enabled) {
        worldmesh::setDebugFills(worldmesh::LineSource::LiquidView, {});
        worldmesh::setDebugLines(worldmesh::LineSource::LiquidView, {});
        blockshape::clear(blockshape::Source::LiquidView);
    }
}

void LiquidView::shutdown()
{
    m_viewGate.close();
    worldmesh::setDebugFills(worldmesh::LineSource::LiquidView, {});
    worldmesh::setDebugLines(worldmesh::LineSource::LiquidView, {});
    blockshape::clear(blockshape::Source::LiquidView);
    g_active.store(false, std::memory_order_release);
    if (m_appliedActive || m_rebuildAt != 0) {
        m_unloadRebuild.store(true, std::memory_order_release);
        for (int i = 0; i < 50 && !m_unloadDone.load(std::memory_order_acquire); ++i) Sleep(10);
        if (!m_unloadDone.load(std::memory_order_acquire)) {
            log().warn(L"LiquidView: could not ask the game to rebuild the chunks at unload; lava stays translucent until "
                       L"its chunks are rebuilt (move away and back, or change a video setting)");
        }
    }
}

void LiquidView::clearBoxes()
{
    if (m_boxesDrawn || m_sent) {
        worldmesh::setDebugFills(worldmesh::LineSource::LiquidView, {});
        worldmesh::setDebugLines(worldmesh::LineSource::LiquidView, {});
        blockshape::clear(blockshape::Source::LiquidView);
    }
    m_boxesDrawn = false;
    m_sent = false;
    m_lastSent = blockshape::Request{};
    m_cellCount = 0;
    m_faces.clear();
    m_lines.clear();
    m_lastScan = 0;
}

bool LiquidView::solid(const void* block)
{
    if (const auto found = m_solid.find(block); found != m_solid.end()) return found->second;
    bool blocksMotion = false, liquid = false;
    const bool value = blocks::materialFlags(block, blocksMotion, liquid) && blocksMotion && !liquid;
    m_solid.emplace(block, value);
    return value;
}

std::uint8_t LiquidView::sourceColorOf(const void* block)
{
    if (const auto found = m_sourceColor.find(block); found != m_sourceColor.end()) return found->second;
    std::uint8_t color = 0;
    char name[blocks::kStateTextBytes] = {};
    if (blocks::nameOfBlock(block, name, sizeof(name))) {
        const liquid::Kind kind = liquid::kindOfName(name);
        if (kind != liquid::Kind::None) {
            std::vector<structure::StateValue> states;
            if (blocks::typedStatesOfBlock(block, states) && liquid::isSource(liquid::depthOf(states))) {
                color = kind == liquid::Kind::Lava ? liquid::kLavaColor : liquid::kWaterColor;
            }
        }
    }
    m_sourceColor.emplace(block, color);
    return color;
}

void LiquidView::scan(int feetX, int feetY, int feetZ)
{
    const int range = m_range.load(std::memory_order_relaxed);
    const int vertical = m_vertical.load(std::memory_order_relaxed);
    const int bottom = feetY - vertical;
    const int count = 2 * vertical + 1;
    const int width = 2 * range + 1;
    std::vector<debugworld::ColumnCell> column(static_cast<std::size_t>(count));
    m_builder.reset(feetX - range, bottom, feetZ - range, width, count, width);
    std::size_t lava = 0;
    for (int dx = -range; dx <= range; ++dx) {
        for (int dz = -range; dz <= range; ++dz) {
            const int x = feetX + dx;
            const int z = feetZ + dz;
            if (!debugworld::readColumn(x, z, bottom, count, column.data())) continue;
            for (int i = 0; i < count; ++i) {
                const debugworld::ColumnCell& cell = column[static_cast<std::size_t>(i)];
                if (!cell.ok || cell.aboveTop || cell.block == nullptr) continue;
                const int y = bottom + i;
                m_builder.setBlock(x, y, z, cell.block, cell.extra);
                const void* source = cell.block;
                std::uint8_t color = sourceColorOf(cell.block);
                if (color == 0 && cell.extra != nullptr) {
                    color = sourceColorOf(cell.extra);
                    source = cell.extra;
                }
                if (color == 0) continue;
                m_builder.addCell(x, y, z, source, color);
                lava += color == liquid::kLavaColor ? 1 : 0;
            }
        }
    }
    m_cellCount = m_builder.cellCount();
    blockshape::Request request =
        m_builder.build(m_sendVersion + 1, m_generation, [this](const void* block) { return solid(block); });
    if (!m_sent || !blockshape::sameSections(request, m_lastSent)) {
        m_lastSent.version = request.version;
        m_lastSent.generation = request.generation;
        m_lastSent.sections.clear();
        for (const blockshape::Section& section : request.sections) {
            blockshape::Section light;
            light.cx = section.cx;
            light.cy = section.cy;
            light.cz = section.cz;
            light.signature = section.signature;
            m_lastSent.sections.push_back(light);
        }
        ++m_sendVersion;
        blockshape::submit(blockshape::Source::LiquidView, std::move(request));
        m_sent = true;
    }
    if (!m_summaryDone && m_cellCount != 0 && m_summaryLogs < kMaxSummaryLogs) {
        m_summaryDone = true;
        ++m_summaryLogs;
        log().info(L"LiquidView: first scan in this world: {} water sources, {} lava sources (range {} / vertical {}; "
                   L"logged once per world, {} of {})",
                   m_cellCount - lava, lava, range, vertical, m_summaryLogs, kMaxSummaryLogs);
    }
}

void LiquidView::publishBoxes()
{
    const float k = static_cast<float>(m_boxOpacity.load(std::memory_order_relaxed)) / 100.0F;
    std::vector<worldmesh::DebugFill> fills;
    std::vector<worldmesh::DebugLine> lines;
    if (k > 0.0F) {
        fills.reserve(m_faces.size());
        lines.reserve(m_lines.size());
        for (const shapegeom::Quad& quad : m_faces) {
            worldmesh::DebugFill fill{};
            for (int i = 0; i < 4; ++i) {
                for (int a = 0; a < 3; ++a) fill.p[i][a] = quad.p[i][a];
            }
            const float* const rgb = rgbOf(static_cast<std::uint8_t>(quad.tag));
            for (int c = 0; c < 3; ++c) fill.rgba[c] = 0.5F + (rgb[c] - 0.5F) * k;
            fill.rgba[3] = 1.0F;
            fills.push_back(fill);
        }
        for (const shapegeom::Edge& edge : m_lines) {
            worldmesh::DebugLine line{};
            std::copy_n(edge.a, 3, line.a);
            std::copy_n(edge.b, 3, line.b);
            const float* const rgb = rgbOf(static_cast<std::uint8_t>(edge.tag));
            std::copy_n(rgb, 3, line.rgba);
            line.rgba[3] = 1.0F;
            lines.push_back(line);
        }
    }
    worldmesh::setDebugFills(worldmesh::LineSource::LiquidView, std::move(fills));
    worldmesh::setDebugLines(worldmesh::LineSource::LiquidView, std::move(lines));
    m_boxesDrawn = true;
}

bool LiquidView::resolveLiquids()
{
    blocks::Table table;
    if (!blocks::resolve({"minecraft:lava", "minecraft:flowing_lava", "minecraft:water"}, table)) return false;
    const auto get = [&table](const char* name) -> const void* {
        const auto found = table.find(name);
        return found == table.end() ? nullptr : found->second;
    };
    const void* const lava = get("minecraft:lava");
    const void* const flowing = get("minecraft:flowing_lava");
    const void* const water = get("minecraft:water");
    const auto layerOf = Scanner::instance().addressAs<LayerOfFn>(Target::BlockRenderLayerOf);
    int waterLayer = -1;
    int lavaLayer = -1;
    if (lava == nullptr || water == nullptr || layerOf == nullptr || !callLayerOf(layerOf, water, waterLayer)
        || !callLayerOf(layerOf, lava, lavaLayer) || waterLayer < 0 || waterLayer >= 0x16) {
        m_lavaBroken = true;
        notice::failOnce("LiquidView.resolve",
                         std::format(L"LiquidView: could not read the lava blocks or the water render layer "
                                     L"(lava {} / water {} / water layer {}); Translucent lava is stopped",
                                     lava, water, waterLayer),
                         "LiquidView: Translucent lava stopped (the lava blocks could not be read)");
        return false;
    }
    g_lavaLegacy[0].store(readLegacy(lava), std::memory_order_relaxed);
    g_lavaLegacy[1].store(flowing != nullptr ? readLegacy(flowing) : nullptr, std::memory_order_relaxed);
    g_waterLayer.store(waterLayer, std::memory_order_relaxed);
    static int logged = 0;
    if (logged++ < 4) {
        log().info(L"LiquidView: lava is drawn in the water layer {} (its own layer {}; flowing lava {})", waterLayer,
                   lavaLayer, flowing != nullptr ? L"found" : L"missing");
    }
    return true;
}

void LiquidView::updateLava(std::uint64_t now)
{
    const bool want = wantsLavaHooks() && !m_lavaBroken;
    if (want && !m_lavaResolved) {
        m_lavaResolved = resolveLiquids();
        if (m_lavaResolved && m_appliedActive) m_rebuildAt = now + kRebuildDelayMs;
    }
    const bool active = want && m_lavaResolved;
    const int alpha = static_cast<int>(std::lround(m_lavaOpacity.load(std::memory_order_relaxed) * 255.0 / 100.0));
    g_lavaAlpha.store(alpha, std::memory_order_relaxed);
    g_active.store(active, std::memory_order_release);
    if (active != m_appliedActive || (active && alpha != m_appliedAlpha)) {
        m_appliedActive = active;
        m_appliedAlpha = alpha;
        m_rebuildAt = now + kRebuildDelayMs;
    }
    if (m_rebuildAt != 0 && now >= m_rebuildAt) {
        m_rebuildAt = 0;
        bool changed = false;
        const bool ok = DebugKeys::instance().rebuildChunkMeshes(changed);
        if (!ok || !changed) {
            notice::failOnce("LiquidView.rebuild",
                             std::format(L"LiquidView: could not make the game rebuild the chunks (smooth lighting {}); "
                                         L"lava changes show only in chunks rebuilt later",
                                         ok ? L"did not change" : L"could not be set"),
                             "LiquidView: chunks were not rebuilt; move away and back to see the lava change");
        }
    }
}

void LiquidView::onPlayerViewUpdate()
{
    const std::uint64_t now = GetTickCount64();
    if (m_unloadRebuild.load(std::memory_order_acquire)) {
        if (m_unloadDone.load()) return;
        bool changed = false;
        if (DebugKeys::instance().rebuildChunkMeshes(changed) && changed)
            m_unloadDone.store(true, std::memory_order_release);
        return;
    }
    const ShutdownGate::Guard update(m_viewGate);
    if (!update) return;
    const std::uint64_t generation = blockwrite::regionGeneration();
    if (generation != m_generation) {
        m_generation = generation;
        m_sourceColor.clear();
        m_solid.clear();
        m_summaryDone = false;
        clearBoxes();
        m_lavaResolved = false;
        g_lavaLegacy[0].store(nullptr, std::memory_order_relaxed);
        g_lavaLegacy[1].store(nullptr, std::memory_order_relaxed);
    }
    float x = 0.0F, y = 0.0F, z = 0.0F;
    if (!GameData::instance().playerBoxFeet(x, y, z)) {
        clearBoxes();
        return;
    }
    if (m_lavaHooked) updateLava(now);

    if (!enabled() || !m_boxes.load(std::memory_order_relaxed) || !boxesAvailable()) {
        clearBoxes();
        return;
    }
    if (now - m_lastScan >= kScanIntervalMs) {
        m_lastScan = now;
        scan(static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y)), static_cast<int>(std::floor(z)));
    }
    blockshape::Result result;
    if (blockshape::take(blockshape::Source::LiquidView, result) && result.version > m_shownVersion) {
        m_shownVersion = result.version;
        m_faces = std::move(result.quads);
        m_lines = std::move(result.lines);
        m_boxesDirty = true;
    }
    const int opacity = m_boxOpacity.load(std::memory_order_relaxed);
    if (m_boxesDirty || !m_boxesDrawn || opacity != m_drawnOpacity) {
        m_boxesDirty = false;
        m_drawnOpacity = opacity;
        publishBoxes();
    }
}

}
