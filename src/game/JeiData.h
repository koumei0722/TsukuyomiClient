#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace tsukuyomi::jei {

void resolve(const std::byte* tabFilter);
bool recipesReady();

struct RecipeInfo {
    const void* recipe = nullptr;
    std::string tag;
    int width = 0;
    int height = 0;
    std::vector<const void*> ingredients;
    std::vector<const void*> results;
    std::vector<std::pair<int, std::vector<const void*>>> fixedCells;
};

bool readRecipesFromPlayer(const void* player, std::vector<RecipeInfo>& out);
bool readBrewing(const std::vector<const void*>& creative, std::vector<RecipeInfo>& out);
inline constexpr int kBrewReagentCell = 1;
inline constexpr int kBrewInputCell = 7;

bool readCreativeItems(std::vector<const void*>& out);
int ingredientMatches(const void* ingredient, const void* item);

const void* itemOf(const void* stack);
int auxOf(const void* stack);
bool sameItemAndAux(const void* a, const void* b);

}
