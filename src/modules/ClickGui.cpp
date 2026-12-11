#include <format>
#include <atomic>
#include "core/Notice.h"
#include "core/Client.h"
#include "modules/ClickGui.h"

#include <Windows.h>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <cstdlib>
#include <utility>

#include "config/Config.h"
#include "core/Logger.h"
#include "core/Strings.h"
#include "game/GameData.h"
#include "game/GameOptions.h"
#include "core/Paths.h"
#include "core/TextKey.h"
#include "game/ChatCommand.h"
#include "game/ModText.h"
#include "game/OreUiScript.h"
#include "modules/ClickGuiPages.h"
#include "config/WriteSwitches.h"
#include "hooks/Detours.h"
#include "input/Foreground.h"
#include "memory/Scanner.h"
#include "modules/HUDEditor.h"
#include "modules/MiniMap.h"
#include "modules/ModuleManager.h"

namespace tsukuyomi {
namespace {

using json = tsukuyomi::Json;
using NavigateFn = void(__fastcall*)(void*, int, bool, bool, void*);

constexpr const char* kScript =
#include "game/ClickGuiScript.inc"
    ;

struct ScriptText {
    const char* id;
    const char* key;
    const char* english;
};
constexpr ScriptText kScriptTexts[] = {
    {"back", "tsukuyomi.clickgui.back", "< Back"},
    {"noFavorites", "tsukuyomi.clickgui.noFavorites", "No favorites yet. Turn on Favorite in a module."},
    {"none", "tsukuyomi.clickgui.none", "None"},
    {"open", "tsukuyomi.clickgui.open", "Open"},
    {"run", "tsukuyomi.clickgui.run", "Run"},
};

json scriptTexts()
{
    json out = json::object();
    for (const ScriptText& one : kScriptTexts) out[one.id] = modtext::text(one.key, one.english);
    return out;
}

bool writeLangFile(std::size_t& lines, bool& written, std::filesystem::path& path)
{
    std::vector<std::pair<std::string, std::string>> keys;
    clickgui::collectKeys(ModuleManager::instance().buildMenuItems(), keys);
    path = paths::dataDir() / L"lang" / L"en_US.lang";
    return modtext::writeLangFile(path, keys, lines, written);
}

chatcommand::TextReply writeLangTemplate()
{
    std::size_t lines = 0;
    bool written = false;
    std::filesystem::path path;
    if (!writeLangFile(lines, written, path)) {
        log().error(L"ClickGUI: could not write the language template {}", path.wstring());
        return {{{"tsukuyomi.cmd.lang.failed", "Could not write the language template (see Tsukuyomi.log)"}}, true};
    }
    log().info(L"ClickGUI: {} {} keys to {}", written ? L"wrote" : L"kept (unchanged)", lines, path.wstring());
    return {{{"tsukuyomi.cmd.lang.wrote", "Wrote %1$s keys to %2$s", {std::to_string(lines), toUtf8(path.wstring())}}}};
}

constexpr std::uint64_t kArmMillis = 5000;
constexpr std::uint64_t kBootAnyStateMillis = 300;
constexpr std::uint64_t kPushMillis = 200;

bool isPageId(std::string_view id)
{
    constexpr std::string_view ids[] = {"Schematica", "Waypoints", "Bot", "Skin", "BlockHighlight"};
    return std::find(std::begin(ids), std::end(ids), id) != std::end(ids);
}
constexpr std::uint64_t kLostMillis = 1500;
constexpr std::uint64_t kWorldGoneMillis = 1500;
constexpr int kWorldGoneAdvances = 10;
constexpr std::uint64_t kClosingQuietMillis = 150;
constexpr std::uint64_t kClosingMaxMillis = 3000;

bool navigateRaw(NavigateFn fn, void* ci) noexcept
{
    __try {
        void* const control = *reinterpret_cast<void**>(static_cast<char*>(ci) + 8);
        if (control == nullptr || *static_cast<unsigned char*>(control) != 1) return false;
        alignas(void*) unsigned char model[0x100]{};
        *reinterpret_cast<void**>(model + 0x48) = control;
        *reinterpret_cast<void**>(model + 0x50) = *reinterpret_cast<void**>(static_cast<char*>(ci) + 0x10);
        *reinterpret_cast<void**>(model + 0x58) = ci;
        std::uintptr_t emptyString[4]{0, 0, 0, 0xf};
        fn(model, 0, true, true, emptyString);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

using RouteFn = void*(__fastcall*)(void*, int, int, int, void*, int);
RouteFn g_route = nullptr;
thread_local bool g_inOpen = false;
constexpr char kLightRoute[] = "/inbox-settings";

void* __fastcall detourRoute(void* out, int tab, int flagA, int flagB, void* text, int flagC)
{
    void* const result = g_route(out, tab, flagA, flagB, text, flagC);
    if (g_inOpen && out != nullptr && *(static_cast<unsigned char*>(out) + 0x20) == 1) {
        auto* const words = static_cast<std::uintptr_t*>(out);
        const std::size_t capacity = words[3];
        const std::size_t length = sizeof(kLightRoute) - 1;
        if (capacity >= length) {
            char* const text = capacity >= 16 ? reinterpret_cast<char*>(words[0]) : static_cast<char*>(out);
            std::memcpy(text, kLightRoute, length + 1);
            words[2] = length;
        }
    }
    return result;
}

}

ClickGui& ClickGui::instance()
{
    static ClickGui module;
    return module;
}

bool ClickGui::available() const
{
    return m_navigate != nullptr;
}

bool ClickGui::isOpen() const
{
    return m_state.load() != State::Closed || m_wantOpen.load();
}

bool ClickGui::openPage(const std::string& pageId)
{
    ShutdownGate::Guard gate(m_openGate);
    if (!gate) return false;
    if (MiniMap::instance().isBigMapOpen()) return true;
    if (!enabled() || !available() || !isPageId(pageId)) return false;
    if (pageId == "Schematica" && writes::blocked("Schematica:page")) return false;
    std::lock_guard lock(m_mutex);
    if (m_stopping.load() || m_state.load() != State::Closed) return false;
    m_requestedPage = pageId;
    m_wantOpen.store(true);
    return true;
}

bool ClickGui::openHiddenScreen()
{
    ShutdownGate::Guard gate(m_openGate);
    if (!gate) return false;
    void* const ci = hooks::gameClientInstance();
    if (ci == nullptr || m_navigate == nullptr) return false;
    g_inOpen = true;
    const bool opened = navigateRaw(reinterpret_cast<NavigateFn>(m_navigate), ci);
    g_inOpen = false;
    return opened;
}

void ClickGui::refreshPage(bool force)
{
    std::string page, tab; bool back = false;
    {
        std::lock_guard lock(m_mutex);
        page = m_page; back = m_pageBack;
        if (page.empty()) return;
        tab = m_pageTabs.value(page, std::string{});
    }
    const auto now = GetTickCount64();
    if (!force && now - m_pageBuiltAt < (tab == "materials" ? 1000u : 200u)) return;
    auto next = clickguipages::build(page, tab, back, ModuleManager::instance().buildMenuItems());
    {
        std::lock_guard lock(m_mutex);
        if (page != m_page) return;
        m_pageTabs[page] = tab; m_pageState = std::move(next);
    }
    m_pageBuiltAt = now;
    if (force) m_forcePush.store(true);
}

clickgui::Theme ClickGui::theme() const
{
    std::lock_guard lock(m_mutex);
    return m_theme;
}

void ClickGui::setColor(std::string clickgui::Theme::*field, const std::wstring& typed)
{
    std::string parsed;
    if (!clickgui::parseHexColor(typed, parsed)) return;
    std::lock_guard lock(m_mutex);
    m_theme.*field = std::move(parsed);
    m_preset = clickgui::kPresetCount;
    m_theme.rainbow = false;
}

void ClickGui::setPreset(int index)
{
    std::lock_guard lock(m_mutex);
    m_preset = std::clamp(index, 0, clickgui::kPresetCount);
    m_theme.rainbow = m_preset < clickgui::kPresetCount && clickgui::kPresets[m_preset].rainbow;
    if (m_preset == clickgui::kPresetCount) return;
    const clickgui::Preset& preset = clickgui::kPresets[m_preset];
    m_theme.accent = preset.accent;
    m_theme.panel = preset.panel;
    m_theme.text = preset.text;
}

MenuItem ClickGui::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    children.push_back(menu::keybind(
        L"Open key", [this] { return m_openKey.combo(); },
        [this](std::vector<int> combo) { m_openKey.set(std::move(combo)); }, {0x2D}));
    children.push_back(menu::choice(
        L"Layout", {L"Panels", L"Window"},
        [this] {
            std::lock_guard lock(m_mutex);
            return m_layout;
        },
        [this](int value) {
            std::lock_guard lock(m_mutex);
            m_layout = std::clamp(value, 0, 1);
        }));
    std::vector<std::wstring> presets;
    for (const clickgui::Preset& preset : clickgui::kPresets) presets.emplace_back(preset.name);
    presets.emplace_back(L"Custom");
    children.push_back(menu::choice(
        L"Color preset", std::move(presets),
        [this] {
            std::lock_guard lock(m_mutex);
            return m_preset;
        },
        [this](int value) { setPreset(value); }));
    const auto colorRow = [this](const wchar_t* label, std::string clickgui::Theme::*field) {
        MenuItem item = menu::text(
            label,
            [this, field] {
                std::lock_guard lock(m_mutex);
                return toUtf16(m_theme.*field);
            },
            [this, field](std::wstring typed) { setColor(field, typed); }, TextInputKind::FreeText);
        item.textOnCommit = true;
        return item;
    };
    children.push_back(colorRow(L"Accent color", &clickgui::Theme::accent));
    MenuItem speed = menu::number(
        L"Rainbow speed",
        [this] {
            std::lock_guard lock(m_mutex);
            return static_cast<float>(m_theme.rainbowSpeed);
        },
        [this](float value) {
            std::lock_guard lock(m_mutex);
            m_theme.rainbowSpeed = std::clamp(static_cast<int>(value + 0.5f), 1, 10);
        },
        true, 1.0f, 10.0f);
    speed.available = [this] {
        std::lock_guard lock(m_mutex);
        return m_theme.rainbow;
    };
    children.push_back(std::move(speed));
    children.push_back(colorRow(L"Panel color", &clickgui::Theme::panel));
    children.push_back(colorRow(L"Text color", &clickgui::Theme::text));
    children.push_back(menu::number(
        L"Panel opacity",
        [this] {
            std::lock_guard lock(m_mutex);
            return static_cast<float>(m_theme.opacity);
        },
        [this](float value) {
            std::lock_guard lock(m_mutex);
            m_theme.opacity = std::clamp(static_cast<int>(value + 0.5f), 30, 100);
        },
        true, 30.0f, 100.0f));

    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void ClickGui::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_enabledWasInConfig = section.contains("enabled");

    if (const auto it = section.find("openKeys"); it != section.end() && it->is_array()) {
        std::vector<int> combo;
        for (const auto& value : *it) {
            if (value.is_number_integer()) combo.push_back(value.get<int>());
        }
        m_openKey.set(std::move(combo));
    }
    std::lock_guard lock(m_mutex);
    m_layout = std::clamp(Config::getInt(section, "layout", m_layout), 0, 1);
    if (const auto it = section.find("preset"); it != section.end()) m_preset = clickgui::presetFromConfig(*it, m_preset);
    m_theme.opacity = std::clamp(Config::getInt(section, "opacity", m_theme.opacity), 30, 100);
    m_theme.rainbow = m_preset < clickgui::kPresetCount && clickgui::kPresets[m_preset].rainbow;
    m_theme.rainbowSpeed = std::clamp(Config::getInt(section, "rainbowSpeed", m_theme.rainbowSpeed), 1, 10);
    const auto color = [&section](const char* key, std::string& out) {
        const auto it = section.find(key);
        if (it == section.end() || !it->is_string()) return;
        clickgui::parseHexColor(toUtf16(it->get<std::string>()), out);
    };
    color("accent", m_theme.accent);
    color("panel", m_theme.panel);
    color("text", m_theme.text);
    if (const auto it = section.find("tab"); it != section.end() && it->is_string()) m_tab = it->get<std::string>();
    if (const auto it = section.find("positions"); it != section.end() && it->is_object()) m_positions = *it;
    if (const auto it = section.find("pageTabs"); it != section.end() && it->is_object()) {
        for (const auto& [key, value] : it->items()) if (value.is_string()) m_pageTabs[key] = value;
    }
}

void ClickGui::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["openKeys"] = m_openKey.combo();
    std::lock_guard lock(m_mutex);
    section["layout"] = m_layout;
    section["preset"] = clickgui::presetConfigName(m_preset);
    section["opacity"] = m_theme.opacity;
    section["rainbowSpeed"] = m_theme.rainbowSpeed;
    section["accent"] = m_theme.accent;
    section["panel"] = m_theme.panel;
    section["text"] = m_theme.text;
    section["tab"] = m_tab;
    section["positions"] = m_positions;
    section["pageTabs"] = m_pageTabs;
}

void ClickGui::onScansReady()
{
    m_navigate = Scanner::instance().address(Target::OpenOptionsScreen);
    if (m_navigate == nullptr) {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("ClickGui.failure297", L"ClickGUI: the options screen opener was not found; the menu cannot be opened", "ClickGUI: the options screen opener was not found; the menu cannot be opened");
            }
        } while (false);
    }
    if (!m_enabledWasInConfig) setEnabled(true);
    chatcommand::registerRawCommand({"lang"}, {"tsukuyomi.cmd.lang.usage", "/tk lang"},
                                    [](const std::vector<std::string>&, const std::vector<std::string>&) { return writeLangTemplate(); },
                                    {}, true);
}

