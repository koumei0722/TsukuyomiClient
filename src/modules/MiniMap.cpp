#include "core/Client.h"
#include "game/ModText.h"
#include <format>
#include <atomic>
#include "core/Notice.h"
#include "modules/MiniMap.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <string_view>

#include "core/Json.h"

#include "config/Config.h"
#include "config/WriteSwitches.h"
#include "core/Logger.h"
#include "core/Paths.h"
#include "core/Strings.h"
#include "game/BlockWrite.h"
#include "game/ChunkMemory.h"
#include "game/ContainerUi.h"
#include "game/EditorMinimap.h"
#include "game/ClickGuiModel.h"
#include "game/GameData.h"
#include "game/MiniMapLayout.h"
#include "game/MiniMapMobFaces.h"
#include "game/PlayerListLayout.h"
#include "game/PngWrite.h"
#include "game/OreUiScript.h"
#include "game/UiProbe.h"
#include "bot/Base64.h"
#include "hooks/Detours.h"
#include "input/Foreground.h"
#include "memory/Memory.h"
#include "modules/ClickGui.h"
#include "modules/ModuleManager.h"
#include "modules/TerrainCache.h"
#include "modules/Waypoints.h"
#include "game/GameOptions.h"
#include "game/WaypointLogic.h"

namespace tsukuyomi {
namespace {

namespace cui = containerui;
namespace mm = minimap;
namespace em = editorminimap;

static_assert(mm::kMarkerVisibleSlot + mm::kMaxMarkers <= cui::kPersistentSlots);
static_assert(mm::kMarkerYSlot + mm::kMaxMarkers <= cui::kPersistentSlots);
static_assert(mm::kMarkerTextSlot + mm::kMaxMarkers <= cui::kPersistentTextSlots);

constexpr std::uint64_t kTickMs = 50;
constexpr std::uint64_t kMarkerMs = 100;
constexpr std::uint64_t kRebuildMs = 500;
constexpr float kRebuildDistance = 0.5f;
constexpr std::uint64_t kStartDelayMs = 2000;
constexpr std::uint64_t kFaceRetryMs = 1000;
constexpr int kFaceWarnAfter = 10;
constexpr int kMaxMobSightings = 512;
constexpr std::size_t kActorPosition = 0x248, kActorRotation = 0x258;
constexpr std::size_t kActorDimension = 0x1F0;
constexpr std::size_t kDimensionIdSlot = 0x18;
constexpr std::size_t kBlockSourceLevel = 0x20, kLevelPlayersSlot = 0x9F8, kLevelFetchSlot = 0x1F0;
constexpr int kDefaultY = 320, kNetherY = 122, kNetherId = 1;
constexpr int kMinY = -64, kMaxY = 320, kYStep = 8;
constexpr int kMaxLogs = 4;
constexpr const char* kBigScript =
#include "game/MiniMapBigScript.inc"
    ;

constexpr struct {
    const char* id;
    const char* key;
    const char* english;
} kBigScriptTexts[] = {
    {"center", "tsukuyomi.hud.miniMap.center", "Center"},
    {"addWaypointHint", "tsukuyomi.hud.miniMap.addWaypointHint", "Right-click: add waypoint"},
    {"height", "tsukuyomi.hud.miniMap.height", "Map Y"},
    {"auto", "tsukuyomi.hud.miniMap.auto", "Auto"},
    {"netherSuffix", "tsukuyomi.hud.waypoints.netherSuffix", " (Nether)"},
    {"overworldSuffix", "tsukuyomi.hud.waypoints.overworldSuffix", " (Overworld)"}
};

constexpr std::uint64_t kBigArmMs = 5000;
constexpr std::uint64_t kBigLostMs = 1500;
constexpr std::uint64_t kBigBootAnyStateMs = 300;
constexpr std::uint64_t kBigBuildMs = 33;
constexpr std::uint64_t kBigWorldGoneMs = 1500;
constexpr int kBigWorldGoneAdvances = 10;
constexpr std::uint64_t kSavedRequestMs = 50;
constexpr std::size_t kSavedPending = 256;
constexpr std::uint64_t kSavedInsertMs = 8;
constexpr std::size_t kSavedInsertCount = 16;
constexpr std::size_t kSavedMaxKept = 49152;
constexpr int kSavedKeepWhileOpen = 8192;
constexpr std::uint64_t kPyramidFeedMs = 50;
constexpr std::size_t kPyramidFeedCount = 192;
constexpr std::uint64_t kPyramidRoundMs = 2000;
constexpr std::size_t kSavedPyramidInsertCount = 64;
std::atomic<int> g_bindLogs{0};

void writeBool(int slot, bool value)
{
    if (volatile std::uint8_t* const p = cui::persistentBool(slot)) {
        *p = value ? 1 : 0;
    }
}

void writeFloat(int slot, float value)
{
    if (volatile float* const p = cui::persistentFloat(slot)) {
        *p = value;
    }
}

void writeText(int slot, const std::string& value)
{
    cui::writePersistentText(slot, value.data(), value.size());
}

bool readPosition(const void* actor, float* out)
{
    __try {
        const auto* const source = *reinterpret_cast<const float* const*>(static_cast<const std::uint8_t*>(actor) + kActorPosition);
        out[0] = source[0];
        out[1] = source[1];
        out[2] = source[2];
        return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool readYaw(const void* actor, float& out)
{
    __try {
        const auto* const source = *reinterpret_cast<const float* const*>(static_cast<const std::uint8_t*>(actor) + kActorRotation);
        out = source[1];
        return std::isfinite(out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int readDimensionIdRaw(const void* actor)
{
    __try {
        void* const dimension = *reinterpret_cast<void* const*>(static_cast<const std::uint8_t*>(actor) + kActorDimension);
        using GetId = void*(__fastcall*)(void*, int*);
        const auto* const vtable = *reinterpret_cast<const std::uint8_t* const*>(dimension);
        const auto get = *reinterpret_cast<GetId const*>(vtable + kDimensionIdSlot);
        int id = -1;
        get(dimension, &id);
        return id;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

int readDimensionId(const void* actor)
{
    const int id = readDimensionIdRaw(actor);
    if (id < 0) {
        static std::atomic_bool told{false};
        if (!told.exchange(true)) {
            notice::failOnce("MiniMap.dimension", L"MiniMap: map building stopped because the player dimension could not be read.", "MiniMap: map building stopped because the player dimension could not be read.");
        }
    }
    return id;
}

const void* fetchActorGuarded(const void* level, const void* fetch, std::int64_t id)
{
    __try {
        using Fetch = const void*(__fastcall*)(const void*, std::int64_t, bool);
        return reinterpret_cast<Fetch>(const_cast<void*>(fetch))(level, id, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool readPointerAt(const void* base, std::size_t offset, const void*& out)
{
    return base != nullptr && memory::copyGuarded(static_cast<const std::byte*>(base) + offset, &out, sizeof(out));
}

}

MiniMap& MiniMap::instance()
{
    static MiniMap module;
    return module;
}

bool MiniMap::available() const
{
    return em::ready() && m_definitionRegistered.load(std::memory_order_relaxed);
}

void MiniMap::onScansReady()
{
    if (!em::ready()) {
        return;
    }
    if (!cui::bindingsAvailable() || !cui::floatBindingsAvailable() || cui::persistentBool(0) == nullptr) {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("MiniMap.failure178", std::format(L"MiniMap: NOT usable (bindings {} / float bindings {} / value storage {})",
                   cui::bindingsAvailable() ? L"ready" : L"missing",
                   cui::floatBindingsAvailable() ? L"ready" : L"missing",
                   cui::persistentBool(0) != nullptr ? L"ready" : L"missing"), "MiniMap: unavailable because UI bindings or value storage are missing.");
            }
        } while (false);
        return;
    }
    for (const auto& one : kBigScriptTexts) modtext::remember(one.key, one.english);
    m_iconDirectory = paths::dataDir() / "minimap";
    m_faceDirectory = paths::dataDir() / "heads";
    prepareIcons();
    m_lastMarkerPaths.resize(mm::kMaxMarkers);
    m_rawPlayers.resize(playerlist::mem::kMaxPlayerEntries);
    m_sightings.resize(kMaxMobSightings);
    m_resourcePacks = paths::dataDir().parent_path() / "data" / "resource_packs";
    publish();
    cui::addHudObserver(&MiniMap::onHudCreated);
    uiprobe::registerDefExtension("hud", "hud_content", "", mm::layoutJson());
    m_definitionRegistered.store(true, std::memory_order_release);
    log().info(L"MiniMap: ready");
}

void MiniMap::publish()
{
    const invhud::Placement place = invhud::placementOf(m_anchor.load(std::memory_order_relaxed));
    writeBool(mm::kVisibleSlot, enabled() && m_showHud.load(std::memory_order_relaxed) && !m_stopping.load(std::memory_order_relaxed));
    writeBool(mm::kVMidSlot, place.vMid);
    writeBool(mm::kVBottomSlot, place.vBottom);
    writeBool(mm::kHMidSlot, place.hMid);
    writeBool(mm::kHRightSlot, place.hRight);
    writeFloat(mm::kOffsetXSlot, static_cast<float>(m_offsetX.load(std::memory_order_relaxed)) / mm::kBoxSize);
    writeFloat(mm::kOffsetYSlot, static_cast<float>(m_offsetY.load(std::memory_order_relaxed)) / mm::kBoxSize);
}

hudplace::Size MiniMap::hudSize() const
{
    return {static_cast<float>(mm::kBoxSize), static_cast<float>(mm::kBoxSize)};
}

hudplace::Placement MiniMap::hudPlacement() const
{
    return {m_anchor.load(std::memory_order_relaxed), m_offsetX.load(std::memory_order_relaxed),
            m_offsetY.load(std::memory_order_relaxed)};
}

void MiniMap::setHudPlacement(const hudplace::Placement& placement)
{
    m_anchor.store(invhud::clampAnchor(placement.anchor), std::memory_order_relaxed);
    m_offsetX.store(invhud::clampOffset(placement.offsetX), std::memory_order_relaxed);
    m_offsetY.store(invhud::clampOffset(placement.offsetY), std::memory_order_relaxed);
    publish();
}

void MiniMap::onHudCreated(void* ctrl)
{
    MiniMap& self = instance();
    if (!self.m_definitionRegistered.load(std::memory_order_relaxed)) {
        return;
    }
    self.publish();
    int ok = 0;
    int wanted = 9;
    ok += cui::bindPersistentBool(ctrl, mm::kBindVisible, mm::kVisibleSlot) ? 1 : 0;
    ok += cui::bindPersistentBool(ctrl, mm::kBindVMid, mm::kVMidSlot) ? 1 : 0;
    ok += cui::bindPersistentBool(ctrl, mm::kBindVBottom, mm::kVBottomSlot) ? 1 : 0;
    ok += cui::bindPersistentBool(ctrl, mm::kBindHMid, mm::kHMidSlot) ? 1 : 0;
    ok += cui::bindPersistentBool(ctrl, mm::kBindHRight, mm::kHRightSlot) ? 1 : 0;
    ok += cui::bindPersistentFloat(ctrl, mm::kBindX, mm::kOffsetXSlot) ? 1 : 0;
    ok += cui::bindPersistentFloat(ctrl, mm::kBindY, mm::kOffsetYSlot) ? 1 : 0;
    ok += cui::bindPersistentText(ctrl, mm::kBindMap, mm::kMapTextSlot) ? 1 : 0;
    ok += cui::bindPersistentText(ctrl, mm::kBindSelf, mm::kSelfTextSlot) ? 1 : 0;
    for (int i = 0; i < mm::kMaxMarkers; ++i) {
        wanted += 4;
        ok += cui::bindPersistentBool(ctrl, mm::markerBinding('v', i).c_str(), mm::kMarkerVisibleSlot + i) ? 1 : 0;
        ok += cui::bindPersistentFloat(ctrl, mm::markerBinding('x', i).c_str(), mm::kMarkerXSlot + i) ? 1 : 0;
        ok += cui::bindPersistentFloat(ctrl, mm::markerBinding('y', i).c_str(), mm::kMarkerYSlot + i) ? 1 : 0;
        ok += cui::bindPersistentText(ctrl, mm::markerBinding('t', i).c_str(), mm::kMarkerTextSlot + i) ? 1 : 0;
    }
    if (g_bindLogs.fetch_add(1, std::memory_order_relaxed) < kMaxLogs) {
        if (ok != wanted) {
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("MiniMap.failure257", std::format(L"MiniMap: bound only {} of {} values to the HUD controller", ok, wanted), "MiniMap: some values could not be bound to the HUD controller");
                }
            } while (false);
        }
    }
}

std::string MiniMap::iconPath(const std::string& file) const
{
    return toUtf8((m_iconDirectory / file).generic_wstring());
}

bool MiniMap::prepareIcons()
{
    if (m_iconsReady || m_iconsFailed) {
        return m_iconsReady;
    }
    std::error_code error;
    std::filesystem::create_directories(m_iconDirectory, error);
    std::filesystem::create_directories(m_faceDirectory, error);
    std::filesystem::create_directories(m_iconDirectory / "mobs", error);
    const auto save = [this](const std::string& file, const std::vector<std::uint8_t>& rgba) {
        const std::vector<std::uint8_t> encoded = png::encodeRgba(rgba.data(), mm::kFrameSide, mm::kFrameSide);
        if (encoded.empty()) return false;
        const auto path = m_iconDirectory / file;
        std::error_code ec;
        if (std::filesystem::file_size(path, ec) == encoded.size()) {
            std::ifstream input(path, std::ios::binary);
            const std::vector<std::uint8_t> existing((std::istreambuf_iterator<char>(input)), {});
            if (existing == encoded) return true;
        }
        std::ofstream out(m_iconDirectory / file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        out.close();
        return out.good();
    };
    bool ok = !error && iconPath(mm::arrowFileName(0, 0)).size() <= static_cast<std::size_t>(cui::kPersistentTextMax);
    for (int color = 0; ok && color < mm::kColors; ++color) {
        for (int direction = 0; ok && direction < mm::kDirections; ++direction) {
            ok = save(mm::arrowFileName(color, direction), mm::arrowFrame(color, direction));
        }
        ok = ok && save(mm::dotFileName(color), mm::dotFrame(color));
    }
    if (!ok) {
        m_iconsFailed = true;
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("MiniMap.failure292", L"MiniMap: could not write the arrow images; arrows are not shown", "MiniMap: could not write the arrow images; arrows are not shown");
            }
        } while (false);
        return false;
    }
    m_iconsReady = true;
    return true;
}

std::string MiniMap::writeFace(const std::vector<std::uint8_t>& rgba, int side) const
{
    const auto file = m_faceDirectory / playerlist::faceFileName(rgba, side);
    const std::string path = toUtf8(file.generic_wstring());
    if (path.size() > static_cast<std::size_t>(cui::kPersistentTextMax)) {
        return {};
    }
    std::error_code error;
    if (!std::filesystem::exists(file, error)) {
        const std::vector<std::uint8_t> encoded = png::encodeRgba(rgba.data(), side, side);
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        if (!out) {
            return {};
        }
    }
    return path;
}

const MiniMap::Face& MiniMap::faceOf(const void* skin, const char* name, std::uint64_t now)
{
    Face& face = m_faces[skin];
    face.seen = now;
    if (!face.onMap.empty() || now < face.retryAt) {
        return face;
    }
    std::uint8_t pixels[playerlist::mem::kMaxFaceSide * playerlist::mem::kMaxFaceSide * 4];
    int side = 0;
    const bool read = playerlist::mem::readFace(skin, pixels, playerlist::mem::kMaxFaceSide, side) && side > 0;
    if (read) {
        int largeSide = 0;
        int frameSide = 0;
        const std::vector<std::uint8_t> large = mm::enlargeFace(pixels, side, largeSide);
        const std::vector<std::uint8_t> small = mm::smallFaceFrame(large.data(), largeSide, frameSide);
        face.onMap = writeFace(large, largeSide);
        face.offMap = writeFace(small, frameSide);
    }
    if (face.onMap.empty() || face.offMap.empty()) {
        face.onMap.clear();
        face.offMap.clear();
        face.retryAt = now + kFaceRetryMs;
        if (++face.failures == kFaceWarnAfter) {
            const auto shape = playerlist::mem::skinShape(skin);
            const std::wstring who = toUtf16(name != nullptr ? name : "");
            const std::wstring what = skin == nullptr ? std::wstring(L"no skin")
                : std::format(L"image format {} {}x{} {} bytes{}, geometry {}", shape.format, shape.width, shape.height,
                              shape.size, shape.pixels ? L"" : L" without pixels",
                              shape.geometry.empty() ? std::wstring(L"unknown") : toUtf16(shape.geometry));
            static std::atomic<int> quiet{0};
            static std::atomic<int> unusual{0};
            if (!read && !shape.empty && shape.pixels && !shape.supported) {
                if (unusual.fetch_add(1) < 8) {
                    log().info(L"MiniMap: the skin of {} has a size the face reader does not handle ({}); that player keeps an arrow",
                               who, what);
                }
            } else if (read || !shape.empty) {
                if (m_loggedFace) return face;
                m_loggedFace = true;
                notice::failOnce("MiniMap.notice349",
                                 std::format(L"MiniMap: the face of {} could not be {} ({}); that player keeps an arrow",
                                             who, read ? L"written" : L"read", what),
                                 "MiniMap: a player's face could not be read or written; that player keeps an arrow");
            } else if (quiet.fetch_add(1) < 8) {
                log().info(L"MiniMap: {} has no skin image yet ({}); that player keeps an arrow until it arrives", who, what);
            }
        }
    }
    return face;
}

const std::string& MiniMap::mobFacePath(const char* name)
{
    static const std::string kNone;
    const std::string_view id(name);
    const auto found = m_mobFaces.find(id);
    if (found != m_mobFaces.end()) {
        return found->second;
    }
    if (m_loadedMobFace) {
        return kNone;
    }
    m_loadedMobFace = true;
    std::string path;
    std::error_code error;
    const auto custom = m_iconDirectory / "mobs" / mm::overrideFileName(id);
    if (std::filesystem::exists(custom, error)) {
        path = toUtf8(custom.generic_wstring());
        if (path.size() > static_cast<std::size_t>(cui::kPersistentTextMax)) path.clear();
    }
    const mm::MobFaceEntry* const entry = path.empty() ? mm::findMobFace(id) : nullptr;
    if (entry != nullptr) {
        std::vector<std::uint8_t> rgba;
        int side = 0;
        if (mm::loadMobFace(m_resourcePacks, *entry, rgba, side)) {
            int largeSide = 0;
            int frameSide = 0;
            const std::vector<std::uint8_t> large = mm::enlargeFace(rgba.data(), side, largeSide);
            const std::vector<std::uint8_t> frame = mm::smallFaceFrame(large.data(), largeSide, frameSide);
            path = writeFace(frame, frameSide);
        }
        if (path.empty() && !m_loggedMobFace) {
            m_loggedMobFace = true;
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("MiniMap.notice390", std::format(L"MiniMap: could not read the face of {}; that mob type is not shown", toUtf16(id)), "MiniMap: a mob face could not be read; that mob type is not shown");
                }
            } while (false);
        }
    }
    if (path.empty() && entry == nullptr && !id.starts_with("minecraft:")) {
        path = iconPath(mm::dotFileName(mm::colorForActor(static_cast<std::int64_t>(std::hash<std::string_view>{}(id)))));
    }
    return m_mobFaces.emplace(std::string(id), std::move(path)).first->second;
}

void MiniMap::clearTexts()
{
    writeText(mm::kMapTextSlot, "");
    writeText(mm::kSelfTextSlot, "");
    m_lastMapName.clear();
    m_lastDirection = -1;
    m_faces.clear();
    hideMarkers(0);
}

void MiniMap::hideMarkers(int from)
{
    for (int i = from; i < m_shownMarkers && i < mm::kMaxMarkers; ++i) {
        writeBool(mm::kMarkerVisibleSlot + i, false);
    }
    m_shownMarkers = std::min(m_shownMarkers, from);
}

void MiniMap::collectPlayers(void* player, const float* position, int range, std::uint64_t now)
{
    const void* level = nullptr;
    const void* vtable = nullptr;
    if (!readPointerAt(blockwrite::renderRegion(), kBlockSourceLevel, level) || !readPointerAt(level, 0, vtable)) {
        return;
    }
    if (vtable != m_levelVtable) {
        m_levelVtable = vtable;
        m_playersField = 0;
        m_fetchActor = nullptr;
        const void* players = nullptr;
        const void* fetch = nullptr;
        unsigned char code[8]{};
        std::int32_t disp = 0;
        if (readPointerAt(vtable, kLevelPlayersSlot, players) && memory::inGameModule(players)
            && memory::copyGuarded(players, code, sizeof(code)) && code[0] == 0x48 && code[1] == 0x8B && code[2] == 0x81
            && code[7] == 0xC3) {
            std::memcpy(&disp, code + 3, sizeof(disp));
            if (disp > 0 && disp < 0x10000) m_playersField = disp;
        }
        if (readPointerAt(vtable, kLevelFetchSlot, fetch) && playerlist::mem::levelFetchLooksRight(fetch)) {
            m_fetchActor = fetch;
        }
        if ((m_playersField == 0 || m_fetchActor == nullptr) && !m_loggedLevel) {
            m_loggedLevel = true;
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("MiniMap.failure441", L"MiniMap: the Level getters have an unexpected shape; other players are not shown", "MiniMap: the Level getters have an unexpected shape; other players are not shown");
                }
            } while (false);
        }
    }
    const void* map = nullptr;
    if (m_playersField == 0 || m_fetchActor == nullptr
        || !readPointerAt(level, static_cast<std::size_t>(m_playersField), map)) {
        return;
    }
    const int count = playerlist::mem::readPlayerMap(map, m_rawPlayers.data(), static_cast<int>(m_rawPlayers.size()));
    if (count < 0) {
        return;
    }
    int skipped = 0;
    for (int i = 0; i < count; ++i) {
        const void* const actor = fetchActorGuarded(level, m_fetchActor, m_rawPlayers[i].actorId);
        if (actor == nullptr || actor == player || !memory::plausiblePointer(actor)) {
            continue;
        }
        float other[3]{};
        float yaw = 0.0f;
        if (!readPosition(actor, other) || !readYaw(actor, yaw)) {
            continue;
        }
        if (static_cast<int>(m_playerDrafts.size()) >= mm::kMaxMarkers) {
            ++skipped;
            continue;
        }
        const mm::Marker placed = mm::placeMarker(other[0] - position[0], other[2] - position[2], range);
        const Face& face = faceOf(m_rawPlayers[i].skin, m_rawPlayers[i].name, now);
        const int color = mm::colorForActor(m_rawPlayers[i].actorId);
        m_playerDrafts.push_back({!face.onMap.empty() ? (placed.onMap ? face.onMap : face.offMap)
                                  : iconPath(placed.onMap ? mm::arrowFileName(color, mm::directionIndex(yaw)) : mm::dotFileName(color)),
                                  placed.x, placed.y, 0.0f, other[0], other[2], false});
    }
    if (skipped > 0 && !m_loggedTooMany) {
        m_loggedTooMany = true;
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("MiniMap.notice481", std::format(L"MiniMap: {} players were not shown (the HUD has {} markers)", skipped, mm::kMaxMarkers), "MiniMap: some players were not shown (the HUD has a limited number of markers)");
            }
        } while (false);
    }
    std::erase_if(m_faces, [now](const auto& entry) { return entry.second.seen != now; });
}

