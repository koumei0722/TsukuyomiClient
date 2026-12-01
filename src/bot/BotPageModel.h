#pragma once
#include "core/Json.h"
#include "core/DisplayText.h"
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace tsukuyomi::bot::page {
struct Bot {
    std::string name, host, state, mode;
    int sub = 0;
    bool targetKnown = true, controlling = false, waiting = false, canAct = false, spawned = false, invincible = false;
    std::array<float, 3> feet{};
    std::string task;
};
struct Account { std::string name; bool active = false; };
struct Host { std::string name; bool user = false; std::array<bool, 3> occupied{}; };
struct Skin { std::string name, pack, spec; };
struct Message { std::uint64_t id = 0; std::string line; bool error = false; };
struct Preview { std::string key, label, image, error; bool pending = false; };
enum class AssignKind { Current, Main, Sub, Name };
struct State {
    bool connected = false, busy = false, loginBusy = false;
    std::string controlling, gamertag;
    std::vector<Bot> bots;
    std::vector<Account> accounts;
    std::vector<Host> hosts;
    std::vector<Skin> skins;
    std::vector<std::string> players;
    std::string currentSkin, mainSkin, subSkin;
    std::map<std::string, std::string> namedSkins;
    std::vector<Message> messages;
    Preview preview;
};
struct ActionInputs {
    std::string walkMode = "path", face = "up";
    std::array<std::string, 3> walk{"~", "~", "~"}, block{"~", "~", "~"};
    std::array<std::string, 3> loader{"~", "~", "~"};
    std::string loaderItem, recipe = "1";
    bool loaderLeaveOne = false, craftLeaveOne = false;
    bool operator==(const ActionInputs&) const = default;
};
struct Draft {
    std::string selected, joinMode = "default", saveAs;
    AssignKind assignKind = AssignKind::Current;
    std::string assignTarget, removeName;
    std::string message;
    std::uint64_t removeAt = 0;
    std::string server;
    std::map<std::string, std::map<std::string, ActionInputs>> actions;
};
ActionInputs& inputs(Draft&);
tsukuyomi::Json actionsToJson(const Draft&);
bool actionsFromJson(Draft&, const tsukuyomi::Json&);
struct Intent {
    enum class Kind { None, Bot, Skin, BotAfterClose, Here, LookedAt, Assign, ListSkins, Say, Preview };
    Kind kind = Kind::None;
    std::vector<std::string> args;
    std::string tab;
    AssignKind assignKind = AssignKind::Current;
    std::string name, spec;
    int sub = 0;
    std::string text;
};
Intent applyAction(Draft&, const State&, std::string_view action, std::uint64_t now);
tsukuyomi::Json buildPage(const State&, Draft&, std::string& tab, bool back, std::uint64_t now, displaytext::Translate translate = nullptr);
tsukuyomi::Json buildSkinPage(const State&, Draft&, std::string& tab, bool back, std::uint64_t now, displaytext::Translate translate = nullptr);
}
