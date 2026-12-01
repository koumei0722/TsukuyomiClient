#include "game/NoClipLogic.h"

#include "game/FlySpeedLogic.h"

#include <algorithm>

namespace tsukuyomi::noclip {

namespace {

bool stateWord(const std::string& value, NoClipRequest::Kind& kind)
{
    if (flyspeed::equalNames(value, "on") || flyspeed::equalNames(value, "true")) {
        kind = NoClipRequest::Kind::On;
        return true;
    }
    if (flyspeed::equalNames(value, "off") || flyspeed::equalNames(value, "false")) {
        kind = NoClipRequest::Kind::Off;
        return true;
    }
    return false;
}

bool parseState(const std::vector<std::string>& words, std::size_t at, NoClipRequest& out, modtext::Text& error)
{
    if (at >= words.size()) return true;
    if (!stateWord(words[at], out.kind)) {
        error = {"tsukuyomi.cmd.noclip.useOrOff", "Use on or off"};
        return false;
    }
    if (at + 1 >= words.size()) return true;
    const std::string& mode = words[at + 1];
    if (out.kind != NoClipRequest::Kind::On) {
        error = {"tsukuyomi.cmd.noclip.flyingAlwaysComesOnlyAfter", "flying / always comes only after on"};
        return false;
    }
    if (flyspeed::equalNames(mode, "flying")) {
        out.mode = NoClipRequest::Mode::WhileFlying;
    } else if (flyspeed::equalNames(mode, "always")) {
        out.mode = NoClipRequest::Mode::Always;
    } else {
        error = {"tsukuyomi.cmd.noclip.useFlyingOnlyWhileFlying", "Use flying (only while flying) or always"};
        return false;
    }
    return true;
}

}

bool parseNoClipArgs(const std::vector<std::string>& rawArgs, NoClipRequest& out, modtext::Text& error)
{
    error = {};
    out = {};
    if (rawArgs.empty()) return true;
    if (rawArgs.size() > 3) {
        error = {"tsukuyomi.cmd.noclip.playerOffFlyingAlways", "Usage: /tk noclip [<player> [on|off [flying|always]]]"};
        return false;
    }
    if (!flyspeed::parsePlayerName(rawArgs[0], out.target, error)) return false;
    return parseState(rawArgs, 1, out, error);
}

bool parseSelfNoClipArgs(const std::vector<std::string>& rawArgs, NoClipRequest& out, modtext::Text& error)
{
    error = {};
    out = {};
    std::size_t at = 0;
    NoClipRequest::Kind ignored{};
    if (!rawArgs.empty() && !stateWord(rawArgs[0], ignored)) {
        if (!flyspeed::parsePlayerName(rawArgs[0], out.target, error)) return false;
        at = 1;
    }
    if (rawArgs.size() > at + 2) {
        error = {"tsukuyomi.cmd.noclip.offFlyingAlways", "Usage: /tk noclip [on|off [flying|always]]"};
        return false;
    }
    return parseState(rawArgs, at, out, error);
}

std::string ownStateCommand(bool on, bool onlyWhileFlying)
{
    if (!on) return "/tk noclip @s off";
    return onlyWhileFlying ? "/tk noclip @s on flying" : "/tk noclip @s on always";
}

bool hasName(const std::vector<std::string>& names, std::string_view name)
{
    return std::any_of(names.begin(), names.end(), [&](const std::string& n) { return flyspeed::equalNames(n, name); });
}

bool addName(std::vector<std::string>& names, std::string_view name)
{
    if (name.empty() || hasName(names, name)) return false;
    names.emplace_back(name);
    return true;
}

bool removeName(std::vector<std::string>& names, std::string_view name)
{
    const auto before = names.size();
    std::erase_if(names, [&](const std::string& n) { return flyspeed::equalNames(n, name); });
    return names.size() != before;
}

bool stepClip(ClipState& state, bool canFly, bool flying, bool onlyWhileFlying, long long now, long long lead)
{
    const bool allowed = canFly && (flying || !onlyWhileFlying);
    if (allowed && !state.allowed) {
        state.from = now + lead;
    }
    state.allowed = allowed;
    return allowed && now >= state.from;
}

}
