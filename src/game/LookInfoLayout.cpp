#include "game/LookInfoLayout.h"

#include "core/Json.h"
#include "game/HudPlacement.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace tsukuyomi::lookinfo {

namespace {

using json = tsukuyomi::Json;

json named(const std::string& name, const json& body)
{
    return json{{name, body}};
}

json bind(const char* name, const char* target, const char* condition = "always")
{
    return {{"binding_name", name}, {"binding_name_override", target}, {"binding_type", "global"},
            {"binding_condition", condition}};
}

json spacer(const json& size, const char* binding)
{
    return {{"type", "panel"}, {"size", size}, {"bindings", json::array({bind(binding, "#visible")})}};
}

json label(const char* text)
{
    return {{"type", "label"},
            {"text", text},
            {"localize", false},
            {"shadow", true},
            {"layer", 2},
            {"size", {"default", "default"}},
            {"anchor_from", "left_middle"},
            {"anchor_to", "left_middle"},
            {"bindings", json::array({
                {{"binding_name", text}, {"binding_condition", "always_when_visible"}, {"binding_type", "global"}}
            })}};
}

json shown(const json& body, const char* binding)
{
    json out = body;
    out["bindings"].push_back(bind(binding, "#visible"));
    return out;
}

json itemIcon(const std::string& suffix)
{
    const json icon = {{"size", {kIconSize - 2, kIconSize - 2}},
                       {"$item_collection_name", kCollection},
                       {"$item_renderer_binding_condition", "always_when_visible"},
                       {"property_bag", {{"force_update", true}}}};
    const json cell = {{"type", "panel"},
                       {"size", {kIconSize, kIconSize}},
                       {"collection_index", 0},
                       {"$item_collection_name", kCollection},
                       {"controls", json::array({named("icon@common.item_renderer", icon)})}};
    return {{"type", "stack_panel"},
            {"orientation", "horizontal"},
            {"size", {kIconSize, kIconSize}},
            {"collection_name", kCollection},
            {"bindings", json::array({bind(kBindIcon, "#visible")})},
            {"controls", json::array({named("tk_li_ic" + suffix, cell)})}};
}

json mobPreview()
{
    json variants = json::array();
    for (int i = 0; i < kMobVariants; ++i) {
        const int width = kMobWidths[i];
        json renderers = json::array();
        for (const bool player : {false, true}) {
            const json custom = {{"type", "custom"},
                                 {"renderer", "live_horse_renderer"},
                                 {"size", {width, width}},
                                 {"offset", {0, mobOffsetY(width, player)}},
                                 {"layer", 2},
                                 {"bindings", json::array({bind(kBindEntityId, "#entity_id", "always_when_visible"),
                                                           bind(player ? kBindMobPlayer : kBindMobOther, "#visible")})}};
            renderers.push_back(named(player ? "p" : "o", custom));
        }
        const json variant = {{"type", "panel"},
                              {"size", {"100%", "100%"}},
                              {"bindings", json::array({bind(mobVariantBinding(i).c_str(), "#visible")})},
                              {"controls", renderers}};
        variants.push_back(named("tk_li_m" + std::to_string(i), variant));
    }
    return {{"type", "panel"},
            {"size", {kMobSize, kMobSize}},
            {"clips_children", true},
            {"controls", variants}};
}

json healthRow()
{
    const json heart = {{"type", "image"}, {"texture", "textures/ui/heart"}, {"size", {9, 9}}, {"layer", 2}};
    return {{"type", "stack_panel"},
            {"orientation", "horizontal"},
            {"size", {"100%c", 10}},
            {"anchor_from", "left_middle"},
            {"anchor_to", "left_middle"},
            {"bindings", json::array({bind(kBindShowHealth, "#visible")})},
            {"controls", json::array({named("tk_li_hh", heart),
                                      named("tk_li_hg", {{"type", "panel"}, {"size", {2, 1}}}),
                                      named("tk_li_ht", label(kBindHealth))})}};
}

json content(int column)
{
    static constexpr const char* kAnchors[3] = {"top_left", "top_middle", "top_right"};
    const std::string k = std::to_string(column);
    const json lines = {{"type", "stack_panel"},
                        {"orientation", "vertical"},
                        {"size", {"100%cm", "100%c"}},
                        {"controls", json::array({
                            named("tk_li_n", label(kBindName)),
                            named("tk_li_i", shown(label(kBindId), kBindShowId)),
                            named("tk_li_c", shown(label(kBindCategory), kBindShowCategory)),
                            named("tk_li_h", healthRow()),
                            named("tk_li_e", shown(label(kBindExtra), kBindShowExtra))})}};
    const json row = {{"type", "stack_panel"},
                      {"orientation", "horizontal"},
                      {"size", {"100%c", "100%cm"}},
                      {"layer", 1},
                      {"controls", json::array({
                          named("tk_li_icon" + k, itemIcon(k)),
                          named("tk_li_mob" + k, mobPreview()),
                          named("tk_li_gap" + k, {{"type", "panel"}, {"size", {4, 1}}}),
                          named("tk_li_lines" + k, lines)})}};
    const json back = {{"type", "image"},
                       {"texture", "textures/ui/hud_tip_text_background"},
                       {"size", {"100%c + 8px", "100%c + 6px"}},
                       {"anchor_from", kAnchors[column]},
                       {"anchor_to", kAnchors[column]},
                       {"layer", 10},
                       {"controls", json::array({named("tk_li_row" + k, row)})}};
    return {{"type", "panel"},
            {"size", {"100%", "100%"}},
            {"bindings", json::array({bind(kBindAlign[column], "#visible")})},
            {"controls", json::array({named("tk_li_back" + k, back)})}};
}

}

