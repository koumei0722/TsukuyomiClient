#include "game/JeiLayout.h"

#include "core/Json.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace tsukuyomi::jei {

namespace {

using json = tsukuyomi::Json;

constexpr int kPanelRight = 4;
constexpr int kInventoryHalf = 163;
constexpr int kPanelGap = 4;
constexpr int kPanelVertical = 8;
constexpr int kCell = 18;
constexpr int kGridX = 1;
constexpr int kListTop = 22;
constexpr int kFooter = 20;
constexpr int kRecipeTop = 17;
constexpr int kRecipeWidth = 140;
constexpr int kRecipeHeight = 66;
constexpr int kRecipeFooter = 17;

json named(const std::string& name, const json& body)
{
    return json{{name, body}};
}

json binding(const std::string& name, const char* over, const char* condition = "always_when_visible")
{
    json b = {{"binding_name", name}};
    if (over != nullptr) {
        b["binding_name_override"] = over;
    }
    if (condition != nullptr) {
        b["binding_condition"] = condition;
    }
    return b;
}

json visibleBy(const std::string& name)
{
    return json::array({binding(name, "#visible", "always")});
}

json label(const std::string& textBinding, int x, int y, const char* align = "left")
{
    return {{"type", "label"},
            {"text", textBinding},
            {"color", "$dark_body_text_color"},
            {"text_alignment", align},
            {"anchor_from", "top_left"},
            {"anchor_to", "top_left"},
            {"offset", {x, y}},
            {"size", {"100% - 32px", 10}},
            {"layer", 3},
            {"bindings", json::array({binding(textBinding, nullptr)})}};
}

json iconButton(const char* buttonId, const char* texture, int w, int h, const char* anchor, int x, int y,
                const char* visibleBinding, const char* shiftButtonId = nullptr)
{
    json image = {{"type", "image"}, {"texture", texture}, {"size", {w, h}}, {"layer", 1}};
    json hover = {{"type", "image"}, {"texture", "textures/ui/focus_border_white"}, {"size", {w + 2, h + 2}}, {"layer", 2}};
    json body = {{"type", "button"},
                 {"size", {w + 2, h + 2}},
                 {"anchor_from", anchor},
                 {"anchor_to", anchor},
                 {"offset", {x, y}},
                 {"layer", 4},
                 {"default_control", "default"},
                 {"hover_control", "hover"},
                 {"pressed_control", "hover"},
                 {"button_mappings", json::array({{{"from_button_id", "button.menu_select"},
                                                   {"to_button_id", buttonId},
                                                   {"mapping_type", "pressed"}}})},

                 {"controls", json::array({named("default", {{"type", "panel"}, {"controls", json::array({named("img", image)})}}),
                                           named("hover", {{"type", "panel"},
                                                           {"controls", json::array({named("img", image), named("frame", hover)})}})})}};
    if (shiftButtonId != nullptr) {
        body["button_mappings"].push_back({{"from_button_id", "button.menu_auto_place"},
                                           {"to_button_id", shiftButtonId},
                                           {"mapping_type", "pressed"}});
    }
    if (visibleBinding != nullptr) {
        body["bindings"] = visibleBy(visibleBinding);
    }
    return body;
}

json cell(int index, const char* collection = kCollection, const char* iconBinding = kBindIcon, int column = -1)
{
    const char* const kCollection = collection;
    const json details = {{"binding_type", "collection_details"}, {"binding_collection_name", kCollection}};
    const json count = {{"layer", 3},
                        {"$item_collection_name", kCollection},
                        {"bindings", json::array({details,
                                                  {{"binding_name", "#inventory_stack_count"},
                                                   {"binding_type", "collection"},
                                                   {"binding_condition", "always_when_visible"},
                                                   {"binding_collection_name", kCollection}}})}};
    const json icon = {{"type", "custom"},
                       {"renderer", "inventory_item_renderer"},
                       {"size", {16, 16}},
                       {"anchor_from", "center"},
                       {"anchor_to", "center"},
                       {"layer", 1},
                       {"bindings", json::array({details,
                                                 {{"binding_name", iconBinding},
                                                  {"binding_name_override", "#item_id_aux"},
                                                  {"binding_type", "collection"},
                                                  {"binding_condition", "always_when_visible"},
                                                  {"binding_collection_name", kCollection}}})}};
    const json item = {{"type", "panel"},
                       {"size", {18, 18}},
                       {"layer", 2},
                       {"controls", json::array({named("count@common.stack_count_label", count),
                                                 named("icon", icon)})}};
    const json button = {{"size", {18, 18}}, {"layer", 4}, {"$item_collection_name", kCollection}};
    json body = {{"type", "panel"},
                 {"size", {18, 18}},
                 {"collection_index", index},
                 {"$item_collection_name", kCollection},
                 {"$stack_count_required", true},
                 {"layer", 1},
                 {"controls", json::array({named("bg@common.cell_image", {{"size", {18, 18}}, {"layer", 1}}),
                                           named("item", item),
                                           named("btn@common.container_slot_button_prototype", button)})}};
    if (column >= 0) {
        body["bindings"] = visibleBy(columnBinding(column));
    }
    return named("c" + std::to_string(index), body);
}

json row(const std::string& name, int first, int count, int x, int y, const char* collection = kCollection,
         const char* iconBinding = kBindIcon, int gridRow = -1)
{
    const char* const kCollection = collection;
    json kids = json::array();
    for (int i = 0; i < count; ++i) {
        kids.push_back(cell(first + i, collection, iconBinding, gridRow >= 0 ? i : -1));
    }
    json body = {{"type", "stack_panel"},
                 {"orientation", "horizontal"},
                 {"size", {18 * count, 18}},
                 {"anchor_from", "top_left"},
                 {"anchor_to", "top_left"},
                 {"offset", {x, y}},
                 {"collection_name", kCollection},
                 {"layer", 1},
                 {"controls", kids}};
    if (gridRow >= 0) {
        body["bindings"] = visibleBy(rowBinding(gridRow));
    }
    return named(name, body);
}

json gridPanel()
{
    json kids = json::array();
    for (int r = 0; r < kListRows; ++r) {
        kids.push_back(row("lrow" + std::to_string(r), r * kListCols, kListCols, kGridX, kListTop + r * kCell,
                           kListCollection, kBindListIcon, r));
    }
    return named("tk_jei_grid", {{"type", "panel"},
                                 {"size", {"100%", "100%"}},
                                 {"anchor_from", "top_left"},
                                 {"anchor_to", "top_left"},
                                 {"layer", 2},
                                 {"bindings", visibleBy(kBindGrid)},
                                 {"controls", kids}});
}

json recipeSlot(int slot)
{
    const int x = (slot % kRecipeCols) * kRecipeWidth;
    const int y = kRecipeTop + (slot / kRecipeCols) * kRecipeHeight;
    const int base = slot * kCellsPerRecipe;
    json kids = json::array();
    kids.push_back(named("type", label(typeBinding(slot), 6, 0)));
    for (int r = 0; r < 3; ++r) {
        kids.push_back(row("row" + std::to_string(r), base + r * 3, 3, 8, 11 + r * 18));
    }
    kids.push_back(named("arrow", {{"type", "image"},
                                   {"texture", "textures/ui/arrow_large"},
                                   {"size", {22, 15}},
                                   {"anchor_from", "top_left"},
                                   {"anchor_to", "top_left"},
                                   {"offset", {68, 30}},
                                   {"layer", 1}}));
    kids.push_back(row("out", base + kOutputCell, 1, 98, 29));
    const std::string plus = plusButton(slot);
    const std::string plusMax = plusMaxButton(slot);
    const std::string plusOn = plusBinding(slot);
    kids.push_back(named("plus", iconButton(plus.c_str(), "textures/ui/plus", 9, 9, "top_left", 122, 33, plusOn.c_str(),
                                            plusMax.c_str())));
    return named("tk_jei_slot" + std::to_string(slot), {{"type", "panel"},
                                                       {"size", {kRecipeWidth, kRecipeHeight}},
                                                       {"anchor_from", "top_left"},
                                                       {"anchor_to", "top_left"},
                                                       {"offset", {x, y}},
                                                       {"layer", 2},
                                                       {"bindings", visibleBy(slotBinding(slot))},
                                                       {"controls", kids}});
}

}

