#include "game/NoClipCommand.h"
#include "core/DisplayText.h"
#include <format>
#include "core/Notice.h"

#include "core/Logger.h"
#include "game/Abilities.h"
#include "game/AvailableCommandsPatch.h"
#include "game/ChatCommand.h"
#include "game/FlySpeedLogic.h"
#include "game/GameData.h"
#include "game/NoClipLogic.h"
#include "game/ServerPlayers.h"
#include "game/ServerPlayerFinder.h"
#include "modules/CreativeNoClip.h"
#include "modules/DebugScreen.h"

#include <algorithm>
#include <atomic>
#include <optional>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tsukuyomi::noclip {
namespace {

constexpr displaytext::Literal kOwnOnly{"tsukuyomi.cmd.noclip.ownOnly", "On this world you can only change your own no-clip"};
constexpr int kOwnRefreshTicks = 40;

std::atomic<std::int64_t> g_ownId{0};

struct Remote {
    ClipState clip;
    bool pendingSend = false;
    bool wrote = false;
};
std::unordered_map<std::int64_t, Remote> g_remotes;
std::uint64_t g_world = 0;
int g_ownRefresh = 0;
bool g_ownFound = false;
bool g_failureLogged = false;

struct HostSync {
    std::uint64_t world = 0;
    bool known = false;
    bool on = false;
    bool onlyWhileFlying = true;
    int retryTicks = 0;
    bool local = false;
    int settleTicks = 0;
};
HostSync g_hostSync;
constexpr int kHostRetryTicks = 40;
constexpr int kHostSettleTicks = 60;

bool hostHandlesTk()
{
    return !GameData::instance().integratedServer() && availablecommands::serverOffersTk();
}

std::optional<bool> requestedOnlyWhileFlying(const NoClipRequest& request)
{
    if (request.mode == NoClipRequest::Mode::Default) return std::nullopt;
    return request.mode == NoClipRequest::Mode::WhileFlying;
}

displaytext::Literal modeNote(bool onlyWhileFlying, bool self)
{
    if (!onlyWhileFlying) return {"tsukuyomi.cmd.noclip.inCreative", " (in creative)"};
    return self ? displaytext::Literal{"tsukuyomi.cmd.noclip.whileFlyingCreative", " (while flying in creative)"}
                : displaytext::Literal{"tsukuyomi.cmd.noclip.whileTheyFlyCreative", " (while they fly in creative)"};
}

void syncWithHost(CreativeNoClip& module)
{
    const std::uint64_t world = DebugScreen::worldEntry();
    if (world != g_hostSync.world) {
        g_hostSync = {};
        g_hostSync.world = world;
    }
    if (GameData::instance().integratedServer()) g_hostSync.local = true;
    if (g_hostSync.settleTicks < kHostSettleTicks) {
        ++g_hostSync.settleTicks;
        return;
    }
    if (g_hostSync.local || !hostHandlesTk()) return;
    const bool on = module.enabled();
    const bool onlyWhileFlying = module.onlyWhileFlying();
    if (!g_hostSync.known && !on) {
        g_hostSync.known = true;
        g_hostSync.onlyWhileFlying = onlyWhileFlying;
        return;
    }
    if (g_hostSync.known && g_hostSync.on == on && (!on || g_hostSync.onlyWhileFlying == onlyWhileFlying)) return;
    if (g_hostSync.retryTicks > 0) {
        --g_hostSync.retryTicks;
        return;
    }
    if (!chatcommand::sendToServer(ownStateCommand(on, onlyWhileFlying))) {
        g_hostSync.retryTicks = kHostRetryTicks;
        notice::failOnce("NoClipCommand.hostSync", L"NoClipCommand: could not send the no-clip state to the host",
                         "Your no-clip could not be sent to the host; it applies on your client only");
        return;
    }
    g_hostSync.known = true;
    g_hostSync.on = on;
    g_hostSync.onlyWhileFlying = onlyWhileFlying;
}

bool noClipOnPlayerLayer(std::byte* layered)
{
    return abilities::slotOf(layered, abilities::kNoClip)
        == abilities::at(layered, abilities::kPlayerLayer, abilities::kNoClip);
}

bool applyRemote(Remote& remote, std::byte* layered, bool listed, bool onlyWhileFlying, long long now)
{
    const bool canFly = abilities::readBool(layered, abilities::kMayFly);
    bool changed = false;
    if (listed && canFly && !onlyWhileFlying && !abilities::readBool(layered, abilities::kFlying)) {
        abilities::setBool(layered, abilities::kFlying, true, &changed);
    }
    const bool want = listed && stepClip(remote.clip, canFly, abilities::readBool(layered, abilities::kFlying),
                                         onlyWhileFlying, now, CreativeNoClip::kFlyingLeadTicks);
    if (!noClipOnPlayerLayer(layered) || (!canFly && !remote.wrote)) {
        return changed;
    }
    if (!want && !remote.wrote) return changed;
    bool clipChanged = false;
    if (abilities::setBool(layered, abilities::kNoClip, want, &clipChanged) || clipChanged)
        remote.wrote = want;
    return changed || clipChanged;
}

std::string onOff(bool on) { return on ? "on" : "off"; }

std::string stateText(bool on)
{
    return on ? modtext::text("tsukuyomi.cmd.noclip.on", "on") : modtext::text("tsukuyomi.cmd.noclip.off", "off");
}

std::string modeText(bool onlyWhileFlying)
{
    return onlyWhileFlying ? modtext::text("tsukuyomi.cmd.noclip.flying", " (only while flying)")
                           : modtext::text("tsukuyomi.cmd.noclip.always", " (always)");
}

modtext::Text playerState(std::string name, bool on, bool flying, bool self, const std::string& tail)
{
    std::string mode;
    if (on) {
        const auto note = modeNote(flying, self);
        mode = modtext::text(note.key, note.english);
    }
    return {"tsukuyomi.cmd.noclip.playerState", "No-clip of %s: %s%s%s", {std::move(name), stateText(on), std::move(mode), tail}};
}

chatcommand::TextReply handle(const std::vector<std::string>& rawArgs)
{
    NoClipRequest request;
    modtext::Text error;
    if (!parseNoClipArgs(rawArgs, request, error)) return {{std::move(error)}, true};
    CreativeNoClip& module = CreativeNoClip::instance();
    if (!module.available()) return {{modtext::Text{"tsukuyomi.cmd.noclip.noClipUnavailableSeeTsukuyomi", "No-clip is unavailable (see Tsukuyomi.log)"}}, true};
    const auto list = [&]() -> chatcommand::TextReply {
        const auto others = module.otherPlayers();
        std::string names;
        for (const auto& name : others) {
            if (!names.empty()) names += ", ";
            names += name;
        }
        if (names.empty()) names = modtext::text("tsukuyomi.cmd.noclip.none", "none");
        return {{{"tsukuyomi.cmd.noclip.list", "No-clip: you %s%s, others: %s",
                  {stateText(module.enabled()), modeText(module.onlyWhileFlying()), std::move(names)}}}, false};
    };
    if (request.target.empty()) return list();
    const bool integrated = GameData::instance().integratedServer();
    const bool viaHost = hostHandlesTk();
    std::int64_t id = 0;
    const std::string own = serverplayers::ownId(id) ? serverplayers::ownName(id) : std::string{};
    const auto ownMode = requestedOnlyWhileFlying(request);

    if (request.target == "@a") {
        if (request.kind == NoClipRequest::Kind::Show) return list();
        if (viaHost) return {{{kOwnOnly.key, kOwnOnly.english}}, true};
        const bool on = request.kind == NoClipRequest::Kind::On;
        if (ownMode) module.setOnlyWhileFlying(*ownMode);
        module.setEnabled(on);
        if (!on) {
            module.clearOtherPlayers();
        } else if (integrated) {
            for (const auto& name : serverplayers::clientPlayerNames()) {
                if (!flyspeed::equalNames(name, own)) module.setOtherPlayer(name, true, ownMode);
            }
        }
        return list();
    }
    if (request.target == "@s" || (!own.empty() && flyspeed::equalNames(request.target, own))) {
        if (request.kind != NoClipRequest::Kind::Show) {
            if (ownMode) module.setOnlyWhileFlying(*ownMode);
            module.setEnabled(request.kind == NoClipRequest::Kind::On);
        }
        const auto tail = viaHost && request.kind != NoClipRequest::Kind::Show
            ? modtext::text("tsukuyomi.cmd.noclip.sentToHost", " (sent to the host)") : std::string{};
        return {{playerState(own.empty() ? modtext::text("tsukuyomi.cmd.noclip.you", "you") : own,
                             module.enabled(), module.onlyWhileFlying(), true, tail)}, false};
    }
    if (request.target.starts_with('@')) return {{modtext::Text{"tsukuyomi.cmd.noclip.usePlayerNameOr", "Use a player name, @s or @a"}}, true};
    if (viaHost) return {{{kOwnOnly.key, kOwnOnly.english}}, true};

    const bool listed = hasName(module.otherPlayers(), request.target);
    if (request.kind == NoClipRequest::Kind::Show) {
        const auto tail = integrated ? std::string{} : modtext::text("tsukuyomi.cmd.noclip.ownWorldOnly", " (only on your own world)");
        return {{playerState(request.target, listed, module.otherOnlyWhileFlying(request.target), false, tail)}, false};
    }
    if (!integrated) return {{{kOwnOnly.key, kOwnOnly.english}}, true};
    const bool on = request.kind == NoClipRequest::Kind::On;
    module.setOtherPlayer(request.target, on, ownMode);
    const bool here = hasName(serverplayers::clientPlayerNames(), request.target);
    const auto tail = here ? std::string{} : modtext::text("tsukuyomi.cmd.noclip.notInWorld", " (not in this world now)");
    return {{playerState(request.target, on, module.otherOnlyWhileFlying(request.target), false, tail)}, false};
}

std::string remoteState(const CreativeNoClip& module, const std::string& name)
{
    const bool on = hasName(module.otherPlayers(), name);
    std::string reply = "No-clip of " + name + ": " + onOff(on);
    if (on) reply += modeNote(module.otherOnlyWhileFlying(name), true).english;
    return reply;
}

}