void MiniMap::collectMobs(void* player, const float* position, int range)
{
    const int count = debugworld::collectMobs(player, position[0], position[2], static_cast<float>(range),
                                              m_sightings.data(), static_cast<int>(m_sightings.size()));
    m_loadedMobFace = false;
    for (int i = 0; i < count; ++i) {
        const debugworld::MobSighting& mob = m_sightings[static_cast<std::size_t>(i)];
        if (std::strcmp(mob.name, "minecraft:player") == 0) {
            continue;
        }
        const std::string& path = mobFacePath(mob.name);
        if (path.empty()) {
            continue;
        }
        const float dx = mob.x - position[0];
        const float dz = mob.z - position[2];
        const mm::Marker placed = mm::placeMarker(dx, dz, range);
        if (placed.onMap) {
            m_mobDrafts.push_back({path, placed.x, placed.y, dx * dx + dz * dz, mob.x, mob.z, true});
        }
    }
}

void MiniMap::placeDraft(int slot, const Draft& draft)
{
    std::string& last = m_lastMarkerPaths[static_cast<std::size_t>(slot)];
    if (last != draft.path) {
        last = draft.path;
        writeText(mm::kMarkerTextSlot + slot, draft.path);
    }
    const float half = 0.5f * mm::kMarkerSize / mm::kMapSize;
    writeFloat(mm::kMarkerXSlot + slot, 0.5f + draft.x - half);
    writeFloat(mm::kMarkerYSlot + slot, 0.5f + draft.y - half);
    writeBool(mm::kMarkerVisibleSlot + slot, true);
}

