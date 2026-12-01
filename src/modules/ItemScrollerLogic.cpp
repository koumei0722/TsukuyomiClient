#include <stdexcept>
#include <fstream>
#include <Windows.h>
#include <charconv>
#include "modules/ItemScrollerLogic.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace tsukuyomi::itemscrollerlogic {

static int mapCell(int index, int fromSize, int toSize)
{
    const int fw = (fromSize == 4) ? 2 : 3;
    const int tw = (toSize == 4) ? 2 : 3;
    const int r = index / fw;
    const int c = index % fw;
    if (r >= tw || c >= tw) {
        return -1;
    }
    return r * tw + c;
}

bool wantedCells(const Recipe& recipe, int gridSize, std::vector<Ingredient>& want)
{
    const int fromSize = recipe.gridSize == 0 ? 9 : recipe.gridSize;
    if ((gridSize != 4 && gridSize != 9) || (fromSize != 4 && fromSize != 9)) return false;
    want.assign(static_cast<size_t>(gridSize), Ingredient{});
    for (size_t j = 0; j < recipe.items.size() && static_cast<int>(j) < fromSize; ++j) {
        if (recipe.items[j].empty()) {
            continue;
        }
        const int cell = mapCell(static_cast<int>(j), fromSize, gridSize);
        if (cell < 0 || static_cast<size_t>(cell) >= want.size()) {
            return false;
        }
        want[static_cast<size_t>(cell)] = recipe.items[j];
    }
    return true;
}

bool saveJson(const std::filesystem::path& path, const tsukuyomi::Json& root)
{
    auto temp = path;
    temp += L".tmp";
    const auto text = root.dump(2);
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << text;
    out.flush();
    out.close();
    return out.good() && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
}

bool readRecipes(const tsukuyomi::Json& root, Recipes& recipes, int& selected)
{
    try {
        if (!root.is_object()) return false;
        Recipes next = recipes;
        auto readIng = [](const tsukuyomi::Json& j) {
            Ingredient ing;
            if (!j.is_null() && !j.is_object()) throw std::invalid_argument("invalid recipe ingredient");
            if (j.is_object()) {
                if (j.contains("aux") && !j["aux"].is_number_integer()) throw std::invalid_argument("invalid recipe aux");
                ing.name = j.value("name", std::string());
                ing.aux = j.value("aux", 0);
                if (const auto at = j.find("tag"); at != j.end()) {
                    if (!at->is_string()) throw std::invalid_argument("invalid recipe tag");
                    const auto& tag = at->get_ref<const std::string&>();
                    const auto parsed = std::from_chars(tag.data(), tag.data() + tag.size(), ing.tag, 16);
                    if (parsed.ec != std::errc{} || parsed.ptr != tag.data() + tag.size()) throw std::invalid_argument("invalid recipe tag");
                    ing.tagKnown = true;
                }
            }
            return ing;
        };
        if (root.contains("recipes")) {
            if (!root["recipes"].is_array()) return false;
            for (const auto& r : root["recipes"]) {
                if (!r.is_object()) continue;
                for (const char* key : {"index", "count", "grid"})
                    if (r.contains(key) && !r[key].is_number_integer()) return false;
                const int index = r.value("index", -1);
                if (index < 0 || index >= kRecipeCount) continue;
                Recipe rec;
                rec.result = readIng(r.value("result", tsukuyomi::Json()));
                rec.resultCount = r.value("count", 1);
                rec.gridSize = r.value("grid", 9);
                if (r.contains("items")) {
                    if (!r["items"].is_array()) return false;
                    std::size_t i = 0;
                    for (const auto& it : r["items"]) {
                        if (i >= rec.items.size()) break;
                        rec.items[i++] = readIng(it);
                    }
                }
                next[static_cast<std::size_t>(index)] = std::move(rec);
            }
        }
        if (root.contains("selected") && !root["selected"].is_number_integer()) return false;
        const int nextSelected = std::clamp(root.value("selected", 0), 0, kRecipeCount - 1);
        recipes = std::move(next);
        selected = nextSelected;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool readFavorites(const tsukuyomi::Json& root, std::set<std::string>& global,
                   std::map<std::string, std::set<std::string>>& villagers)
{
    try {
        if (!root.is_object()) return false;
        auto nextGlobal = global;
        auto nextVillagers = villagers;
        if (root.contains("global") && root["global"].is_array()) {
            for (const auto& k : root["global"]) {
                if (k.is_string()) nextGlobal.insert(k.get<std::string>());
            }
        }
        if (root.contains("villagers") && root["villagers"].is_object()) {
            for (auto it = root["villagers"].begin(); it != root["villagers"].end(); ++it) {
                if (!it.value().is_array()) continue;
                for (const auto& k : it.value()) {
                    if (k.is_string()) nextVillagers[it.key()].insert(k.get<std::string>());
                }
            }
        }
        global = std::move(nextGlobal);
        villagers = std::move(nextVillagers);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

int compare(const SortKey& a, const SortKey& b)
{
    auto cmp = [](const auto& x, const auto& y) { return x < y ? -1 : (y < x ? 1 : 0); };
    int c = 0;
    if ((c = cmp(a.box, b.box)) != 0) return c;
    if ((c = cmp(a.bundle, b.bundle)) != 0) return c;
    if ((c = cmp(a.priority, b.priority)) != 0) return c;
    if ((c = cmp(a.empty, b.empty)) != 0) return c;
    if (a.empty) return 0;
    if (a.box && b.box) return cmp(a.fill, b.fill);
    if (a.bundle && b.bundle) return cmp(a.fill, b.fill);
    if ((c = cmp(a.category, b.category)) != 0) return c;
    if ((c = cmp(a.name, b.name)) != 0) return c;
    if ((c = cmp(a.aux, b.aux)) != 0) return c;
    return cmp(b.count, a.count);
}

}
