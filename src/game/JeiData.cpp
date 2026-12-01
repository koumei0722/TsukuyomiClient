#include "game/JeiData.h"
#include <unordered_set>

#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockRegistry.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <set>
#include <span>
#include <tuple>
#include <unordered_map>

namespace tsukuyomi::jei {

namespace {

struct Offsets {
    bool recipes = false;
    int levelInPlayer = 0;
    int getRecipesSlot = -1;
    bool creative = false;
    int creativeInRegistry = 0;
};
Offsets g_off;

struct RecipeShape {
    const void* vtable = nullptr;
    bool usable = false;
    int resultsOffset = 0;
    int widthOffset = 0;
    int heightOffset = 0;
    void* getIngredient = nullptr;
};
std::vector<RecipeShape> g_shapes;

constexpr int kRecipesMapOffset = 0x10;
constexpr int kOuterKeyString = 0x28;
constexpr int kOuterValueMap = 0x50;
constexpr int kInnerValue = 0x40;
constexpr int kNodeLeft = 0x00;
constexpr int kNodeParent = 0x08;
constexpr int kNodeRight = 0x10;
constexpr int kNodeIsNil = 0x19;

constexpr int kIngredientImpl = 0x08;
constexpr int kInstanceBytes = 0x80;
constexpr int kStackItem = 0x08;
constexpr int kStackAux = 0x20;

constexpr int kCreativeEntries = 0x18;
constexpr int kCreativeEntryBytes = 0xB0;
constexpr int kCreativeEntryInstance = 0x28;

constexpr int kSameItemSlot = 2;

struct ItemEntry {
    const void* item;
    std::int16_t aux;
};

bool readPtr(const void* at, const void*& out)
{
    __try {
        out = *static_cast<const void* const*>(at);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

const void* ptrAt(const void* base, std::ptrdiff_t off)
{
    const void* out = nullptr;
    if (base == nullptr || !readPtr(static_cast<const std::byte*>(base) + off, out)) {
        return nullptr;
    }
    return out;
}

bool readBytes(const void* at, void* out, std::size_t n)
{
    __try {
        std::memcpy(out, at, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool readGameString(const void* at, std::string& out)
{
    struct Head {
        char text[16];
        std::size_t size;
        std::size_t capacity;
    } head{};
    if (at == nullptr || !readBytes(at, &head, sizeof(head)) || head.size > head.capacity || head.size > 4096) {
        return false;
    }
    if (head.capacity < 16) {
        out.assign(head.text, head.size);
        return true;
    }
    const void* heap = nullptr;
    std::memcpy(&heap, head.text, sizeof(heap));
    out.resize(head.size);
    return heap != nullptr && readBytes(heap, out.data(), head.size);
}

const void* callGetRecipes(const void* level, int slot)
{
    __try {
        void* const* const vtable = *static_cast<void* const* const*>(level);
        void* const fn = vtable[slot];
        if (!memory::inGameModule(fn)) {
            return nullptr;
        }
        return reinterpret_cast<const void*(__fastcall*)(const void*)>(fn)(level);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

const void* callGetIngredient(void* fn, const void* recipe, int x, int y)
{
    __try {
        return reinterpret_cast<const void*(__fastcall*)(const void*, int, int)>(fn)(recipe, x, y);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

int callSameItem(const void* impl, const ItemEntry* entry)
{
    __try {
        void* const* const vtable = *static_cast<void* const* const*>(impl);
        void* const fn = vtable[kSameItemSlot];
        if (!memory::inGameModule(fn)) {
            return -1;
        }
        return reinterpret_cast<bool(__fastcall*)(const void*, const ItemEntry*, bool)>(fn)(impl, entry, true) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

const RecipeShape& shapeOf(const void* recipe)
{
    const void* vtable = ptrAt(recipe, 0);
    for (const RecipeShape& one : g_shapes) {
        if (one.vtable == vtable) {
            return one;
        }
    }
    RecipeShape shape;
    shape.vtable = vtable;
    const void* results = vtable != nullptr && memory::inGameModule(vtable) ? ptrAt(vtable, 1 * 8) : nullptr;
    const void* ingredient = vtable != nullptr ? ptrAt(vtable, 3 * 8) : nullptr;
    unsigned char r[5]{};
    unsigned char g[28]{};
    if (!memory::inGameModule(results) || !memory::inGameModule(ingredient) || !readBytes(results, r, sizeof(r))
        || !readBytes(ingredient, g, sizeof(g))) {
        g_shapes.push_back(shape);
        return g_shapes.back();
    }
    const bool resultsOk = r[0] == 0x48 && r[1] == 0x8D && r[2] == 0x41 && r[4] == 0xC3;
    const bool ingredientOk = g[0] == 0x44 && g[1] == 0x89 && g[2] == 0xC0 && g[3] == 0x09 && g[4] == 0xD0 && g[5] == 0x48
                              && g[6] == 0x8D && g[7] == 0x05 && g[12] == 0x78 && g[14] == 0x44 && g[15] == 0x8B
                              && g[16] == 0x49 && g[18] == 0x44 && g[19] == 0x39 && g[20] == 0xCA && g[21] == 0x7D
                              && g[23] == 0x44 && g[24] == 0x3B && g[25] == 0x41;
    if (resultsOk && ingredientOk) {
        shape.resultsOffset = r[3];
        shape.widthOffset = g[17];
        shape.heightOffset = g[26];
        shape.getIngredient = const_cast<void*>(ingredient);
        shape.usable = true;
    }
    g_shapes.push_back(shape);
    return g_shapes.back();
}

bool isNil(const void* node)
{
    unsigned char flag = 1;
    return node == nullptr || !readBytes(static_cast<const std::byte*>(node) + kNodeIsNil, &flag, 1) || flag != 0;
}

template <class Fn>
bool walkMap(const void* head, Fn&& fn)
{
    std::unordered_set<const void*> seen;
    std::vector<const void*> stack;
    const void* node = ptrAt(head, kNodeParent);
    while (node != head || !stack.empty()) {
        while (node != head) {
            if (isNil(node) || !seen.insert(node).second) return false;
            stack.push_back(node);
            node = ptrAt(node, kNodeLeft);
        }
        node = stack.back();
        stack.pop_back();
        if (!fn(node)) return false;
        node = ptrAt(node, kNodeRight);
    }
    return true;
}

}

void resolve(const std::byte* tabFilter)
{
    if (tabFilter != nullptr) {
        const std::size_t size = memory::functionSize(tabFilter);
        if (size != 0 && memory::isReadable(tabFilter, size)) {
            const ScanHit hit = scanRange(std::span<std::byte>(const_cast<std::byte*>(tabFilter), size),
                                          "48 8B 47 ? 48 8B 88 ? ? ? ? 48 8B 01 48 8B 80 ? ? ? ? FF 15");
            if (hit.address != nullptr) {
                const auto* at = reinterpret_cast<const unsigned char*>(hit.address);
                std::int32_t level = 0;
                std::int32_t slot = 0;
                std::memcpy(&level, at + 7, 4);
                std::memcpy(&slot, at + 17, 4);
                g_off.levelInPlayer = level;
                g_off.getRecipesSlot = slot / 8;
                g_off.recipes = level > 0 && level < 0x2000 && slot > 0 && slot < 0x4000 && slot % 8 == 0;
            }
        }
    }
    if (std::byte* site = Scanner::instance().address(Target::JeiCreativeRegistrySite)) {
        std::int32_t off = 0;
        std::memcpy(&off, site + 0x14, 4);
        g_off.creativeInRegistry = off;
        g_off.creative = off > 0 && off < 0x2000 && off % 8 == 0;
    }
    if (!g_off.recipes) {
        notice::failOnce("JEI.recipesPath", L"JEI: the path to the recipe table was not found; recipes are not shown",
                         "JEI: recipes could not be found");
    }
    if (!g_off.creative) {
        notice::failOnce("JEI.creativePath", L"JEI: the creative item list was not found; ingredient alternatives are not shown",
                         "JEI: the creative item list could not be found");
    }
}

bool recipesReady()
{
    return g_off.recipes;
}

bool readRecipesFromPlayer(const void* player, std::vector<RecipeInfo>& out)
{
    out.clear();
    if (!recipesReady() || player == nullptr) {
        return false;
    }
    const void* level = ptrAt(player, g_off.levelInPlayer);
    if (level == nullptr) {
        return false;
    }
    const void* recipes = callGetRecipes(level, g_off.getRecipesSlot);
    const void* head = ptrAt(recipes, kRecipesMapOffset);
    if (head == nullptr || !isNil(head)) {
        notice::failOnce("JEI.recipesMap", L"JEI: the recipe table did not look like a map; recipes are not shown",
                         "JEI: recipes could not be read");
        return false;
    }
    const bool complete = walkMap(head, [&](const void* outer) {
        std::string tag;
        if (!readGameString(static_cast<const std::byte*>(outer) + kOuterKeyString, tag)) {
            return false;
        }
        const void* innerHead = ptrAt(outer, kOuterValueMap);
        if (innerHead == nullptr || !isNil(innerHead)) {
            return false;
        }
        return walkMap(innerHead, [&](const void* inner) {
            const void* recipe = ptrAt(inner, kInnerValue);
            if (recipe == nullptr) {
                return true;
            }
            const RecipeShape shape = shapeOf(recipe);
            if (!shape.usable) {
                return true;
            }
            RecipeInfo info;
            info.recipe = recipe;
            info.tag = tag;
            std::int32_t wh[2]{};
            if (!readBytes(static_cast<const std::byte*>(recipe) + shape.widthOffset, &wh[0], 4)
                || !readBytes(static_cast<const std::byte*>(recipe) + shape.heightOffset, &wh[1], 4) || wh[0] < 0
                || wh[1] < 0 || wh[0] > 9 || wh[1] > 9 || wh[0] * wh[1] > 9) {
                return true;
            }
            info.width = wh[0];
            info.height = wh[1];
            for (int y = 0; y < info.height; ++y) {
                for (int x = 0; x < info.width; ++x) {
                    const void* ing = callGetIngredient(shape.getIngredient, recipe, x, y);
                    info.ingredients.push_back(ing != nullptr && ptrAt(ing, kIngredientImpl) != nullptr ? ing : nullptr);
                }
            }
            const auto* res = static_cast<const std::byte*>(recipe) + shape.resultsOffset;
            const void* begin = ptrAt(res, 0);
            const void* end = ptrAt(res, 8);
            const auto bytes = static_cast<const std::byte*>(end) - static_cast<const std::byte*>(begin);
            if (begin != nullptr && bytes > 0 && bytes % kInstanceBytes == 0 && bytes <= kInstanceBytes * 16) {
                for (std::ptrdiff_t o = 0; o < bytes; o += kInstanceBytes) {
                    info.results.push_back(static_cast<const std::byte*>(begin) + o);
                }
            }
            out.push_back(std::move(info));
            return true;
        });
    });
    if (!complete) out.clear();
    if (out.empty()) {
        notice::failOnce("JEI.recipeShape", L"JEI: no recipe matched the expected layout; recipes are not shown",
                         "JEI: recipes could not be read");
    }
    return !out.empty();
}

namespace {

constexpr int kMixBytes = 0x28;
constexpr int kMixInput = 0x00;
constexpr int kMixReagent = 0x10;
constexpr int kMixOutput = 0x18;
constexpr int kContainerBytes = 0x18;
constexpr int kContainerFrom = 0x00;
constexpr int kContainerReagent = 0x08;
constexpr int kContainerTo = 0x10;
constexpr std::size_t kVectorDisp = 10;
constexpr std::size_t kItemIdDisp = 0x19;
constexpr int kMaxBrewEntries = 4096;

constexpr std::int32_t kAnyAux = 0x7fff;

struct Reagent {
    std::int16_t id = 0;
    std::int32_t aux = 0;
};

bool readVectorRange(const std::byte* site, int elementBytes, const std::byte*& begin, std::size_t& count)
{
    begin = nullptr;
    count = 0;
    const void* const vec = memory::ripTarget(site, kVectorDisp);
    if (vec == nullptr) {
        return false;
    }
    const void* const b = ptrAt(vec, 0);
    const void* const e = ptrAt(vec, 8);
    if (b == nullptr || e == nullptr) {
        return b == nullptr && e == nullptr;
    }
    const auto bytes = static_cast<const std::byte*>(e) - static_cast<const std::byte*>(b);
    if (bytes < 0 || bytes % elementBytes != 0 || bytes / elementBytes > kMaxBrewEntries) {
        return false;
    }
    begin = static_cast<const std::byte*>(b);
    count = static_cast<std::size_t>(bytes / elementBytes);
    return true;
}

bool readReagent(const std::byte* at, Reagent& out)
{
    return readBytes(at, &out.id, sizeof(out.id)) && readBytes(at + 4, &out.aux, sizeof(out.aux));
}

}

bool readBrewing(const std::vector<const void*>& creative, std::vector<RecipeInfo>& out)
{
    const auto& scanner = Scanner::instance();
    const std::byte* const mixSite = scanner.address(Target::JeiBrewingMixAdd);
    const std::byte* const containerSite = scanner.address(Target::JeiBrewingContainerAdd);
    if (mixSite == nullptr || containerSite == nullptr || creative.empty()) {
        notice::failOnce("JEI.brewingSites", L"JEI: the potion brewing tables were not found; brewing recipes are not shown",
                         "JEI: brewing recipes could not be found");
        return false;
    }
    std::int32_t idOffset = 0;
    std::memcpy(&idOffset, containerSite + kItemIdDisp, sizeof(idOffset));
    if (idOffset <= 0 || idOffset >= 0x1000) {
        notice::failOnce("JEI.brewingId", L"JEI: the item id field for brewing was not recognised; brewing recipes are not shown",
                         "JEI: brewing recipes could not be read");
        return false;
    }
    std::unordered_map<const void*, std::vector<const void*>> byItem;
    std::unordered_map<std::int16_t, std::vector<const void*>> byId;
    for (const void* stack : creative) {
        const void* const item = itemOf(stack);
        std::int16_t id = 0;
        if (item == nullptr || !readBytes(static_cast<const std::byte*>(item) + idOffset, &id, sizeof(id))) {
            continue;
        }
        byItem[item].push_back(stack);
        byId[id].push_back(stack);
    }
    auto reagentItems = [&](const Reagent& r) {
        std::vector<const void*> items;
        const auto it = byId.find(r.id);
        if (it == byId.end()) {
            return items;
        }
        for (const void* stack : it->second) {
            if (r.aux == kAnyAux || r.aux < 0 || auxOf(stack) == r.aux) {
                items.push_back(stack);

            }
        }
        return items;
    };
    std::set<std::tuple<const void*, const void*, const void*>> seen;
    const std::size_t before = out.size();
    auto add = [&](std::vector<const void*> reagent, std::vector<const void*> input, const void* output) {
        if (reagent.empty() || input.empty() || output == nullptr) {
            return;
        }
        if (!seen.emplace(reagent.front(), input.front(), output).second) {
            return;
        }
        RecipeInfo info;
        info.tag = "brewing_stand";
        info.results.push_back(output);
        info.fixedCells.emplace_back(kBrewReagentCell, std::move(reagent));
        info.fixedCells.emplace_back(kBrewInputCell, std::move(input));
        out.push_back(std::move(info));
    };

    const std::byte* mixes = nullptr;
    std::size_t mixCount = 0;
    if (!readVectorRange(mixSite, kMixBytes, mixes, mixCount)) {
        notice::failOnce("JEI.brewingMixes", L"JEI: the potion brewing mix table did not look like a list; brewing recipes are not shown",
                         "JEI: brewing recipes could not be read");
        return false;
    }
    const void* const descVtable = mixCount != 0 ? ptrAt(mixes, kMixInput) : nullptr;
    for (std::size_t i = 0; i < mixCount; ++i) {
        const std::byte* const e = mixes + i * kMixBytes;
        Reagent reagent;
        if (ptrAt(e, kMixInput) != descVtable || ptrAt(e, kMixOutput) != descVtable || !memory::inGameModule(descVtable)
            || !readReagent(e + kMixReagent, reagent)) {
            notice::failOnce("JEI.brewingMixShape", L"JEI: a potion brewing mix did not match its expected shape; brewing recipes are not shown",
                             "JEI: brewing recipes could not be read");
            out.resize(before);
            return false;
        }
        std::vector<const void*> input;
        const void* output = nullptr;
        for (const void* stack : creative) {
            if (ingredientMatches(e + kMixInput, stack) == 1) {
                input.push_back(stack);
            }
            if (output == nullptr && ingredientMatches(e + kMixOutput, stack) == 1) {
                output = stack;
            }
        }
        add(reagentItems(reagent), std::move(input), output);
    }

    const std::byte* containers = nullptr;
    std::size_t containerCount = 0;
    if (!readVectorRange(containerSite, kContainerBytes, containers, containerCount)) {
        notice::failOnce("JEI.brewingContainers", L"JEI: the potion container table did not look like a list; splash and lingering recipes are not shown",
                         "JEI: some brewing recipes could not be read");
        containerCount = 0;
    }
    for (std::size_t i = 0; i < containerCount; ++i) {
        const std::byte* const e = containers + i * kContainerBytes;
        Reagent reagent;
        const auto from = byItem.find(ptrAt(e, kContainerFrom));
        const auto to = byItem.find(ptrAt(e, kContainerTo));
        if (from == byItem.end() || to == byItem.end() || !readReagent(e + kContainerReagent, reagent)) {
            continue;
        }
        const std::vector<const void*> reagentList = reagentItems(reagent);
        for (const void* source : from->second) {
            const int aux = auxOf(source);
            const auto target = std::find_if(to->second.begin(), to->second.end(), [aux](const void* s) { return auxOf(s) == aux; });
            if (target != to->second.end()) {
                add(reagentList, {source}, *target);
            }
        }
    }
    log().info(L"JEI: read {} brewing recipes ({} mixes, {} container changes in the tables)", out.size() - before, mixCount,
               containerCount);
    return out.size() > before;
}

bool readCreativeItems(std::vector<const void*>& out)
{
    out.clear();
    if (!g_off.creative) {
        return false;
    }
    const void* registry = ptrAt(blocks::currentItemRegistry(), g_off.creativeInRegistry);
    const void* begin = ptrAt(registry, kCreativeEntries);
    const void* end = ptrAt(registry, kCreativeEntries + 8);
    const auto bytes = static_cast<const std::byte*>(end) - static_cast<const std::byte*>(begin);
    if (begin == nullptr || bytes <= 0 || bytes % kCreativeEntryBytes != 0 || bytes > kCreativeEntryBytes * 20000) {
        notice::failOnce("JEI.creativeList", L"JEI: the creative item list could not be read", "JEI: the creative item list could not be read");
        return false;
    }
    const void* firstVtable = nullptr;
    for (std::ptrdiff_t o = 0; o < bytes; o += kCreativeEntryBytes) {
        const auto* inst = static_cast<const std::byte*>(begin) + o + kCreativeEntryInstance;
        const void* vt = ptrAt(inst, 0);
        if (firstVtable == nullptr) {
            firstVtable = vt;
        }
        if (vt == nullptr || vt != firstVtable || !memory::inGameModule(vt)) {
            notice::failOnce("JEI.creativeShape", L"JEI: the creative item list did not match its expected shape",
                             "JEI: the creative item list could not be read");
            out.clear();
            return false;
        }
        out.push_back(inst);
    }
    return !out.empty();
}

int ingredientMatches(const void* ingredient, const void* item)
{
    if (ingredient == nullptr || item == nullptr) {
        return 0;
    }
    const void* impl = ptrAt(ingredient, kIngredientImpl);
    const void* itemPtr = itemOf(item);
    if (impl == nullptr || itemPtr == nullptr) {
        return 0;
    }
    const ItemEntry entry{itemPtr, static_cast<std::int16_t>(auxOf(item))};
    return callSameItem(impl, &entry);
}

const void* itemOf(const void* stack)
{
    const void* weak = ptrAt(stack, kStackItem);
    return weak != nullptr ? ptrAt(weak, 0) : nullptr;
}

int auxOf(const void* stack)
{
    std::int16_t aux = 0;
    if (stack == nullptr || !readBytes(static_cast<const std::byte*>(stack) + kStackAux, &aux, sizeof(aux))) {
        return 0;
    }
    return aux;
}

bool sameItemAndAux(const void* a, const void* b)
{
    const void* ia = itemOf(a);
    return ia != nullptr && ia == itemOf(b) && auxOf(a) == auxOf(b);
}

}
