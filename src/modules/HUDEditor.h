#pragma once

#include <atomic>
#include <cstdint>
#include <vector>

#include "game/HudPlacement.h"
#include "input/Hotkey.h"
#include "modules/Module.h"

namespace tsukuyomi {

class HudPlaceable {
public:
    virtual ~HudPlaceable() = default;
    virtual bool hudShown() const = 0;
    virtual hudplace::Size hudSize() const = 0;
    virtual hudplace::Placement hudPlacement() const = 0;
    virtual void setHudPlacement(const hudplace::Placement& placement) = 0;
};

class HUDEditor : public Module {
public:
    static HUDEditor& instance();

    const wchar_t* name() const override { return L"HUDEditor"; }
    bool available() const override;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;
    void onScansReady() override;
    void shutdown() override;

    void requestOpen();
    void onPlayerViewUpdate();
    void pump();
    void onWheelClosed();
    float guiScale() const { return m_guiScaleFn != nullptr && m_guiDataField != 0 ? readGuiScale() : 0; }

private:
    HUDEditor() = default;

    static void onHudCreated(void* ctrl);
    void setEditing(bool editing);
    void openWhenReady(std::uint64_t requestedAt, std::uint64_t now);
    void drag();
    float readGuiScale() const;

    Hotkey m_openKey;
    void* m_guiScaleFn = nullptr;
    std::int32_t m_guiDataField = 0;
    bool m_ready = false;

    std::atomic<std::uint64_t> m_requestedAt{0};
    std::atomic<bool> m_closesItself{false};
    std::atomic<bool> m_open{false};
    std::atomic<bool> m_closed{false};
    std::atomic<float> m_scale{0.0f};

    int m_worldScreens = 0;
    int m_poppedAt = 0;
    std::uint64_t m_countedAt = 0;

    HudPlaceable* m_grabbed = nullptr;
    float m_grabX = 0;
    float m_grabY = 0;
    bool m_wasDown = false;
    int m_pointerButton = -1;
};

}
