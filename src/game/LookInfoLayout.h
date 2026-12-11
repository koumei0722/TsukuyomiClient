#pragma once

#include "core/DisplayText.h"
#include <string>

namespace tsukuyomi::lookinfo {

inline constexpr int kBoxWidth = 220;
inline constexpr int kBoxHeight = 44;
inline constexpr int kIconSize = 18;
inline constexpr int kMobSize = 36;
inline constexpr int kMobWidths[] = {48, 36, 28, 22, 17, 13, 10, 8, 6, 4, 3, 2};
inline constexpr int kMobVariants = static_cast<int>(sizeof(kMobWidths) / sizeof(kMobWidths[0]));
inline constexpr float kMobTarget = 30.0f;
inline constexpr int kMobFoot = 3;
inline constexpr float kPlayerEyeLift = 1.62f;

inline constexpr int kDefaultAnchor = 1;
inline constexpr int kDefaultOffsetX = 0;
inline constexpr int kDefaultOffsetY = 2;
inline constexpr int kOffsetMin = -4000;
inline constexpr int kOffsetMax = 4000;

inline constexpr char kCollection[] = "tk_li_items";
static_assert(sizeof(kCollection) - 1 <= 15);

inline constexpr int kFirstBool = 656, kFirstFloat = 656, kFirstText = 452;
inline constexpr int kVisibleSlot = kFirstBool, kVMidSlot = kFirstBool + 1, kVBottomSlot = kFirstBool + 2;
inline constexpr int kHMidSlot = kFirstBool + 3, kHRightSlot = kFirstBool + 4;
inline constexpr int kAlignSlot = kFirstBool + 5;
inline constexpr int kIconSlot = kFirstBool + 8;
inline constexpr int kIdSlot = kFirstBool + 10, kCategorySlot = kFirstBool + 11, kHealthSlot = kFirstBool + 12;
inline constexpr int kExtraSlot = kFirstBool + 13;
inline constexpr int kMobVariantSlot = kFirstBool + 14;
inline constexpr int kMobPlayerSlot = kMobVariantSlot + kMobVariants;
inline constexpr int kMobOtherSlot = kMobPlayerSlot + 1;
inline constexpr int kBoolCount = 16 + kMobVariants;
inline constexpr int kOffsetXSlot = kFirstFloat, kOffsetYSlot = kFirstFloat + 1;
inline constexpr int kFloatCount = 2;
inline constexpr int kNameText = kFirstText, kIdText = kFirstText + 1, kCategoryText = kFirstText + 2;
inline constexpr int kHealthText = kFirstText + 3, kEntityIdText = kFirstText + 4, kExtraText = kFirstText + 5;
inline constexpr int kTextCount = 6;

inline constexpr const char* kBindVisible = "#tk_li_visible";
inline constexpr const char* kBindVMid = "#tk_li_v_mid";
inline constexpr const char* kBindVBottom = "#tk_li_v_bottom";
inline constexpr const char* kBindHMid = "#tk_li_h_mid";
inline constexpr const char* kBindHRight = "#tk_li_h_right";
inline constexpr const char* kBindX = "#tk_li_x";
inline constexpr const char* kBindY = "#tk_li_y";
inline constexpr const char* kBindAlign[3] = {"#tk_li_al", "#tk_li_ac", "#tk_li_ar"};
inline constexpr const char* kBindIcon = "#tk_li_icon";
inline constexpr const char* kBindShowId = "#tk_li_sid";
inline constexpr const char* kBindShowCategory = "#tk_li_scat";
inline constexpr const char* kBindShowHealth = "#tk_li_shp";
inline constexpr const char* kBindShowExtra = "#tk_li_sex";
inline constexpr const char* kBindName = "#tk_li_name";
inline constexpr const char* kBindId = "#tk_li_id";
inline constexpr const char* kBindCategory = "#tk_li_cat";
inline constexpr const char* kBindHealth = "#tk_li_hp";
inline constexpr const char* kBindEntityId = "#tk_li_eid";
inline constexpr const char* kBindExtra = "#tk_li_ex";

std::string mobVariantBinding(int variant);
inline constexpr const char* kBindMobPlayer = "#tk_li_mp";
inline constexpr const char* kBindMobOther = "#tk_li_mo";
int mobOffsetY(int width, bool player);

std::string layoutJson();

std::string prettyName(const std::string& id);
std::string withNamespace(const std::string& id);
std::string entityNameKey(const std::string& id);
const char* categoryKey(int category);
displaytext::Literal categoryLabel(int category);
std::string healthText(float current, float maximum);
int mobVariant(float width, float height);

}
