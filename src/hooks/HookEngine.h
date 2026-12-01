#pragma once

namespace tsukuyomi::hookengine {
enum class HookError {
    Ok, NotInitialized, AlreadyCreated, NotCreated, AlreadyEnabled, AlreadyDisabled,
    NotExecutable, UnsupportedInstruction, FunctionTooShort, RelocationOutOfRange,
    MemoryAlloc, MemoryProtect, ThreadEnumeration
};
HookError initialize();
HookError uninitialize();
HookError create(void* target, void* detour, void** original);
HookError remove(void* target);
bool enabled(void* target);
HookError queueEnable(void* target);
HookError queueDisable(void* target);
HookError applyQueued();
HookError disableAll();
const wchar_t* errorText(HookError error);
}