void ClickGui::shutdown()
{
    m_stopping.store(true);
    m_openGate.close();
    m_wantOpen.store(false);
    const auto deadline = GetTickCount64() + 1000;
    while (m_screenUp.load() && GetTickCount64() < deadline) Sleep(1);
    if (m_screenUp.load()) {
        Client::instance().markUnsafeToUnload();
        notice::failOnce("ClickGui.unload", L"ClickGUI: screen closure could not be confirmed",
                         modtext::Text{"tsukuyomi.notice.ClickGui.unload", "ClickGUI may still be open. The DLL will stay loaded."});
    }
}

void ClickGui::onUpdate()
{
    if (m_stopping.load()) return;
    if (!m_openKey.triggered()) return;
    if (m_state.load() == State::Open) {
        m_wantKeyClose.store(true);
        return;
    }
    if (input::isInGameplay() && enabled() && available()) {
        std::lock_guard lock(m_mutex);
        if (!m_stopping.load() && !isOpen()) {
            m_requestedPage.clear();
            m_wantOpen.store(true);
        }
    }
}

void ClickGui::onPlayerViewUpdate()
{
    const std::uint64_t now = GetTickCount64();
    m_lastViewAt.store(now);
    m_advancesSinceView.store(0);
    ShutdownGate::Guard opening(m_openGate);
    bool popped = false;
    if (m_wantPop.exchange(false)) {
        if (hooks::popTopScreen()) {
            m_screenUp.store(false);
            popped = true;
            m_closingPoppedAt.store(now);
            m_closingSeenAt.store(now);
            m_closingSeenFrame.store(GameData::instance().now().frame);
            m_closingView.store(m_lastBootedView.load());
        } else if (m_stopping.load()) m_wantPop.store(true);
    }
    if (opening && !popped && m_wantOpen.load() && !closingViewBusy(now)) {
        void* const ci = hooks::gameClientInstance();
        std::unique_lock requestLock(m_mutex);
        if (ci != nullptr && !m_stopping.load() && m_state.load() == State::Closed && m_wantOpen.exchange(false)) {
            m_page = std::move(m_requestedPage);
            m_pageBack = false;
            m_pageState = nullptr;
            const std::string page = m_page;
            requestLock.unlock();
            std::string tab;
            clickguipages::onEnterPage(page);
            refreshPage(true);
            { std::lock_guard lock(m_mutex); tab = m_pageTabs.value(page, std::string{}); }
            clickguipages::onEnterTab(page, tab);
            m_bootText.clear();
            m_lastState.clear();
            m_openedFrame.store(GameData::instance().now().frame);
            m_lastAdvanceFrame.store(GameData::instance().now().frame);
            m_openedAt.store(now);
            m_lastAdvanceAt.store(now);
            m_state.store(State::Opening);
            m_screenUp.store(true);
            g_inOpen = true;
            const bool opened = navigateRaw(reinterpret_cast<NavigateFn>(m_navigate), ci);
            g_inOpen = false;
            if (!opened) {
                m_state.store(State::Closed);
                m_screenUp.store(false);
                do {
                    static std::atomic_bool nbTold{false};
                    if (!nbTold.exchange(true)) {
                        notice::failOnce("ClickGui.failure346", L"ClickGUI: could not open the screen", "ClickGUI: could not open the screen");
                    }
                } while (false);
            }
        }
    }
    if (m_stopping.load()) return;
    if (m_state.load() != State::Closed && GameData::instance().uiPassed(m_lastAdvanceAt.load(), m_lastAdvanceFrame.load(), kLostMillis)) {
        m_state.store(State::Closed);
    }
    std::vector<clickgui::Event> events;
    { std::lock_guard lock(m_eventMutex); events.swap(m_viewEvents); }
    bool dirty = false;
    for (const auto& event : events) {
        if (m_state.load() == State::Closed && (event.op == 'p' || event.op == 'g' || event.op == 'x')) continue;
        std::string page, tab;
        { std::lock_guard lock(m_mutex); page = m_page; tab = m_pageTabs.value(page, std::string{}); }
        if (event.op == 'p') {
            const auto next = clickgui::percentDecode(event.path);
            if (!next.empty() && !isPageId(next)) continue;
            if (next == "Schematica" && writes::blocked("Schematica:page")) continue;
            if (next == page) continue;
            clickguipages::onEnterPage(next);
            {
                std::lock_guard lock(m_mutex);
                m_page = next; m_pageBack = !next.empty(); m_pageState = nullptr;
            }
            { std::lock_guard lock(m_mutex); tab = m_pageTabs.value(next, std::string{}); }
            clickguipages::onEnterTab(next, tab);
            dirty = true;
        } else if (event.op == 'g' || event.op == 'x') {
            if (page.empty()) continue;
            const auto next = event.op == 'g' ? clickgui::percentDecode(event.path) : clickguipages::apply(page, clickgui::percentDecode(event.path));
            if (!next.empty() && next != tab) {
                {
                    std::lock_guard lock(m_mutex);
                    if (m_pageState.is_null()) continue;
                    const auto& tabs = m_pageState["tabs"];
                    if (std::none_of(tabs.begin(), tabs.end(), [&](const json& one) { return one["id"] == next; })) continue;
                    m_pageTabs[page] = next;
                }
                clickguipages::onEnterTab(page, next);
            }
            dirty = true;
        } else {
            const auto tree = ModuleManager::instance().buildMenuItems();
            const auto* item = clickgui::findItem(tree, event.path);
            if (item && item->onPage && !item->hidden) {
                clickgui::applyEvent(*item, event); dirty = true;
            }
        }
    }
    if (m_state.load() == State::Closed) {
        std::lock_guard lock(m_mutex); m_page.clear(); m_pageState = nullptr; m_pageBack = false;
    } else refreshPage(dirty);
    if (dirty) m_forcePush.store(true);
}

