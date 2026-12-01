#include "modules/RedstoneSignal.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/DebugScreenWorld.h"
#include "game/GameData.h"
#include "game/RedstoneSignalLogic.h"
#include "memory/Scanner.h"
#include "render/WorldMesh.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>

namespace tsukuyomi {

namespace {

constexpr float kTextRgba[4] = {1.0F, 85.0F / 255.0F, 85.0F / 255.0F, 1.0F};
constexpr float kBackRgba[4] = {0.0F, 0.0F, 0.0F, 0.25F};
constexpr float kTagSize = 0.9F;

std::uint64_t ticksNow()
{
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return static_cast<std::uint64_t>(value.QuadPart);
}

std::uint64_t ticksToMicros(std::uint64_t ticks)
{
    static const std::uint64_t frequency = [] {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return static_cast<std::uint64_t>(value.QuadPart);
    }();
    return frequency == 0 ? 0 : ticks * 1000000ULL / frequency;
}

}

RedstoneSignal& RedstoneSignal::instance()
{
    static RedstoneSignal module;
    return module;
}

bool RedstoneSignal::available() const
{
    const auto& scanner = Scanner::instance();
    return scanner.found(Target::PlayerView) && scanner.found(Target::BeRenderLoop) && worldmesh::worldTagsAvailable();
}

MenuItem RedstoneSignal::buildMenu()
{
    std::vector<MenuItem> children{enabledItem(), toggleKeyItem()};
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

void RedstoneSignal::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_range.store(std::clamp(Config::getInt(section, "range", kDefaultRange), kMinRange, kMaxRange),
                  std::memory_order_relaxed);
    m_vertical.store(std::clamp(Config::getInt(section, "vertical", kDefaultVertical), kMinVertical, kMaxVertical),
                     std::memory_order_relaxed);
}

void RedstoneSignal::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["range"] = m_range.load(std::memory_order_relaxed);
    section["vertical"] = m_vertical.load(std::memory_order_relaxed);
}

void RedstoneSignal::onEnabledChanged(bool enabled)
{
    if (!enabled) worldmesh::setWorldTags({}, worldmesh::TagSource::RedstoneSignal);
}

void RedstoneSignal::shutdown()
{
    worldmesh::setWorldTags({}, worldmesh::TagSource::RedstoneSignal);
}

void RedstoneSignal::clear()
{
    if (m_published) worldmesh::setWorldTags({}, worldmesh::TagSource::RedstoneSignal);
    m_published = false;
    m_cells.clear();
    m_nextColumn = 0;
    m_scanCells.clear();
    m_lastScan = 0;
}

int RedstoneSignal::signalOf(const void* block)
{
    if (const auto found = m_signal.find(block); found != m_signal.end()) return found->second;
    int signal = -1;
    std::vector<structure::StateValue> states;
    if (blocks::typedStatesOfBlock(block, states)) {
        signal = redstone::signalOf(states);
        m_signal.emplace(block, static_cast<std::int8_t>(signal));
    } else if (m_unreadLogs < kMaxUnreadLogs) {
        char name[blocks::kStateTextBytes] = {};
        if (blocks::nameOfBlock(block, name, sizeof(name))
            && (std::strstr(name, "redstone") != nullptr || std::strstr(name, "pressure_plate") != nullptr
                || std::strstr(name, "daylight") != nullptr)) {
            ++m_unreadLogs;
            log().warn(L"RedstoneSignal: could not read the states of {} (no number is shown on it; {} of {})",
                       std::wstring(name, name + std::strlen(name)), m_unreadLogs, kMaxUnreadLogs);
        }
    }
    return signal;
}

void RedstoneSignal::scan(int feetX, int feetY, int feetZ)
{
    const std::uint64_t started = ticksNow();
    if (m_nextColumn == 0) {
        m_centerX = feetX; m_centerY = feetY; m_centerZ = feetZ;
        m_scanRange = m_range.load(); m_scanVertical = m_vertical.load();
        m_scanCells.clear();
    }
    const int side = 2 * m_scanRange + 1;
    const int bottom = m_centerY - m_scanVertical, count = 2 * m_scanVertical + 1;
    std::vector<debugworld::ColumnCell> column(static_cast<std::size_t>(count));
    do {
        const int x = m_centerX + m_nextColumn / side - m_scanRange;
        const int z = m_centerZ + m_nextColumn % side - m_scanRange;
        ++m_nextColumn;
        if (!debugworld::readColumn(x, z, bottom, count, column.data())) continue;
        for (int i = 0; i < count; ++i) {
            const debugworld::ColumnCell& cell = column[static_cast<std::size_t>(i)];
            if (!cell.ok || cell.aboveTop || cell.block == nullptr) continue;
            const int signal = signalOf(cell.block);
            if (signal < 0) continue;
            m_scanCells.push_back({x, bottom + i, z, signal});
        }
    } while (m_nextColumn < side * side && ticksToMicros(ticksNow() - started) < 1500);
    if (m_nextColumn < side * side) return;
    m_nextColumn = 0;
    auto& cells = m_scanCells;
    if (cells != m_cells) {
        m_cells = std::move(cells);
        m_dirty = true;
    }
    if (!m_summaryDone && !m_cells.empty() && m_summaryLogs < kMaxSummaryLogs) {
        m_summaryDone = true;
        ++m_summaryLogs;
        int powered = 0;
        for (const Cell& cell : m_cells) powered += cell.signal > 0 ? 1 : 0;
        log().info(L"RedstoneSignal: first scan in this world: {} numbers ({} powered), {} kinds known "
                   L"(range {} / vertical {}; logged once per world, {} of {})",
                   m_cells.size(), powered, m_signal.size(), m_scanRange, m_scanVertical, m_summaryLogs, kMaxSummaryLogs);
    }
}

void RedstoneSignal::publish()
{
    std::vector<worldmesh::WorldTag> tags;
    tags.reserve(m_cells.size());
    for (const Cell& cell : m_cells) {
        worldmesh::WorldTag tag;
        tag.pos[0] = cell.x + 0.5;
        tag.pos[1] = cell.y + 0.5;
        tag.pos[2] = cell.z + 0.5;
        tag.text = std::to_string(cell.signal);
        std::copy_n(kTextRgba, 4, tag.textRgba);
        std::copy_n(kBackRgba, 4, tag.backRgba);
        tag.size = kTagSize;
        tag.fixedSize = true;
        tag.depthTested = true;
        tags.push_back(std::move(tag));
    }
    worldmesh::setWorldTags(std::move(tags), worldmesh::TagSource::RedstoneSignal);
    m_published = true;
}

void RedstoneSignal::onPlayerViewUpdate()
{
    if (!enabled()) {
        clear();
        return;
    }
    const std::uint64_t generation = blockwrite::regionGeneration();
    if (generation != m_generation) {
        m_generation = generation;
        m_signal.clear();
        m_summaryDone = false;
        clear();
    }
    float x = 0.0F, y = 0.0F, z = 0.0F;
    if (!GameData::instance().playerBoxFeet(x, y, z)) {
        clear();
        return;
    }
    const std::uint64_t now = GetTickCount64();
    if (m_nextColumn || now - m_lastScan >= kScanIntervalMs) {
        m_lastScan = now;
        scan(static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y)), static_cast<int>(std::floor(z)));
    }
    if (m_dirty || !m_published) {
        m_dirty = false;
        publish();
    }
}

}