void MiniMap::collectDrafts(void* player, const float* position, int range)
{
    m_playerDrafts.clear();
    m_mobDrafts.clear();
    if (m_showPlayers.load(std::memory_order_relaxed)) {
        collectPlayers(player, position, range, GetTickCount64());
    }
    if (m_showMobs.load(std::memory_order_relaxed)) {
        collectMobs(player, position, range);
    }
    const std::size_t room = mm::kMaxMarkers - m_playerDrafts.size();
    if (m_mobDrafts.size() > room) {
        if (!m_loggedMobLimit) {
            m_loggedMobLimit = true;
            log().info(L"MiniMap: {} mobs on the map; the nearest {} are shown (the HUD has {} markers)", m_mobDrafts.size(), room, mm::kMaxMarkers);
        }
        std::nth_element(m_mobDrafts.begin(), m_mobDrafts.begin() + static_cast<std::ptrdiff_t>(room), m_mobDrafts.end(),
                         [](const Draft& a, const Draft& b) { return a.distance < b.distance; });
        m_mobDrafts.resize(room);
    }
}

void MiniMap::updateMarkers(void* player, const float* position)
{
    const int range = mm::kRanges[static_cast<std::size_t>(mm::clampRangeIndex(m_rangeIndex.load(std::memory_order_relaxed)))];
    collectDrafts(player, position, range);
    int shown = 0;
    for (const Draft& draft : m_mobDrafts) {
        placeDraft(shown++, draft);
    }
    for (const Draft& draft : m_playerDrafts) {
        placeDraft(shown++, draft);
    }
    m_shownMarkers = std::max(m_shownMarkers, shown);
    hideMarkers(shown);
}

