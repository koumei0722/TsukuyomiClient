#include "game/MiniMapLayout.h"

#include "game/HudPlacement.h"

#include "core/Json.h"

namespace tsukuyomi::minimap {
namespace {

using json = tsukuyomi::Json;

json named(const std::string& name, const json& body)
{
    return json::object({{name, body}});
}

json bind(const std::string& name, const char* target, const char* condition = "always")
{
    return {{"binding_name", name},
            {"binding_name_override", target},
            {"binding_type", "global"},
            {"binding_condition", condition}};
}

json spacer(const json& size, const char* binding)
{
    return {{"type", "panel"}, {"size", size}, {"bindings", json::array({bind(binding, "#visible")})}};
}

json marker(const std::string& visible, const std::string& x, const std::string& y, const std::string& texture, int layer)
{
    json bindings = json::array({bind(texture, "#texture", "always_when_visible")});
    if (!visible.empty()) {
        bindings.push_back(bind(visible, "#visible"));
    }
    if (!x.empty()) {
        bindings.push_back(bind(x, "#anchored_offset_value_x"));
        bindings.push_back(bind(y, "#anchored_offset_value_y"));
    }
    json body = {{"type", "image"},
                 {"size", {kMarkerSize, kMarkerSize}},
                 {"keep_ratio", false},
                 {"texture", "textures/ui/white_background"},
                 {"texture_file_system", "RawPath"},
                 {"layer", layer},
                 {"bindings", bindings}};
    if (!x.empty()) {
        body["anchor_from"] = "top_left";
        body["anchor_to"] = "top_left";
        body["use_anchored_offset"] = true;
    }
    return body;
}

}

std::string markerBinding(char kind, int index)
{
    return std::string("#tk_mm_") + kind + std::to_string(index);
}

std::string layoutJson()
{
    json map = json::array();
    map.push_back(named("tk_mm_back", {{"type", "image"},
                                       {"texture", "textures/ui/Black"},
                                       {"keep_ratio", false},
                                       {"size", {kBoxSize, kBoxSize}},
                                       {"layer", 20}}));
    map.push_back(named("tk_mm_map", {{"type", "image"},
                                      {"texture", "textures/ui/Black"},
                                      {"keep_ratio", false},
                                      {"size", {kMapSize, kMapSize}},
                                      {"layer", 21},
                                      {"bindings", json::array({bind(kBindMap, "#texture", "always_when_visible")})}}));
    json plate = json::array();
    for (int i = 0; i < kMaxMarkers; ++i) {
        plate.push_back(named("tk_mm_m" + std::to_string(i),
                              marker(markerBinding('v', i), markerBinding('x', i), markerBinding('y', i),
                                     markerBinding('t', i), 22)));
    }
    plate.push_back(named("tk_mm_me", marker("", "", "", kBindSelf, 23)));
    map.push_back(named("tk_mm_plate", {{"type", "panel"}, {"size", {kMapSize, kMapSize}}, {"controls", plate}}));
    map.push_back(hudplace::editFrame("tk_mm_edit"));

    const json box = {{"type", "panel"},
                      {"size", {kBoxSize, kBoxSize}},
                      {"anchor_from", "top_left"},
                      {"anchor_to", "top_left"},
                      {"use_anchored_offset", true},
                      {"bindings", json::array({bind(kBindX, "#anchored_offset_value_x"),
                                                bind(kBindY, "#anchored_offset_value_y")})},
                      {"controls", map}};
    const json slot = {{"type", "panel"},
                       {"size", {kBoxSize, kBoxSize}},
                       {"controls", json::array({named("tk_mm_box", box)})}};
    const json row = {{"type", "stack_panel"},
                      {"orientation", "horizontal"},
                      {"size", {"100%", kBoxSize}},
                      {"controls", json::array({
                          named("tk_mm_hmid", spacer({"50% - " + std::to_string(kBoxSize / 2) + "px", "100%"}, kBindHMid)),
                          named("tk_mm_hright", spacer({"100% - " + std::to_string(kBoxSize) + "px", "100%"}, kBindHRight)),
                          named("tk_mm_slot", slot)})}};
    const json column = {{"type", "stack_panel"},
                         {"orientation", "vertical"},
                         {"size", {"100%", "100%"}},
                         {"bindings", json::array({bind("#hotbar_visible", "#visible")})},
                         {"controls", json::array({
                             named("tk_mm_vmid", spacer({"100%", "50% - " + std::to_string(kBoxSize / 2) + "px"}, kBindVMid)),
                             named("tk_mm_vbot", spacer({"100%", "100% - " + std::to_string(kBoxSize) + "px"}, kBindVBottom)),
                             named("tk_mm_row", row)})}};
    const json on = {{"type", "panel"},
                     {"size", {"100%", "100%"}},
                     {"bindings", json::array({bind(kBindVisible, "#visible")})},
                     {"controls", json::array({named("tk_mm_col", column)})}};
    const json root = {{"type", "panel"},
                       {"size", {"100%", "100%"}},
                       {"layer", 1},
                       {"bindings", json::array({{{"binding_name", "#hud_visible"},
                                                  {"binding_name_override", "#visible"},
                                                  {"binding_type", "global"}}})},
                       {"controls", json::array({named("tk_mm_on", on)})}};
    return json::array({named("tk_mm", root)}).dump();
}

}
