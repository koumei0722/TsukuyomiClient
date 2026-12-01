#include <atomic>
#include "game/ModText.h"
#include "modules/Waypoints.h"
#include "modules/ClickGui.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "core/Paths.h"
#include "core/Strings.h"
#include "game/BlockWrite.h"
#include "game/DebugScreenWorld.h"
#include "game/GameData.h"
#include "game/UiProbe.h"
#include "game/WorldIdentity.h"
#include "game/RejoinLogic.h"
#include "hooks/Detours.h"
#include "input/Foreground.h"
#include "render/WorldMesh.h"

#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <format>
#include <fstream>

namespace tsukuyomi {
namespace {
bool playerBlockPos(int& outX, int& outY, int& outZ, float* position = nullptr)
{
    float fx = 0, fy = 0, fz = 0;
    const bool ok = GameData::instance().playerBoxFeet(fx, fy, fz);
    const float x = fx, y = fy, z = fz;
    if (!ok || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)
        || std::fabs(x) > 30000000 || std::fabs(y) > 30000000 || std::fabs(z) > 30000000) return false;
    outX = static_cast<int>(std::floor(x)); outY = static_cast<int>(std::floor(y)); outZ = static_cast<int>(std::floor(z));
    if (position) { position[0] = x; position[1] = y; position[2] = z; }
    return true;
}
bool blank(std::wstring_view text)
{
    return std::all_of(text.begin(), text.end(), [](wchar_t c) { return std::iswspace(c) != 0; });
}
}

Waypoints& Waypoints::instance() { static Waypoints module; return module; }
bool Waypoints::available() const { return worldmesh::worldTagsAvailable(); }

void Waypoints::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    std::lock_guard lock(m_mutex);
    m_addKey.set(readConfigKeys(section, "addKeys"));
    m_showDistance = Config::getBool(section, "showDistance", true);
    m_showOtherDimension = Config::getBool(section, "showOtherDimension", true);
    const float size = Config::getFloat(section, "labelSize", kDefaultLabelSize);
    m_labelSize = std::isfinite(size) ? std::clamp(size, 0.25F, 4.0F) : kDefaultLabelSize;
    ++m_revision;
}
void Waypoints::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    std::lock_guard lock(m_mutex);
    section["addKeys"] = m_addKey.combo(); section["showDistance"] = m_showDistance; section["labelSize"] = m_labelSize;
    section["showOtherDimension"] = m_showOtherDimension;
}
void Waypoints::onScansReady()
{
    if (!available()) { do {
        static std::atomic_bool nbTold{false};
        if (!nbTold.exchange(true)) {
            notice::failOnce("Waypoints.notice73", L"Waypoints: unavailable (world tags not ready)", "Waypoints: unavailable (world tags not ready)");
        }
    } while (false); return; }
    log().info(L"Waypoints: ready");
}
MenuItem Waypoints::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem()); children.push_back(toggleKeyItem());
    auto key = menu::keybind(L"Add key", [this] { return m_addKey.combo(); },
        [this](std::vector<int> combo) { m_addKey.set(std::move(combo)); });
    bindPad(key, m_addKey); children.push_back(std::move(key));
    children.push_back(menu::toggle(L"Show distance", [this] { std::lock_guard lock(m_mutex); return m_showDistance; },
        [this] { std::lock_guard lock(m_mutex); m_showDistance = !m_showDistance; ++m_revision; }));
    children.push_back(menu::toggle(L"Show other dimension", [this] { std::lock_guard lock(m_mutex); return m_showOtherDimension; },
        [this] { std::lock_guard lock(m_mutex); m_showOtherDimension = !m_showOtherDimension; ++m_revision; }));
    children.push_back(menu::number(L"Label size", [this] { std::lock_guard lock(m_mutex); return m_labelSize; },
        [this](float size) { if (!std::isfinite(size)) return; std::lock_guard lock(m_mutex); m_labelSize = std::clamp(size, 0.25F, 4.0F); ++m_revision; }, false, 0.25F, 4.0F));
    children.push_back(menu::text(L"Name", [this] { std::lock_guard lock(m_mutex); return toUtf16(m_draft.name); },
        [this](std::wstring text) { if (blank(text)) return; std::lock_guard lock(m_mutex); m_draft.name = toUtf8(text); }, TextInputKind::FreeText));
    children.push_back(menu::text(L"Color", [this] { std::lock_guard lock(m_mutex); return toUtf16(waypoints::formatColor(m_draft.rgb).substr(1)); },
        [this](std::wstring text) { std::uint32_t rgb = 0; if (!waypoints::parseColor(toUtf8(text), rgb)) return; std::lock_guard lock(m_mutex); m_draft.rgb = rgb; }, TextInputKind::FreeText));
    constexpr const wchar_t* labels[]{L"X", L"Y", L"Z"};
    for (int axis = 0; axis < 3; ++axis) {
        children.push_back(menu::text(labels[axis], [this, axis] {
            std::lock_guard lock(m_mutex); return std::to_wstring(axis == 0 ? m_draft.x : axis == 1 ? m_draft.y : m_draft.z);
        }, [this, axis](std::wstring text) {
            int coordinate = 0; if (!waypoints::parseCoordinate(toUtf8(text), coordinate)) return;
            std::lock_guard lock(m_mutex); (axis == 0 ? m_draft.x : axis == 1 ? m_draft.y : m_draft.z) = coordinate;
        }));
    }
    for (std::size_t i = 6; i < children.size(); ++i) { children[i].onPage = true; children[i].pageTab = kPageTab; }
    auto item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); }; item.isOn = [this] { return enabled(); };
    return item;
}
void Waypoints::onEnabledChanged(bool value)
{
    std::lock_guard lock(m_mutex);
    ++m_revision;
    if (!value) { m_openRequested.store(false); worldmesh::setWorldTags({}); }
}
void Waypoints::changedLocked() { m_dirtyAt = GetTickCount64(); ++m_revision; }

