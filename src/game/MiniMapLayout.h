#pragma once

#include <string>

#include "game/MiniMapLogic.h"

namespace tsukuyomi::minimap {

inline constexpr int kMapSize = 100;
inline constexpr int kBorder = 2;
inline constexpr int kBoxSize = kMapSize + kBorder * 2;
inline constexpr int kMarkerSize = 12;

inline constexpr int kFirstBool = 512, kFirstFloat = 512, kFirstText = 384;
inline constexpr int kVisibleSlot = kFirstBool, kVMidSlot = kFirstBool + 1, kVBottomSlot = kFirstBool + 2;
inline constexpr int kHMidSlot = kFirstBool + 3, kHRightSlot = kFirstBool + 4;
inline constexpr int kMarkerVisibleSlot = kFirstBool + 5;
inline constexpr int kOffsetXSlot = kFirstFloat, kOffsetYSlot = kFirstFloat + 1;
inline constexpr int kMarkerXSlot = kFirstFloat + 2, kMarkerYSlot = kMarkerXSlot + kMaxMarkers;
inline constexpr int kMapTextSlot = kFirstText, kSelfTextSlot = kFirstText + 1, kMarkerTextSlot = kFirstText + 2;

inline constexpr const char* kBindVisible = "#tk_mm_visible";
inline constexpr const char* kBindVMid = "#tk_mm_v_mid";
inline constexpr const char* kBindVBottom = "#tk_mm_v_bottom";
inline constexpr const char* kBindHMid = "#tk_mm_h_mid";
inline constexpr const char* kBindHRight = "#tk_mm_h_right";
inline constexpr const char* kBindX = "#tk_mm_x";
inline constexpr const char* kBindY = "#tk_mm_y";
inline constexpr const char* kBindMap = "#tk_mm_map";
inline constexpr const char* kBindSelf = "#tk_mm_self";

std::string markerBinding(char kind, int index);
std::string layoutJson();

}
