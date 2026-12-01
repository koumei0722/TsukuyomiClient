#pragma once
#include "hooks/HookEngine.h"
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace tsukuyomi::hookengine {
struct TrampolinePlan {
    bool ok = false;
    HookError error = HookError::UnsupportedInstruction;
    std::uint8_t stolen = 0;
    std::vector<std::uint8_t> code;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> ipMap;
};
TrampolinePlan planTrampoline(const std::uint8_t* code, std::uintptr_t target,
                              std::uintptr_t trampolineAt, std::size_t capacity);
}
