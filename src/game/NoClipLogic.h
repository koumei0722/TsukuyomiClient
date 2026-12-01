#pragma once

#include "game/ModText.h"

#include <string>
#include <string_view>
#include <vector>

namespace tsukuyomi::noclip {

struct NoClipRequest {
    enum class Kind { Show, On, Off } kind = Kind::Show;
    enum class Mode { Default, WhileFlying, Always } mode = Mode::Default;
    std::string target;
};

bool parseNoClipArgs(const std::vector<std::string>& rawArgs, NoClipRequest& out, modtext::Text& error);
bool parseSelfNoClipArgs(const std::vector<std::string>& rawArgs, NoClipRequest& out, modtext::Text& error);

std::string ownStateCommand(bool on, bool onlyWhileFlying);

bool hasName(const std::vector<std::string>& names, std::string_view name);
bool addName(std::vector<std::string>& names, std::string_view name);
bool removeName(std::vector<std::string>& names, std::string_view name);

struct ClipState {
    bool allowed = false;
    long long from = 0;
};
bool stepClip(ClipState& state, bool canFly, bool flying, bool onlyWhileFlying, long long now, long long lead);

}
