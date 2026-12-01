#pragma once

namespace tsukuyomi::autotool {

inline constexpr int kSilkTouchEnchantId = 16;

inline constexpr float kSpeedEpsilon = 0.0001f;

inline float fastestSpeed(const float* speeds, int count)
{
    float best = speeds[0];
    for (int slot = 1; slot < count; ++slot) {
        if (speeds[slot] > best) {
            best = speeds[slot];
        }
    }
    return best;
}

inline bool isFastest(float speed, float best)
{
    return speed >= best - kSpeedEpsilon;
}

inline int pickSlot(const float* speeds, const bool* silk, int count, int current)
{
    const float best = fastestSpeed(speeds, count);
    const bool currentIsFastest = isFastest(speeds[current], best);
    if (silk != nullptr) {
        if (currentIsFastest && silk[current]) {
            return current;
        }
        for (int slot = 0; slot < count; ++slot) {
            if (silk[slot] && isFastest(speeds[slot], best)) {
                return slot;
            }
        }
    }
    if (currentIsFastest) {
        return current;
    }
    for (int slot = 0; slot < count; ++slot) {
        if (isFastest(speeds[slot], best)) {
            return slot;
        }
    }
    return current;
}

}
