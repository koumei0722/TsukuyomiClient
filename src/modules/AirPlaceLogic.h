#pragma once

#include <cstdint>

namespace tsukuyomi::airplacelogic {

struct Aim {
    bool ok = false;
    std::int32_t pos[3]{};
    int face = 0;
    float point[3]{};
    float distance = 0.0F;
};

Aim aimAt(const float start[3], const float dir[3], float distance);

inline constexpr std::int32_t kKindBlock = 0;
inline constexpr std::int32_t kKindNone = 3;
bool keepGameHit(std::int32_t kind, const std::int32_t gamePos[3], const float gamePoint[3], const float start[3],
                 const Aim& aim);

float stepDistance(float current, int notches, float step, float lo, float hi);

float reachCap(float rayLength, float lo, float hi);

float usedDistance(float setting, float rayLength);

}
