#include "hooks/HookEngine.h"
#include "hooks/Trampoline.h"
#include "memory/Memory.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <new>
#include <vector>

namespace tsukuyomi::hookengine {
namespace {
constexpr std::size_t kSlotSize = 128;
constexpr std::size_t kBlockSize = 65536;
constexpr std::uintptr_t kReach = INT32_MAX;
struct Block {
    std::uint8_t* base;
    std::array<bool, kBlockSize / kSlotSize> used{};
};
struct Hook {
    void* target;
    std::uint8_t* slot;
    TrampolinePlan plan;
    std::array<std::uint8_t, 5> backup;
    std::array<std::uint8_t, 5> patch;
    bool enabled = false;
    bool queued = false;
};
struct Thread {
    HANDLE handle;
    bool suspended = false;
    bool boosted = false;
    int priority = THREAD_PRIORITY_NORMAL;
    bool contextOk = false;
    CONTEXT context{};
};
using NextThread = LONG (NTAPI*)(HANDLE, HANDLE, ACCESS_MASK, ULONG, ULONG, PHANDLE);
SRWLOCK lock = SRWLOCK_INIT;
struct Guard {
    Guard() { AcquireSRWLockExclusive(&lock); }
    ~Guard() { ReleaseSRWLockExclusive(&lock); }
};
bool initialized = false;
NextThread nextThread = nullptr;
std::vector<Block> blocks;
std::vector<Hook> hooks;

bool reachable(std::uintptr_t from, std::uintptr_t to)
{
    const auto delta = static_cast<std::int64_t>(to) - static_cast<std::int64_t>(from);
    return delta >= INT32_MIN && delta <= INT32_MAX;
}

std::uint8_t* allocateSlot(std::uintptr_t target)
{
    for (auto& block : blocks) {
        const auto base = reinterpret_cast<std::uintptr_t>(block.base);
        if (!reachable(target + 5, base) || !reachable(target + 5, base + kBlockSize - 1)) continue;
        for (std::size_t i = 0; i < block.used.size(); ++i) {
            if (!block.used[i]) {
                block.used[i] = true;
                return block.base + i * kSlotSize;
            }
        }
    }
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const auto granularity = static_cast<std::uintptr_t>(info.dwAllocationGranularity);
    const auto minimum = (std::max)(reinterpret_cast<std::uintptr_t>(info.lpMinimumApplicationAddress),
                                    target > kReach ? target - kReach : granularity);
    const auto maximum = (std::min)(reinterpret_cast<std::uintptr_t>(info.lpMaximumApplicationAddress), target + kReach);
    const auto aligned = target & ~(granularity - 1);
    std::uintptr_t below = aligned, above = aligned + granularity;
    while (below >= minimum || above <= maximum) {
        const bool lower = below >= minimum && (above > maximum || target - below <= above - target);
        const auto candidate = lower ? below : above;
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<void*>(candidate), &region, sizeof(region))) break;
        const auto regionBase = reinterpret_cast<std::uintptr_t>(region.BaseAddress);
        const auto regionEnd = regionBase + region.RegionSize;
        if (region.State == MEM_FREE && candidate >= minimum && candidate <= maximum - kBlockSize
            && candidate + kBlockSize <= regionEnd) {
            auto* memory = static_cast<std::uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(candidate),
                kBlockSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
            if (memory) {
                try { blocks.push_back(Block{memory}); }
                catch (...) { VirtualFree(memory, 0, MEM_RELEASE); throw; }
                blocks.back().used[0] = true;
                return memory;
            }
        }
        if (lower) {
            if (region.State == MEM_FREE && candidate >= regionBase + granularity) below -= granularity;
            else below = regionBase >= granularity ? (regionBase - granularity) & ~(granularity - 1) : 0;
        } else {
            above = region.State == MEM_FREE ? candidate + granularity : (regionEnd + granularity - 1) & ~(granularity - 1);
        }
    }
    return nullptr;
}

void freeSlot(std::uint8_t* slot)
{
    for (auto it = blocks.begin(); it != blocks.end(); ++it) {
        const auto address = reinterpret_cast<std::uintptr_t>(slot);
        const auto base = reinterpret_cast<std::uintptr_t>(it->base);
        if (address < base || address >= base + kBlockSize) continue;
        it->used[(address - base) / kSlotSize] = false;
        if (std::none_of(it->used.begin(), it->used.end(), [](bool used) { return used; })) {
            VirtualFree(it->base, 0, MEM_RELEASE);
            blocks.erase(it);
        }
        return;
    }
}

Hook* findHook(void* target)
{
    for (auto& hook : hooks) if (hook.target == target) return &hook;
    return nullptr;
}

