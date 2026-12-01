#include "input/GamePointer.h"

#include <atomic>
#include <cstdint>
#include <cstring>

namespace tsukuyomi::gamepointer {
namespace {

using PointerFn = bool(__fastcall*)(void*, const void*, int);
PointerFn g_original = nullptr;

std::atomic<std::uint64_t> g_packed{0};
constexpr std::uint64_t kSeen = 1ull << 32;

bool readLocation(const void* data, std::int16_t& x, std::int16_t& y) noexcept
{
    __try {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        std::memcpy(&x, bytes + 4, sizeof(x));
        std::memcpy(&y, bytes + 6, sizeof(y));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool __fastcall detourPointer(void* client, const void* data, int focus)
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    if (data != nullptr && readLocation(data, x, y)) {
        const std::uint32_t xy = static_cast<std::uint16_t>(x) | (static_cast<std::uint32_t>(static_cast<std::uint16_t>(y)) << 16);
        g_packed.store(kSeen | xy, std::memory_order_release);
    }
    return g_original(client, data, focus);
}

}

void* detour()
{
    return reinterpret_cast<void*>(&detourPointer);
}

void** original()
{
    return reinterpret_cast<void**>(&g_original);
}

bool position(POINT& out)
{
    const std::uint64_t packed = g_packed.load(std::memory_order_acquire);
    if ((packed & kSeen) == 0) {
        return false;
    }
    out.x = static_cast<std::int16_t>(packed & 0xFFFF);
    out.y = static_cast<std::int16_t>((packed >> 16) & 0xFFFF);
    return true;
}

}
