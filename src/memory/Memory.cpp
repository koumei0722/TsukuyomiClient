#include "memory/Memory.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

#include <Windows.h>

#include <Psapi.h>

namespace tsukuyomi::memory {

namespace {

bool checkAccess(const void* address, size_t size, DWORD allowedProtection)
{
    if (address == nullptr || size == 0) {
        return false;
    }

    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(address, &info, sizeof(info)) == 0) {
        return false;
    }

    if (info.State != MEM_COMMIT) {
        return false;
    }
    if ((info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
        return false;
    }
    if ((info.Protect & allowedProtection) == 0) {
        return false;
    }

    const auto start = reinterpret_cast<uintptr_t>(address);
    const auto regionEnd = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    return start + size <= regionEnd;
}

}

bool copyGuarded(const void* src, void* out, std::size_t size)
{
    if (!plausiblePointer(reinterpret_cast<std::uintptr_t>(src) & ~std::uintptr_t{7})
        || !plausiblePointer(reinterpret_cast<std::uintptr_t>(out) & ~std::uintptr_t{7})) {
        return false;
    }
    __try {
        std::memcpy(out, src, size);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION
                        || GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR
                    ? EXCEPTION_EXECUTE_HANDLER
                    : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

bool writeGuarded(void* dst, const void* in, std::size_t size)
{
    if (!plausiblePointer(reinterpret_cast<std::uintptr_t>(dst) & ~std::uintptr_t{7})
        || !plausiblePointer(reinterpret_cast<std::uintptr_t>(in) & ~std::uintptr_t{7})) {
        return false;
    }
    __try {
        std::memcpy(dst, in, size);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION
                        || GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR
                    ? EXCEPTION_EXECUTE_HANDLER
                    : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

bool isReadable(const void* address, size_t size)
{
    constexpr DWORD kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY
                                | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE
                                | PAGE_EXECUTE_WRITECOPY;
    return checkAccess(address, size, kReadable);
}

bool isWritable(const void* address, size_t size)
{
    constexpr DWORD kWritable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE
                                | PAGE_EXECUTE_WRITECOPY;
    return checkAccess(address, size, kWritable);
}

bool isExecutable(const void* address, size_t size)
{
    constexpr DWORD kExecutable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE
                                  | PAGE_EXECUTE_WRITECOPY;
    return checkAccess(address, size, kExecutable);
}

bool inGameModule(const void* address)
{
    if (address == nullptr) {
        return false;
    }
    static const struct Range {
        std::uintptr_t begin = 0;
        std::uintptr_t end = 0;
    } range = [] {
        Range out;
        const HMODULE module = GetModuleHandleW(nullptr);
        if (module == nullptr) {
            return out;
        }
        MODULEINFO info{};
        if (GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info)) == 0) {
            return out;
        }
        out.begin = reinterpret_cast<std::uintptr_t>(info.lpBaseOfDll);
        out.end = out.begin + info.SizeOfImage;
        return out;
    }();
    if (range.begin == 0) {
        return false;
    }
    const auto at = reinterpret_cast<std::uintptr_t>(address);
    return at >= range.begin && at < range.end;
}

void* ripTarget(const std::byte* at, std::size_t dispOffset)
{
    if (at == nullptr || !isReadable(at + dispOffset, sizeof(std::int32_t))) {
        return nullptr;
    }
    std::int32_t displacement = 0;
    std::memcpy(&displacement, at + dispOffset, sizeof(displacement));
    const auto* const next = at + dispOffset + sizeof(displacement);
    return const_cast<std::byte*>(next) + displacement;
}

std::size_t functionSize(const void* address)
{
    if (address == nullptr || !inGameModule(address)) {
        return 0;
    }
    std::uintptr_t imageBase = 0;
    const PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(
        reinterpret_cast<DWORD64>(address), &imageBase, nullptr);
    if (entry == nullptr || imageBase == 0) {
        return 0;
    }
    if (entry->EndAddress <= entry->BeginAddress) {
        return 0;
    }
    return static_cast<std::size_t>(entry->EndAddress - entry->BeginAddress);
}

const std::byte* functionStart(const void* address)
{
    if (address == nullptr || !inGameModule(address)) {
        return nullptr;
    }
    std::uintptr_t imageBase = 0;
    const PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(address), &imageBase, nullptr);
    if (entry == nullptr || imageBase == 0 || entry->EndAddress <= entry->BeginAddress) {
        return nullptr;
    }
    return reinterpret_cast<const std::byte*>(imageBase + entry->BeginAddress);
}

void* allocateNear(const void* target, bool executable)
{
    if (target == nullptr) {
        return nullptr;
    }
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const std::uintptr_t granularity = system.dwAllocationGranularity;
    const std::uintptr_t origin = reinterpret_cast<std::uintptr_t>(target);
    constexpr std::uintptr_t kReach = 0x7FFF0000;
    const std::uintptr_t lowest = std::max<std::uintptr_t>(
        origin > kReach ? origin - kReach : 0, reinterpret_cast<std::uintptr_t>(system.lpMinimumApplicationAddress));
    const std::uintptr_t highest = std::min<std::uintptr_t>(
        origin + kReach, reinterpret_cast<std::uintptr_t>(system.lpMaximumApplicationAddress));

    std::uintptr_t at = (origin / granularity) * granularity;
    while (at > lowest + granularity) {
        at -= granularity;
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(reinterpret_cast<void*>(at), &info, sizeof(info)) == 0) {
            break;
        }
        if (info.State == MEM_FREE) {
            if (void* const page = VirtualAlloc(reinterpret_cast<void*>(at), system.dwPageSize,
                                                MEM_RESERVE | MEM_COMMIT,
                                                executable ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE)) {
                return page;
            }
        } else {
            at = (reinterpret_cast<std::uintptr_t>(info.AllocationBase) / granularity) * granularity;
        }
    }
    at = ((origin + granularity) / granularity) * granularity;
    while (at + granularity < highest) {
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(reinterpret_cast<void*>(at), &info, sizeof(info)) == 0) {
            break;
        }
        if (info.State == MEM_FREE) {
            if (void* const page = VirtualAlloc(reinterpret_cast<void*>(at), system.dwPageSize,
                                                MEM_RESERVE | MEM_COMMIT,
                                                executable ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE)) {
                return page;
            }
            at += granularity;
        } else {
            const std::uintptr_t next = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
            at = ((next + granularity - 1) / granularity) * granularity;
        }
    }
    return nullptr;
}

