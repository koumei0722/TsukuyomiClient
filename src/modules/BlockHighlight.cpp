#include "modules/BlockHighlight.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "core/Strings.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/ClientChat.h"
#include "game/DebugScreenWorld.h"
#include "game/GameData.h"
#include "game/WaypointLogic.h"
#include "hooks/Detours.h"
#include "memory/Scanner.h"
#include "render/BlockShape.h"
#include "render/WorldMesh.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <mutex>
#include <utility>

namespace tsukuyomi {

namespace {

void toFloats(std::uint32_t rgb, float out[3])
{
    out[0] = static_cast<float>((rgb >> 16) & 0xFF) / 255.0F;
    out[1] = static_cast<float>((rgb >> 8) & 0xFF) / 255.0F;
    out[2] = static_cast<float>(rgb & 0xFF) / 255.0F;
}

}

BlockHighlight& BlockHighlight::instance()
{
    static BlockHighlight module;
    return module;
}

bool BlockHighlight::available() const
{
    const auto& scanner = Scanner::instance();
    return scanner.found(Target::PlayerView) && scanner.found(Target::BeRenderLoop)
           && scanner.found(Target::NameTagStage) && blockshape::available();
}

void BlockHighlight::listChangedLocked()
{
    m_listVersion.fetch_add(1, std::memory_order_acq_rel);
}

void BlockHighlight::setStatusLocked(std::vector<modtext::Text> text)
{
    m_status = std::move(text);
    m_statusAt = GetTickCount64();
}

MenuItem BlockHighlight::buildMenu()
{
    std::vector<MenuItem> children{enabledItem(), toggleKeyItem()};
    children.push_back(menu::number(
        L"Rainbow speed", [this] { return static_cast<float>(m_rainbowSpeed.load()); },
        [this](float value) {
            if (std::isfinite(value)) m_rainbowSpeed.store(std::clamp(static_cast<int>(std::lround(value)), 1, 10));
        },
        true, 1.0F, 10.0F));
    children.push_back(menu::number(
        L"Box opacity", [this] { return static_cast<float>(m_opacity.load()); },
        [this](float value) {
            if (std::isfinite(value)) m_opacity.store(std::clamp(static_cast<int>(std::lround(value)), 0, 100));
        },
        true, 0.0F, 100.0F));
    children.push_back(menu::number(
        L"Range", [this] { return static_cast<float>(m_range.load()); },
        [this](float value) {
            if (std::isfinite(value)) m_range.store(std::clamp(static_cast<int>(std::lround(value)), kMinRange, kMaxRange));
        },
        true, static_cast<float>(kMinRange), static_cast<float>(kMaxRange)));
    children.push_back(menu::number(
        L"Vertical range", [this] { return static_cast<float>(m_vertical.load()); },
        [this](float value) {
            if (std::isfinite(value)) {
                m_vertical.store(std::clamp(static_cast<int>(std::lround(value)), kMinVertical, kMaxVertical));
            }
        },
        true, static_cast<float>(kMinVertical), static_cast<float>(kMaxVertical)));
    auto item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void BlockHighlight::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    std::vector<highlight::Entry> entries;
    const auto it = section.find("entries");
    if (it == section.end() || !highlight::fromJson(*it, entries)) entries.clear();
    {
        std::lock_guard lock(m_lock);
        m_entries = std::move(entries);
        if (highlight::indexOf(m_entries, m_editing) < 0) m_editing.clear();
        listChangedLocked();
    }
    m_rainbowSpeed.store(std::clamp(Config::getInt(section, "rainbowSpeed", kDefaultRainbowSpeed), 1, 10));
    m_opacity.store(std::clamp(Config::getInt(section, "boxOpacity", kDefaultOpacity), 0, 100));
    m_range.store(std::clamp(Config::getInt(section, "range", kDefaultRange), kMinRange, kMaxRange));
    m_vertical.store(std::clamp(Config::getInt(section, "vertical", kDefaultVertical), kMinVertical, kMaxVertical));
}

void BlockHighlight::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    {
        std::lock_guard lock(m_lock);
        section["entries"] = highlight::toJson(m_entries);
    }
    for (const char* stale : {"blocks", "color", "rainbow"}) section.erase(stale);
    section["rainbowSpeed"] = m_rainbowSpeed.load();
    section["boxOpacity"] = m_opacity.load();
    section["range"] = m_range.load();
    section["vertical"] = m_vertical.load();
}

