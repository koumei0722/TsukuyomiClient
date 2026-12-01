#pragma once

#include "core/ShutdownGate.h"

#include <atomic>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "game/LiquidViewLogic.h"
#include "modules/Module.h"
#include "render/BlockShape.h"

namespace tsukuyomi {

class HookManager;

class LiquidView : public Module {
public:
    static LiquidView& instance();

    const wchar_t* name() const override { return L"LiquidView"; }
    bool available() const override;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;
    void shutdown() override;

    void installHooks(HookManager& hooks);
    bool wantsLavaHooks() const;
    void onPlayerViewUpdate();

protected:
    void onEnabledChanged(bool enabled) override;

private:
    LiquidView() = default;

    static constexpr int kDefaultRange = 16;
    static constexpr int kMinRange = 4;
    static constexpr int kMaxRange = 32;
    static constexpr int kDefaultVertical = 8;
    static constexpr int kMinVertical = 2;
    static constexpr int kMaxVertical = 16;
    static constexpr int kDefaultBoxOpacity = 35;
    static constexpr int kDefaultLavaOpacity = 50;
    static constexpr int kMinLavaOpacity = 0;
    static constexpr int kMaxLavaOpacity = 100;
    static constexpr std::uint64_t kScanIntervalMs = 250;
    static constexpr std::uint64_t kRebuildDelayMs = 300;

    bool boxesAvailable() const;
    bool lavaAvailable() const;

    void scan(int feetX, int feetY, int feetZ);
    void publishBoxes();
    void clearBoxes();
    std::uint8_t sourceColorOf(const void* block);
    bool solid(const void* block);

    void updateLava(std::uint64_t now);
    bool resolveLiquids();

    std::atomic<bool> m_boxes{true};
    std::atomic<bool> m_lava{true};
    std::atomic<int> m_boxOpacity{kDefaultBoxOpacity};
    std::atomic<int> m_lavaOpacity{kDefaultLavaOpacity};
    std::atomic<int> m_range{kDefaultRange};
    std::atomic<int> m_vertical{kDefaultVertical};
    bool m_lavaHooked = false;

    blockshape::RequestBuilder m_builder;
    blockshape::Request m_lastSent;
    std::uint64_t m_sendVersion = 0;
    std::uint64_t m_shownVersion = 0;
    std::size_t m_cellCount = 0;
    bool m_sent = false;
    std::vector<shapegeom::Quad> m_faces;
    std::vector<shapegeom::Edge> m_lines;
    std::unordered_map<const void*, bool> m_solid;
    std::uint64_t m_lastScan = 0;
    std::uint64_t m_generation = ~0ULL;
    int m_drawnOpacity = -1;
    bool m_boxesDirty = false;
    bool m_boxesDrawn = false;
    static constexpr int kMaxSummaryLogs = 5;
    int m_summaryLogs = 0;
    bool m_summaryDone = false;
    std::unordered_map<const void*, std::uint8_t> m_sourceColor;

    bool m_lavaResolved = false;
    bool m_lavaBroken = false;
    ShutdownGate m_viewGate;
    bool m_appliedActive = false;
    int m_appliedAlpha = -1;
    std::uint64_t m_rebuildAt = 0;
    std::atomic<bool> m_unloadRebuild{false};
    std::atomic<bool> m_unloadDone{false};
};

}
