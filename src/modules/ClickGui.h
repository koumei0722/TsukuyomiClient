#pragma once
#include "core/ShutdownGate.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "core/Json.h"

#include "game/ClickGuiModel.h"
#include "input/Hotkey.h"
#include "modules/Module.h"

namespace tsukuyomi {

class ClickGui : public Module {
public:
    static ClickGui& instance();

    const wchar_t* name() const override { return L"ClickGUI"; }
    bool available() const override;
    bool openPage(const std::string& pageId);
    bool isOpen() const;
    bool openHiddenScreen();
    void requestClose() { if (m_state.load() != State::Closed) m_wantClose.store(true); }

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;
    void onScansReady() override;
    void shutdown() override;

    void onPlayerViewUpdate();
    void pumpEvents();
    void onViewAdvance(void* view);
    void onScriptEvent(const char* text);
    bool holdsBundleOf(void* context) const { return context != nullptr && context == m_holdContext && m_state.load() != State::Closed; }
    void onBundleHeld();
    void* routeDetour();
    void** routeOriginal();
    void* routeAddress() const;

protected:
    void onUpdate() override;

private:
    ClickGui() = default;
    ShutdownGate m_openGate;
    std::atomic_bool m_stopping{false};

    clickgui::Theme theme() const;
    void setColor(std::string clickgui::Theme::*field, const std::wstring& typed);
    void setPreset(int index);
    std::string stateJson();
    void refreshPage(bool force);
    void restoreRoot(void* view);

    Hotkey m_openKey{std::vector<int>{0x2D}};
    bool m_enabledWasInConfig = false;
    void* m_navigate = nullptr;

    enum class State { Closed, Opening, Open };
    std::atomic<State> m_state{State::Closed};
    std::atomic<bool> m_wantOpen{false};
    std::atomic<bool> m_wantPop{false};
    std::atomic<bool> m_wantClose{false};
    std::atomic<bool> m_wantKeyClose{false};
    std::atomic<std::uint64_t> m_openedAt{0};
    std::atomic<std::uint64_t> m_lastAdvanceAt{0};
    std::atomic<std::uint64_t> m_openedFrame{0};
    std::atomic<std::uint64_t> m_lastAdvanceFrame{0};
    std::atomic<std::uint64_t> m_lastViewAt{0};
    std::atomic<int> m_advancesSinceView{0};
    std::atomic<bool> m_screenUp{false};
    std::atomic<void*> m_lastBootedView{nullptr};
    std::atomic<void*> m_closingView{nullptr};
    std::atomic<std::uint64_t> m_closingPoppedAt{0};
    std::atomic<std::uint64_t> m_closingSeenAt{0};
    std::atomic<std::uint64_t> m_closingSeenFrame{0};
    bool closingViewBusy(std::uint64_t now);

    std::string m_bootText;
    std::vector<void*> m_bootedViews;
    bool m_canBoot = false;
    bool m_restoreAcknowledged = false;
    void* m_holdContext = nullptr;
    void* m_heldContext = nullptr;
    std::string m_lastState;
    std::uint64_t m_lastPushAt = 0;
    std::atomic<bool> m_forcePush{false};

    mutable std::mutex m_mutex;
    clickgui::Theme m_theme{clickgui::kPresets[0].accent, clickgui::kPresets[0].panel, clickgui::kPresets[0].text, 94};
    int m_preset = 0;
    int m_layout = 1;
    std::string m_tab;
    tsukuyomi::Json m_positions = tsukuyomi::Json::object();

    std::mutex m_eventMutex;
    std::vector<std::string> m_events;
    std::vector<clickgui::Event> m_viewEvents;
    std::string m_requestedPage;
    std::string m_page;
    bool m_pageBack = false;
    tsukuyomi::Json m_pageState;
    tsukuyomi::Json m_pageTabs = {{"Schematica", "placements"}};
    std::uint64_t m_pageBuiltAt = 0;
};

namespace clickgui {
void writeLangFileAtStartup();
}

}