bool Waypoints::writeWorldLocked(const std::string& key, const std::vector<waypoints::Waypoint>& list, bool blocked)
{
    if (blocked) return false;
    const auto dir = paths::dataDir() / "waypoints";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const auto path = dir / (key + ".json"), temp = dir / (key + ".json.tmp");
    bool ok = false;
    if (!ec) {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (out) { out << waypoints::toJson(list).dump(2); out.flush(); out.close(); ok = out.good() && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE; }
    }
    if (!ok) notice::failOnce("Waypoints.write", L"Waypoints: could not save waypoints; the original file was kept.", "Could not save waypoints; the original file was preserved.");
    return ok;
}
bool Waypoints::saveWorldLocked()
{
    m_saveAttemptAt = GetTickCount64();
    if (!m_worldKey.empty() && m_dirtyAt && !m_worldWriteBlocked) {
        m_unsaved[m_worldKey] = {m_list, false};
    }
    for (auto it = m_unsaved.begin(); it != m_unsaved.end();) {
        if (writeWorldLocked(it->first, it->second.list, it->second.blocked)) {
            if (it->first == m_worldKey) m_dirtyAt = 0;
            it = m_unsaved.erase(it);
        } else ++it;
    }
    return m_unsaved.empty() && (!m_dirtyAt || !m_worldKey.empty());
}
void Waypoints::leaveWorldLocked()
{
    if (!m_inWorld) return;
    saveWorldLocked();
    m_list.clear(); m_worldKey.clear(); m_dimension.clear(); m_worldIndex.reset();
    m_inWorld = false; m_worldWriteBlocked = false; m_dirtyAt = 0; m_identityResolveAt = 0;
    m_openRequested.store(false); ++m_revision;
    worldmesh::setWorldTags({});
}
void Waypoints::syncWorld()
{
    const auto identity = worldidentity::snapshot();
    const auto now = GetTickCount64();
    bool integrated = GameData::instance().integratedServer();
    if (m_inWorld && identity.entry == m_worldEntry && !m_worldKey.empty()) integrated = m_integrated;
    const bool sameEntry = m_inWorld && identity.entry == m_worldEntry;
    if (!sameEntry) { m_identityResolveAt = now + 2000; m_worldIndex.reset(); }
    if (integrated && !identity.received) m_worldIndex.update(now, identity.entry);
    auto key = sameEntry && !m_worldKey.empty() ? m_worldKey
        : worldidentity::worldKey(identity.received, integrated, identity.levelId, identity.name,
            toUtf8(m_worldIndex.folderName()), integrated ? std::string{} : rejoin::readConnectionUrl(hooks::gameClientInstance()));
    if (!integrated && now < m_identityResolveAt) key.clear();
    if (key.empty() && !integrated && now >= m_identityResolveAt)
        notice::failOnce("Waypoints.unsavedWorld", L"Waypoints: waypoints on this server are not saved (rejoin after loading Tsukuyomi to choose a save location).",
            "Waypoints here are not saved. Rejoin after loading Tsukuyomi to choose a save location.");
    if (sameEntry && key == m_worldKey) return;
    saveWorldLocked();
    auto pending = sameEntry && m_worldKey.empty() ? std::move(m_list) : std::vector<waypoints::Waypoint>{};
    m_list.clear(); m_dirtyAt = 0; m_saveAttemptAt = 0; m_worldWriteBlocked = false;
    m_inWorld = true; m_worldEntry = identity.entry; m_worldKey = key; m_integrated = integrated;
    if (!sameEntry) { m_dimension.clear(); m_lastAddedName.clear(); }
    if (const auto unsaved = m_unsaved.find(key); unsaved != m_unsaved.end()) {
        m_list = unsaved->second.list;
        m_worldWriteBlocked = unsaved->second.blocked;
        m_dirtyAt = now;
    } else if (!key.empty()) {
        const auto path = paths::dataDir() / "waypoints" / (key + ".json");
        std::error_code ec;
        if (std::filesystem::exists(path, ec) || ec) {
            std::ifstream in(path, std::ios::binary);
            const auto json = tsukuyomi::Json::parse(in, nullptr, false);
            if (json.is_discarded() || !waypoints::fromJson(json, m_list)) {
                m_list.clear(); in.close();
                auto bad = path;
                const auto stamp = std::chrono::system_clock::now().time_since_epoch();
                bad += L".bad-" + std::to_wstring(std::chrono::duration_cast<std::chrono::milliseconds>(stamp).count());
                std::filesystem::rename(path, bad, ec); m_worldWriteBlocked = static_cast<bool>(ec);
                notice::failOnce("Waypoints.read", L"Waypoints: cannot read the JSON; the original file was moved aside and the list starts empty.", "Could not read waypoints; the original file was preserved.");
            }
        }
    }
    if (!pending.empty()) { m_list.insert(m_list.end(), pending.begin(), pending.end()); m_dirtyAt = now; }
    ++m_revision;
}

