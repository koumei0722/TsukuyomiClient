#pragma once
#include <cstddef>
#include <cstdint>

namespace tsukuyomi::x64 {
struct Insn {
    std::uint8_t length = 0;
    bool ripRelative = false;
    std::uint8_t dispOffset = 0;
    enum class Branch : std::uint8_t { None, Jmp, Jcc, Call, Ret, Loop, Indirect } branch = Branch::None;
    std::uint8_t relOffset = 0, relSize = 0;
    std::uint8_t condition = 0;
    bool eipRelative = false;
};
Insn decode(const std::uint8_t* code, std::size_t available);
}
