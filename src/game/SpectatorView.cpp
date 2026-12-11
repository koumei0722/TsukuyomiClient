#include "game/SpectatorView.h"

#include "core/Client.h"
#include "core/Notice.h"
#include "core/Logger.h"
#include "memory/Memory.h"
#include "memory/Patch.h"
#include "memory/Scanner.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace tsukuyomi::spectatorview {

namespace {

constexpr int kHasCollisionFlag = 0x30;
constexpr unsigned kUserCount = 2;

using StatusFlagFn = bool(__fastcall*)(const void* ctx, int flag);
StatusFlagFn g_statusFlag = nullptr;

std::atomic<Wants> g_wants[kUserCount] = {};
std::mutex g_lock;
bool g_prepared = false;
bool g_ready = false;
unsigned g_users = 0;
Patch g_patch;
std::atomic<unsigned> g_renderInside{0};

struct RenderCall {
    RenderCall() { g_renderInside.fetch_add(1, std::memory_order_relaxed); }
    ~RenderCall() { g_renderInside.fetch_sub(1, std::memory_order_release); }
};

bool __fastcall renderStatusFlag(const void* ctx, int flag)
{
    const RenderCall call;
    const bool real = g_statusFlag(ctx, flag);
    if (flag != kHasCollisionFlag || !real) {
        return real;
    }
    for (auto& slot : g_wants) {
        const Wants wants = slot.load(std::memory_order_acquire);
        if (wants != nullptr && wants(ctx)) {
            return false;
        }
    }
    return real;
}

}

bool prepare()
{
    std::lock_guard guard(g_lock);
    if (g_prepared) {
        return g_ready;
    }
    g_prepared = true;
    auto* const site = reinterpret_cast<std::uint8_t*>(Scanner::instance().address(Target::RenderCollisionFlagCall));
    if (site == nullptr) {
        log().warn(L"SpectatorView: the render collision flag call was not found");
        return false;
    }
    std::int32_t flag = 0;
    std::memcpy(&flag, site + 8, sizeof(flag));
    if (site[7] != 0xBA || flag != kHasCollisionFlag || site[12] != 0xE8) {
        log().warn(L"SpectatorView: the render collision flag call has an unexpected shape");
        return false;
    }
    void* original = nullptr;
    Patch patch = makeDirectCallPatch(site + 12, reinterpret_cast<const void*>(&renderStatusFlag), &original,
                                      "SpectatorView.render");
    if (!patch.valid() || original == nullptr || !memory::inGameModule(original)) {
        log().warn(L"SpectatorView: the render collision flag call could not be redirected");
        return false;
    }
    g_statusFlag = reinterpret_cast<StatusFlagFn>(original);
    g_patch = std::move(patch);
    g_ready = true;
    return true;
}

bool ready()
{
    std::lock_guard guard(g_lock);
    return g_ready;
}

bool acquire(User user, Wants wants)
{
    const auto index = static_cast<unsigned>(user);
    if (index >= kUserCount || wants == nullptr) {
        return false;
    }
    std::lock_guard guard(g_lock);
    if (!g_ready || Client::instance().unloadRequested()) {
        return false;
    }
    const unsigned bit = 1u << index;
    if ((g_users & bit) == 0) {
        if (g_users == 0 && !g_patch.apply()) {
            return false;
        }
        g_users |= bit;
    }
    g_wants[index].store(wants, std::memory_order_release);
    return true;
}

void release(User user)
{
    const auto index = static_cast<unsigned>(user);
    if (index >= kUserCount) {
        return;
    }
    std::lock_guard guard(g_lock);
    const unsigned bit = 1u << index;
    g_wants[index].store(nullptr, std::memory_order_release);
    g_users &= ~bit;
    if (g_users != 0) return;
    if (g_patch.applied() && !g_patch.restore()) {
        Client::instance().markUnsafeToUnload();
        notice::failOnce("SpectatorView.restore", L"SpectatorView: the render call could not be restored",
                         "The DLL stays loaded because the spectator render call could not be restored");
        return;
    }
    if (Client::instance().unloadRequested()) {
        const auto deadline = GetTickCount64() + 500;
        while (g_renderInside.load(std::memory_order_acquire) != 0 && GetTickCount64() < deadline) Sleep(1);
        if (g_renderInside.load(std::memory_order_acquire) != 0) {
            Client::instance().markUnsafeToUnload();
            notice::failOnce("SpectatorView.drain", L"SpectatorView: the render call is still active",
                             "The DLL stays loaded because the spectator render call is still active");
        }
    }
}

}
