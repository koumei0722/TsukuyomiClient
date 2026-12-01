#include "game/SchematicProgressLayout.h"

#include <algorithm>
#include <format>

#include "core/Json.h"

namespace tsukuyomi::schemprogress {
namespace {
using json = tsukuyomi::Json;

json binding(const char* value, const char* target)
{
    return {{"binding_condition", "always"}, {"binding_name", value},
            {"binding_name_override", target}, {"binding_type", "global"}};
}

json bar(const std::string& name, const char* shown, const char* text, const char* ratio)
{
    const json label = {{"type", "label"}, {"text", text}, {"localize", false}, {"shadow", true},
        {"anchor_from", "top_middle"}, {"anchor_to", "top_middle"}, {"size", {"default", "default"}},
        {"bindings", json::array({{{"binding_name", text}, {"binding_condition", "always_when_visible"},
                                   {"binding_type", "global"}}})}};
    const json strip = {{"type", "panel"}, {"size", {182, 5}}, {"offset", {0, 10}},
        {"anchor_from", "top_middle"}, {"anchor_to", "top_middle"},
        {"controls", json::array({
            {{name + "_empty@common.empty_progress_bar", {{"layer", 1}}}},
            {{name + "_filled@common.filled_progress_bar", {{"layer", 2}, {"clip_pixelperfect", false},
                {"bindings", json::array({binding(ratio, "#clip_ratio")})}}}}})}};
    const json body = {{"type", "panel"}, {"size", {182, 20}}, {"anchor_from", "top_middle"}, {"anchor_to", "top_middle"},
        {"controls", json::array({{{name + "_name", label}}, {{name + "_bar", strip}}})}};
    json row = {{"type", "panel"}, {"size", {"100%", 20}}, {"controls", json::array({{{name + "_body", body}}})}};
    if (shown) row["bindings"] = json::array({binding(shown, "#visible")});
    return {{name, row}};
}

std::string groupDigits(std::uint64_t value)
{
    std::string digits = std::to_string(value), out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i != 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return out;
}

std::string countText(std::uint64_t placed, std::uint64_t total, bool counting, displaytext::Translate translate)
{
    if (total == 0 && !counting) return displaytext::show(translate, "tsukuyomi.hud.schematica.noBlocks", "no blocks");
    const auto state = counting
        ? displaytext::show(translate, "tsukuyomi.hud.schematica.counting", "counting...")
        : percentText(placed, total);
    if (total == 0) return state;
    return std::format("{} / {}{} ({})", groupDigits(placed), groupDigits(total), counting ? "+" : "", state);
}
}

std::string layoutJson()
{
    const json padding = {{"type", "panel"}, {"size", {"100%", 20}},
        {"bindings", json::array({{{"binding_name", "#boss_hud_padding"}, {"binding_name_override", "#visible"}}})}};
    const json touchPadding = {{"type", "panel"}, {"size", {"100%", "15%"}},
        {"bindings", json::array({{{"binding_name", "#boss_hud_touch_padding"}, {"binding_name_override", "#visible"},
                                   {"binding_condition", "always"}}})}};
    json slots = json::array();
    for (int i = 0; i < kBossSlots; ++i) {
        slots.push_back({{"tk_sc_pb_boss" + std::to_string(i), {{"type", "panel"}, {"size", {"100%", 20}},
            {"collection_index", i},
            {"bindings", json::array({{{"binding_name", "#bar_visible"}, {"binding_type", "collection"},
                {"binding_collection_name", "boss_bars"}, {"binding_name_override", "#visible"},
                {"binding_condition", "always"}}})}}}});
    }
    const json bosses = {{"type", "stack_panel"}, {"orientation", "vertical"}, {"size", {"100%", "100%c"}},
        {"collection_name", "boss_bars"}, {"controls", slots}};
    const json stack = {{"type", "stack_panel"}, {"orientation", "vertical"}, {"size", {"100%", "100%"}},
        {"anchor_from", "top_left"}, {"anchor_to", "top_left"},
        {"bindings", json::array({binding(kBindShown, "#visible")})},
        {"controls", json::array({
            {{"tk_sc_pb_padding", padding}},
            {{"tk_sc_pb_touch_padding", touchPadding}},
            {{"tk_sc_pb_gap_top", {{"type", "panel"}, {"size", {"100%", 2}}}}},
            {{"tk_sc_pb_bosses", bosses}},
            bar("tk_sc_pb_layer", kBindLayerShown, kBindLayerText, kBindLayerRatio),
            bar("tk_sc_pb_total", nullptr, kBindTotalText, kBindTotalRatio)})}};
    return json::array({{{"tk_sc_progress", stack}}}).dump();
}

float clipOf(std::uint64_t placed, std::uint64_t total)
{
    if (total == 0) return 1.0f;
    const double ratio = static_cast<double>((std::min)(placed, total)) / static_cast<double>(total);
    return static_cast<float>(1.0 - ratio);
}

std::string percentText(std::uint64_t placed, std::uint64_t total)
{
    if (total == 0) return "-";
    placed = (std::min)(placed, total);
    const std::uint64_t permille = placed == total ? 1000
        : (std::min<std::uint64_t>)(999, static_cast<std::uint64_t>(static_cast<long double>(placed) * 1000 / total));
    return std::format("{}.{}%", permille / 10, permille % 10);
}

std::string totalTitle(std::uint64_t placed, std::uint64_t total, bool counting, displaytext::Translate translate)
{
    return displaytext::show(translate, "tsukuyomi.hud.schematica.total", "Schematic: %s",
                             {countText(placed, total, counting, translate)});
}

std::string layerTitle(int mode, int axis, int offsetLo, int offsetHi, int worldLo, int worldHi,
                       std::uint64_t placed, std::uint64_t total, bool counting, displaytext::Translate translate)
{
    const char name = axis == 0 ? 'X' : axis == 2 ? 'Z' : 'Y';
    std::string where;
    switch (mode) {
    case 1: where = std::format("{} = {} [{:+}]", name, worldLo, offsetLo); break;
    case 2: where = std::format("{} <= {} [{:+}]", name, worldHi, offsetHi); break;
    case 3: where = std::format("{} >= {} [{:+}]", name, worldLo, offsetLo); break;
    default: where = std::format("{} {}..{} [{:+}..{:+}]", name, worldLo, worldHi, offsetLo, offsetHi); break;
    }
    return displaytext::show(translate, "tsukuyomi.hud.schematica.layer", "Layer %s: %s",
                             {where, countText(placed, total, counting, translate)});
}

}
