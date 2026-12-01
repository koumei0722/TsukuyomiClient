#pragma once

#include "game/ChatCommand.h"
#include "game/ServerPlayers.h"

#include <cstdint>
#include <string>
#include <vector>

namespace tsukuyomi::flyspeed {
void registerCommand();
chatcommand::Reply handleRemote(const serverplayers::Issuer& issuer, const std::vector<std::string>& rawArgs,
                                const serverplayers::LevelView& view,
                                const std::vector<playerlist::mem::RawPlayer>& players, std::int64_t hostId);
void onScansReady();
void onServerTick(void* session);
void onClientTick();
}
