#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace tsukuyomi::terraincache {
std::string encodeSection(int sectionY, std::span<const std::uint32_t> base, std::span<const std::uint32_t> extra);
void appendStorage(std::string& out, std::span<const std::uint32_t> ids);
std::string encodeBiomes(std::span<const std::array<std::uint16_t, 64>> sections);
void appendVarUInt(std::string& out, std::uint32_t value);
void appendVarInt(std::string& out, std::int32_t value);
std::string encodeLevelChunkPayload(std::span<const std::string> sections, std::string_view biomes, std::string_view actors);
}