float panelWidth(float screenW)
{
    return screenW / 2 - static_cast<float>(kInventoryHalf + kPanelGap + kPanelRight);
}

float panelHeight(float screenH)
{
    return screenH - static_cast<float>(kPanelVertical);
}

PanelFit fitPanel(float screenW, float screenH)
{
    PanelFit fit;
    if (!(screenW > 0) || !(screenH > 0) || !std::isfinite(screenW) || !std::isfinite(screenH)) {
        return fit;
    }
    const float w = panelWidth(screenW);
    const float h = panelHeight(screenH);
    const auto count = [](float space, int unit, int most) {
        return std::clamp(static_cast<int>(std::floor(space / static_cast<float>(unit))), 1, most);
    };
    fit.cols = count(w - 2 * kGridX, kCell, kListCols);
    fit.rows = count(h - kListTop - kFooter, kCell, kListRows);
    fit.recipeCols = count(w - 2, kRecipeWidth, kRecipeCols);
    fit.recipeRows = count(h - kRecipeTop - kRecipeFooter, kRecipeHeight, kRecipeRows);
    return fit;
}

int gridOrdinal(int index, const PanelFit& fit)
{
    if (index < 0 || index >= kListCells) {
        return -1;
    }
    const int col = index % kListCols;
    const int row = index / kListCols;
    return col < fit.cols && row < fit.rows ? row * fit.cols + col : -1;
}

