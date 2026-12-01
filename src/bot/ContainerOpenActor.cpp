#include "ContainerOpenActor.h"
#include "BotNet.h"
#include "BotSignatures.h"
#include "core/Logger.h"
#include "hooks/HookManager.h"
#include "memory/Memory.h"
#include <Windows.h>
#include <intrin.h>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace tsukuyomi::bot::openactor {
namespace {
using U = std::uintptr_t;
constexpr std::uint32_t kActorOwnerTypeId = 0x85B93800u;
constexpr std::ptrdiff_t kEntityContext = 0x08;

void* g_lock = nullptr;
const void* g_return = nullptr;
std::atomic<bool> g_hooked{false};
void* g_player = nullptr;
bool g_redirected = false;

struct alignas(16) Fake {
    std::uint8_t registry[0x80];
    std::uint64_t bucket[1];
    struct Entry { std::uint64_t next; std::uint32_t id; std::uint32_t pad; void* storage; std::uint64_t pad2; } entry[1];
    std::uint8_t storage[0x60];
    std::uint32_t* sparsePages[128];
    std::uint32_t sparse[2048];
    void* packedPages[1];
    void* packed[128];
};
static_assert(sizeof(Fake::Entry) == 32);
Fake g_fake{};

void put(std::uint8_t* at, std::ptrdiff_t offset, const void* value) { std::memcpy(at + offset, &value, sizeof(value)); }

void build(std::uint32_t entity, void* actor)
{
    std::memset(&g_fake, 0, sizeof(g_fake));
    put(g_fake.registry, 0x48, &g_fake.bucket[0]);
    put(g_fake.registry, 0x50, &g_fake.bucket[1]);
    put(g_fake.registry, 0x68, &g_fake.entry[0]);
    put(g_fake.registry, 0x70, &g_fake.entry[1]);
    g_fake.bucket[0] = 0;
    g_fake.entry[0] = {~0ull, kActorOwnerTypeId, 0, g_fake.storage, 0};
    put(g_fake.storage, 0x08, &g_fake.sparsePages[0]);
    put(g_fake.storage, 0x10, &g_fake.sparsePages[128]);
    put(g_fake.storage, 0x50, &g_fake.packedPages[0]);
    const std::uint32_t index = entity & 0x3ffff;
    g_fake.sparsePages[index >> 11] = g_fake.sparse;
    g_fake.sparse[index & 0x7ff] = entity & 0xfffc0000u;
    g_fake.packedPages[0] = g_fake.packed;
    g_fake.packed[0] = actor;
}

struct LockOut {
    void* entityRegistry;
    void* registry;
    std::uint32_t entity;
    std::uint32_t pad;
    std::uint8_t valid;
};
}

bool initialize()
{
    auto* const site = reinterpret_cast<std::uint8_t*>(net::site(Site::ContainerOpenActorLock));
    if (!site) return false;
    std::int32_t rel = 0;
    if (!memory::copyGuarded(site + 0xe, &rel, sizeof(rel))) return false;
    g_lock = site + 0x12 + rel;
    g_return = site + 0x12;
    if (!memory::inGameModule(g_lock) || !memory::isExecutable(g_lock, 1)) { g_lock = nullptr; return false; }
    return true;
}
void* target() { return g_lock; }
void setHooked(bool hooked) { g_hooked.store(hooked, std::memory_order_release); }
bool available() { return g_hooked.load(std::memory_order_acquire); }

void* onLock(LockFn original, void* out, const void* weakRef)
{
    void* const result = original(out, weakRef);
    if (!g_player || _ReturnAddress() != g_return || !out) return result;
    auto* const lock = static_cast<LockOut*>(out);
    void* registry = nullptr;
    std::uint32_t entity = 0;
    if (!memory::copyGuarded(static_cast<std::uint8_t*>(g_player) + kEntityContext + 8, &registry, sizeof(registry))
        || !memory::copyGuarded(static_cast<std::uint8_t*>(g_player) + kEntityContext + 0x10, &entity, sizeof(entity)))
        return result;
    if (lock->valid != 1 || lock->registry != registry || lock->entity != entity) return result;
    build(entity, g_player);
    lock->registry = g_fake.registry;
    g_redirected = true;
    return result;
}

Scope::Scope(void* player)
{
    if (!player || !available() || g_player) return;
    if (!HookManager::instance().setGroupEnabled(HookGroup::BotContainer, true)) return;
    active_ = true;
    g_player = player;
    g_redirected = false;
}
Scope::~Scope()
{
    if (!active_) return;
    g_player = nullptr;
    HookManager::instance().setGroupEnabled(HookGroup::BotContainer, false);
}
bool Scope::redirected() { return g_redirected; }

}
