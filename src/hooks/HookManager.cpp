#include "core/Notice.h"
#include "hooks/HookManager.h"

#include "config/WriteSwitches.h"
#include "core/Logger.h"
#include "core/Strings.h"

#include "hooks/HookEngine.h"
#include <Windows.h>

#include <algorithm>
#include <string>
#include <vector>

namespace tsukuyomi {

namespace {

const wchar_t* groupName(HookGroup group)
{
    switch (group) {
    case HookGroup::Always:     return L"always";
    case HookGroup::Ghost:      return L"ghost";
    case HookGroup::BlockWrite: return L"blockwrite";
    case HookGroup::Fullbright: return L"fullbright";
    case HookGroup::Ability:    return L"ability";
    case HookGroup::Tool:       return L"tool";
    case HookGroup::Particles:  return L"particles";
    case HookGroup::BotContainer: return L"botcontainer";
    case HookGroup::Liquid:     return L"liquid";
    case HookGroup::Hitbox:     return L"hitbox";
    default:                    return L"?";
    }
}

}

HookManager& HookManager::instance()
{
    static HookManager manager;
    return manager;
}

bool HookManager::initialize()
{
    const std::lock_guard<std::recursive_mutex> guard(m_lock);
    if (m_initialized) {
        return true;
    }

    const hookengine::HookError status = hookengine::initialize();
    if (status != hookengine::HookError::Ok) {
        log().error(L"Hook engine initialization failed: {}", hookengine::errorText(status));
        notice::failOnce("HookManager.initialize", L"Hook engine initialization failed; hooks are disabled", "Hook initialization failed");
        return false;
    }

    m_initialized = true;
    return true;
}

bool HookManager::create(void* target, void* detour, void** original, const wchar_t* name,
                         HookGroup group)
{
    const std::lock_guard<std::recursive_mutex> guard(m_lock);
    if (!m_initialized) {
        log().error(L"Cannot hook {} (Hook engine not initialized)", name);
        return false;
    }
    writes::noteUnknown(toUtf8(name));
    if (!writes::allowed(name)) {
        static std::vector<std::wstring> told;
        if (std::find(told.begin(), told.end(), name) == told.end()) {
            told.emplace_back(name);
            log().info(L"{} is turned off in hooks.json; not hooked", name);
        }
        return false;
    }
    if (target == nullptr) {
        log().warn(L"Skipping hook for {} (address not found)", name);
        return false;
    }

    hookengine::HookError status = hookengine::create(target, detour, original);
    if (status != hookengine::HookError::Ok) {
        log().error(L"Failed to create hook for {}: {}", name, hookengine::errorText(status));
        return false;
    }

    const bool wantNow = m_groupOn[static_cast<std::size_t>(group)];
    if (wantNow) {
        status = hookengine::queueEnable(target);
        if (status != hookengine::HookError::Ok) {
            log().error(L"Failed to queue hook for {}: {}", name, hookengine::errorText(status));
            hookengine::remove(target);
            return false;
        }
    }

    m_entries.push_back(Entry{target, group});
    if (group == HookGroup::Always) {
        log().info(L"{} prepared", name);
    } else {
        log().info(L"{} prepared ({}{})", name, groupName(group), wantNow ? L", on" : L", off");
    }
    return true;
}

bool HookManager::applyQueued()
{
    const std::lock_guard<std::recursive_mutex> guard(m_lock);
    if (!m_initialized) {
        return false;
    }

    const hookengine::HookError status = hookengine::applyQueued();
    if (status != hookengine::HookError::Ok) {
        static unsigned logged = 0;
        if (logged < 8) {
            ++logged;
            log().error(L"Failed to enable hooks: {}", hookengine::errorText(status));
        }
        notice::failOnce("HookManager.applyQueued", L"Hook engine could not apply hooks", "Hook update failed");
        return false;
    }

    std::size_t on = 0;
    for (const Entry& entry : m_entries) {
        if (m_groupOn[static_cast<std::size_t>(entry.group)]) {
            ++on;
        }
    }
    log().success(L"{} hooks enabled ({} prepared)", on, m_entries.size());
    return true;
}

bool HookManager::beginDryRun(void* writes, void* sends)
{
    const std::lock_guard guard(m_lock);
    if (m_dryRun || !hookengine::enabled(writes) || !hookengine::enabled(sends)) return false;
    m_dryRun = true;
    return true;
}
void HookManager::endDryRun()
{
    const std::lock_guard guard(m_lock);
    m_dryRun = false;
}

bool HookManager::setGroupEnabled(HookGroup group, bool on)
{
    const std::lock_guard<std::recursive_mutex> guard(m_lock);
    if (!m_initialized || group == HookGroup::Always) {
        return false;
    }
    const auto index = static_cast<std::size_t>(group);
    if (m_groupOn[index] == on) {
        return true;
    }
    if (m_dryRun && group == HookGroup::BlockWrite) return false;
    const bool previous = m_groupOn[index];

    bool complete = true;
    std::size_t queued = 0;
    for (const Entry& entry : m_entries) {
        if (entry.group != group) {
            continue;
        }
        const hookengine::HookError status =
            on ? hookengine::queueEnable(entry.target) : hookengine::queueDisable(entry.target);
        if (status != hookengine::HookError::Ok) {
            complete = false;
            log().warn(L"Could not queue a {} hook ({})", groupName(group), hookengine::errorText(status));
            continue;
        }
        ++queued;
    }
    const hookengine::HookError status = hookengine::applyQueued();
    if (status != hookengine::HookError::Ok || !complete) {
        bool restored = true;
        for (const Entry& entry : m_entries) {
            if (entry.group != group) continue;
            const hookengine::HookError rollback = previous ? hookengine::queueEnable(entry.target) : hookengine::queueDisable(entry.target);
            restored = rollback == hookengine::HookError::Ok && restored;
        }
        restored = hookengine::applyQueued() == hookengine::HookError::Ok && restored;
        notice::failOnce(std::string("HookManager.group.") + toUtf8(groupName(group)),
                         std::wstring(L"Hook group switch failed: ") + groupName(group)
                             + (restored ? L"; previous state restored" : L"; rollback also failed"),
                         modtext::Text{"tsukuyomi.notice.hookGroupSwitch", "A hook group could not be switched completely", {}});
        return false;
    }
    m_groupOn[index] = on;
    log().info(L"Hooks: {} {} ({} hooks)", groupName(group), on ? L"on" : L"off", queued);
    return true;
}

bool HookManager::shutdown()
{
    const std::lock_guard<std::recursive_mutex> guard(m_lock);
    if (!m_initialized) {
        return true;
    }

    if (m_dryRun) return false;

    if (const hookengine::HookError status = hookengine::disableAll(); status != hookengine::HookError::Ok) {
        log().warn(L"Hook engine: disabling all hooks failed: {}", hookengine::errorText(status));
        return false;
    }
    Sleep(250);
    while (!m_entries.empty()) {
        const auto status = hookengine::remove(m_entries.back().target);
        if (status != hookengine::HookError::Ok) {
            log().error(L"Hook removal failed: {}", hookengine::errorText(status));
            return false;
        }
        m_entries.pop_back();
    }
    const hookengine::HookError status = hookengine::uninitialize();
    if (status != hookengine::HookError::Ok) {
        log().warn(L"Hook engine shutdown failed: {}", hookengine::errorText(status));
        return false;
    }

    m_initialized = false;
    return true;
}

}