void Waypoints::onUpdate()
{
    if (m_addKey.triggered() && input::isInGameplay() && enabled()) m_openRequested.store(true);
    std::lock_guard lock(m_mutex);
    if (m_stopping) return;
    if (GameData::instance().viewLost(GameData::kViewGoneFrames, 2000) && blockwrite::renderRegion() == nullptr) leaveWorldLocked();
    const auto now = GetTickCount64();
    if (((m_dirtyAt && now - m_dirtyAt >= 1000) || !m_unsaved.empty()) && now - m_saveAttemptAt >= 1000) saveWorldLocked();
}
void Waypoints::onPlayerViewUpdate()
{
    bool open = false;
    {
        std::lock_guard lock(m_mutex);
        if (m_stopping) return;
        syncWorld();
        int x = 0, y = 0, z = 0;
        const bool hasPosition = playerBlockPos(x, y, z, m_playerPos);
        int minY = 0, maxY = 0;
        if (hasPosition && debugworld::worldHeightAt(x, z, minY, maxY)) {
            const auto dimension = waypoints::dimensionName(minY, maxY);
            if (m_dimension != dimension) { m_dimension = dimension; ++m_revision; }
        } else if (!m_dimension.empty()) { m_dimension.clear(); ++m_revision; }
        if (m_openRequested.exchange(false) && enabled() && hasPosition) {
            open = true;
        }
        publishTagsLocked();
    }
    if (open) prepareDraft();
    if (open && !(ClickGui::instance().enabled() ? ClickGui::instance().openPage("Waypoints") : (ClickGui::instance().available() && uiprobe::openWaypointPage()))) {
        static bool told = false;
        if (!told) { told = true; do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("Waypoints.failure246", L"Waypoints: the page could not be opened (not ready or throttled)", "Waypoints: the page could not be opened (not ready or throttled)");
            }
        } while (false); }
    }
}
std::vector<std::size_t> Waypoints::dimensionRowsLocked() const
{
    std::vector<std::size_t> rows;
    for (std::size_t i = 0; i < m_list.size(); ++i) if (m_list[i].dimension == m_dimension) rows.push_back(i);
    return rows;
}
std::vector<Waypoints::Shown> Waypoints::shownLocked() const
{
    std::vector<Shown> shown;
    if (!m_inWorld || m_dimension.empty()) return shown;
    const bool overworld = m_dimension == "overworld", nether = m_dimension == "nether";
    const char* const other = overworld ? "nether" : nether ? "overworld" : nullptr;
    for (const auto& w : m_list) {
        if (!w.visible) continue;
        Shown one{&w, w.x + 0.5, w.y + 0.5, w.z + 0.5, false};
        if (w.dimension != m_dimension) {
            if (!m_showOtherDimension || other == nullptr || w.dimension != other) continue;
            const double k = overworld ? 8.0 : 1.0 / 8.0;
            one.x *= k; one.z *= k; one.foreign = true;
        }
        shown.push_back(one);
    }
    return shown;
}
void Waypoints::publishTagsLocked()
{
    if (m_publishedRevision == m_revision) return;
    std::vector<worldmesh::WorldTag> tags;
    if (enabled()) for (const auto& one : shownLocked()) {
        const auto& w = *one.waypoint;
        worldmesh::WorldTag label;
        label.pos[0] = one.x; label.pos[1] = one.y; label.pos[2] = one.z;
        label.text = w.name; std::fill(std::begin(label.textRgba), std::end(label.textRgba), 1.0F);
        if (one.foreign) {
            const bool fromNether = w.dimension == "nether";
            label.text += fromNether ? modtext::text("tsukuyomi.hud.waypoints.netherSuffix", " (Nether)")
                                     : modtext::text("tsukuyomi.hud.waypoints.overworldSuffix", " (Overworld)");
            label.textRgba[0] = fromNether ? 1.0F : 0.62F; label.textRgba[1] = fromNether ? 0.62F : 1.0F;
            label.textRgba[2] = fromNether ? 0.5F : 0.66F;
        }
        label.backRgba[3] = 0.25F; label.size = m_labelSize; label.lift = kLabelLift; label.appendDistance = m_showDistance;
        tags.push_back(label);
        worldmesh::WorldTag mark;
        mark.pos[0] = one.x; mark.pos[1] = one.y; mark.pos[2] = one.z; mark.size = m_labelSize;
        mark.backRgba[0] = static_cast<float>((w.rgb >> 16) & 255) / 255.0F;
        mark.backRgba[1] = static_cast<float>((w.rgb >> 8) & 255) / 255.0F;
        mark.backRgba[2] = static_cast<float>(w.rgb & 255) / 255.0F;
        mark.backRgba[3] = 1.0F; mark.lift = kMarkerLift;
        mark.marker = one.foreign ? worldmesh::WorldTag::Marker::Hollow : worldmesh::WorldTag::Marker::Diamond;
        tags.push_back(std::move(mark));
    }
    worldmesh::setWorldTags(std::move(tags)); m_publishedRevision = m_revision;
}
std::vector<Waypoints::MapPoint> Waypoints::mapPoints()
{
    std::lock_guard lock(m_mutex);
    std::vector<MapPoint> points;
    if (!enabled()) return points;
    for (const auto& one : shownLocked()) points.push_back({one.waypoint->name, one.x, one.z, one.waypoint->rgb, one.foreign});
    return points;
}
bool Waypoints::addAt(int x, int y, int z, std::string& name)
{
    std::lock_guard lock(m_mutex);
    if (m_stopping || !m_inWorld || m_dimension.empty()) return false;
    auto w = m_draft;
    w.name = waypoints::defaultName(m_list); w.x = x; w.y = y; w.z = z; w.dimension = m_dimension; w.visible = true;
    name = w.name;
    m_list.push_back(std::move(w));
    if (m_draft.name.empty() || m_draft.name == name || m_draft.name == m_lastAddedName) m_draft.name = waypoints::defaultName(m_list);
    changedLocked(); publishTagsLocked();
    return true;
}
void Waypoints::toggleRow(std::size_t row)
{
    std::lock_guard lock(m_mutex);
    if (m_stopping || !m_inWorld) return;
    const auto rows = dimensionRowsLocked();
    if (row >= rows.size()) return;
    m_list[rows[row]].visible = !m_list[rows[row]].visible;
    changedLocked();
    publishTagsLocked();
}

