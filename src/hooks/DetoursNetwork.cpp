#include "hooks/Detours.h"
#include "game/BlockRegistry.h"
#include "game/InventoryResync.h"
#include "game/GameData.h"
#include "game/WorldIdentity.h"
#include "game/ItemStackRequest.h"
#include "memory/Memory.h"
#include "modules/DebugScreen.h"
#include "modules/FastBlockPlacement.h"
#include "game/FlySpeedCommand.h"
#include "game/NoClipCommand.h"
#include "game/ServerCommand.h"
#include "modules/OffhandSwap.h"
#include "modules/FastInventory.h"
#include "modules/Scaffold.h"
#include "game/Rejoin.h"
#include <Windows.h>
#include <intrin.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>
#include <utility>
#include <vector>
#include "hooks/DetoursInternal.h"

namespace tsukuyomi::hooks {
ContainerOpenHandleFn g_containerOpenHandle = nullptr;
InventoryContentReadFn g_inventoryContentRead = nullptr;
ServerLevelTickFn g_serverLevelTick = nullptr;
const void* g_sessionTickReturns[2]{};
bool g_sessionTicksReady = false;
namespace {
thread_local int g_sessionTickBranch = 0;
thread_local LONGLONG g_sessionTickStart = 0;
}
PacketCheckSizeFn g_packetCheckSize = nullptr;
NetworkSendFn g_networkSend = nullptr;
StartGameHandleFn g_startGameHandle = nullptr;
LevelChunkTickFn g_levelChunkTick = nullptr;

void __fastcall detourContainerOpenHandle(void* packet, void* result, void* callback,
                                          void* network)
{
    if (g_containerOpenHandle == nullptr) {
        return;
    }
    ItemStackRequest& requests = ItemStackRequest::instance();
    std::byte shell[ItemStackRequest::kOpenShellBytes];
    FastInventory& fast = FastInventory::instance();
    const bool fastWatching = fast.awaitingServerOpen() && requests.captureOpenShell(packet, shell);
    g_containerOpenHandle(packet, result, callback, network);
    if (fastWatching) {
        fast.onServerOpen(packet, result, shell);
    }
    InventoryResync::instance().onContainerOpened();
    GameData::instance().noteContainerOpened();
}

void* __fastcall detourInventoryContentRead(void* packet, void* out, void* stream, void* network)
{
    if (g_inventoryContentRead == nullptr) {
        return out;
    }
    void* const result = g_inventoryContentRead(packet, out, stream, network);
    OffhandSwap::instance().onInventoryContent(packet);
    return result;
}
namespace {

void runClientTick()
{
    constexpr unsigned long long kViewFreshMs = 1000;
    if (GameData::instance().viewLost(GameData::kViewLiveFrames, kViewFreshMs)) {
        return;
    }
    flyspeed::onClientTick();
    noclip::onClientTick();
    servercommand::onClientTick();
    FastBlockPlacement::instance().onClientTick();
    Scaffold::instance().onClientTick();
}
}

void __fastcall detourServerLevelTick(void* level)
{
    const void* const caller = _ReturnAddress();
    if (g_sessionTicksReady && (caller == g_sessionTickReturns[0] || caller == g_sessionTickReturns[1])) {
        LARGE_INTEGER start{};
        QueryPerformanceCounter(&start);
        g_sessionTickStart = start.QuadPart;
        g_sessionTickBranch = caller == g_sessionTickReturns[0] ? 1 : 2;
    }
    if (g_serverLevelTick != nullptr) {
        __try {
            g_serverLevelTick(level);
        } __finally {
            if (AbnormalTermination()) g_sessionTickBranch = 0;
        }
    }
}
namespace {

void finishSessionTick(void* session, int branch)
{
    if (session != nullptr && blocks::simThread() != 0 && GetCurrentThreadId() == blocks::simThread()) {
        GameData::instance().noteClientSession();
    }
    if (!g_sessionTicksReady || g_sessionTickBranch != branch) return;
    g_sessionTickBranch = 0;
    LARGE_INTEGER end{};
    QueryPerformanceCounter(&end);
    const unsigned long thread = GetCurrentThreadId();
    const unsigned long clientThread = blocks::simThread();
    if (GameData::instance().onLevelTick(session, thread, clientThread)) {
        GameData::instance().noteServerTick();
        DebugScreen::onServerTick(end.QuadPart - g_sessionTickStart);
        servercommand::onServerTick(session);
        flyspeed::onServerTick(session);
        noclip::onServerTick(session);
    }
    if (clientThread != 0 && thread == clientThread) {
        rejoin::noteClientSession(session);
        runClientTick();
    }
}

bool copyStartGameString(const void* packet, std::size_t offset, char* out, std::size_t cap)
{
    if (cap == 0 || packet == nullptr || !memory::isReadable(static_cast<const std::uint8_t*>(packet) + offset, 32)) {
        return false;
    }
    __try {
        const auto* const field = static_cast<const std::uint8_t*>(packet) + offset;
        const std::size_t length = *reinterpret_cast<const std::size_t*>(field + 0x10);
        const std::size_t capacity = *reinterpret_cast<const std::size_t*>(field + 0x18);
        if (length >= cap || capacity < length || (capacity <= 15 && length > 15)) return false;
        const char* const source = capacity > 15 ? *reinterpret_cast<const char* const*>(field)
                                                 : reinterpret_cast<const char*>(field);
        if (source == nullptr || !memory::isReadable(source, length)) return false;
        for (std::size_t i = 0; i < length; ++i) out[i] = source[i];
        out[length] = '\0';
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
}

void __fastcall detourStartGameHandle(void* self, const void* identifier, const void* packet)
{
    char version[32]{};
    DebugScreen::onStartGame(copyStartGameString(packet, 0x648, version, sizeof(version)) ? version : nullptr);
    char levelId[256]{}, worldName[256]{};
    if (!copyStartGameString(packet, 0x598, levelId, sizeof(levelId))) levelId[0] = '\0';
    if (!copyStartGameString(packet, 0x5b8, worldName, sizeof(worldName))) worldName[0] = '\0';
    worldidentity::onStartGame(levelId, worldName);
    if (g_startGameHandle != nullptr) g_startGameHandle(self, identifier, packet);
}

std::uintptr_t __fastcall detourLevelChunkTick(void* chunk, void* a2, void* a3, void* a4)
{
    const unsigned long sim = blocks::simThread();
    const bool clientThread = sim == 0 || GetCurrentThreadId() == sim;
    if (!clientThread) {
        DebugScreen::onChunkTicked();
    }
    return g_levelChunkTick != nullptr ? g_levelChunkTick(chunk, a2, a3, a4) : 0;
}

std::uint64_t __fastcall detourPacketCheckSize(void* self, void* a2, void* a3,
                                               unsigned int receiverIsServer)
{
    if (static_cast<std::uint8_t>(receiverIsServer) == 0) {
        DebugScreen::onPacketReceived();
        GameData::instance().notePacketReceived();
    }
    return g_packetCheckSize != nullptr ? g_packetCheckSize(self, a2, a3, receiverIsServer) : 0;
}

std::uint64_t __fastcall detourNetworkSend(void* self, void* a2, void* a3, unsigned int a4)
{
    DebugScreen::onPacketSent();
    return g_networkSend != nullptr ? g_networkSend(self, a2, a3, a4) : 0;
}

extern "C" void tsukuyomiSessionTickFinished(void* session, int branch)
{
    finishSessionTick(session, branch);
}
}
