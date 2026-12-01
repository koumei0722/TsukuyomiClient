#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tsukuyomi::replay::jetables {
std::uint8_t stateFlags(int javaState);
int lightEmission(int javaState);
int lightDampening(int javaState);
bool skylightPassesDown(int javaState);
int blockEntityType(int javaState);
int waterlogged(int javaState);
int bedrockToJava(std::string_view name, const std::vector<std::pair<std::string, std::string>>& states, bool* substituted = nullptr);
int biomeOf(std::string_view bedrockName);
int biomeOfNumeric(int bedrockId);
std::span<const unsigned char> configPackets();
}
