#pragma once

namespace tsukuyomi::bot::openactor {

using LockFn = void*(__fastcall*)(void* out, const void* weakRef);

bool initialize();
void* target();
void* onLock(LockFn original, void* out, const void* weakRef);
void setHooked(bool hooked);
bool available();

class Scope {
public:
    explicit Scope(void* player);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    static bool redirected();
private:
    bool active_ = false;
};

}
