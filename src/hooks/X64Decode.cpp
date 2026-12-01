#include "hooks/X64Decode.h"
#include <algorithm>

namespace tsukuyomi::x64 {
Insn decode(const std::uint8_t* code, std::size_t available)
{
    Insn result;
    if (!code) return {};
    const auto limit = (std::min)(available, std::size_t{15});
    std::size_t pos = 0;
    bool operand16 = false, address32 = false;
    std::uint8_t rex = 0;
    while (pos < limit) {
        const auto byte = code[pos];
        bool legacy = true;
        switch (byte) {
        case 0x66: operand16 = true; break;
        case 0x67: address32 = true; break;
        case 0xF0: case 0xF2: case 0xF3:
        case 0x2E: case 0x36: case 0x3E: case 0x26: case 0x64: case 0x65: break;
        default: legacy = false; break;
        }
        if (legacy) rex = 0;
        else if (byte >= 0x40 && byte <= 0x4F) rex = byte;
        else break;
        ++pos;
    }
    if (pos == limit) return {};
    unsigned map = 0;
    bool vector = false;
    auto opcode = code[pos++];
    if (opcode == 0x8F && pos < limit && (code[pos] & 0x1F) >= 8) {
        if (pos + 2 >= limit || rex || operand16) return {};
        map = code[pos] & 0x1F;
        if (map < 8 || map > 10) return {};
        pos += 2;
        opcode = code[pos++];
    } else if (opcode == 0xC4 || opcode == 0xC5 || opcode == 0x62) {
        vector = true;
        if (rex || operand16) return {};
        if (opcode == 0xC5) {
            if (pos + 1 >= limit) return {};
            ++pos;
            map = 1;
        } else if (opcode == 0xC4) {
            if (pos + 2 >= limit) return {};
            map = code[pos] & 0x1F;
            pos += 2;
        } else {
            if (pos + 3 >= limit || (code[pos] & 0x0C) || !(code[pos + 1] & 4)) return {};
            map = code[pos] & 3;
            pos += 3;
        }
        if (map < 1 || map > 3) return {};
        opcode = code[pos++];
    } else if (opcode == 0x0F) {
        if (pos == limit) return {};
        map = 1;
        opcode = code[pos++];
        if (opcode == 0x38 || opcode == 0x3A) {
            map = opcode == 0x38 ? 2 : 3;
            if (pos == limit) return {};
            opcode = code[pos++];
        }
    }
    const unsigned iz = operand16 && !(rex & 8) ? 2 : 4;
    bool modrm = false;
    unsigned immediate = 0;
    if (map >= 2) {
        modrm = true;
        immediate = map == 3 || map == 8 ? 1 : map == 10 ? 4 : 0;
    } else if (map == 1) {
        modrm = true;
        switch (opcode) {
        case 0x04: case 0x0A: case 0x0C: case 0x0F: case 0x25: case 0x27:
        case 0x36: case 0x39: case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F:
            return {};
        case 0x05: case 0x06: case 0x07: case 0x08: case 0x09: case 0x0B: case 0x0E:
        case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x37:
        case 0x77: case 0xA0: case 0xA1: case 0xA2: case 0xA8: case 0xA9: case 0xAA:
            modrm = false; break;
        case 0x70: case 0x71: case 0x72: case 0x73: case 0xA4: case 0xAC:
        case 0xBA: case 0xC2: case 0xC4: case 0xC5: case 0xC6:
            immediate = 1; break;
        default: break;
        }
        if (!vector && opcode >= 0x80 && opcode <= 0x8F) {
            modrm = false;
            immediate = 4;
            result.branch = Insn::Branch::Jcc;
            result.condition = opcode & 15;
            result.relSize = 4;
        }
        if (!vector && opcode >= 0xC8 && opcode <= 0xCF) modrm = false;
        if (vector && ((opcode >= 0x80 && opcode <= 0xAF && !(opcode >= 0x90 && opcode <= 0x99)) || opcode < 0x10)) return {};
    } else {
        if (opcode < 0x40) {
            const auto low = opcode & 7;
            if (low <= 3) modrm = true;
            else if (low == 4) immediate = 1;
            else if (low == 5) immediate = iz;
            else return {};
        } else if (opcode >= 0x50 && opcode <= 0x5F) {
        } else if (opcode >= 0x70 && opcode <= 0x7F) {
            immediate = 1;
            result.branch = Insn::Branch::Jcc;
            result.relSize = 1;
            result.condition = opcode & 15;
        } else if (opcode >= 0x80 && opcode <= 0x8F) {
            if (opcode == 0x82) return {};
            modrm = true;
            if (opcode == 0x80 || opcode == 0x83) immediate = 1;
            if (opcode == 0x81) immediate = iz;
        } else if (opcode >= 0x90 && opcode <= 0x9F) {
            if (opcode == 0x9A) return {};
        } else if (opcode >= 0xA0 && opcode <= 0xA3) {
            immediate = address32 ? 4 : 8;
        } else if (opcode >= 0xA4 && opcode <= 0xAF) {
            if (opcode == 0xA8) immediate = 1;
            if (opcode == 0xA9) immediate = iz;
        } else if (opcode >= 0xB0 && opcode <= 0xBF) {
            immediate = opcode < 0xB8 ? 1 : (rex & 8) ? 8 : iz;
        } else if (opcode >= 0xD8 && opcode <= 0xDF) {
            modrm = true;
        } else {
            switch (opcode) {
            case 0x63: modrm = true; break;
            case 0x68: immediate = operand16 ? 2 : 4; break;
            case 0x69: modrm = true; immediate = iz; break;
            case 0x6A: immediate = 1; break;
            case 0x6B: modrm = true; immediate = 1; break;
            case 0x6C: case 0x6D: case 0x6E: case 0x6F: break;
            case 0xC0: case 0xC1: case 0xC6: modrm = true; immediate = 1; break;
            case 0xC7: modrm = true; immediate = iz; break;
            case 0xC2: case 0xCA: immediate = 2; [[fallthrough]];
            case 0xC3: case 0xCB: result.branch = Insn::Branch::Ret; break;
            case 0xC8: immediate = 3; break;
            case 0xCF: result.branch = Insn::Branch::Ret; break;
            case 0xC9: case 0xCC: break;
            case 0xCD: immediate = 1; break;
            case 0xD0: case 0xD1: case 0xD2: case 0xD3: modrm = true; break;
            case 0xD7: break;
            case 0xE0: case 0xE1: case 0xE2: case 0xE3:
                result.branch = Insn::Branch::Loop; result.relSize = 1; immediate = 1; break;
            case 0xE4: case 0xE5: case 0xE6: case 0xE7: immediate = 1; break;
            case 0xE8: case 0xE9:
                result.branch = opcode == 0xE8 ? Insn::Branch::Call : Insn::Branch::Jmp;
                result.relSize = 4; immediate = 4; break;
            case 0xEB: result.branch = Insn::Branch::Jmp; result.relSize = 1; immediate = 1; break;
            case 0xEC: case 0xED: case 0xEE: case 0xEF:
            case 0xF1: case 0xF4: case 0xF5: case 0xF8: case 0xF9:
            case 0xFA: case 0xFB: case 0xFC: case 0xFD: break;
            case 0xF6: case 0xF7: case 0xFE: case 0xFF: modrm = true; break;
            default: return {};
            }
        }
    }
    if (modrm) {
        if (pos == limit) return {};
        const auto byte = code[pos++];
        const auto mod = byte >> 6, reg = (byte >> 3) & 7, rm = byte & 7;
        if (map == 0) {
            if ((opcode == 0xF6 || opcode == 0xF7) && reg <= 1) immediate = opcode == 0xF6 ? 1 : iz;
            if (opcode == 0xFF && reg >= 2 && reg <= 5) result.branch = Insn::Branch::Indirect;
            if (opcode == 0xC7 && byte == 0xF8) {
                result.branch = Insn::Branch::Jcc;
                result.relSize = static_cast<std::uint8_t>(iz);
            }
        }
        unsigned displacement = mod == 1 ? 1 : mod == 2 ? 4 : 0;
        if (mod != 3 && rm == 4) {
            if (pos == limit) return {};
            const auto sib = code[pos++];
            if (mod == 0 && (sib & 7) == 5) displacement = 4;
        }
        if (mod == 0 && rm == 5) {
            displacement = 4;
            result.ripRelative = !address32;
            result.eipRelative = address32;
            result.dispOffset = static_cast<std::uint8_t>(pos);
        }
        pos += displacement;
    }
    if (result.relSize) result.relOffset = static_cast<std::uint8_t>(pos);
    pos += immediate;
    if (pos > limit) return {};
    result.length = static_cast<std::uint8_t>(pos);
    return result;
}
}
