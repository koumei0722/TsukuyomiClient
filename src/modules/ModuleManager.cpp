#include "core/TextKey.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "modules/ModuleManager.h"

#include "config/Config.h"
#include "core/Strings.h"
#include "game/ClientChat.h"

#include <algorithm>
#include <utility>

namespace tsukuyomi {

ModuleManager& ModuleManager::instance()
{
    static ModuleManager manager;
    return manager;
}

void ModuleManager::registerModule(Module* module)
{
    if (module == nullptr) {
        return;
    }
    if (std::find(m_modules.begin(), m_modules.end(), module) != m_modules.end()) {
        return;
    }
    m_modules.push_back(module);
}

void ModuleManager::loadConfig()
{
    for (Module* module : m_modules) {
        const std::string key = toUtf8(module->name());
        const tsukuyomi::Json& section = Config::instance().section(key);
        module->loadConfig(section);
        module->setFavorite(Config::getBool(section, "favorite", false));
    }
}

void ModuleManager::saveConfig()
{
    for (const Module* module : m_modules) {
        const std::string key = toUtf8(module->name());
        if (module->configUnreadable()) continue;
        tsukuyomi::Json& section = Config::instance().section(key);
        tsukuyomi::Json fresh = tsukuyomi::Json::object();
        if (const auto pad = section.find("padKeys"); pad != section.end()) {
            fresh["padKeys"] = *pad;
        }
        module->saveConfig(fresh);
        if (module->favorite()) {
            fresh["favorite"] = true;
        }
        section = std::move(fresh);
    }
}

void ModuleManager::onScansReady()
{
    for (Module* module : m_modules) {
        module->onScansReady();
        if (!module->available()) {
            notice::failOnce(toUtf8(module->name()) + ".unavailable", std::wstring(module->name()) + L": unavailable after resolving required functions; module stopped (see preceding diagnostics)",
                             modtext::Text{"tsukuyomi.notice.moduleStopped", "%s: unavailable; module stopped.", {toUtf8(module->name())}});
        }
    }
}

void ModuleManager::update()
{
    for (Module* module : m_modules) {
        module->update();
    }
}

void ModuleManager::postToggleNotice(const wchar_t* moduleName, bool enabled)
{
    modtext::Text state = enabled ? modtext::Text{"tsukuyomi.chat.toggle.on", "ON"}
                                  : modtext::Text{"tsukuyomi.chat.toggle.off", "OFF"};
    enqueueNotice({std::move(state), true, toUtf8(moduleName)});
}

void ModuleManager::postNotice(modtext::Text text, bool prefix)
{
    enqueueNotice({std::move(text), prefix, {}});
}

void ModuleManager::enqueueNotice(PendingNotice notice)
{
    const std::lock_guard<std::mutex> lock(m_noticeMutex);
    if (m_notices.size() < 16) {
        m_notices.push_back(std::move(notice));
    } else {
        ++m_droppedNotices;
        if (m_droppedNotices == 1) log().error(L"ModuleManager: notice queue is full; dropped notices will be counted in the next delivered notice");
    }
}

void ModuleManager::pumpToggleNotices()
{
    std::vector<PendingNotice> notices;
    {
        const std::lock_guard<std::mutex> lock(m_noticeMutex);
        if (m_notices.empty()) {
            return;
        }
        notices.swap(m_notices);
    }
    for (std::size_t i = 0; i < notices.size(); ++i) {
        std::size_t dropped = 0;
        { const std::lock_guard<std::mutex> lock(m_noticeMutex); dropped = m_droppedNotices; }
        const auto& notice = notices[i];
        std::string text = notice.prefix ? clientchat::kChatPrefix : std::string{};
        if (!notice.module.empty()) {
            text += modtext::textOr(textkey::join("module", {notice.module}), {}, notice.module);
            text += notice.text.key == "tsukuyomi.chat.toggle.on" ? " \xC2\xA7" "a" : " \xC2\xA7" "c";
        }
        text += notice.text.resolve();
        if (dropped != 0) {
            text += "\n" + clientchat::kChatPrefix + modtext::format("tsukuyomi.chat.moduleManager.dropped",
                "%s notices were dropped while the queue was full.", {std::to_string(dropped)});
        }
        if (!clientchat::printLocal(text)) {
            for (; i < notices.size(); ++i) enqueueNotice(std::move(notices[i]));
            break;
        }
        if (dropped != 0) {
            const std::lock_guard<std::mutex> lock(m_noticeMutex);
            m_droppedNotices -= dropped;
            log().error(L"ModuleManager: {} notices were dropped while the queue was full", dropped);
        }
    }
}

void ModuleManager::shutdown()
{
    for (auto it = m_modules.rbegin(); it != m_modules.rend(); ++it) {
        (*it)->shutdown();
    }
}

void ModuleManager::applyWriteBlocks()
{
    for (Module* module : m_modules) {
        module->applyWriteBlock();
    }
}

std::vector<MenuItem> ModuleManager::buildMenuItems()
{
    std::vector<MenuItem> items;
    items.reserve(m_modules.size());
    for (Module* module : m_modules) {
        items.push_back(module->buildMenu());
        MenuItem& tab = items.back();
        tab.isFavorite = [module] { return module->favorite(); };
        MenuItem favorite = menu::toggle(
            L"Favorite", [module] { return module->favorite(); },
            [module] { module->setFavorite(!module->favorite()); });
        const bool afterEnabled = !tab.children.empty() && tab.children.front().labelText() == L"Enabled";
        tab.children.insert(tab.children.begin() + (afterEnabled ? 1 : 0), std::move(favorite));
        if (module->isWriteBlocked()) {
            items.back().hidden = true;
            items.back().clickGuiPage.clear();
        }
    }
    return items;
}

}