void MiniMap::onPlayerViewUpdate()
{
    if (m_stopping.load()) {
        if (em::running()) em::stop();
        return;
    }
    const ShutdownGate::Guard update(m_viewGate);
    if (!update || !m_definitionRegistered.load(std::memory_order_acquire)) {
        return;
    }
    const std::uint64_t now = GetTickCount64();
    m_bigLastViewAt.store(now);
    m_bigAdvancesSinceView.store(0);
    pumpBigMap();
    const bool on = enabled() && em::ready();
    if (!on) {
        if (bigMapOpen()) {
            m_bigWantClose.store(true);
        }
        if (em::running()) {
            em::stop();
            clearTexts();
        }
        m_firstView = 0;
        return;
    }
    void* const player = GameData::instance().player();
    if (player == nullptr) {
        return;
    }
    if (em::running() && em::boundPlayer() != player) {
        em::stop();
    }
    if (!em::running()) {
        clearTexts();
        if (m_firstView == 0) {
            m_firstView = now;
        }
        if (now - m_firstView < kStartDelayMs) {
            return;
        }
        m_firstView = 0;
        const int range = mm::kRanges[static_cast<std::size_t>(mm::clampRangeIndex(m_rangeIndex.load(std::memory_order_relaxed)))];
        const int dimension = readDimensionId(player);
        if (dimension < 0) return;
        const int y = wantedY(dimension);
        if (!em::start(player, range, y)) {
            return;
        }
        m_appliedRange = range;
        m_appliedY = y;
        m_lastDimension = dimension;
    }
    feedPyramid(readDimensionId(player), now);
    if (m_bigWantOpen.load() || bigMapOpen()) {
        float position[3]{};
        if (readPosition(player, position)) {
            updateBigMap(player, position, now);
        }
        return;
    }
    endSavedTerrain();
    if (now - m_lastTick < kTickMs) {
        return;
    }
    m_lastTick = now;
    if (!m_showHud.load(std::memory_order_relaxed)) {
        float here[3]{};
        if (readPosition(player, here)) {
            char name[256] = {};
            em::tick(here, em::textureName(name, sizeof(name)) == 0);
        }
        m_lastBuild = 0;
        return;
    }

    const int range = mm::kRanges[static_cast<std::size_t>(mm::clampRangeIndex(m_rangeIndex.load(std::memory_order_relaxed)))];
    if (range != m_appliedRange) {
        m_appliedRange = range;
        em::setSize(range);
        m_lastBuild = 0;
    }
    const int dimension = readDimensionId(player);
    if (dimension < 0) return;
    m_lastDimension = dimension;
    applyY(dimension);
    float position[3]{};
    if (!readPosition(player, position)) {
        return;
    }
    pumpSavedTerrain(mm::BigView{position[0], position[2], range, range}, position, dimension, m_appliedY, now, false);
    const float movedX = position[0] - m_lastBuiltPosition[0];
    const float movedZ = position[2] - m_lastBuiltPosition[2];
    const bool rebuild = m_lastMapName.empty() || now - m_lastBuild >= kRebuildMs
                         || movedX * movedX + movedZ * movedZ >= kRebuildDistance * kRebuildDistance;
    if (rebuild) {
        m_lastBuild = now;
        m_lastBuiltPosition[0] = position[0];
        m_lastBuiltPosition[2] = position[2];
    }
    if (!em::tick(position, rebuild)) {
        clearTexts();
        return;
    }
    char name[256] = {};
    const std::size_t length = em::textureName(name, sizeof(name));
    if (length > 0 && m_lastMapName != std::string_view(name, length)) {
        m_lastMapName.assign(name, length);
        writeText(mm::kMapTextSlot, m_lastMapName);
        cui::requestRefresh();
    }
    if (m_iconsReady) {
        float yaw = 0.0f;
        if (readYaw(player, yaw)) {
            const int direction = mm::directionIndex(yaw);
            if (direction != m_lastDirection) {
                m_lastDirection = direction;
                writeText(mm::kSelfTextSlot, iconPath(mm::arrowFileName(0, direction)));
            }
        }
        if (now - m_lastMarkers >= kMarkerMs) {
            m_lastMarkers = now;
            updateMarkers(player, position);
        }
    }
}

int MiniMap::wantedY(int dimension) const
{
    if (m_yMode.load(std::memory_order_relaxed) == 1) {
        return std::clamp(m_customY.load(std::memory_order_relaxed), kMinY, kMaxY);
    }
    return dimension == kNetherId ? kNetherY : kDefaultY;
}

void MiniMap::applyY(int dimension)
{
    const int y = wantedY(dimension);
    if (y == m_appliedY) {
        return;
    }
    m_appliedY = y;
    em::setYLevel(y);
    m_lastBuild = 0;
    m_bigBuiltVersion = -1;
    m_savedRequested.clear();
    m_savedQueue.clear();
}

void MiniMap::addBigWaypoint(int x, int z, const float* position)
{
    Waypoints& waypoints = Waypoints::instance();
    if (!waypoints.enabled() || !waypoints.available()) {
        m_bigToast = {"tsukuyomi.hud.miniMap.turnOnWaypoints", "Turn on Waypoints to add waypoints", {}};
        return;
    }
    em::PositionInfo info;
    const bool found = em::queryPosition(static_cast<float>(x) + 0.5f, static_cast<float>(z) + 0.5f, info) && info.block[0] != 0;
    int y = found ? static_cast<int>(std::floor(info.y)) + 1 : static_cast<int>(std::floor(position[1]));
    if (found && y > m_appliedY) y = static_cast<int>(std::floor(position[1]));
    std::string name;
    if (!waypoints.addAt(x, y, z, name)) {
        m_bigToast = {"tsukuyomi.hud.miniMap.couldNotAddWaypoint", "Could not add a waypoint here", {}};
        return;
    }
    m_bigToast = {"tsukuyomi.hud.miniMap.addedWaypoint", "Added %s (%s, %s, %s)",
                  {name, std::to_string(x), std::to_string(y), std::to_string(z)}};
    m_bigLastState = 0;
}

void MiniMap::pumpBigMap()
{
    if (m_bigWantPop.exchange(false)) {
        m_bigScreenUp.store(false);
        hooks::popTopScreen();
    }
    if (bigMapOpen() && GameData::instance().uiPassed(m_bigLastAdvanceAt.load(), m_bigLastAdvanceFrame.load(), kBigLostMs)) {
        m_bigState.store(BigState::Closed);
        m_bigWantClose.store(false);
    }
}

