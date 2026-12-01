#include "game/MiniMapSaved.h"

#include <algorithm>
#include <bit>
#include <optional>
#include <string_view>
#include <vector>

namespace tsukuyomi::minimap {
namespace {

struct Storage {
    unsigned bits = 0;
    std::string_view words;
    std::vector<std::uint32_t> palette;

    std::optional<std::uint32_t> at(unsigned index) const
    {
        if (bits == 0) {
            return palette[0];
        }
        const unsigned per = 32 / bits;
        const std::size_t byte = static_cast<std::size_t>(index / per) * 4;
        std::uint32_t word = 0;
        for (int b = 0; b < 4; ++b) {
            word |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(words[byte + static_cast<std::size_t>(b)])) << (b * 8);
        }
        const std::uint32_t paletteIndex = (word >> ((index % per) * bits)) & ((std::uint32_t{1} << bits) - 1);
        return paletteIndex < palette.size() ? std::optional{palette[paletteIndex]} : std::nullopt;
    }
};

std::optional<std::uint32_t> readVarUInt(std::string_view& in)
{
    std::uint32_t value = 0;
    for (int shift = 0; shift < 35; shift += 7) {
        if (in.empty()) {
            return std::nullopt;
        }
        const auto byte = static_cast<std::uint8_t>(in.front());
        in.remove_prefix(1);
        value |= static_cast<std::uint32_t>(byte & 0x7F) << shift;
        if ((byte & 0x80) == 0) {
            return value;
        }
    }
    return std::nullopt;
}

std::optional<std::uint32_t> readVarInt(std::string_view& in)
{
    const auto raw = readVarUInt(in);
    if (!raw) {
        return std::nullopt;
    }
    return (*raw >> 1) ^ (0u - (*raw & 1u));
}

std::optional<Storage> readStorage(std::string_view& in)
{
    if (in.empty()) {
        return std::nullopt;
    }
    const auto head = static_cast<std::uint8_t>(in.front());
    in.remove_prefix(1);
    Storage out;
    out.bits = head >> 1;
    if ((head & 1) == 0 || out.bits > 16) {
        return std::nullopt;
    }
    if (out.bits == 0) {
        const auto id = readVarInt(in);
        if (!id) {
            return std::nullopt;
        }
        out.palette.push_back(*id);
        return out;
    }
    const unsigned per = 32 / out.bits;
    const std::size_t bytes = static_cast<std::size_t>((4096 + per - 1) / per) * 4;
    if (in.size() < bytes) {
        return std::nullopt;
    }
    out.words = in.substr(0, bytes);
    in.remove_prefix(bytes);
    const auto count = readVarInt(in);
    if (!count || *count == 0 || *count > 65536) {
        return std::nullopt;
    }
    out.palette.reserve(*count);
    for (std::uint32_t i = 0; i < *count; ++i) {
        const auto id = readVarInt(in);
        if (!id) {
            return std::nullopt;
        }
        out.palette.push_back(*id);
    }
    return out;
}

bool readBiomes(std::string_view in, std::size_t expected, std::vector<Storage>& out, std::vector<std::size_t>& sections)
{
    while (!in.empty()) {
        if (sections.size() == expected) return false;
        if (static_cast<std::uint8_t>(in.front()) == 255) {
            in.remove_prefix(1);
            if (out.empty()) {
                return false;
            }
            sections.push_back(out.size() - 1);
            continue;
        }
        auto storage = readStorage(in);
        if (!storage) {
            return false;
        }
        sections.push_back(out.size());
        out.push_back(std::move(*storage));
    }
    return sections.size() == expected;
}

}

bool readSavedColumn(const terraincache::StoredColumn& column, std::span<const std::uint32_t> skip, int maxY,
                     SavedColumnCells& out)
{
    out.fill(SavedCell{});
    int remaining = 256;
    const int count = static_cast<int>(column.sections.size());
    for (int section = count - 1; section >= 0 && remaining > 0; --section) {
        const int baseY = (column.minSectionY + section) * 16;
        if (baseY > maxY || column.sections[static_cast<std::size_t>(section)].empty()) {
            continue;
        }
        std::string_view in = column.sections[static_cast<std::size_t>(section)];
        if (in.size() < 3) {
            return false;
        }
        in.remove_prefix(3);
        const auto storage = readStorage(in);
        if (!storage) {
            return false;
        }
        if (storage->bits == 0 && std::binary_search(skip.begin(), skip.end(), storage->palette[0])) {
            continue;
        }
        for (int z = 0; z < 16; ++z) {
            for (int x = 0; x < 16; ++x) {
                SavedCell& cell = out[static_cast<std::size_t>((z << 4) | x)];
                if (cell.found) {
                    continue;
                }
                for (int y = 15; y >= 0; --y) {
                    const int worldY = baseY + y;
                    if (worldY > maxY) {
                        continue;
                    }
                    const auto id = storage->at(static_cast<unsigned>((x << 8) | (z << 4) | y));
                    if (!id) return false;
                    if (!std::binary_search(skip.begin(), skip.end(), *id)) {
                        cell.block = *id;
                        cell.y = static_cast<std::int16_t>(worldY);
                        cell.found = true;
                        --remaining;
                        break;
                    }
                }
            }
        }
    }
    std::vector<Storage> biomes;
    std::vector<std::size_t> sections;
    if (column.biomes.empty() || !readBiomes(column.biomes, column.sections.size(), biomes, sections)) return false;
    {
        for (int z = 0; z < 16; ++z) {
            for (int x = 0; x < 16; ++x) {
                SavedCell& cell = out[static_cast<std::size_t>((z << 4) | x)];
                if (!cell.found) {
                    continue;
                }
                const int section = (static_cast<int>(cell.y) >> 4) - column.minSectionY;
                if (section >= 0 && section < count) {
                    const auto biome = biomes[sections[static_cast<std::size_t>(section)]].at(static_cast<unsigned>((x << 8) | (z << 4) | (cell.y & 15)));
                    if (!biome || *biome > UINT16_MAX) return false;
                    cell.biome = static_cast<std::uint16_t>(*biome);
                } else return false;
            }
        }
    }
    return true;
}

}
