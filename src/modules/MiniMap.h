#pragma once

#include "core/ShutdownGate.h"
#include "game/ModText.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

#include "game/DebugScreenWorld.h"
#include "game/InventoryHudLayout.h"
#include "game/MiniMapLogic.h"
#include "game/MiniMapPyramid.h"
#include "game/PlayerListMemory.h"
#include "input/Hotkey.h"
#include "modules/HUDEditor.h"
#include "modules/Module.h"
#include "modules/TerrainCache.h"

namespace tsukuyomi {

class MiniMap : public Module, public HudPlaceable {
public:
    static MiniMap& instance();

    const wchar_t* name() const override { return L"MiniMap"; }
    bool available() const override;

    bool hudShown() const override { return enabled() && available() && m_showHud.load(std::memory_order_relaxed); }
    hudplace::Size hudSize() const override;
    hudplace::Placement hudPlacement() const override;
    void setHudPlacement(const hudplace::Placement& placement) override;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;

    void onScansReady() override;
    void shutdown() override;

    void onPlayerViewUpdate();
    bool isBigMapOpen() const { return bigMapOpen(); }
    void onViewAdvance(void* view);
    void restoreBigRoot(void* view);
    void onScriptEvent(const char* text);
    bool holdsBundleOf(void* context) const { return context != nullptr && context == m_bigHoldContext && bigMapOpen(); }
    void onBundleHeld();

protected:
    void onEnabledChanged(bool) override { publish(); }
    void onUpdate() override;

private:
    struct Face {
        std::string onMap, offMap;
        std::uint64_t retryAt = 0;
        int failures = 0;
        std::uint64_t seen = 0;
    };

    struct Draft {
        std::string path;
        float x = 0.0f, y = 0.0f;
        float distance = 0.0f;
        float worldX = 0.0f, worldZ = 0.0f;
        bool mob = false;
    };

    MiniMap() = default;

    static void onHudCreated(void* ctrl);
    void publish();
    void hideMarkers(int from);
    void updateMarkers(void* player, const float* position);
    void collectDrafts(void* player, const float* position, int range);
    bool bigMapOpen() const { return m_bigState.load(std::memory_order_relaxed) != BigState::Closed; }
    void pumpBigMap();
    void updateBigMap(void* player, const float* position, std::uint64_t now);
    void refreshBigState(void* player, const float* position);
    bool pumpSavedTerrain(const minimap::BigView& view, const float* position, int dimension, int yLevel, std::uint64_t now, bool keepFar, int level = -1);
    void endSavedTerrain();
    void feedPyramid(int dimension, std::uint64_t now);
    void requestSavedForPyramid(const minimap::BigView& view, int dimension, int yLevel, std::uint64_t now);
    void addBigImage(const std::string& path, tsukuyomi::Json& images);
    void collectPlayers(void* player, const float* position, int range, std::uint64_t now);
    void collectMobs(void* player, const float* position, int range);
    const std::string& mobFacePath(const char* name);
    void placeDraft(int slot, const Draft& draft);
    bool prepareIcons();
    std::string iconPath(const std::string& file) const;
    const Face& faceOf(const void* skin, const char* name, std::uint64_t now);
    std::string writeFace(const std::vector<std::uint8_t>& rgba, int side) const;
    void clearTexts();
    int wantedY(int dimension) const;
    void applyY(int dimension);
    void addBigWaypoint(int x, int z, const float* position);

    std::atomic<int> m_yMode{0};
    std::atomic<int> m_customY{64};
    std::atomic<int> m_rangeIndex{minimap::kDefaultRangeIndex};
    std::atomic<int> m_anchor{minimap::kDefaultAnchor};
    std::atomic<int> m_offsetX{0};
    std::atomic<int> m_offsetY{0};
    std::atomic<bool> m_showPlayers{true};
    std::atomic<bool> m_showMobs{false};
    std::atomic<bool> m_showHud{true};
    std::atomic<bool> m_definitionRegistered{false};
    ShutdownGate m_viewGate;
    std::atomic<bool> m_stopping{false};

