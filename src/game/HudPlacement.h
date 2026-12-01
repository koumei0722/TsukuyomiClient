#pragma once

#include <string>
#include <string_view>

#include "core/Json.h"

namespace tsukuyomi::hudplace {

struct Size {
    float width;
    float height;
};

struct Rect {
    float x;
    float y;
    float width;
    float height;
    bool contains(float px, float py) const;
};

struct Placement {
    int anchor;
    int offsetX;
    int offsetY;
};

Rect rectOf(const Placement& placement, Size box, Size screen);
Placement placementAt(int anchor, float x, float y, Size box, Size screen);
int nearestAnchor(float x, float y, Size box, Size screen);
float settleAxis(float position, float length, float screen);

inline constexpr const char* kBindEditing = "#tk_hud_edit";
inline constexpr const char* kBindEditingAlpha = "#tk_hud_edit_alpha";
inline constexpr int kEditingBoolSlot = 640;
inline constexpr int kEditingFloatSlot = 640;
inline constexpr float kEditingAlpha = 0.35f;
tsukuyomi::Json editFrame(const std::string& name);
std::string hintJson(std::string_view text = "Drag the highlighted parts to move them. Esc to finish.");

}
