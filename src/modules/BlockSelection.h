#pragma once

#include <atomic>
#include <cstdint>

#include "memory/Patch.h"
#include "modules/Module.h"

namespace tsukuyomi {

class HookManager;

class BlockSelection : public Module {
public:
    static BlockSelection& instance();

    const wchar_t* name() const override { return L"BlockSelection"; }
    bool available() const override { return m_hooked.load(std::memory_order_acquire); }

    void installHook(HookManager& hooks);
    void shutdown() override;

    static void drawLate(void* lrp, void* screen);

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;

    enum Draw : int { kGame = 0, kOutline = 1, kOverlay = 2, kBoth = 3, kDrawCount };

    static constexpr float kOverlayRgba[4] = {1.0F, 1.0F, 1.0F, 0.35F};
    static constexpr std::uint32_t kDefaultOutlineRgb = 0x000000, kDefaultOverlayRgb = 0xFFFFFF;
    static constexpr int kDefaultOutlineOpacity = 100, kDefaultOverlayOpacity = 35;
    static constexpr int kDefaultRainbowSpeed = 4;
    static constexpr float kDefaultOutlineWidth = 1.0F, kMaxOutlineWidth = 10.0F;

    struct Look {
        bool through = true;
        bool custom = false;
        int draw = kGame;
        float outline[4]{};
        float overlay[4]{};
        float width = kDefaultOutlineWidth;
    };
    Look look() const;

private:
    BlockSelection() = default;

    std::atomic<bool> m_hooked{false};
    std::atomic<bool> m_drawPatched{false};
    std::atomic<bool> m_outlineColored{false};
    std::atomic<bool> m_overlayColored{false};
    std::atomic<bool> m_widthReady{false};

    std::atomic<bool> m_through{true};
    std::atomic<bool> m_custom{false};
    std::atomic<int> m_draw{kGame};
    std::atomic<std::uint32_t> m_outlineRgb{kDefaultOutlineRgb};
    std::atomic<std::uint32_t> m_overlayRgb{kDefaultOverlayRgb};
    std::atomic<int> m_outlineOpacity{kDefaultOutlineOpacity};
    std::atomic<int> m_overlayOpacity{kDefaultOverlayOpacity};
    std::atomic<bool> m_rainbow{false};
    std::atomic<int> m_rainbowSpeed{kDefaultRainbowSpeed};
    std::atomic<float> m_outlineWidth{kDefaultOutlineWidth};

    Patch m_overlayPatch;
    Patch m_overlayItemPatch;
    Patch m_outlinePatch;
    Patch m_drawOutlinePatch;
    Patch m_drawOverlayPatch;
    Patch m_overlayFacesPatch;
};

}
