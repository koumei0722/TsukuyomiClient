#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "game/ContainerUi.h"
#include "modules/Module.h"

namespace tsukuyomi {

class TradeUnlock : public Module, public containerui::Listener {
public:
    static TradeUnlock& instance();

    const wchar_t* name() const override { return L"TradeUnlock"; }
    bool available() const override;

    void onScansReady() override;
    void shutdown() override;

    bool unlocked() const { return m_unlockedTier.load(std::memory_order_acquire) >= 0; }

    bool onSlotButton(std::uint32_t, int, const std::string&, int) override { return false; }
    void onScreenTick() override;
    void onScreenLost() override;

private:
    TradeUnlock() = default;

    void release();

    std::atomic<int> m_unlockedTier{-1};
    bool m_counted = false;
    int m_ticksSinceCount = 0;
};

}
