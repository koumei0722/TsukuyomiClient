#pragma once

#include <cstdint>

namespace tsukuyomi::fullhitbox {

bool widenToCell(const std::int32_t cell[3], const float start[3], const float box[6], float out[6]);

bool smallBox(const std::int32_t cell[3], const float box[6]);

}
