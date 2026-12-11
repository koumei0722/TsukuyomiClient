#include <atomic>
#include "modules/ItemScroller.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "core/Paths.h"
#include "core/Strings.h"
#include "game/GameData.h"
#include "game/CraftAmount.h"
#include "game/PlaceAmount.h"

#include <Windows.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>

namespace tsukuyomi {

namespace {
namespace cui = containerui;
constexpr char kGrid[] = "crafting_input_items";
constexpr char kOutput[] = "crafting_output_items";
}

bool ItemScroller::isCraftingScreen() const
{
    return cui::collectionSize(kGrid) > 0 && cui::collectionSize(kOutput) > 0;
}

bool ItemScroller::isOutputSlot(const Slot& s) const
{
    return s.coll == kOutput;
}

std::vector<ItemScroller::Slot> ItemScroller::gridSlots() const
{
    std::vector<Slot> out;
    const int n = cui::collectionSize(kGrid);
    for (int i = 0; i < n; ++i) {
        out.push_back(Slot{kGrid, i});
    }
    return out;
}

ItemScroller::Slot ItemScroller::outputSlot() const
{
    return Slot{kOutput, 0};
}

ItemScroller::Ingredient ItemScroller::ingredientOf(const void* stack) const
{
    Ingredient ing;
    if (!cui::isEmpty(stack)) {
        ing.name = cui::itemName(stack);
        ing.aux = cui::auxOf(stack);
        ing.tagKnown = cui::tagHashOf(stack, ing.tag);
        if (!ing.tagKnown) {
            {
                static std::atomic_bool told{false};
                if (!told.exchange(true)) {
                    notice::failOnce("ItemScroller.tagHash", L"ItemScroller: recipe NBT is unavailable; storing or matching this recipe stopped.", "ItemScroller: recipe NBT is unavailable; storing or matching this recipe stopped.");
                }
            }
        }
    }
    return ing;
}

bool ItemScroller::matchesIngredient(const void* stack, const Ingredient& ing) const
{
    if (ing.empty() || cui::isEmpty(stack)) {
        return false;
    }
    if (cui::itemName(stack) != ing.name || cui::auxOf(stack) != ing.aux) {
        return false;
    }
    if (!ing.tagKnown) {
        return true;
    }
    std::uint64_t tag = 0;
    if (!cui::tagHashOf(stack, tag)) {
        {
            static std::atomic_bool told{false};
            if (!told.exchange(true)) {
                notice::failOnce("ItemScroller.tagHash", L"ItemScroller: recipe NBT is unavailable; storing or matching this recipe stopped.", "ItemScroller: recipe NBT is unavailable; storing or matching this recipe stopped.");
            }
        }
        return false;
    }
    return tag == ing.tag;
}

bool ItemScroller::wantedCells(const Recipe& recipe, int gridSize, std::vector<Ingredient>& want)
{
    return itemscrollerlogic::wantedCells(recipe, gridSize, want);
}

bool ItemScroller::gridMatchesRecipe(const Recipe& recipe) const
{
    const std::vector<Slot> grid = gridSlots();
    std::vector<Ingredient> want;
    if (recipe.empty() || !wantedCells(recipe, static_cast<int>(grid.size()), want)) {
        return false;
    }
    for (size_t i = 0; i < grid.size(); ++i) {
        const void* st = stackOf(grid[i]);
        if (want[i].empty() ? !cui::isEmpty(st) : !matchesIngredient(st, want[i])) {
            return false;
        }
    }
    return true;
}

void ItemScroller::storeRecipeFromGrid(bool clearIfEmpty)
{
    const void* out = stackOf(outputSlot());
    selectedRecipe();
    if (cui::isEmpty(out)) {
        if (clearIfEmpty) {
            {
                const std::lock_guard lock(m_recipesMutex);
                m_recipes[static_cast<size_t>(m_selectedRecipe)] = Recipe{};
                m_recipesDirty = true;
            }
            log().info(L"ItemScroller: cleared recipe {}", m_selectedRecipe + 1);
        }
        return;
    }
    const std::vector<Slot> grid = gridSlots();
    Recipe rec;
    rec.gridSize = static_cast<int>(grid.size());
    for (size_t i = 0; i < grid.size() && i < rec.items.size(); ++i) {
        rec.items[i] = ingredientOf(stackOf(grid[i]));
    }
    rec.result = ingredientOf(out);
    if (!rec.result.tagKnown || std::any_of(rec.items.begin(), rec.items.end(), [](const Ingredient& i) { return !i.empty() && !i.tagKnown; })) return;
    rec.resultCount = cui::countOf(out);
    {
        const std::lock_guard lock(m_recipesMutex);
        m_recipes[static_cast<size_t>(m_selectedRecipe)] = rec;
        m_recipesDirty = true;
    }
    log().info(L"ItemScroller: stored recipe {} = {} x{} (nbt {:016x})", m_selectedRecipe + 1,
               toUtf16(rec.result.name), rec.resultCount, rec.result.tag);
    enqueueClearGrid();
}

ItemScroller::Step ItemScroller::clearGridStep()
{
    const std::vector<Slot> grid = gridSlots();
    bool ok = true;
    for (size_t i = 0; i < grid.size(); ++i) {
        const void* st = stackOf(grid[i]);
        if (cui::isEmpty(st)) {
            continue;
        }

        if (!cursorEmpty()) {
            return Step::Fail;
        }
        if (!budgetLeft()) {
            return Step::Yield;
        }
        (void)shiftClickWithCheck(grid[i]);
        if (!isEmptySlot(grid[i])) {
            ok = false;
        }
    }
    return ok ? Step::Done : Step::Fail;
}

ItemScroller::Step ItemScroller::fillGridStep(const Recipe& recipe, bool fillStacks)
{
    if (!craftHooksReady()) return Step::Done;
    if (recipe.empty() || !cursorEmpty()) {
        return Step::Fail;
    }
    const std::vector<Slot> grid = gridSlots();
    const int gridSize = static_cast<int>(grid.size());
    std::vector<Ingredient> want;
    if (!wantedCells(recipe, gridSize, want)) {
        return Step::Fail;
    }
    for (int i = 0; i < gridSize; ++i) {
        const Slot& cell = grid[static_cast<size_t>(i)];
        const void* st = stackOf(cell);
        if (!cui::isEmpty(st) && !matchesIngredient(st, want[static_cast<size_t>(i)])) {
            if (!budgetLeft()) {
                return Step::Yield;
            }
            (void)shiftClickWithCheck(cell);
            if (!isEmptySlot(cell)) {
                return Step::Fail;
            }
        }
    }
    bool placedAny = false;
    std::vector<bool> done(static_cast<size_t>(gridSize), false);
    for (int i = 0; i < gridSize; ++i) {
        const Ingredient& ing = want[static_cast<size_t>(i)];
        if (ing.empty() || done[static_cast<size_t>(i)]) {
            continue;
        }
        std::vector<Slot> cells;
        for (int k = i; k < gridSize; ++k) {
            const Ingredient& other = want[static_cast<size_t>(k)];
            if (!other.empty() && other.same(ing)) {
                cells.push_back(grid[static_cast<size_t>(k)]);
                done[static_cast<size_t>(k)] = true;
            }
        }
        std::vector<Slot> sources;
        int total = 0;
        int maxStack = 0;
        for (const Slot& s : slotsOf(Group::Player)) {
            const void* st = stackOf(s);
            if (matchesIngredient(st, ing) && movableIn(s) > 0) {
                sources.push_back(s);
                total += movableIn(s);
                maxStack = std::max(maxStack, cui::maxStackOf(st));
            }
        }
        for (const Slot& c : cells) {
            const void* st = stackOf(c);
            if (matchesIngredient(st, ing)) {
                total += cui::countOf(st);
                maxStack = std::max(maxStack, cui::maxStackOf(st));
            }
        }
        std::stable_sort(sources.begin(), sources.end(), [this](const Slot& a, const Slot& b) {
            return countIn(a) > countIn(b);
        });
        if (maxStack <= 0 || cells.empty()) {
            continue;
        }
        const int target = fillStacks ? std::min(maxStack, total / static_cast<int>(cells.size())) : 1;
        if (target <= 0) {
            continue;
        }
        size_t src = 0;
        Slot holding;
        for (const Slot& cell : cells) {
            int need = target - countIn(cell);
            while (need > 0) {
                if (cursorEmpty()) {
                    if (placedAny && !budgetLeft()) {
                        return Step::Yield;
                    }
                    while (src < sources.size() && movableIn(sources[src]) <= 0) {
                        ++src;
                    }
                    if (src >= sources.size()) {
                        break;
                    }
                    holding = sources[src];
                    leftClick(holding);
                    if (m_leaveOne) {
                        rightClick(holding);
                    }
                    if (cursorEmpty()) {
                        return Step::Fail;
                    }
                }
                const int held = cui::countOf(cursor());
                const int before = countIn(cell);
                if (held <= need) {
                    leftClick(cell);
                } else {
                    placeFromCursor(cell, need);
                }
                const int placed = countIn(cell) - before;
                if (placed <= 0) {
                    if (!cursorEmpty() && holding.valid()) {
                        leftClick(holding);
                    }
                    return Step::Fail;
                }
                placedAny = true;
                need -= placed;
                if (!budgetLeft() && !cursorEmpty()) {
                    leftClick(holding);
                    return cursorEmpty() ? Step::Yield : Step::Fail;
                }
            }
        }
        if (!cursorEmpty() && holding.valid()) {
            leftClick(holding);
        }
    }
    return Step::Done;
}

void ItemScroller::enqueueClearGrid()
{
    pushJob([this]() { return clearGridStep() != Step::Yield; });
}

void ItemScroller::enqueueFillGrid(bool fillStacks)
{
    const Recipe recipe = selectedRecipe();
    if (recipe.empty()) {
        return;
    }
    pushJob([this, recipe, fillStacks]() { return fillGridStep(recipe, fillStacks) != Step::Yield; });
}

void ItemScroller::enqueueCraftAsManyAsPossible()
{
    m_craftPendingTimedOut = false;
    m_craftPendingSince = {};
    if (!craftHooksReady()) return;
    const Recipe recipe = selectedRecipe();
    if (recipe.empty()) {
        return;
    }
    pushJob([this, recipe]() {
        const Slot out = outputSlot();
        auto gridTotal = [this]() {
            int n = 0;
            for (const Slot& s : gridSlots()) {
                n += countIn(s);
            }
            return n;
        };
        for (int guard = 0; guard < 256; ++guard) {
            if (!budgetLeft()) {
                return false;
            }
            if (!craftPendingSettled()) {
                return m_craftPendingTimedOut;
            }
            if (!cursorEmpty()) {
                return true;
            }
            if (!matchesIngredient(stackOf(out), recipe.result) || !gridMatchesRecipe(recipe)) {
                const Step s = fillGridStep(recipe, true);
                if (s == Step::Yield) {
                    return false;
                }
                if (s == Step::Fail || !matchesIngredient(stackOf(out), recipe.result)
                    || !gridMatchesRecipe(recipe)) {
                    return true;
                }
                continue;
            }
            const int before = gridTotal();
            shiftClick(out);
            if (matchesIngredient(stackOf(out), recipe.result) && gridTotal() == before) {
                return true;
            }
        }
        return false;
    });
}

void ItemScroller::craftEverything()
{
    const Recipe recipe = selectedRecipe();
    if (recipe.empty()) {
        return;
    }
    auto failed = std::make_shared<bool>(false);
    pushJob([this, failed]() {
        const Step s = clearGridStep();
        if (s == Step::Yield) {
            return false;
        }
        *failed = (s == Step::Fail);
        return true;
    });
    pushJob([this, failed]() {
        if (*failed) {
            return true;
        }
        enqueueCraftAsManyAsPossible();
        return true;
    });
}

ItemScroller::Step ItemScroller::throwCraftResultsStep(const Recipe& recipe)
{
    if (recipe.empty()) {
        return Step::Done;
    }
    for (const Slot& s : slotsOf(Group::Player)) {
        if (matchesIngredient(stackOf(s), recipe.result)) {
            if (m_leaveOne && countIn(s) <= 1) {
                continue;
            }
            if (!budgetLeft()) {
                return Step::Yield;
            }
            if (m_leaveOne) {
                dropLeaveOne(s);
            } else {
                dropStack(s);
            }
        }
    }
    return Step::Done;
}

void ItemScroller::enqueueThrowCraftResults()
{
    const Recipe recipe = selectedRecipe();
    if (recipe.empty()) {
        return;
    }
    pushListJob([this]() { return slotsOf(Group::Player); },
                [this, recipe](const Slot& s) {
                    if (matchesIngredient(stackOf(s), recipe.result)) {
                        dropStack(s);
                    }
                    return true;
                });
}

void ItemScroller::enqueueMoveCraftResults()
{
    const Recipe recipe = selectedRecipe();
    if (recipe.empty()) {
        return;
    }
    pushListJob([this]() { return slotsOf(Group::Player); },
                [this, recipe](const Slot& s) {
                    if (!cursorEmpty()) {
                        return false;
                    }
                    if (matchesIngredient(stackOf(s), recipe.result)) {
                        shiftClick(s);
                    }
                    return true;
                });
}

ItemScroller::Step ItemScroller::throwNonRecipeItemsStep(const Recipe& recipe)
{
    const std::vector<Slot> grid = gridSlots();
    const int gridSize = static_cast<int>(grid.size());
    std::vector<Ingredient> wanted;
    if (!wantedCells(recipe, gridSize, wanted)) return Step::Fail;
    for (int i = 0; i < gridSize; ++i) {
        const void* st = stackOf(grid[static_cast<size_t>(i)]);
        if (cui::isEmpty(st)) continue;
        const Ingredient bad = ingredientOf(st);
        if (bad.empty() || !bad.tagKnown) return Step::Fail;
        const auto& expected = wanted[static_cast<size_t>(i)];
        if (bad.name != expected.name || bad.aux != expected.aux || (expected.tagKnown && bad.tag != expected.tag)) {
            for (Group g : {Group::Grid, Group::Player}) {
                for (const Slot& s : slotsOf(g)) {
                    const auto candidate = ingredientOf(stackOf(s));
                    if (!candidate.empty() && !candidate.tagKnown) return Step::Fail;
                    if (candidate.same(bad)) {
                        const bool keep = m_leaveOne && g == Group::Player;
                        if (keep && countIn(s) <= 1) {
                            continue;
                        }
                        if (!budgetLeft()) {
                            return Step::Yield;
                        }
                        if (keep) {
                            dropLeaveOne(s);
                        } else {
                            dropStack(s);
                        }
                    }
                }
            }
        }
    }
    return Step::Done;
}

void ItemScroller::rightClickCraftOneStack(const Slot& output)
{
    if (!craftHooksReady()) return;
    const void* out = stackOf(output);
    if (cui::isEmpty(out)) {
        return;
    }
    const Ingredient want = ingredientOf(out);
    if (!cursorEmpty() && !matchesIngredient(cursor(), want)) {
        return;
    }
    auto sizeLast = std::make_shared<int>(cui::countOf(cursor()));
    auto left = std::make_shared<int>(64);
    pushJob([this, output, want, sizeLast, left]() {
        while (*left > 0) {
            if (!budgetLeft()) {
                return false;
            }
            if (!matchesIngredient(stackOf(output), want)
                || (!cursorEmpty() && !matchesIngredient(cursor(), want))) {
                return true;
            }
            --*left;
            leftClickOutput(output);
            const int size = cui::countOf(cursor());
            if (size <= *sizeLast || size >= cui::maxStackOf(cursor())) {
                return true;
            }
            *sizeLast = size;
        }
        return true;
    });
}

void ItemScroller::moveOneSetFromOutput(const Slot& output)
{
    if (!cursorEmpty() || isEmptySlot(output)) {
        return;
    }
    leftClick(output);
    if (cursorEmpty()) {
        return;
    }
    const std::vector<Slot> player = slotsOf(Group::Player);
    for (const Slot& t : player) {
        if (cursorEmpty()) {
            break;
        }
        const void* st = stackOf(t);
        if (!cui::isEmpty(st) && cui::sameItem(st, cursor()) && cui::countOf(st) < cui::maxStackOf(st)) {
            leftClick(t);
        }
    }
    for (const Slot& t : player) {
        if (cursorEmpty()) {
            break;
        }
        if (isEmptySlot(t)) {
            leftClick(t);
        }
    }
}

bool ItemScroller::tryMoveItemsCrafting(const Slot& slot, bool toOther, bool moveStacks,
                                         bool moveEverything)
{
    const Recipe recipe = selectedRecipe();
    if (toOther) {
        if (!isEmptySlot(slot)) {
            if (matchesIngredient(stackOf(slot), recipe.result)) {
                if (moveEverything) {
                    enqueueCraftAsManyAsPossible();
                } else if (moveStacks) {
                    pushJob([this, slot]() {
                        shiftClick(slot);
                        return true;
                    });
                } else {
                    pushJob([this, slot]() {
                        moveOneSetFromOutput(slot);
                        return true;
                    });
                }
            }
        } else {
            enqueueClearGrid();
        }
    } else if (!recipe.empty()) {
        enqueueFillGrid(moveStacks);
    }
    return false;
}

bool ItemScroller::pendingStacks() const
{
    if (cui::netTagOf(cursor()) > 0) {
        return true;
    }
    for (Group g : {Group::Player, Group::Grid}) {
        for (const Slot& s : slotsOf(g)) {
            if (cui::netTagOf(stackOf(s)) > 0) {
                return true;
            }
        }
    }
    return false;
}

bool ItemScroller::gridOrCursorPending() const
{
    if (cui::netTagOf(cursor()) > 0) {
        return true;
    }
    for (const Slot& s : slotsOf(Group::Grid)) {
        if (cui::netTagOf(stackOf(s)) > 0) {
            return true;
        }
    }
    return false;
}

bool ItemScroller::craftPendingSettled()
{
    if (m_craftPendingTimedOut) return false;
    if (!pendingStacks()) {
        m_craftPendingSince = {};
        return true;
    }
    if (m_craftPendingSince.ms == 0) {
        m_craftPendingSince = GameData::instance().replyMark();
    }
    if (!GameData::instance().replyOverdue(m_craftPendingSince, 5000)) {
        return false;
    }
    do {
        static std::atomic_bool nbFixedTold{false};
        if (!nbFixedTold.exchange(true)) {
            notice::failOnce("ItemScroller.craftPending", L"ItemScroller: crafting stopped because pending stacks were not confirmed within five seconds.", "ItemScroller: crafting stopped because pending stacks were not confirmed within five seconds.");
        }
    } while (false);
    m_craftPendingTimedOut = true;
    m_massCraftHold = false;
    m_mcActiveWas = false;
    endMassCraftSession();
    return false;
}

void ItemScroller::putBackCursor(const Recipe& recipe)
{
    if (cursorEmpty()) {
        return;
    }
    const bool ingredient = std::any_of(recipe.items.begin(), recipe.items.end(),
                                        [&](const Ingredient& i) { return matchesIngredient(cursor(), i); });
    if (ingredient) {
        for (const Slot& s : slotsOf(Group::Player)) {
            if (cursorEmpty()) {
                return;
            }
            const void* st = stackOf(s);
            if (!cui::isEmpty(st) && !(cui::sameItem(st, cursor()) && cui::countOf(st) < cui::maxStackOf(st))) {
                continue;
            }
            if (!budgetLeft()) {
                return;
            }
            leftClick(s);
        }
        if (cursorEmpty() || !budgetLeft()) {
            return;
        }
    }
    dropCursorAll();
}

ItemScroller::Step ItemScroller::dropCraftFromOutput(const Recipe& recipe)
{
    const Slot out = outputSlot();
    if (!itemscrollerlogic::canTakeCraftOutput(m_clicksThisTick, kSafeClicksPerTick)) {
        return Step::Yield;
    }
    int taken = 0;
    while (itemscrollerlogic::canTakeCraftOutput(m_clicksThisTick, kSafeClicksPerTick)
           && matchesIngredient(stackOf(out), recipe.result)) {
        const int perSet = cui::countOf(stackOf(out));
        const void* held = cursor();
        const int before = cui::countOf(held);
        if (before > 0 && before + perSet > cui::maxStackOf(held)) {
            break;
        }
        leftClickOutput(out);
        if (cui::countOf(cursor()) <= before) {
            break;
        }
        ++taken;
    }
    if (!cursorEmpty()) {
        const void* held = cursor();
        const bool more = matchesIngredient(stackOf(out), recipe.result)
                          && cui::countOf(held) + cui::countOf(stackOf(out)) <= cui::maxStackOf(held);
        if (!more || m_clicksThisTick + 1 < kSafeClicksPerTick) {
            dropCursorAll();
        }
    }
    return taken > 0 ? Step::Done : Step::Fail;
}

int ItemScroller::craftItemsForEmptyHand(const Slot& output) const
{
    const void* out = stackOf(output);
    if (!craftamount::available() || !cursorEmpty() || cui::isEmpty(out)) {
        return 0;
    }
    const int perSet = cui::countOf(out);
    if (perSet <= 0) {
        return 0;
    }
    int sets = cui::maxStackOf(out) / perSet;
    bool anyIngredient = false;
    for (const Slot& s : gridSlots()) {
        const int n = countIn(s);
        if (n > 0) {
            sets = std::min(sets, n);
            anyIngredient = true;
        }
    }
    return (anyIngredient && sets >= 2) ? sets * perSet : 0;
}

bool ItemScroller::craftHooksReady() const
{
    if (!craftamount::available()) { notice::failOnce("ItemScroller.craftAmount", L"ItemScroller: mass crafting is unavailable because CraftFromOutput is missing.", "ItemScroller: mass crafting is unavailable because CraftFromOutput is missing."); return false; }
    if (!placeamount::available()) { notice::failOnce("ItemScroller.placeAmount", L"ItemScroller: crafting-grid filling is unavailable because ContainerTransfer is missing.", "ItemScroller: crafting-grid filling is unavailable because ContainerTransfer is missing."); return false; }
    return true;
}

bool ItemScroller::leftClickOutput(const Slot& output)
{
    if (!craftHooksReady()) return false;
    const int items = craftItemsForEmptyHand(output);
    if (items > 0) {
        craftamount::setNext(items);
    }
    const bool ok = leftClick(output);
    craftamount::clear();
    return ok;
}

bool ItemScroller::placeFromCursor(const Slot& slot, int items)
{
    if (items >= 2 && !craftHooksReady()) return false;
    placeamount::setNext(items >= 2 ? items : 0);
    const bool ok = rightClick(slot);
    placeamount::clear();
    return ok && !placeamount::failed();
}

void ItemScroller::endMassCraftSession()
{
    m_harvestReady = false;
    m_fillUnfinished = false;

}

void ItemScroller::massCraftTick()
{
    const bool active = (comboHeld(m_keys[kMassCraft].keys, true) || m_massCraftHold)
                        && !selectedRecipe().empty();
    if (!active) {
        m_craftPendingTimedOut = false;
        m_craftPendingSince = {};
        if (m_mcActiveWas) {
            m_mcActiveWas = false;
            if (matchesIngredient(cursor(), selectedRecipe().result) && budgetLeft()) {
                dropCursorAll();
            }
            endMassCraftSession();
        }
        return;
    }
    if (m_craftPendingTimedOut) return;
    if (!recipeFitsGrid(selectedRecipe(), static_cast<int>(gridSlots().size()))) {
        m_mcActiveWas = false;
        endMassCraftSession();
        return;
    }
    if (!m_mcActiveWas) {
        m_mcActiveWas = true;
    }
    if (!craftHooksReady()) { endMassCraftSession(); return; }

    massCraftStep(selectedRecipe());
}

ItemScroller::MassCraftProgress ItemScroller::massCraftStep(const Recipe& recipe)
{
    const Slot out = outputSlot();
    for (int i = 0; i < 36 && budgetLeft(); ++i) {
        if (m_harvestReady && matchesIngredient(stackOf(out), recipe.result) && gridMatchesRecipe(recipe)) {
            const Step s = dropCraftFromOutput(recipe);
            if (s == Step::Yield) {
                break;
            }
            if (s == Step::Fail) {
                m_harvestReady = false;
                break;
            }
            continue;
        }
        m_harvestReady = false;
        if (!m_fillUnfinished) {
            if (!craftPendingSettled()) {
                break;
            }
            putBackCursor(recipe);
            if (!cursorEmpty()) {
                break;
            }
            if (throwCraftResultsStep(recipe) == Step::Yield || throwNonRecipeItemsStep(recipe) != Step::Done) {
                break;
            }
        }
        const Step fill = fillGridStep(recipe, true);
        m_fillUnfinished = fill == Step::Yield;
        if (fill == Step::Yield) {
            break;
        }
        if (!matchesIngredient(stackOf(out), recipe.result) || !gridMatchesRecipe(recipe)) {
            if (fill == Step::Done && !pendingStacks()) {
                return MassCraftProgress::Exhausted;
            }
            break;
        }
        if (gridOrCursorPending()) {
            break;
        }
        m_harvestReady = true;
    }
    return MassCraftProgress::Busy;
}

struct ItemScroller::BotCraftSwap {
    ItemScroller& self;
    BotCraft& state;
    int clicks;
    bool harvestReady, fillUnfinished, timedOut, mcActiveWas, hold, leaveOne;
    replywait::Mark pendingSince;
    Slot cursorSource;
    BotCraftSwap(ItemScroller& s, BotCraft& b)
        : self(s), state(b), clicks(s.m_clicksThisTick), harvestReady(s.m_harvestReady), fillUnfinished(s.m_fillUnfinished), timedOut(s.m_craftPendingTimedOut),
          mcActiveWas(s.m_mcActiveWas), hold(s.m_massCraftHold.load()), leaveOne(s.m_leaveOne), pendingSince(s.m_craftPendingSince),
          cursorSource(s.m_cursorSource)
    {
        self.m_clicksThisTick = 0;
        self.m_leaveOne = state.leaveOne;
        self.m_harvestReady = state.harvestReady;
        self.m_fillUnfinished = state.fillUnfinished;
        self.m_craftPendingTimedOut = state.timedOut;
        self.m_craftPendingSince = state.pendingSince;
        self.m_cursorSource = Slot{};
    }
    ~BotCraftSwap()
    {
        state.harvestReady = self.m_harvestReady;
        state.fillUnfinished = self.m_fillUnfinished;
        state.timedOut = self.m_craftPendingTimedOut;
        state.pendingSince = self.m_craftPendingSince;
        self.m_clicksThisTick = clicks;
        self.m_harvestReady = harvestReady;
        self.m_fillUnfinished = fillUnfinished;
        self.m_craftPendingTimedOut = timedOut;
        self.m_craftPendingSince = pendingSince;
        self.m_mcActiveWas = mcActiveWas;
        self.m_massCraftHold.store(hold);
        self.m_cursorSource = cursorSource;
        self.m_leaveOne = leaveOne;
    }
    BotCraftSwap(const BotCraftSwap&) = delete;
    BotCraftSwap& operator=(const BotCraftSwap&) = delete;
};

itemscrollerlogic::Recipe ItemScroller::recipeByNumber(int number)
{
    if (number < 1 || number > kRecipeCount) {
        return {};
    }
    if (!m_recipesLoaded) {
        loadRecipes();
    }
    const std::lock_guard lock(m_recipesMutex);
    return m_recipes[static_cast<size_t>(number - 1)];
}

bool ItemScroller::recipeFitsGrid(const Recipe& recipe, int gridSize)
{
    std::vector<Ingredient> want;
    return !recipe.empty() && wantedCells(recipe, gridSize, want);
}

int ItemScroller::craftingGridSize() const
{
    return isCraftingScreen() ? cui::collectionSize(kGrid) : 0;
}

ItemScroller::BotCraftStatus ItemScroller::botCraftStep(const Recipe& recipe, BotCraft& state)
{
    if (recipe.empty() || state.timedOut || !cui::hasScreen() || !craftHooksReady()) {
        return BotCraftStatus::Failed;
    }
    BotCraftSwap swap(*this, state);
    const MassCraftProgress progress = massCraftStep(recipe);
    if (m_craftPendingTimedOut) {
        return BotCraftStatus::Failed;
    }
    switch (progress) {
    case MassCraftProgress::Exhausted: return BotCraftStatus::Exhausted;
    default: return BotCraftStatus::Working;
    }
}

bool ItemScroller::botCraftPutBack(const Recipe& recipe, BotCraft& state)
{
    if (!cui::hasScreen()) {
        return false;
    }
    BotCraftSwap swap(*this, state);
    putBackCursor(recipe);
    if (!cursorEmpty()) {
        return false;
    }
    return clearGridStep() != Step::Yield;
}

int ItemScroller::movableIn(const Slot& s) const
{
    const int n = countIn(s);
    return m_leaveOne && groupOf(s.coll) == Group::Player ? std::max(n - 1, 0) : n;
}

int ItemScroller::botMoveAllButOne(const std::string& coll, int index)
{
    if (!cui::hasScreen()) {
        return 0;
    }
    const int before = m_clicksThisTick;
    (void)tryMoveAllButOneItemToOtherInventory(Slot{coll, index});
    const int used = m_clicksThisTick - before;
    m_clicksThisTick = before;
    return used;
}

void ItemScroller::changeRecipeSelection(int index)
{
    index = std::clamp(index, 0, kRecipeCount - 1);
    const std::lock_guard lock(m_recipesMutex);
    if (index != m_selectedRecipe) {
        m_selectedRecipe = index;
        m_recipesDirty = true;
    }
}

void ItemScroller::onRecipeViewKeys()
{
    if (!m_recipesLoaded) {
        loadRecipes();
    }
    auto edge = [this](int slot, int vk) {
        const std::uint64_t seq = keySeq(vk);
        const bool e = seq != m_viewKeysSeq[static_cast<size_t>(slot)];
        m_viewKeysSeq[static_cast<size_t>(slot)] = seq;
        return e;
    };
    for (int k = 0; k < 9; ++k) {
        if (edge(k, VK_NUMPAD1 + k)) {
            changeRecipeSelection(k);
        }
    }
    const bool shift = keyHeld(VK_SHIFT);
    const int jump = shift ? kRecipesPerPage : kRecipesPerPage / 2;
    if (edge(9, VK_UP)) {
        changeRecipeSelection(m_selectedRecipe - 1);
    }
    if (edge(10, VK_DOWN)) {
        changeRecipeSelection(m_selectedRecipe + 1);
    }
    if (edge(11, VK_LEFT) && m_selectedRecipe >= jump) {
        changeRecipeSelection(m_selectedRecipe - jump);
    }
    if (edge(12, VK_RIGHT) && m_selectedRecipe < kRecipeCount - jump) {
        changeRecipeSelection(m_selectedRecipe + jump);
    }
    const std::vector<int>& store = m_keys[kStoreRecipe].keys;
    const bool storeDown = comboHeld(store, false);
    if (storeDown && !m_middleWas) {
        std::string coll;
        int index = -1;
        if (containerui::hovered(coll, index) && coll == kOutput) {
            storeRecipeFromGrid(true);
        }
    }
    m_middleWas = storeDown;
}

std::wstring ItemScroller::recipeFilePath() const
{
    const std::filesystem::path dir = paths::dataDir() / L"ItemScroller";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (dir / L"recipes.json").wstring();
}

void ItemScroller::loadRecipes()
{
    const std::lock_guard saveLock(m_recipeSaveMutex);
    itemscrollerlogic::Recipes recipes;
    int selected;
    {
        const std::lock_guard lock(m_recipesMutex);
        m_recipesLoaded = true;
        recipes = m_recipes;
        selected = m_selectedRecipe;
    }
    std::ifstream in{std::filesystem::path(recipeFilePath())};
    if (!in) {
        std::error_code ec;
        if (std::filesystem::exists(std::filesystem::path(recipeFilePath()), ec) || ec) {
            m_recipesUnreadable = true;
            do {
                static std::atomic_bool nbFixedTold{false};
                if (!nbFixedTold.exchange(true)) {
                    notice::failOnce("ItemScroller.recipesRead", L"ItemScroller: recipes are unreadable; the file will not be overwritten.", "ItemScroller: recipes are unreadable; the file will not be overwritten.");
                }
            } while (false);
        }
        return;
    }
    tsukuyomi::Json root;
    try {
        in >> root;
    } catch (const tsukuyomi::Json::exception&) {
        m_recipesUnreadable = true;
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("ItemScrollerCraft.failure990", L"ItemScroller: the recipe file could not be read", "ItemScroller: the recipe file could not be read");
            }
        } while (false);
        return;
    }
    bool rowsReadable = true;
    if (const auto rows = root.find("recipes"); rows != root.end() && rows->is_array()) {
        rowsReadable = std::all_of(rows->begin(), rows->end(), [](const auto& row) { return row.is_object(); });
    }
    if (!rowsReadable || !itemscrollerlogic::readRecipes(root, recipes, selected)) {
        m_recipesUnreadable = true;
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("ItemScrollerCraft.failure994", L"ItemScroller: the recipe file has invalid field types", "ItemScroller: the recipe file has invalid field types");
            }
        } while (false);
        return;
    }
    const std::lock_guard lock(m_recipesMutex);
    m_recipes = std::move(recipes);
    m_selectedRecipe = selected;
}