bool enumerate(std::vector<Thread>& threads)
{
    if (!nextThread) return false;
    HANDLE cursor = nullptr;
    const auto self = GetCurrentThreadId();
    for (;;) {
        HANDLE next = nullptr;
        const auto status = nextThread(GetCurrentProcess(), cursor, THREAD_QUERY_LIMITED_INFORMATION, 0, 0, &next);
        if (cursor) CloseHandle(cursor);
        if (status != 0) return status == static_cast<LONG>(0x8000001A);
        cursor = next;
        const auto id = GetThreadId(next);
        if (!id) { CloseHandle(cursor); return false; }
        if (id == self) continue;
        const auto handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT
            | THREAD_QUERY_LIMITED_INFORMATION | THREAD_SET_LIMITED_INFORMATION, FALSE, id);
        if (!handle) {
            DWORD code = STILL_ACTIVE;
            if (GetExitCodeThread(cursor, &code) && code != STILL_ACTIVE) continue;
            CloseHandle(cursor);
            return false;
        }
        try { threads.push_back(Thread{handle}); }
        catch (...) { CloseHandle(handle); CloseHandle(cursor); return false; }
    }
}

void freeze(std::vector<Thread>& threads)
{
    for (auto& thread : threads) {
        if (SuspendThread(thread.handle) == MAXDWORD) continue;
        thread.suspended = true;
        thread.priority = GetThreadPriority(thread.handle);
        if (thread.priority == THREAD_PRIORITY_IDLE || thread.priority == THREAD_PRIORITY_LOWEST
            || thread.priority == THREAD_PRIORITY_BELOW_NORMAL) {
            thread.boosted = SetThreadPriority(thread.handle, THREAD_PRIORITY_TIME_CRITICAL) != FALSE;
        }
    }
    for (auto& thread : threads) {
        if (!thread.suspended) continue;
        thread.context.ContextFlags = CONTEXT_CONTROL;
        thread.contextOk = GetThreadContext(thread.handle, &thread.context) != FALSE;
    }
}

void thaw(std::vector<Thread>& threads)
{
    for (auto& thread : threads) {
        if (thread.suspended) {
            if (thread.boosted && !SetThreadPriority(thread.handle, thread.priority))
                SetThreadPriority(thread.handle, THREAD_PRIORITY_NORMAL);
            ResumeThread(thread.handle);
        }
        CloseHandle(thread.handle);
    }
}

bool safeToChange(const std::vector<Thread>& threads)
{
    for (const auto& thread : threads) {
        if (!thread.contextOk) {
            DWORD code = STILL_ACTIVE;
            if (!GetExitCodeThread(thread.handle, &code) || code == STILL_ACTIVE) return false;
            continue;
        }
        for (const auto& hook : hooks) {
            if (hook.enabled == hook.queued) continue;
            const auto ip = thread.context.Rip;
            if (ip - reinterpret_cast<std::uintptr_t>(hook.target) < hook.patch.size()
                || ip - reinterpret_cast<std::uintptr_t>(hook.slot) < kSlotSize) return false;
        }
    }
    return true;
}

HookError applyOnce(bool& busy)
{
    busy = false;
    std::vector<Thread> threads;
    if (!enumerate(threads)) {
        for (const auto& thread : threads) CloseHandle(thread.handle);
        return HookError::ThreadEnumeration;
    }
    freeze(threads);
    if (!safeToChange(threads)) {
        thaw(threads);
        busy = true;
        return HookError::ThreadEnumeration;
    }
    auto error = HookError::Ok;
    for (auto& hook : hooks) {
        if (hook.enabled == hook.queued) continue;
        DWORD oldProtect = 0;
        if (!VirtualProtect(hook.target, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
            error = HookError::MemoryProtect;
            break;
        }
        std::memcpy(hook.target, hook.queued ? hook.patch.data() : hook.backup.data(), 5);
        hook.enabled = hook.queued;
        DWORD unused = 0;
        const auto restored = VirtualProtect(hook.target, 5, oldProtect, &unused);
        const auto flushed = FlushInstructionCache(GetCurrentProcess(), hook.target, 5);
        if (!restored || !flushed) {
            error = HookError::MemoryProtect;
            break;
        }
    }
    thaw(threads);
    return error;
}
HookError apply()
{
    if (std::none_of(hooks.begin(), hooks.end(), [](const Hook& hook) { return hook.enabled != hook.queued; }))
        return HookError::Ok;
    for (int attempt = 0;; ++attempt) {
        bool busy = false;
        const auto error = applyOnce(busy);
        if (!busy || attempt >= 200) return error;
        Sleep(1);
    }
}
HookError disableAllLocked()
{
    for (auto& hook : hooks) hook.queued = false;
    return apply();
}
}

