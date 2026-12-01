#include "memory/Pattern.h"

#include <Windows.h>
#include <immintrin.h>

#include <bit>
#include <cstring>

namespace tsukuyomi::pattern {

namespace {

int hexDigit(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

int commonness(std::uint8_t b)
{
    switch (b) {
    case 0x00: case 0xFF: case 0xCC: return 9;
    case 0x48: case 0x8B: case 0x89: return 8;
    case 0x0F: case 0x4C: case 0x24: case 0x8D: case 0xE8: case 0x44: return 6;
    case 0x41: case 0x49: case 0x45: case 0x83: case 0xC0: case 0x85: case 0x01: case 0x10:
    case 0x08: case 0x20: case 0x18: case 0x28: case 0x30: case 0x40: case 0x38: case 0x50:
    case 0x74: case 0x75: case 0xC3: case 0x4D: case 0x33: case 0xC7: case 0x84: case 0x90:
        return 4;
    default:
        return 0;
    }
}

bool full(const Element& e)
{
    return e.mask == 0xFF;
}

void chooseAnchor(Pattern& p)
{
    int best = 1 << 30;
    for (std::size_t i = 0; i + 1 < p.elements.size(); ++i) {
        if (full(p.elements[i]) && full(p.elements[i + 1])) {
            const int cost = commonness(p.elements[i].value) + commonness(p.elements[i + 1].value);
            if (cost < best) {
                best = cost;
                p.anchor = i;
                p.pairAnchor = true;
            }
        }
    }
    if (p.pairAnchor) {
        return;
    }
    for (std::size_t i = 0; i < p.elements.size(); ++i) {
        if (full(p.elements[i]) && commonness(p.elements[i].value) < best) {
            best = commonness(p.elements[i].value);
            p.anchor = i;
        }
    }
}

bool hasAvx2()
{
    static const bool yes = IsProcessorFeaturePresent(40) != 0;
    return yes;
}

const std::byte* scanPairAvx2(const std::uint8_t* first, const std::uint8_t* last, const Pattern& p)
{
    const __m256i v0 = _mm256_set1_epi8(static_cast<char>(p.elements[p.anchor].value));
    const __m256i v1 = _mm256_set1_epi8(static_cast<char>(p.elements[p.anchor + 1].value));
    const std::uint8_t* q = first;
    const std::byte* found = nullptr;
    while (found == nullptr && last - q >= 31) {
        const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(q));
        const __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(q + 1));
        auto bits = static_cast<std::uint32_t>(
            _mm256_movemask_epi8(_mm256_and_si256(_mm256_cmpeq_epi8(a, v0), _mm256_cmpeq_epi8(b, v1))));
        while (bits != 0) {
            const auto* candidate = reinterpret_cast<const std::byte*>(q + std::countr_zero(bits) - p.anchor);
            if (matchesAt(candidate, p)) {
                found = candidate;
                break;
            }
            bits &= bits - 1;
        }
        q += 32;
    }
    _mm256_zeroupper();
    if (found != nullptr) {
        return found;
    }
    for (; q <= last; ++q) {
        if (q[0] == p.elements[p.anchor].value && q[1] == p.elements[p.anchor + 1].value) {
            const auto* candidate = reinterpret_cast<const std::byte*>(q - p.anchor);
            if (matchesAt(candidate, p)) {
                return candidate;
            }
        }
    }
    return nullptr;
}

const std::byte* scanSse2(const std::uint8_t* first, const std::uint8_t* last, const Pattern& p)
{
    const std::uint8_t b0 = p.elements[p.anchor].value;
    const std::uint8_t b1 = p.pairAnchor ? p.elements[p.anchor + 1].value : 0;
    const __m128i v0 = _mm_set1_epi8(static_cast<char>(b0));
    const __m128i v1 = _mm_set1_epi8(static_cast<char>(b1));
    const std::uint8_t* q = first;
    while (last - q >= 15) {
        __m128i eq = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(q)), v0);
        if (p.pairAnchor) {
            eq = _mm_and_si128(eq, _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(q + 1)), v1));
        }
        auto bits = static_cast<std::uint32_t>(_mm_movemask_epi8(eq));
        while (bits != 0) {
            const auto* candidate = reinterpret_cast<const std::byte*>(q + std::countr_zero(bits) - p.anchor);
            if (matchesAt(candidate, p)) {
                return candidate;
            }
            bits &= bits - 1;
        }
        q += 16;
    }
    for (; q <= last; ++q) {
        if (q[0] == b0 && (!p.pairAnchor || q[1] == b1)) {
            const auto* candidate = reinterpret_cast<const std::byte*>(q - p.anchor);
            if (matchesAt(candidate, p)) {
                return candidate;
            }
        }
    }
    return nullptr;
}

}

std::optional<Pattern> parse(std::string_view text)
{
    Pattern p;
    std::size_t at = 0;
    while (at < text.size()) {
        if (text[at] == ' ') {
            ++at;
            continue;
        }
        std::size_t end = text.find(' ', at);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        const std::string_view word = text.substr(at, end - at);
        at = end;
        if (word.size() == 1) {
            if (word[0] != '?') {
                return std::nullopt;
            }
            p.elements.push_back(Element{});
            continue;
        }
        if (word.size() != 2) {
            return std::nullopt;
        }
        Element e;
        for (int i = 0; i < 2; ++i) {
            const int shift = i == 0 ? 4 : 0;
            if (word[i] == '?') {
                continue;
            }
            const int digit = hexDigit(word[i]);
            if (digit < 0) {
                return std::nullopt;
            }
            e.value = static_cast<std::uint8_t>(e.value | (digit << shift));
            e.mask = static_cast<std::uint8_t>(e.mask | (0xF << shift));
        }
        p.elements.push_back(e);
    }
    const Element* firstMasked = nullptr;
    for (const Element& e : p.elements) {
        if (e.mask != 0) {
            firstMasked = &e;
            break;
        }
    }
    if (firstMasked == nullptr || !full(*firstMasked)) {
        return std::nullopt;
    }
    chooseAnchor(p);
    return p;
}

bool matchesAt(const std::byte* at, const Pattern& pattern)
{
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(at);
    for (std::size_t i = 0; i < pattern.elements.size(); ++i) {
        const Element& e = pattern.elements[i];
        if ((bytes[i] & e.mask) != e.value) {
            return false;
        }
    }
    return true;
}

const std::byte* find(const std::byte* begin, const std::byte* end, const Pattern& pattern)
{
    const std::size_t n = pattern.size();
    if (n == 0 || begin == nullptr || end < begin || static_cast<std::size_t>(end - begin) < n) {
        return nullptr;
    }
    const auto* const base = reinterpret_cast<const std::uint8_t*>(begin);
    const std::uint8_t* const first = base + pattern.anchor;
    const std::uint8_t* const last = base + (static_cast<std::size_t>(end - begin) - n) + pattern.anchor;
    if (pattern.pairAnchor && hasAvx2()) {
        return scanPairAvx2(first, last, pattern);
    }
    return scanSse2(first, last, pattern);
}

}
