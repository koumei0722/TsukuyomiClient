#include "game/HudPlacement.h"

#include <algorithm>
#include <cmath>

namespace tsukuyomi::hudplace {
namespace {

using json = tsukuyomi::Json;

constexpr float kSnapDistance = 4.0f;

float originOf(int position, float length, float screen)
{
    return position == 0 ? 0.0f : position == 1 ? (screen - length) / 2.0f : screen - length;
}

int thirdOf(float position, float length, float screen)
{
    const float center = position + length / 2.0f;
    return center < screen / 3.0f ? 0 : center < screen * 2.0f / 3.0f ? 1 : 2;
}

json visibleWhileEditing()
{
    return {{"binding_name", kBindEditing}, {"binding_name_override", "#visible"}, {"binding_condition", "always"}};
}

}

bool Rect::contains(float px, float py) const
{
    return px >= x && px < x + width && py >= y && py < y + height;
}

Rect rectOf(const Placement& placement, Size box, Size screen)
{
    return {originOf(placement.anchor % 3, box.width, screen.width) + static_cast<float>(placement.offsetX),
            originOf(placement.anchor / 3, box.height, screen.height) + static_cast<float>(placement.offsetY),
            box.width, box.height};
}

Placement placementAt(int anchor, float x, float y, Size box, Size screen)
{
    return {anchor, static_cast<int>(std::lround(x - originOf(anchor % 3, box.width, screen.width))),
            static_cast<int>(std::lround(y - originOf(anchor / 3, box.height, screen.height)))};
}

int nearestAnchor(float x, float y, Size box, Size screen)
{
    return thirdOf(y, box.height, screen.height) * 3 + thirdOf(x, box.width, screen.width);
}

float settleAxis(float position, float length, float screen)
{
    const float last = std::max(screen - length, 0.0f);
    const float inside = std::clamp(position, 0.0f, last);
    if (inside <= kSnapDistance) return 0.0f;
    if (last - inside <= kSnapDistance) return last;
    if (std::fabs(inside - last / 2.0f) <= kSnapDistance) return last / 2.0f;
    return inside;
}

json editFrame(const std::string& name)
{
    return json::object({{name, {{"type", "image"},
                                 {"texture", "textures/ui/white_background"},
                                 {"keep_ratio", false},
                                 {"size", {"100%", "100%"}},
                                 {"layer", 40},
                                 {"bindings", json::array({visibleWhileEditing(),
                                                           {{"binding_name", kBindEditingAlpha},
                                                            {"binding_name_override", "#alpha"},
                                                            {"binding_condition", "always"}}})}}}});
}

std::string hintJson(std::string_view text)
{
    const json hint = {{"type", "label"},
                       {"anchor_from", "top_middle"},
                       {"anchor_to", "top_middle"},
                       {"offset", {0, 6}},
                       {"layer", 41},
                       {"shadow", true},
                       {"text", std::string(text)},
                       {"bindings", json::array({visibleWhileEditing()})}};
    return json::array({json::object({{"tk_hud_edit_hint", hint}})}).dump();
}

}
