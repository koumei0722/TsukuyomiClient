#include "hooks/Trampoline.h"
#include "hooks/X64Decode.h"
#include <array>
#include <cstring>
#include <limits>

namespace tsukuyomi::hookengine {
namespace {
bool fits32(std::int64_t value)
{
    return value >= INT32_MIN && value <= INT32_MAX;
}
void absoluteJump(std::vector<std::uint8_t>& out, std::uintptr_t destination)
{
    out.insert(out.end(), {0xFF, 0x25, 0, 0, 0, 0});
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&destination);
    out.insert(out.end(), bytes, bytes + 8);
}
}

TrampolinePlan planTrampoline(const std::uint8_t* code, std::uintptr_t target,
                              std::uintptr_t trampolineAt, std::size_t capacity)
{
    TrampolinePlan plan;
    if (!code) return plan;
    std::array<x64::Insn, 5> instructions{};
    std::size_t count = 0;
    unsigned stolen = 0;
    while (stolen < 5) {
        auto insn = x64::decode(code + stolen, 15);
        if (!insn.length || insn.branch == x64::Insn::Branch::Loop) return plan;
        instructions[count++] = insn;
        const auto start = stolen;
        stolen += insn.length;
        bool ends = insn.branch == x64::Insn::Branch::Ret || insn.branch == x64::Insn::Branch::Jmp;
        if (insn.branch == x64::Insn::Branch::Indirect) {
            std::size_t at = start;
            while (at + 1 < stolen && code[at] != 0xFF) ++at;
            if (at + 1 < stolen) ends = ((code[at + 1] >> 3) & 6) == 4;
        }
        if (insn.branch == x64::Insn::Branch::Jmp && stolen < 5) {
            const auto rel = static_cast<std::int8_t>(code[start + insn.relOffset]);
            const auto destination = static_cast<std::int64_t>(stolen) + rel;
            if (destination >= 0 && destination < 5) {
                plan.stolen = 5;
                return plan;
            }
        }
        if (ends && stolen < 5) {
            for (auto i = stolen; i < 5; ++i) {
                if (code[i] != 0xCC && code[i] != 0x90) {
                    plan.error = HookError::FunctionTooShort;
                    return plan;
                }
            }
            stolen = 5;
        }
    }
    plan.stolen = static_cast<std::uint8_t>(stolen);
    unsigned old = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& insn = instructions[i];
        plan.ipMap.emplace_back(static_cast<std::uint8_t>(old), static_cast<std::uint8_t>(plan.code.size()));
        std::uintptr_t destination = 0;
        if (insn.relSize) {
            std::int32_t rel = 0;
            if (insn.relSize == 1) rel = static_cast<std::int8_t>(code[old + insn.relOffset]);
            else if (insn.relSize == 4) std::memcpy(&rel, code + old + insn.relOffset, 4);
            else return plan;
            destination = target + old + insn.length + rel;
            if (destination >= target && destination < target + stolen) return plan;
        }
        using Branch = x64::Insn::Branch;
        if (insn.branch == Branch::Call && insn.relSize) {
            plan.code.insert(plan.code.end(), {0xFF, 0x15, 2, 0, 0, 0, 0xEB, 8});
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(&destination);
            plan.code.insert(plan.code.end(), bytes, bytes + 8);
        } else if (insn.branch == Branch::Jmp && insn.relSize) {
            absoluteJump(plan.code, destination);
        } else if (insn.branch == Branch::Jcc && insn.relSize) {
            const auto first = code[old + insn.relOffset - 1];
            if ((first & 0xF0) != 0x70 && (first & 0xF0) != 0x80) return plan;
            plan.code.push_back(static_cast<std::uint8_t>(0x70 | (insn.condition ^ 1)));
            plan.code.push_back(14);
            absoluteJump(plan.code, destination);
        } else {
            const auto next = trampolineAt + plan.code.size() + insn.length;
            const auto at = plan.code.size();
            plan.code.insert(plan.code.end(), code + old, code + old + insn.length);
            if (insn.ripRelative || insn.eipRelative) {
                std::int32_t disp = 0;
                std::memcpy(&disp, code + old + insn.dispOffset, 4);
                const auto reference = target + old + insn.length + disp;
                const auto adjusted = static_cast<std::int64_t>(reference) - static_cast<std::int64_t>(next);
                if (!insn.eipRelative && !fits32(adjusted)) {
                    plan.error = HookError::RelocationOutOfRange;
                    return plan;
                }
                const auto encoded = insn.eipRelative
                    ? static_cast<std::uint32_t>(reference) - static_cast<std::uint32_t>(next)
                    : static_cast<std::uint32_t>(static_cast<std::int32_t>(adjusted));
                std::memcpy(plan.code.data() + at + insn.dispOffset, &encoded, 4);
            }
        }
        old += insn.length;
    }
    absoluteJump(plan.code, target + stolen);
    if (plan.code.size() + 14 > capacity || plan.code.size() + 14 > 128) {
        plan.error = HookError::MemoryAlloc;
        return plan;
    }
    absoluteJump(plan.code, 0);
    plan.ok = true;
    plan.error = HookError::Ok;
    return plan;
}
}
