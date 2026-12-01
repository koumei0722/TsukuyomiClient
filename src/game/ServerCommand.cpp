#include "game/ServerCommand.h"
#include <format>
#include "core/Notice.h"
#include "game/ClientChat.h"

#include "core/Logger.h"
#include "core/Strings.h"
#include "game/ChatCommand.h"
#include "game/ChatCommandParse.h"
#include "game/FlySpeedCommand.h"
#include "game/GameData.h"
#include "game/NoClipCommand.h"
#include "game/ServerPlayers.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "modules/DebugScreen.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace tsukuyomi::servercommand {
namespace {

constexpr std::size_t kContextOrigin = 0x20;
constexpr std::uint8_t kOperatorLevel = 1;
constexpr int kOriginSlots = 48;
constexpr int kServerPlayerSlots = 400;
constexpr std::size_t kTellCallWindow = 0x40;
constexpr std::size_t kTellSiteWindow = 0x400;
constexpr std::size_t kMaxQueue = 16;
constexpr int kMaxLoggedCommands = 100;

using GetEntityFn = void*(__fastcall*)(const void* origin);
using GetPermissionsFn = std::uint8_t(__fastcall*)(const void* origin);
using TellFn = void(__fastcall*)(const void* player, const std::string* message, const std::string* xuid,
                                  const std::string* platformId);

std::atomic<const void*> g_getEntity{nullptr};
std::atomic<const void*> g_getPermissions{nullptr};
std::atomic<void*> g_tell{nullptr};
std::atomic_bool g_ready{false};
std::atomic<std::int64_t> g_hostId{0};

struct Pending {
    const void* actor;
    std::string text;
    std::uint64_t world;
};
std::mutex g_queueMutex;
std::deque<Pending> g_queue;
std::atomic_size_t g_pending{0};
std::atomic_int g_loggedCommands{0};
std::atomic_bool g_refusedLogged{false};
std::atomic_bool g_readFailedLogged{false};
std::atomic_bool g_tellFailedLogged{false};

LONG accessFilter(DWORD code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR
        ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

bool readText(const void* context, std::string& out)
{
    const auto* bytes = static_cast<const char*>(context);
    std::size_t length = 0;
    std::size_t capacity = 0;
    if (!memory::copyGuarded(bytes + 0x10, &length, sizeof(length))
        || !memory::copyGuarded(bytes + 0x18, &capacity, sizeof(capacity)) || length < 3 || length > 512) {
        return false;
    }
    const char* source = bytes;
    if (capacity >= 16 && !memory::copyGuarded(bytes, &source, sizeof(source))) return false;
    out.resize(length);
    return memory::copyGuarded(source, out.data(), length);
}

bool isPlayerOrigin(const void* vtable)
{
    const void* const getEntity = g_getEntity.load(std::memory_order_acquire);
    const void* const getPermissions = g_getPermissions.load(std::memory_order_acquire);
    const void* slots[kOriginSlots]{};
    if (!memory::plausiblePointer(vtable) || !memory::copyGuarded(vtable, slots, sizeof(slots))) return false;
    for (int i = 0; i + 1 < kOriginSlots; ++i) {
        if (slots[i] == getEntity && slots[i + 1] == getPermissions) return true;
    }
    return false;
}

bool callOrigin(const void* origin, void*& entity, std::uint8_t& level)
{
    __try {
        entity = reinterpret_cast<GetEntityFn>(const_cast<void*>(g_getEntity.load(std::memory_order_acquire)))(origin);
        level = reinterpret_cast<GetPermissionsFn>(const_cast<void*>(g_getPermissions.load(std::memory_order_acquire)))(origin);
        return true;
    } __except (accessFilter(GetExceptionCode())) {
        return false;
    }
}

bool callTell(void* fn, const void* player, const std::string* message, const std::string* xuid,
              const std::string* platformId)
{
    __try {
        reinterpret_cast<TellFn>(fn)(player, message, xuid, platformId);
        return true;
    } __except (accessFilter(GetExceptionCode())) {
        return false;
    }
}

void* findTellSlot(const std::uint8_t* site)
{
    const void* const vtable = GameData::instance().serverPlayerVtable();
    if (site == nullptr || vtable == nullptr) return nullptr;
    void* found = nullptr;
    int matches = 0;
    for (int slot = 0; slot < kServerPlayerSlots; ++slot) {
        void* fn = nullptr;
        if (!memory::copyGuarded(static_cast<const void* const*>(vtable) + slot, &fn, sizeof(fn))
            || !memory::inGameModule(fn)) {
            break;
        }
        std::uint8_t code[kTellCallWindow]{};
        if (!memory::copyGuarded(fn, code, sizeof(code))) continue;
        for (std::size_t i = 0; i + 5 <= sizeof(code); ++i) {
            if (code[i] != 0xE8) continue;
            std::int32_t rel = 0;
            std::memcpy(&rel, code + i + 1, sizeof(rel));
            const auto* target = static_cast<const std::uint8_t*>(fn) + i + 5 + rel;
            if (target <= site && site < target + kTellSiteWindow) {
                found = fn;
                ++matches;
            }
            break;
        }
    }
    return matches == 1 ? found : nullptr;
}

chatcommand::Reply dispatch(const serverplayers::Issuer& issuer, const std::string& text,
                            const serverplayers::LevelView& view, const std::vector<playerlist::mem::RawPlayer>& players,
                            std::int64_t hostId)
{
    const auto tokens = chatcommand::words(text);
    const auto rawTokens = chatcommand::rawWords(text);
    if (tokens.size() < 2 || tokens[1] == "help") {
        return {{"/tk noclip [on|off [flying|always]] (your own no-clip)",
                 "/tk flyspeed <player> [<horizontal> [vertical] | reset] (operators only)"}, false};
    }
    const std::vector<std::string> rawArgs(rawTokens.begin() + std::min<std::size_t>(2, rawTokens.size()), rawTokens.end());
    if (tokens[1] == "noclip") return noclip::handleRemote(issuer, rawArgs);
    if (tokens[1] == "flyspeed") return flyspeed::handleRemote(issuer, rawArgs, view, players, hostId);
    return {{"Unknown command: " + text + " (other players can use /tk noclip and /tk flyspeed)"}, true};
}

}

void onScansReady()
{
    auto& scanner = Scanner::instance();
    void* const getEntity = scanner.address(Target::PlayerOriginGetEntity);
    void* const getPermissions = scanner.address(Target::PlayerOriginGetPermissions);
    const auto* const site = reinterpret_cast<const std::uint8_t*>(scanner.address(Target::TextObjectWhisperPacketSite));
    void* const tell = findTellSlot(site);
    g_getEntity.store(memory::inGameModule(getEntity) ? getEntity : nullptr, std::memory_order_release);
    g_getPermissions.store(memory::inGameModule(getPermissions) ? getPermissions : nullptr, std::memory_order_release);
    g_tell.store(tell, std::memory_order_release);
    const bool ready = g_getEntity.load() != nullptr && g_getPermissions.load() != nullptr && tell != nullptr
        && GameData::instance().knowsServerPlayer();
    g_ready.store(ready, std::memory_order_release);
    if (ready) {
        log().info(L"ServerCommand: other players can run /tk noclip for themselves and operators /tk flyspeed on this world");
    } else {
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("ServerCommand.tkFromOtherPlayersIsOffTheCommandOrigin", L"ServerCommand: /tk from other players is off (the command origin or reply function was not found)", "ServerCommand: /tk from other players is off");
        }
    }
}

