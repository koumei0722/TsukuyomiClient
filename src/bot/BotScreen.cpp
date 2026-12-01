#include "core/Notice.h"
#include "BotScreen.h"
#include "BotNet.h"
#include "BotSignatures.h"
#include "GamePlayer.h"
#include "core/Logger.h"
#include "game/BlockWrite.h"
#include "game/GameData.h"
#include "hooks/Detours.h"
#include "input/Foreground.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include <Windows.h>
#include <array>
#include <format>
#include <string>
#include <atomic>
#include <cstring>
#include <mutex>
#include <utility>

namespace tsukuyomi::bot::botscreen {
namespace {
using U = std::uintptr_t;
using Slot = U(__fastcall*)(U, U, U, U, U, U, U, U);
constexpr std::size_t kMaxSlots = 256;

struct Screen {
    Slot original[kMaxSlots] = {};
    std::atomic<void*> player{nullptr}, controller{nullptr};
    std::atomic<bool> wrapped{false}, destroyed{false};
    std::atomic<bool> hidden{false}, held{false};
    void** copy = nullptr;
    void** originalTable = nullptr;
    int tickSlot = -1;
    std::size_t slots = 0;
    unsigned long long world = 0;
};
Screen g_screens[kMaxScreens];
std::atomic<void*> g_expect{nullptr}, g_handing{nullptr};
std::atomic<bool> g_expectHidden{false};
Screen* find(void* player)
{
    if (player) for (auto& s : g_screens)
        if (s.controller.load(std::memory_order_acquire) && s.player.load(std::memory_order_acquire) == player) return &s;
    return nullptr;
}
Screen* findByController(void* ctrl)
{
    if (ctrl) for (auto& s : g_screens)
        if (s.controller.load(std::memory_order_acquire) == ctrl) return &s;
    return nullptr;
}

template <std::size_t S, std::size_t I> U __fastcall wrapped(U a, U b, U c, U d, U e, U f, U g, U h)
{
    auto& s = g_screens[S];
    void* const player = s.player.load(std::memory_order_relaxed);
    if (!player) return s.original[I](a, b, c, d, e, f, g, h);
    void* const previous = gameplayer::exchangeOverride(player);
    net::beginScreenSends(player);
    __try { return s.original[I](a, b, c, d, e, f, g, h); }
    __finally {
        net::endScreenSends();
        gameplayer::exchangeOverride(previous);
    }
}
template <std::size_t S, std::size_t... I> constexpr auto makeTable(std::index_sequence<I...>)
{
    return std::array<Slot, sizeof...(I)>{&wrapped<S, I>...};
}
template <std::size_t... S> constexpr auto makeTables(std::index_sequence<S...>)
{
    return std::array{makeTable<S>(std::make_index_sequence<kMaxSlots>{})...};
}
constexpr auto kWrapped = makeTables(std::make_index_sequence<kMaxScreens>{});

int memoryException(unsigned code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}
bool readPointer(const void* at, void*& out)
{
    return memory::copyGuarded(at, &out, sizeof(out));
}
bool callsBase(const std::uint8_t* fn, const std::uint8_t* base)
{
    if (fn == base) return true;
    if (!fn || !memory::inGameModule(fn)) return false;
    static std::uint8_t code[0x2000];
    if (!memory::copyGuarded(fn, code, sizeof(code))) return false;
    for (std::size_t off = 0; off + 5 <= sizeof(code); ++off) {
        if (code[off] != 0xE8) continue;
        std::int32_t rel = 0;
        std::memcpy(&rel, code + off + 1, sizeof(rel));
        if (fn + off + 5 + rel == base) return true;
    }
    return false;
}
bool writeVptrGuarded(void* object, void** vptr)
{
    __try { *static_cast<void***>(object) = vptr; return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
}

bool available() { return net::site(Site::BotScreenStackFlush) != nullptr; }
void expect(void* player, bool hidden)
{
    g_expectHidden.store(hidden, std::memory_order_release);
    g_expect.store(player, std::memory_order_release);
}
void cancel() { g_expect.store(nullptr, std::memory_order_release); }
bool expecting() { return g_expect.load(std::memory_order_acquire) != nullptr; }
bool expectingFor(void* player) { return player && g_expect.load(std::memory_order_acquire) == player; }
bool expectingHidden() { return expecting() && g_expectHidden.load(std::memory_order_acquire); }

void onConstructed(void* controller)
{
    void* const expected = g_expect.load(std::memory_order_acquire);
    if (!controller || !expected || gameplayer::overridePlayer() != expected || find(expected)) return;
    for (auto& s : g_screens) {
        if (s.controller.load(std::memory_order_acquire)) continue;
        s.player.store(expected, std::memory_order_release);
        s.hidden.store(g_expectHidden.load(std::memory_order_acquire), std::memory_order_release);
        s.destroyed.store(false, std::memory_order_release);
        s.world = net::playerWorld();
        s.controller.store(controller, std::memory_order_release);
        cancel();
        log().info(L"Bot: the game built {} screen for a bot ({:#x})", s.hidden.load(std::memory_order_acquire) ? L"a hidden" : L"an inventory",
                   reinterpret_cast<U>(controller));
        return;
    }
    notice::failOnce("BotScreen.noFreeScreen", L"Bot: no free bot screen slot", "Bot: no free bot screen slot");
}

bool adopt(void* player)
{
    Screen* const screen = find(player);
    if (!screen) return false;
    auto& s = *screen;
    const auto index = static_cast<std::size_t>(screen - g_screens);
    void* const controller = s.controller.load(std::memory_order_acquire);
    if (!controller || s.wrapped.load(std::memory_order_acquire) || s.destroyed.load(std::memory_order_acquire)) return false;
    void** vtable = nullptr;
    if (!readPointer(controller, reinterpret_cast<void*&>(vtable)) || !vtable || !memory::inGameModule(vtable)) return false;
    std::size_t slots = 0;
    for (; slots < kMaxSlots; ++slots) {
        void* fn = nullptr;
        if (!readPointer(vtable + slots, fn) || !fn || !memory::inGameModule(fn) || !memory::isExecutable(fn, 1)) break;
    }
    if (slots < 8) { log().warn(L"Bot: the bot's inventory screen has only {} vtable slots; not wrapped", slots); return false; }
    if (slots == kMaxSlots) {
        notice::failOnce("BotScreen.tooManySlots", L"Bot: inventory screen vtable exceeds the supported size; screen not wrapped", "Bot inventory screen is too large to wrap");
        return false;
    }
    auto** const copy = new void*[slots + 1];
    if (!memory::copyGuarded(vtable - 1, copy, (slots + 1) * sizeof(void*))) { delete[] copy; return false; }
    for (std::size_t i = 0; i < slots; ++i) {
        s.original[i] = reinterpret_cast<Slot>(copy[i + 1]);
        copy[i + 1] = reinterpret_cast<void*>(kWrapped[index][i]);
    }
    s.tickSlot = -1;
    if (const auto* const base = reinterpret_cast<const std::uint8_t*>(Scanner::instance().address(Target::ContainerScreenTick))) {
        for (std::size_t i = 0; i < slots && i < 16 && s.tickSlot < 0; ++i)
            if (callsBase(reinterpret_cast<const std::uint8_t*>(s.original[i]), base)) s.tickSlot = static_cast<int>(i);
    }
    if (s.tickSlot < 0) log().warn(L"Bot: could not find the tick of the bot's screen");
    else log().info(L"Bot: the bot's screen ticks with vtable slot {}", s.tickSlot);
    if (!writeVptrGuarded(controller, copy + 1)) { delete[] copy; return false; }
    s.originalTable = vtable; s.copy = copy; s.slots = slots;
    s.wrapped.store(true, std::memory_order_release);
    log().info(L"Bot: wrapped the bot's inventory screen ({} vtable slots)", slots);
    return true;
}

DestroyScope::DestroyScope(void* controller)
{
    Screen* const s = findByController(controller);
    if (!s) return;
    controller_ = controller;
    void* const player = s->player.load(std::memory_order_acquire);
    if (!player) return;
    active_ = true;
    previous_ = gameplayer::exchangeOverride(player);
    net::beginScreenSends(player);
}
DestroyScope::~DestroyScope()
{
    if (active_) {
        net::endScreenSends();
        gameplayer::exchangeOverride(previous_);
    }
    if (auto* s = findByController(controller_)) s->destroyed.store(true, std::memory_order_release);
}

bool hidden(void* player)
{
    const auto* s = find(player);
    return s && s->hidden.load(std::memory_order_acquire);
}
void* controller(void* player)
{
    const auto* s = find(player);
    return s && !s->destroyed.load(std::memory_order_acquire) ? s->controller.load(std::memory_order_acquire) : nullptr;
}
bool isHiddenController(void* ctrl)
{
    const auto* s = findByController(ctrl);
    return s && s->hidden.load(std::memory_order_acquire);
}
bool wrapsController(void* ctrl)
{
    const auto* s = findByController(ctrl);
    return s && s->wrapped.load(std::memory_order_acquire) && !s->destroyed.load(std::memory_order_acquire);
}
void* claimsScene(const void* sceneObject)
{
    void* const player = g_handing.load(std::memory_order_acquire);
    const auto* s = find(player);
    return sceneObject && s && s->hidden.load(std::memory_order_acquire) && !s->held.load(std::memory_order_acquire)
        && !s->destroyed.load(std::memory_order_acquire) ? player : nullptr;
}
void setHanding(void* player) { g_handing.store(player, std::memory_order_release); }
void setHeld(void* player, bool held)
{
    if (auto* s = find(player)) s->held.store(held, std::memory_order_release);
}
namespace {
bool tickGuarded(Slot fn, U controller, U& result)
{
    __try { result = fn(controller, 0, 0, 0, 0, 0, 0, 0); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
}
bool tickHidden(void* player, std::uint32_t& result)
{
    result = 0;
    const auto* s = find(player);
    if (!s || !s->wrapped.load(std::memory_order_acquire) || !s->held.load(std::memory_order_acquire)
        || s->destroyed.load(std::memory_order_acquire) || s->tickSlot < 0) return false;
    U value = 0;
    const auto index = static_cast<std::size_t>(s - g_screens);
    if (!tickGuarded(kWrapped[index][static_cast<std::size_t>(s->tickSlot)], reinterpret_cast<U>(s->controller.load(std::memory_order_acquire)), value)) return false;
    result = static_cast<std::uint32_t>(value);
    return true;
}
bool held(void* player)
{
    const auto* s = find(player);
    return s && s->held.load(std::memory_order_acquire);
}
bool alive(void* player)
{
    const auto* s = find(player);
    return s && !s->destroyed.load(std::memory_order_acquire);
}
bool holds(void* player) { return find(player) || expectingFor(player); }
bool anyBotPlayerScreen()
{
    if (expecting()) return true;
    for (const auto& s : g_screens) if (s.controller.load(std::memory_order_acquire)) return true;
    return false;
}
bool anyHiddenAlive()
{
    for (const auto& s : g_screens)
        if (s.controller.load(std::memory_order_acquire) && s.hidden.load(std::memory_order_acquire)
            && !s.destroyed.load(std::memory_order_acquire)) return true;
    return false;
}
void* visiblePlayer()
{
    for (const auto& s : g_screens)
        if (s.controller.load(std::memory_order_acquire) && !s.hidden.load(std::memory_order_acquire)
            && !s.destroyed.load(std::memory_order_acquire)) return s.player.load(std::memory_order_acquire);
    return nullptr;
}
bool hasFreeScreen()
{
    for (const auto& s : g_screens) if (!s.controller.load(std::memory_order_acquire)) return true;
    return false;
}
std::vector<void*> heldPlayers()
{
    std::vector<void*> players;
    for (const auto& s : g_screens)
        if (s.controller.load(std::memory_order_acquire) && s.held.load(std::memory_order_acquire)) players.push_back(s.player.load(std::memory_order_acquire));
    return players;
}

bool worldEnded(void* player)
{
    const auto* s = find(player);
    return s && s->world != net::playerWorld();
}
namespace {
bool restoreHeld(Screen& s)
{
    if (!s.held.load(std::memory_order_acquire)) return false;
    void* const controller = s.controller.load(std::memory_order_acquire);
    __try {
        return InterlockedCompareExchangePointer(static_cast<void**>(controller), s.originalTable, s.copy + 1) == s.copy + 1;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
}
void dropEnded()
{
    const auto serial = net::playerWorld();
    for (auto& s : g_screens) {
        void* const player = s.player.load(std::memory_order_acquire);
        if (!player || !s.controller.load(std::memory_order_acquire) || s.world == serial) continue;
        const bool detached = !s.copy || s.destroyed.load(std::memory_order_acquire) || restoreHeld(s);
        hooks::forgetBotScreen(player);
        s.held.store(false, std::memory_order_release);
        s.hidden.store(false, std::memory_order_release);
        s.player.store(nullptr, std::memory_order_release);
        if (detached) s.destroyed.store(true, std::memory_order_release);
        else notice::failOnce("BotScreen.retired", L"Bot: waiting for an old screen to be destroyed", "Bot: waiting for an old screen to be destroyed");
    }
}

void tick()
{
    dropEnded();
    for (auto& s : g_screens) {
        if (s.player.load(std::memory_order_acquire) && s.wrapped.load(std::memory_order_acquire) && !s.destroyed.load(std::memory_order_acquire)) {
            void* const bot = s.player.load(std::memory_order_acquire);
            void* const previous = gameplayer::exchangeOverride(bot);
            net::beginScreenSends(bot);
            const bool ok = gameplayer::flushStackRequests(bot);
            net::endScreenSends();
            gameplayer::exchangeOverride(previous);
            static bool told = false;
            if (!ok && !std::exchange(told, true)) (notice::failOnce("BotScreen.nbD139", L"Bot: cannot flush the bot's item stack requests; moving items in its inventory screen is not sent", "Bot: cannot flush the bot's item stack requests; moving items in its inventory screen is not sent"), log().warn(L"Bot: cannot flush the bot's item stack requests; moving items in its inventory screen is not sent"));
        }
        if (!s.destroyed.load(std::memory_order_acquire)) continue;
        delete[] std::exchange(s.copy, nullptr);
        s.slots = 0;
        s.wrapped.store(false, std::memory_order_release);
        s.controller.store(nullptr, std::memory_order_release);
        s.player.store(nullptr, std::memory_order_release);
        s.destroyed.store(false, std::memory_order_release);
        s.held.store(false, std::memory_order_release);
        s.hidden.store(false, std::memory_order_release);
        s.tickSlot = -1;
        log().info(L"Bot: the bot's inventory screen is gone");
    }
}

bool localScreenOpen()
{
    static int hudOnly = -1;
    static std::uint64_t world = 0;
    const int count = hooks::sceneStackCount();
    if (count < 0) return false;
    if (const auto generation = blockwrite::worldGeneration(); generation != world) { world = generation; hudOnly = -1; }
    if (input::isInGameplay() || hudOnly < 0 || count < hudOnly) hudOnly = count;
    if (count > hudOnly) return true;
    const auto gate = gameplayer::localScreenGate();
    return gate && !*gate;
}

}