void MiniMap::updateBigMap(void* player, const float* position, std::uint64_t now)
{
    if (m_bigWantOpen.exchange(false)) {
        m_savedFailed = false;
        if (bigMapOpen()) {
            return;
        }
        const int height = std::clamp(m_bigHeight.load(), mm::kBigMinHeight, mm::kBigMaxHeight);
        char name[256] = {};
        const std::size_t length = em::textureName(name, sizeof(name));
        const std::string_view texture(name, length);
        const std::size_t slash = texture.rfind('/');
        const std::size_t tail = texture.find('_', slash == std::string_view::npos ? 0 : slash);
        if (slash == std::string_view::npos || tail == std::string_view::npos) {
            return;
        }
        const std::string id(texture.substr(slash + 1, tail - slash - 1));
        tsukuyomi::Json texts = tsukuyomi::Json::object();
        for (const auto& one : kBigScriptTexts) texts[one.id] = modtext::text(one.key, one.english);
        const tsukuyomi::Json init = {
            {"x", position[0]}, {"z", position[2]}, {"h", height},
            {"tx", std::move(texts)}, {"minH", mm::kBigMinHeight}, {"maxH", mm::kBigMaxHeight},
            {"img", "minimap://" + id + "_" + std::to_string(m_appliedRange) + "x" + std::to_string(m_appliedRange)},
        };
        std::string language;
        gameoptions::getString("game_language", language);
        {
            std::lock_guard lock(m_bigMutex);
            m_bigView = {position[0], position[2], height, height};
            ++m_bigViewVersion;
            m_bigHover = false;
            m_bigPush = nullptr;
            m_bigAdds.clear();
            m_bigYStep = 0;
            m_bigYAuto = false;
            m_bigBootText = "window.__tkMapInit=" + init.dump(-1, ' ', true, tsukuyomi::Json::error_handler_t::replace)
                + ";window.__tkMapLocale=" + tsukuyomi::Json(language).dump(-1, ' ', true, tsukuyomi::Json::error_handler_t::replace)
                + ";\n" + kBigScript;
        }
        m_bigToast = {};
        m_bigBootedViews.clear();
        m_bigOpenedFrame.store(GameData::instance().now().frame);
        m_bigLastAdvanceFrame.store(GameData::instance().now().frame);
        m_bigOpenedAt.store(now);
        m_bigLastAdvanceAt.store(now);
        m_bigBuiltVersion = -1;
        m_bigHasBuilt = false;
        m_bigSentImages.clear();
        m_bigState.store(BigState::Opening);
        m_bigScreenUp.store(true);
        if (!ClickGui::instance().openHiddenScreen()) {
            m_bigState.store(BigState::Closed);
            m_bigScreenUp.store(false);
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("MiniMap.failure729", L"MiniMap: could not open the big map screen", "MiniMap: could not open the big map screen");
                }
            } while (false);
            return;
        }
    }
    if (!bigMapOpen()) {
        return;
    }
    const int dimension = readDimensionId(player);
    if (dimension < 0) return;
    m_lastDimension = dimension;
    std::vector<std::pair<int, int>> adds;
    int yStep = 0;
    bool yAuto = false;
    {
        std::lock_guard lock(m_bigMutex);
        adds.swap(m_bigAdds);
        yStep = std::exchange(m_bigYStep, 0);
        yAuto = std::exchange(m_bigYAuto, false);
    }
    if (yAuto) {
        m_yMode.store(0);
        m_bigSaveConfig.store(true);
    } else if (yStep != 0) {
        m_customY.store(std::clamp(m_appliedY + yStep, kMinY, kMaxY));
        m_yMode.store(1);
        m_bigSaveConfig.store(true);
    }
    applyY(dimension);
    for (const auto& [x, z] : adds) addBigWaypoint(x, z, position);
    if (now - m_lastTick >= kTickMs) {
        m_lastTick = now;
        if (!em::tick(position, false)) {
            return;
        }
    }
    mm::BigView view;
    int version = 0;
    {
        std::lock_guard lock(m_bigMutex);
        view = m_bigView;
        version = m_bigViewVersion;
    }
    const int level = m_pyramid != nullptr ? mm::pyramidLevelFor(view.height) : -1;
    if (pumpSavedTerrain(view, position, dimension, m_appliedY, now, true, level)) {
        m_bigBuiltVersion = -1;
    }
    if (level >= 0 && m_pyramid->chunkCount() != m_pyramidBuiltChunks) {
        m_bigBuiltVersion = -1;
    }
    const bool moved = version != m_bigBuiltVersion;
    const std::uint64_t interval = std::max<std::uint64_t>(kBigBuildMs, static_cast<std::uint64_t>(m_bigBuildCostMs * 4.0f));
    bool built = false;
    if ((moved && now - m_bigLastBuild >= interval) || now - m_bigLastBuild >= kRebuildMs) {
        const int scale = level >= 0 ? mm::pyramidScale(level) : 1;
        const int width = mm::bigBuildSize((view.width + scale - 1) / scale);
        const int height = mm::bigBuildSize((view.height + scale - 1) / scale);
        const float center[3] = {view.centerX / static_cast<float>(scale), 0.0f, view.centerZ / static_cast<float>(scale)};
        const std::uint8_t* const header = level >= 0 ? m_pyramid->gameHeader(level) : nullptr;
        LARGE_INTEGER frequency{};
        LARGE_INTEGER before{};
        LARGE_INTEGER after{};
        QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&before);
        if ((level < 0 || header != nullptr) && em::buildWindow(center, width, height, header)) {
            QueryPerformanceCounter(&after);
            m_bigBuildCostMs = 1000.0f * static_cast<float>(after.QuadPart - before.QuadPart) / static_cast<float>(frequency.QuadPart);
            if (level >= 0) {
                m_pyramidBuiltChunks = m_pyramid->chunkCount();
            }
            const float s = static_cast<float>(scale);
            m_bigBuilt[0] = (std::floor(center[0]) - static_cast<float>(width / 2)) * s + static_cast<float>(width) * s * 0.5f;
            m_bigBuilt[1] = (std::floor(center[2]) - static_cast<float>(height / 2)) * s + static_cast<float>(height) * s * 0.5f;
            m_bigBuilt[2] = static_cast<float>(width) * s;
            m_bigBuilt[3] = static_cast<float>(height) * s;
            m_bigHasBuilt = true;
            built = true;
        }
        m_bigLastBuild = now;
        m_bigBuiltVersion = version;
    }
    if (built || now - m_bigLastState >= kMarkerMs) {
        m_bigLastState = now;
        refreshBigState(player, position);
    }
}

bool MiniMap::pumpSavedTerrain(const mm::BigView& view, const float* position, int dimension, int yLevel, std::uint64_t now, bool keepFar, int level)
{
    TerrainCache& cache = TerrainCache::instance();
    if (m_savedFailed || view.width <= 0 || !cache.mapReadable(dimension)) {
        return false;
    }
    const std::uint64_t world = blockwrite::worldGeneration();
    if (world != m_savedWorld) {
        m_savedWorld = world;
        m_savedQueue.clear();
        m_savedListState = 0;
        m_savedList.clear();
        em::clearSavedColors();
        m_savedSkip.reset();
        m_savedRequested.clear();
    }
    if (dimension != m_savedDimension) {
        m_savedDimension = dimension;
        m_savedRequested.clear();
        m_savedQueue.clear();
        cache.takeMapColumns();
        m_savedListState = 0;
        m_savedList.clear();
    }
    const int mode = level >= 0 ? 0 : -1;
    if (mode != m_savedMode) {
        m_savedMode = mode;
        m_savedRequested.clear();
    }
    if (!em::savedColorsReady()) {
        void* const region = blockwrite::renderRegion();
        const void* level = nullptr;
        if (!readPointerAt(region, kBlockSourceLevel, level)) {
            return false;
        }
        if (!em::buildSavedColors(region, position, const_cast<void*>(level))) {
            m_savedFailed = true;
            return false;
        }
        m_savedSkip = std::make_shared<const std::vector<std::uint32_t>>(em::savedSkipIds());
    }
    if (keepFar && !m_savedKeeping) {
        m_savedKeeping = true;
        em::setKeepChunks(kSavedKeepWhileOpen);
    }
    bool added = false;
    for (TerrainCache::MapColumn& column : cache.takeMapColumns()) {
        m_savedQueue.push_back(std::move(column));
    }
    const std::size_t inserting = now - m_savedLastInsert >= kSavedInsertMs
        ? std::min(m_savedQueue.size(), level >= 0 ? kSavedPyramidInsertCount : kSavedInsertCount) : 0;
    if (inserting > 0) {
        m_savedLastInsert = now;
    }
    for (std::size_t index = 0; index < inserting; ++index) {
        const TerrainCache::MapColumn& column = m_savedQueue[m_savedQueue.size() - 1 - index];
        if (column.world != world || column.dimension != dimension || column.maxY != yLevel) {
            continue;
        }
        static thread_local float cells[256][4];
        for (auto& cell : cells) {
            cell[0] = cell[1] = cell[2] = 0.0f;
            cell[3] = 1.0f;
        }
        if (level >= 0) {
            if (m_pyramid == nullptr || m_pyramid->hasChunk(column.x, column.z)) {
                continue;
            }
            for (int block = 0; block < 16; ++block) {
                const int bx = (block & 3) * 4, bz = (block >> 2) * 4;
                const int i = ((bz + 1) << 4) | (bx + 1);
                const mm::SavedCell& saved = column.cells[static_cast<std::size_t>(i)];
                float rgba[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                if (saved.found) {
                    em::savedColor(saved.block, saved.biome, column.x * 16 + bx + 1, saved.y, column.z * 16 + bz + 1, rgba);
                }
                for (int dz = 0; dz < 4; ++dz) {
                    for (int dx = 0; dx < 4; ++dx) {
                        std::memcpy(cells[((bz + dz) << 4) | (bx + dx)], rgba, sizeof(rgba));
                    }
                }
            }
            added = m_pyramid->putChunk(column.x, column.z, cells) || added;
            continue;
        }
        for (int i = 0; i < 256; ++i) {
            const mm::SavedCell& saved = column.cells[static_cast<std::size_t>(i)];
            if (saved.found) {
                em::savedColor(saved.block, saved.biome, column.x * 16 + (i & 15), saved.y, column.z * 16 + (i >> 4), cells[i]);
            }
        }
        added = em::insertChunk(column.x, column.z, cells) || added;
    }
    m_savedQueue.resize(m_savedQueue.size() - inserting);
    if (level >= 0) {
        requestSavedForPyramid(view, dimension, yLevel, now);
        return added;
    }
    if (keepFar && em::keptChunks() >= kSavedMaxKept) {
        em::setKeepChunks(em::defaultKeepChunks());
        em::requestTrim();
        m_savedKeeping = false;
        m_savedRequested.clear();
        return added;
    }
    if (now - m_savedLastRequest < kSavedRequestMs || cache.mapPending() + m_savedQueue.size() >= kSavedPending) {
        return added;
    }
    m_savedLastRequest = now;
    const int minX = static_cast<int>(std::floor((view.centerX - static_cast<float>(view.width) * 0.55f) / 16.0f));
    const int maxX = static_cast<int>(std::floor((view.centerX + static_cast<float>(view.width) * 0.55f) / 16.0f));
    const int minZ = static_cast<int>(std::floor((view.centerZ - static_cast<float>(view.height) * 0.55f) / 16.0f));
    const int maxZ = static_cast<int>(std::floor((view.centerZ + static_cast<float>(view.height) * 0.55f) / 16.0f));
    const int middleX = static_cast<int>(std::floor(view.centerX / 16.0f));
    const int middleZ = static_cast<int>(std::floor(view.centerZ / 16.0f));
    const int reach = std::max(std::max(maxX - middleX, middleX - minX), std::max(maxZ - middleZ, middleZ - minZ));
    std::erase_if(m_savedRequested, [&](std::uint64_t key) {
        const int x = static_cast<std::int32_t>(static_cast<std::uint32_t>(key));
        const int z = static_cast<std::int32_t>(static_cast<std::uint32_t>(key >> 32));
        return x < minX || x > maxX || z < minZ || z > maxZ;
    });
    std::size_t asked = cache.mapPending() + m_savedQueue.size();
    for (int ring = 0; ring <= reach && asked < kSavedPending; ++ring) {
        for (int z = middleZ - ring; z <= middleZ + ring && asked < kSavedPending; ++z) {
            const bool edge = z == middleZ - ring || z == middleZ + ring;
            for (int x = middleX - ring; x <= middleX + ring; x += (edge || ring == 0) ? 1 : 2 * ring) {
                if (x < minX || x > maxX || z < minZ || z > maxZ) {
                    continue;
                }
                const std::uint64_t key = static_cast<std::uint32_t>(x) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(z)) << 32);
                if (m_savedRequested.count(key) != 0 || em::hasChunk(x, z)) {
                    continue;
                }
                m_savedRequested.insert(key);
                cache.requestMapColumn(dimension, x, z, yLevel, m_savedSkip);
                ++asked;
            }
        }
    }
    return added;
}

