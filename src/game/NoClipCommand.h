#pragma once

#include "game/ChatCommand.h"
#include "game/ServerPlayers.h"

#include <cstdint>
#include <string>
#include <vector>

namespace tsukuyomi::noclip {
void registerCommand();
chatcommand::Reply handleRemote(const serverplayers::Issuer& issuer, const std::vector<std::string>& rawArgs);
void onServerTick(void* session);
void onClientTick();
}
