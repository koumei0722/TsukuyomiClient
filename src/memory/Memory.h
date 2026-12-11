#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace tsukuyomi::memory {

inline std::mutex& codeWriteMutex()
{
    static std::mutex mutex;
    return mutex;
}

constexpr bool plausiblePointer(std::uintptr_t value)
{
    constexpr std::uintptr_t kLowest = 0x10000;
    constexpr std::uintptr_t kUserLimit = 0x0000800000000000ULL;
    return value >= kLowest && value < kUserLimit && (value & 0x7) == 0;
}

inline bool plausiblePointer(const void* value)
{
    return plausiblePointer(reinterpret_cast<std::uintptr_t>(value));
}

constexpr bool plausibleDataPointer(std::uintptr_t value, std::uintptr_t alignment)
{
    constexpr std::uintptr_t kLowest = 0x10000;
    constexpr std::uintptr_t kUserLimit = 0x0000800000000000ULL;
    return value >= kLowest && value < kUserLimit && (value & (alignment - 1)) == 0;
}

template <class T>
inline bool plausibleDataPointer(const T* value)
{
    return plausibleDataPointer(reinterpret_cast<std::uintptr_t>(value), alignof(T));
}

bool copyGuarded(const void* src, void* out, std::size_t size);
bool writeGuarded(void* dst, const void* in, std::size_t size);

bool isReadable(const void* address, size_t size);

bool isWritable(const void* address, size_t size);

bool isExecutable(const void* address, size_t size);

bool inGameModule(const void* address);

void* ripTarget(const std::byte* at, std::size_t dispOffset);

std::size_t functionSize(const void* address);
const std::byte* functionStart(const void* address);

void* allocateNear(const void* target, bool executable = false);

using WordFilter = bool (*)(const std::uintptr_t* hit);
int scanHeapWords(std::uintptr_t needle, void** out, int cap, std::size_t maxRegion = SIZE_MAX,
                  const std::atomic<bool>* stop = nullptr, WordFilter accept = nullptr);
bool faultsExpected();
struct ExpectFaults {
    ExpectFaults();
    ~ExpectFaults();
    ExpectFaults(const ExpectFaults&) = delete;
    ExpectFaults& operator=(const ExpectFaults&) = delete;
};

}