std::string layoutJson()
{
    json inside = json::array();
    for (int column = 0; column < 3; ++column) {
        inside.push_back(named("tk_li_al" + std::to_string(column), content(column)));
    }
    inside.push_back(hudplace::editFrame("tk_li_edit"));
    const json box = {{"type", "panel"},
                      {"size", {kBoxWidth, kBoxHeight}},
                      {"anchor_from", "top_left"},
                      {"anchor_to", "top_left"},
                      {"use_anchored_offset", true},
                      {"bindings", json::array({bind(kBindX, "#anchored_offset_value_x"),
                                                bind(kBindY, "#anchored_offset_value_y")})},
                      {"controls", inside}};
    const json slot = {{"type", "panel"},
                       {"size", {kBoxWidth, kBoxHeight}},
                       {"controls", json::array({named("tk_li_box", box)})}};
    const json row = {{"type", "stack_panel"},
                      {"orientation", "horizontal"},
                      {"size", {"100%", kBoxHeight}},
                      {"controls", json::array({
                          named("tk_li_hmid", spacer({"50% - " + std::to_string(kBoxWidth / 2) + "px", "100%"}, kBindHMid)),
                          named("tk_li_hright", spacer({"100% - " + std::to_string(kBoxWidth) + "px", "100%"}, kBindHRight)),
                          named("tk_li_slot", slot)})}};
    const json column = {{"type", "stack_panel"},
                         {"orientation", "vertical"},
                         {"size", {"100%", "100%"}},
                         {"controls", json::array({
                             named("tk_li_vmid", spacer({"100%", "50% - " + std::to_string(kBoxHeight / 2) + "px"}, kBindVMid)),
                             named("tk_li_vbot", spacer({"100%", "100% - " + std::to_string(kBoxHeight) + "px"}, kBindVBottom)),
                             named("tk_li_rowp", row)})}};
    const json on = {{"type", "panel"},
                     {"size", {"100%", "100%"}},
                     {"bindings", json::array({bind(kBindVisible, "#visible")})},
                     {"controls", json::array({named("tk_li_col", column)})}};
    const json root = {{"type", "panel"},
                       {"size", {"100%", "100%"}},
                       {"layer", 1},
                       {"bindings", json::array({{{"binding_name", "#hud_visible"},
                                                  {"binding_name_override", "#visible"},
                                                  {"binding_type", "global"}}})},
                       {"controls", json::array({named("tk_li_on", on)})}};
    return json::array({named("tk_li", root)}).dump();
}

int mobOffsetY(int width, bool player)
{
    const int lift = player ? static_cast<int>(std::lround(kPlayerEyeLift * static_cast<float>(width))) : 0;
    return kMobSize / 2 - kMobFoot - lift;
}

std::string mobVariantBinding(int variant)
{
    return "#tk_li_m" + std::to_string(variant);
}

int mobVariant(float width, float height)
{
    if (!std::isfinite(width) || !std::isfinite(height) || !(width > 0.0f) || !(height > 0.0f)) return -1;
    const float extent = std::max(height, width * 1.2f);
    for (int i = 0; i < kMobVariants; ++i) {
        if (static_cast<float>(kMobWidths[i]) * extent <= kMobTarget) return i;
    }
    return kMobVariants - 1;
}

std::string prettyName(const std::string& id)
{
    const std::size_t colon = id.find(':');
    const std::string bare = colon == std::string::npos ? id : id.substr(colon + 1);
    std::string out;
    bool start = true;
    for (const char c : bare) {
        if (c == '_' || c == '.') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            start = true;
            continue;
        }
        out.push_back(start ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c);
        start = false;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string withNamespace(const std::string& id)
{
    if (id.empty() || id.find(':') != std::string::npos) return id;
    return "minecraft:" + id;
}

std::string entityNameKey(const std::string& id)
{
    constexpr const char kVanilla[] = "minecraft:";
    if (id.rfind(kVanilla, 0) == 0) return "entity." + id.substr(sizeof(kVanilla) - 1) + ".name";
    return "entity." + id + ".name";
}

const char* categoryKey(int category)
{
    switch (category) {
    case 1: return "craftingScreen.tab.construction";
    case 2: return "craftingScreen.tab.nature";
    case 3: return "craftingScreen.tab.equipment";
    case 4: return "craftingScreen.tab.items";
    default: return "";
    }
}

displaytext::Literal categoryLabel(int category)
{
    switch (category) {
    case 1: return {"tsukuyomi.hud.lookInfo.construction", "Construction"};
    case 2: return {"tsukuyomi.hud.lookInfo.nature", "Nature"};
    case 3: return {"tsukuyomi.hud.lookInfo.equipment", "Equipment"};
    case 4: return {"tsukuyomi.hud.lookInfo.items", "Items"};
    default: return {};
    }
}

std::string healthText(float current, float maximum)
{
    auto one = [](float value) {
        char buf[32];
        const float rounded = std::round(value * 10.0f) / 10.0f;
        if (std::fabs(rounded - std::round(rounded)) < 0.05f) {
            std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(std::lround(rounded)));
        } else {
            std::snprintf(buf, sizeof(buf), "%.1f", rounded);
        }
        return std::string(buf);
    };
    if (!std::isfinite(current)) return {};
    if (!(maximum > 0.0f) || !std::isfinite(maximum)) return one(current);
    return one(current) + " / " + one(maximum);
}

}