namespace clickgui {
const Translate& gameTranslate()
{
    static const Translate translate = [](const std::string& key, const std::string& shared, const std::string& english) {
        return modtext::textOr(key, shared, english);
    };
    return translate;
}

void writeLangFileAtStartup()
{
    std::size_t lines = 0;
    bool written = false;
    std::filesystem::path path;
    if (!writeLangFile(lines, written, path)) {
        notice::failOnce("ClickGui.langFile", L"ClickGUI: could not write the language template " + path.wstring(),
                         "Could not write Tsukuyomi/lang/en_US.lang");
        return;
    }
    log().info(L"ClickGUI: {} {} keys to {}", written ? L"wrote" : L"kept (unchanged)", lines, path.wstring());
}
}

std::string ClickGui::stateJson()
{
    json state;
    state["cats"] = clickgui::serializeModules(ModuleManager::instance().buildMenuItems(), &clickgui::gameTranslate());
    state["tx"] = scriptTexts();
    const clickgui::Theme colors = theme();
    state["theme"] = {{"accent", colors.accent}, {"panel", colors.panel}, {"text", colors.text},
                      {"opacity", colors.opacity}, {"rainbow", colors.rainbow}, {"rainbowSpeed", colors.rainbowSpeed}};
    std::lock_guard lock(m_mutex);
    state["layout"] = m_layout;
    state["tab"] = m_tab;
    state["pos"] = m_positions;
    if (!m_page.empty() && !m_pageState.is_null()) state["page"] = m_pageState;
    return state.dump(-1, ' ', true, json::error_handler_t::replace);
}

