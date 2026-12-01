#include "replay/BedrockPackets.h"
#include "bot/GameReplayCodec.h"
#include <algorithm>
#include <bit>
#include <cstring>

namespace tsukuyomi::replay::bedrock {
const Nbt* Nbt::find(std::string_view key) const
{
    for (auto it = children.rbegin(); it != children.rend(); ++it) if (it->first == key) return &it->second;
    return nullptr;
}
namespace {
struct Reader {
    std::span<const std::uint8_t> data;
    std::size_t at = 0;
    bool ok = true;
    std::size_t left() const { return data.size() - at; }
    std::span<const std::uint8_t> take(std::size_t n) {
        if (n > left()) { ok = false; return {}; }
        auto out = data.subspan(at, n); at += n; return out;
    }
    std::uint8_t u8() { auto s = take(1); return s.empty() ? 0 : s[0]; }
    template<class T> T fixed() {
        T v{}; auto s = take(sizeof(T)); if (!s.empty()) std::memcpy(&v, s.data(), sizeof(T)); return v;
    }
    std::uint64_t vu(unsigned bits = 64) {
        std::uint64_t v = 0;
        for (unsigned s = 0; s < bits; s += 7) {
            const auto b = u8();
            if (!ok || (s + 7 > bits && (b & 127u) >= (1u << (bits - s)))) { ok = false; return 0; }
            v |= static_cast<std::uint64_t>(b & 127u) << s;
            if (!(b & 128)) return v;
        }
        ok = false; return 0;
    }
    std::uint32_t vu32() { return static_cast<std::uint32_t>(vu(32)); }
    std::int32_t vi32() { auto n = vu32(); return std::bit_cast<std::int32_t>((n >> 1) ^ (0u - (n & 1))); }
    std::int64_t vi64() { auto n = vu(); return std::bit_cast<std::int64_t>((n >> 1) ^ (0ull - (n & 1))); }
    float f() { return fixed<float>(); }
    std::string strN(std::size_t n) { const auto s = take(n); return {s.begin(), s.end()}; }
    std::string nbtString() { const auto n = vu32(); return strN(n); }
    Nbt nbt() {
        auto type = u8(); if (!type) return {};
        nbtString(); return nbtValue(type, 0);
    }
    Nbt nbtValue(std::uint8_t type, unsigned depth) {
        Nbt out; out.type = type;
        if (!ok || depth > 512) { ok = false; return out; }
        auto i32 = [&] { return vi32(); };
        auto i64 = [&] { return vi64(); };
        switch (type) {
        case 1: out.integer = fixed<std::int8_t>(); break;
        case 2: out.integer = fixed<std::int16_t>(); break;
        case 3: out.integer = i32(); break;
        case 4: out.integer = i64(); break;
        case 5: out.real = f(); break;
        case 6: out.real = fixed<double>(); break;
        case 8: out.text = nbtString(); break;
        case 7: { const auto n = i32(); if (n < 0) ok = false; else { auto s = take(n); out.bytes.assign(s.begin(), s.end()); } break; }
        case 9: case 11: case 12: {
            const auto sub = type == 9 ? u8() : static_cast<std::uint8_t>(type == 11 ? 3 : 4);
            const auto n = i32();
            if (n < 0 || static_cast<std::size_t>(n) > left() || (n && !sub)) { ok = false; break; }
            for (int i = 0; ok && i < n; ++i) out.list.push_back(nbtValue(sub, depth + 1));
            break;
        }
        case 10:
            while (ok) { const auto sub = u8(); if (!sub) break; auto key = nbtString(); auto val = nbtValue(sub, depth + 1); out.children.emplace_back(std::move(key), std::move(val)); }
            break;
        default: ok = false;
        }
        return out;
    }
};
}
std::optional<Nbt> readNetworkNbt(std::span<const std::uint8_t> bytes, std::size_t& consumed)
{
    Reader r{bytes}; auto value = r.nbt();
    consumed = r.at;
    if (!r.ok || value.type != 10) return std::nullopt;
    return value;
}
bool wanted(std::uint16_t id, bool sent) {
    if (sent) return id == 0x1f || id == 0x2c || id == 0x7b || id == 0x90;
    switch (id) {
    case 0x09: case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f: case 0x11: case 0x12: case 0x13:
    case 0x19: case 0x1a: case 0x1b: case 0x1c: case 0x1d: case 0x1f: case 0x20: case 0x27: case 0x29: case 0x2a: case 0x2c:
    case 0x30: case 0x31: case 0x32: case 0x38: case 0x3d: case 0x3e: case 0x3f: case 0x4a: case 0x56: case 0x58:
    case 0x6f: case 0x76: case 0x7b: case 0x97: case 0xa2: return true;
    default: return false;
    }
}
std::optional<Packet> parse(std::uint16_t id, std::span<const std::uint8_t> body, bool sent, bool* nothing)
{
    return bot::gamereplay::parse(id, body, sent, nothing);
}
}
