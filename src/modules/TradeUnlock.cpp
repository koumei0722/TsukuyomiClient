#include "modules/TradeUnlock.h"

#include "game/TradeUi.h"
#include "memory/Scanner.h"

namespace tsukuyomi {

namespace {
namespace cui = containerui;

constexpr char kTradeResult[] = "trade2_result_item";
constexpr int kMaxTiers = 8;
constexpr int kRecountTicks = 30;

int topTier(void* ctrl)
{
    int top = -1;
    for (int tier = 0; tier < kMaxTiers && tradeui::offer(ctrl, tier, 0) != nullptr; ++tier) {
        top = tier;
    }
    return top;
}
}

TradeUnlock& TradeUnlock::instance()
{
    static TradeUnlock module;
    return module;
}

bool TradeUnlock::available() const
{
    return cui::available() && tradeui::available() && Scanner::instance().found(Target::TradeCurrentTier);
}

void TradeUnlock::onScansReady()
{
    if (available()) {
        cui::addObserver(this);
    }
}

void TradeUnlock::shutdown()
{
    cui::removeObserver(this);
    tradeui::setUnlockTier(-1);
    m_unlockedTier.store(-1, std::memory_order_release);
}

void TradeUnlock::release()
{
    m_counted = false;
    m_ticksSinceCount = 0;
    if (m_unlockedTier.exchange(-1, std::memory_order_acq_rel) >= 0) {
        tradeui::setUnlockTier(-1);
        cui::requestRefresh();
    }
}

void TradeUnlock::onScreenTick()
{
    void* const ctrl = enabled() && cui::collectionSize(kTradeResult) > 0 ? cui::screenController() : nullptr;
    if (ctrl == nullptr) {
        release();
        return;
    }
    if (m_counted && ++m_ticksSinceCount < kRecountTicks) {
        return;
    }
    m_ticksSinceCount = 0;
    tradeui::setClientScreen(ctrl);
    const int top = topTier(ctrl);
    m_counted = top >= 0;
    const int applied = tradeui::setUnlockTier(top) ? top : -1;
    if (m_unlockedTier.exchange(applied, std::memory_order_acq_rel) != applied) {
        cui::requestRefresh();
    }
}

void TradeUnlock::onScreenLost()
{
    tradeui::setClientScreen(nullptr);
    tradeui::setUnlockTier(-1);
    m_unlockedTier.store(-1, std::memory_order_release);
    m_counted = false;
    m_ticksSinceCount = 0;
}

}