int recipeOrdinal(int slot, const PanelFit& fit)
{
    if (slot < 0 || slot >= kRecipesPerPage) {
        return -1;
    }
    const int col = slot % kRecipeCols;
    const int row = slot / kRecipeCols;
    return col < fit.recipeCols && row < fit.recipeRows ? row * fit.recipeCols + col : -1;
}

std::string columnBinding(int col)
{
    return "#tk_jei_gc" + std::to_string(col);
}

std::string rowBinding(int row)
{
    return "#tk_jei_gr" + std::to_string(row);
}

std::string slotBinding(int slot)
{
    return "#tk_jei_slot" + std::to_string(slot);
}

std::string typeBinding(int slot)
{
    return "#tk_jei_type" + std::to_string(slot);
}

std::string plusBinding(int slot)
{
    return "#tk_jei_plus" + std::to_string(slot);
}

std::string plusButton(int slot)
{
    return "button.tk_jei_plus" + std::to_string(slot);
}

std::string plusMaxButton(int slot)
{
    return "button.tk_jei_plusmax" + std::to_string(slot);
}

std::string tagLabel(const std::string& tag, displaytext::Translate translate)
{
    static const struct {
        const char* tag;
        const char* key;
        const char* label;
    } kLabels[] = {
        {"crafting_table", "tsukuyomi.hud.jei.craftingTable", "Crafting"},
        {"furnace", "tsukuyomi.hud.jei.furnace", "Furnace"},
        {"blast_furnace", "tsukuyomi.hud.jei.blastFurnace", "Blast Furnace"},
        {"smoker", "tsukuyomi.hud.jei.smoker", "Smoker"},
        {"campfire", "tsukuyomi.hud.jei.campfire", "Campfire"},
        {"soul_campfire", "tsukuyomi.hud.jei.soulCampfire", "Soul Campfire"},
        {"stonecutter", "tsukuyomi.hud.jei.stonecutter", "Stonecutter"},
        {"smithing_table", "tsukuyomi.hud.jei.smithingTable", "Smithing"},
        {"cartography_table", "tsukuyomi.hud.jei.cartographyTable", "Cartography"},
        {"brewing_stand", "tsukuyomi.hud.jei.brewingStand", "Brewing"},
    };
    for (const auto& one : kLabels) {
        if (tag == one.tag) {
            return displaytext::show(translate, one.key, one.label);
        }
    }
    return tag;
}

int tagOrder(const std::string& tag)
{
    static const char* const kOrder[] = {"crafting_table", "stonecutter", "furnace", "blast_furnace", "smoker",
                                         "campfire", "soul_campfire", "smithing_table", "cartography_table", "brewing_stand"};
    for (int i = 0; i < static_cast<int>(std::size(kOrder)); ++i) {
        if (tag == kOrder[i]) {
            return i;
        }
    }
    return 100;
}

int gridCellOf(int x, int y, int width, int height, int serial)
{
    if (x < 0 || y < 0 || x >= width || y >= height) {
        return -1;
    }
    if (width <= 3 && height <= 3) {
        if (height == 1) {
            return 3 + (3 - width) / 2 + x;
        }
        return y * 3 + x;
    }
    return serial >= 0 && serial < 9 ? serial : -1;
}

