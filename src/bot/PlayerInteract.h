#pragma once
#include "BotSession.h"
#include <cstdint>
#include <optional>

namespace tsukuyomi::bot::playerinteract {

using GetInteractionFn = void*(__fastcall*)(void* self, void* out, void* player, void* position, std::uintptr_t fifth);

bool initialize();
void* target();
void* onGetInteraction(GetInteractionFn original, void* self, void* out, void* player, void* position, std::uintptr_t fifth);
void readLayout();
bool available();
bool layoutReady();
void setEnabled(bool enabled);
void shutdown();

struct Request {
    void* actor = nullptr;
    std::uint64_t runtimeId = 0;
    bool sneaking = false;
};
std::optional<Request> takeRequest();
bool stillValid(const Request& request);
std::optional<BotSession::InventorySnapshot> snapshot(void* actor);
bool visitStacks(void* actor, void (*visitor)(void* context, int slot, const void* stack), void* context);

}