void MiniMap::requestSavedForPyramid(const mm::BigView& view, int dimension, int yLevel, std::uint64_t now)
{
    TerrainCache& cache = TerrainCache::instance();
    if (m_savedListState == 0) {
        if (now - m_savedLastRequest >= kSavedRequestMs && cache.requestMapList(dimension)) {
            m_savedLastRequest = now;
            m_savedListState = 1;
        }
        return;
    }
    if (m_savedListState == 1) {
        switch (cache.takeMapList(dimension, m_savedList)) {
        case TerrainCache::MapListStatus::Pending:
            break;
        case TerrainCache::MapListStatus::Ready:
            m_savedListState = 2;
            break;
        case TerrainCache::MapListStatus::Failed:
            m_savedListState = 0;
            break;
        }
        return;
    }
    if (now - m_savedLastRequest < kSavedRequestMs || cache.mapPending() + m_savedQueue.size() >= kSavedPending) {
        return;
    }
    m_savedLastRequest = now;
    const float minX = (view.centerX - static_cast<float>(view.width) * 0.55f) / 16.0f;
    const float maxX = (view.centerX + static_cast<float>(view.width) * 0.55f) / 16.0f;
    const float minZ = (view.centerZ - static_cast<float>(view.height) * 0.55f) / 16.0f;
    const float maxZ = (view.centerZ + static_cast<float>(view.height) * 0.55f) / 16.0f;
    const float middleX = view.centerX / 16.0f, middleZ = view.centerZ / 16.0f;
    std::vector<std::pair<float, std::uint64_t>> wanted;
    for (const auto& [x, z] : m_savedList) {
        const float fx = static_cast<float>(x), fz = static_cast<float>(z);
        if (fx < minX - 1.0f || fx > maxX || fz < minZ - 1.0f || fz > maxZ || m_pyramid->hasChunk(x, z)) {
            continue;
        }
        const std::uint64_t key = static_cast<std::uint32_t>(x) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(z)) << 32);
        if (m_savedRequested.count(key) != 0) {
            continue;
        }
        wanted.emplace_back((fx - middleX) * (fx - middleX) + (fz - middleZ) * (fz - middleZ), key);
    }
    const std::size_t room = kSavedPending - std::min(kSavedPending, cache.mapPending() + m_savedQueue.size());
    const std::size_t take = std::min(room, wanted.size());
    std::partial_sort(wanted.begin(), wanted.begin() + static_cast<std::ptrdiff_t>(take), wanted.end());
    for (std::size_t i = 0; i < take; ++i) {
        const std::uint64_t key = wanted[i].second;
        m_savedRequested.insert(key);
        cache.requestMapColumn(dimension, static_cast<std::int32_t>(static_cast<std::uint32_t>(key)),
                               static_cast<std::int32_t>(static_cast<std::uint32_t>(key >> 32)), yLevel, m_savedSkip);
    }
}

void MiniMap::feedPyramid(int dimension, std::uint64_t now)
{
    if (dimension < 0) {
        return;
    }
    if (m_pyramid == nullptr) {
        m_pyramid = std::make_unique<mm::MapPyramid>();
    }
    const std::uint64_t world = blockwrite::worldGeneration();
    if (world != m_pyramidWorld || dimension != m_pyramidDimension || m_appliedY != m_pyramidY) {
        m_pyramidWorld = world;
        m_pyramidDimension = dimension;
        m_pyramidY = m_appliedY;
        m_pyramid->clear();
        m_pyramidKeys.clear();
        m_pyramidNext = 0;
        m_pyramidBuiltChunks = 0;
        m_savedRequested.clear();
        m_savedMode = -2;
    }
    if (now - m_pyramidLastFeed < kPyramidFeedMs) {
        return;
    }
    m_pyramidLastFeed = now;
    if (m_pyramidNext >= m_pyramidKeys.size()) {
        if (now - m_pyramidLastRound < kPyramidRoundMs) {
            return;
        }
        m_pyramidLastRound = now;
        em::chunkKeys(m_pyramidKeys);
        m_pyramidNext = 0;
    }
    static thread_local float cells[256][4];
    for (std::size_t n = 0; n < kPyramidFeedCount && m_pyramidNext < m_pyramidKeys.size(); ++n) {
        const std::uint64_t key = m_pyramidKeys[m_pyramidNext++];
        const auto x = static_cast<std::int32_t>(static_cast<std::uint32_t>(key));
        const auto z = static_cast<std::int32_t>(static_cast<std::uint32_t>(key >> 32));
        if (em::copyChunk(x, z, cells)) {
            m_pyramid->putChunk(x, z, cells);
        }
    }
}

void MiniMap::endSavedTerrain()
{
    m_savedListState = 0;
    m_savedList.clear();
    if (m_savedKeeping) {
        m_savedKeeping = false;
        em::setKeepChunks(em::defaultKeepChunks());
        em::requestTrim();
        m_savedRequested.clear();
        m_savedQueue.clear();
        TerrainCache::instance().takeMapColumns();
    }
}

void MiniMap::addBigImage(const std::string& path, tsukuyomi::Json& images)
{
    if (m_bigSentImages.contains(path)) {
        return;
    }
    std::ifstream file(std::filesystem::path(toUtf16(path)), std::ios::binary);
    if (!file) {
        return;
    }
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (file.bad() || bytes.empty()) return;
    images[path] = "data:image/png;base64," + bot::base64::encode(bytes);
    m_bigSentImages.insert(path);
}

