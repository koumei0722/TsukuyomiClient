#include "game/TerrainCacheCodec.h"
#include <algorithm>
#include <bit>
#include <unordered_map>

namespace tsukuyomi::terraincache {
void appendVarUInt(std::string& out, std::uint32_t value)
{
    while (value >= 0x80) {
        out.push_back(static_cast<char>((value & 0x7f) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}
void appendVarInt(std::string& out, std::int32_t value)
{
    const auto v = std::bit_cast<std::uint32_t>(value);
    appendVarUInt(out, (v << 1) ^ (0u - (v >> 31)));
}
void appendStorage(std::string& out, std::span<const std::uint32_t> ids)
{
    std::vector<std::uint32_t> palette;
    std::vector<std::uint16_t> indices(ids.size());
    std::unordered_map<std::uint32_t, std::uint16_t> seen;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto [it, added] = seen.try_emplace(ids[i], static_cast<std::uint16_t>(palette.size()));
        if (added) palette.push_back(ids[i]);
        indices[i] = it->second;
    }
    if (palette.size() <= 1) {
        out.push_back(1);
        appendVarInt(out, std::bit_cast<std::int32_t>(palette.empty() ? 0u : palette[0]));
        return;
    }
    unsigned bits = 16;
    for (const unsigned candidate : {1u, 2u, 3u, 4u, 5u, 6u, 8u, 16u})
        if ((std::size_t{1} << candidate) >= palette.size()) { bits = candidate; break; }
    out.push_back(static_cast<char>((bits << 1) | 1));
    const unsigned per = 32 / bits;
    const std::size_t words = (ids.size() + per - 1) / per;
    for (std::size_t w = 0; w < words; ++w) {
        std::uint32_t word = 0;
        for (unsigned k = 0; k < per; ++k) {
            const std::size_t i = w * per + k;
            if (i >= indices.size()) break;
            word |= static_cast<std::uint32_t>(indices[i]) << (k * bits);
        }
        for (int b = 0; b < 4; ++b) out.push_back(static_cast<char>(word >> (b * 8)));
    }
    appendVarInt(out, static_cast<std::int32_t>(palette.size()));
    for (const auto id : palette) appendVarInt(out, std::bit_cast<std::int32_t>(id));
}
std::string encodeSection(int sectionY, std::span<const std::uint32_t> base, std::span<const std::uint32_t> extra)
{
    std::string out;
    out.push_back(9);
    out.push_back(extra.empty() ? 1 : 2);
    out.push_back(static_cast<char>(static_cast<std::int8_t>(sectionY)));
    appendStorage(out, base);
    if (!extra.empty()) appendStorage(out, extra);
    return out;
}
std::string encodeBiomes(std::span<const std::array<std::uint16_t, 64>> sections)
{
    std::string out;
    for (std::size_t i = 0; i < sections.size(); ++i) {
        if (i && sections[i] == sections[i - 1]) { out.push_back(static_cast<char>(255)); continue; }
        std::array<std::uint32_t, 4096> expanded{};
        for (int x = 0; x < 16; ++x) for (int z = 0; z < 16; ++z) for (int y = 0; y < 16; ++y)
            expanded[(x << 8) | (z << 4) | y] = sections[i][((y / 4) << 4) | ((z / 4) << 2) | (x / 4)];
        appendStorage(out, expanded);
    }
    return out;
}
std::string encodeLevelChunkPayload(std::span<const std::string> sections, std::string_view biomes, std::string_view actors)
{
    std::string payload;
    for (const auto& section : sections) payload += section;
    payload += biomes;
    payload.push_back(0);
    payload += actors;
    return payload;
}
}
