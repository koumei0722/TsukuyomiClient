#pragma once

#include <atomic>
#include <cstdint>

#include "game/InventoryHudLayout.h"
#include "modules/HUDEditor.h"
#include "modules/Module.h"

namespace tsukuyomi {

class InventoryHUD : public Module, public HudPlaceable {
public:
    static InventoryHUD& instance();

    const wchar_t* name() const override { return L"InventoryHUD"; }
    bool available() const override;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;

    void onScansReady() override;
    void shutdown() override;

    bool hudShown() const override { return enabled() && available(); }
    hudplace::Size hudSize() const override;
    hudplace::Placement hudPlacement() const override;
    void setHudPlacement(const hudplace::Placement& placement) override;

    int anchor() const { return m_anchor.load(std::memory_order_relaxed); }
    int offsetX() const { return m_offsetX.load(std::memory_order_relaxed); }
    int offsetY() const { return m_offsetY.load(std::memory_order_relaxed); }

protected:
    void onUpdate() override;
    void onEnabledChanged(bool enabled) override;

private:
    std::atomic<bool> m_bindingFailed{false};
    InventoryHUD() = default;

    void publish();

    static void onHudCreated(void* ctrl);

    std::atomic<int> m_anchor{invhud::kDefaultAnchor};
    std::atomic<int> m_offsetX{invhud::kDefaultOffsetX};
    std::atomic<int> m_offsetY{invhud::kDefaultOffsetY};
    std::atomic<bool> m_definitionRegistered{false};
    std::atomic<bool> m_shuttingDown{false};
};

}