void MiniMap::refreshBigState(void* player, const float* position)
{
    using json = tsukuyomi::Json;
    mm::BigView view;
    bool hover = false;
    int hoverX = 0;
    int hoverZ = 0;
    {
        std::lock_guard lock(m_bigMutex);
        view = m_bigView;
        hover = m_bigHover;
        hoverX = m_bigHoverX;
        hoverZ = m_bigHoverZ;
    }
    json state = json::object();
    if (m_bigHasBuilt) {
        state["built"] = {{"x", m_bigBuilt[0]}, {"z", m_bigBuilt[1]}, {"w", m_bigBuilt[2]}, {"h", m_bigBuilt[3]}};
    }
    const int feetX = static_cast<int>(std::floor(position[0]));
    const int feetY = static_cast<int>(std::floor(position[1]));
    const int feetZ = static_cast<int>(std::floor(position[2]));
    void* const feetRegion = blockwrite::renderRegion();
    m_bigLastBiome.clear();
    if (void* const chunk = feetRegion != nullptr ? chunkmem::gridChunkAt(feetRegion, feetX, feetZ) : nullptr; chunk != nullptr) {
        m_bigLastBiome.clear();
        char biome[64] = {};
        if (chunkmem::biomeName(chunkmem::biomeAt(chunk, feetX, feetY, feetZ), biome, sizeof(biome))) {
            m_bigLastBiome = biome;
        }
    }
    state["p"] = {{"x", position[0]}, {"z", position[2]}, {"label", modtext::format("tsukuyomi.hud.miniMap.playerCoordinates", "X: %s  Y: %s  Z: %s",
        {std::format("{:.0f}", std::floor(position[0]) + 0.0f), std::format("{:.0f}", std::floor(position[1]) + 0.0f),
         std::format("{:.0f}", std::floor(position[2]) + 0.0f)})}, {"b", m_bigLastBiome}};
    if (hover) {
        em::PositionInfo info;
        const bool found = em::queryPosition(static_cast<float>(hoverX) + 0.5f, static_cast<float>(hoverZ) + 0.5f, info)
                           && info.block[0] != 0;
        json entry = json::object();
        if (found) {
            entry["label"] = modtext::format("tsukuyomi.hud.miniMap.cursorCoordinates", "Cursor: %s, %s, %s",
                {std::to_string(hoverX), std::to_string(static_cast<int>(std::floor(info.y))), std::to_string(hoverZ)});
            entry["n"] = info.block;
            entry["b"] = info.biome;
        } else {
            entry["label"] = modtext::format("tsukuyomi.hud.miniMap.cursorCoordinatesFlat", "Cursor: %s, %s",
                {std::to_string(hoverX), std::to_string(hoverZ)});
        }
        state["h"] = entry;
    } else {
        state["h"] = nullptr;
    }
    if (m_iconsReady) {
        if (m_bigState.load() == BigState::Opening) {
            m_bigSentImages.clear();
        }
        json images = json::object();
        float yaw = 0.0f;
        if (readYaw(player, yaw)) {
            const std::string arrow = iconPath(mm::arrowFileName(0, mm::directionIndex(yaw)));
            addBigImage(arrow, images);
            state["self"] = {{"i", arrow}, {"x", position[0]}, {"z", position[2]}};
        }
        const float center[3] = {view.centerX, 0.0f, view.centerZ};
        collectDrafts(player, center, std::max(view.width, view.height) + view.height / 4);
        json markers = json::array();
        const auto add = [&](const Draft& draft) {
            addBigImage(draft.path, images);
            markers.push_back({{"i", draft.path}, {"x", draft.worldX}, {"z", draft.worldZ}, {"mob", draft.mob}});
        };
        for (const Draft& draft : m_mobDrafts) add(draft);
        for (const Draft& draft : m_playerDrafts) add(draft);
        state["m"] = std::move(markers);
        if (!images.empty()) {
            state["imgs"] = std::move(images);
        }
    }
    json points = json::array();
    for (const Waypoints::MapPoint& point : Waypoints::instance().mapPoints()) {
        points.push_back({{"n", point.name}, {"x", point.x}, {"z", point.z}, {"c", waypoints::formatColor(point.rgb)},
                          {"f", point.foreign}, {"d", point.foreign ? (m_lastDimension == kNetherId ? "overworld" : "nether") : ""}});
    }
    state["w"] = std::move(points);
    state["y"] = {{"label", modtext::format("tsukuyomi.hud.miniMap.heightValue", "Map Y: %s", {std::to_string(m_appliedY)})},
                  {"auto", m_yMode.load(std::memory_order_relaxed) == 0}};
    if (!m_bigToast.key.empty()) {
        state["toast"] = std::exchange(m_bigToast, modtext::Text{}).resolve();
    }
    std::lock_guard lock(m_bigMutex);
    if (m_bigPush.contains("imgs")) {
        if (!state.contains("imgs")) state["imgs"] = json::object();
        state["imgs"].update(m_bigPush["imgs"]);
    }
    m_bigPush = std::move(state);
}

void MiniMap::restoreBigRoot(void* view)
{
    m_bigState.store(BigState::Closed);
    m_bigWantClose.store(false);
    m_bigWantPop.store(false);
    const auto booted = std::find(m_bigBootedViews.begin(), m_bigBootedViews.end(), view);
    if (booted != m_bigBootedViews.end()) {
        m_bigBootedViews.erase(booted);
        const bool held = m_bigHeldContext != nullptr && m_bigHeldContext == oreuiscript::context(view);
        if (held) m_bigHeldContext = nullptr;
        oreuiscript::execute(view, held ? "window.__tkMapRestore&&window.__tkMapRestore(true);"
                                        : "window.__tkMapRestore&&window.__tkMapRestore(false);");
    }
    m_bigHoldContext = nullptr;
    if (m_bigBootedViews.empty()) {
        m_bigScreenUp.store(false);
        m_bigHeldContext = nullptr;
    }
}

void MiniMap::onBundleHeld()
{
    m_bigHeldContext = m_bigHoldContext;
    m_bigHoldContext = nullptr;
    static std::atomic<int> told{0};
    if (told.fetch_add(1) < 1) log().info(L"MiniMap: the big map opened without running the game's script bundle");
}

void MiniMap::onViewAdvance(void* view)
{
    if (!m_bigScreenUp.load()) {
        return;
    }
    const std::uint64_t now = GetTickCount64();
    if (m_bigAdvancesSinceView.fetch_add(1) + 1 >= kBigWorldGoneAdvances && now - m_bigLastViewAt.load() > kBigWorldGoneMs) {
        restoreBigRoot(view);
        return;
    }
    const BigState state = m_bigState.load();
    if (state == BigState::Closed) {
        return;
    }
    m_bigLastAdvanceFrame.store(GameData::instance().now().frame);
    m_bigLastAdvanceAt.store(now);
    if (state == BigState::Opening) {
        if (GameData::instance().uiPassed(m_bigOpenedAt.load(), m_bigOpenedFrame.load(), kBigArmMs)) {
            m_bigState.store(BigState::Open);
        }
        if (std::find(m_bigBootedViews.begin(), m_bigBootedViews.end(), view) == m_bigBootedViews.end()) {
            const bool anyState = GameData::instance().uiPassed(m_bigOpenedAt.load(), m_bigOpenedFrame.load(), kBigBootAnyStateMs);
            m_bigCanBoot = false;
            oreuiscript::execute(view, anyState
                ? "if(window.engine&&document.head&&!window.__tkMapDone)engine.TriggerEvent('tk:mm:can');"
                : "if(window.engine&&document.head&&!window.__tkMapDone&&document.readyState==='loading')engine.TriggerEvent('tk:mm:can');");
            if (m_bigCanBoot) {
                m_bigHoldContext = anyState ? nullptr : oreuiscript::context(view);
                m_bigBootedViews.push_back(view);
                std::string boot;
                {
                    std::lock_guard lock(m_bigMutex);
                    boot = m_bigBootText;
                }
                oreuiscript::execute(view, boot.c_str());
            }
        }
    }
    if (std::find(m_bigBootedViews.begin(), m_bigBootedViews.end(), view) == m_bigBootedViews.end()) {
        return;
    }
    if (m_bigWantClose.load()) {
        oreuiscript::execute(view, "if(window.__tkMapClose){engine.TriggerEvent('tk:mm:closing');window.__tkMapClose();}");
    }
    tsukuyomi::Json snapshot;
    {
        std::lock_guard lock(m_bigMutex);
        snapshot.swap(m_bigPush);
    }
    if (!snapshot.empty()) {
        const auto text = "window.__tkMapUpdate&&window.__tkMapUpdate(" + snapshot.dump(-1, ' ', true, tsukuyomi::Json::error_handler_t::replace) + ");";
        oreuiscript::execute(view, text.c_str());
    }
}

