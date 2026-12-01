#pragma once

#include <string>
#include "core/DisplayText.h"
#include <string_view>

namespace tsukuyomi::beehivetooltip {

bool isHive(std::string_view id);

inline constexpr int kMaxHoney = 5;
std::string lines(int honey, int bees, displaytext::Translate translate = nullptr);

}