    enum class BigState { Closed, Opening, Open };
    Hotkey m_bigKey;
    std::atomic<BigState> m_bigState{BigState::Closed};
    std::atomic<bool> m_bigWantOpen{false};
    std::atomic<bool> m_bigWantClose{false};
    std::atomic<bool> m_bigWantPop{false};
    std::atomic<bool> m_bigSaveConfig{false};
    std::atomic<std::uint64_t> m_bigOpenedAt{0};
    std::atomic<std::uint64_t> m_bigLastAdvanceAt{0};
    std::atomic<std::uint64_t> m_bigOpenedFrame{0};
    std::atomic<std::uint64_t> m_bigLastAdvanceFrame{0};
    std::atomic<std::uint64_t> m_bigLastViewAt{0};
    std::atomic<int> m_bigAdvancesSinceView{0};
    std::atomic<bool> m_bigScreenUp{false};
    std::atomic<int> m_bigHeight{minimap::kBigDefaultHeight};
    std::mutex m_bigMutex;
    minimap::BigView m_bigView;
    int m_bigViewVersion = 0;
    bool m_bigHover = false;
    int m_bigHoverX = 0, m_bigHoverZ = 0;
    tsukuyomi::Json m_bigPush;
    std::string m_bigBootText;
    std::vector<std::pair<int, int>> m_bigAdds;
    int m_bigYStep = 0;
    bool m_bigYAuto = false;
    std::vector<void*> m_bigBootedViews;
    bool m_bigCanBoot = false;
    void* m_bigHoldContext = nullptr;
    void* m_bigHeldContext = nullptr;
    modtext::Text m_bigToast;
    int m_bigBuiltVersion = -1;
    std::uint64_t m_bigLastBuild = 0;
    float m_bigBuildCostMs = 0.0f;
    std::uint64_t m_bigLastState = 0;
    float m_bigBuilt[4] = {};
    bool m_bigHasBuilt = false;
    std::string m_bigLastBiome;
    std::set<std::string> m_bigSentImages;
    std::uint64_t m_savedWorld = ~std::uint64_t{0};
    bool m_savedFailed = false;
    bool m_savedKeeping = false;
    int m_savedDimension = -1;
    std::uint64_t m_savedLastRequest = 0;
    std::uint64_t m_savedLastInsert = 0;
    std::vector<TerrainCache::MapColumn> m_savedQueue;
    std::shared_ptr<const std::vector<std::uint32_t>> m_savedSkip;
    std::unordered_set<std::uint64_t> m_savedRequested;
    std::unique_ptr<minimap::MapPyramid> m_pyramid;
    std::uint64_t m_pyramidWorld = ~std::uint64_t{0};
    int m_pyramidDimension = -1;
    int m_pyramidY = 0;
    std::vector<std::uint64_t> m_pyramidKeys;
    std::size_t m_pyramidNext = 0;
    std::uint64_t m_pyramidLastRound = 0;
    std::uint64_t m_pyramidLastFeed = 0;
    std::size_t m_pyramidBuiltChunks = 0;
    int m_savedMode = -2;
    int m_savedListState = 0;
    std::vector<std::pair<int, int>> m_savedList;

    bool m_iconsReady = false;
    bool m_iconsFailed = false;
    std::filesystem::path m_iconDirectory;
    std::filesystem::path m_faceDirectory;
    std::map<const void*, Face> m_faces;
    bool m_loggedFace = false;
    std::filesystem::path m_resourcePacks;
    std::map<std::string, std::string, std::less<>> m_mobFaces;
    bool m_loadedMobFace = false;
    bool m_loggedMobFace = false;
    bool m_loggedMobLimit = false;
    std::vector<Draft> m_playerDrafts;
    std::vector<Draft> m_mobDrafts;
    std::vector<debugworld::MobSighting> m_sightings;
    std::uint64_t m_lastTick = 0;
    std::uint64_t m_lastMarkers = 0;
    std::uint64_t m_lastBuild = 0;
    float m_lastBuiltPosition[3] = {};
    std::uint64_t m_firstView = 0;
    int m_appliedRange = 0;
    int m_appliedY = 0;
    int m_lastDimension = -1;
    int m_lastDirection = -1;
    int m_shownMarkers = 0;
    bool m_loggedTooMany = false;
    bool m_loggedLevel = false;
    std::string m_lastMapName;
    std::vector<std::string> m_lastMarkerPaths;
    std::vector<playerlist::mem::RawPlayer> m_rawPlayers;
    const void* m_levelVtable = nullptr;
    int m_playersField = 0;
    const void* m_fetchActor = nullptr;
};

}