void MiniMap::onScriptEvent(const char* text)
{
    if (std::strcmp(text, "can") == 0) {
        m_bigCanBoot = true;
    } else if (std::strcmp(text, "closing") == 0) {
        m_bigWantClose.store(false);
    } else if (std::strcmp(text, "close") == 0) {
        m_bigHoldContext = nullptr;
        m_bigState.store(BigState::Closed);
        m_bigWantPop.store(true);
        m_bigSaveConfig.store(true);
    } else if (text[0] == 'v' && text[1] == ':') {
        mm::BigView view;
        if (mm::parseBigView(text + 2, view)) {
            m_bigHeight.store(std::clamp(view.height, mm::kBigMinHeight, mm::kBigMaxHeight));
            std::lock_guard lock(m_bigMutex);
            m_bigView = view;
            ++m_bigViewVersion;
        }
    } else if (text[0] == 'h' && text[1] == ':') {
        int x = 0;
        int z = 0;
        const bool on = mm::parseBigHover(text + 2, x, z);
        std::lock_guard lock(m_bigMutex);
        m_bigHover = on;
        m_bigHoverX = x;
        m_bigHoverZ = z;
    } else if (text[0] == 'w' && text[1] == ':') {
        int x = 0;
        int z = 0;
        if (mm::parseBigHover(text + 2, x, z)) {
            std::lock_guard lock(m_bigMutex);
            if (m_bigAdds.size() < 8) m_bigAdds.emplace_back(x, z);
        }
    } else if (text[0] == 'y' && text[1] == ':') {
        std::lock_guard lock(m_bigMutex);
        if (std::strcmp(text + 2, "auto") == 0) {
            m_bigYAuto = true;
            m_bigYStep = 0;
        } else if (std::strcmp(text + 2, "+8") == 0 || std::strcmp(text + 2, "-8") == 0) {
            m_bigYAuto = false;
            m_bigYStep = std::clamp(m_bigYStep + (text[2] == '+' ? kYStep : -kYStep), kMinY - kMaxY, kMaxY - kMinY);
        }
    } else if (text[0] == 'l' && text[1] == ':') {
        static std::atomic<int> told{0};
        if (told.fetch_add(1) < 32) {
            log().info(L"MiniMap (js): {}", toUtf16(clickgui::percentDecode(text + 2)));
        }
    }
}

void MiniMap::onUpdate()
{
    if (m_bigSaveConfig.exchange(false)) {
        ModuleManager::instance().saveConfig();
    }
    if (!m_bigKey.triggered()) {
        return;
    }
    if (bigMapOpen()) {
        m_bigWantClose.store(true);
    } else if (enabled() && available() && input::isInGameplay() && ClickGui::instance().available()
               && !ClickGui::instance().isOpen() && !writes::blocked("ClickGUI")) {
        m_bigWantOpen.store(true);
    }
}

void MiniMap::shutdown()
{
    m_viewGate.close();
    m_stopping.store(true);
    const auto deadline = GetTickCount64() + 500;
    while (em::running() && GetTickCount64() < deadline) Sleep(10);
    if (em::running()) {
        notice::failOnce("MiniMap.unload", L"MiniMap: waiting for the game to close the map.", "Unloading waits for the map to close.");
        const auto more = GetTickCount64() + 10'000;
        while (em::running() && GetTickCount64() < more) Sleep(10);
        if (em::running()) {
            log().warn(L"MiniMap: the map did not stop within 10 s; the DLL stays loaded");
            Client::instance().markUnsafeToUnload();
        }
    }
    publish();
    if (m_definitionRegistered.load(std::memory_order_relaxed)) {
        clearTexts();
    }
}

MenuItem MiniMap::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    children.push_back(menu::toggle(
        L"Show on HUD", [this] { return m_showHud.load(std::memory_order_relaxed); },
        [this] {
            m_showHud.store(!m_showHud.load(std::memory_order_relaxed), std::memory_order_relaxed);
            publish();
        }));
    children.push_back(menu::keybind(
        L"Big map key", [this] { return m_bigKey.combo(); },
        [this](std::vector<int> combo) { m_bigKey.set(std::move(combo)); }, {}));

    std::vector<std::wstring> ranges;
    for (std::size_t i = 0; i < mm::kRanges.size(); ++i) {
        ranges.emplace_back(mm::rangeLabel(static_cast<int>(i)));
    }
    MenuItem range = menu::choice(
        L"Range", std::move(ranges), [this] { return m_rangeIndex.load(std::memory_order_relaxed); },
        [this](int value) { m_rangeIndex.store(mm::clampRangeIndex(value), std::memory_order_relaxed); });
    range.choiceSlider = true;
    children.push_back(std::move(range));
    children.push_back(menu::choice(
        L"Y level", {L"Auto", L"Custom"}, [this] { return m_yMode.load(std::memory_order_relaxed); },
        [this](int value) { m_yMode.store(std::clamp(value, 0, 1), std::memory_order_relaxed); }));
    MenuItem customY = menu::number(
        L"Custom Y", [this] { return static_cast<float>(m_customY.load(std::memory_order_relaxed)); },
        [this](float value) {
            if (std::isfinite(value)) m_customY.store(std::clamp(static_cast<int>(std::lround(value)), kMinY, kMaxY), std::memory_order_relaxed);
        },
        true, static_cast<float>(kMinY), static_cast<float>(kMaxY));
    customY.available = [this] { return m_yMode.load(std::memory_order_relaxed) == 1; };
    children.push_back(std::move(customY));
    children.push_back(menu::toggle(
        L"Show other players", [this] { return m_showPlayers.load(std::memory_order_relaxed); },
        [this] { m_showPlayers.store(!m_showPlayers.load(std::memory_order_relaxed), std::memory_order_relaxed); }));
    children.push_back(menu::toggle(
        L"Show mobs", [this] { return m_showMobs.load(std::memory_order_relaxed); },
        [this] { m_showMobs.store(!m_showMobs.load(std::memory_order_relaxed), std::memory_order_relaxed); }));

    MenuItem edit = menu::action(L"Edit position", [] { HUDEditor::instance().requestOpen(); });
    edit.value = [] { return std::wstring(L"Open"); };
    edit.available = [this] { return m_showHud.load(std::memory_order_relaxed); };
    children.push_back(std::move(edit));
    MenuItem reset = menu::action(L"Reset position", [this] { setHudPlacement({mm::kDefaultAnchor, 0, 0}); });
    reset.value = [] { return std::wstring(L"Reset"); };
    children.push_back(std::move(reset));

    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void MiniMap::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_rangeIndex.store(mm::clampRangeIndex(Config::getInt(section, "range", mm::kDefaultRangeIndex)), std::memory_order_relaxed);
    m_anchor.store(invhud::clampAnchor(Config::getInt(section, "anchor", mm::kDefaultAnchor)), std::memory_order_relaxed);
    m_offsetX.store(invhud::clampOffset(Config::getInt(section, "offsetX", 0)), std::memory_order_relaxed);
    m_offsetY.store(invhud::clampOffset(Config::getInt(section, "offsetY", 0)), std::memory_order_relaxed);
    m_showPlayers.store(Config::getBool(section, "showPlayers", true), std::memory_order_relaxed);
    m_showMobs.store(Config::getBool(section, "showMobs", false), std::memory_order_relaxed);
    m_showHud.store(Config::getBool(section, "showHud", true), std::memory_order_relaxed);
    const auto yLevel = section.find("yLevel");
    m_yMode.store(yLevel != section.end() && yLevel->is_string() && yLevel->get<std::string>() == "custom" ? 1 : 0,
                  std::memory_order_relaxed);
    m_customY.store(std::clamp(Config::getInt(section, "customY", 64), kMinY, kMaxY), std::memory_order_relaxed);
    m_bigHeight.store(std::clamp(Config::getInt(section, "bigHeight", mm::kBigDefaultHeight), mm::kBigMinHeight, mm::kBigMaxHeight),
                      std::memory_order_relaxed);
    if (const auto it = section.find("bigKeys"); it != section.end() && it->is_array()) {
        std::vector<int> combo;
        for (const auto& value : *it) {
            if (value.is_number_integer()) combo.push_back(value.get<int>());
        }
        m_bigKey.set(std::move(combo));
    }
}

void MiniMap::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["range"] = m_rangeIndex.load(std::memory_order_relaxed);
    section["anchor"] = m_anchor.load(std::memory_order_relaxed);
    section["offsetX"] = m_offsetX.load(std::memory_order_relaxed);
    section["offsetY"] = m_offsetY.load(std::memory_order_relaxed);
    section["showPlayers"] = m_showPlayers.load(std::memory_order_relaxed);
    section["showMobs"] = m_showMobs.load(std::memory_order_relaxed);
    section["showHud"] = m_showHud.load(std::memory_order_relaxed);
    section["yLevel"] = m_yMode.load(std::memory_order_relaxed) == 1 ? "custom" : "auto";
    section["customY"] = m_customY.load(std::memory_order_relaxed);
    section["bigHeight"] = m_bigHeight.load(std::memory_order_relaxed);
    section["bigKeys"] = m_bigKey.combo();
}

}
