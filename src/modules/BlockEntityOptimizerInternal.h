#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace tsukuyomi {
class HookManager;
class Scanner;
}

namespace tsukuyomi::beoptimizer {

extern std::atomic<bool> g_freeze;

bool installChunkTick(const Scanner& scanner, HookManager& hooks);

void removeEventTap();
bool readBlockActorPosition(void* be, int* out);

bool perBlockEntityTicks();

inline const std::byte* findPattern(const std::byte* begin, const std::byte* end, std::initializer_list<int> pattern)
{
    const std::size_t n = pattern.size();
    for (const std::byte* at = begin; at + n <= end; ++at) {
        std::size_t i = 0;
        for (const int p : pattern) {
            if (p >= 0 && std::to_integer<int>(at[i]) != p) break;
            ++i;
        }
        if (i == n) return at;
    }
    return nullptr;
}

inline std::int32_t readImm32(const std::byte* at)
{
    std::int32_t value = 0;
    std::memcpy(&value, at, sizeof(value));
    return value;
}

}
