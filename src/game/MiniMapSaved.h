#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "game/TerrainCacheStore.h"

namespace tsukuyomi::minimap {

struct SavedCell {
    std::uint32_t block = 0;
    std::uint16_t biome = 0;
    std::int16_t y = 0;
    bool found = false;
};
using SavedColumnCells = std::array<SavedCell, 256>;

bool readSavedColumn(const terraincache::StoredColumn& column, std::span<const std::uint32_t> skip, int maxY,
                     SavedColumnCells& out);

}
