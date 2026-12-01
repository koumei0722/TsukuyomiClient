#include "game/PointerGrab.h"

#include <Windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <format>
#include <string>

#include "core/Logger.h"
#include "core/Notice.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

namespace tsukuyomi::pointergrab {
namespace {

std::atomic<const std::uint8_t*> g_platform{nullptr};
std::atomic<std::int32_t> g_flagOffset{0};

struct Section {
    const std::uint8_t* begin = nullptr;
    std::size_t size = 0;
};

Section section(const char* name)
{
    auto* const base = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* header = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++header) {
        if (std::strncmp(reinterpret_cast<const char*>(header->Name), name, IMAGE_SIZEOF_SHORT_NAME) == 0) {
            return Section{base + header->VirtualAddress, header->Misc.VirtualSize};
        }
    }
    return {};
}

bool readQword(const void* at, std::uintptr_t& out) noexcept
{
    __try {
        out = *static_cast<const volatile std::uintptr_t*>(at);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct Region {
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    bool readable = false;
};

bool readableAt(std::uintptr_t at, std::array<Region, 16>& cache, std::size_t& next)
{
    for (const Region& one : cache) {
        if (at >= one.begin && at + 8 <= one.end) return one.readable;
    }
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<const void*>(at), &info, sizeof(info)) == 0) return false;
    constexpr DWORD kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE
                                | PAGE_EXECUTE_WRITECOPY;
    Region& slot = cache[next];
    next = (next + 1) % cache.size();
    slot.begin = reinterpret_cast<std::uintptr_t>(info.BaseAddress);
    slot.end = slot.begin + info.RegionSize;
    slot.readable = info.State == MEM_COMMIT && (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0 && (info.Protect & kReadable) != 0;
    return slot.readable && at + 8 <= slot.end;
}

bool readByte(const void* at, std::uint8_t& out) noexcept
{
    __try {
        out = *static_cast<const volatile std::uint8_t*>(at);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::int32_t findFlagOffset(const std::uint8_t* fn)
{
    std::uint8_t code[0x200];
    if (!memory::copyGuarded(fn, code, sizeof(code))) return 0;
    for (std::size_t i = 0; i + 7 <= sizeof(code); ++i) {
        if (code[i] == 0xC6 && code[i + 1] == 0x86 && code[i + 6] == 0x01) {
            std::int32_t disp = 0;
            std::memcpy(&disp, code + i + 2, sizeof(disp));
            if (disp > 0 && disp < 0x10000) return disp;
        }
    }
    return 0;
}

std::wstring g_why;

bool fail(const std::wstring& why)
{
    g_why = why;
    return false;
}

bool resolve()
{
    const auto* const grab = reinterpret_cast<const std::uint8_t*>(Scanner::instance().address(Target::PointerGrab));
    if (grab == nullptr) {
        return fail(L"the pointer-grab function was not found");
    }
    const std::int32_t flag = findFlagOffset(grab);
    if (flag == 0) {
        return fail(L"the flag store in the pointer-grab function was not found");
    }
    const Section rdata = section(".rdata");
    const Section data = section(".data");
    if (rdata.begin == nullptr || data.begin == nullptr) {
        return fail(L"the module sections were not found");
    }
    const std::uintptr_t want = reinterpret_cast<std::uintptr_t>(grab);
    const std::uint8_t* slot = nullptr;
    int slots = 0;
    for (std::size_t at = 0; at + 8 <= rdata.size; at += 8) {
        std::uintptr_t value = 0;
        std::memcpy(&value, rdata.begin + at, sizeof(value));
        if (value == want) {
            slot = rdata.begin + at;
            ++slots;
        }
    }
    if (slots != 1) {
        return fail(std::format(L"the pointer-grab function is in {} vtable slots (expected 1)", slots));
    }
    const std::uint8_t* platform = nullptr;
    int objects = 0;
    const auto rdataEnd = reinterpret_cast<std::uintptr_t>(rdata.begin + rdata.size);
    std::array<Region, 16> regions{};
    std::size_t nextRegion = 0;
    for (std::size_t at = 0; at + 8 <= data.size; at += 8) {
        std::uintptr_t object = 0;
        if (!readQword(data.begin + at, object) || !memory::plausiblePointer(object) || (object & 7) != 0
            || !readableAt(object, regions, nextRegion)) {
            continue;
        }
        std::uintptr_t vtable = 0;
        if (!readQword(reinterpret_cast<const void*>(object), vtable)) continue;
        const auto slotAt = reinterpret_cast<std::uintptr_t>(slot);
        if (vtable < reinterpret_cast<std::uintptr_t>(rdata.begin) || vtable >= rdataEnd || vtable > slotAt
            || slotAt - vtable >= 0x1000 || (slotAt - vtable) % 8 != 0) {
            continue;
        }
        if (reinterpret_cast<const std::uint8_t*>(object) != platform) {
            platform = reinterpret_cast<const std::uint8_t*>(object);
            ++objects;
        }
    }
    if (objects != 1) {
        return fail(std::format(L"{} objects with the platform vtable were found (expected 1)", objects));
    }
    std::uint8_t now = 0;
    if (!readByte(platform + flag, now)) {
        return fail(L"the platform flag could not be read");
    }
    g_flagOffset.store(flag, std::memory_order_relaxed);
    g_platform.store(platform, std::memory_order_release);
    log().info(L"PointerGrab: ready (now {})", now);
    return true;
}

}

void pump()
{
    static std::uint64_t firstAt = 0;
    static std::uint64_t nextAt = 0;
    static bool gaveUp = false;
    if (gaveUp || g_platform.load(std::memory_order_acquire) != nullptr) return;
    const std::uint64_t now = GetTickCount64();
    if (firstAt == 0) firstAt = now;
    if (now < nextAt) return;
    nextAt = now + 1000;
    if (resolve()) return;
    if (now - firstAt >= 60000) {
        gaveUp = true;
        notice::failOnce("PointerGrab.resolve",
                         std::format(L"PointerGrab: {}; hotkeys that wait for the gameplay screen are stopped", g_why),
                         "Hotkeys stopped: the game's pointer-grab state could not be found");
    }
}

bool grabbed(bool& known)
{
    const std::uint8_t* const platform = g_platform.load(std::memory_order_acquire);
    std::uint8_t flag = 0;
    known = platform != nullptr && readByte(platform + g_flagOffset.load(std::memory_order_relaxed), flag);
    return known && flag == 1;
}

}
