#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace tsukuyomi::servercommand {

void onScansReady();
bool intercept(const void* context, std::int32_t* out);
void onServerTick(void* session);
void onClientTick();
bool tell(const void* serverPlayer, std::string_view line, bool error);
bool tellJson(const void* serverPlayer, const std::string& message);

}