HookError initialize()
{
    const Guard guard;
    if (initialized) return HookError::Ok;
    const auto ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return HookError::ThreadEnumeration;
    nextThread = reinterpret_cast<NextThread>(GetProcAddress(ntdll, "NtGetNextThread"));
    if (!nextThread) return HookError::ThreadEnumeration;
    initialized = true;
    return HookError::Ok;
}
HookError create(void* target, void* detour, void** original)
{
    const Guard guard;
    if (!initialized) return HookError::NotInitialized;
    if (findHook(target)) return HookError::AlreadyCreated;
    if (!memory::isExecutable(target, 5) || !memory::isExecutable(detour, 1)) return HookError::NotExecutable;
    std::array<std::uint8_t, 19> source{};
    if (!memory::isReadable(target, source.size()) || !memory::copyGuarded(target, source.data(), source.size()))
        return HookError::UnsupportedInstruction;
    std::uint8_t* slot = nullptr;
    try {
        slot = allocateSlot(reinterpret_cast<std::uintptr_t>(target));
        if (!slot) return HookError::MemoryAlloc;
        auto plan = planTrampoline(source.data(), reinterpret_cast<std::uintptr_t>(target),
                                   reinterpret_cast<std::uintptr_t>(slot), kSlotSize);
        if (!plan.ok) { freeSlot(slot); return plan.error; }
        const auto relay = reinterpret_cast<std::uintptr_t>(slot) + plan.code.size() - 14;
        if (!reachable(reinterpret_cast<std::uintptr_t>(target) + 5, relay)) {
            freeSlot(slot); return HookError::RelocationOutOfRange;
        }
        std::memcpy(plan.code.data() + plan.code.size() - 8, &detour, 8);
        std::memcpy(slot, plan.code.data(), plan.code.size());
        FlushInstructionCache(GetCurrentProcess(), slot, plan.code.size());
        Hook hook{target, slot, std::move(plan), {}, {0xE9, 0, 0, 0, 0}};
        std::memcpy(hook.backup.data(), source.data(), 5);
        const auto delta = static_cast<std::int32_t>(relay - (reinterpret_cast<std::uintptr_t>(target) + 5));
        std::memcpy(hook.patch.data() + 1, &delta, 4);
        hooks.push_back(std::move(hook));
        if (original) *original = slot;
        return HookError::Ok;
    } catch (const std::bad_alloc&) {
        if (slot) freeSlot(slot);
        return HookError::MemoryAlloc;
    }
}
bool enabled(void* target)
{
    const Guard guard;
    const auto* hook = findHook(target);
    return hook && hook->enabled && hook->queued;
}
HookError queueEnable(void* target)
{
    const Guard guard;
    if (!initialized) return HookError::NotInitialized;
    auto* hook = findHook(target);
    if (!hook) return HookError::NotCreated;
    hook->queued = true;
    return HookError::Ok;
}
HookError queueDisable(void* target)
{
    const Guard guard;
    if (!initialized) return HookError::NotInitialized;
    auto* hook = findHook(target);
    if (!hook) return HookError::NotCreated;
    hook->queued = false;
    return HookError::Ok;
}
HookError applyQueued()
{
    const Guard guard;
    return initialized ? apply() : HookError::NotInitialized;
}
HookError disableAll()
{
    const Guard guard;
    return initialized ? disableAllLocked() : HookError::NotInitialized;
}
HookError remove(void* target)
{
    const Guard guard;
    if (!initialized) return HookError::NotInitialized;
    auto* hook = findHook(target);
    if (!hook) return HookError::NotCreated;
    std::vector<bool> saved;
    try { saved.reserve(hooks.size()); for (auto& item : hooks) { saved.push_back(item.queued); item.queued = item.enabled; } }
    catch (const std::bad_alloc&) { return HookError::MemoryAlloc; }
    hook->queued = false;
    const auto error = apply();
    for (std::size_t i = 0; i < hooks.size(); ++i) hooks[i].queued = saved[i];
    if (error != HookError::Ok) return error;
    const auto index = static_cast<std::size_t>(hook - hooks.data());
    freeSlot(hook->slot);
    hooks.erase(hooks.begin() + index);
    return HookError::Ok;
}
HookError uninitialize()
{
    const Guard guard;
    if (!initialized) return HookError::NotInitialized;
    const auto error = disableAllLocked();
    if (error != HookError::Ok) return error;
    for (const auto& block : blocks) VirtualFree(block.base, 0, MEM_RELEASE);
    hooks.clear();
    blocks.clear();
    initialized = false;
    return HookError::Ok;
}
const wchar_t* errorText(HookError error)
{
    switch (error) {
    case HookError::Ok: return L"OK";
    case HookError::NotInitialized: return L"not initialized";
    case HookError::AlreadyCreated: return L"already created";
    case HookError::NotCreated: return L"not created";
    case HookError::AlreadyEnabled: return L"already enabled";
    case HookError::AlreadyDisabled: return L"already disabled";
    case HookError::NotExecutable: return L"not executable memory";
    case HookError::UnsupportedInstruction: return L"unsupported instructions";
    case HookError::FunctionTooShort: return L"function too short";
    case HookError::RelocationOutOfRange: return L"relocation out of range";
    case HookError::MemoryAlloc: return L"memory allocation failed";
    case HookError::MemoryProtect: return L"memory protection change failed";
    case HookError::ThreadEnumeration: return L"thread enumeration failed";
    }
    return L"unknown error";
}
}
