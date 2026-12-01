#pragma once

#include <string>
#include "core/DisplayText.h"

namespace tsukuyomi::jei {

inline constexpr char kCollection[] = "tk_jei_r";
static_assert(sizeof(kCollection) - 1 == 8);
inline constexpr int kRecipeCols = 2;
inline constexpr int kRecipeRows = 7;
inline constexpr int kRecipesPerPage = kRecipeCols * kRecipeRows;
inline constexpr int kCellsPerRecipe = 10;
inline constexpr int kOutputCell = 9;
inline constexpr int kCells = kRecipesPerPage * kCellsPerRecipe;
inline constexpr char kListCollection[] = "tk_jei_l";
static_assert(sizeof(kListCollection) == sizeof(kCollection));
inline constexpr int kListCols = 18;
inline constexpr int kListRows = 28;
inline constexpr int kListCells = kListCols * kListRows;
inline constexpr int kMarkCells = kListCells;

struct PanelFit {
    int cols = 8;
    int rows = 10;
    int recipeCols = 1;
    int recipeRows = 2;
    int cells() const { return cols * rows; }
    int recipes() const { return recipeCols * recipeRows; }
    bool operator==(const PanelFit&) const = default;
};
float panelWidth(float screenW);
float panelHeight(float screenH);
PanelFit fitPanel(float screenW, float screenH);
int gridOrdinal(int index, const PanelFit& fit);
int recipeOrdinal(int slot, const PanelFit& fit);
std::string columnBinding(int col);
std::string rowBinding(int row);

inline constexpr char kBindList[] = "#tk_jei_list";
inline constexpr char kBindListIcon[] = "#tk_jei_licon";
inline constexpr char kBindListPage[] = "#tk_jei_lpage";
inline constexpr char kBindListPrevOn[] = "#tk_jei_lprev_on";
inline constexpr char kBindListNextOn[] = "#tk_jei_lnext_on";
inline constexpr char kButtonListPrev[] = "button.tk_jei_lprev";
inline constexpr char kButtonListNext[] = "button.tk_jei_lnext";
inline constexpr char kButtonSearchOn[] = "button.tk_jei_search_on";
inline constexpr char kButtonSearchOff[] = "button.tk_jei_search_off";
inline constexpr char kButtonSearchClear[] = "button.tk_jei_search_clear";
inline constexpr char kButtonSearchHover[] = "button.tk_jei_search_hover";

inline constexpr char kBindView[] = "#tk_jei_view";
inline constexpr char kBindTitle[] = "#tk_jei_title";
inline constexpr char kBindPage[] = "#tk_jei_page";
inline constexpr char kBindPrevOn[] = "#tk_jei_prev_on";
inline constexpr char kBindNextOn[] = "#tk_jei_next_on";
inline constexpr char kBindBackOn[] = "#tk_jei_back_on";
inline constexpr char kBindIcon[] = "#tk_jei_icon";
inline constexpr char kBindGrid[] = "#tk_jei_grid";
inline constexpr char kBindOn[] = "#tk_jei_on";
std::string slotBinding(int slot);
std::string typeBinding(int slot);
std::string plusBinding(int slot);
std::string plusButton(int slot);
std::string plusMaxButton(int slot);

inline constexpr char kButtonBack[] = "button.tk_jei_back";
inline constexpr char kButtonClose[] = "button.tk_jei_close";
inline constexpr char kButtonPrev[] = "button.tk_jei_prev";
inline constexpr char kButtonNext[] = "button.tk_jei_next";
inline constexpr char kButtonNoop[] = "button.tk_jei_noop";
inline constexpr char kButtonMarks[] = "button.tk_jei_marks";

std::string tagLabel(const std::string& tag, displaytext::Translate translate = nullptr);
int tagOrder(const std::string& tag);
int gridCellOf(int x, int y, int width, int height, int serial);

std::string panelJson();

}
