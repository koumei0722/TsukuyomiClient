#include <format>
#include "core/Notice.h"
#include "modules/Module.h"

#include "game/UiSound.h"
#include "game/UiProbe.h"

#include "config/Config.h"
#include "config/WriteSwitches.h"
#include "core/Logger.h"
#include "core/Strings.h"
#include "input/Foreground.h"
#include "modules/ModuleManager.h"

#include <utility>
#include <vector>

namespace tsukuyomi {

void Module::setEnabled(bool value)
{
    if (m_enabled == value) {
        return;
    }

    if (value && !available()) {
        notice::failOnce(toUtf8(name()) + ".unavailable", std::format(L"{} is unavailable; enabling stopped", name()),
                         modtext::Text{"tsukuyomi.notice.moduleUnavailable", "%s: unavailable; enabling stopped.", {toUtf8(name())}});
        return;
    }
    if (value && m_writeBlocked) {
        notice::failOnce(toUtf8(name()) + ".writeBlocked", std::format(L"{} stopped because a required hook or patch is disabled in hooks.json", name()),
                         modtext::Text{"tsukuyomi.notice.moduleWriteBlocked", "%s: a required hook or patch is disabled in hooks.json.", {toUtf8(name())}});
        return;
    }

    const bool before = enabled();
    m_enabled = value;
    if (m_parent == nullptr) {
        onEnabledChanged(value);
    } else if (enabled() != before) {
        onEnabledChanged(enabled());
    }

    if (m_enabled) {
        log().success(L"{} enabled{}", name(), enabled() ? L"" : L" (its parent is OFF)");
    } else {
        log().info(L"{} disabled", name());
    }
}

void Module::parentEnabledChanged()
{
    if (m_enabled.load() && !m_writeBlocked) {
        onEnabledChanged(enabled());
    }
}

void Module::toggleByKey()
{
    const bool before = m_enabled.load();
    toggle();
    if (m_enabled.load() != before) {
        ModuleManager::instance().postToggleNotice(name(), m_enabled.load());
    }
}

void Module::update()
{
    const bool toggleRequested = m_toggleKey.triggered();
    if (m_writeBlocked) {
        onUpdate();
        return;
    }
    if (m_parent != nullptr) {
        onUpdate();
        return;
    }
    if (toggleRequested && input::isInGameplay()) {
        toggleByKey();
        UiSound::instance().request();
        if (persistEnabled()) {
            uiprobe::markSettingsDirty();
        }
    }

    onUpdate();
}

bool Module::writeBlocked() const
{
    return writes::blocked(toUtf8(name()));
}

void Module::applyWriteBlock()
{
    m_writeBlocked = writeBlocked();
    if (m_writeBlocked) {
        notice::failOnce(toUtf8(name()) + ".writeBlocked", std::format(L"{} hidden because a required hook or patch is disabled in hooks.json", name()),
                         modtext::Text{"tsukuyomi.notice.moduleHidden", "%s: hidden because a required hook or patch is disabled in hooks.json.", {toUtf8(name())}});
    }
}

MenuItem Module::enabledItem()
{
    return menu::toggle(
        L"Enabled", [this] { return enabled(); }, [this] { toggle(); });
}

MenuItem Module::toggleKeyItem()
{
    auto item = menu::keybind(
        L"Toggle key", [this] { return m_toggleKey.combo(); },
        [this](std::vector<int> combo) {
            m_toggleKey.set(std::move(combo));
            log().info(L"{}: toggle key set to {}", name(), m_toggleKey.name());
        },
        {});
    bindPad(item, m_toggleKey);
    return item;
}

MenuItem Module::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());

    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void Module::rejectConfig(const char* key) const
{
    m_configUnreadable = true;
    notice::failOnce(toUtf8(name()) + ".config." + key, std::format(L"{}: unreadable configuration field {}; the section will not be overwritten", name(), toUtf16(key)),
                     modtext::Text{"tsukuyomi.notice.moduleConfigInvalid", "%s: invalid configuration; the section will not be overwritten.", {toUtf8(name())}});
}

std::vector<int> Module::readConfigKeys(const tsukuyomi::Json& section, const char* key, std::vector<int> fallback) const
{
    const auto at = section.find(key);
    if (at == section.end()) return fallback;
    std::vector<int> combo;
    bool valid = at->is_array();
    if (valid) for (const auto& value : *at) {
        if (!value.is_number_integer() || value < 0 || value > 255) { valid = false; break; }
        combo.push_back(value.get<int>());
    }
    if (!valid) { rejectConfig(key); combo.clear(); }
    return combo;
}

void Module::loadConfig(const tsukuyomi::Json& section)
{
    if (persistEnabled()) {
        const bool wanted = Config::getBool(section, "enabled", false);
        if (wanted) {
            m_enabled = true;
        }
    }

    if (m_parent != nullptr) {
        return;
    }
    m_toggleKey.set(readConfigKeys(section, "keys"));
}

void Module::saveConfig(tsukuyomi::Json& section) const
{
    if (persistEnabled()) {
        section["enabled"] = m_enabled.load();
    }
    if (m_parent == nullptr) {
        section["keys"] = m_toggleKey.combo();
    }
}

}
