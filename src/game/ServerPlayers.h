#pragma once

#include "game/PlayerListMemory.h"

#include <cstdint>
#include <string>
#include <vector>

namespace tsukuyomi::serverplayers {

struct LevelView {
    const void* level = nullptr;
    const void* vtable = nullptr;
    const void* fetch = nullptr;
    const void* map = nullptr;
};

void onScansReady();
struct Issuer {
    const void* actor = nullptr;
    std::int64_t id = 0;
    std::string name;
};

bool canSendAbilities();

bool readPlayers(void* session, LevelView& view, std::vector<playerlist::mem::RawPlayer>& players);
const void* fetchActor(const LevelView& view, std::int64_t id);

bool sendAbilities(const void* serverPlayer);

const void* sessionActor(void* session, std::int64_t id);
bool playerId(const void* player, std::int64_t& id);
bool ownId(std::int64_t& id);
std::string ownName(std::int64_t id);
std::vector<std::string> clientPlayerNames();

}