void BlockHighlight::onEnabledChanged(bool enabled)
{
    if (!enabled) {
        worldmesh::setDebugFills(worldmesh::LineSource::BlockHighlight, {});
        worldmesh::setDebugLines(worldmesh::LineSource::BlockHighlight, {});
        blockshape::clear(blockshape::Source::BlockHighlight);
    }
}

void BlockHighlight::shutdown()
{
    worldmesh::setDebugFills(worldmesh::LineSource::BlockHighlight, {});
    worldmesh::setDebugLines(worldmesh::LineSource::BlockHighlight, {});
    blockshape::clear(blockshape::Source::BlockHighlight);
}

void BlockHighlight::clearBoxes()
{
    if (m_drawn || m_sent) {
        worldmesh::setDebugFills(worldmesh::LineSource::BlockHighlight, {});
        worldmesh::setDebugLines(worldmesh::LineSource::BlockHighlight, {});
        blockshape::clear(blockshape::Source::BlockHighlight);
    }
    m_drawn = false;
    m_sent = false;
    m_lastSent = blockshape::Request{};
    m_cellCount = 0;
    m_faces.clear();
    m_lines.clear();
    m_lastScan = 0;
    m_column = 0;
}

void BlockHighlight::addLookedAtBlock()
{
    constexpr std::size_t kHitKind = 0x18;
    constexpr std::size_t kHitBlockPos = 0x20;
    unsigned char hit[hooks::kHitResultBytes]{};
    std::int32_t kind = -1;
    std::int32_t pos[3]{};
    char name[blocks::kStateTextBytes] = {};
    debugworld::ColumnCell cell;
    bool found = false;
    if (hooks::readHitResult(hit)) {
        std::memcpy(&kind, hit + kHitKind, sizeof(kind));
        std::memcpy(pos, hit + kHitBlockPos, sizeof(pos));
        found = kind == 0 && debugworld::readColumn(pos[0], pos[2], pos[1], 1, &cell) && cell.ok && cell.block != nullptr &&
                blocks::nameOfBlock(cell.block, name, sizeof(name));
    }
    std::lock_guard lock(m_lock);
    if (!found) {
        setStatusLocked({{"tsukuyomi.page.blockHighlight.notLooking", "Not looking at a block", {}}});
        return;
    }
    const highlight::AddResult result = highlight::addEntries(m_entries, name, m_draftRainbow, m_draftRgb);
    if (!result.added.empty()) {
        setStatusLocked({{"tsukuyomi.page.blockHighlight.added", "Added %s", {result.added.front()}}});
        listChangedLocked();
    } else if (!result.duplicates.empty()) {
        setStatusLocked({{"tsukuyomi.page.blockHighlight.alreadyInList", "%s is already in the list", {result.duplicates.front()}}});
    } else {
        setStatusLocked({{"tsukuyomi.page.blockHighlight.couldNotAdd", "Could not add %s (the list holds up to %s)",
                          {name, std::to_string(highlight::kMaxEntries)}}});
    }
}

std::uint8_t BlockHighlight::entryOf(const void* block)
{
    if (const auto found = m_entryOf.find(block); found != m_entryOf.end()) return found->second;
    std::uint8_t entry = 0;
    char name[blocks::kStateTextBytes] = {};
    if (blocks::nameOfBlock(block, name, sizeof(name))) {
        const int index = highlight::indexOf(m_active, name);
        if (index >= 0) entry = static_cast<std::uint8_t>(index + 1);
    }
    m_entryOf.emplace(block, entry);
    return entry;
}