void ClickGui::restoreRoot(void* view)
{
    m_state.store(State::Closed);
    m_wantPop.store(false);
    const auto booted = std::find(m_bootedViews.begin(), m_bootedViews.end(), view);
    if (booted == m_bootedViews.end()) return;
    const bool held = m_heldContext != nullptr && m_heldContext == oreuiscript::context(view);
    m_restoreAcknowledged = false;
    oreuiscript::execute(view, held ? "window.__tkGuiRestore&&window.__tkGuiRestore(true);"
                                    : "window.__tkGuiRestore&&window.__tkGuiRestore(false);");
    if (m_stopping.load()) {
        oreuiscript::execute(view, "if(!window.__tkGuiDone&&window.engine)engine.TriggerEvent('tk:restored');");
        if (!m_restoreAcknowledged) return;
    }
    m_bootedViews.erase(booted);
    m_holdContext = nullptr;
    if (held) m_heldContext = nullptr;
    if (m_bootedViews.empty()) m_screenUp.store(false);
}

void ClickGui::onBundleHeld()
{
    m_heldContext = m_holdContext;
    m_holdContext = nullptr;
    static std::atomic<int> told{0};
    if (told.fetch_add(1) < 1) log().info(L"ClickGUI: the page opened without running the game's script bundle");
}

