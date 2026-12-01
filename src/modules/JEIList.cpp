#include "modules/JEI.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "game/GameData.h"
#include "game/ItemStackOps.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <span>

namespace tsukuyomi {
namespace {

constexpr std::size_t kSearchModelBytes = 0x400;
constexpr std::uint64_t kSearchDelayMs = 150;
using SearchFn = int(__fastcall*)(void*, const void*, int);

void searchUnavailable()
{
    notice::failOnce("JEI.listSearch", L"JEI: item search is unavailable; all items are shown",
                     "JEI: item search is unavailable; all items are shown");
}

bool matchListItem(void* fn, void* model, const void* item, int& result)
{
    __try {
        result = reinterpret_cast<SearchFn>(fn)(model, item, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}

void JEI::resolveListSearch()
{
    m_listSearchDisabled = true;
    auto* const fn = static_cast<std::byte*>(m_searchMatch);
    const std::size_t size = fn != nullptr ? memory::functionSize(fn) : 0;
    if (size == 0 || !memory::isReadable(fn, size)) {
        searchUnavailable();
        return;
    }
    const std::span<std::byte> body(fn, size);
    const ScanHit text = scanRange(body, "48 83 B9 ? ? ? ? 00");
    const ScanHit player = scanRange(body, "4C 8B 67 ? 49 8D 4C 24 08 E8");
    if (text.count != 1 || player.count != 1) {
        searchUnavailable();
        return;
    }
    std::int32_t lengthAt = 0;
    std::memcpy(&lengthAt, text.address + 3, sizeof(lengthAt));
    const int playerAt = static_cast<unsigned char>(player.address[3]);
    if (lengthAt < 0x10 || lengthAt > static_cast<int>(kSearchModelBytes - 0x10)) {
        searchUnavailable();
        return;
    }
    const int stringAt = lengthAt - 0x10;
    if (stringAt > static_cast<int>(kSearchModelBytes - 0x20)
        || playerAt > static_cast<int>(kSearchModelBytes - sizeof(void*))
        || (playerAt < stringAt + 0x20 && playerAt + static_cast<int>(sizeof(void*)) > stringAt)) {
        searchUnavailable();
        return;
    }
    m_searchStringOffset = stringAt;
    m_searchPlayerOffset = playerAt;
    m_listSearchDisabled = false;
}

bool JEI::ensureData(bool recipes)
{
    const void* const player = GameData::instance().player();
    if (player == nullptr || !ensureStacks()) {
        return false;
    }
    if (!m_creativeLoaded) {
        m_creativeLoaded = true;
        jei::readCreativeItems(m_creative);
        log().info(L"JEI: read {} creative items", m_creative.size());
    }
    if (recipes && !m_recipesLoaded) {
        m_recipesLoaded = true;
        if (!jei::readRecipesFromPlayer(player, m_recipes)) {
            notice::failOnce("JEI.readRecipes", L"JEI: the recipes could not be read", "JEI: the recipes could not be read");
        }
        const std::size_t table = m_recipes.size();
        jei::readBrewing(m_creative, m_recipes);
        log().info(L"JEI: read {} recipes + {} brewing", table, m_recipes.size() - table);
    }
    return true;
}

void JEI::tickList()
{
    if (!ensureData(false)) {
        return;
    }
    std::string text;
    const std::uintptr_t box = m_searchControl.load(std::memory_order_acquire);
    if (box != 0 && uiprobe::controlNameEndsWith(box, L"tk_jei_search")) {
        uiprobe::readEditText(box, text, m_searchState);
    } else {
        m_searchControl.store(0, std::memory_order_release);
        m_searchState = {};
        m_searchEditing = false;
    }
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c + ('a' - 'A'));
        }
    }
    const std::uint64_t now = GetTickCount64();
    if (text != m_searchText) {
        m_searchText = std::move(text);
        m_searchChangedAt = now;
        m_searchDirty = true;
    }
    if (!m_listReady || (m_searchDirty && now - m_searchChangedAt >= kSearchDelayMs)) {
        filterList();
    }
}

void JEI::filterList()
{
    alignas(16) std::byte model[kSearchModelBytes]{};
    const void* const player = GameData::instance().player();
    bool search = !m_searchText.empty() && !m_listSearchDisabled && player != nullptr;
    if (search) {
        std::byte* const str = model + m_searchStringOffset;
        const std::size_t length = m_searchText.size();
        const std::size_t capacity = length <= 15 ? 15 : length;
        if (length <= 15) {
            std::memcpy(str, m_searchText.c_str(), length + 1);
        } else {
            const char* const data = m_searchText.c_str();
            std::memcpy(str, &data, sizeof(data));
        }
        std::memcpy(str + 0x10, &length, sizeof(length));
        std::memcpy(str + 0x18, &capacity, sizeof(capacity));
        std::memcpy(model + m_searchPlayerOffset, &player, sizeof(player));
    }
    m_listItems.clear();
    for (std::size_t i = 0; i < m_creative.size(); ++i) {
        int match = 1;
        if (search && !matchListItem(m_searchMatch, model, m_creative[i], match)) {
            m_listSearchDisabled = true;
            searchUnavailable();
            search = false;
            break;
        }
        if (match == 1) {
            m_listItems.push_back(static_cast<int>(i));
        }
    }
    if (!search) {
        m_listItems.clear();
        for (std::size_t i = 0; i < m_creative.size(); ++i) {
            m_listItems.push_back(static_cast<int>(i));
        }
    }
    m_searchDirty = false;
    m_listReady = true;
    m_listPage = 0;
    layoutList();
}

void JEI::layoutList()
{
    const int per = m_fit.cells();
    const int pages = std::max(1, (static_cast<int>(m_listItems.size()) + per - 1) / per);
    m_listPage = std::clamp(m_listPage, 0, pages - 1);
    m_listLive.fill(false);
    ItemStackOps& ops = ItemStackOps::instance();
    for (int c = 0; c < jei::kListCells; ++c) {
        const int ordinal = jei::gridOrdinal(c, m_fit);
        const std::size_t at = static_cast<std::size_t>(m_listPage * per + ordinal);
        if (ordinal < 0 || at >= m_listItems.size()) {
            continue;
        }
        const void* const item = m_creative[static_cast<std::size_t>(m_listItems[at])];
        m_listLive[static_cast<std::size_t>(c)] = ops.assignBaseIntoOwned(m_listStacks[static_cast<std::size_t>(c)].bytes, item);
    }
    m_listPageText = std::to_string(m_listPage + 1) + "/" + std::to_string(pages);
    containerui::requestRefresh();
}

bool JEI::bindList(void* ctrl)
{
    bool ok = true;
    ok &= containerui::bindBool(ctrl, jei::kBindList, &JEI::listBool, 0);
    ok &= containerui::bindBool(ctrl, jei::kBindListPrevOn, &JEI::listBool, 1);
    ok &= containerui::bindBool(ctrl, jei::kBindListNextOn, &JEI::listBool, 2);
    ok &= containerui::bindText(ctrl, jei::kBindListPage, &JEI::listText, 0);
    ok &= containerui::bindCollectionInt(ctrl, jei::kBindListIcon, &JEI::listIcon, 0);
    ok &= containerui::onButtonPressed(ctrl, jei::kButtonListPrev, &JEI::listButton, 0);
    ok &= containerui::onButtonPressed(ctrl, jei::kButtonListNext, &JEI::listButton, 1);
    ok &= containerui::onButtonPressed(ctrl, jei::kButtonSearchOn, &JEI::listButton, 2);
    ok &= containerui::onButtonPressed(ctrl, jei::kButtonSearchOff, &JEI::listButton, 3);
    ok &= containerui::onButtonPressed(ctrl, jei::kButtonSearchClear, &JEI::listButton, 4);
    ok &= containerui::onButtonPressed(ctrl, jei::kButtonSearchHover, &JEI::listButton, 5);
    return ok;
}

bool JEI::listBool(std::uintptr_t arg)
{
    const JEI& self = instance();
    if (self.m_viewOpen) {
        return false;
    }
    switch (arg) {
    case 0:
        return true;
    case 1:
        return self.m_listPage > 0;
    case 2:
        return (self.m_listPage + 1) * self.m_fit.cells() < static_cast<int>(self.m_listItems.size());
    default:
        return false;
    }
}

void JEI::listText(std::uintptr_t, char* out, std::size_t cap)
{
    if (cap != 0) {
        std::snprintf(out, cap, "%s", instance().m_listPageText.c_str());
    }
}

void JEI::listButton(std::uintptr_t arg)
{
    JEI& self = instance();
    if (!self.enabled() || self.m_viewOpen) {
        return;
    }
    if (arg == 2 || arg == 3) {
        self.m_searchEditing = arg == 2;
    } else if (arg <= 1 && self.m_listReady) {
        self.m_listPage += arg == 0 ? -1 : 1;
        self.layoutList();
    }
}

const void* JEI::gridStack(int index) const
{
    if (index < 0 || index >= jei::kListCells || !m_stacksMade) {
        return nullptr;
    }
    const auto at = static_cast<std::size_t>(index);
    if (!m_viewOpen) {
        return m_listLive[at] ? m_listStacks[at].bytes : nullptr;
    }
    return m_marksMode && m_markLive[at] ? m_markStacks[at].bytes : nullptr;
}

int JEI::listIcon(void*, const std::string& coll, int index, std::uintptr_t)
{
    const void* const stack = coll == jei::kListCollection ? instance().gridStack(index) : nullptr;
    return stack != nullptr ? containerui::idAuxOfItem(jei::itemOf(stack), jei::auxOf(stack)) : 0;
}

}
