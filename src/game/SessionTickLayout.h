#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace tsukuyomi::sessiontick {

inline constexpr std::size_t kReturnOffset = 9, kFinishOffset = 0x42, kCatchupFinishOffset = 0x46;

inline bool siteLooksRight(std::span<const std::uint8_t> code, bool catchup)
{
    constexpr std::uint8_t kBody[] = {
        0x48,0x8B,0x4B,0x40,0xE8,0,0,0,0,0x90,0x48,0x8B,0x4B,0x48,0x48,0x85,0xC9,0x74,0x13,
        0x48,0x8B,0x41,0x10,0x48,0x83,0xC1,0x10,0x48,0x8B,0x40,0x20,0xFF,0x15,0,0,0,0,0x90,
        0x48,0x8B,0x4B,0x50,0x48,0x85,0xC9,0x74,0x13,0x48,0x8B,0x01,0x48,0x8B,0x40,0x20,
        0xFF,0x15,0,0,0,0,0x90,0x0F,0x1F,0x44,0,0
    };
    static_assert(sizeof(kBody) == kFinishOffset);
    constexpr std::uint8_t kFirstEnd[] = {0x48,0x8D,0x5D,0x10,0x48,0x89,0xD9,0xE8};
    constexpr std::uint8_t kCatchupPad[] = {0x66,0x0F,0x1F,0x84,0,0,0,0,0};
    if (code.size() < (catchup ? kCatchupFinishOffset + 6 : kFinishOffset + sizeof(kFirstEnd))) return false;
    for (std::size_t i = 0; i < 0x3D; ++i) {
        if ((i >= 5 && i < 9) || (i >= 0x21 && i < 0x25) || (i >= 0x38 && i < 0x3C)) continue;
        const std::uint8_t expected = catchup && i == 0x2E ? 0x17 : kBody[i];
        if (code[i] != expected) return false;
    }
    if (!catchup) {
        for (std::size_t i = 0x3D; i < kFinishOffset; ++i)
            if (code[i] != kBody[i]) return false;
        for (std::size_t i = 0; i < sizeof(kFirstEnd); ++i)
            if (code[kFinishOffset + i] != kFirstEnd[i]) return false;
        return true;
    }
    for (std::size_t i = 0; i < sizeof(kCatchupPad); ++i)
        if (code[0x3D + i] != kCatchupPad[i]) return false;
    return code[kCatchupFinishOffset] == 0xE8 && code[kCatchupFinishOffset + 5] == 0x49;
}

}
