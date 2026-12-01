#pragma once

#include <atomic>
#include <chrono>

#include "input/Hotkey.h"

namespace tsukuyomi {

class Client {
public:
    static Client& instance();

    bool run();

    void requestUnload();
    void markUnsafeToUnload() { m_unsafeToUnload.store(true, std::memory_order_release); }
    bool unloadRequested() const;

private:
    Client() = default;

    void startup();
    void mainLoop();
    bool shutdown();

    void registerModules();
    void loadHotkeys();

    bool m_settingsSavePending = false;
    bool m_startupComplete = false;
    bool m_lateHooksDone = false;
    std::chrono::steady_clock::time_point m_settingsSaveAt{};
    std::chrono::steady_clock::time_point m_settingsCheckAt{};

    std::atomic<bool> m_unloadRequested{false};
    std::atomic<bool> m_unsafeToUnload{false};

    Hotkey m_unloadKey;
};

}