static json viewPanel()
{
    json kids = json::array();
    kids.push_back(named("bg@common.dialog_background_opaque", {{"layer", 1}}));
    kids.push_back(named("back", iconButton(kButtonBack, "textures/ui/arrowLeft", 10, 10, "top_left", 3, 3, kBindBackOn)));
    kids.push_back(named("close", iconButton(kButtonClose, "textures/ui/close_button_default", 10, 10, "top_right", -3, 3, nullptr)));
    kids.push_back(named("title", label(kBindTitle, 17, 5)));
    for (int s = 0; s < kRecipesPerPage; ++s) {
        kids.push_back(recipeSlot(s));
    }
    kids.push_back(named("prev", iconButton(kButtonPrev, "textures/ui/arrowLeft", 10, 10, "bottom_left", 3, -3, kBindPrevOn)));
    kids.push_back(named("next", iconButton(kButtonNext, "textures/ui/arrowRight", 10, 10, "bottom_right", -3, -3, kBindNextOn)));
    kids.push_back(named("page", {{"type", "label"},
                                  {"text", kBindPage},
                                  {"color", "$dark_body_text_color"},
                                  {"text_alignment", "center"},
                                  {"anchor_from", "bottom_middle"},
                                  {"anchor_to", "bottom_middle"},
                                  {"offset", {0, -4}},
                                  {"size", {60, 10}},
                                  {"layer", 3},
                                  {"bindings", json::array({binding(kBindPage, nullptr)})}}));
    json panel = {{"type", "panel"},
                  {"size", {"100%", "100%"}},
                  {"anchor_from", "top_left"},
                  {"anchor_to", "top_left"},
                  {"layer", 1},
                  {"bindings", visibleBy(kBindView)},
                  {"controls", kids}};
    return named("tk_jei_view", panel);
}

std::string panelJson()
{
    json search = {{"$focus_id", "tk_jei_search"},
                   {"$magnifying_glass_enabled", true},
                   {"$magnifying_glass_offset", {0, 0}},
                   {"$magnifying_glass_size", {8, 8}},
                   {"$text_clear_button_enabled", true},
                   {"$text_clear_button_offset", {2, 0}},
                   {"$text_clear_button_size", {15, 15}},
                   {"$text_edit_box_clear_to_button_id", kButtonSearchClear},
                   {"$text_edit_box_content_binding_name", "#tk_jei_search_text"},
                   {"$text_edit_box_deselected_to_button_id", kButtonSearchOff},
                   {"$text_edit_box_hovered_button_id", kButtonSearchHover},
                   {"$text_edit_box_label_offset", {10, 0}},
                   {"$text_edit_box_label_size", {"default", 10}},
                   {"$text_edit_box_selected_to_button_id", kButtonSearchOn},
                   {"$text_edit_type_name", "tk_jei_search"},
                   {"$tts_skip_enumeration", true},
                   {"anchor_from", "top_left"},
                   {"anchor_to", "top_left"},
                   {"max_length", 30},
                   {"offset", {4, 4}},
                   {"property_bag", {{"#property_field", "#item_name"}}},
                   {"size", {"100% - 20px", 14}}};
    json kids = json::array({named("bg@common.dialog_background_opaque", {{"layer", 1}}),
                             named("tk_jei_search@common.text_edit_box", search),
                             named("star", iconButton(kButtonMarks, "textures/ui/filledStar", 11, 11,
                                                       "top_right", -3, 4, nullptr))});
    kids.push_back(named("prev", iconButton(kButtonListPrev, "textures/ui/arrowLeft", 10, 10,
                                            "bottom_left", 3, -3, kBindListPrevOn)));
    kids.push_back(named("next", iconButton(kButtonListNext, "textures/ui/arrowRight", 10, 10,
                                            "bottom_right", -3, -3, kBindListNextOn)));
    json page = label(kBindListPage, 0, -4, "center");
    page["anchor_from"] = "bottom_middle";
    page["anchor_to"] = "bottom_middle";
    page["size"] = {60, 10};
    kids.push_back(named("page", page));
    const json list = named("tk_jei_list", {{"type", "panel"}, {"size", {"100%", "100%"}}, {"layer", 1},
                                           {"bindings", visibleBy(kBindList)}, {"controls", kids}});
    return json::array({named("tk_jei_panel", {{"type", "input_panel"},
                                              {"anchor_from", "right_middle"},
                                              {"anchor_to", "right_middle"},
                                              {"offset", {-kPanelRight, 0}},
                                              {"size", {"50% - " + std::to_string(kInventoryHalf + kPanelGap + kPanelRight) + "px",
                                                        "100% - " + std::to_string(kPanelVertical) + "px"}},
                                              {"layer", 12},
                                              {"consume_hover_events", true},
                                              {"button_mappings", json::array({
                                                  {{"from_button_id", "button.menu_select"},
                                                   {"to_button_id", kButtonNoop}, {"mapping_type", "pressed"}},
                                                  {{"from_button_id", "button.menu_secondary_select"},
                                                   {"to_button_id", kButtonNoop}, {"mapping_type", "pressed"}}})},
                                              {"bindings", visibleBy(kBindOn)},
                                              {"controls", json::array({list, viewPanel(), gridPanel()})}})}).dump();
}

}