chatcommand::Reply handleRemote(const serverplayers::Issuer& issuer, const std::vector<std::string>& rawArgs)
{
    NoClipRequest request;
    modtext::Text error;
    if (!parseSelfNoClipArgs(rawArgs, request, error)) return {{std::move(error.pattern)}, true};
    CreativeNoClip& module = CreativeNoClip::instance();
    if (!module.available()) return {{"No-clip is unavailable on this world"}, true};
    if (!request.target.empty() && request.target != "@s" && !flyspeed::equalNames(request.target, issuer.name)) {
        return {{kOwnOnly.english}, true};
    }
    if (request.kind != NoClipRequest::Kind::Show) {
        module.setOtherPlayer(issuer.name, request.kind == NoClipRequest::Kind::On, requestedOnlyWhileFlying(request));
    }
    return {{remoteState(module, issuer.name)}, false};
}

void registerCommand()
{
    chatcommand::registerRawCommand({"noclip"}, {"tsukuyomi.cmd.noclip.usage", "/tk noclip [<player> [on|off [flying|always]]]"},
        [](const auto&, const auto& rawArgs) { return handle(rawArgs); }, {}, true);
}

void onClientTick()
{
    CreativeNoClip& module = CreativeNoClip::instance();
    syncWithHost(module);
    if (!module.enabled() && !module.hasOtherPlayers()) return;
    std::int64_t id = 0;
    if (serverplayers::ownId(id)) g_ownId.store(id, std::memory_order_relaxed);
}

