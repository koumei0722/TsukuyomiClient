#pragma once

#include <array>
#include <mutex>
#include <vector>

namespace tsukuyomi {

enum class HookGroup : int {
    Always = 0,
    Ghost,
    BlockWrite,
    Fullbright,
    Ability,
    Tool,
    Particles,
    BotContainer,
    Liquid,
    Hitbox,
    Count
};

class HookManager {
public:
    static HookManager& instance();

    bool initialize();

    bool shutdown();

    bool create(void* target, void* detour, void** original, const wchar_t* name,
                HookGroup group = HookGroup::Always);

    bool applyQueued();
    bool beginDryRun(void* writes, void* sends);
    void endDryRun();

    bool setGroupEnabled(HookGroup group, bool on);
private:
    HookManager() = default;

    struct Entry {
        void* target = nullptr;
        HookGroup group = HookGroup::Always;
    };

    bool m_dryRun = false;
    bool m_initialized = false;
    std::vector<Entry> m_entries;
    std::array<bool, static_cast<std::size_t>(HookGroup::Count)> m_groupOn{true};
    mutable std::recursive_mutex m_lock;
};

}
