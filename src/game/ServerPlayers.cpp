#include "game/ServerPlayers.h"

#include "game/BlockWrite.h"
#include "game/GameData.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <Windows.h>
#include <atomic>
#include <cstring>

namespace tsukuyomi::serverplayers {
namespace {
constexpr std::uint32_t kUniqueId = 0x18F957AF;
constexpr std::size_t kPlayersSlot = 0x9F8, kFetchSlot = 0x1F0;

std::atomic<void*> g_sendAbilities{nullptr};

LONG accessFilter(DWORD code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR
        ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}
bool pointer(const void* base, std::size_t offset, const void*& out)
{
    return memory::plausiblePointer(base)
        && memory::copyGuarded(static_cast<const char*>(base) + offset, &out, sizeof(out))
        && memory::plausiblePointer(out);
}
const void* sessionLevel(const void* session)
{
    __try {
        const auto* bytes = static_cast<const char*>(session);
        const auto* control = *reinterpret_cast<const unsigned char* const*>(bytes + 0x30);
        if (!memory::plausiblePointer(control) || *control != 1) return nullptr;
        const void* level = *reinterpret_cast<const void* const*>(bytes + 0x40);
        return memory::plausiblePointer(level) ? level : nullptr;
    } __except (accessFilter(GetExceptionCode())) { return nullptr; }
}
bool inspectLevel(const void* level, LevelView& out, bool server)
{
    out = {};
    const void* vtable = nullptr;
    const void* getter = nullptr;
    unsigned char code[8]{};
    std::int32_t disp = 0;
    if (!pointer(level, 0, vtable) || !pointer(vtable, kPlayersSlot, getter)
        || !memory::inGameModule(getter) || !memory::copyGuarded(getter, code, sizeof(code))
        || code[0] != 0x48 || code[1] != 0x8B || code[2] != 0x81 || code[7] != 0xC3) return false;
    std::memcpy(&disp, code + 3, sizeof(disp));
    if (disp <= 0 || disp >= 0x10000 || !pointer(level, static_cast<std::size_t>(disp), out.map)) return false;
    if (server && (!pointer(vtable, kFetchSlot, out.fetch)
        || !playerlist::mem::levelFetchLooksRight(out.fetch))) return false;
    out.level = level;
    out.vtable = vtable;
    return true;
}
bool readLevelPlayers(const void* level, LevelView& view, std::vector<playerlist::mem::RawPlayer>& players, bool server)
{
    if (!inspectLevel(level, view, server)) return false;
    std::size_t entries = 0;
    if (!playerlist::mem::playerMapSize(view.map, entries)) return false;
    players.resize(entries);
    const int count = playerlist::mem::readPlayerMap(view.map, players.data(), static_cast<int>(players.size()));
    std::size_t after = 0;
    if (count < 0 || !playerlist::mem::playerMapSize(view.map, after) || entries != after) return false;
    players.resize(static_cast<std::size_t>(count));
    return true;
}
bool callSendAbilities(void* fn, const void* player)
{
    __try {
        using Send = void (__fastcall*)(const void*);
        reinterpret_cast<Send>(fn)(player);
        return true;
    } __except (accessFilter(GetExceptionCode())) { return false; }
}
}

void onScansReady()
{
    void* const fn = Scanner::instance().address(Target::SendAbilitiesUpdate);
    g_sendAbilities.store(memory::inGameModule(fn) ? fn : nullptr, std::memory_order_release);
}

bool canSendAbilities()
{
    return g_sendAbilities.load(std::memory_order_acquire) != nullptr;
}

bool readPlayers(void* session, LevelView& view, std::vector<playerlist::mem::RawPlayer>& players)
{
    return readLevelPlayers(sessionLevel(session), view, players, true);
}

const void* fetchActor(const LevelView& view, std::int64_t id)
{
    __try {
        const auto* vt = *static_cast<const void* const* const*>(view.level);
        if (vt != view.vtable || vt[kFetchSlot / 8] != view.fetch) return nullptr;
        using Fetch = const void* (__fastcall*)(const void*, std::int64_t, bool);
        return reinterpret_cast<Fetch>(const_cast<void*>(view.fetch))(view.level, id, false);
    } __except (accessFilter(GetExceptionCode())) { return nullptr; }
}

bool sendAbilities(const void* serverPlayer)
{
    void* const fn = g_sendAbilities.load(std::memory_order_acquire);
    return fn != nullptr && GameData::instance().isServerPlayer(serverPlayer) && callSendAbilities(fn, serverPlayer);
}

const void* sessionActor(void* session, std::int64_t id)
{
    LevelView view{};
    return inspectLevel(sessionLevel(session), view, true) ? fetchActor(view, id) : nullptr;
}

bool playerId(const void* player, std::int64_t& id)
{
    return player && GameData::copyComponent(player, kUniqueId, sizeof(id), &id);
}

bool ownId(std::int64_t& id)
{
    id = 0;
    const void* const player = GameData::instance().player();
    return playerId(player, id);
}

namespace {
bool clientPlayers(std::vector<playerlist::mem::RawPlayer>& players)
{
    const void* level = nullptr;
    LevelView view{};
    return pointer(blockwrite::renderRegion(), 0x20, level) && readLevelPlayers(level, view, players, false);
}
}

std::string ownName(std::int64_t id)
{
    std::vector<playerlist::mem::RawPlayer> players;
    if (clientPlayers(players))
        for (const auto& player : players) if (player.actorId == id) return std::string(player.name, player.nameLength);
    return {};
}

std::vector<std::string> clientPlayerNames()
{
    std::vector<playerlist::mem::RawPlayer> players;
    std::vector<std::string> names;
    if (clientPlayers(players))
        for (const auto& player : players) names.emplace_back(player.name, player.nameLength);
    return names;
}

}