void Waypoints::removeRow(std::size_t row)
{
    std::lock_guard lock(m_mutex);
    if (m_stopping || !m_inWorld) return;
    const auto rows = dimensionRowsLocked();
    if (row >= rows.size()) return;
    m_list.erase(m_list.begin() + static_cast<std::ptrdiff_t>(rows[row]));
    changedLocked();
    publishTagsLocked();
}

void Waypoints::pageAction(int op)
{
    std::lock_guard lock(m_mutex);
    if (m_stopping || !m_inWorld) return;
    if (op == 0 && !m_dimension.empty()) {
        auto w = m_draft;
        if (w.name.empty()) w.name = waypoints::defaultName(m_list);
        w.dimension = m_dimension; w.visible = true; m_lastAddedName = w.name; m_list.push_back(std::move(w));
        m_draft.name = waypoints::defaultName(m_list); changedLocked();
    } else if (op == 1) {
        if (!playerBlockPos(m_draft.x, m_draft.y, m_draft.z)) { do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("Waypoints.position", L"Waypoints: coordinates were not changed because the player box feet could not be read.", "Waypoints: coordinates were not changed because the player box feet could not be read.");
            }
        } while (false); return; }
    } else if (op >= 100 && op < 116) {
        std::size_t count = 0; const auto* colors = waypoints::palette(count); m_draft.rgb = colors[op - 100].rgb;
    } else if (op >= 1000) {
        const bool remove = op >= 2000;
        const auto n = static_cast<std::size_t>(op - (remove ? 2000 : 1000));
        const auto rows = dimensionRowsLocked();
        if (remove && static_cast<std::size_t>(op - 1000) < rows.size()) {
            notice::failOnce("Waypoints.ambiguous", L"Waypoints: the selected action is ambiguous.", "Waypoint unchanged: ambiguous menu action.");
            return;
        }
        if (n < rows.size()) {
            if (remove) m_list.erase(m_list.begin() + static_cast<std::ptrdiff_t>(rows[n]));
            else m_list[rows[n]].visible = !m_list[rows[n]].visible;
            changedLocked();
        }
    }
    publishTagsLocked();
}
bool Waypoints::playerBlock(int& x, int& y, int& z) const { return playerBlockPos(x, y, z); }
void Waypoints::prepareDraft()
{
    std::lock_guard lock(m_mutex);
    if (m_stopping) return;
    if (!playerBlockPos(m_draft.x, m_draft.y, m_draft.z)) { do {
        static std::atomic_bool nbFixedTold{false};
        if (!nbFixedTold.exchange(true)) {
            notice::failOnce("Waypoints.position", L"Waypoints: coordinates were not changed because the player box feet could not be read.", "Waypoints: coordinates were not changed because the player box feet could not be read.");
        }
    } while (false); return; }
    if (m_draft.name.empty() || m_draft.name == m_lastAddedName) m_draft.name = waypoints::defaultName(m_list);
}
std::vector<Waypoints::GuiRow> Waypoints::guiRows()
{
    std::lock_guard lock(m_mutex);
    std::vector<GuiRow> rows;
    for (auto i : dimensionRowsLocked()) {
        const auto& w = m_list[i];
        const double dx = w.x + 0.5 - m_playerPos[0], dy = w.y + 0.5 - m_playerPos[1], dz = w.z + 0.5 - m_playerPos[2];
        rows.push_back({w.name, w.x, w.y, w.z, static_cast<int>(std::round(std::sqrt(dx * dx + dy * dy + dz * dz))), w.rgb, w.visible});
    }
    return rows;
}
std::vector<Waypoints::PageRow> Waypoints::pageRows()
{
    std::lock_guard lock(m_mutex);
    std::vector<PageRow> rows;
    for (auto i : dimensionRowsLocked()) {
        const auto& w = m_list[i];
        const double dx = w.x + 0.5 - m_playerPos[0], dy = w.y + 0.5 - m_playerPos[1], dz = w.z + 0.5 - m_playerPos[2];
        rows.push_back({std::format("{}  ({}, {}, {})  {:.0f}m", w.name, w.x, w.y, w.z, std::round(std::sqrt(dx * dx + dy * dy + dz * dz))), w.visible});
    }
    return rows;
}
std::uint32_t Waypoints::draftColor() { std::lock_guard lock(m_mutex); return m_draft.rgb; }
std::string Waypoints::currentDimension() { std::lock_guard lock(m_mutex); return m_dimension; }
bool Waypoints::hasWorld() { std::lock_guard lock(m_mutex); return !m_worldKey.empty(); }
std::string Waypoints::worldKey() { std::lock_guard lock(m_mutex); return m_worldKey; }
void Waypoints::shutdown()
{
    std::lock_guard lock(m_mutex);
    m_stopping = true; saveWorldLocked(); worldmesh::setWorldTags({});
}
}
