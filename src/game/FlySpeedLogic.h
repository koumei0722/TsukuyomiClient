#pragma once

#include "game/ModText.h"

#include <string>
#include <string_view>
#include <vector>

namespace tsukuyomi::flyspeed {
struct FlySpeedRequest {
    enum class Kind { Show, Set, Reset } kind = Kind::Show;
    std::string target;
    float horizontal = 0.05f, vertical = 1.0f;
    bool hasVertical = false;
};
bool parseFlySpeedArgs(const std::vector<std::string>& rawArgs, FlySpeedRequest& out, modtext::Text& error);
bool parsePlayerName(std::string_view token, std::string& out, modtext::Text& error);
bool equalNames(std::string_view a, std::string_view b);
int matchPlayerName(const std::vector<std::string>& names, std::string_view query);
std::string formatSpeed(float value);
}