void ItemScroller::saveRecipes() const
{
    const std::lock_guard saveLock(m_recipeSaveMutex);
    itemscrollerlogic::Recipes recipes;
    int selected;
    {
        const std::lock_guard lock(m_recipesMutex);
        if (m_recipesUnreadable || !m_recipesLoaded || !m_recipesDirty) return;
        recipes = m_recipes;
        selected = m_selectedRecipe;
        m_recipesDirty = false;
    }
    bool saved = false;
    try {
        tsukuyomi::Json root;
        root["selected"] = selected;
        tsukuyomi::Json list = tsukuyomi::Json::array();
        for (int i = 0; i < kRecipeCount; ++i) {
            const Recipe& r = recipes[static_cast<size_t>(i)];
            if (r.empty()) continue;
            auto writeIng = [](const Ingredient& ing) {
                tsukuyomi::Json o = {{"name", ing.name}, {"aux", ing.aux}};
                if (ing.tagKnown) o["tag"] = std::format("{:016x}", ing.tag);
                return o;
            };
            tsukuyomi::Json j;
            j["index"] = i;
            j["result"] = writeIng(r.result);
            j["count"] = r.resultCount;
            j["grid"] = r.gridSize;
            tsukuyomi::Json items = tsukuyomi::Json::array();
            for (const Ingredient& ing : r.items) items.push_back(writeIng(ing));
            j["items"] = std::move(items);
            list.push_back(std::move(j));
        }
        root["recipes"] = std::move(list);
        saved = itemscrollerlogic::saveJson(recipeFilePath(), root);
    } catch (const std::exception&) {
    }
    if (!saved) {
        {
            static std::atomic_bool told{false};
            if (!told.exchange(true)) {
                notice::failOnce("ItemScroller.recipesWrite", L"ItemScroller: recipes could not be saved; the next save will retry.", "ItemScroller: recipes could not be saved; the next save will retry.");
            }
        }
        const std::lock_guard lock(m_recipesMutex);
        m_recipesDirty = true;
    }
}

}