bool BlockHighlight::solid(const void* block)
{
    if (const auto found = m_solid.find(block); found != m_solid.end()) return found->second;
    bool blocksMotion = false, liquid = false;
    const bool value = blocks::materialFlags(block, blocksMotion, liquid) && blocksMotion && !liquid;
    m_solid.emplace(block, value);
    return value;
}

const void* BlockHighlight::standIn()
{
    if (m_standInTried) return m_standIn;
    m_standInTried = true;
    blocks::Table table;
    if (blocks::resolve({"minecraft:stone"}, table)) {
        const auto found = table.find("minecraft:stone");
        if (found != table.end()) m_standIn = found->second;
    }
    if (m_standIn == nullptr) {
        log().warn(L"BlockHighlight: minecraft:stone was not found; the boxes are drawn with this module's own face culling "
                   L"(logged once per world)");
    }
    return m_standIn;
}

void BlockHighlight::scan(int feetX, int feetY, int feetZ)
{
    if (m_column == 0) {
        m_scanX = feetX;
        m_scanY = feetY;
        m_scanZ = feetZ;
        m_scanRange = m_range.load();
        m_scanVertical = m_vertical.load();
        m_builder.setCubes(true, standIn());
        m_builder.reset(feetX - m_scanRange, feetY - m_scanVertical, feetZ - m_scanRange,
                        2 * m_scanRange + 1, 2 * m_scanVertical + 1, 2 * m_scanRange + 1);
    }
    const int range = m_scanRange, vertical = m_scanVertical;
    const int width = 2 * range + 1, count = 2 * vertical + 1, bottom = m_scanY - vertical;
    std::vector<debugworld::ColumnCell> column(static_cast<std::size_t>(count));
    const int end = std::min(width * width, m_column + 128);
    for (; m_column < end; ++m_column) {
        const int dx = m_column / width - range, dz = m_column % width - range;
        const int x = m_scanX + dx;
        const int z = m_scanZ + dz;
        if (!debugworld::readColumn(x, z, bottom, count, column.data())) continue;
        for (int i = 0; i < count; ++i) {
            const debugworld::ColumnCell& cell = column[static_cast<std::size_t>(i)];
            if (!cell.ok || cell.aboveTop || cell.block == nullptr) continue;
            const int y = bottom + i;
            m_builder.setBlock(x, y, z, cell.block, cell.extra);
            if (const std::uint8_t entry = entryOf(cell.block); entry != 0) {
                m_builder.addCell(x, y, z, cell.block, entry);
            } else if (cell.extra != nullptr) {
                if (const std::uint8_t extra = entryOf(cell.extra); extra != 0) m_builder.addCell(x, y, z, cell.extra, extra);
            }
        }
    }
    if (m_column < width * width) return;
    m_column = 0;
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
        blockshape::submit(blockshape::Source::BlockHighlight, std::move(request));
        m_sent = true;
    }
    if (!m_summaryDone && m_cellCount != 0 && m_summaryLogs < kMaxSummaryLogs) {
        m_summaryDone = true;
        ++m_summaryLogs;
        log().info(L"BlockHighlight: first scan in this world: {} blocks of {} ids (range {} / vertical {}; logged once "
                   L"per world, {} of {})",
                   m_cellCount, m_active.size(), range, vertical, m_summaryLogs, kMaxSummaryLogs);
    }
}

void BlockHighlight::colorOf(std::uint8_t entry, std::uint64_t now, float rgb[3]) const
{
    std::uint32_t value = kDefaultRgb;
    if (entry >= 1 && entry <= m_active.size()) {
        const highlight::Entry& e = m_active[entry - 1u];
        value = e.rainbow ? highlight::rainbowRgb(now, m_rainbowSpeed.load(std::memory_order_relaxed)) : e.rgb;
    }
    toFloats(value, rgb);
}