bool intercept(const void* context, std::int32_t* out)
{
    if (!g_ready.load(std::memory_order_acquire) || context == nullptr) return false;
    std::string text;
    if (!readText(context, text) || !chatcommand::isTsukuyomiCommand(text)) return false;
    if (out != nullptr) *out = 0;
    const void* origin = nullptr;
    const void* vtable = nullptr;
    if (!memory::copyGuarded(static_cast<const char*>(context) + kContextOrigin, &origin, sizeof(origin))
        || !memory::plausiblePointer(origin) || !memory::copyGuarded(origin, &vtable, sizeof(vtable))
        || !isPlayerOrigin(vtable)) {
        return true;
    }
    void* entity = nullptr;
    std::uint8_t level = 0;
    if (!callOrigin(origin, entity, level) || !GameData::instance().isServerPlayer(entity)) return true;
    const auto tokens = chatcommand::words(text);
    const bool selfNoClip = tokens.size() >= 2 && tokens[1] == "noclip";
    if (level < kOperatorLevel && !selfNoClip) {
        if (!g_refusedLogged.exchange(true)) {
            log().info(L"ServerCommand: /tk from another player without operator permission was refused (permission level {})",
                       level);
        }
        tell(entity, "Only operators can use this; everyone can use /tk noclip [on|off [flying|always]]", true);
        return true;
    }
    {
        std::lock_guard lock(g_queueMutex);
        if (g_queue.size() >= kMaxQueue) return true;
        g_queue.push_back({entity, std::move(text), DebugScreen::worldEntry()});
        g_pending.store(g_queue.size(), std::memory_order_release);
    }
    return true;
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
    serverplayers::LevelView view{};
    std::vector<playerlist::mem::RawPlayer> players;
    if (!serverplayers::readPlayers(session, view, players)) {
        if (!g_readFailedLogged.exchange(true)) {
            {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) notice::failOnce("ServerCommand.couldNotReadTheWorldSPlayersTkFrom", L"ServerCommand: could not read the world's players; /tk from other players was dropped", "ServerCommand: could not read the world's players");
            }
        }
        return;
    }
    const std::int64_t hostId = g_hostId.load(std::memory_order_acquire);
    for (const auto& pending : work) {
        if (pending.world != DebugScreen::worldEntry()) continue;
        serverplayers::Issuer issuer;
        for (const auto& player : players) {
            if (serverplayers::fetchActor(view, player.actorId) == pending.actor) {
                issuer = {pending.actor, player.actorId, std::string(player.name, player.nameLength)};
                break;
            }
        }
        if (issuer.actor == nullptr) continue;
        if (g_loggedCommands.fetch_add(1, std::memory_order_relaxed) < kMaxLoggedCommands) {
            const auto parts = chatcommand::words(pending.text);
            log().info(L"ServerCommand: another player ran /tk {}", parts.size() > 1 ? toUtf16(parts[1]) : std::wstring());
        }
        const chatcommand::Reply reply = issuer.id == hostId
            ? chatcommand::Reply{{"Run /tk on your own client"}, true}
            : dispatch(issuer, pending.text, view, players, hostId);
        for (std::size_t i = 0; i < reply.lines.size() && i < 24; ++i) tell(issuer.actor, reply.lines[i], reply.error);
    }
}

void onClientTick()
{
    if (!g_ready.load(std::memory_order_acquire) || !GameData::instance().integratedServer()) return;
    std::int64_t id = 0;
    if (serverplayers::ownId(id)) g_hostId.store(id, std::memory_order_release);
}

bool tell(const void* serverPlayer, std::string_view line, bool error)
{
    const std::string text = error ? "\xC2\xA7" "c" + std::string(line)
                                   : clientchat::kChatPrefix + std::string(line);
    return tellJson(serverPlayer, chatcommand::rawTextJson(text));
}

bool tellJson(const void* serverPlayer, const std::string& message)
{
    void* const fn = g_tell.load(std::memory_order_acquire);
    if (fn == nullptr || !GameData::instance().isServerPlayer(serverPlayer)) return false;
    const std::string empty;
    const bool sent = callTell(fn, serverPlayer, &message, &empty, &empty);
    if (!sent && !g_tellFailedLogged.exchange(true)) {
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("ServerCommand.theReplyToAnotherPlayerCouldNotBeSent", L"ServerCommand: the reply to another player could not be sent", "ServerCommand: the reply to another player could not be sent");
        }
    }
    return sent;
}

}
