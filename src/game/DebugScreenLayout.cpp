#include "game/DebugScreenLayout.h"

#include "core/Json.h"
#include "core/Strings.h"

#include <cstdio>
#include <utility>

namespace tsukuyomi::dbgscreen {

namespace {

using json = tsukuyomi::Json;
using dbgtext::Group;
using dbgtext::Side;

json named(const std::string& name, const json& body)
{
    return json{{name, body}};
}

std::string slotName(Column column, int slot)
{
    char name[16]{};
    std::snprintf(name, sizeof(name), "#tk_f3_%c%02d", column == Column::Left ? 'l' : 'r', slot);
    return name;
}

std::string& slotText(Slot& slot, SlotText kind)
{
    return slot.text[static_cast<std::size_t>(kind)];
}

void appendRow(std::string& label, std::string_view row)
{
    if (!label.empty()) label += '\n';
    label += row.empty() ? " " : row;
}

}

std::string textBindName(Column column, int slot, SlotText text)
{
    return slotName(column, slot) + '_' + "tnvx"[static_cast<int>(text)];
}

std::string boolBindName(Column column, int slot, SlotFlag flag)
{
    const int index = static_cast<int>(flag);
    const int accentStart = static_cast<int>(SlotFlag::Accent0);
    auto name = slotName(column, slot) + '_';
    if (index < accentStart) name += "shfgi"[index];
    else name += std::string("a") + static_cast<char>('0' + index - accentStart);
    return name;
}

Arranged arrange(const dbgtext::Collector& contents, ColumnState& state, int maxHeight,
                 displaytext::Translate translate)
{
    Arranged out{};
    int height[] = {2, 2};
    const auto isFull = [&](int side) {
        return height[side] >= maxHeight || out.counts[side] == kSlotsPerColumn;
    };

    int priorityRows[] = {0, 0};
    for (const auto& line : contents.priorityLines()) {
        const int side = priorityRows[0] > priorityRows[1] ? 1 : 0;
        appendRow(slotText(out.slots[side][0], SlotText::Lines), line);
        ++priorityRows[side];
    }
    for (int side = 0; side < 2; ++side) {
        if (priorityRows[side] == 0) continue;
        ++out.counts[side];
        height[side] += priorityRows[side] * 9 + 9;
    }

    constexpr auto groupCount = static_cast<std::size_t>(Group::Count);
    std::array<Group, groupCount> order{};
    std::array<bool, groupCount> pending{};
    std::size_t count = 0;
    for (const Group group : contents.groupOrder()) {
        if (contents.contents(group).empty()) continue;
        pending[static_cast<std::size_t>(group)] = true;
        if (group != Group::Misc) order[count++] = group;
    }

    const auto put = [&](Group group, int side) {
        auto& slot = out.slots[side][out.counts[side]++];
        slot.group = group;
        const auto& info = dbgtext::groupInfo(group);
        if (info.titleKey) slotText(slot, SlotText::Title) = displaytext::show(translate, info.titleKey, info.titleEnglish);
        const auto& groupContents = contents.contents(group);
        for (const auto& fact : groupContents.facts) {
            appendRow(slotText(slot, SlotText::Names), fact.name + ':');
            appendRow(slotText(slot, SlotText::Values), fact.value);
        }
        for (const auto& line : groupContents.lines)
            appendRow(slotText(slot, SlotText::Lines), line);
        const auto rows = groupContents.lines.size() + groupContents.facts.size();
        height[side] += (static_cast<int>(rows) + (info.titleKey ? 1 : 0)) * 9 + 9;
        pending[static_cast<std::size_t>(group)] = false;
    };

    int miscSide = -1;
    for (int side = 0; side < 2; ++side) {
        for (int i = 0; i < state.counts[side] && !isFull(side); ++i) {
            const Group group = state.previous[side][i];
            if (group == Group::Misc) miscSide = side;
            else if (pending[static_cast<std::size_t>(group)]) put(group, side);
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const Group group = order[i];
        if (!pending[static_cast<std::size_t>(group)]) continue;
        const Side preferred = dbgtext::groupInfo(group).preferred;
        if (preferred == Side::Left && !isFull(0)) put(group, 0);
        if (preferred == Side::Right && !isFull(1)) put(group, 1);
    }
    const auto putWhereFits = [&](Group group) {
        if (!isFull(0) && (height[0] < height[1] || isFull(1))) put(group, 0);
        else if (!isFull(1)) put(group, 1);
        else ++out.dropped;
    };
    for (std::size_t i = 0; i < count; ++i) {
        const Group group = order[i];
        if (pending[static_cast<std::size_t>(group)]) putWhereFits(group);
    }
    if (pending[static_cast<std::size_t>(Group::Misc)]) {
        if (miscSide < 0) {
            const Side preferred = dbgtext::groupInfo(Group::Misc).preferred;
            if (preferred == Side::Left) miscSide = 0;
            if (preferred == Side::Right) miscSide = 1;
        }
        if (miscSide >= 0 && !isFull(miscSide)) put(Group::Misc, miscSide);
        else putWhereFits(Group::Misc);
    }

    state.reset();
    for (int side = 0; side < 2; ++side) {
        for (int slot = priorityRows[side] > 0 ? 1 : 0; slot < out.counts[side]; ++slot)
            state.previous[side][state.counts[side]++] = out.slots[side][slot].group;
    }
    return out;
}

std::size_t escapeLabel(std::string_view text, char* out, std::size_t capacity)
{
    if (capacity == 0) return 0;
    std::size_t length = 0;
    std::size_t copied = 0;
    for (const char c : text) {
        const std::size_t need = c == '%' ? 2 : 1;
        if (need > capacity - 1 - length) break;
        out[length++] = c;
        if (c == '%') out[length++] = '%';
        ++copied;
    }
    length -= copied - utf8PrefixSize(text, copied);
    out[length] = '\0';
    return length;
}

namespace {

json alwaysGlobalVisible(const std::string& bindingName);

json label(const std::string& text, const char* color)
{
    return {{"type", "label"}, {"text", text}, {"color", color}, {"shadow", false}, {"layer", 1}};
}

json boundLabel(const std::string& binding, const char* color)
{
    auto node = label(binding, color);
    node["bindings"] = json::array({{{"binding_name", binding}, {"binding_condition", "always_when_visible"}}});
    return node;
}

json background(const char* color, const json& size)
{
    return {{"type", "image"}, {"texture", "textures/ui/White"}, {"color", color}, {"size", size},
            {"bindings", json::array({{{"binding_name", "#hud_text_background_alpha"},
                                       {"binding_name_override", "#alpha"}}})}};
}

json groupSlot(Column column, int slot)
{
    constexpr const char* kWhite = "$generic_button_text_color";
    constexpr const char* kText = "$tab_unchecked_text_color";
    const bool left = column == Column::Left;
    const char* anchor = left ? "top_left" : "top_right";
    const auto name = slotName(column, slot).substr(1);
    const auto titleName = name + "_title_label";
    const auto titleBarName = name + "_title_bar";
    const auto titleBinding = textBindName(column, slot, SlotText::Title);
    const auto shown = [&](SlotFlag flag) { return alwaysGlobalVisible(boolBindName(column, slot, flag)); };

    auto title = boundLabel(titleBinding, kWhite);
    title["offset"] = {4, 1};
    title["anchor_from"] = title["anchor_to"] = "top_left";
    auto titleBar = background("$sidebar_bg_color", {"100%sm", "100%c"});
    titleBar["bindings"].push_back(shown(SlotFlag::Title));
    titleBar["controls"] = json::array({named(titleName, title)});

    auto names = boundLabel(textBindName(column, slot, SlotText::Names), kText);
    names["text_alignment"] = "right";
    const json facts = {{"type", "stack_panel"}, {"orientation", "horizontal"}, {"size", {"100%c", "100%cm"}},
                        {"bindings", json::array({shown(SlotFlag::Facts)})},
                        {"controls", json::array({
                            named("names_label", names),
                            named("spacer", {{"type", "panel"}, {"size", {3, 0}}}),
                            named("values_label", boundLabel(textBindName(column, slot, SlotText::Values),
                                                           "$realms_neutral_dimmer_text_color"))})}};
    const json gap = {{"type", "panel"}, {"size", {0, 2}}, {"bindings", json::array({shown(SlotFlag::Gap)})}};
    auto lines = boundLabel(textBindName(column, slot, SlotText::Lines), kText);
    lines["bindings"].push_back(shown(SlotFlag::Lines));

    auto sizerLabel = label("#text", kWhite);
    sizerLabel["alpha"] = 0;
    sizerLabel["bindings"] = json::array({{{"binding_type", "view"}, {"binding_condition", "always_when_visible"},
        {"source_control_name", titleName}, {"source_property_name", titleBinding}, {"target_property_name", "#text"}}});
    const json titleSizer = {{"type", "panel"}, {"size", {"100%c + 3px", 0}},
                             {"bindings", json::array({{{"binding_type", "view"}, {"binding_condition", "always"},
                                {"source_control_name", titleBarName}, {"source_property_name", "#visible"},
                                {"target_property_name", "#visible"}}})},
                             {"controls", json::array({named("title_sizer_label", sizerLabel)})}};
    const json body = {{"type", "stack_panel"}, {"orientation", "vertical"}, {"size", {"100%cm", "100%c"}},
                       {"anchor_from", "top_left"}, {"anchor_to", "top_left"}, {"offset", {1, 1}},
                       {"controls", json::array({named("facts", facts), named("gap", gap),
                                                named("lines_label", lines), named("title_sizer", titleSizer)})}};
    auto bodyBg = background("$coin_screen_callout_bevel_color", {"100%c + 2px", "100%c + 2px"});
    bodyBg["controls"] = json::array({named("body", body)});
    const json inner = {{"type", "stack_panel"}, {"orientation", "vertical"}, {"size", {"100%cm", "100%c"}},
                        {"controls", json::array({named(titleBarName, titleBar), named("body_bg", bodyBg)})}};

    constexpr const char* colors[] = {
        "$generic_button_text_color", "$gamepad_y_button_text_color", "$boss_health_bar_color",
        "$alert_label_background_color", "$b_color_format", "$6_color_format", "$material_quartz_color",
        "$gamepad_a_button_text_color", "$gamepad_b_button_text_color", "$a_color_format",
    };
    static_assert(std::size(colors) == kAccentCount);
    json accents = json::array();
    for (int i = 0; i < kAccentCount; ++i) {
        accents.push_back(named("accent_" + std::to_string(i),
            {{"type", "image"}, {"texture", "textures/ui/White"}, {"color", colors[i]}, {"size", {"100%", "100%"}},
             {"bindings", json::array({shown(accentFlag(i))})}}));
    }
    const json accent = {{"type", "panel"}, {"size", {1, "100%sm"}}, {"offset", {left ? -2 : 2, 0}},
                         {"anchor_from", anchor}, {"anchor_to", anchor}, {"controls", std::move(accents)}};
    const json box = {{"type", "panel"}, {"size", {"100%cm", "100%cm"}}, {"anchor_from", anchor}, {"anchor_to", anchor},
                      {"controls", json::array({named("inner", inner), named("accent", accent)})}};
    const json boxRow = {{"type", "panel"}, {"size", {"100%", "100%cm"}}, {"controls", json::array({named("box", box)})}};
    const json stack = {{"type", "stack_panel"}, {"orientation", "vertical"}, {"size", {"100%", "100%c"}},
                        {"controls", json::array({named("box_row", boxRow), named("spacer", {{"type", "panel"}, {"size", {"100%", 7}}})})}};
    return named(name, {{"type", "panel"}, {"size", {"100%", "100%c"}},
                        {"bindings", json::array({shown(SlotFlag::Visible)})},
                        {"controls", json::array({named("slot_stack", stack)})}});
}

json column(Column side)
{
    json controls = json::array();
    for (int slot = 0; slot < kSlotsPerColumn; ++slot) controls.push_back(groupSlot(side, slot));
    const bool left = side == Column::Left;
    return {{"type", "stack_panel"}, {"orientation", "vertical"},
            {"anchor_from", left ? "top_left" : "top_right"}, {"anchor_to", left ? "top_left" : "top_right"},
            {"offset", {left ? 2 : -2, 1}}, {"size", {"50%", "100%"}}, {"controls", std::move(controls)}};
}

}

std::string layoutJson()
{
    const json root = {{"type", "panel"}, {"size", {"100%", "100%"}}, {"layer", 1},
                       {"bindings", json::array({{{"binding_name", "#hud_visible"},
                                                   {"binding_name_override", "#visible"},
                                                   {"binding_type", "global"}}})},
                       {"controls", json::array({named("tk_f3_left", column(Column::Left)),
                                                 named("tk_f3_right", column(Column::Right))})}};
    return json::array({named("tk_f3", root)}).dump();
}

namespace {
json alwaysGlobalVisible(const std::string& bindingName)
{
    return {{"binding_name", bindingName},
            {"binding_name_override", "#visible"},
            {"binding_condition", "always"},
            {"binding_type", "global"}};
}
}

std::string hideBindingJson(const char* vanillaVisible, const char* hideBind)
{
    const json collectVanilla = {{"binding_name", vanillaVisible},
                                 {"binding_condition", "always"},
                                 {"binding_type", "global"}};
    const json collectHide = {{"binding_name", hideBind}, {"binding_condition", "always"}, {"binding_type", "global"}};
    const std::string expression = std::string("(") + vanillaVisible + " and (not " + hideBind + "))";
    const json apply = {{"binding_type", "view"},
                        {"source_property_name", expression},
                        {"target_property_name", "#visible"}};
    const json alpha = {{"binding_name", "#hud_text_background_alpha"}, {"binding_name_override", "#alpha"}};
    return json::array({collectVanilla, collectHide, apply, alpha}).dump();
}

std::string chatPanelControlsJson()
{
    const json factory = {{"name", "chat_item_factory"},
                          {"max_children_size", 50},
                          {"control_ids", {{"chat_item", "chat_item@hud.chat_grid_item"}}}};
    const json rows = {{"type", "stack_panel"},
                       {"anchor_from", "bottom_left"},
                       {"anchor_to", "bottom_left"},
                       {"factory", factory},
                       {"bindings", json::array({alwaysGlobalVisible(kChatRowsVariable)})}};
    return json::array({named("stack_panel", rows)}).dump();
}

std::string chatRowsDefaultJson()
{
    return json(kBindVanillaChat).dump();
}

std::string chatJson()
{
    const json parentBindings = json::array(
        {{{"binding_name", "#hud_visible"}, {"binding_name_override", "#visible"}, {"binding_type", "global"}},
         {{"binding_name", "#hud_alpha"}, {"binding_name_override", "#alpha"}, {"binding_type", "global"}},
         {{"binding_name", "#hud_propagate_alpha"},
          {"binding_name_override", "#propagateAlpha"},
          {"binding_type", "global"}}});
    const json chat = {{"anchor_from", "bottom_left"},
                       {"anchor_to", "bottom_left"},
                       {"size", {"40%", "100%c"}},
                       {"offset", {0, kChatBottomOffsetY}},
                       {"bindings", json::array({alwaysGlobalVisible(kBindChatBottom)})},
                       {kChatRowsVariable, kBindChatBottom}};
    const json root = {{"type", "panel"},
                       {"size", {"100%", "100%"}},
                       {"layer", 1},
                       {"bindings", parentBindings},
                       {"controls", json::array({named("tk_f3_chat_panel@hud.chat_panel", chat)})}};
    return json::array({named("tk_f3_chat", root)}).dump();
}

std::string pausedJson()
{
    const json label = {{"type", "label"},
                        {"text", "pauseScreen.title"},
                        {"shadow", true},
                        {"anchor_from", "top_middle"},
                        {"anchor_to", "top_middle"},
                        {"offset", {0, kGamePausedOffsetY}},
                        {"layer", 2}};
    const json root = {{"type", "panel"},
                       {"size", {"100%", "100%"}},
                       {"layer", 3},
                       {"bindings", json::array({alwaysGlobalVisible(kBindGamePaused)})},
                       {"controls", json::array({named("tk_f3_paused_label", label)})}};
    return json::array({named("tk_f3_paused", root)}).dump();
}

std::string pauseWheelHideJson()
{
    return json::array({alwaysGlobalVisible(std::string("(not ") + kBindPauseWheel + ")")}).dump();
}

}
