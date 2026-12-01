#include "modules/JEI.h"
#include "game/ModTextDisplay.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "game/GameCommand.h"
#include "game/GameData.h"
#include "game/GameString.h"
#include "game/ItemStackOps.h"
#include "game/SystemInfo.h"
#include "input/GameButtons.h"
#include "modules/HUDEditor.h"
#include "game/UiProbe.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <span>
#include <string_view>

namespace tsukuyomi {

namespace {

namespace cui = containerui;

constexpr std::uint32_t kRecipeSelect = cui::buttonId("button.recipe_select");
constexpr std::uint32_t kRecipeSecondary = cui::buttonId("button.recipe_secondary");

enum BoolKind { kBView, kBPrev, kBNext, kBBack, kBSlot, kBPlus, kBGrid, kBOn, kBCol, kBRow };
enum TextKind { kTTitle, kTPage, kTType };
enum ButtonKind { kBtnBack, kBtnClose, kBtnPrev, kBtnNext, kBtnNoop, kBtnPlus, kBtnPlusMax, kBtnMarks };

using PlaceFn = void(__fastcall*)(void* ctrl, const std::string* coll, int index, bool max);

bool callPlace(void* fn, void* ctrl, int flagOffset, const std::string* coll, int index, bool max)
{
    __try {
        static_cast<std::uint8_t*>(ctrl)[flagOffset] = 1;
        reinterpret_cast<PlaceFn>(fn)(ctrl, coll, index, max);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

constexpr const char* kBookTabs[] = {"recipe_construction", "recipe_equipment", "recipe_items", "recipe_nature"};
constexpr int kBookTabLimit = 4096;

constexpr std::uintptr_t arg(int kind, int index)
{
    return (static_cast<std::uintptr_t>(kind) << 8) | static_cast<std::uintptr_t>(index);
}
constexpr int argKind(std::uintptr_t a) { return static_cast<int>(a >> 8); }
constexpr int argIndex(std::uintptr_t a) { return static_cast<int>(a & 0xFF); }

constexpr std::uint64_t kCycleMs = 1000;

using BookEntryFn = const void*(__fastcall*)(void* ctrl, const std::string* coll, int index);
using HoverNameFn = void(__fastcall*)(const void* stack, void* out);

const void* callBookEntry(void* fn, void* ctrl, const std::string* coll, int index)
{
    __try {
        return reinterpret_cast<BookEntryFn>(fn)(ctrl, coll, index);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool callHoverName(void* fn, const void* stack, void* out)
{
    __try {
        reinterpret_cast<HoverNameFn>(fn)(stack, out);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool makeStackGuarded(void* buf, std::size_t size) { return ItemStackOps::instance().makeEmpty(buf, size); }
bool destroyStackGuarded(void* buf) { return ItemStackOps::instance().destroyMade(buf); }

bool isNamedCollection(const void* str, const char* name)
{
    constexpr std::size_t kLength = sizeof(jei::kCollection) - 1;
    static_assert(sizeof(jei::kCollection) == sizeof(jei::kListCollection));
    __try {
        const auto* const bytes = static_cast<const std::byte*>(str);
        if (*reinterpret_cast<const std::size_t*>(bytes + 0x10) != kLength) {
            return false;
        }
        const std::size_t capacity = *reinterpret_cast<const std::size_t*>(bytes + 0x18);
        const char* const text = capacity >= 16 ? *reinterpret_cast<const char* const*>(bytes)
                                                : reinterpret_cast<const char*>(bytes);
        return std::memcmp(text, name, kLength) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void copyText(char* out, std::size_t cap, const std::string& text)
{
    if (cap != 0) {
        std::snprintf(out, cap, "%s", text.c_str());
    }
}

}

bool JEI::ensureStacks()
{
    if (m_stacksMade) {
        return true;
    }
    if (!ItemStackOps::instance().canMake()) {
        notice::failOnce("JEI.stacks", L"JEI: could not find how the game makes item stacks; the recipe view is not shown",
                         "JEI: the recipe view could not be shown");
        return false;
    }
    auto makeAll = [](StackBuf* bufs, std::size_t n, std::size_t& made) {
        for (made = 0; made < n; ++made) {
            if (!makeStackGuarded(bufs[made].bytes, sizeof(bufs[made].bytes))) {
                return false;
            }
        }
        return true;
    };
    std::size_t cells = 0;
    std::size_t targets = 0;
    std::size_t marks = 0;
    std::size_t list = 0;
    const bool ok = makeAll(m_stacks.data(), m_stacks.size(), cells) && makeAll(m_targets.data(), m_targets.size(), targets)
                    && makeAll(m_markStacks.data(), m_markStacks.size(), marks)
                    && makeAll(m_listStacks.data(), m_listStacks.size(), list);
    if (!ok) {
        for (std::size_t i = 0; i < cells; ++i) {
            destroyStackGuarded(m_stacks[i].bytes);
        }
        for (std::size_t i = 0; i < targets; ++i) {
            destroyStackGuarded(m_targets[i].bytes);
        }
        for (std::size_t i = 0; i < marks; ++i) {
            destroyStackGuarded(m_markStacks[i].bytes);
        }
        for (std::size_t i = 0; i < list; ++i) {
            destroyStackGuarded(m_listStacks[i].bytes);
        }
        notice::failOnce("JEI.stacks", L"JEI: making the item stacks for the recipe view faulted; the recipe view is not shown",
                         "JEI: the recipe view could not be shown");
        return false;
    }
    m_targetMade.fill(true);
    m_stacksMade = true;
    return true;
}

void JEI::releaseStacks()
{
    if (!m_stacksMade) {
        return;
    }
    for (StackBuf& one : m_stacks) {
        destroyStackGuarded(one.bytes);
    }
    for (StackBuf& one : m_markStacks) {
        destroyStackGuarded(one.bytes);
    }
    for (StackBuf& one : m_listStacks) {
        destroyStackGuarded(one.bytes);
    }
    m_listLive.fill(false);
    m_markLive.fill(false);
    for (int i = 0; i < kHistory; ++i) {
        if (m_targetMade[static_cast<std::size_t>(i)]) {
            destroyStackGuarded(m_targets[static_cast<std::size_t>(i)].bytes);
            m_targetMade[static_cast<std::size_t>(i)] = false;
        }
    }
    m_cellLive.fill(false);
    m_stacksMade = false;
}

const void* JEI::stackFor(const void* collectionName, int index)
{
    JEI& self = instance();
    if (collectionName == nullptr || index < 0 || !self.enabled() || !self.m_stacksMade) {
        return nullptr;
    }
    if (isNamedCollection(collectionName, jei::kListCollection)) {
        return self.gridStack(index);
    }
    if (!self.m_viewOpen || self.m_marksMode) {
        return nullptr;
    }
    if (index >= jei::kCells || !self.m_cellLive[static_cast<std::size_t>(index)]
        || !isNamedCollection(collectionName, jei::kCollection)) {
        return nullptr;
    }
    return self.m_stacks[static_cast<std::size_t>(index)].bytes;
}

bool JEI::interceptSlot(std::uint32_t id, int state, const std::string& coll, int index)
{
    JEI& self = instance();
    if (!self.enabled() || self.m_stopped.load(std::memory_order_acquire)) {
        return false;
    }
    const bool cheat = self.m_cheat.load(std::memory_order_acquire);
    if (coll == jei::kListCollection) {
        const void* const stack = state == cui::kStatePressed ? self.gridStack(index) : nullptr;
        const bool left = id == cui::button::kTakeAllPlaceAll;
        const bool right = id == cui::button::kTakeHalfPlaceOne;
        if (stack != nullptr && cheat && (left || right)) {
            self.queueGive(stack, left);
        } else if (stack != nullptr && (left || right)) {
            if (self.m_viewOpen) {
                self.openFromMark(index, right);
            } else {
                self.openQuery(stack, right, false);
            }
        }
        return true;
    }
    if (coll == jei::kCollection) {
        if (state == cui::kStatePressed && index >= 0 && index < jei::kCells && self.m_cellLive[static_cast<std::size_t>(index)]) {
            const bool left = id == cui::button::kTakeAllPlaceAll;
            const bool right = id == cui::button::kTakeHalfPlaceOne;
            if (cheat && (left || right)) {
                self.queueGive(self.m_stacks[static_cast<std::size_t>(index)].bytes, left);
            } else if (left || right) {
                self.openFromCell(index, right);
            }
        }
        return true;
    }
    if (coll.rfind("recipe_", 0) == 0 && (id == kRecipeSelect || id == kRecipeSecondary)) {
        if (!self.m_recipeBookEntry || self.isCreative(self.m_craftingModel)) {
            return false;
        }
        if (state == cui::kStatePressed) {
            if (cheat) {
                void* const ctrl = cui::screenController();
                const void* const entry = self.m_recipeBookEntry != nullptr && ctrl != nullptr
                                              ? callBookEntry(self.m_recipeBookEntry, ctrl, &coll, index)
                                              : nullptr;
                if (entry != nullptr && jei::itemOf(entry) != nullptr) {
                    self.queueGive(entry, id == kRecipeSelect);
                }
            } else {
                self.openFromBook(coll, index, id == kRecipeSecondary);
            }
        }
        return true;
    }
    return false;
}

void JEI::openFromBook(const std::string& coll, int index, bool uses)
{
    void* const ctrl = cui::screenController();
    if (m_recipeBookEntry == nullptr || ctrl == nullptr || index < 0) {
        return;
    }
    const void* const entry = callBookEntry(m_recipeBookEntry, ctrl, &coll, index);
    if (entry == nullptr || jei::itemOf(entry) == nullptr) {
        return;
    }
    openQuery(entry, uses, m_viewOpen);
}

const void* JEI::hoveredStack()
{
    std::string coll;
    int index = -1;
    void* const ctrl = cui::screenController();
    const bool over = cui::hovered(coll, index) || (cui::slotPitchPixels() <= 0 && cui::lastHovered(coll, index));
    if (ctrl == nullptr || !over || index < 0) {
        return nullptr;
    }
    if (coll == jei::kListCollection) {
        return gridStack(index);
    }
    if (coll == jei::kCollection) {
        return m_viewOpen && !m_marksMode && index < jei::kCells && m_cellLive[static_cast<std::size_t>(index)]
                   ? m_stacks[static_cast<std::size_t>(index)].bytes
                   : nullptr;
    }
    if (coll.rfind("recipe_", 0) == 0) {
        const void* const entry = m_recipeBookEntry != nullptr ? callBookEntry(m_recipeBookEntry, ctrl, &coll, index) : nullptr;
        return entry != nullptr && jei::itemOf(entry) != nullptr ? entry : nullptr;
    }
    const void* const stack = cui::screenStackOf(ctrl, coll, index);
    return stack != nullptr && !cui::isEmpty(stack) ? stack : nullptr;
}

void JEI::toggleBookmark()
{
    const void* const stack = hoveredStack();
    const std::string name = stack != nullptr ? cui::itemName(stack) : std::string();
    if (name.empty()) {
        return;
    }
    const int aux = std::max(0, jei::auxOf(stack));
    {
        const std::lock_guard<std::mutex> lock(m_marksLock);
        const auto it = std::find(m_bookmarks.begin(), m_bookmarks.end(), std::make_pair(name, aux));
        if (it != m_bookmarks.end()) {
            m_bookmarks.erase(it);
        } else if (m_bookmarks.size() < 512) {
            m_bookmarks.emplace_back(name, aux);
        }
    }
    uiprobe::markSettingsDirty();
    if (m_viewOpen && m_marksMode) {
        layoutMarks();
    }
}

void JEI::openMarks()
{
    if (!ensureData(false)) {
        return;
    }
    m_searchEditing = false;
    m_marksMode = true;
    m_viewOpen = true;
    m_depth = 0;
    m_cellLive.fill(false);
    m_slotOn.fill(false);
    m_plusOn.fill(false);
    layoutMarks();
}

void JEI::layoutMarks()
{
    std::vector<std::pair<std::string, int>> marks;
    {
        const std::lock_guard<std::mutex> lock(m_marksLock);
        marks = m_bookmarks;
    }
    const int per = m_fit.cells();
    const int pages = std::max(1, (static_cast<int>(marks.size()) + per - 1) / per);
    m_marksPage = std::clamp(m_marksPage, 0, pages - 1);
    ItemStackOps& ops = ItemStackOps::instance();
    m_markLive.fill(false);
    for (int c = 0; c < jei::kMarkCells; ++c) {
        const int ordinal = jei::gridOrdinal(c, m_fit);
        const int at = m_marksPage * per + ordinal;
        if (ordinal < 0 || at >= static_cast<int>(marks.size())) {
            continue;
        }
        for (const void* item : m_creative) {
            if (jei::auxOf(item) == marks[static_cast<std::size_t>(at)].second
                && cui::itemName(item) == marks[static_cast<std::size_t>(at)].first) {
                m_markLive[static_cast<std::size_t>(c)] = ops.assignBaseIntoOwned(m_markStacks[static_cast<std::size_t>(c)].bytes, item);
                break;
            }
        }
    }
    m_title = {"tsukuyomi.hud.jei.bookmarkCount", "Bookmarks (%s)", {std::to_string(marks.size())}};
    m_page = std::to_string(m_marksPage + 1) + "/" + std::to_string(pages);
    m_matches.clear();
    cui::requestRefresh();
}

void JEI::openFromMark(int index, bool uses)
{
    if (index < 0 || index >= jei::kMarkCells || !m_markLive[static_cast<std::size_t>(index)]) {
        return;
    }
    m_marksMode = false;
    openQuery(m_markStacks[static_cast<std::size_t>(index)].bytes, uses, false);
}

void JEI::openFromHovered(bool uses)
{
    if (!enabled() || GameData::instance().player() == nullptr) {
        return;
    }
    if (const void* stack = hoveredStack()) {
        openQuery(stack, uses, m_viewOpen && !m_marksMode);
    }
}

void JEI::queueGive(const void* stack, bool stack64)
{
    const std::string name = cui::itemName(stack);
    if (name.empty() || m_pendingGive.size() >= 8) {
        return;
    }
    const int count = stack64 ? std::max(1, cui::maxStackOfItem(jei::itemOf(stack))) : 1;
    m_pendingGive.push_back(std::format("/give @s {} {} {}", name, count, std::max(0, jei::auxOf(stack))));
}

void JEI::openFromCell(int index, bool uses)
{
    if (!m_viewOpen || index < 0 || index >= jei::kCells || !m_cellLive[static_cast<std::size_t>(index)]) {
        return;
    }
    openQuery(m_stacks[static_cast<std::size_t>(index)].bytes, uses, true);
}

void JEI::openQuery(const void* source, bool uses, bool pushHistory)
{
    if (!ensureData()) {
        return;
    }
    m_searchEditing = false;
    ItemStackOps& ops = ItemStackOps::instance();
    int slot = pushHistory ? m_depth : 0;
    if (slot >= kHistory) {
        for (int i = 1; i < kHistory; ++i) {
            ops.assignBaseFrom(m_targets[static_cast<std::size_t>(i - 1)].bytes, m_targets[static_cast<std::size_t>(i)].bytes);
            m_queries[static_cast<std::size_t>(i - 1)] = m_queries[static_cast<std::size_t>(i)];
        }
        slot = kHistory - 1;
    }
    if (!ops.assignBaseFrom(m_targets[static_cast<std::size_t>(slot)].bytes, source)) {
        return;
    }
    m_queries[static_cast<std::size_t>(slot)] = Query{uses, 0};
    m_depth = slot + 1;
    m_viewOpen = true;
    m_marksMode = false;
    layoutPage();
}

void JEI::closeView()
{
    m_viewOpen = false;
    m_marksMode = false;
    m_depth = 0;
    m_cellLive.fill(false);
    cui::requestRefresh();
}

void JEI::goBack()
{
    if (m_depth <= 1) {
        closeView();
        return;
    }
    --m_depth;
    layoutPage();
}

void JEI::turnPage(int delta)
{
    if (m_marksMode) {
        std::size_t count = 0;
        {
            const std::lock_guard<std::mutex> lock(m_marksLock);
            count = m_bookmarks.size();
        }
        const int pages = std::max(1, (static_cast<int>(count) + m_fit.cells() - 1) / m_fit.cells());
        m_marksPage = (m_marksPage + delta + pages) % pages;
        layoutMarks();
        return;
    }
    if (m_depth <= 0) {
        return;
    }
    Query& q = m_queries[static_cast<std::size_t>(m_depth - 1)];
    const int pages = std::max(1, (static_cast<int>(m_matches.size()) + m_fit.recipes() - 1) / m_fit.recipes());
    q.page = (q.page + delta + pages) % pages;
    layoutPage();
}

const std::vector<const void*>& JEI::alternativesOf(const void* ingredient)
{
    auto it = m_altCache.find(ingredient);
    if (it != m_altCache.end()) {
        return it->second;
    }
    std::vector<const void*> alts;
    for (const void* item : m_creative) {
        if (jei::ingredientMatches(ingredient, item) == 1) {
            alts.push_back(item);
            if (alts.size() >= 64) {
                break;
            }
        }
    }
    return m_altCache.emplace(ingredient, std::move(alts)).first->second;
}

void JEI::layoutPage()
{
    if (m_depth <= 0) {
        closeView();
        return;
    }
    const Query& q = m_queries[static_cast<std::size_t>(m_depth - 1)];
    const void* const target = m_targets[static_cast<std::size_t>(m_depth - 1)].bytes;
    m_matches.clear();
    for (int i = 0; i < static_cast<int>(m_recipes.size()); ++i) {
        const jei::RecipeInfo& r = m_recipes[static_cast<std::size_t>(i)];
        if (r.tag == "deprecated") {
            continue;
        }
        bool hit = false;
        if (q.uses) {
            for (const void* ing : r.ingredients) {
                if (ing != nullptr && jei::ingredientMatches(ing, target) == 1) {
                    hit = true;
                    break;
                }
            }
            for (const auto& [cell, items] : r.fixedCells) {
                (void)cell;
                hit = hit || std::any_of(items.begin(), items.end(), [target](const void* one) { return jei::sameItemAndAux(one, target); });
            }
        } else {
            for (const void* res : r.results) {
                if (jei::sameItemAndAux(res, target)) {
                    hit = true;
                    break;
                }
            }
        }
        if (hit) {
            m_matches.push_back(i);
        }
    }
    std::stable_sort(m_matches.begin(), m_matches.end(), [this](int a, int b) {
        return jei::tagOrder(m_recipes[static_cast<std::size_t>(a)].tag) < jei::tagOrder(m_recipes[static_cast<std::size_t>(b)].tag);
    });
    const int per = m_fit.recipes();
    const int pages = std::max(1, (static_cast<int>(m_matches.size()) + per - 1) / per);
    const int page = std::clamp(q.page, 0, pages - 1);
    const auto title = q.uses ? displaytext::Literal{"tsukuyomi.hud.jei.uses", "Uses: %s"}
                              : displaytext::Literal{"tsukuyomi.hud.jei.recipes", "Recipes: %s"};
    m_title = {title.key, title.english, {displayName(target)}};
    m_page = m_matches.empty() ? std::string("0/0") : std::to_string(page + 1) + "/" + std::to_string(pages);
    for (auto& alts : m_cellAlts) {
        alts.clear();
    }
    for (int s = 0; s < jei::kRecipesPerPage; ++s) {
        const int ordinal = jei::recipeOrdinal(s, m_fit);
        const int at = page * per + ordinal;
        m_slotOn[static_cast<std::size_t>(s)] = ordinal >= 0 && at < static_cast<int>(m_matches.size());
        if (!m_slotOn[static_cast<std::size_t>(s)]) {
            m_recipeTags[static_cast<std::size_t>(s)].clear();
            m_plusOn[static_cast<std::size_t>(s)] = false;
            continue;
        }
        const jei::RecipeInfo& r = m_recipes[static_cast<std::size_t>(m_matches[static_cast<std::size_t>(at)])];
        m_recipeTags[static_cast<std::size_t>(s)] = r.tag;
        m_slotRecipe[static_cast<std::size_t>(s)] = m_matches[static_cast<std::size_t>(at)];
        const int grid = cui::collectionSize("crafting_input_items");
        const bool fits = grid >= 9 || (grid == 4 && r.width <= 2 && r.height <= 2);
        m_plusOn[static_cast<std::size_t>(s)] = m_placeFn != nullptr && r.tag == "crafting_table" && fits && !r.results.empty()
            && std::ranges::count_if(m_recipes, [&](const auto& other) {
                return other.tag == "crafting_table" && !other.results.empty()
                    && jei::sameItemAndAux(other.results.front(), r.results.front());
            }) == 1;
        const int base = s * jei::kCellsPerRecipe;
        int serial = 0;
        for (int y = 0; y < r.height; ++y) {
            for (int x = 0; x < r.width; ++x, ++serial) {
                const void* ing = r.ingredients[static_cast<std::size_t>(serial)];
                const int cell = jei::gridCellOf(x, y, r.width, r.height, serial);
                if (ing == nullptr || cell < 0) {
                    continue;
                }
                m_cellAlts[static_cast<std::size_t>(base + cell)] = alternativesOf(ing);
            }
        }
        for (const auto& [cell, items] : r.fixedCells) {
            if (cell >= 0 && cell < jei::kOutputCell) {
                m_cellAlts[static_cast<std::size_t>(base + cell)] = items;
            }
        }
        if (!r.results.empty()) {
            m_cellAlts[static_cast<std::size_t>(base + jei::kOutputCell)] = {r.results.front()};
        }
    }
    m_cycle = 0;
    m_lastCycleMs = GetTickCount64();
    assignCells();
}

void JEI::assignCells()
{
    ItemStackOps& ops = ItemStackOps::instance();
    for (int c = 0; c < jei::kCells; ++c) {
        const auto& alts = m_cellAlts[static_cast<std::size_t>(c)];
        if (alts.empty()) {
            m_cellLive[static_cast<std::size_t>(c)] = false;
            continue;
        }
        const void* src = alts[m_cycle % alts.size()];
        m_cellLive[static_cast<std::size_t>(c)] = ops.assignBaseIntoOwned(m_stacks[static_cast<std::size_t>(c)].bytes, src);
    }
    cui::requestRefresh();
}

bool JEI::findBookPosition(const void* item, std::string& coll, int& index) const
{
    void* const ctrl = cui::screenController();
    if (m_recipeBookEntry == nullptr || ctrl == nullptr || jei::itemOf(item) == nullptr) {
        return false;
    }
    for (const char* tab : kBookTabs) {
        const std::string name(tab);
        for (int i = 0; i < kBookTabLimit; ++i) {
            const void* const entry = callBookEntry(m_recipeBookEntry, ctrl, &name, i);
            if (entry == nullptr || jei::itemOf(entry) == nullptr) {
                break;
            }
            if (jei::sameItemAndAux(entry, item)) {
                coll = name;
                index = i;
                return true;
            }
        }
    }
    return false;
}

void JEI::placeRecipe(int slot, bool max)
{
    if (slot < 0 || slot >= jei::kRecipesPerPage || !m_plusOn[static_cast<std::size_t>(slot)]) {
        return;
    }
    const int at = m_slotRecipe[static_cast<std::size_t>(slot)];
    if (at < 0 || at >= static_cast<int>(m_recipes.size()) || m_recipes[static_cast<std::size_t>(at)].results.empty()) {
        return;
    }
    void* const ctrl = cui::screenController();
    std::string coll;
    int index = -1;
    if (ctrl == nullptr || !findBookPosition(m_recipes[static_cast<std::size_t>(at)].results.front(), coll, index)) {
        notice::failOnce("JEI.placeFind", L"JEI: the recipe's item was not found in the recipe book; it could not be placed",
                         "JEI: the recipe could not be placed");
        return;
    }
    if (!callPlace(m_placeFn, ctrl, m_placeFlag, &coll, index, max)) {
        m_placeFn = nullptr;
        notice::failOnce("JEI.placeCall", L"JEI: placing a recipe faulted; the + buttons are hidden", "JEI: the recipe could not be placed");
    }
}

std::string JEI::displayName(const void* stack) const
{
    std::string name;
    if (m_hoverName == nullptr || stack == nullptr) {
        return name;
    }
    alignas(8) std::byte str[32]{};
    if (!callHoverName(m_hoverName, stack, str)) {
        return name;
    }
    gamestring::read(str, name);
    gamestring::release(str);
    return name;
}

void JEI::onScreenCreated(void* ctrl)
{
    int ok = 0;
    int tried = 0;
    auto count = [&ok, &tried](bool r) {
        ++tried;
        ok += r ? 1 : 0;
    };
    count(bindList(ctrl));
    count(cui::bindBool(ctrl, jei::kBindView, &JEI::viewBool, arg(kBView, 0)));
    count(cui::bindBool(ctrl, jei::kBindPrevOn, &JEI::viewBool, arg(kBPrev, 0)));
    count(cui::bindBool(ctrl, jei::kBindNextOn, &JEI::viewBool, arg(kBNext, 0)));
    count(cui::bindBool(ctrl, jei::kBindBackOn, &JEI::viewBool, arg(kBBack, 0)));
    count(cui::bindLongText(ctrl, jei::kBindTitle, &JEI::viewLongText, arg(kTTitle, 0)));
    count(cui::bindText(ctrl, jei::kBindPage, &JEI::viewText, arg(kTPage, 0)));
    for (int s = 0; s < jei::kRecipesPerPage; ++s) {
        count(cui::bindBool(ctrl, jei::slotBinding(s).c_str(), &JEI::viewBool, arg(kBSlot, s)));
        count(cui::bindLongText(ctrl, jei::typeBinding(s).c_str(), &JEI::viewLongText, arg(kTType, s)));
        count(cui::bindBool(ctrl, jei::plusBinding(s).c_str(), &JEI::viewBool, arg(kBPlus, s)));
        count(cui::onButtonPressed(ctrl, jei::plusButton(s).c_str(), &JEI::viewButton, arg(kBtnPlus, s)));
        count(cui::onButtonPressed(ctrl, jei::plusMaxButton(s).c_str(), &JEI::viewButton, arg(kBtnPlusMax, s)));
    }
    for (int k = 0; k < jei::kListCols; ++k) {
        count(cui::bindBool(ctrl, jei::columnBinding(k).c_str(), &JEI::viewBool, arg(kBCol, k)));
    }
    for (int r = 0; r < jei::kListRows; ++r) {
        count(cui::bindBool(ctrl, jei::rowBinding(r).c_str(), &JEI::viewBool, arg(kBRow, r)));
    }
    count(cui::bindCollectionInt(ctrl, jei::kBindIcon, &JEI::cellIcon, 0));
    count(cui::bindBool(ctrl, jei::kBindGrid, &JEI::viewBool, arg(kBGrid, 0)));
    count(cui::bindBool(ctrl, jei::kBindOn, &JEI::viewBool, arg(kBOn, 0)));
    count(cui::onButtonPressed(ctrl, jei::kButtonMarks, &JEI::marksButton, 0));
    count(cui::onButtonPressed(ctrl, jei::kButtonBack, &JEI::viewButton, arg(kBtnBack, 0)));
    count(cui::onButtonPressed(ctrl, jei::kButtonClose, &JEI::viewButton, arg(kBtnClose, 0)));
    count(cui::onButtonPressed(ctrl, jei::kButtonPrev, &JEI::viewButton, arg(kBtnPrev, 0)));
    count(cui::onButtonPressed(ctrl, jei::kButtonNext, &JEI::viewButton, arg(kBtnNext, 0)));
    count(cui::onButtonPressed(ctrl, jei::kButtonNoop, &JEI::viewButton, arg(kBtnNoop, 0)));
    if (ok != tried) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) {
            notice::failOnce("JEI.bindings", std::format(L"JEI: only {} of {} screen bindings were added; the recipe view may not show", ok, tried),
                             "JEI: the recipe view could not be set up");
        }
    }
}

void JEI::onPlayerViewUpdate()
{
    if (!enabled()) {
        return;
    }
    const std::uint64_t now = GetTickCount64();
    if (now - m_screenReadAt < 250) {
        return;
    }
    m_screenReadAt = now;
    const float scale = HUDEditor::instance().guiScale();
    const HWND window = static_cast<HWND>(sysinfo::mainWindow());
    RECT client{};
    if (scale <= 0 || window == nullptr || GetClientRect(window, &client) == FALSE || client.right <= 0 || client.bottom <= 0) {
        return;
    }
    m_screenW.store(static_cast<float>(client.right) / scale, std::memory_order_relaxed);
    m_screenH.store(static_cast<float>(client.bottom) / scale, std::memory_order_relaxed);
}

void JEI::refreshFit()
{
    const jei::PanelFit fit = jei::fitPanel(m_screenW.load(std::memory_order_relaxed), m_screenH.load(std::memory_order_relaxed));
    if (fit == m_fit) {
        return;
    }
    const int first = m_listPage * m_fit.cells();
    m_fit = fit;
    m_listPage = first / fit.cells();
    if (m_listReady) {
        layoutList();
    }
    if (m_viewOpen) {
        if (m_marksMode) {
            layoutMarks();
        } else {
            layoutPage();
        }
    }
}

void JEI::onScreenTick()
{
    if (enabled() && !m_stopped.load(std::memory_order_acquire)) {
        refreshFit();
        tickList();
        if (!m_keysPrimed) {
            m_recipeKey.triggered();
            m_usageKey.triggered();
            m_bookmarkKey.triggered();
            resyncWatch(m_recipeWatch);
            resyncWatch(m_usageWatch);
            resyncWatch(m_bookmarkWatch);
            m_keysPrimed = true;
        }
        const bool recipe = pressedEdge(m_recipeWatch, m_recipeKey);
        const bool usage = pressedEdge(m_usageWatch, m_usageKey);
        const bool bookmark = pressedEdge(m_bookmarkWatch, m_bookmarkKey);
        if (!m_searchEditing && bookmark) {
            toggleBookmark();
        }
        if (!m_searchEditing && (recipe || usage)) {
            openFromHovered(usage && !recipe);
        }
        for (const std::string& command : m_pendingGive) {
            bool handled = false;
            if (!gamecommand::available() || !gamecommand::run(command, handled)) {
                notice::failOnce("JEI.give", L"JEI: the /give command could not be sent", "JEI: items could not be given");
                break;
            }
        }
    }
    m_pendingGive.clear();
    if (!m_viewOpen) {
        return;
    }
    if (!enabled()) {
        closeView();
        return;
    }
    const std::uint64_t now = GetTickCount64();
    if (now - m_lastCycleMs >= kCycleMs) {
        m_lastCycleMs = now;
        ++m_cycle;
        bool any = false;
        for (const auto& alts : m_cellAlts) {
            any = any || alts.size() > 1;
        }
        if (any) {
            assignCells();
        }
    }
}

bool JEI::pressedEdge(KeyWatch& watch, Hotkey& key)
{
    const bool mapped = key.triggered();
    const auto combo = key.combo();
    int vk = -1;
    for (int one : combo) {
        if (one != VK_SHIFT && one != VK_CONTROL && one != VK_MENU && one > 0 && one < 0x100) {
            vk = one;
            break;
        }
    }
    if (vk < 0) {
        watch = KeyWatch{};
        return mapped;
    }
    GameButtons& buttons = GameButtons::instance();
    if (vk != watch.vk) {
        watch.vk = vk;
        watch.slot = buttons.watchKey(vk);
        watch.seen = watch.slot >= 0 ? buttons.keyPressSeq(watch.slot) : 0;
        return mapped;
    }
    if (watch.slot < 0) {
        return mapped;
    }
    const std::uint64_t seq = buttons.keyPressSeq(watch.slot);
    if (seq == watch.seen) {
        return mapped;
    }
    watch.seen = seq;
    return mapped || std::ranges::all_of(combo, [&](int part) {
        return part == vk || buttons.comboKeyHeld(part);
    });
}

void JEI::resyncWatch(KeyWatch& watch)
{
    if (watch.slot >= 0) {
        watch.seen = GameButtons::instance().keyPressSeq(watch.slot);
    }
}

void JEI::onScreenLost()
{
    m_keysPrimed = false;
    m_viewOpen = false;
    m_marksMode = false;
    m_searchEditing = false;
    m_searchControl.store(0, std::memory_order_release);
    m_searchState = {};
    m_searchText.clear();
    m_searchDirty = false;
    m_searchChangedAt = 0;
    m_listReady = false;
    m_listItems.clear();
    m_listPage = 0;
    m_listPageText.clear();
    m_pendingGive.clear();
    m_depth = 0;
    m_craftingModel = nullptr;
    m_recipes.clear();
    m_recipesLoaded = false;
    m_creative.clear();
    m_creativeLoaded = false;
    m_altCache.clear();
    for (auto& alts : m_cellAlts) {
        alts.clear();
    }
    releaseStacks();
}

int JEI::cellIcon(void*, const std::string& coll, int index, std::uintptr_t)
{
    const JEI& self = instance();
    if (coll != jei::kCollection || index < 0 || index >= jei::kCells || !self.m_viewOpen || !self.m_stacksMade
        || !self.m_cellLive[static_cast<std::size_t>(index)]) {
        return 0;
    }
    const void* const stack = self.m_stacks[static_cast<std::size_t>(index)].bytes;
    return cui::idAuxOfItem(jei::itemOf(stack), jei::auxOf(stack));
}

void JEI::marksButton(std::uintptr_t)
{
    JEI& self = instance();
    if (!self.enabled() || GameData::instance().player() == nullptr) {
        return;
    }
    if (self.m_viewOpen && self.m_marksMode) {
        self.closeView();
        return;
    }
    self.openMarks();
}

bool JEI::viewBool(std::uintptr_t a)
{
    const JEI& self = instance();
    switch (argKind(a)) {
    case kBView:
        return self.m_viewOpen;
    case kBGrid:
        return !self.m_viewOpen || self.m_marksMode;
    case kBOn:
        return self.enabled() && !self.m_stopped.load(std::memory_order_acquire) && GameData::instance().player() != nullptr;
    case kBPrev:
    case kBNext:
        if (self.m_marksMode) {
            const std::lock_guard<std::mutex> lock(self.m_marksLock);
            return self.m_viewOpen && self.m_bookmarks.size() > static_cast<std::size_t>(self.m_fit.cells());
        }
        return self.m_viewOpen && self.m_matches.size() > static_cast<std::size_t>(self.m_fit.recipes());
    case kBCol:
        return argIndex(a) < self.m_fit.cols;
    case kBRow:
        return argIndex(a) < self.m_fit.rows;
    case kBBack:
        return self.m_viewOpen;
    case kBSlot:
        return self.m_viewOpen && !self.m_marksMode && argIndex(a) < jei::kRecipesPerPage && self.m_slotOn[static_cast<std::size_t>(argIndex(a))];
    case kBPlus:
        return self.m_viewOpen && argIndex(a) < jei::kRecipesPerPage && self.m_slotOn[static_cast<std::size_t>(argIndex(a))]
               && self.m_plusOn[static_cast<std::size_t>(argIndex(a))];
    default:
        return false;
    }
}

void JEI::viewText(std::uintptr_t a, char* out, std::size_t cap)
{
    const JEI& self = instance();
    if (argKind(a) == kTPage) {
        copyText(out, cap, self.m_page);
    } else {
        copyText(out, cap, std::string());
    }
}

void JEI::viewLongText(std::uintptr_t a, std::string& out)
{
    const JEI& self = instance();
    switch (argKind(a)) {
    case kTTitle:
        out = self.m_title.key.empty() ? std::string{} : self.m_title.resolve();
        break;
    case kTType:
        out = argIndex(a) < jei::kRecipesPerPage ? jei::tagLabel(self.m_recipeTags[static_cast<std::size_t>(argIndex(a))], &modtext::display) : std::string();
        break;
    default:
        out.clear();
        break;
    }
}

void JEI::viewButton(std::uintptr_t a)
{
    JEI& self = instance();
    if (!self.m_viewOpen) {
        return;
    }
    switch (argKind(a)) {
    case kBtnBack:
        self.goBack();
        break;
    case kBtnClose:
        self.closeView();
        break;
    case kBtnPrev:
        self.turnPage(-1);
        break;
    case kBtnNext:
        self.turnPage(1);
        break;
    case kBtnPlus:
        self.placeRecipe(argIndex(a), false);
        break;
    case kBtnPlusMax:
        self.placeRecipe(argIndex(a), true);
        break;
    default:
        break;
    }
}

}
