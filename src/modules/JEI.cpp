#include "modules/JEI.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "hooks/HookManager.h"
#include "game/UiProbe.h"
#include "ui/Menu.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <Windows.h>

#include <cstring>

namespace tsukuyomi {

namespace {

using FilterFn = int(__fastcall*)(void* self, const void* item, const std::uint8_t* flag);
using MatchFn = int(__fastcall*)(void* model, const void* item, int mode);
using BoolVfn = bool(__fastcall*)(void* self);

FilterFn g_tabFilter = nullptr;
FilterFn g_searchFilter = nullptr;

constexpr int kShow = 1;
constexpr int kHide = 3;

constexpr std::size_t kCreativeSlotDisp = 0x34;
constexpr std::size_t kSearchMatchRel = 0x43;

int __fastcall detourTabFilter(void* self, const void* item, const std::uint8_t* flag)
{
    return JEI::instance().onTabFilter(self, item, flag);
}

int __fastcall detourSearchFilter(void* self, const void* item, const std::uint8_t* flag)
{
    return JEI::instance().onSearchFilter(self, item, flag);
}

bool callBoolSlot(void* object, int slot, bool& ok)
{
    __try {
        void* const* const vtable = *static_cast<void* const* const*>(object);
        void* const fn = vtable[slot];
        if (!memory::inGameModule(fn)) {
            ok = false;
            return false;
        }
        ok = true;
        return reinterpret_cast<BoolVfn>(fn)(object);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
        return false;
    }
}

int callMatch(void* fn, void* model, const void* item, bool& ok)
{
    __try {
        ok = true;
        return reinterpret_cast<MatchFn>(fn)(model, item, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
        return kHide;
    }
}

void* readModel(void* self)
{
    __try {
        return *reinterpret_cast<void**>(static_cast<std::byte*>(self) + 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

}

JEI& JEI::instance()
{
    static JEI module;
    static const bool keys = [] {
        module.m_recipeKey.set({'R'});
        module.m_usageKey.set({'U'});
        module.m_bookmarkKey.set({'A'});
        return true;
    }();
    (void)keys;
    return module;
}

MenuItem JEI::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    MenuItem recipe = menu::keybind(
        L"Recipe key", [this] { return m_recipeKey.combo(); },
        [this](std::vector<int> combo) { m_recipeKey.set(std::move(combo)); }, {'R'});
    bindPad(recipe, m_recipeKey);
    children.push_back(std::move(recipe));
    MenuItem usage = menu::keybind(
        L"Usage key", [this] { return m_usageKey.combo(); },
        [this](std::vector<int> combo) { m_usageKey.set(std::move(combo)); }, {'U'});
    bindPad(usage, m_usageKey);
    children.push_back(std::move(usage));
    MenuItem mark = menu::keybind(
        L"Bookmark key", [this] { return m_bookmarkKey.combo(); },
        [this](std::vector<int> combo) { m_bookmarkKey.set(std::move(combo)); }, {'A'});
    bindPad(mark, m_bookmarkKey);
    children.push_back(std::move(mark));
    children.push_back(menu::toggle(
        L"Cheat mode", [this] { return m_cheat.load(std::memory_order_acquire); },
        [this] { m_cheat.store(!m_cheat.load(std::memory_order_acquire), std::memory_order_release); }));
    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

namespace {
std::vector<int> readKeys(const tsukuyomi::Json& section, const char* key, std::vector<int> fallback)
{
    const auto it = section.find(key);
    if (it == section.end() || !it->is_array()) {
        return fallback;
    }
    std::vector<int> combo;
    for (const auto& value : *it) {
        if (value.is_number_integer()) {
            combo.push_back(value.get<int>());
        }
    }
    return combo;
}
}

void JEI::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_recipeKey.set(readKeys(section, "recipeKeys", {'R'}));
    m_usageKey.set(readKeys(section, "usageKeys", {'U'}));
    m_bookmarkKey.set(readKeys(section, "bookmarkKeys", {'A'}));
    std::vector<std::pair<std::string, int>> marks;
    if (const auto it = section.find("bookmarks"); it != section.end() && it->is_array()) {
        for (const auto& one : *it) {
            if (one.is_array() && one.size() == 2 && one[0].is_string() && one[1].is_number_integer()) {
                marks.emplace_back(one[0].get<std::string>(), one[1].get<int>());
            }
        }
    }
    {
        const std::lock_guard<std::mutex> lock(m_marksLock);
        m_bookmarks = std::move(marks);
    }
    if (const auto it = section.find("cheatMode"); it != section.end() && it->is_boolean()) {
        m_cheat.store(it->get<bool>(), std::memory_order_release);
    }
}

void JEI::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["recipeKeys"] = m_recipeKey.combo();
    section["usageKeys"] = m_usageKey.combo();
    section["bookmarkKeys"] = m_bookmarkKey.combo();
    tsukuyomi::Json marks = tsukuyomi::Json::array();
    {
        const std::lock_guard<std::mutex> lock(m_marksLock);
        for (const auto& [name, aux] : m_bookmarks) {
            marks.push_back(tsukuyomi::Json::array({name, aux}));
        }
    }
    section["bookmarks"] = marks;
    section["cheatMode"] = m_cheat.load(std::memory_order_acquire);
}

void* JEI::modelOf(void* self)
{
    return self != nullptr ? readModel(self) : nullptr;
}

bool JEI::isCreative(void* model) const
{
    if (model == nullptr || m_creativeSlot < 0) {
        return true;
    }
    bool ok = false;
    const bool creative = callBoolSlot(model, m_creativeSlot, ok);
    if (!ok) {
        notice::failOnce("JEI.creative", L"JEI: could not ask the recipe book whether it is in creative mode; the recipe book stays vanilla",
                         "JEI: the recipe book could not be read; it stays vanilla");
        return true;
    }
    return creative;
}

int JEI::onTabFilter(void* self, const void* item, const std::uint8_t* flag)
{
    if (!available()) return g_tabFilter(self, item, flag);
    void* const model = modelOf(self);
    if (model != nullptr) {
        m_craftingModel = model;
    }
    if (!enabled() || m_stopped.load(std::memory_order_acquire)) {
        return g_tabFilter(self, item, flag);
    }
    if (isCreative(model)) {
        return g_tabFilter(self, item, flag);
    }
    return kShow;
}

int JEI::onSearchFilter(void* self, const void* item, const std::uint8_t* flag)
{
    if (!available()) return g_searchFilter(self, item, flag);
    void* const model = modelOf(self);
    if (model != nullptr) {
        m_craftingModel = model;
    }
    if (!enabled() || m_stopped.load(std::memory_order_acquire) || m_searchMatch == nullptr) {
        return g_searchFilter(self, item, flag);
    }
    if (isCreative(model)) {
        return g_searchFilter(self, item, flag);
    }
    bool ok = false;
    const int match = callMatch(m_searchMatch, model, item, ok);
    if (!ok) {
        notice::failOnce("JEI.search", L"JEI: the recipe book search could not be matched; the search tab stays vanilla",
                         "JEI: the recipe book search failed; it stays vanilla");
        return g_searchFilter(self, item, flag);
    }
    return match == kHide ? kHide : kShow;
}

void JEI::installHooks(HookManager& hooks)
{
    const auto& scanner = Scanner::instance();
    std::byte* const tab = scanner.address(Target::JeiTabFilter);
    std::byte* const search = scanner.address(Target::JeiSearchFilter);
    if (tab == nullptr || search == nullptr) {
        notice::failOnce("JEI.signature", L"JEI: unavailable because its required signature was not found.",
                         "JEI: unavailable because its required signature was not found.");
        return;
    }
    std::int32_t disp = 0;
    std::memcpy(&disp, tab + kCreativeSlotDisp, sizeof(disp));
    m_searchMatch = memory::ripTarget(search, kSearchMatchRel);
    if (disp <= 0 || disp >= 0x1000 || disp % 8 != 0 || !memory::inGameModule(m_searchMatch)) {
        notice::failOnce("JEI.verify", L"JEI: the recipe book filters did not match their expected shape; JEI is off",
                         "JEI is off: the recipe book filters were not recognised");
        return;
    }
    m_creativeSlot = disp / 8;
    jei::resolve(tab);
    const bool ok = hooks.create(tab, reinterpret_cast<void*>(&detourTabFilter), reinterpret_cast<void**>(&g_tabFilter),
                                 L"JeiTabFilter")
                    && hooks.create(search, reinterpret_cast<void*>(&detourSearchFilter),
                                    reinterpret_cast<void**>(&g_searchFilter), L"JeiSearchFilter");
    m_hooked.store(ok, std::memory_order_release);
    log().info(L"JEI: recipe book filters {}", ok ? L"hooked" : L"NOT hooked");
}

void JEI::onScansReady()
{
    const auto& scanner = Scanner::instance();
    m_recipeBookEntry = scanner.address(Target::JeiRecipeBookEntry);
    m_hoverName = scanner.address(Target::ItemStackHoverName);
    if (std::byte* handler = scanner.address(Target::JeiRecipePlace)) {
        std::int32_t flag = 0;
        std::memcpy(&flag, handler + 16, 4);
        void* const place = memory::ripTarget(handler + 24, 1);
        if (flag > 0 && flag < 0x4000 && memory::inGameModule(place)) {
            m_placeFlag = flag;
            m_placeFn = place;
        }
    }
    if (m_placeFn == nullptr) {
        notice::failOnce("JEI.place", L"JEI: the recipe book place function was not found; the + buttons are hidden",
                         "JEI: the + buttons are not available");
    }
    if (!available()) {
        return;
    }
    if (m_recipeBookEntry == nullptr) {
        notice::failOnce("JEI.bookEntry", L"JEI: the recipe book entries could not be read; clicking the recipe book stays vanilla",
                         "JEI: the recipe book entries could not be read");
    }
    resolveListSearch();
    uiprobe::watchPressedControl(L"tk_jei_search", &m_searchControl);
    uiprobe::registerDefExtension("common", "stack_splitting_overlay", "", jei::panelJson());
    containerui::addObserver(this);
    containerui::setSlotInterceptor(&JEI::interceptSlot);
}

void JEI::onEnabledChanged(bool enabled)
{
    if (!enabled) {
        m_searchEditing = false;
        closeView();
    }
}

void JEI::shutdown()
{
    m_stopped.store(true, std::memory_order_release);
    containerui::setSlotInterceptor(nullptr);
    containerui::removeObserver(this);
    m_viewOpen = false;
}

}
