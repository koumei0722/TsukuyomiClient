#include "modules/AirPlaceLogic.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace tsukuyomi::airplacelogic {

Aim aimAt(const float start[3], const float dir[3], float distance)
{
    Aim aim;
    if (start == nullptr || dir == nullptr || !std::isfinite(distance) || distance <= 0.0F) return aim;
    double n[3]{};
    double length = 0.0;
    for (int a = 0; a < 3; ++a) {
        if (!std::isfinite(start[a]) || !std::isfinite(dir[a])) return aim;
        length += static_cast<double>(dir[a]) * dir[a];
    }
    length = std::sqrt(length);
    if (length < 1e-6) return aim;
    for (int a = 0; a < 3; ++a) n[a] = dir[a] / length;

    double cell[3]{};
    for (int a = 0; a < 3; ++a) {
        cell[a] = std::floor(static_cast<double>(start[a]) + n[a] * distance);
        if (std::abs(cell[a]) > 3.0e7) return aim;
    }
    double enter = -std::numeric_limits<double>::infinity();
    int axis = -1;
    for (int a = 0; a < 3; ++a) {
        if (std::abs(n[a]) < 1e-12) continue;
        const double plane = n[a] > 0.0 ? cell[a] : cell[a] + 1.0;
        const double t = (plane - start[a]) / n[a];
        if (t > enter) { enter = t; axis = a; }
    }
    if (axis < 0 || enter <= 0.0) return aim;

    static constexpr int kFaceOf[3][2] = {{4, 5}, {0, 1}, {2, 3}};
    aim.face = kFaceOf[axis][n[axis] > 0.0 ? 0 : 1];
    for (int a = 0; a < 3; ++a) {
        aim.pos[a] = static_cast<std::int32_t>(cell[a]);
        double p = start[a] + n[a] * enter;
        if (a == axis) p = n[a] > 0.0 ? cell[a] : cell[a] + 1.0;
        aim.point[a] = static_cast<float>(std::clamp(p, cell[a], cell[a] + 1.0));
    }
    aim.distance = static_cast<float>(enter);
    aim.ok = true;
    return aim;
}

bool keepGameHit(std::int32_t kind, const std::int32_t gamePos[3], const float gamePoint[3], const float start[3],
                 const Aim& aim)
{
    if (!aim.ok) return true;
    if (kind == kKindNone) return false;
    if (kind == kKindBlock && gamePos != nullptr && gamePos[0] == aim.pos[0] && gamePos[1] == aim.pos[1]
        && gamePos[2] == aim.pos[2]) {
        return true;
    }
    if (gamePoint == nullptr || start == nullptr) return true;
    double d = 0.0;
    for (int a = 0; a < 3; ++a) {
        if (!std::isfinite(gamePoint[a])) return true;
        const double v = static_cast<double>(gamePoint[a]) - start[a];
        d += v * v;
    }
    return std::sqrt(d) <= static_cast<double>(aim.distance) + 1e-4;
}

float stepDistance(float current, int notches, float step, float lo, float hi)
{
    if (!std::isfinite(current)) current = lo;
    if (!(step > 0.0F)) return std::clamp(current, lo, hi);
    const float stepped = std::round(current / step + static_cast<float>(notches)) * step;
    return std::clamp(stepped, lo, hi);
}

float reachCap(float rayLength, float lo, float hi)
{
    if (!std::isfinite(rayLength) || !(rayLength > 0.0F)) return hi;
    return std::clamp(std::ceil(rayLength - 1e-4F), lo, hi);
}

float usedDistance(float setting, float rayLength)
{
    if (!std::isfinite(rayLength) || !(rayLength > 0.0F)) return setting;
    return std::min(setting, rayLength);
}

}
