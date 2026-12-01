#include "game/FullBlockHitboxLogic.h"

#include <algorithm>

namespace tsukuyomi::fullhitbox {

bool smallBox(const std::int32_t cell[3], const float box[6])
{
    bool covers = true;
    for (int axis = 0; axis < 3; ++axis) {
        const float lo = box[axis];
        const float hi = box[axis + 3];
        if (!(lo < hi)) return false;
        const float cellLo = static_cast<float>(cell[axis]);
        const float cellHi = cellLo + 1.0f;
        if (!(lo < cellHi && hi > cellLo)) return false;
        if (lo > cellLo || hi < cellHi) covers = false;
    }
    return !covers;
}

bool widenToCell(const std::int32_t cell[3], const float start[3], const float box[6], float out[6])
{
    if (!smallBox(cell, box)) return false;
    bool startInside = true;
    for (int axis = 0; axis < 3; ++axis) {
        const float cellLo = static_cast<float>(cell[axis]);
        if (!(start[axis] > cellLo && start[axis] < cellLo + 1.0f)) startInside = false;
    }
    if (startInside) return false;
    for (int axis = 0; axis < 3; ++axis) {
        const float cellLo = static_cast<float>(cell[axis]);
        out[axis] = std::min(box[axis], cellLo);
        out[axis + 3] = std::max(box[axis + 3], cellLo + 1.0f);
    }
    return true;
}

}
