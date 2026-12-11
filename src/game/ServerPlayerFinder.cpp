#include "game/ServerPlayerFinder.h"
#include "game/GameData.h"
#include "game/ServerPlayers.h"

#include <mutex>

namespace tsukuyomi::serverfind {
namespace {
std::mutex g_mutex;
std::uint64_t g_serial = 0;
std::int64_t g_id = 0;
bool g_closed = false;
}

void requestIfMissing(bool localServerRunning)
{
    auto& data = GameData::instance();
    std::lock_guard lock(g_mutex);
    g_serial = 0;
    const auto serial = data.playerSerial();
    if (!g_closed && localServerRunning && !data.playerAlt() && serverplayers::ownId(g_id)
        && data.playerSerial() == serial) g_serial = serial;
}

void onServerTick(void* session)
{
    std::lock_guard lock(g_mutex);
    if (!g_serial) return;
    auto& data = GameData::instance();
    if (data.playerSerial() != g_serial || data.playerAlt()) {
        g_serial = 0;
        return;
    }
    const void* actor = serverplayers::sessionActor(session, g_id);
    if (actor && data.setPlayerAlt(const_cast<void*>(actor), g_serial)) g_serial = 0;
}

void shutdown()
{
    std::lock_guard lock(g_mutex);
    g_closed = true;
    g_serial = 0;
}
}