void BlockHighlight::publish(std::uint64_t now)
{
    const float k = static_cast<float>(m_opacity.load(std::memory_order_relaxed)) / 100.0F;
    std::vector<worldmesh::DebugFill> fills;
    std::vector<worldmesh::DebugLine> lines;
    if (k > 0.0F) {
        fills.reserve(m_faces.size());
        lines.reserve(m_lines.size());
        std::vector<std::array<float, 3>> palette(m_active.size() + 1);
        for (std::size_t i = 0; i < palette.size(); ++i) colorOf(static_cast<std::uint8_t>(i), now, palette[i].data());
        for (const shapegeom::Quad& face : m_faces) {
            if (face.tag >= palette.size()) continue;
            worldmesh::DebugFill fill{};
            for (int i = 0; i < 4; ++i) {
                for (int a = 0; a < 3; ++a) fill.p[i][a] = face.p[i][a];
            }
            const auto& rgb = palette[face.tag];
            for (int c = 0; c < 3; ++c) fill.rgba[c] = 0.5F + (rgb[c] - 0.5F) * k;
            fill.rgba[3] = 1.0F;
            fills.push_back(fill);
        }
        for (const shapegeom::Edge& edge : m_lines) {
            if (edge.tag >= palette.size()) continue;
            worldmesh::DebugLine line{};
            std::copy_n(edge.a, 3, line.a);
            std::copy_n(edge.b, 3, line.b);
            const auto& rgb = palette[edge.tag];
            std::copy_n(rgb.data(), 3, line.rgba);
            line.rgba[3] = 1.0F;
            lines.push_back(line);
        }
    }
    worldmesh::setDebugFills(worldmesh::LineSource::BlockHighlight, std::move(fills));
    worldmesh::setDebugLines(worldmesh::LineSource::BlockHighlight, std::move(lines));
    m_drawn = true;
    m_lastPublish = now;
}

void BlockHighlight::onPlayerViewUpdate()
{
    const std::uint64_t now = GetTickCount64();
    const std::uint64_t generation = blockwrite::regionGeneration();
    if (generation != m_generation) {
        m_generation = generation;
        m_entryOf.clear();
        m_solid.clear();
        m_standIn = nullptr;
        m_standInTried = false;
        m_summaryDone = false;
        clearBoxes();
    }
    if (m_lookRequested.exchange(false, std::memory_order_acq_rel)) addLookedAtBlock();
    const std::uint64_t version = m_listVersion.load(std::memory_order_acquire);
    if (version != m_activeVersion) {
        m_activeVersion = version;
        std::vector<highlight::Entry> active;
        {
            std::lock_guard lock(m_lock);
            active = highlight::enabledOnly(m_entries);
        }
        if (highlight::sameIds(active, m_active)) {
            m_active = std::move(active);
            m_drawn = false;
        } else {
            m_active = std::move(active);
            m_entryOf.clear();
            m_summaryDone = false;
            clearBoxes();
        }
    }
    float x = 0.0F, y = 0.0F, z = 0.0F;
    if (!enabled() || m_active.empty() || !available() || !GameData::instance().playerBoxFeet(x, y, z)) {
        clearBoxes();
        return;
    }
    if (m_column != 0 || now - m_lastScan >= kScanIntervalMs) {
        m_lastScan = now;
        scan(static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y)), static_cast<int>(std::floor(z)));
    }
    blockshape::Result result;
    if (blockshape::take(blockshape::Source::BlockHighlight, result) && result.version > m_shownVersion) {
        m_shownVersion = result.version;
        m_faces = std::move(result.quads);
        m_lines = std::move(result.lines);
        m_drawn = false;
    }
    const bool rainbowUsed =
        std::any_of(m_active.begin(), m_active.end(), [](const highlight::Entry& e) { return e.rainbow; });
    const int opacity = m_opacity.load(std::memory_order_relaxed);
    const bool hasShapes = !m_faces.empty() || !m_lines.empty();
    if (!m_drawn || opacity != m_drawnOpacity ||
        (rainbowUsed && opacity > 0 && hasShapes && now - m_lastPublish >= kRainbowIntervalMs)) {
        m_drawnOpacity = opacity;
        publish(now);
    }
}

}
