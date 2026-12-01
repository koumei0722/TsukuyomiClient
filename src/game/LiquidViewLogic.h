#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "game/Structure.h"

namespace tsukuyomi::liquid {

enum class Kind : std::uint8_t { None = 0, Water = 1, Lava = 2 };

inline constexpr std::uint8_t kWaterColor = 1;
inline constexpr std::uint8_t kLavaColor = 2;

Kind kindOfName(std::string_view name);

int depthOf(const std::vector<structure::StateValue>& states);

inline bool isSource(int depth) { return depth == 0; }

struct SourceCell {
    std::int32_t x = 0, y = 0, z = 0;
    std::uint8_t color = 0;
    bool operator==(const SourceCell&) const = default;
};

}
