#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "input/Hotkey.h"
#include "modules/Module.h"

namespace tsukuyomi {

class AirPlace : public Module {
public:
    static AirPlace& instance();

    const wchar_t* name() const override { return L"AirPlace"; }

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;
    void onScansReady() override;
    void shutdown() override;

    bool active() const { return m_active.load(std::memory_order_acquire); }
    bool adjusting() const { return m_adjusting.load(std::memory_order_acquire); }
    float distance() const { return m_distance.load(std::memory_order_acquire); }
    float effectiveDistance() const;
    float shownDistance() const;

    bool blocksHotbarScroll() const { return adjusting(); }

    bool applyToHit(void* hit);

    void onPlayerViewUpdate();

    const void* outlineBlockAt(const void* pos) const;
    void noteOutlineBroken();

    static constexpr float kMinDistance = 1.0F;
    static constexpr float kMaxDistance = 12.0F;
    static constexpr float kDefaultDistance = 4.0F;
    static constexpr float kDistanceStep = 1.0F;

protected:
    void onUpdate() override;
    void onEnabledChanged(bool enabled) override;

private:
    AirPlace() = default;

    Hotkey m_key;
    std::atomic<float> m_distance{kDefaultDistance};
    std::atomic<bool> m_active{false};
    std::atomic<bool> m_adjusting{false};
    std::atomic<float> m_reach{0.0F};

    int m_wheelLeftButton = -1;
    int m_wheelRightButton = -1;
    std::uint64_t m_wheelLeftSeen = 0;
    std::uint64_t m_wheelRightSeen = 0;

    std::atomic<unsigned long long> m_changedAt{0};
    bool m_barShown = false;
    std::string m_lastBar;
    static constexpr unsigned long long kShownMs = 1500;

    std::atomic<bool> m_loggedApply{false};

    std::atomic<bool> m_selected{false};
    std::atomic<std::int32_t> m_selX{0}, m_selY{0}, m_selZ{0};
    std::atomic<const void*> m_outlineBlock{nullptr};
    std::atomic<std::uint64_t> m_outlineGeneration{~0ULL};
};

}
