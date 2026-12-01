#pragma once

#include <cstdint>

namespace tsukuyomi::availablecommands {

using LoadPacketFn = void(__fastcall*)(void* registry, const void* packet);
void loadWithTk(LoadPacketFn original, void* registry, const void* packet);
void ensureTk(LoadPacketFn original, void* registry);
void addRemoteTk(LoadPacketFn original, void* registry, std::uint64_t world);
void* clientRegistry();
bool serverOffersTk();

}
