#pragma once

#include "game/ModText.h"
#include <mutex>
#include <string>
#include <vector>

#include "modules/Module.h"

namespace tsukuyomi {

class ModuleManager {
public:
    static ModuleManager& instance();

    void registerModule(Module* module);
    const std::vector<Module*>& modules() const { return m_modules; }

    void loadConfig();
    void saveConfig();
    void applyWriteBlocks();
    void onScansReady();
    void update();
    void shutdown();

    std::vector<MenuItem> buildMenuItems();

    void postToggleNotice(const wchar_t* moduleName, bool enabled);
    void postNotice(modtext::Text text, bool prefix = false);
    void pumpToggleNotices();

private:
    ModuleManager() = default;

    std::vector<Module*> m_modules;

    std::mutex m_noticeMutex;
    struct PendingNotice {
        modtext::Text text;
        bool prefix;
        std::string module;
    };
    void enqueueNotice(PendingNotice notice);
    std::vector<PendingNotice> m_notices;
    std::size_t m_droppedNotices = 0;
};

}