bool ClickGui::closingViewBusy(std::uint64_t now)
{
    if (m_closingView.load() == nullptr) return false;
    const bool quiet = GameData::instance().uiPassed(m_closingSeenAt.load(), m_closingSeenFrame.load(), kClosingQuietMillis);
    const bool tooLong = now - m_closingPoppedAt.load() >= kClosingMaxMillis;
    if (!quiet && !tooLong) return true;
    m_closingView.store(nullptr);
    if (tooLong && !quiet) {
        static std::atomic<int> told{0};
        if (told.fetch_add(1) < 3) log().info(L"ClickGUI: the closed page was still running after {} ms; opening anyway", kClosingMaxMillis);
    }
    return false;
}

void ClickGui::onViewAdvance(void* view)
{
    if (view != nullptr && view == m_closingView.load()) {
        m_closingSeenAt.store(GetTickCount64());
        m_closingSeenFrame.store(GameData::instance().now().frame);
    }
    if (!m_screenUp.load()) return;
    ShutdownGate::Guard advancing(m_openGate);
    if (!advancing) {
        if (m_bootedViews.empty()) { m_screenUp.store(false); return; }
        restoreRoot(view);
        return;
    }
    const std::uint64_t now = GetTickCount64();
    if (m_advancesSinceView.fetch_add(1) + 1 >= kWorldGoneAdvances && now - m_lastViewAt.load() > kWorldGoneMillis) {
        restoreRoot(view);
        return;
    }
    const State state = m_state.load();
    if (state == State::Closed) return;
    m_lastAdvanceFrame.store(GameData::instance().now().frame);
    m_lastAdvanceAt.store(now);
    if (state == State::Opening) {
        if (GameData::instance().uiPassed(m_openedAt.load(), m_openedFrame.load(), kArmMillis)) {
            restoreRoot(view);
            do {
                static std::atomic_bool nbFixedTold{false};
                if (!nbFixedTold.exchange(true)) {
                    notice::failOnce("ClickGui.bootTimeout", L"ClickGUI: opening stopped because the page could not be built within five seconds.", "ClickGUI: opening stopped because the page could not be built within five seconds.");
                }
            } while (false);
            return;
        }
        if (m_bootText.empty()) {
            m_bootedViews.clear();
            m_holdContext = nullptr;
            m_heldContext = nullptr;
            m_lastState = stateJson();
            std::string language;
            if (!gameoptions::getString("game_language", language)) {
                if (!gameoptions::reload()) {
                    restoreRoot(view);
                    do {
                        static std::atomic_bool nbFixedTold{false};
                        if (!nbFixedTold.exchange(true)) {
                            notice::failOnce("ClickGui.language", L"ClickGUI: opening stopped because game_language could not be read.", "ClickGUI: opening stopped because game_language could not be read.");
                        }
                    } while (false);
                    return;
                }
                gameoptions::getString("game_language", language);
            }
            m_bootText = "window.__tkGuiInit=" + m_lastState + ";window.__tkGuiLocale="
                + json(language).dump(-1, ' ', true, json::error_handler_t::replace) + ";\n" + kScript;
            m_lastPushAt = now;
        }
        const bool anyState = GameData::instance().uiPassed(m_openedAt.load(), m_openedFrame.load(), kBootAnyStateMillis);
        const char* const probe = anyState
            ? "if(window.engine&&document.head&&!window.__tkGuiDone)engine.TriggerEvent('tk:can');"
            : "if(window.engine&&document.head&&!window.__tkGuiDone&&document.readyState==='loading')engine.TriggerEvent('tk:can');";
        m_canBoot = false;
        oreuiscript::execute(view, probe);
        if (m_canBoot) {
            m_bootedViews.push_back(view);
            m_lastBootedView.store(view);
            if (!anyState) m_holdContext = oreuiscript::context(view);
            oreuiscript::execute(view, m_bootText.c_str());
            m_state.store(State::Open);
        }
    }
    if (m_wantClose.exchange(false)) oreuiscript::execute(view, "window.__tkGuiClose&&window.__tkGuiClose();");
    if (m_wantKeyClose.exchange(false)) oreuiscript::execute(view, "window.__tkGuiKeyClose&&window.__tkGuiKeyClose();");
    if (m_forcePush.exchange(false) || now - m_lastPushAt >= kPushMillis) {
        m_lastPushAt = now;
        std::string next = stateJson();
        if (next != m_lastState) {
            m_lastState = std::move(next);
            const std::string text = "window.__tkGuiUpdate&&window.__tkGuiUpdate(" + m_lastState + ");";
            oreuiscript::execute(view, text.c_str());
        }
    }
}

