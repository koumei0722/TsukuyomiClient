#include "game/FlySpeedCommand.h"
#include "core/DisplayText.h"

#include "config/WriteSwitches.h"
#include "core/Logger.h"
#include "game/Abilities.h"
#include "game/ChatCommand.h"
#include "game/FlySpeedLogic.h"
#include "game/GameData.h"
#include "game/PlayerListMemory.h"
#include "game/ServerPlayers.h"
#include "modules/DebugScreen.h"

#include <Windows.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

namespace tsukuyomi::flyspeed {
namespace {
constexpr std::uint32_t kAbilities = abilities::kComponentType;
constexpr std::size_t kAbilitiesSize = abilities::kComponentSize;
constexpr displaytext::Literal kUnavailable{"tsukuyomi.cmd.flyspeed.unavailable", "Fly speed is unavailable (see Tsukuyomi.log)"};
std::atomic_bool g_ready{false}, g_failureLogged{false};
using serverplayers::LevelView;
struct Pending {
    FlySpeedRequest request;
    std::int64_t issuerId;
    std::string issuerName;
    std::uint64_t world;
    std::int64_t hostId;
    bool remote;
};
using Notify = std::function<void(modtext::Text line, bool error)>;
std::mutex g_queueMutex;
std::deque<Pending> g_queue;
std::atomic_size_t g_pending{0};
struct LocalWrite {
    enum class Mode { Host, Persistent, Reset } mode;
    float horizontal, vertical;
    std::uint64_t world;
};
std::mutex g_localMutex;
LocalWrite g_local{};
std::atomic_bool g_localActive{false};

LONG accessFilter(DWORD code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR
        ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}
void warnFailure()
{
    if (!g_failureLogged.exchange(true))
        log().warn(L"FlySpeed: game memory or an ability packet call was unavailable; request failed");
}
bool readSpeeds(const void* actor, float& horizontal, float& vertical, bool verticalOnly = false)
{
    __try {
        const auto* layered = static_cast<const std::byte*>(GameData::componentAddress(actor, kAbilities, kAbilitiesSize));
        if (layered == nullptr) return false;
        const auto* h = layered + abilities::kArrayOffset + abilities::kPlayerLayer * abilities::kLayerStride
            + abilities::kFlySpeed * abilities::kStride;
        const auto* v = layered + abilities::kArrayOffset + abilities::kPlayerLayer * abilities::kLayerStride
            + abilities::kVerticalFlySpeed * abilities::kStride;
        if ((!verticalOnly && *h != std::byte{3}) || *v != std::byte{3}) return false;
        std::memcpy(&horizontal, h + abilities::kValueOffset, sizeof(float));
        std::memcpy(&vertical, v + abilities::kValueOffset, sizeof(float));
        return (verticalOnly || std::isfinite(horizontal)) && std::isfinite(vertical);
    } __except (accessFilter(GetExceptionCode())) { return false; }
}
int writeSpeeds(void* layered, float horizontal, float vertical)
{
    __try {
        if (layered == nullptr) return -1;
        auto* h = static_cast<std::byte*>(layered) + abilities::kArrayOffset
            + abilities::kPlayerLayer * abilities::kLayerStride + abilities::kFlySpeed * abilities::kStride;
        auto* v = static_cast<std::byte*>(layered) + abilities::kArrayOffset
            + abilities::kPlayerLayer * abilities::kLayerStride + abilities::kVerticalFlySpeed * abilities::kStride;
        float oldH = 0, oldV = 0;
        std::memcpy(&oldH, h + abilities::kValueOffset, sizeof(float));
        std::memcpy(&oldV, v + abilities::kValueOffset, sizeof(float));
        if (*h == std::byte{3} && *v == std::byte{3}
            && oldH == horizontal && oldV == vertical) return 1;
        *h = *v = std::byte{3};
        std::memcpy(h + abilities::kValueOffset, &horizontal, sizeof(float));
        std::memcpy(v + abilities::kValueOffset, &vertical, sizeof(float));
        return 0;
    } __except (accessFilter(GetExceptionCode())) { return -1; }
}
void scheduleLocal(float horizontal, float vertical, std::uint64_t world, LocalWrite::Mode mode)
{
    std::lock_guard lock(g_localMutex);
    g_local = {mode, horizontal, vertical, world};
    g_localActive.store(true, std::memory_order_release);
}
modtext::Text speedText(std::string_view name, float horizontal, float vertical, bool show, bool saved)
{
    std::vector<std::string> params{std::string(name), formatSpeed(horizontal), formatSpeed(vertical)};
    if (show) return {"tsukuyomi.cmd.flyspeed.current", "Fly speed of %s: horizontal %s, vertical %s (default 0.05, 1)", std::move(params)};
    if (saved) return {"tsukuyomi.cmd.flyspeed.saved", "Fly speed of %s: horizontal %s, vertical %s (saved in this world)", std::move(params)};
    return {"tsukuyomi.cmd.flyspeed.clientOnly", "Fly speed of %s: horizontal %s, vertical %s (this server: your client only, not saved)", std::move(params)};
}

chatcommand::TextReply handle(const std::vector<std::string>& rawArgs)
{
    FlySpeedRequest request;
    modtext::Text error;
    if (!parseFlySpeedArgs(rawArgs, request, error)) return {{std::move(error)}, true};
    if (!g_ready.load(std::memory_order_acquire) || writes::blocked("FlySpeed")) return {{{kUnavailable.key, kUnavailable.english}}, true};
    const bool integrated = GameData::instance().integratedServer();
    if (request.target.starts_with('@') && request.target != "@s" && request.target != "@a")
        return {{modtext::Text{"tsukuyomi.cmd.flyspeed.usePlayerNameOr", "Use a player name, @s or @a"}}, true};
    std::int64_t id = 0;
    if (!serverplayers::ownId(id))
        return {{modtext::Text{"tsukuyomi.cmd.flyspeed.couldNotReadYourPlayer", "Could not read your player ID"}}, true};
    const std::string name = serverplayers::ownName(id);
    const auto world = DebugScreen::worldEntry();
    if (integrated) {
        std::lock_guard lock(g_queueMutex);
        g_queue.push_back({std::move(request), id, name, world, id, false});
        g_pending.store(g_queue.size(), std::memory_order_release);
        return {};
    }
    if (request.target != "@s" && (name.empty() || matchPlayerName({name}, request.target) < 0))
        return {{{"tsukuyomi.cmd.flyspeed.ownPlayerOnly", "On this server only your own fly speed can be changed"}}, true};
    float horizontal = 0, vertical = 0;
    const bool show = request.kind == FlySpeedRequest::Kind::Show;
    const bool keepVertical = request.kind == FlySpeedRequest::Kind::Set && !request.hasVertical;
    if ((show || keepVertical) && !readSpeeds(GameData::instance().player(), horizontal, vertical, keepVertical)) {
        warnFailure();
        return {{modtext::Text{"tsukuyomi.cmd.flyspeed.couldNotReadYourFly", "Could not read your fly speed"}}, true};
    }
    if (!show) {
        horizontal = request.horizontal;
        if (request.hasVertical || request.kind == FlySpeedRequest::Kind::Reset) vertical = request.vertical;
        scheduleLocal(horizontal, vertical, world, request.kind == FlySpeedRequest::Kind::Reset
            ? LocalWrite::Mode::Reset : LocalWrite::Mode::Persistent);
    }
    return {{speedText(name.empty() ? "@s" : name, horizontal, vertical, show, false)}, false};
}
void process(const Pending& pending, const LevelView& view, const std::vector<playerlist::mem::RawPlayer>& players,
             const Notify& notify)
{
    if (pending.world != DebugScreen::worldEntry()) {
        notify(modtext::Text{"tsukuyomi.chat.flyspeed.worldChanged", "Fly speed request dropped (world changed)"}, true);
        return;
    }
    std::vector<std::size_t> targets;
    if (pending.request.target == "@a" || pending.request.target == "@s") {
        for (std::size_t i = 0; i < players.size(); ++i) {
            if (pending.remote && players[i].actorId == pending.hostId) continue;
            if (pending.request.target == "@a" || players[i].actorId == pending.issuerId) targets.push_back(i);
        }
    } else {
        std::vector<std::string> names;
        for (const auto& player : players) names.emplace_back(player.name, player.nameLength);
        const int match = matchPlayerName(names, pending.request.target);
        if (match >= 0) {
            if (pending.remote && players[static_cast<std::size_t>(match)].actorId == pending.hostId) {
                notify(modtext::Text{"tsukuyomi.cmd.flyspeed.onlyHostCanChangeHost", "Only the host can change the host's fly speed"}, true);
                return;
            }
            targets.push_back(static_cast<std::size_t>(match));
        }
    }
    if (targets.empty()) { notify({"tsukuyomi.cmd.flyspeed.playerMissing", "No player named %s in this world", {pending.request.target}}, true); return; }
    const bool show = pending.request.kind == FlySpeedRequest::Kind::Show;
    for (const auto index : targets) {
        if (pending.world != DebugScreen::worldEntry()) {
            notify(modtext::Text{"tsukuyomi.chat.flyspeed.worldChanged", "Fly speed request dropped (world changed)"}, true);
            return;
        }
        const auto& player = players[index];
        const std::string name(player.name, player.nameLength);
        const void* actor = serverplayers::fetchActor(view, player.actorId);
        float horizontal = 0, vertical = 0;
        const bool keepVertical = pending.request.kind == FlySpeedRequest::Kind::Set && !pending.request.hasVertical;
        if (!GameData::instance().isServerPlayer(actor)
            || ((show || keepVertical) && !readSpeeds(actor, horizontal, vertical, keepVertical))) {
            warnFailure();
            notify(modtext::Text{"tsukuyomi.cmd.flyspeed.couldNotReadFlySpeed", "Could not read fly speed of %s", {std::string(name)}}, true);
            continue;
        }
        if (!show) {
            horizontal = pending.request.horizontal;
            if (pending.request.hasVertical || pending.request.kind == FlySpeedRequest::Kind::Reset)
                vertical = pending.request.vertical;
            void* layered = GameData::componentAddress(actor, kAbilities, kAbilitiesSize);
            if (writeSpeeds(layered, horizontal, vertical) < 0) {
                warnFailure();
                notify(modtext::Text{"tsukuyomi.cmd.flyspeed.couldNotSetFlySpeed", "Could not set fly speed of %s", {std::string(name)}}, true);
                continue;
            }
            if (player.actorId == pending.hostId)
                scheduleLocal(horizontal, vertical, pending.world, LocalWrite::Mode::Host);
            if (!serverplayers::sendAbilities(actor)) {
                warnFailure();
                notify(modtext::Text{"tsukuyomi.cmd.flyspeed.flySpeedSavedButAbility",
                    "Fly speed of %s was saved, but the ability packet could not be sent", {std::string(name)}}, true);
                continue;
            }
        }
        notify(speedText(name, horizontal, vertical, show, true), false);
    }
}
void postToHost(modtext::Text line, bool) { chatcommand::postNotice(std::move(line)); }
}

chatcommand::Reply handleRemote(const serverplayers::Issuer& issuer, const std::vector<std::string>& rawArgs,
                                const LevelView& view, const std::vector<playerlist::mem::RawPlayer>& players,
                                std::int64_t hostId)
{
    if (rawArgs.empty()) return {{"/tk flyspeed <player> [<horizontal> [vertical] | reset]"}, true};
    FlySpeedRequest request;
    modtext::Text error;
    if (!parseFlySpeedArgs(rawArgs, request, error)) return {{std::move(error.pattern)}, true};
    if (!g_ready.load(std::memory_order_acquire) || writes::blocked("FlySpeed")) return {{kUnavailable.english}, true};
    if (request.target.starts_with('@') && request.target != "@s" && request.target != "@a")
        return {{"Use a player name, @s or @a"}, true};
    chatcommand::Reply reply;
    const Pending pending{std::move(request), issuer.id, issuer.name, DebugScreen::worldEntry(), hostId, true};
    process(pending, view, players, [&reply](modtext::Text line, bool lineError) {
        reply.lines.push_back(line.english());
        reply.error = reply.error || lineError;
    });
    return reply;
}

void registerCommand()
{
    chatcommand::registerRawCommand({"flyspeed"}, {"tsukuyomi.cmd.flyspeed.usage", "/tk flyspeed <player> [<horizontal> [vertical] | reset]"},
        [](const auto&, const auto& rawArgs) { return handle(rawArgs); });
}
void onScansReady()
{
    const bool ready = serverplayers::canSendAbilities() && GameData::instance().knowsServerPlayer();
    g_ready.store(ready, std::memory_order_release);
    if (!ready) log().warn(L"FlySpeed: the ability update function is unavailable; /tk flyspeed is disabled");
}
void onServerTick(void* session)
{
    if (g_pending.load(std::memory_order_acquire) == 0) return;
    std::deque<Pending> work;
    {
        std::lock_guard lock(g_queueMutex);
        work.swap(g_queue);
        g_pending.store(0, std::memory_order_release);
    }
    LevelView view{};
    std::vector<playerlist::mem::RawPlayer> players;
    bool sampled = false, valid = false;
    for (const auto& pending : work) {
        if (pending.world != DebugScreen::worldEntry()) {
            chatcommand::postNotice({"tsukuyomi.chat.flyspeed.worldChanged", "Fly speed request dropped (world changed)"});
            continue;
        }
        if (!sampled) { sampled = true; valid = serverplayers::readPlayers(session, view, players); }
        if (!valid) {
            warnFailure();
            chatcommand::postNotice({"tsukuyomi.chat.flyspeed.playersUnreadable", "Could not read the world's players for fly speed"});
            continue;
        }
        process(pending, view, players, postToHost);
    }
}
void onClientTick()
{
    if (!g_localActive.load(std::memory_order_acquire)) return;
    std::lock_guard lock(g_localMutex);
    if (!g_localActive.load(std::memory_order_relaxed)) return;
    if (g_local.world != DebugScreen::worldEntry()) {
        g_localActive.store(false, std::memory_order_release);
        return;
    }
    void* layered = GameData::componentAddress(GameData::instance().player(), kAbilities, kAbilitiesSize);
    const int result = writeSpeeds(layered, g_local.horizontal, g_local.vertical);
    if (g_local.mode == LocalWrite::Mode::Persistent) return;
    if (result == 1 || (g_local.mode == LocalWrite::Mode::Reset && result == 0)) {
        g_localActive.store(false, std::memory_order_release);
    }
}
}