void onServerTick(void* session)
{
    serverfind::onServerTick(session);
    CreativeNoClip& module = CreativeNoClip::instance();
    const bool self = module.enabled();
    const bool others = module.hasOtherPlayers();
    const std::uint64_t world = DebugScreen::worldEntry();
    if (world != g_world) {
        g_world = world;
        g_remotes.clear();
        g_ownFound = false;
        g_ownRefresh = 0;
        module.setOwnServerPlayer(nullptr);
    }
    const bool refreshOwn = self && (!g_ownFound || ++g_ownRefresh >= kOwnRefreshTicks);
    if (!refreshOwn && !others && g_remotes.empty()) return;

    serverplayers::LevelView view{};
    std::vector<playerlist::mem::RawPlayer> players;
    if (!serverplayers::readPlayers(session, view, players)) {
        if (!g_failureLogged) {
            g_failureLogged = true;
            {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) notice::failOnce("NoClipCommand.couldNotReadTheWorldSPlayersOnThe", L"CreativeNoClip: could not read the world's players on the integrated server", "NoClipCommand: could not read the world's players on the integrated server");
            }
        }
        return;
    }
    const std::int64_t ownId = g_ownId.load(std::memory_order_relaxed);
    if (refreshOwn && ownId != 0) {
        g_ownRefresh = 0;
        for (const auto& player : players) {
            if (player.actorId != ownId) continue;
            const void* const actor = serverplayers::fetchActor(view, ownId);
            if (GameData::instance().isServerPlayer(actor)) {
                module.setOwnServerPlayer(actor);
                g_ownFound = true;
            } else {
                notice::failOnce("NoClipCommand.selfPlayer", L"NoClipCommand: own server player could not be verified; local no-clip update stopped", "Local no-clip stopped: the server player could not be verified");
            }
            break;
        }
    }
    if (!others && g_remotes.empty()) return;

    const auto settings = module.otherPlayerSettings();
    const long long now = static_cast<long long>(GameData::instance().serverTicks());
    std::unordered_set<std::int64_t> present;
    for (const auto& player : players) {
        if (player.actorId == ownId) continue;
        const std::string_view name(player.name, player.nameLength);
        const auto setting = std::find_if(settings.begin(), settings.end(),
                                          [&](const auto& other) { return flyspeed::equalNames(other.name, name); });
        const bool listed = setting != settings.end();
        const bool onlyWhileFlying = listed ? setting->onlyWhileFlying : module.onlyWhileFlying();
        auto known = g_remotes.find(player.actorId);
        if (!listed && known == g_remotes.end()) continue;
        present.insert(player.actorId);
        const void* const actor = serverplayers::fetchActor(view, player.actorId);
        auto* const layered = GameData::instance().isServerPlayer(actor)
            ? static_cast<std::byte*>(GameData::componentAddress(actor, abilities::kComponentType, abilities::kComponentSize))
            : nullptr;
        if (layered == nullptr || !abilities::looksValid(layered)) {
            notice::failOnce("NoClipCommand.abilities", L"NoClipCommand: player abilities unreadable; remote no-clip update stopped", "Remote no-clip stopped: player abilities could not be read");
            continue;
        }
        Remote& remote = g_remotes[player.actorId];
        if (applyRemote(remote, layered, listed, onlyWhileFlying, now)) remote.pendingSend = true;
        if (remote.pendingSend) {
            const bool sent = serverplayers::sendAbilities(actor);
            remote.pendingSend = !sent;
            if (!sent) notice::failOnce("NoClipCommand.sendAbilities", L"NoClipCommand: ability packet could not be sent; remote no-clip update failed", "Remote no-clip failed: abilities could not be sent");
        }
        if (!listed && !remote.wrote && !remote.pendingSend) g_remotes.erase(player.actorId);
    }
    std::erase_if(g_remotes, [&](const auto& entry) { return !present.contains(entry.first); });
}

}