void* ClickGui::routeAddress() const
{
    return Scanner::instance().address(Target::OptionsRouteBuild);
}

void* ClickGui::routeDetour()
{
    return reinterpret_cast<void*>(&detourRoute);
}

void** ClickGui::routeOriginal()
{
    return reinterpret_cast<void**>(&g_route);
}

void ClickGui::onScriptEvent(const char* text)
{
    if (std::strcmp(text, "restored") == 0) { m_restoreAcknowledged = true; return; }
    if (text[0] == 'c' && text[1] == 'a' && text[2] == 'n' && text[3] == 0) {
        m_canBoot = true;
        return;
    }
    std::lock_guard lock(m_eventMutex);
    m_events.emplace_back(text);
}

void ClickGui::pumpEvents()
{
    std::vector<std::string> events;
    {
        std::lock_guard lock(m_eventMutex);
        events.swap(m_events);
    }
    if (events.empty()) return;
    std::vector<MenuItem> tree;
    for (const std::string& text : events) {
        if (text == "hudeditor") {
            HUDEditor::instance().requestOpen();
            continue;
        }
        if (text == "close") {
            m_wantPop.store(true);
            {
                std::lock_guard lock(m_mutex);
                m_state.store(State::Closed);
                m_page.clear();
                m_pageState = nullptr;
            }
            ModuleManager::instance().saveConfig();
            continue;
        }
        clickgui::Event event;
        if (!clickgui::parseEvent(text, event)) continue;
        switch (event.op) {
        case 'L': {
            std::lock_guard lock(m_mutex);
            m_layout = std::clamp(std::atoi(event.path.c_str()), 0, 1);
            continue;
        }
        case 'T': {
            std::lock_guard lock(m_mutex);
            m_tab = clickgui::percentDecode(event.path);
            continue;
        }
        case 'P': {
            const std::size_t comma = event.arg.find(',');
            if (comma == std::string::npos) continue;
            std::lock_guard lock(m_mutex);
            m_positions[clickgui::percentDecode(event.path)] = {std::atof(event.arg.c_str()),
                                                                std::atof(event.arg.c_str() + comma + 1)};
            continue;
        }
        case 'p':
        case 'g':
        case 'x': {
            std::lock_guard lock(m_eventMutex);
            m_viewEvents.push_back(event);
            continue;
        }
        case 'l': {
            static std::atomic<int> told{0};
            if (told.fetch_add(1) < 100) log().info(L"ClickGUI (js): {}", toUtf16(clickgui::percentDecode(event.path)));
            continue;
        }
        default:
            break;
        }
        if (tree.empty()) tree = ModuleManager::instance().buildMenuItems();
        const MenuItem* const item = clickgui::findItem(tree, event.path);
        if (item && item->onPage) {
            std::lock_guard lock(m_eventMutex); m_viewEvents.push_back(event); continue;
        }
        if (item == nullptr || !clickgui::applyEvent(*item, event)) {
            static std::atomic<int> told{0};
            if (told.fetch_add(1) < 16) do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("ClickGui.failure601", std::format(L"ClickGUI: an operation did not apply ({})", toUtf16(text)), "ClickGUI: an operation did not apply");
                }
            } while (false);
        }
    }
}

}
