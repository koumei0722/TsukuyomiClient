#include "bot/BotPageModel.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <utility>

namespace tsukuyomi::bot::page {
namespace {
using json = tsukuyomi::Json;
std::string lower(std::string value)
{
    for (auto& c : value) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return value;
}
std::string quote(const std::string& value) { return json(value).dump(-1, ' ', false, json::error_handler_t::replace); }
std::string target(const Bot& b) { return std::to_string(b.sub) + ":" + b.host; }
const Bot* selected(Draft& d, const State& s)
{
    const auto it = std::find_if(s.bots.begin(), s.bots.end(), [&](const Bot& b) { return b.name == d.selected; });
    if (it != s.bots.end()) return &*it;
    d.selected.clear(); return nullptr;
}
void expire(Draft& d, std::uint64_t now)
{
    if (!d.removeName.empty() && now - d.removeAt >= 5000) d.removeName.clear();
}
json button(std::string label, std::string action, bool sel = false, bool dis = false, const char* color = "")
{
    return {{"l", label}, {"x", action}, {"sel", sel}, {"dis", dis}, {"c", color}};
}
}

Intent applyAction(Draft& d, const State& s, std::string_view action, std::uint64_t now)
{
    expire(d, now);
    const auto* chosen = selected(d, s);
    const auto split = action.find(':');
    const std::string verb(action.substr(0, split));
    const std::string arg(split == action.npos ? std::string_view{} : action.substr(split + 1));
    Intent out;
    const auto bot = [&](std::vector<std::string> args, bool close = false) {
        Intent result; result.kind = close ? Intent::Kind::BotAfterClose : Intent::Kind::Bot; result.args = std::move(args); return result;
    };
    const auto in = [&]() -> ActionInputs& { return inputs(d); };
    if (verb == "mode" && (arg == "default" || arg == "invincible" || arg == "replay")) d.joinMode = arg;
    else if (verb == "path" && (arg == "path" || arg == "straight")) in().walkMode = arg;
    else if (verb == "face" && (arg == "down" || arg == "up" || arg == "north" || arg == "south" || arg == "west" || arg == "east")) in().face = arg;
    else if (verb == "saveas") d.saveAs = arg;
    else if (verb == "say.text") d.message = arg;
    else if (verb == "say") {
        if (!chosen || !chosen->targetKnown || chosen->controlling || chosen->waiting || s.busy) return out;
        if (d.message.find_first_not_of(" \t") == std::string::npos) return out;
        out.kind = Intent::Kind::Say; out.name = chosen->host; out.sub = chosen->sub; out.text = std::exchange(d.message, {});
    }
    else if (verb == "loader.item") in().loaderItem = lower(arg);
    else if (verb == "craft.recipe") in().recipe = arg;
    else if (verb == "loader.leaveone") in().loaderLeaveOne = !in().loaderLeaveOne;
    else if (verb == "craft.leaveone") in().craftLeaveOne = !in().craftLeaveOne;
    else if (verb == "walk.x" || verb == "walk.y" || verb == "walk.z" || verb == "block.x" || verb == "block.y" || verb == "block.z"
             || verb == "loader.x" || verb == "loader.y" || verb == "loader.z") {
        auto& coords = verb.starts_with("walk.") ? in().walk : verb.starts_with("loader.") ? in().loader : in().block;
        coords[static_cast<std::size_t>(verb.back() - 'x')] = lower(arg);
    } else if (verb == "assign") {
        if (arg == "current") { d.assignKind = AssignKind::Current; d.assignTarget.clear(); }
        else if (arg == "main") { d.assignKind = AssignKind::Main; d.assignTarget.clear(); }
        else if (arg == "sub") { d.assignKind = AssignKind::Sub; d.assignTarget.clear(); }
        else if (arg.starts_with("name:")) { d.assignKind = AssignKind::Name; d.assignTarget = arg.substr(5); }
    } else if (verb == "skin.use") {
        if (!arg.empty() && std::none_of(s.skins.begin(), s.skins.end(), [&](const Skin& skin) { return skin.spec == arg; })) return out;
        out.kind = Intent::Kind::Assign; out.assignKind = d.assignKind; out.name = d.assignTarget; out.spec = arg;
    } else if (verb == "preview") {
        if (std::none_of(s.skins.begin(), s.skins.end(), [&](const Skin& skin) { return skin.spec == arg; })) return out;
        out.kind = Intent::Kind::Preview; out.spec = arg;
    } else if (verb == "preview.player") {
        if (std::find(s.players.begin(), s.players.end(), arg) == s.players.end()) return out;
        out.kind = Intent::Kind::Preview; out.name = arg;
    } else if (verb == "reload") { out.kind = Intent::Kind::Skin; out.args = {"reload"}; }
    else if (verb == "steal" && std::find(s.players.begin(), s.players.end(), arg) != s.players.end()) {
        out.kind = Intent::Kind::Skin; out.args = {"steal", quote(arg)}; if (!d.saveAs.empty()) out.args.push_back(quote(d.saveAs));
    } else if (verb == "remove") {
        if (std::none_of(s.accounts.begin(), s.accounts.end(), [&](const Account& a) { return a.name == arg; })) return out;
        if (d.removeName == arg) { d.removeName.clear(); return bot({"logout", quote(arg)}); }
        d.removeName = arg; d.removeAt = now;
    } else if (verb == "login" && !s.loginBusy) return bot({"login"});
    else if (verb == "back" && !s.busy && !s.controlling.empty()) return bot({"switch"}, true);
    else if (verb == "leaveall" && !s.busy && s.controlling.empty() && !s.bots.empty()) return bot({"leaveall"});
    else if (verb == "join" && !s.busy && s.connected) {
        const auto colon = arg.find(':'); int sub = -1;
        if (colon == arg.npos) return out;
        const auto n = std::from_chars(arg.data(), arg.data() + colon, sub);
        if (n.ec != std::errc{} || n.ptr != arg.data() + colon || sub < 0 || sub > 3) return out;
        const auto host = arg.substr(colon + 1);
        if (sub == 0) {
            if (std::none_of(s.accounts.begin(), s.accounts.end(), [&](const Account& a) { return a.name == host && !a.active; })) return out;
        } else if (std::none_of(s.hosts.begin(), s.hosts.end(), [&](const Host& h) { return h.name == host && !h.occupied[static_cast<std::size_t>(sub - 1)]; })) return out;
        return bot({"join", quote(host), std::to_string(sub), d.joinMode});
    } else if (verb == "select" || verb == "actions" || verb == "switch" || verb == "inventory" || verb == "enderchest" || verb == "leave") {
        const auto it = std::find_if(s.bots.begin(), s.bots.end(), [&](const Bot& b) { return target(b) == arg; });
        if (it == s.bots.end()) return out;
        if (verb == "select" || verb == "actions") { if (verb == "actions" && (s.busy || it->waiting)) return out; d.selected = it->name; if (verb == "actions") out.tab = "control"; return out; }
        const bool screen = verb == "inventory" || verb == "enderchest";
        if (s.busy || !it->targetKnown || (screen && !it->canAct) || ((verb == "switch" || verb == "leave") && it->controlling)
            || (it->waiting && verb != "leave")) return out;
        return bot({verb, quote(it->host), std::to_string(it->sub)}, verb == "switch" || screen);
    } else if (verb == "here") { if (!s.busy && chosen && chosen->canAct && chosen->targetKnown) out.kind = Intent::Kind::Here; }
    else if (verb == "lookedat") { if (chosen) out.kind = Intent::Kind::LookedAt; }
    else if (chosen && chosen->canAct && chosen->targetKnown && !s.busy) {
        std::vector<std::string> args;
        if (verb == "follow") args = {"walk", quote(chosen->host), std::to_string(chosen->sub), "follow"};
        else if (verb == "stop" || verb == "eat" || verb == "use") args = {verb, quote(chosen->host), std::to_string(chosen->sub)};
        else if (verb == "walk" || verb == "build") {
            args = {verb, quote(chosen->host), std::to_string(chosen->sub)};
            const auto& coords = verb == "walk" ? in().walk : in().block;
            for (const auto& value : coords) args.push_back(lower(value));
            args.push_back(verb == "walk" ? in().walkMode : in().face);
        } else if (verb == "hotbar" && arg.size() == 1 && arg[0] >= '1' && arg[0] <= '9') args = {"hotbar", quote(chosen->host), std::to_string(chosen->sub), arg};
        else if (verb == "loader") {
            args = {"loader", quote(chosen->host), std::to_string(chosen->sub)};
            for (const auto& value : in().loader) args.push_back(lower(value));
            if (in().loaderItem.find_first_not_of(' ') != std::string::npos) args.push_back(quote(in().loaderItem));
            if (in().loaderLeaveOne) args.push_back("leaveone");
        } else if (verb == "craft") {
            const auto& recipe = in().recipe;
            if (recipe.empty() || recipe.size() > 4 || recipe.find_first_not_of("0123456789") != std::string::npos) return out;
            args = {"craft", quote(chosen->host), std::to_string(chosen->sub), recipe};
            if (in().craftLeaveOne) args.push_back("leaveone");
        }
        if (!args.empty()) return bot(std::move(args));
    }
    return out;
}

ActionInputs& inputs(Draft& d) { return d.actions[d.server][d.selected]; }

namespace {
using Coords = std::array<std::string, 3>;
json coordsJson(const Coords& c) { return json::array({c[0], c[1], c[2]}); }
void readCoords(const json& j, const char* key, Coords& out)
{
    const auto it = j.find(key);
    if (it == j.end() || !it->is_array() || it->size() != 3) return;
    Coords c;
    for (std::size_t i = 0; i < 3; ++i) { if (!(*it)[i].is_string()) return; c[i] = (*it)[i].get<std::string>(); }
    out = c;
}
void readString(const json& j, const char* key, std::string& out, std::initializer_list<std::string_view> allowed = {})
{
    const auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return;
    const auto value = it->get<std::string>();
    if (allowed.size() && std::find(allowed.begin(), allowed.end(), value) == allowed.end()) return;
    out = value;
}
void readBool(const json& j, const char* key, bool& out)
{
    const auto it = j.find(key);
    if (it != j.end() && it->is_boolean()) out = it->get<bool>();
}
}

json actionsToJson(const Draft& d)
{
    json servers = json::object();
    const ActionInputs defaults;
    for (const auto& [server, bots] : d.actions) {
        if (server.empty()) continue;
        json byBot = json::object();
        for (const auto& [name, in] : bots) {
            if (name.empty() || in == defaults) continue;
            byBot[name] = {{"walk", coordsJson(in.walk)}, {"walkMode", in.walkMode}, {"block", coordsJson(in.block)}, {"face", in.face},
                           {"loader", coordsJson(in.loader)}, {"loaderItem", in.loaderItem}, {"loaderLeaveOne", in.loaderLeaveOne},
                           {"recipe", in.recipe}, {"craftLeaveOne", in.craftLeaveOne}};
        }
        if (!byBot.empty()) servers[server] = std::move(byBot);
    }
    return {{"servers", std::move(servers)}};
}
bool actionsFromJson(Draft& d, const json& j)
{
    if (!j.is_object()) return false;
    const auto servers = j.find("servers");
    if (servers == j.end() || !servers->is_object()) return false;
    for (const auto& [server, bots] : servers->items()) {
        if (server.empty() || !bots.is_object()) continue;
        for (const auto& [name, value] : bots.items()) {
            if (name.empty() || !value.is_object()) continue;
            ActionInputs in;
            readCoords(value, "walk", in.walk); readCoords(value, "block", in.block); readCoords(value, "loader", in.loader);
            readString(value, "walkMode", in.walkMode, {"path", "straight"});
            readString(value, "face", in.face, {"down", "up", "north", "south", "west", "east"});
            readString(value, "loaderItem", in.loaderItem); readString(value, "recipe", in.recipe);
            readBool(value, "loaderLeaveOne", in.loaderLeaveOne); readBool(value, "craftLeaveOne", in.craftLeaveOne);
            d.actions[server][name] = std::move(in);
        }
    }
    return true;
}

namespace {
json build(const State& s, Draft& d, std::string& tab, bool back, std::uint64_t now, bool skinPage, displaytext::Translate translate)
{
    const auto tr = [skinPage, translate](std::string_view id, std::string_view english, const std::vector<std::string>& params = {}) {
        const std::string prefix = skinPage ? "tsukuyomi.page.skin." : "tsukuyomi.page.bot.";
        return displaytext::show(translate, prefix + std::string(id), english, params);
    };
    const auto botState = [&](std::string_view state) -> std::string {
        constexpr displaytext::Literal states[] = {
            {"tsukuyomi.page.bot.stateIdle", "Idle"},
            {"tsukuyomi.page.bot.statePreparing", "Preparing"},
            {"tsukuyomi.page.bot.stateLoggingIn", "LoggingIn"},
            {"tsukuyomi.page.bot.stateSpawning", "Spawning"},
            {"tsukuyomi.page.bot.stateSpawned", "Spawned"},
            {"tsukuyomi.page.bot.stateDisconnected", "Disconnected"},
            {"tsukuyomi.page.bot.stateUnknown", "Unknown"},
            {"tsukuyomi.page.bot.stateControlling", "controlling"},
        };
        for (const auto& [key, english] : states) if (state == english) return displaytext::show(translate, key, english);
        return std::string(state);
    };
    expire(d, now); const auto* chosen = selected(d, s);
    struct Choice {
        const char* id;
        displaytext::Literal label;
    };
    json tabs = json::array();
    if (skinPage) tabs.push_back({{"id", "skins"}, {"l", tr("skins", "Skins")}});
    else {
        constexpr Choice kTabs[] = {
            {"bots", {"tsukuyomi.page.bot.bots", "Bots"}},
            {"accounts", {"tsukuyomi.page.bot.accounts", "Accounts"}},
            {"control", {"tsukuyomi.page.bot.control", "Actions"}},
            {"log", {"tsukuyomi.page.bot.log", "Messages"}},
        };
        for (const auto& [id, label] : kTabs)
            tabs.push_back({{"id", id}, {"l", displaytext::show(translate, label.key, label.english)}});
    }
    if (std::none_of(tabs.begin(), tabs.end(), [&](const json& t) { return t["id"] == tab; })) tab = tabs[0]["id"];
    json rows = json::array();
    const auto add = [&](std::string key, json row) { row["key"] = key; rows.push_back(std::move(row)); };
    const auto text = [&](std::string key, std::string label, bool error = false) { add(key, {{"k", "t"}, {"l", label}, {"c", error ? "red" : ""}}); };
    const auto heading = [&](const char* key, std::string label) { add(key, {{"k", "h"}, {"l", label}}); };
    const auto buttons = [&](std::string key, json items, bool wrap = false) { add(key, {{"k", "btns"}, {"items", items}, {"wrap", wrap}}); };
    const auto one = [&](std::string key, json b) { auto a = json::array(); a.push_back(std::move(b)); buttons(key, std::move(a)); };
    const auto row = [&](std::string key, std::string label, std::string sub, json btns) { add(key, {{"k", "row"}, {"l", label}, {"s", sub}, {"btns", btns}}); };
    text("last", s.messages.empty() ? " " : s.messages.back().line, !s.messages.empty() && s.messages.back().error);
    if (tab == "bots") {
        if (!s.controlling.empty()) {
            text("controlling", tr("youAreControlling", "You are controlling %s", {s.controlling}));
            one("back", button(tr("backToAccount", "Back to my account"), "back:", false, s.busy));
        }
        for (const auto& b : s.bots) {
            std::string sub = b.waiting ? tr("waitingToRejoin", "waiting to rejoin") : botState(b.state);
            if (!b.waiting) {
                const auto append = [&](const std::string& part) { if (!part.empty()) sub += (sub.empty() ? "" : " | ") + part; };
                append(b.sub == 0 ? tr("ownConnection", "own connection") : tr("seatOf", "seat %s of %s", {std::to_string(b.sub), b.host})); append(b.mode == "replay" ? tr("modeReplay", "replay") :
                       b.mode == "invincible" ? tr("modeInvincible", "invincible") : b.mode);
                if (b.spawned) append(std::format("{:.1f}, {:.1f}, {:.1f}", b.feet[0], b.feet[1], b.feet[2]));
            }
            const auto t = target(b); const bool dis = s.busy || !b.targetKnown;
            auto btns = json::array();
            btns.push_back(button(b.controlling ? tr("controllingButton", "Controlling") : tr("controlButton", "Control"), "switch:" + t, b.controlling, dis || b.controlling || b.waiting));
            btns.push_back(button(tr("inventory", "Inventory"), "inventory:" + t, false, dis || !b.canAct || b.waiting));
            btns.push_back(button(tr("control", "Actions"), "actions:" + t, false, s.busy || b.waiting));
            btns.push_back(button(tr("leave", "Leave"), "leave:" + t, false, dis || b.controlling, "red"));
            row("bot." + b.name, b.name, sub, std::move(btns));
        }
        if (s.bots.empty()) text("empty", tr("noActiveBots", "No bot is active. Add one from Accounts."));
        else one("leaveall", button(tr("leaveAll", "Leave all"), "leaveall:", false, s.busy || !s.controlling.empty(), "red"));
    } else if (tab == "accounts") {
        heading("joinmode", tr("joinAs", "Join as")); auto modes = json::array();
        constexpr Choice kJoinModes[] = {
            {"default", {"tsukuyomi.page.bot.default", "Default"}},
            {"invincible", {"tsukuyomi.page.bot.invincible", "Invincible"}},
            {"replay", {"tsukuyomi.page.bot.replay", "Replay"}},
        };
        for (const auto& [id, label] : kJoinModes)
            modes.push_back(button(displaytext::show(translate, label.key, label.english), "mode:" + std::string(id), d.joinMode == id));
        buttons("modes", std::move(modes));
        if (!s.connected) text("world", tr("joinWorldFirst", "Join a world first"));
        heading("accounts", tr("accountCount", "Accounts (%s)", {std::to_string(s.accounts.size())}));
        for (const auto& a : s.accounts) {
            auto btns = json::array(); btns.push_back(button(tr("join", "Join"), "join:0:" + a.name, false, s.busy || !s.connected || a.active));
            btns.push_back(button(d.removeName == a.name ? tr("removeConfirm", "Remove: sure?") : tr("remove", "Remove"), "remove:" + a.name, false, false, "red"));
            row("account." + a.name, a.name, a.active ? tr("active", "active") : tr("notJoined", "not joined"), std::move(btns));
        }
        one("login", button(s.loginBusy ? tr("waitingSignIn", "Waiting for sign-in...") : tr("addAccount", "+ Add account"), "login:", false, s.loginBusy));
        heading("seats", tr("seats", "Seats"));
        if (s.gamertag.empty()) text("unknown", tr("seatsNeedInjection", "Your account's seats need injecting before entering the world"));
        for (const auto& h : s.hosts) {
            auto btns = json::array();
            for (int i = 0; i < 3; ++i) btns.push_back(button(tr("seatNumber", "Seat %s", {std::to_string(i + 1)}), "join:" + std::to_string(i + 1) + ":" + h.name,
                h.occupied[i], s.busy || !s.connected || h.occupied[i]));
            row("host." + h.name, h.user ? tr("yourAccount", "Your account (%s)", {h.name}) : h.name, "", std::move(btns));
        }
    } else if (tab == "control") {
        heading("bot", displaytext::show(translate, "tsukuyomi.page.bot.title", "Bot")); auto bots = json::array();
        for (const auto& b : s.bots) bots.push_back(button(b.name, "select:" + target(b), d.selected == b.name));
        buttons("select", std::move(bots), true);
        if (!chosen) text("empty", tr("selectBot", "Select a bot"));
        else {
            const bool dis = s.busy || !chosen->canAct || !chosen->targetKnown;
            const auto& in = inputs(d);
            if (!chosen->canAct) text("cannot", tr("cannotAct", "%s cannot act right now (not spawned, dead, or invincible)", {chosen->name}));
            auto actions = json::array();
            constexpr Choice kActions[] = {
                {"follow", {"tsukuyomi.page.bot.follow", "Follow me"}},
                {"stop", {"tsukuyomi.page.bot.stop", "Stop"}},
                {"eat", {"tsukuyomi.page.bot.eat", "Eat"}},
                {"use", {"tsukuyomi.page.bot.use", "Use"}},
            };
            for (const auto& [id, label] : kActions)
                actions.push_back(button(displaytext::show(translate, label.key, label.english), std::string(id) + ":", false, dis));
            actions.push_back(button(tr("inventory", "Inventory"), "inventory:" + target(*chosen), false, dis)); buttons("actions", std::move(actions));
            heading("hotbar", tr("hotbar", "Hotbar")); auto slots = json::array();
            for (int i = 1; i <= 9; ++i) slots.push_back(button(std::to_string(i), "hotbar:" + std::to_string(i), false, dis)); buttons("slots", std::move(slots));
            const auto coords = [&](const char* key, const std::array<std::string, 3>& values) {
                auto items = json::array();
                for (int i = 0; i < 3; ++i) { std::string axis(1, static_cast<char>('x' + i)); items.push_back({{"k", "inp"}, {"key", std::string(key) + "." + axis},
                    {"l", std::string(1, static_cast<char>('X' + i))}, {"v", values[i]}, {"x", std::string(key) + "." + axis}}); }
                add(key, {{"k", "grid"}, {"items", items}});
            };
            heading("walkto", tr("walkTo", "Walk to")); coords("walk", in.walk);
            auto walk = json::array(); walk.push_back(button(tr("herePlayer", "Here (player)"), "here:", false, dis));
            walk.push_back(button(tr("path", "Path"), "path:path", in.walkMode == "path")); walk.push_back(button(tr("straight", "Straight"), "path:straight", in.walkMode == "straight"));
            walk.push_back(button(tr("walk", "Walk"), "walk:", false, dis)); buttons("walking", std::move(walk));
            heading("clickblock", tr("clickBlock", "Click a block")); coords("block", in.block); auto faces = json::array();
            constexpr Choice kFaces[] = {
                {"down", {"tsukuyomi.page.bot.down", "Down"}},
                {"up", {"tsukuyomi.page.bot.up", "Up"}},
                {"north", {"tsukuyomi.page.bot.north", "North"}},
                {"south", {"tsukuyomi.page.bot.south", "South"}},
                {"west", {"tsukuyomi.page.bot.west", "West"}},
                {"east", {"tsukuyomi.page.bot.east", "East"}},
            };
            for (const auto& [id, label] : kFaces)
                faces.push_back(button(displaytext::show(translate, label.key, label.english), "face:" + std::string(id), in.face == id));
            buttons("faces", std::move(faces)); one("click", button(tr("click", "Click"), "build:", false, dis));
            text("task", chosen->task.empty() ? tr("noTask", "Not loading or crafting") : tr("activeTask", "%s (Stop to stop)", {chosen->task}));
            heading("loaderhead", tr("loaderHeading", "Loader (keeps putting items into a container)")); coords("loader", in.loader);
            add("loaderitem", {{"k", "inp"}, {"l", tr("loaderItem", "Item (empty = everything)")}, {"v", in.loaderItem}, {"x", "loader.item"}});
            auto loading = json::array(); loading.push_back(button(tr("lookingAt", "Looking at"), "lookedat:"));
            loading.push_back(button(tr("leaveOne", "Leave 1 each"), "loader.leaveone:", in.loaderLeaveOne));
            loading.push_back(button(tr("startLoader", "Start loader"), "loader:", false, dis)); buttons("loading", std::move(loading));
            heading("crafthead", tr("craftHeading", "Mass craft (ItemScroller recipe; 2x2 if it fits, else a crafting table)"));
            add("recipe", {{"k", "inp"}, {"l", tr("recipe", "Recipe (1-144)")}, {"v", in.recipe}, {"x", "craft.recipe"}});
            auto crafting = json::array(); crafting.push_back(button(tr("leaveOne", "Leave 1 each"), "craft.leaveone:", in.craftLeaveOne));
            crafting.push_back(button(tr("startCrafting", "Start crafting"), "craft:", false, dis)); buttons("crafting", std::move(crafting));
        }
    } else if (tab == "skins") {
        one("reload", button(tr("reload", "Reload"), "reload:")); heading("assignto", tr("assignTo", "Assign to")); auto targets = json::array();
        targets.push_back(button(tr("current", "Current"), "assign:current", d.assignKind == AssignKind::Current));
        targets.push_back(button(tr("main", "Main"), "assign:main", d.assignKind == AssignKind::Main)); targets.push_back(button(tr("sub", "Sub"), "assign:sub", d.assignKind == AssignKind::Sub));
        std::vector<std::string> names;
        const auto name = [&](const std::string& n) { if (std::none_of(names.begin(), names.end(), [&](const std::string& old) { return lower(old) == lower(n); })) names.push_back(n); };
        for (const auto& a : s.accounts) name(a.name); for (const auto& b : s.bots) name(b.name); for (const auto& [n, spec] : s.namedSkins) { (void)spec; name(n); }
        for (const auto& n : names) targets.push_back(button(n, "assign:name:" + n, d.assignKind == AssignKind::Name && lower(d.assignTarget) == lower(n)));
        buttons("targets", std::move(targets), true); heading("skins", tr("skins", "Skins"));
        std::string spec = d.assignKind == AssignKind::Current ? s.currentSkin : d.assignKind == AssignKind::Main ? s.mainSkin : d.assignKind == AssignKind::Sub ? s.subSkin : "";
        if (d.assignKind == AssignKind::Name) { const auto it = s.namedSkins.find(lower(d.assignTarget)); if (it != s.namedSkins.end()) spec = it->second; }
        auto none = json::array(); none.push_back(button(tr("use", "Use"), "skin.use:", spec.empty())); row("skin.none", tr("none", "(none)"), "", std::move(none));
        const auto previewing = [&](const std::string& key) { return s.preview.key == key; };
        for (const auto& skin : s.skins) {
            auto btns = json::array(); btns.push_back(button(tr("preview", "Preview"), "preview:" + skin.spec, previewing("skin:" + skin.spec)));
            btns.push_back(button(tr("use", "Use"), "skin.use:" + skin.spec, skin.spec == spec)); row("skin." + skin.pack + ":" + skin.name, skin.name, skin.pack, std::move(btns));
        }
        heading("copy", tr("copyPlayer", "Copy from a player")); add("saveas", {{"k", "inp"}, {"l", tr("saveAs", "Save as")}, {"v", d.saveAs}, {"x", "saveas"}});
        for (const auto& p : s.players) {
            auto btns = json::array(); btns.push_back(button(tr("preview", "Preview"), "preview.player:" + p, previewing("player:" + p)));
            btns.push_back(button(tr("steal", "Steal"), "steal:" + p)); row("player." + p, p, "", std::move(btns));
        }
        if (s.players.empty()) text("empty", tr("noSkins", "No skins received yet (skins arrive when a player joins or changes skin)"));
    } else if (tab == "log") {
        heading("sendas", tr("sendAs", "Send as")); auto bots = json::array();
        for (const auto& b : s.bots) bots.push_back(button(b.name, "select:" + target(b), d.selected == b.name, b.controlling || b.waiting));
        buttons("sayto", std::move(bots), true);
        if (s.bots.empty()) text("nobot", tr("noActiveBots", "No bot is active. Add one from Accounts."));
        else if (!chosen) text("nosel", tr("selectBot", "Select a bot"));
        add("say", {{"k", "inp"}, {"l", tr("message", "Message")}, {"v", d.message}, {"x", "say.text"}, {"go", "say"}});
        const bool dis = s.busy || !chosen || !chosen->targetKnown || chosen->controlling || chosen->waiting;
        one("send", button(tr("send", "Send"), "say:", false, dis));
        text("sayhint", tr("sendHint", "Start with / to run a command as the bot (Enter also sends)"));
        heading("messages", tr("log", "Messages"));
        if (s.messages.empty()) text("empty", tr("noMessages", "No messages yet"));
        for (auto it = s.messages.rbegin(); it != s.messages.rend(); ++it) text("log." + std::to_string(it->id), it->line, it->error);
    }
    if (skinPage) {
        const auto& p = s.preview;
        const std::string status = p.key.empty() ? tr("previewHint", "Press Preview on a skin") : p.pending ? tr("loading", "Loading %s...", {p.label}) : !p.error.empty() ? p.label + ": " + p.error : p.label;
        json preview = {{"img", p.pending ? std::string{} : p.image}, {"l", status}, {"c", !p.pending && !p.error.empty() ? "red" : ""}};
        return {{"id", "Skin"}, {"title", displaytext::show(translate, "tsukuyomi.page.skin.title", "Skin")}, {"sub", tr("skinCount", "%s skin(s)", {std::to_string(s.skins.size())})}, {"back", back}, {"tab", tab}, {"tabs", tabs}, {"rows", rows},
                {"preview", std::move(preview)}};
    }
    const auto sub = s.busy ? tr("switching", "switching...") : !s.controlling.empty() ? tr("controlling", "controlling %s", {s.controlling}) : tr("activeBotCount", "%s bot(s) active", {std::to_string(s.bots.size())});
    return {{"id", "Bot"}, {"title", displaytext::show(translate, "tsukuyomi.page.bot.title", "Bot")}, {"sub", sub}, {"back", back}, {"tab", tab}, {"tabs", tabs}, {"rows", rows}};
}
}

json buildPage(const State& s, Draft& d, std::string& tab, bool back, std::uint64_t now, displaytext::Translate translate)
{
    return build(s, d, tab, back, now, false, translate);
}
json buildSkinPage(const State& s, Draft& d, std::string& tab, bool back, std::uint64_t now, displaytext::Translate translate)
{
    return build(s, d, tab, back, now, true, translate);
}
}
