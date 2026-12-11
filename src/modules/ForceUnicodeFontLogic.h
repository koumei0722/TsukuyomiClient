#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace tsukuyomi::unifont {

struct Fields {
    int defaultFont = -1;
    int unicodeFont = -1;
    int uiFont = -1;
};

inline std::int32_t readI32(const std::uint8_t* at)
{
    std::int32_t value = 0;
    std::memcpy(&value, at, sizeof(value));
    return value;
}

inline bool fieldOk(int field) { return field >= 0x40 && field < 0x400 && field % 8 == 0; }

inline int fieldAfterName(const std::uint8_t* code, std::size_t size, const char* name)
{
    for (std::size_t p = 2; p + 8 <= size && p < 0x100; ++p) {
        if (std::memcmp(code + p, name, 8) != 0) continue;
        if ((code[p - 2] & 0xF0) != 0x40 || (code[p - 1] & 0xF8) != 0xB8) continue;
        const std::size_t second = p + 8 + 3;
        if (second + 10 > size || (code[second] & 0xF0) != 0x40 || (code[second + 1] & 0xF8) != 0xB8
            || std::memcmp(code + second + 2, name + 3, 8) != 0) {
            continue;
        }
        const std::size_t jump = second + 10 + 4 + 3;
        std::size_t target = 0;
        if (jump + 2 <= size && code[jump] == 0x74) {
            target = jump + 2 + static_cast<std::int8_t>(code[jump + 1]);
        } else if (jump + 6 <= size && code[jump] == 0x0F && code[jump + 1] == 0x84) {
            target = jump + 6 + static_cast<std::size_t>(static_cast<std::ptrdiff_t>(readI32(code + jump + 2)));
        } else {
            return -1;
        }
        if (target + 5 > size || code[target] != 0xB8) return -1;
        const int field = readI32(code + target + 1);
        return fieldOk(field) ? field : -1;
    }
    return -1;
}

inline Fields parseFields(const std::uint8_t* code, std::size_t size)
{
    Fields out;
    if (size >= 30 && code[0] == 0xB8 && code[25] == 0xB8) {
        const int ui = readI32(code + 26);
        if (fieldOk(ui)) out.uiFont = ui;
    }
    out.defaultFont = fieldAfterName(code, size, "DefaultFont");
    out.unicodeFont = fieldAfterName(code, size, "UnicodeFont");
    if (out.uiFont < 0 || out.defaultFont < 0 || out.unicodeFont < 0 || out.uiFont == out.defaultFont
        || out.uiFont == out.unicodeFont || out.defaultFont == out.unicodeFont) {
        return Fields{};
    }
    return out;
}

struct Entry {
    std::uintptr_t font = 0;
    std::uintptr_t control = 0;
    std::uintptr_t vtable = 0;
};

struct Snapshot {
    std::uintptr_t table = 0;
    std::uint64_t count = 0;
    std::uint64_t unicodeIndex = 0, defaultIndex = 0, uiIndex = 0;
    Entry unicode, defaultFont, uiFont;
};

inline bool snapshotOk(const Snapshot& s)
{
    if (s.count == 0 || s.count > 256) return false;
    if (s.unicodeIndex >= s.count || s.defaultIndex >= s.count || s.uiIndex >= s.count) return false;
    if (s.unicodeIndex == s.defaultIndex || s.unicodeIndex == s.uiIndex || s.defaultIndex == s.uiIndex) return false;
    if (s.unicode.font == 0 || s.unicode.control == 0 || s.unicode.vtable == 0) return false;
    return true;
}

inline bool sameKind(const Entry& entry, const Entry& unicode)
{
    return entry.font != 0 && entry.vtable != 0 && entry.vtable == unicode.vtable;
}

}