namespace {

thread_local int t_expectedFaults = 0;

LONG heapScanFilter(DWORD code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER
                                                                                  : EXCEPTION_CONTINUE_SEARCH;
}

bool scanHeapRegion(const std::uintptr_t* begin, std::size_t words, std::uintptr_t needle, void** out, int cap,
                    int& found, WordFilter accept)
{
    __try {
        for (std::size_t i = 0; i < words && found < cap; ++i) {
            if (begin[i] == needle && (accept == nullptr || accept(begin + i))) {
                out[found++] = const_cast<std::uintptr_t*>(begin + i);
            }
        }
        return true;
    } __except (heapScanFilter(GetExceptionCode())) {
        return false;
    }
}

}

int scanHeapWords(std::uintptr_t needle, void** out, int cap, std::size_t maxRegion, const std::atomic<bool>* stop,
                  WordFilter accept)
{
    const ExpectFaults expect;
    int found = 0;
    MEMORY_BASIC_INFORMATION info{};
    for (auto* at = reinterpret_cast<std::uint8_t*>(std::uintptr_t{0x10000});
         (stop == nullptr || !stop->load(std::memory_order_relaxed)) && found < cap
         && VirtualQuery(at, &info, sizeof(info)) == sizeof(info);
         at = static_cast<std::uint8_t*>(info.BaseAddress) + info.RegionSize) {
        if (info.State != MEM_COMMIT || info.Type != MEM_PRIVATE || info.Protect != PAGE_READWRITE
            || info.RegionSize > maxRegion) {
            continue;
        }
        scanHeapRegion(static_cast<const std::uintptr_t*>(info.BaseAddress), info.RegionSize / sizeof(std::uintptr_t),
                       needle, out, cap, found, accept);
    }
    return found;
}

bool faultsExpected()
{
    return t_expectedFaults != 0;
}

ExpectFaults::ExpectFaults() { ++t_expectedFaults; }
ExpectFaults::~ExpectFaults() { --t_expectedFaults; }

}
