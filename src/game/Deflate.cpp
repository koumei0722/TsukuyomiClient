#include "game/Deflate.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace tsukuyomi::deflate {
namespace {
struct Bits {
    std::string out;
    std::uint64_t value = 0;
    unsigned count = 0;
    void put(unsigned v, unsigned n) {
        value |= static_cast<std::uint64_t>(v) << count; count += n;
        while (count >= 8) { out.push_back(static_cast<char>(value)); value >>= 8; count -= 8; }
    }
    void symbol(unsigned s) {
        unsigned code = 0, n = 0;
        if (s < 144) { code = s + 0x30; n = 8; }
        else if (s < 256) { code = s - 144 + 0x190; n = 9; }
        else if (s < 280) { code = s - 256; n = 7; }
        else { code = s - 280 + 0xc0; n = 8; }
        unsigned reversed = 0;
        for (unsigned i = 0; i < n; ++i) { reversed = (reversed << 1) | (code & 1); code >>= 1; }
        put(reversed, n);
    }
    std::string finish() { if (count) out.push_back(static_cast<char>(value)); return std::move(out); }
};
constexpr unsigned lengths[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
constexpr unsigned lengthBits[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
constexpr unsigned distances[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
constexpr unsigned distanceBits[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
}
std::string compress(std::string_view input)
{
    Bits bits; bits.put(3, 3);
    constexpr std::size_t none = static_cast<std::size_t>(-1);
    std::vector<std::size_t> heads(65536, none), chain(32768, none);
    const auto hash = [&](std::size_t p) {
        return ((static_cast<unsigned char>(input[p]) * 251u + static_cast<unsigned char>(input[p+1])) * 251u
                + static_cast<unsigned char>(input[p+2])) & 65535u;
    };
    const auto insert = [&](std::size_t p) {
        if (input.size() - p < 3) return;
        auto& head = heads[hash(p)]; chain[p & 32767] = head; head = p;
    };
    for (std::size_t p = 0; p < input.size();) {
        unsigned best = 0, distance = 0;
        if (input.size() - p >= 3) {
            auto candidate = heads[hash(p)];
            for (int steps = 0; steps < 32 && candidate != none && candidate < p && p - candidate <= 32768; ++steps) {
                unsigned n = 0;
                const auto limit = (std::min)(std::size_t{258}, input.size() - p);
                while (n < limit && input[candidate + n] == input[p + n]) ++n;
                if (n > best) { best = n; distance = static_cast<unsigned>(p - candidate); if (n == limit) break; }
                const auto next = chain[candidate & 32767];
                if (next >= candidate) break;
                candidate = next;
            }
        }
        if (best >= 3) {
            unsigned l = 0, d = 0;
            while (l < 28 && lengths[l + 1] <= best) ++l;
            while (d < 29 && distances[d + 1] <= distance) ++d;
            bits.symbol(257 + l); bits.put(best - lengths[l], lengthBits[l]);
            unsigned reverse = 0, v = d;
            for (int i = 0; i < 5; ++i) { reverse = (reverse << 1) | (v & 1); v >>= 1; }
            bits.put(reverse, 5); bits.put(distance - distances[d], distanceBits[d]);
            for (unsigned i = 0; i < best; ++i) insert(p + i);
            p += best;
        } else { bits.symbol(static_cast<unsigned char>(input[p])); insert(p); ++p; }
    }
    bits.symbol(256);
    auto compressed = bits.finish();
    if (compressed.size() <= input.size()) return compressed;
    std::string stored;
    for (std::size_t p = 0;;) {
        const auto n = (std::min)(std::size_t{65535}, input.size() - p);
        stored.push_back(p + n == input.size() ? 1 : 0);
        for (int i = 0; i < 2; ++i) stored.push_back(static_cast<char>(n >> (i * 8)));
        for (int i = 0; i < 2; ++i) stored.push_back(static_cast<char>((n ^ 65535) >> (i * 8)));
        stored.append(input.substr(p, n)); p += n;
        if (p == input.size()) break;
    }
    return stored;
}
}
