#include "core/Client.h"
#include "NetworkLayout.h"
#include "GamePlayer.h"
#include "BotNet.h"
#include "BotSignatures.h"
#include "BotScreen.h"
#include "GameCodec.h"
#include "GamePacket.h"
#include "GameString.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/GameData.h"
#include "hooks/Detours.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include <Windows.h>
#include <atomic>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <mutex>
#include <utility>
#include <vector>

namespace tsukuyomi::bot::gameplayer {
namespace {
using U = std::uintptr_t;
using CtorFn = void*(__fastcall*)(void* self, void* client, void* level, void* name, U gameType, U hosting, U netId, U flag, U uuid,
                                  U playFabId, U subId, U identity, U owner);
using CreateEntityFn = void(__fastcall*)(void* storage, std::uint32_t* out);
using GetLocalPlayerFn = void*(__fastcall*)(void* client);
using ContainerFn = void*(__fastcall*)(void* entityContext);
using GetItemFn = const void*(__fastcall*)(void* container, int slot);
using SizeFn = int(__fastcall*)(void* container);
using DeleteFn = void*(__fastcall*)(void* self, std::uint32_t flags);
using DispatchFn = void(__fastcall*)(void* dispatcher, void* networkId, void* callback, void* shared);

constexpr std::size_t kSubClientBoxes = 0x1e0, kPlayerConnection = 0x828, kConnectionNetworkId = 0x18;
constexpr std::size_t kPacketDispatcher = 0x20, kDispatchSlot = 1;
constexpr std::size_t kEntityContext = 0x08;
constexpr std::size_t kDeleteSlot = 8;
constexpr std::size_t kIdentityBytes = 0x800;
constexpr U kGameTypeDefault = 5;

struct Layout {
    CtorFn ctor = nullptr;
    std::uint32_t playerSize = 0;
    CreateEntityFn createEntity = nullptr;
    std::uint32_t entityStorage = 0;
    std::byte* handlerVtable = nullptr;
    std::uint8_t handlerClient = 0;
    std::uint32_t getLocalPlayerSlot = 0;
    std::uint32_t playerLevel = 0;
    std::uint32_t supplies = 0, suppliesContainer = 0, containerSize = 0;
    std::uint8_t getItemSlot = 0;
    ContainerFn armorContainer = nullptr, handContainer = nullptr;
    std::uint8_t handEntity = 0;
    std::uint32_t offhandSlot = 0;
    std::uint32_t cursorItems = 0, stackStride = 0;
};
Layout g_l;
std::atomic<bool> g_ready{false};
bool g_tried = false;

void** g_patchedSlot = nullptr;
std::atomic<GetLocalPlayerFn> g_getLocalPlayer{nullptr};
thread_local void* t_override = nullptr;
void* __fastcall detourGetLocalPlayer(void* client) { return t_override ? t_override : g_getLocalPlayer.load(std::memory_order_acquire)(client); }
bool callGetLocalPlayer(GetLocalPlayerFn fn, void* client, void*& out)
{
    __try {
        out = fn(client);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        out = nullptr;
        return false;
    }
}
struct OverrideScope {
    void* previous;
    explicit OverrideScope(void* player) : previous(t_override) { t_override = player; }
    ~OverrideScope() { t_override = previous; }
};

std::mutex g_mutex;
std::vector<std::pair<void*, unsigned long long>> g_released;
std::vector<void*> g_bots;
std::atomic<std::uint64_t> g_live{0}, g_made{0}, g_destroyed{0}, g_leaked{0};

int memoryException(unsigned code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}
template <class T> bool readAt(const std::byte* at, T& out) { return at && memory::copyGuarded(at, &out, sizeof(T)); }
std::byte* rel32(std::byte* at)
{
    std::int32_t rel = 0;
    return readAt(at, rel) ? at + 4 + rel : nullptr;
}
std::byte* functionStart(std::byte* site)
{
    DWORD64 imageBase = 0;
    const auto* entry = site ? RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(site), &imageBase, nullptr) : nullptr;
    return entry ? reinterpret_cast<std::byte*>(imageBase + entry->BeginAddress) : nullptr;
}
constexpr std::uint16_t W = 0x100;
std::byte* findIn(std::byte* begin, std::size_t size, const std::uint16_t* pattern, std::size_t n)
{
    if (!begin || size < n) return nullptr;
    for (std::size_t i = 0; i + n <= size; ++i) {
        std::size_t k = 0;
        for (; k < n; ++k)
            if (pattern[k] != W && static_cast<std::uint8_t>(begin[i + k]) != pattern[k]) break;
        if (k == n) return begin + i;
    }
    return nullptr;
}
std::uint32_t strideFromMagic(std::uint32_t magic)
{
    std::uint32_t inverse = magic;
    for (int i = 0; i < 5; ++i) inverse *= 2 - magic * inverse;
    return inverse * 8;
}

bool createEntityGuarded(void* registry, std::uint32_t* id)
{
    __try {
        g_l.createEntity(static_cast<std::byte*>(registry) + g_l.entityStorage, id);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
void* constructGuarded(void* memory, void* client, void* level, void* name, void* netId, const std::uint8_t* uuid, void* playFabId,
                       std::uint8_t sub, void* identity, void* owner, unsigned* code)
{
    __try {
        return g_l.ctor(memory, client, level, name, kGameTypeDefault, 0, reinterpret_cast<U>(netId), 0, reinterpret_cast<U>(uuid),
                        reinterpret_cast<U>(playFabId), sub, reinterpret_cast<U>(identity), reinterpret_cast<U>(owner));
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
bool deleteGuarded(void* player)
{
    __try {
        (*static_cast<DeleteFn**>(player))[kDeleteSlot](player, 1);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
bool dispatchGuarded(void* object, void* control, void* networkId, void* handler)
{
    __try {
        void* const dispatcher = *reinterpret_cast<void**>(static_cast<std::byte*>(object) + kPacketDispatcher);
        if (!dispatcher) return false;
        void* shared[2] = {object, control};
        reinterpret_cast<DispatchFn>((*static_cast<void***>(dispatcher))[kDispatchSlot])(dispatcher, networkId, handler, shared);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
struct Stacks { const void* slots[36]; const void* armor[4]; const void* offhand; const void* cursor; };
bool stacksGuarded(std::byte* player, Stacks* out)
{
    __try {
        std::memset(out, 0, sizeof(*out));
        auto* const supplies = *reinterpret_cast<std::byte**>(player + g_l.supplies);
        void* const container = *reinterpret_cast<void**>(supplies + g_l.suppliesContainer);
        const auto* const vtable = *static_cast<std::byte**>(container);
        const int size = (*reinterpret_cast<const SizeFn*>(vtable + g_l.containerSize))(container);
        const auto getItem = *reinterpret_cast<const GetItemFn*>(vtable + g_l.getItemSlot);
        for (int i = 0; i < 36 && i < size; ++i) out->slots[i] = getItem(container, i);
        for (int i = 0; i < 36; ++i) if (!out->slots[i]) return false;
        void* const armor = g_l.armorContainer(player + g_l.handEntity);
        if (!armor) return false;
        const auto armorItem = *reinterpret_cast<const GetItemFn*>(*static_cast<std::byte**>(armor) + g_l.getItemSlot);
        for (int i = 0; i < 4; ++i) out->armor[i] = armorItem(armor, i);
        for (int i = 0; i < 4; ++i) if (!out->armor[i]) return false;
        void* const hand = g_l.handContainer(player + g_l.handEntity);
        if (!hand) return false;
        out->offhand = (*reinterpret_cast<const GetItemFn*>(*static_cast<std::byte**>(hand) + g_l.getItemSlot))(hand, static_cast<int>(g_l.offhandSlot));
        if (!out->offhand) return false;
        auto* const begin = *reinterpret_cast<std::byte**>(player + g_l.cursorItems);
        auto* const end = *reinterpret_cast<std::byte**>(player + g_l.cursorItems + 8);
        if (begin && end - begin >= static_cast<std::ptrdiff_t>(g_l.stackStride)) out->cursor = begin;
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}

struct GameString { union { char small[16]; char* large; }; std::uint64_t size; std::uint64_t capacity; };
bool makeString(GameString& s, const std::string& text)
{
    std::memset(&s, 0, sizeof(s));
    s.size = text.size();
    if (text.size() < 16) {
        std::memcpy(s.small, text.data(), text.size());
        s.capacity = 15;
        return true;
    }
    s.capacity = text.size() | 0xf;
    s.large = static_cast<char*>(hooks::callGameAllocate(s.capacity + 1));
    if (!s.large) return false;
    std::memcpy(s.large, text.data(), text.size());
    s.large[text.size()] = 0;
    return true;
}
void uuidOf(const std::string& name, std::uint8_t out[16])
{
    std::uint64_t a = 0xcbf29ce484222325ull, b = 0x84222325cbf29ce4ull;
    for (const char c : name) { a = (a ^ static_cast<std::uint8_t>(c)) * 0x100000001b3ull; b = (b ^ static_cast<std::uint8_t>(c)) * 0x100000001b3ull ^ 0x55; }
    std::memcpy(out, &a, 8); std::memcpy(out + 8, &b, 8);
    out[6] = static_cast<std::uint8_t>((out[6] & 0x0f) | 0x40);
    out[8] = static_cast<std::uint8_t>((out[8] & 0x3f) | 0x80);
}

void* realHandler()
{
    auto* const system = static_cast<std::byte*>(net::networkSystem());
    void* box = nullptr;
    void* handler = nullptr;
    void* vtable = nullptr;
    if (!system || !memory::copyGuarded(system + kSubClientBoxes, &box, 8) || !box || !memory::copyGuarded(box, &handler, 8) || !handler
        || !memory::copyGuarded(handler, &vtable, 8) || vtable != g_l.handlerVtable) return nullptr;
    return handler;
}
void* realPlayer()
{
    void* const player = GameData::instance().player();
    const void* const playerVtable = GameData::instance().playerVtable();
    void* vtable = nullptr;
    if (!player || !memory::copyGuarded(player, &vtable, 8) || (!playerVtable || vtable != playerVtable)) return nullptr;
    return player;
}

template<class Fn>
bool patchSlot(void** slot, void* detour, std::atomic<Fn>& original, void* expected = nullptr)
{
    void* current = nullptr;
    if (!memory::copyGuarded(slot, &current, 8) || !memory::inGameModule(current) || (expected && current != expected)) return false;
    DWORD protect = 0;
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &protect)) return false;
    original.store(reinterpret_cast<Fn>(current), std::memory_order_release);
    const bool installed = InterlockedCompareExchangePointer(slot, detour, current) == current;
    VirtualProtect(slot, 8, protect, &protect);
    return installed;
}
bool unpatchSlot(void** slot, void* original, void* detour)
{
    DWORD protect = 0;
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &protect)) {
        void* current = nullptr;
        if (!memory::copyGuarded(slot, &current, sizeof(current)) || current == detour) {
            notice::failOnce("GamePlayer.unpatch", L"Bot: a patched vtable slot could not be restored; the DLL stays loaded",
                             "Bot: a patched vtable slot could not be restored; the DLL stays loaded");
            Client::instance().markUnsafeToUnload();
            return false;
        }
        return true;
    }
    InterlockedCompareExchangePointer(slot, original, detour);
    VirtualProtect(slot, 8, protect, &protect);
    return true;
}
bool patchGetLocalPlayer(void* client)
{
    if (g_patchedSlot) return true;
    void** vtable = nullptr;
    if (!memory::copyGuarded(client, &vtable, 8) || !vtable) return false;
    void** const slot = vtable + g_l.getLocalPlayerSlot / 8;
    if (!patchSlot(slot, reinterpret_cast<void*>(&detourGetLocalPlayer), g_getLocalPlayer)) return false;
    g_patchedSlot = slot;
    return true;
}

bool readHandlerHead(const std::byte* head, std::uint8_t& client, std::uint32_t& slot, std::uint32_t* level)
{
    std::uint8_t modrm = 0;
    std::uint8_t narrow = 0;
    if (!head || !readAt(head + 9, client) || !readAt(head + 15, modrm) || modrm != 0x40
        || !readAt(head + 16, narrow)) return false;
    slot = narrow;
    return !level || readAt(head + 0x37, *level);
}

const char* g_layoutFailure = nullptr;
bool fail(const char* step) { g_layoutFailure = step; return false; }

bool readLayout()
{
    auto* const ctorSite = net::site(Site::GamePlayerCtorSite);
    if (!ctorSite || !readAt(ctorSite + 1, g_l.playerSize)) return fail("ctor");
    g_l.ctor = reinterpret_cast<CtorFn>(rel32(ctorSite + 0x9b));
    static const std::uint16_t kEntity[] = {0x48, 0x3D, 0xFF, 0xFF, 0x03, 0x00, 0x0F, 0x92, 0xC0, 0x08, 0xC8, 0x75, W, 0x48, 0x8B, 0x05, W, W, W, W,
                                            0xC7, 0x00, 0xDE, 0xC0, 0xAD, 0xDE, 0x48, 0x8D, 0x8F};
    auto* const startGame = functionStart(ctorSite);
    const std::size_t startGameSize = startGame ? memory::functionSize(startGame) : 0;
    auto* const entity = findIn(startGame, startGameSize, kEntity, std::size(kEntity));
    std::uint8_t call = 0;
    if (!entity || !readAt(entity + std::size(kEntity), g_l.entityStorage) || !readAt(entity + std::size(kEntity) + 11, call) || call != 0xE8) return fail("entity");
    g_l.createEntity = reinterpret_cast<CreateEntityFn>(rel32(entity + std::size(kEntity) + 12));
    auto* const handlerCtor = net::site(Site::TerrainHandlerCtor);
    g_l.handlerVtable = handlerCtor ? rel32(handlerCtor + 0x31) : nullptr;
    auto* const head = net::site(Site::GamePlayerHandlerHead);
    if (!readHandlerHead(head, g_l.handlerClient, g_l.getLocalPlayerSlot, &g_l.playerLevel)) return fail("handler head");
    auto* const supplies = net::site(Site::GamePlayerSupplies);
    if (!supplies || !readAt(supplies + 3, g_l.supplies) || !readAt(supplies + 10, g_l.suppliesContainer) || !readAt(supplies + 20, g_l.containerSize)
        || !readAt(supplies + 0x37, g_l.getItemSlot)) return fail("supplies");
    auto* const hand = net::site(Site::GamePlayerOffhand);
    auto* const armor = net::site(Site::GamePlayerArmor);
    auto* const cursor = net::site(Site::GamePlayerCursor);
    std::uint8_t armorGetItem = 0, handGetItem = 0;
    std::uint32_t magic = 0;
    if (!hand || !armor || !cursor || !readAt(hand + 10, g_l.handEntity) || !readAt(hand + 0x1c, g_l.offhandSlot) || !readAt(hand + 0x17, handGetItem)
        || !readAt(armor + 0x1a, armorGetItem) || !readAt(cursor + 3, g_l.cursorItems) || !readAt(cursor + 0x17, magic)) return fail("hand/armor/cursor");
    g_l.handContainer = reinterpret_cast<ContainerFn>(rel32(hand + 12));
    g_l.armorContainer = reinterpret_cast<ContainerFn>(rel32(armor + 15));
    g_l.stackStride = strideFromMagic(magic);
    if (armorGetItem != g_l.getItemSlot || handGetItem != g_l.getItemSlot) return fail("getItem slot");
    g_layoutFailure = "sizes";
    return g_l.ctor && g_l.createEntity && g_l.handlerVtable && g_l.playerSize >= 0x1000 && g_l.playerSize < 0x4000 && g_l.stackStride >= 0x60
        && g_l.stackStride < 0x200 && g_l.getLocalPlayerSlot % 8 == 0 && g_l.getItemSlot % 8 == 0 && g_l.containerSize % 8 == 0;
}
}

Handle& Handle::operator=(Handle&& other) noexcept
{
    if (this != &other) {
        reset();
        player_ = std::exchange(other.player_, nullptr);
        world_ = other.world_;
        failed = other.failed;
        other.failed = false;
    }
    return *this;
}
void Handle::reset()
{
    if (!player_) return;
    std::lock_guard lock(g_mutex);
    g_released.emplace_back(std::exchange(player_, nullptr), world_);
}

bool initialize()
{
    if (std::exchange(g_tried, true)) return g_ready.load(std::memory_order_acquire);
    const bool packets = gamepacket::available();
    if (!packets || !readLayout()) {
        log().warn(L"Bot: the game's player for bots failed at {}", packets ? (g_layoutFailure ? std::wstring(g_layoutFailure, g_layoutFailure + std::strlen(g_layoutFailure)) : std::wstring(L"?")) : std::wstring(L"packets"));
        notice::failOnce("BotGamePlayer", L"Bot: the game's player for bots is unavailable - bots' inventories are not updated",
            "Bot: the game's player for bots is unavailable");
        return false;
    }
    g_ready.store(true, std::memory_order_release);
    return true;
}
bool available() { return g_ready.load(std::memory_order_acquire); }

bool handlerClientLayout(std::size_t& clientOffset, std::size_t& localPlayerSlot)
{
    std::uint8_t clientField = 0;
    std::uint32_t slot = 0;
    if (!readHandlerHead(net::site(Site::GamePlayerHandlerHead), clientField, slot, nullptr) || clientField == 0 || clientField % 8 != 0
        || slot == 0 || slot % 8 != 0 || slot >= 0x1000) return false;
    clientOffset = clientField;
    localPlayerSlot = slot / 8;
    return true;
}

std::size_t handlerSize()
{
    static std::atomic<std::uint32_t> cached{0};
    if (const std::uint32_t known = cached.load(std::memory_order_relaxed)) return known;
    void* const handler = realHandler();
    void** vtable = nullptr;
    void* dtor = nullptr;
    if (!handler || !memory::copyGuarded(handler, &vtable, 8) || !vtable || !memory::copyGuarded(vtable, &dtor, 8) || !memory::inGameModule(dtor)) return 0;
    DWORD64 imageBase = 0;
    const auto* const entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(dtor), &imageBase, nullptr);
    if (!entry || reinterpret_cast<void*>(imageBase + entry->BeginAddress) != dtor) return 0;
    const std::size_t length = entry->EndAddress - entry->BeginAddress;
    if (length == 0 || length > 0x4000) return 0;
    std::vector<std::byte> code(length);
    if (!memory::copyGuarded(dtor, code.data(), length)) return 0;
    const auto size = networklayout::readSizedDelete(code);
    if (!size || *size < 0x100) return 0;
    cached.store(*size, std::memory_order_relaxed);
    return *size;
}

void* clientLocalPlayer(void* client)
{
    if (!memory::plausiblePointer(client)) return nullptr;
    static std::atomic<std::uint32_t> slotBytes{0};
    std::uint32_t slot = slotBytes.load(std::memory_order_relaxed);
    if (slot == 0) {
        auto* const head = net::site(Site::GamePlayerHandlerHead);
        std::uint8_t clientField = 0;
        if (!readHandlerHead(head, clientField, slot, nullptr) || slot == 0 || slot % 8 != 0 || slot >= 0x1000) return nullptr;
        slotBytes.store(slot, std::memory_order_relaxed);
    }
    GetLocalPlayerFn fn = g_patchedSlot ? g_getLocalPlayer.load(std::memory_order_acquire) : nullptr;
    if (!fn) {
        void** vtable = nullptr;
        void* original = nullptr;
        if (!memory::copyGuarded(client, &vtable, 8) || !memory::plausiblePointer(vtable)
            || !memory::copyGuarded(vtable + slot / 8, &original, 8) || !memory::inGameModule(original)) return nullptr;
        fn = reinterpret_cast<GetLocalPlayerFn>(original);
    }
    void* player = nullptr;
    return callGetLocalPlayer(fn, client, player) ? player : nullptr;
}

void shutdownActions();
void shutdown()
{
    shutdownActions();
    if (g_patchedSlot && unpatchSlot(g_patchedSlot, reinterpret_cast<void*>(g_getLocalPlayer.load(std::memory_order_acquire)),
                                      reinterpret_cast<void*>(&detourGetLocalPlayer))) g_patchedSlot = nullptr;
    std::lock_guard lock(g_mutex);
    g_released.clear();
}

Handle create(const std::string& name, std::uint8_t sub, std::string& error)
{
    Handle handle;
    if (!available()) { error = "the game's player is unavailable"; return handle; }
    void* const handler = realHandler();
    auto* const player = static_cast<std::byte*>(realPlayer());
    void* client = nullptr;
    void* level = nullptr;
    void* connection = nullptr;
    std::uint64_t context[2] = {};
    if (!handler || !player || !memory::copyGuarded(static_cast<std::byte*>(handler) + g_l.handlerClient, &client, 8) || !client
        || !memory::copyGuarded(player + g_l.playerLevel, &level, 8) || !level || !memory::copyGuarded(player + kPlayerConnection, &connection, 8)
        || !connection || !memory::copyGuarded(player + kEntityContext, context, sizeof(context)) || !context[0] || !context[1]) {
        error = "your player is not ready";
        return handle;
    }
    {
        void** vtable = nullptr;
        std::byte* destructor = nullptr;
        bool writesVtable = false;
        if (memory::copyGuarded(player, &vtable, 8) && memory::copyGuarded(vtable + kDeleteSlot, &destructor, 8) && memory::inGameModule(destructor)) {
            std::uint8_t code[0x40] = {};
            if (memory::copyGuarded(destructor, code, sizeof(code)))
                for (std::size_t i = 0; i + 7 <= sizeof(code) && !writesVtable; ++i)
                    if (code[i] == 0x48 && code[i + 1] == 0x8D && (code[i + 2] & 0xC7) == 0x05) {
                        std::int32_t rel = 0;
                        std::memcpy(&rel, code + i + 3, 4);
                        writesVtable = destructor + i + 7 + rel == reinterpret_cast<std::byte*>(vtable);
                    }
        }
        if (!writesVtable) { error = "the game's player destructor has an unexpected shape"; return handle; }
    }
    if (!patchGetLocalPlayer(client)) { error = "cannot redirect the game's local player"; return handle; }
    std::uint32_t id = 0xffffffff;
    if (!createEntityGuarded(reinterpret_cast<void*>(context[0]), &id)) { error = "creating the entity faulted"; return handle; }
    std::uint64_t owner[4] = {context[0], context[1], id, 1};
    std::uint8_t uuid[16];
    uuidOf(name, uuid);
    GameString gameName{}, playFabId{};
    if (!makeString(gameName, name) || !makeString(playFabId, {})) { error = "out of memory"; return handle; }
    alignas(16) static std::uint8_t identity[kIdentityBytes];
    std::memset(identity, 0, sizeof(identity));
    void* const memory = hooks::callGameAllocate(g_l.playerSize);
    if (!memory) { error = "out of memory"; return handle; }
    std::memset(memory, 0, g_l.playerSize);
    unsigned code = 0;
    void* const made = constructGuarded(memory, client, level, &gameName, static_cast<std::byte*>(connection) + kConnectionNetworkId, uuid, &playFabId,
                                        sub, identity, owner, &code);
    if (!made) {
        error = std::format("the game's player constructor faulted ({:#x})", code);
        return handle;
    }
    handle.player_ = memory;
    handle.world_ = net::playerWorld();
    ++g_made; ++g_live;
    { std::lock_guard lock(g_mutex); g_bots.push_back(memory); }
    log().info(L"Bot: made the game's player for {} (sub {}, entity {:#x}; {} alive)", std::wstring(name.begin(), name.end()), sub, id, g_live.load());
    return handle;
}

void* exchangeOverride(void* player) { return std::exchange(t_override, player); }
namespace {
struct AbilitiesSite {
    void(__fastcall* make)(void* abilities) = nullptr;
    void(__fastcall* read)(const void* serialized, void* abilities) = nullptr;
    std::uint8_t field = 0;
    std::uint32_t slot = 0;
};
AbilitiesSite abilitiesSite()
{
    static const AbilitiesSite site = [] {
        AbilitiesSite out;
        auto* const at = reinterpret_cast<const std::uint8_t*>(net::site(Site::BotAbilitiesApply));
        std::int32_t make = 0, read = 0;
        if (!at || !memory::copyGuarded(at + 8, &make, 4) || !memory::copyGuarded(at + 0x17, &read, 4) || !memory::copyGuarded(at + 0xf, &out.field, 1)
            || !memory::copyGuarded(at + 0x67, &out.slot, 4) || out.slot % 8 || out.slot > 0x1000)
            return AbilitiesSite{};
        out.make = reinterpret_cast<decltype(out.make)>(at + 0xc + make);
        out.read = reinterpret_cast<decltype(out.read)>(at + 0x1b + read);
        return out;
    }();
    return site;
}
using SetAbilitiesFn = void(__fastcall*)(void* player, const void* abilities);
alignas(16) std::uint8_t g_abilities[0x1000];
bool applyAbilitiesGuarded(const AbilitiesSite& site, const std::uint8_t* serialized, void* player, std::uint32_t slot)
{
    __try {
        std::memset(g_abilities, 0, sizeof(g_abilities));
        site.make(g_abilities);
        site.read(serialized, g_abilities);
        auto* const vtable = *static_cast<void***>(player);
        reinterpret_cast<SetAbilitiesFn>(vtable[slot / 8])(player, g_abilities);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
}
bool applyAbilities(const Handle& handle, protocol::Bytes body, std::int64_t uniqueId, bool& applied)
{
    applied = false;
    const auto site = abilitiesSite();
    if (!site.make || !handle.get()) return false;
    auto packet = gamepacket::create(0xbb);
    if (!packet || !gamepacket::read(packet, body)) return false;
    const auto* const serialized = reinterpret_cast<const std::uint8_t*>(packet.object()) + site.field;
    std::int64_t target = 0;
    if (!memory::copyGuarded(serialized, &target, sizeof(target))) return false;
    if (target != uniqueId) return true;
    OverrideScope scope(handle.get());
    if (!applyAbilitiesGuarded(site, serialized, handle.get(), site.slot)) return false;
    applied = true;
    return true;
}
bool isBotPlayer(const void* player)
{
    if (!player) return false;
    std::lock_guard lock(g_mutex);
    return std::find(g_bots.begin(), g_bots.end(), player) != g_bots.end();
}
namespace {
using SetGameTypeFn = void(__fastcall*)(void* player, std::int32_t gameType);
bool setGameTypeGuarded(SetGameTypeFn fn, void* player, std::int32_t gameType)
{
    __try { fn(player, gameType); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
}
bool setGameType(const Handle& handle, std::int32_t gameType)
{
    static SetGameTypeFn fn = [] {
        const auto* const site = Scanner::instance().address(Target::PlayerGameModeSite);
        if (!site) return SetGameTypeFn{};
        DWORD64 image = 0;
        const auto* const entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(site), &image, nullptr);
        return entry ? reinterpret_cast<SetGameTypeFn>(image + entry->BeginAddress) : SetGameTypeFn{};
    }();
    if (!fn || !handle.get()) return false;
    return setGameTypeGuarded(fn, handle.get(), gameType);
}
void* overridePlayer() { return t_override; }
bool read(const Handle& handle, GameInventory& out)
{
    if (!available() || !handle.get()) return false;
    Stacks stacks{};
    if (!stacksGuarded(static_cast<std::byte*>(handle.get()), &stacks)) return false;
    out = {};
    for (std::size_t i = 0; i < 36; ++i) out.slots[i] = gamecodec::itemFromStack(stacks.slots[i]);
    for (std::size_t i = 0; i < 4; ++i) out.armor[i] = gamecodec::itemFromStack(stacks.armor[i]);
    out.offhand = gamecodec::itemFromStack(stacks.offhand);
    out.cursor = gamecodec::itemFromStack(stacks.cursor);
    return true;
}

bool hand(const Handle& handle, std::uint16_t id, protocol::Bytes body, std::uint64_t& sent)
{
    sent = 0;
    if (!available() || !handle.get()) return false;
    void* const handler = realHandler();
    auto* const player = static_cast<std::byte*>(realPlayer());
    void* connection = nullptr;
    if (!handler || !player || !memory::copyGuarded(player + kPlayerConnection, &connection, 8) || !connection) return false;
    auto packet = gamepacket::create(id);
    if (!packet || !gamepacket::read(packet, body)) return false;
    const auto before = net::gameSendCount();
    bool ok = false;
    {
        OverrideScope scope(handle.get());
        ok = dispatchGuarded(packet.object(), packet.control(), static_cast<std::byte*>(connection) + kConnectionNetworkId, handler);
    }
    sent = net::gameSendCount() - before;
    if (!ok) packet.abandon();
    return ok;
}

std::vector<std::pair<std::uint16_t, std::string>> handToGame(std::uint16_t id, protocol::Bytes body, std::string& why)
{
    void* const handler = realHandler();
    auto* const player = static_cast<std::byte*>(realPlayer());
    void* connection = nullptr;
    if (!handler || !player || !memory::copyGuarded(player + kPlayerConnection, &connection, 8) || !connection) { why = "no local player"; return {}; }
    auto packet = gamepacket::create(id);
    if (!packet || !gamepacket::read(packet, body)) { why = "the game could not read the packet"; return {}; }
    net::armCaptureAll();
    const bool ok = dispatchGuarded(packet.object(), packet.control(), static_cast<std::byte*>(connection) + kConnectionNetworkId, handler);
    auto bodies = net::takeCaptureAll();
    if (!ok) { packet.abandon(); why = "the game's handler faulted"; return {}; }
    return bodies;
}

namespace {
std::mutex g_preparedMutex;
std::vector<void*> g_prepared;
std::mutex g_idsMutex;
std::vector<std::pair<void*, std::uint64_t>> g_idsSet;
}
namespace { void clearPlayerActions(void* player); }

void tick()
{
    std::vector<std::pair<void*, unsigned long long>> released;
    {
        std::lock_guard lock(g_mutex);
        for (auto it = g_released.begin(); it != g_released.end();) {
            if (botscreen::holds(it->first)) { ++it; continue; }
            released.push_back(*it); it = g_released.erase(it);
        }
    }
    if (released.empty()) return;
    const auto world = net::playerWorld();
    const bool inWorld = realPlayer() != nullptr;
    for (const auto& [player, madeIn] : released) {
        { std::lock_guard lock(g_mutex); std::erase(g_bots, player); }
        { std::lock_guard lock(g_preparedMutex); std::erase(g_prepared, player); }
        { std::lock_guard lock(g_idsMutex); std::erase_if(g_idsSet, [&](const auto& entry) { return entry.first == player; }); }
        clearPlayerActions(player);
        --g_live;
        if (!inWorld || madeIn != world) { ++g_leaked; continue; }
        if (deleteGuarded(player)) ++g_destroyed;
        else {
            ++g_leaked;
            notice::failOnce("BotGamePlayerDelete", L"Bot: removing a bot's game player faulted", "Bot: removing a bot's game player faulted");
        }
    }
    log().info(L"Bot: released game players: {} destroyed, {} left behind in total ({} alive)", g_destroyed.load(), g_leaked.load(), g_live.load());
}

namespace {
using SendAuthFn = void(__fastcall*)(void* player);
using InitFn = void(__fastcall*)(void* player);
using PosRotFn = void(__fastcall*)(void* actor, const float* feet, const float* rotation);
using DeltaFn = void(__fastcall*)(void* actor, const float* delta);
using HeadYawFn = void(__fastcall*)(void* actor, float yaw);
using CollisionFn = void(__fastcall*)(void* entityContext, bool value);
using RotationCopyFn = void(__fastcall*)(void* unused, const void* rotation, void* action);
using AssureFn = std::byte*(__fastcall*)(void* registry, std::uint32_t id);
using MoveTransferFn = void(__fastcall*)(void* moveInput, void* payload);
using ActionTransferFn = void(__fastcall*)(void* payload, void* action);
using EquipmentPayloadFn = void(__fastcall*)(void* out, std::uint64_t runtimeId, const void* stack, std::int32_t slot, std::int32_t selected,
                                             std::uint8_t container);
using EquipmentPacketFn = void*(__fastcall*)(void* packet, void* payload);
using PacketDtorFn = void*(__fastcall*)(void* packet, std::uint32_t flags);

constexpr std::size_t kInitSlot = 3, kDeltaSlot = 22;
constexpr float kEyeHeight = 1.62f;

struct AuthLayout {
    SendAuthFn send = nullptr;
    PosRotFn posRot = nullptr;
    HeadYawFn headYaw = nullptr;
    CollisionFn collision = nullptr;
    RotationCopyFn rotationCopy = nullptr;
    AssureFn assure = nullptr;
    MoveTransferFn moveTransfer = nullptr;
    ActionTransferFn actionTransfer = nullptr;
    EquipmentPayloadFn equipmentPayload = nullptr;
    EquipmentPacketFn equipmentPacket = nullptr;
    void(__fastcall* setUniqueId)(void* actor, std::int64_t id) = nullptr;
    void(__fastcall* setRuntimeId)(void* actor, std::uint64_t id) = nullptr;
    std::uint32_t moveStride = 0, actionStride = 0, rotationField = 0;
    std::uint32_t interactionStride = 0;
    std::uint32_t moveVector = 0x24, interactRotation = 0x34, cameraOrientation = 0x54;
    std::uint32_t flagsField = 0;
};
AuthLayout g_a;
std::atomic<bool> g_authReady{false};
bool g_authTried = false;
struct Source { std::uint8_t kind = 0xff; std::uint8_t offset = 0; std::uint8_t bit = 0; };
std::array<Source, 128> g_flagSource{};
thread_local const Handle* t_current = nullptr;

std::uint32_t fnv1a(const char* text)
{
    std::uint32_t h = 0x811c9dc5u;
    for (; *text; ++text) h = (h ^ static_cast<std::uint8_t>(*text)) * 0x1000193u;
    return h;
}
const std::uint32_t kMoveInputId = fnv1a("MoveInputComponent"), kPlayerActionId = fnv1a("PlayerActionComponent"),
                    kVerticalCollisionId = fnv1a("VerticalCollisionFlagComponent"), kInteractionModelId = fnv1a("PlayerInteractionModelComponent");

bool containsImmediate(const std::byte* begin, std::size_t size, std::uint32_t value)
{
    std::uint8_t code[0x400] = {};
    size = (std::min)(size, sizeof(code));
    if (!begin || !memory::copyGuarded(begin, code, size)) return false;
    for (std::size_t i = 0; i + 4 <= size; ++i)
        if (std::memcmp(code + i, &value, 4) == 0) return true;
    return false;
}
std::byte* findWild(std::byte* begin, std::size_t size, const std::uint16_t* pattern, std::size_t n)
{
    if (!begin || size < n) return nullptr;
    std::vector<std::uint8_t> code(size);
    if (!memory::copyGuarded(begin, code.data(), size)) return nullptr;
    for (std::size_t i = 0; i + n <= size; ++i) {
        std::size_t k = 0;
        for (; k < n; ++k)
            if (pattern[k] != W && code[i + k] != pattern[k]) break;
        if (k == n) return begin + i;
    }
    return nullptr;
}

std::byte* componentGuarded(std::byte* player, std::uint32_t id, std::size_t stride)
{
    __try {
        void* const registry = *reinterpret_cast<void**>(player + kEntityContext + 8);
        const std::uint32_t entity = *reinterpret_cast<std::uint32_t*>(player + kEntityContext + 0x10);
        std::byte* const storage = g_a.assure(registry, id);
        if (!storage) return nullptr;
        const std::uint32_t e = entity & 0x3ffff;
        auto* const pagesBegin = *reinterpret_cast<std::uint32_t***>(storage + 8);
        auto* const pagesEnd = *reinterpret_cast<std::uint32_t***>(storage + 0x10);
        if ((e >> 11) >= static_cast<std::size_t>(pagesEnd - pagesBegin) || !pagesBegin[e >> 11]) return nullptr;
        const std::uint32_t index = pagesBegin[e >> 11][e & 0x7ff];
        if (((entity & 0xfffc0000) ^ index) > 0x3fffe) return nullptr;
        auto* const packed = *reinterpret_cast<std::byte***>(storage + 0x50);
        std::byte* const page = packed[(index & 0x3ffff) >> 7];
        return page ? page + (index & 0x7f) * stride : nullptr;
    } __except (memoryException(GetExceptionCode())) { return nullptr; }
}
bool moveTransferGuarded(void* move, void* payload)
{
    __try { g_a.moveTransfer(move, payload); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool actionTransferGuarded(void* payload, void* action)
{
    __try { g_a.actionTransfer(payload, action); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}

bool calibrate()
{
    constexpr std::size_t kScratch = 0x800;
    alignas(16) static std::uint8_t move[0x200], action[0x400], payload[kScratch], base[kScratch];
    std::memset(move, 0, sizeof(move)); std::memset(payload, 0, sizeof(payload));
    if (!moveTransferGuarded(move, payload)) return false;
    std::memcpy(base, payload, kScratch);
    std::memset(move, 0, sizeof(move)); std::memset(move, 0xff, 4); std::memset(payload, 0, sizeof(payload));
    if (!moveTransferGuarded(move, payload)) return false;
    std::size_t field = kScratch;
    for (std::size_t i = 0; i + 8 <= kScratch; i += 8)
        if (std::memcmp(payload + i, base + i, 8) != 0) { field = i; break; }
    if (field == kScratch) return false;
    g_a.flagsField = static_cast<std::uint32_t>(field);
    const auto record = [&](std::uint8_t kind, std::uint8_t offset, std::uint8_t bit) {
        for (std::size_t j = 0; j < 128 && field + j / 8 < kScratch; ++j) {
            const auto byte = field + j / 8;
            if (((payload[byte] ^ base[byte]) >> (j % 8)) & 1) g_flagSource[j] = Source{kind, offset, bit};
        }
    };
    static const std::pair<std::uint8_t, std::uint8_t> kMoveWords[] = {{0x00, 32}, {0x10, 32}, {0x60, 16}, {0x62, 1}, {0x63, 1}};
    for (const auto& [offset, bits] : kMoveWords)
        for (std::uint8_t bit = 0; bit < bits; ++bit) {
            std::memset(move, 0, sizeof(move)); std::memset(payload, 0, sizeof(payload));
            move[offset + bit / 8] = static_cast<std::uint8_t>(1u << (bit % 8));
            if (!moveTransferGuarded(move, payload)) return false;
            record(0, offset, bit);
        }
    std::memset(action, 0, sizeof(action)); std::memset(payload, 0, sizeof(payload));
    if (!actionTransferGuarded(payload, action)) return false;
    std::memcpy(base, payload, kScratch);
    for (std::uint8_t bit = 0; bit < 64; ++bit) {
        std::memset(action, 0, sizeof(action)); std::memset(payload, 0, sizeof(payload));
        action[bit / 8] = static_cast<std::uint8_t>(1u << (bit % 8));
        if (!actionTransferGuarded(payload, action)) return false;
        record(1, 0, bit);
    }
    return true;
}

bool readAuthLayout(const char*& why)
{
    auto* const send = net::site(Site::GamePlayerSendAuth);
    auto* const posRot = net::site(Site::GamePlayerPosRotSite);
    auto* const head = net::site(Site::GamePlayerHeadYawSite);
    auto* const copy = net::site(Site::GamePlayerRotationCopy);
    auto* const collisionSite = net::site(Site::GamePlayerCollisionSite);
    auto* const equipment = net::site(Site::GamePlayerEquipmentSite);
    auto* const ids = net::site(Site::GamePlayerIdsSite);
    if (!send || !posRot || !head || !copy || !collisionSite || !equipment || !ids) { why = "a signature"; return false; }
    g_a.setUniqueId = reinterpret_cast<decltype(g_a.setUniqueId)>(rel32(ids + 0xf));
    g_a.setRuntimeId = reinterpret_cast<decltype(g_a.setRuntimeId)>(rel32(ids + 0x22));
    g_a.equipmentPayload = reinterpret_cast<EquipmentPayloadFn>(rel32(equipment + 0x22));
    g_a.equipmentPacket = reinterpret_cast<EquipmentPacketFn>(rel32(equipment + 0x33));
    g_a.send = reinterpret_cast<SendAuthFn>(send);
    g_a.posRot = reinterpret_cast<PosRotFn>(rel32(posRot + 0x27));
    g_a.headYaw = reinterpret_cast<HeadYawFn>(rel32(head + 9));
    g_a.rotationCopy = reinterpret_cast<RotationCopyFn>(copy);
    auto* const collision = rel32(collisionSite + 0x10);
    if (!containsImmediate(collision, 0x40, kVerticalCollisionId)) { why = "the collision flag setter"; return false; }
    g_a.collision = reinterpret_cast<CollisionFn>(collision);
    const std::size_t sendSize = memory::functionSize(send);
    static const std::uint16_t kMove[] = {0x48, 0x6B, 0xC2, W, 0x48, 0x01, 0xC1, 0x48, 0x8D, 0x55, W, 0xE8};
    static const std::uint16_t kActionStride[] = {0x4D, 0x69, 0xFC};
    static const std::uint16_t kAction[] = {0x4C, 0x89, 0xE1, 0x4C, 0x89, 0xEA, 0xE8};
    auto* const moveAt = findWild(send, sendSize, kMove, std::size(kMove));
    auto* const strideAt = findWild(send, sendSize, kActionStride, std::size(kActionStride));
    auto* const actionAt = findWild(send, sendSize, kAction, std::size(kAction));
    if (!moveAt || !strideAt || !actionAt) { why = "the input components in the sender"; return false; }
    {
        std::uint16_t idPattern[5] = {0xBA, 0, 0, 0, 0};
        for (int i = 0; i < 4; ++i) idPattern[1 + i] = static_cast<std::uint8_t>(kInteractionModelId >> (8 * i));
        static const std::uint16_t kShift3[] = {0xC1, 0xE0, 0x03};
        auto* const idAt = findWild(send, sendSize, idPattern, std::size(idPattern));
        if (!idAt || !findWild(idAt, 0x80, kShift3, std::size(kShift3))) { why = "the interaction model component"; return false; }
        g_a.interactionStride = 8;
    }
    g_a.moveStride = static_cast<std::uint8_t>(moveAt[3]);
    g_a.moveTransfer = reinterpret_cast<MoveTransferFn>(rel32(moveAt + std::size(kMove)));
    std::memcpy(&g_a.actionStride, strideAt + 3, 4);
    g_a.actionTransfer = reinterpret_cast<ActionTransferFn>(rel32(actionAt + std::size(kAction)));
    static const std::uint16_t kFloats[] = {0xF3, 0x0F, 0x10, 0x41, 0x24, 0xF3, 0x0F, 0x11, 0x46, W, 0xF3, 0x0F, 0x10, 0x41, 0x28, 0xF3, 0x0F, 0x11, 0x46, W,
                                            0xF3, 0x0F, 0x10, 0x41, 0x04, 0xF3, 0x0F, 0x11, 0x46, W, 0xF3, 0x0F, 0x10, 0x41, 0x08, 0xF3, 0x0F, 0x11, 0x46, W,
                                            0xF3, 0x0F, 0x10, 0x41, 0x34, 0xF3, 0x0F, 0x11, 0x46, W, 0xF3, 0x0F, 0x10, 0x41, 0x38, 0xF3, 0x0F, 0x11, 0x46, W,
                                            0x8B, 0x51, 0x5C, 0x89, 0x56, W, 0x48, 0x8B, 0x51, 0x54};
    auto* const transfer = reinterpret_cast<std::byte*>(g_a.moveTransfer);
    if (!findWild(transfer, memory::functionSize(transfer), kFloats, std::size(kFloats))) { why = "the input floats"; return false; }
    void* const realPlayerObject = realPlayer();
    void** vtable = nullptr;
    std::byte* init = nullptr;
    std::byte* delta = nullptr;
    if (!realPlayerObject || !memory::copyGuarded(realPlayerObject, &vtable, 8) || !memory::copyGuarded(vtable + kInitSlot, &init, 8)
        || !memory::copyGuarded(vtable + kDeltaSlot, &delta, 8)) { why = "the player vtable"; return false; }
    std::uint16_t assurePattern[6] = {0xBA, 0, 0, 0, 0, 0xE8};
    for (int i = 0; i < 4; ++i) assurePattern[1 + i] = static_cast<std::uint8_t>(kPlayerActionId >> (8 * i));
    auto* const assureAt = findWild(init, memory::functionSize(init), assurePattern, std::size(assurePattern));
    if (!assureAt) { why = "the component lookup"; return false; }
    g_a.assure = reinterpret_cast<AssureFn>(rel32(assureAt + std::size(assurePattern)));
    static const std::uint16_t kDelta[] = {0x48, 0x8B, 0x81, W, W, W, W, 0x8B, 0x4A, 0x08, 0x89, 0x48, W, 0x48, 0x8B, 0x0A, 0x48, 0x89, 0x48, W, 0xC3};
    if (!findWild(delta, 0x20, kDelta, std::size(kDelta))) { why = "the delta setter"; return false; }
    static const std::uint16_t kRotation[] = {0x90, 0x48, 0x8B, 0x87};
    auto* const rotationAt = findWild(posRot + 0x29, 0x10, kRotation, std::size(kRotation));
    if (!rotationAt) { why = "the rotation component"; return false; }
    std::memcpy(&g_a.rotationField, rotationAt + 4, 4);
    if (!(g_a.moveStride >= 0x40 && g_a.actionStride >= 0x170 && g_a.actionStride < 0x400 && g_a.rotationField)) { why = "the component sizes"; return false; }
    if (!calibrate()) { why = "calibrating the input flags"; return false; }
    return true;
}

bool prepareGuarded(void* player)
{
    __try {
        (*static_cast<InitFn**>(player))[kInitSlot](player);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
struct AuthState {
    float feet[3], rotation[2], delta[3], headYaw;
    bool collision;
    float move[2], interact[2], camera[3];
    std::uint64_t flags[2];
    void* real;
};
int buildGuarded(std::byte* player, const AuthState* s)
{
    __try {
        g_a.posRot(player, s->feet, s->rotation);
        (*reinterpret_cast<DeltaFn**>(player))[kDeltaSlot](player, s->delta);
        g_a.headYaw(player, s->headYaw);
        g_a.collision(player + kEntityContext, s->collision);
        std::byte* const move = componentGuarded(player, kMoveInputId, g_a.moveStride);
        std::byte* const action = componentGuarded(player, kPlayerActionId, g_a.actionStride);
        if (!move || !action) return 2;
        g_a.rotationCopy(nullptr, *reinterpret_cast<void**>(player + g_a.rotationField), action);
        if (!s->real) return 3;
        if (std::byte* const mine = componentGuarded(player, kInteractionModelId, g_a.interactionStride)) {
            std::byte* const theirs = componentGuarded(static_cast<std::byte*>(s->real), kInteractionModelId, g_a.interactionStride);
            if (!theirs) return 5;
            std::memcpy(mine, theirs, g_a.interactionStride);
        }
        for (std::size_t j = 0; j < g_flagSource.size(); ++j) {
            const auto& src = g_flagSource[j];
            if (src.kind > 1) continue;
            std::uint8_t* const at = src.kind == 0 ? reinterpret_cast<std::uint8_t*>(move) + src.offset + src.bit / 8
                                                   : reinterpret_cast<std::uint8_t*>(action) + src.bit / 8;
            const auto mask = static_cast<std::uint8_t>(1u << (src.bit % 8));
            if ((s->flags[j / 64] >> (j % 64)) & 1) *at |= mask;
            else *at &= static_cast<std::uint8_t>(~mask);
        }
        std::memcpy(move + g_a.moveVector, s->move, 8);
        std::memcpy(move + g_a.interactRotation, s->interact, 8);
        std::memcpy(move + g_a.cameraOrientation, s->camera, 12);
        g_a.send(player);
        return 1;
    } __except (memoryException(GetExceptionCode())) { return 0; }
}
}

CurrentScope::CurrentScope(const Handle* player) : previous_(t_current) { t_current = player; }
CurrentScope::~CurrentScope() { t_current = previous_; }

bool authInputAvailable()
{
    if (!g_authTried && available()) {
        g_authTried = true;
        const char* why = "";
        if (readAuthLayout(why)) {
            g_authReady.store(true, std::memory_order_release);
        } else {
            log().warn(L"Bot: the game's PlayerAuthInput for bots: cannot read {}", std::wstring(why, why + std::strlen(why)));
            notice::failOnce("BotGameAuthInput", L"Bot: the game's movement input for bots is unavailable - bots cannot move",
                "Bot: the game's movement input for bots is unavailable");
        }
    }
    return g_authReady.load(std::memory_order_acquire);
}

std::string authInputBody(const protocol::AuthInput& input)
{
    const Handle* const current = t_current;
    if (!current || !current->get() || !authInputAvailable()) return {};
    void* const player = current->get();
    {
        std::lock_guard lock(g_preparedMutex);
        if (std::find(g_prepared.begin(), g_prepared.end(), player) == g_prepared.end()) {
            if (!prepareGuarded(player)) return {};
            g_prepared.push_back(player);
        }
    }
    AuthState s{};
    s.feet[0] = input.position.x; s.feet[1] = input.position.y - kEyeHeight; s.feet[2] = input.position.z;
    s.rotation[0] = input.pitch; s.rotation[1] = input.yaw;
    s.delta[0] = input.delta.x; s.delta[1] = input.delta.y; s.delta[2] = input.delta.z;
    s.headYaw = input.yaw;
    s.collision = input.verticalCollision;
    s.move[0] = input.moveX; s.move[1] = input.moveZ;
    s.interact[0] = input.pitch; s.interact[1] = input.yaw;
    constexpr float kRadians = 3.14159265358979f / 180.0f;
    const float pitch = input.pitch * kRadians, yaw = input.yaw * kRadians;
    s.camera[0] = -std::sin(yaw) * std::cos(pitch); s.camera[1] = -std::sin(pitch); s.camera[2] = std::cos(yaw) * std::cos(pitch);
    const auto set = [&](std::int32_t j) { if (j >= 0 && j < 128) s.flags[j / 64] |= std::uint64_t{1} << (j % 64); };
    s.real = realPlayer();
    if (input.handledTeleport) set(37);
    for (const auto flag : input.extraFlags) set(flag);
    for (std::size_t j = 0; j < 128; ++j) {
        if (((s.flags[j / 64] >> (j % 64)) & 1) && g_flagSource[j].kind > 1) {
            notice::failOnce("GamePlayer.authFlag", L"Bot: an input flag has no component source; input was not sent", "Bot input was not sent: an input flag is unavailable");
            return {};
        }
    }
    net::armCapture(0x90);
    int result = 0;
    {
        OverrideScope scope(player);
        result = buildGuarded(static_cast<std::byte*>(player), &s);
    }
    auto body = net::takeCapture();
    if (result != 1 || !body) {
        static int logged = 0;
        if (result != 1) notice::failOnce("GamePlayer.input", L"Bot: game input construction failed; input not sent", "Bot input construction failed; input was not sent");
        if (result != 1 && logged++ < 8) log().warn(L"Bot: the game did not build a PlayerAuthInput for a bot (result {}, captured {})", result, body.has_value());
        return {};
    }
    return std::move(*body);
}

namespace {
const void* stackGuarded(std::byte* player, int slot)
{
    __try {
        auto* const supplies = *reinterpret_cast<std::byte**>(player + g_l.supplies);
        void* const container = *reinterpret_cast<void**>(supplies + g_l.suppliesContainer);
        const auto getItem = *reinterpret_cast<const GetItemFn*>(*static_cast<std::byte**>(container) + g_l.getItemSlot);
        return getItem(container, slot);
    } __except (memoryException(GetExceptionCode())) { return nullptr; }
}
int equipmentGuarded(void* packet, void* payload, std::uint64_t runtimeId, const void* stack, std::uint8_t slot)
{
    __try {
        g_a.equipmentPayload(payload, runtimeId, stack, slot, slot, 0);
        g_a.equipmentPacket(packet, payload);
        return 1;
    } __except (memoryException(GetExceptionCode())) { return 0; }
}
bool destroyPacketGuarded(void* packet)
{
    __try {
        (*static_cast<PacketDtorFn**>(packet))[0](packet, 0);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
}

std::string mobEquipmentBody(std::uint64_t runtimeId, std::uint8_t slot)
{
    const Handle* const current = t_current;
    if (!current || !current->get() || slot >= 9 || !authInputAvailable()) return {};
    const void* const stack = stackGuarded(static_cast<std::byte*>(current->get()), slot);
    if (!stack) return {};
    alignas(16) std::byte payload[0x200]{};
    alignas(16) std::byte packet[0x200]{};
    if (!equipmentGuarded(packet, payload, runtimeId, stack, slot)) return {};
    auto body = gamepacket::writeObject(0x1f, packet);
    if (!destroyPacketGuarded(packet)) log().warn(L"Bot: destroying a MobEquipment packet faulted (its item is leaked)");
    return body ? std::move(*body) : std::string();
}

namespace {
constexpr std::size_t kSwingSlot = 109;
using SwingFn = bool(__fastcall*)(void* player, std::uint8_t source, std::uint8_t data);
int swingGuarded(void* player, std::uint8_t source)
{
    __try { return (*static_cast<SwingFn**>(player))[kSwingSlot](player, source, 0) ? 1 : 2; }
    __except (memoryException(GetExceptionCode())) { return 0; }
}

bool swingShapeOk(void* player)
{
    void** vtable = nullptr;
    std::byte* fn = nullptr;
    if (!memory::copyGuarded(player, &vtable, 8) || !memory::copyGuarded(vtable + kSwingSlot, &fn, 8) || !memory::inGameModule(fn)) return false;
    static const std::uint16_t kPacketHead[] = {0x48, 0xB8, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00};
    const std::size_t size = memory::functionSize(fn);
    return size > 0 && size < 0x400 && findWild(fn, size, kPacketHead, std::size(kPacketHead));
}
}

std::string swingBody(std::uint8_t source)
{
    const Handle* const current = t_current;
    if (!current || !current->get() || !authInputAvailable()) return {};
    static const bool shapeOk = swingShapeOk(current->get());
    if (!shapeOk) {
        static bool told = false;
        if (!std::exchange(told, true)) (notice::failOnce("GamePlayer.nbD925", L"Bot: the game's swing has an unexpected shape - bots do not swing", "Bot: the game's swing has an unexpected shape - bots do not swing"), log().warn(L"Bot: the game's swing has an unexpected shape - bots do not swing"));
        return {};
    }
    net::armCapture(0x2c);
    int result = 0;
    {
        OverrideScope scope(current->get());
        result = swingGuarded(current->get(), source);
    }
    auto body = net::takeCapture();
    return result == 1 && body ? std::move(*body) : std::string();
}

namespace {
bool idsGuarded(void* player, std::uint64_t runtimeId, std::int64_t uniqueId)
{
    __try {
        g_a.setUniqueId(player, uniqueId);
        g_a.setRuntimeId(player, runtimeId);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
}

bool setIds(const Handle& handle, std::uint64_t runtimeId, std::int64_t uniqueId)
{
    if (!handle.get() || !authInputAvailable()) return false;
    std::lock_guard lock(g_idsMutex);
    auto it = std::find_if(g_idsSet.begin(), g_idsSet.end(), [&](const auto& e) { return e.first == handle.get(); });
    if (it != g_idsSet.end() && it->second == runtimeId) return true;
    if (!idsGuarded(handle.get(), runtimeId, uniqueId)) { notice::failOnce("GamePlayer.ids", L"Bot: setting game player ids failed; player is not used", "Bot game player could not receive its ids"); return false; }
    if (it != g_idsSet.end()) it->second = runtimeId;
    else g_idsSet.emplace_back(handle.get(), runtimeId);
    return true;
}

namespace {
using BuildFn = bool(__fastcall*)(void* gameMode, const std::int32_t* pos, std::uint8_t face, std::uint8_t extra, bool simTick);
using UseFn = void*(__fastcall*)(void* gameMode, void* result, void* stack, int trigger);
using ReleaseFn = void(__fastcall*)(void* gameMode);
using SelectFn = void(__fastcall*)(void* inventory, int slot, std::uint8_t container);
using ManagerCtorFn = void*(__fastcall*)(void* self, void* player, std::uint8_t clientSide, std::uint8_t flag);
using SendTransactionFn = void(__fastcall*)(void* player, void** transaction);
using HitFn = void*(__fastcall*)(void* level);
using ChunkRadiusFn = void(__fastcall*)(void* player, std::int32_t radius);
using OpenInventoryFn = void(__fastcall*)(void* client, std::int32_t unused);
using RespawnReadyFn = void(__fastcall*)(void* model);
using SubChunkCheckFn = bool(__fastcall*)(void* manager, const std::int32_t* dimension, const std::int32_t* position);
using SubChunkRegisteredFn = bool(__fastcall*)(void* manager, const std::int32_t* dimension, const std::int32_t* position, void* requester);
using SubChunkAddFn = void(__fastcall*)(void* manager, const std::int32_t* dimension, const std::int32_t* position, void* requester);
using SubChunkSendFn = void(__fastcall*)(void* manager, void* sender, const std::int32_t* center, const std::int32_t* dimension);
using SubChunkRemoveFn = void(__fastcall*)(void* manager, void* requester);
using DimensionRequestFn = void(__fastcall*)(void* level, void* player, void* request);
using DimensionDoneFn = void(__fastcall*)(void* transfer, void* player, void* request, void* extra);
using SystemTickFn = void(__fastcall*)(void* system, void* registry, const std::uint32_t* entity);
using GuardDtorFn = void(__fastcall*)(void* guard, std::uint32_t flags);
using PacketSendFn = void(__fastcall*)(void* player, void* packet);
using HandlerNetFn = void(__fastcall*)(void* handler, void* networkId);
using ClientPlayerFn = void(__fastcall*)(void* client, void* player);
using ClientEventFn = void(__fastcall*)(void* client, std::int32_t event);
using GateFn = bool(__fastcall*)(void* client);
using GetTimeFn = std::int64_t*(__fastcall*)(void* client, std::int64_t* out);
using SetTimeFn = void(__fastcall*)(void* client, std::int64_t value);

struct ActionLayout {
    BuildFn build = nullptr;
    UseFn use = nullptr;
    ReleaseFn release = nullptr;
    SelectFn select = nullptr;
    ChunkRadiusFn chunkRadius = nullptr;
    OpenInventoryFn openInventory = nullptr;
    RespawnReadyFn respawnReady = nullptr;
    std::uint32_t respawnSender = 0, respawnPlayer = 0;
    std::uint32_t playerSender = 0;
    std::uint32_t playerReadySlot = 0, localSpawnedSlot = 0, screenEventSlot = 0;
    std::byte* tick = nullptr;
    std::uint32_t requesterField = 0;
    SubChunkCheckFn subChunkPending = nullptr;
    SubChunkRegisteredFn subChunkRegistered = nullptr;
    SubChunkAddFn subChunkAdd = nullptr;
    SubChunkSendFn subChunkSend = nullptr;
    SubChunkRemoveFn subChunkRemove = nullptr;
    std::uint32_t dimensionRequestSlot = 0, dimensionManagerField = 0, dimensionDoneSlot = 0;
    std::uint8_t transferField = 0;
    std::uint32_t loadingSystemSize = 0;
    void* loadingSystemVtable = nullptr;
    GuardDtorFn loadingEndGuard = nullptr;
    std::uint32_t removeSystemSize = 0;
    void* removeSystemVtable = nullptr;
    std::uint32_t initializedGateSlot = 0;
    std::uint32_t gateSlot = 0, getTimeSlot = 0, setTimeSlot = 0;
    std::uint32_t gameMode = 0;
    std::uint32_t dimension = 0;
    std::uint32_t managerSize = 0, managerField = 0;
    ManagerCtorFn managerCtor = nullptr;
    void* managerVtable = nullptr;
    std::uint8_t managerClientSide = 0, managerFlagField = 0;
    std::uint8_t managerByte = 0, managerZeroA = 0, managerZeroB = 0, managerMinusOne = 0;
    std::uint32_t hitSlot = 0, liquidSlot = 0;
    std::uint8_t hitType = 0;
    std::uint32_t sendSlot = 0;
};
ActionLayout g_x;
std::atomic<bool> g_actionsReady{false};
bool g_actionsTried = false;

constexpr std::uint32_t kNoHit = 3;
alignas(16) std::byte g_noHit[0x100]{};
thread_local bool t_noHit = false;
std::atomic<HitFn> g_hit{nullptr};
std::atomic<HitFn> g_liquidHit{nullptr};
void** g_hitVtable = nullptr;
void* __fastcall detourHit(void* level) { return t_noHit ? static_cast<void*>(g_noHit) : g_hit.load(std::memory_order_acquire)(level); }
void* __fastcall detourLiquidHit(void* level) { return t_noHit ? static_cast<void*>(g_noHit) : g_liquidHit.load(std::memory_order_acquire)(level); }
struct NoHitScope {
    bool previous;
    NoHitScope() : previous(t_noHit) { t_noHit = true; }
    ~NoHitScope() { t_noHit = previous; }
};

bool patchHitResult()
{
    if (g_hitVtable) return true;
    auto* const real = static_cast<std::byte*>(realPlayer());
    void* level = nullptr;
    void** vtable = nullptr;
    if (!real || !memory::copyGuarded(real + g_l.playerLevel, &level, 8) || !level || !memory::copyGuarded(level, &vtable, 8) || !vtable) return false;
    if (!patchSlot(vtable + g_x.hitSlot / 8, reinterpret_cast<void*>(&detourHit), g_hit)) return false;
    if (!patchSlot(vtable + g_x.liquidSlot / 8, reinterpret_cast<void*>(&detourLiquidHit), g_liquidHit)) {
        unpatchSlot(vtable + g_x.hitSlot / 8, reinterpret_cast<void*>(g_hit.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourHit));
        return false;
    }
    g_hitVtable = vtable;
    return true;
}

bool readActionLayout(const char*& why)
{
    auto& scanner = Scanner::instance();
    auto* const manager = net::site(Site::GamePlayerStackNetManager);
    auto* const hit = net::site(Site::GamePlayerHitResultSite);
    auto* const release = net::site(Site::GamePlayerReleaseUse);
    auto* const placeCheck = static_cast<std::byte*>(scanner.address(Target::BuildBlockPlaceCheckSite));
    auto* const radius = net::site(Site::GamePlayerChunkRadiusSite);
    auto* const open = net::site(Site::GamePlayerOpenInventory);
    auto* const respawn = net::site(Site::GamePlayerRespawnReady);
    auto* const spawnSite = net::site(Site::GamePlayerSpawnSite);
    auto* const respawnHandler = net::site(Site::GamePlayerRespawnHandler);
    auto* const initialized = net::site(Site::GamePlayerInitializedSite);
    auto* const ask = net::site(Site::GamePlayerSubChunkAsk);
    auto* const sendSub = net::site(Site::GamePlayerSubChunkSend);
    auto* const dimRequest = net::site(Site::GamePlayerDimensionRequestSite);
    auto* const dimDone = net::site(Site::GamePlayerDimensionDoneSite);
    if (!initialized || !ask || !sendSub || !dimRequest || !dimDone) { why = "a signature"; return false; }
    auto* const loadingSystem = net::site(Site::GamePlayerLoadingSystemSite);
    auto* const loadingGuard = net::site(Site::GamePlayerLoadingEndGuard);
    auto* const removeSystem = net::site(Site::GamePlayerRemoveSystemSite);
    if (!removeSystem || !readAt(removeSystem + 1, g_x.removeSystemSize) || g_x.removeSystemSize < 0x20 || g_x.removeSystemSize > 0x400) {
        why = "the remove components system"; return false;
    }
    g_x.removeSystemVtable = rel32(removeSystem + 0x28);
    if (!memory::inGameModule(g_x.removeSystemVtable)) { why = "the remove components system"; return false; }
    if (!loadingSystem || !loadingGuard || !readAt(loadingSystem + 1, g_x.loadingSystemSize) || g_x.loadingSystemSize < 0x40 || g_x.loadingSystemSize > 0x400) {
        why = "the loading screen system"; return false;
    }
    g_x.loadingSystemVtable = rel32(loadingSystem + 0x3c);
    g_x.loadingEndGuard = reinterpret_cast<GuardDtorFn>(loadingGuard);
    if (!memory::inGameModule(g_x.loadingSystemVtable)) { why = "the loading screen system"; return false; }
    if (!readAt(dimRequest + 0x11, g_x.dimensionRequestSlot) || !readAt(dimDone + 0x13, g_x.transferField) || !readAt(dimDone + 0x1a, g_x.dimensionDoneSlot)
        || g_x.dimensionRequestSlot % 8 || g_x.dimensionDoneSlot % 8 || g_x.dimensionRequestSlot >= 0x2000 || g_x.dimensionDoneSlot >= 0x1000) {
        why = "the dimension change"; return false;
    }
    {
        static const std::uint16_t kPending[] = {0x48, 0x8B, 0x0F, 0x48, 0x89, 0xDA, 0x49, 0x89, 0xF0, 0xE8, W, W, W, W, 0x89, 0xC5};
        static const std::uint16_t kRegistered[] = {0x48, 0x8B, 0x0F, 0x48, 0x89, 0xDA, 0x49, 0x89, 0xF0, 0x49, 0x89, 0xF9, 0xE8};
        static const std::uint16_t kAdd[] = {0x48, 0x8B, 0x0F, 0x48, 0x8D, 0x54, 0x24, W, 0x49, 0x89, 0xF0, 0x49, 0x89, 0xF9, 0xE8};
        static const std::uint16_t kRemove[] = {0x48, 0x8B, W, 0x48, 0x89, W, 0x48, 0x85, W, 0x74, W, 0x48, 0x8B, W, 0x48, 0x89, W, 0xE8};
        const std::size_t askSize = memory::functionSize(ask);
        auto* const pendingAt = findWild(ask, askSize, kPending, std::size(kPending));
        auto* const registeredAt = findWild(ask, askSize, kRegistered, std::size(kRegistered));
        auto* const addAt = findWild(ask, askSize, kAdd, std::size(kAdd));
        auto* const ctor = reinterpret_cast<std::byte*>(g_l.ctor);
        auto* const removeAt = findWild(ctor, memory::functionSize(ctor), kRemove, std::size(kRemove));
        if (!pendingAt || !registeredAt || !addAt || !removeAt || !readAt(ask + 0xd, g_x.requesterField) || g_x.requesterField >= g_l.playerSize) {
            why = "the sub-chunk request"; return false;
        }
        g_x.subChunkPending = reinterpret_cast<SubChunkCheckFn>(rel32(pendingAt + 10));
        g_x.subChunkRegistered = reinterpret_cast<SubChunkRegisteredFn>(rel32(registeredAt + std::size(kRegistered)));
        g_x.subChunkAdd = reinterpret_cast<SubChunkAddFn>(rel32(addAt + std::size(kAdd)));
        g_x.subChunkRemove = reinterpret_cast<SubChunkRemoveFn>(rel32(removeAt + std::size(kRemove)));
        g_x.subChunkSend = reinterpret_cast<SubChunkSendFn>(rel32(sendSub + 0x16));
    }
    g_x.tick = functionStart(initialized);
    if (!g_x.tick || !readAt(initialized + 0x1a, g_x.initializedGateSlot) || g_x.initializedGateSlot % 8 || g_x.initializedGateSlot >= 0x2000) {
        why = "the local player's tick"; return false;
    }
    if (!manager || !hit || !release || !placeCheck || !radius || !open || !respawn || !spawnSite || !respawnHandler || !scanner.found(Target::BuildBlock) || !scanner.found(Target::UseItemTransaction)
        || !scanner.found(Target::SetSelectedSlot)) { why = "a signature"; return false; }
    g_x.build = reinterpret_cast<BuildFn>(scanner.address(Target::BuildBlock));
    g_x.use = reinterpret_cast<UseFn>(scanner.address(Target::UseItemTransaction));
    g_x.select = reinterpret_cast<SelectFn>(scanner.address(Target::SetSelectedSlot));
    g_x.release = reinterpret_cast<ReleaseFn>(release);
    g_x.chunkRadius = reinterpret_cast<ChunkRadiusFn>(rel32(radius + 0x36));
    if (!readAt(spawnSite + 0x20, g_x.playerReadySlot) || !readAt(spawnSite + 0x4e, g_x.localSpawnedSlot) || !readAt(respawnHandler + 0x5f, g_x.screenEventSlot)
        || g_x.playerReadySlot % 8 || g_x.localSpawnedSlot % 8 || g_x.screenEventSlot % 8 || g_x.playerReadySlot >= 0x2000
        || g_x.localSpawnedSlot >= 0x2000 || g_x.screenEventSlot >= 0x2000) { why = "the spawn handlers"; return false; }
    {
        g_x.respawnReady = reinterpret_cast<RespawnReadyFn>(respawn);
        static const std::uint16_t kSender[] = {0x48, 0x8B, 0x8E, W, W, W, W, 0x48, 0x8B, 0x01, 0x48, 0x8B, 0x40, 0x20};
        auto* const senderAt = findWild(respawn, 0x90, kSender, std::size(kSender));
        static const std::uint16_t kPlayerSender[] = {0x48, 0x8B, 0x8E, W, W, W, W, 0x48, 0x8B, 0x01, 0x48, 0x8B, 0x40, 0x10};
        auto* const chunkFn = reinterpret_cast<std::byte*>(g_x.chunkRadius);
        auto* const playerSenderAt = findWild(chunkFn, memory::functionSize(chunkFn), kPlayerSender, std::size(kPlayerSender));
        if (!senderAt || !playerSenderAt || !readAt(respawn + 0xb, g_x.respawnPlayer) || !readAt(senderAt + 3, g_x.respawnSender)
            || !readAt(playerSenderAt + 3, g_x.playerSender) || g_x.respawnPlayer >= 0x1000 || g_x.respawnSender >= 0x1000
            || g_x.playerSender >= g_l.playerSize) { why = "the death screen's respawn"; return false; }
    }
    {
        g_x.openInventory = reinterpret_cast<OpenInventoryFn>(open);
        const std::size_t size = memory::functionSize(open);
        static const std::uint16_t kGetTime[] = {0x48, 0x8B, 0x06, 0x48, 0x8B, 0x80, W, W, W, W, 0x48, 0x8D, 0x54, 0x24, W, 0x48, 0x89, 0xF1, 0xFF, 0x15};
        static const std::uint16_t kGate[] = {0x48, 0x8B, 0x06, 0x48, 0x8B, 0x80, W, W, W, W, 0x48, 0x89, 0xF1, 0xFF, 0x15, W, W, W, W, 0x84, 0xC0, 0x0F, 0x84};
        static const std::uint16_t kSetTime[] = {0x48, 0x8B, 0x06, 0x48, 0x8B, 0x80, W, W, W, W, 0x48, 0x89, 0xF1, 0xFF, 0x15, W, W, W, W, 0x90, 0x48, 0x81, 0xC4};
        auto* const getAt = findWild(open, size, kGetTime, std::size(kGetTime));
        auto* const gateAt = findWild(open, size, kGate, std::size(kGate));
        auto* const setAt = findWild(open, size, kSetTime, std::size(kSetTime));
        if (!getAt || !gateAt || !setAt || !readAt(getAt + 6, g_x.getTimeSlot) || !readAt(gateAt + 6, g_x.gateSlot) || !readAt(setAt + 6, g_x.setTimeSlot)
            || g_x.getTimeSlot % 8 || g_x.gateSlot % 8 || g_x.setTimeSlot % 8) { why = "the open inventory function"; return false; }
    }
    g_x.gameMode = static_cast<std::uint32_t>(GameData::instance().playerGameModeOffset());
    if (!g_x.gameMode) { why = "the player's game mode field"; return false; }
    if (!readAt(placeCheck + 38, g_x.dimension)) { why = "the dimension field"; return false; }
    std::uint8_t call = 0;
    if (!readAt(manager + 1, g_x.managerSize) || !readAt(manager + 0x21, g_x.managerClientSide) || !readAt(manager + 0x25, call) || call != 0xE8
        || !readAt(manager + 0x3e, g_x.managerByte) || !readAt(manager + 0x46, g_x.managerZeroA) || !readAt(manager + 0x4a, g_x.managerZeroB)
        || !readAt(manager + 0x4d, g_x.managerMinusOne) || !readAt(manager + 0x5f, g_x.managerField)) { why = "the item stack net manager"; return false; }
    g_x.managerCtor = reinterpret_cast<ManagerCtorFn>(rel32(manager + 0x26));
    g_x.managerVtable = rel32(manager + 0x2e);
    static const std::uint16_t kFlags[] = {0x44, 0x88, 0x49, W, 0x44, 0x88, 0x41, W};
    auto* const flagsAt = findWild(reinterpret_cast<std::byte*>(g_x.managerCtor), 0x40, kFlags, std::size(kFlags));
    if (!flagsAt) { why = "the item stack net manager's flag"; return false; }
    g_x.managerFlagField = static_cast<std::uint8_t>(flagsAt[3]);
    if (!readAt(hit + 0x11, g_x.hitSlot) || !readAt(hit + 0x1f, g_x.hitType) || !readAt(hit + 0x57, g_x.liquidSlot)) { why = "the hit result"; return false; }
    static const std::uint16_t kSend[] = {0x48, 0x8B, 0x01, 0x48, 0x8B, 0x80, W, W, W, W, 0x48, 0x8D, 0x55, W, 0xFF, 0x15};
    auto* const sendAt = findWild(release, memory::functionSize(release), kSend, std::size(kSend));
    if (!sendAt || !readAt(sendAt + 6, g_x.sendSlot)) { why = "the transaction sender"; return false; }
    const bool sane = g_x.managerSize >= 0x60 && g_x.managerSize < 0x400 && g_x.managerField && g_x.managerField < g_l.playerSize
        && g_x.dimension && g_x.dimension < g_l.playerSize && g_x.hitSlot % 8 == 0 && g_x.liquidSlot % 8 == 0 && g_x.sendSlot % 8 == 0
        && g_x.hitType + 4u <= sizeof(g_noHit) && g_x.managerMinusOne + 4u <= g_x.managerSize && memory::inGameModule(g_x.managerVtable);
    if (!sane) { why = "the field positions"; return false; }
    std::memcpy(g_noHit + g_x.hitType, &kNoHit, 4);
    if (!patchHitResult()) { why = "the level's hit result"; return false; }
    return true;
}

bool actionsAvailable()
{
    if (!g_actionsTried && available() && authInputAvailable()) {
        g_actionsTried = true;
        const char* why = "";
        if (readActionLayout(why)) {
            g_actionsReady.store(true, std::memory_order_release);
        } else {
            log().warn(L"Bot: the game's actions for bots: cannot read {}", std::wstring(why, why + std::strlen(why)));
            notice::failOnce("BotGameActions", L"Bot: the game's item use for bots is unavailable - bots cannot build, use or select items",
                "Bot: the game's item use for bots is unavailable");
        }
    }
    return g_actionsReady.load(std::memory_order_acquire);
}

struct WeakRef { void* object; void* control; };
bool assignWeakGuarded(WeakRef* to, const WeakRef* from)
{
    __try {
        if (to->control == from->control) { to->object = from->object; return true; }
        if (from->control) _InterlockedIncrement(reinterpret_cast<volatile long*>(static_cast<std::byte*>(from->control) + 0xc));
        void* const old = to->control;
        *to = *from;
        if (old && _InterlockedDecrement(reinterpret_cast<volatile long*>(static_cast<std::byte*>(old) + 0xc)) == 0)
            (*static_cast<void(__fastcall***)(void*)>(old))[1](old);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
bool makeManagerGuarded(std::byte* player, std::byte* real)
{
    __try {
        if (*reinterpret_cast<void**>(player + g_x.managerField)) return true;
        auto* const theirs = *reinterpret_cast<std::byte**>(real + g_x.managerField);
        if (!theirs) return false;
        const std::uint8_t flag = static_cast<std::uint8_t>(theirs[g_x.managerFlagField]);
        auto* const memory = static_cast<std::byte*>(hooks::callGameAllocate(g_x.managerSize));
        if (!memory) return false;
        g_x.managerCtor(memory, player, g_x.managerClientSide, flag);
        *reinterpret_cast<void**>(memory) = g_x.managerVtable;
        memory[g_x.managerByte] = std::byte{0};
        std::memset(memory + g_x.managerZeroA, 0, 16);
        std::memset(memory + g_x.managerZeroB, 0, 16);
        *reinterpret_cast<std::int32_t*>(memory + g_x.managerMinusOne) = -1;
        *reinterpret_cast<void**>(player + g_x.managerField) = memory;
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
void* gameModeOf(std::byte* player)
{
    void* gameMode = nullptr;
    return memory::copyGuarded(player + g_x.gameMode, &gameMode, 8) ? gameMode : nullptr;
}
int buildActionGuarded(void* gameMode, const std::int32_t* pos, std::uint8_t face)
{
    __try { return g_x.build(gameMode, pos, face, 0, false) ? 1 : 2; }
    __except (memoryException(GetExceptionCode())) { return 0; }
}
int useActionGuarded(void* gameMode, void* stack)
{
    __try { alignas(8) std::uint8_t result[16] = {}; g_x.use(gameMode, result, stack, 0); return 1; }
    __except (memoryException(GetExceptionCode())) { return 0; }
}
bool releaseActionGuarded(void* gameMode)
{
    __try { g_x.release(gameMode); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool sendTransactionGuarded(void* player, void* transaction)
{
    __try {
        void* owned = transaction;
        (*static_cast<SendTransactionFn**>(player))[g_x.sendSlot / 8](player, &owned);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
bool chunkRadiusGuarded(std::byte* player, std::int32_t radius)
{
    __try { g_x.chunkRadius(player, radius); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
std::atomic<GateFn> g_gate{nullptr};
std::atomic<GetTimeFn> g_getTime{nullptr};
std::atomic<SetTimeFn> g_setTime{nullptr};
void** g_openVtable = nullptr;
std::mutex g_openTimesMutex;
std::vector<std::pair<void*, std::int64_t>> g_openTimes;
bool __fastcall detourGate(void* client) { return t_override ? true : g_gate.load(std::memory_order_acquire)(client); }
std::int64_t* __fastcall detourGetTime(void* client, std::int64_t* out)
{
    if (!t_override) return g_getTime.load(std::memory_order_acquire)(client, out);
    std::lock_guard lock(g_openTimesMutex);
    const auto it = std::find_if(g_openTimes.begin(), g_openTimes.end(), [](const auto& e) { return e.first == t_override; });
    *out = it != g_openTimes.end() ? it->second : 0;
    return out;
}
void __fastcall detourSetTime(void* client, std::int64_t value)
{
    if (!t_override) return g_setTime.load(std::memory_order_acquire)(client, value);
    std::lock_guard lock(g_openTimesMutex);
    const auto it = std::find_if(g_openTimes.begin(), g_openTimes.end(), [](const auto& e) { return e.first == t_override; });
    if (it != g_openTimes.end()) it->second = value;
    else g_openTimes.emplace_back(t_override, value);
}
bool patchOpenInventory()
{
    if (g_openVtable) return true;
    if (!g_patchedSlot) return false;
    void** const vtable = g_patchedSlot - g_l.getLocalPlayerSlot / 8;
    if (!patchSlot(vtable + g_x.gateSlot / 8, reinterpret_cast<void*>(&detourGate), g_gate)) return false;
    if (!patchSlot(vtable + g_x.getTimeSlot / 8, reinterpret_cast<void*>(&detourGetTime), g_getTime)) {
        unpatchSlot(vtable + g_x.gateSlot / 8, reinterpret_cast<void*>(g_gate.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourGate));
        return false;
    }
    if (!patchSlot(vtable + g_x.setTimeSlot / 8, reinterpret_cast<void*>(&detourSetTime), g_setTime)) {
        unpatchSlot(vtable + g_x.gateSlot / 8, reinterpret_cast<void*>(g_gate.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourGate));
        unpatchSlot(vtable + g_x.getTimeSlot / 8, reinterpret_cast<void*>(g_getTime.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourGetTime));
        return false;
    }
    g_openVtable = vtable;
    return true;
}
std::atomic<HandlerNetFn> g_playerReady{nullptr};
std::atomic<ClientPlayerFn> g_localSpawned{nullptr};
std::atomic<ClientEventFn> g_screenEvent{nullptr};
void** g_handlerVtable = nullptr;
void** g_hostClientVtable = nullptr;
void __fastcall detourPlayerReady(void* handler, void* networkId) { if (!t_override) g_playerReady.load(std::memory_order_acquire)(handler, networkId); }
void __fastcall detourLocalSpawned(void* client, void* player) { if (!t_override) g_localSpawned.load(std::memory_order_acquire)(client, player); }
void __fastcall detourScreenEvent(void* client, std::int32_t event) { if (!t_override) g_screenEvent.load(std::memory_order_acquire)(client, event); }
std::atomic<GateFn> g_initializedGate{nullptr};
bool __fastcall detourInitializedGate(void* client) { return t_override ? true : g_initializedGate.load(std::memory_order_acquire)(client); }
bool patchHostSide()
{
    if (g_handlerVtable) return true;
    if (!g_patchedSlot || !g_l.handlerVtable) return false;
    void** const client = g_patchedSlot - g_l.getLocalPlayerSlot / 8;
    void** const handler = reinterpret_cast<void**>(g_l.handlerVtable);
    if (!patchSlot(handler + g_x.playerReadySlot / 8, reinterpret_cast<void*>(&detourPlayerReady), g_playerReady)) return false;
    if (!patchSlot(client + g_x.localSpawnedSlot / 8, reinterpret_cast<void*>(&detourLocalSpawned), g_localSpawned)) {
        unpatchSlot(handler + g_x.playerReadySlot / 8, reinterpret_cast<void*>(g_playerReady.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourPlayerReady));
        return false;
    }
    if (!patchSlot(client + g_x.screenEventSlot / 8, reinterpret_cast<void*>(&detourScreenEvent), g_screenEvent)) {
        unpatchSlot(handler + g_x.playerReadySlot / 8, reinterpret_cast<void*>(g_playerReady.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourPlayerReady));
        unpatchSlot(client + g_x.localSpawnedSlot / 8, reinterpret_cast<void*>(g_localSpawned.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourLocalSpawned));
        return false;
    }
    if (!patchSlot(client + g_x.initializedGateSlot / 8, reinterpret_cast<void*>(&detourInitializedGate), g_initializedGate)) {
        unpatchSlot(handler + g_x.playerReadySlot / 8, reinterpret_cast<void*>(g_playerReady.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourPlayerReady));
        unpatchSlot(client + g_x.localSpawnedSlot / 8, reinterpret_cast<void*>(g_localSpawned.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourLocalSpawned));
        unpatchSlot(client + g_x.screenEventSlot / 8, reinterpret_cast<void*>(g_screenEvent.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourScreenEvent));
        return false;
    }
    g_handlerVtable = handler;
    g_hostClientVtable = client;
    return true;
}
std::uintptr_t g_tickFaultAt = 0;
int tickFault(EXCEPTION_POINTERS* e)
{
    g_tickFaultAt = reinterpret_cast<std::uintptr_t>(e->ExceptionRecord->ExceptionAddress);
    return memoryException(e->ExceptionRecord->ExceptionCode);
}
bool tickGuarded(std::byte* player, std::size_t slot)
{
    __try { (*reinterpret_cast<void(__fastcall***)(void*)>(player))[slot](player); return true; }
    __except (tickFault(GetExceptionInformation())) { return false; }
}
struct SubChunkCall { std::int32_t dimension; std::int32_t center[3]; const std::int32_t* positions; std::size_t count; int stage; std::uintptr_t faultAt; std::uintptr_t returnAt; };
int subChunkFault(EXCEPTION_POINTERS* e, SubChunkCall* call)
{
    call->faultAt = reinterpret_cast<std::uintptr_t>(e->ExceptionRecord->ExceptionAddress);
    memory::copyGuarded(reinterpret_cast<const void*>(e->ContextRecord->Rsp), &call->returnAt, 8);
    return memoryException(e->ExceptionRecord->ExceptionCode);
}
int subChunkGuarded(std::byte* player, SubChunkCall* call)
{
    __try {
        void* const requester = *reinterpret_cast<void**>(player + g_x.requesterField);
        if (!requester) return 2;
        void* const manager = *static_cast<void**>(requester);
        void* const* const queue = static_cast<void* const*>(manager);
        if (queue[0] != queue[1]) return 3;
        for (std::size_t i = 0; i < call->count; ++i) {
            const std::int32_t* const position = call->positions + i * 3;
            call->stage = 1;
            if (g_x.subChunkPending(manager, &call->dimension, position) && (call->stage = 2, g_x.subChunkRegistered(manager, &call->dimension, position, requester))) continue;
            call->stage = 3;
            g_x.subChunkAdd(manager, &call->dimension, position, requester);
        }
        void* const sender = *reinterpret_cast<void**>(player + g_x.playerSender);
        call->stage = 4;
        g_x.subChunkSend(manager, sender, call->center, &call->dimension);
        call->stage = 5;
        g_x.subChunkRemove(manager, requester);
        return 1;
    } __except (subChunkFault(GetExceptionInformation(), call)) { return 0; }
}
constexpr std::size_t kDimensionRequestBytes = 0x30;
std::atomic<DimensionRequestFn> g_dimensionRequest{nullptr};
void** g_levelVtable = nullptr;
std::mutex g_dimensionMutex;
std::vector<std::pair<void*, std::array<std::byte, kDimensionRequestBytes>>> g_dimensionRequests;
thread_local bool t_dimensionRequested = false;
void __fastcall detourDimensionRequest(void* level, void* player, void* request)
{
    if (!t_override) return g_dimensionRequest.load(std::memory_order_acquire)(level, player, request);
    std::array<std::byte, kDimensionRequestBytes> copy{};
    if (memory::copyGuarded(request, copy.data(), copy.size())) {
        std::memset(copy.data() + 0x28, 0, 8);
        std::lock_guard lock(g_dimensionMutex);
        std::erase_if(g_dimensionRequests, [](const auto& e) { return e.first == t_override; });
        g_dimensionRequests.emplace_back(t_override, copy);
        t_dimensionRequested = true;
    }
}
bool patchDimensionRequest()
{
    if (g_levelVtable) return true;
    auto* const real = static_cast<std::byte*>(realPlayer());
    void* level = nullptr;
    void** vtable = nullptr;
    if (!real || !memory::copyGuarded(real + g_l.playerLevel, &level, 8) || !level || !memory::copyGuarded(level, &vtable, 8) || !vtable) return false;
    void* original = nullptr;
    void** const slot = vtable + g_x.dimensionRequestSlot / 8;
    if (!readAt(reinterpret_cast<const std::byte*>(slot), original) || !memory::inGameModule(original)) return false;
    const auto* const code = static_cast<const std::uint8_t*>(original);
    std::uint8_t head[3] = {};
    if (!memory::copyGuarded(code, head, 3) || head[0] != 0x48 || head[1] != 0x8B || head[2] != 0x89 || !readAt(reinterpret_cast<const std::byte*>(code) + 3, g_x.dimensionManagerField)) {
        return false;
    }
    if (!patchSlot(slot, reinterpret_cast<void*>(&detourDimensionRequest), g_dimensionRequest, original)) return false;
    g_levelVtable = vtable;
    return true;
}
bool dimensionDoneGuarded(std::byte* player, std::byte* request)
{
    __try {
        auto* const level = *reinterpret_cast<std::byte**>(player + g_l.playerLevel);
        auto* const manager = *reinterpret_cast<std::byte**>(level + g_x.dimensionManagerField);
        void* const transfer = *reinterpret_cast<void**>(manager + g_x.transferField);
        (*static_cast<DimensionDoneFn**>(transfer))[g_x.dimensionDoneSlot / 8](transfer, player, request, nullptr);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
void* g_loadingSystem = nullptr;
void* g_removeSystem = nullptr;
thread_local std::byte* t_guardPlayer = nullptr;
void __fastcall guardHolderDestroy(void*, std::uint32_t) {}
void* __fastcall guardHolderContext(void*) { return t_guardPlayer ? t_guardPlayer + kEntityContext : nullptr; }
void* g_guardHolderVtable[2] = {reinterpret_cast<void*>(&guardHolderDestroy), reinterpret_cast<void*>(&guardHolderContext)};
struct GuardHolder { void** vtable; };
GuardHolder g_guardHolder{g_guardHolderVtable};
std::size_t g_packetSendSlot = 0;
struct PacketVector { std::byte* begin; std::byte* end; std::byte* capacity; };
const std::uint32_t kLoadingSenderId = fnv1a("LoadingScreenPacketSenderComponent");
bool makeSystemGuarded(std::byte* memory, std::size_t size, void* vtable)
{
    __try {
        std::memset(memory, 0, size);
        *reinterpret_cast<void**>(memory) = vtable;
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
std::size_t findPacketSendSlot(std::byte* player)
{
    void** vtable = nullptr;
    if (!memory::copyGuarded(player, &vtable, 8) || !vtable) return 0;
    for (std::size_t i = 0; i < 400; ++i) {
        std::byte* fn = nullptr;
        std::uint8_t code[14] = {};
        if (!memory::copyGuarded(vtable + i, &fn, 8) || !memory::inGameModule(fn)) break;
        if (!memory::copyGuarded(fn, code, sizeof(code))) continue;
        std::uint32_t field = 0;
        std::memcpy(&field, code + 3, 4);
        if (code[0] == 0x48 && code[1] == 0x8B && code[2] == 0x89 && field == g_x.playerSender && code[7] == 0x48 && code[8] == 0x8B && code[9] == 0x01
            && code[10] == 0x48 && code[11] == 0x8B && code[12] == 0x40 && code[13] == 0x10) return i;
    }
    return 0;
}
int loadingScreenGuarded(std::byte* player, bool pushEnd)
{
    __try {
        if (pushEnd) {
            alignas(16) std::byte guard[0x20]{};
            *reinterpret_cast<GuardHolder**>(guard + 0x18) = &g_guardHolder;
            t_guardPlayer = player;
            g_x.loadingEndGuard(guard, 0);
            t_guardPlayer = nullptr;
        }
        auto* const before = reinterpret_cast<PacketVector*>(componentGuarded(player, kLoadingSenderId, sizeof(PacketVector)));
        const std::size_t sent = before ? static_cast<std::size_t>(before->end - before->begin) / 0x10 : 0;
        void* const registry = *reinterpret_cast<void**>(player + kEntityContext);
        const auto* const entity = reinterpret_cast<const std::uint32_t*>(player + kEntityContext + 0x10);
        (*static_cast<SystemTickFn**>(g_loadingSystem))[3](g_loadingSystem, registry, entity);
        auto* const after = reinterpret_cast<PacketVector*>(componentGuarded(player, kLoadingSenderId, sizeof(PacketVector)));
        if (!after) { (*static_cast<SystemTickFn**>(g_removeSystem))[3](g_removeSystem, registry, entity); return 2; }
        const std::size_t count = static_cast<std::size_t>(after->end - after->begin) / 0x10;
        for (std::size_t i = sent; i < count; ++i) {
            void* const packet = *reinterpret_cast<void**>(after->begin + i * 0x10);
            if (packet) (*static_cast<PacketSendFn**>(static_cast<void*>(player)))[g_packetSendSlot](player, packet);
        }
        (*static_cast<SystemTickFn**>(g_removeSystem))[3](g_removeSystem, registry, entity);
        return 1;
    } __except (memoryException(GetExceptionCode())) { t_guardPlayer = nullptr; return 0; }
}
bool respawnReadyGuarded(std::byte* model)
{
    __try { g_x.respawnReady(model); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool gateGuarded(GateFn gate, void* client, bool& open)
{
    __try { open = gate(client); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool openInventoryGuarded(void* client)
{
    __try { g_x.openInventory(client, 0); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool selectGuarded(std::byte* player, int slot)
{
    __try {
        auto* const supplies = *reinterpret_cast<void**>(player + g_l.supplies);
        g_x.select(supplies, slot, 0);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}

template <class Run> Bodies runAction(std::string& why, Run&& run)
{
    const Handle* const current = t_current;
    if (!current || !current->get()) { why = "the bot has no game player"; return {}; }
    if (!actionsAvailable()) { why = "the game's item use for bots is unavailable"; return {}; }
    auto* const player = static_cast<std::byte*>(current->get());
    auto* const real = static_cast<std::byte*>(realPlayer());
    if (!real || !makeManagerGuarded(player, real)) { why = "making the bot's item stack net manager faulted"; return {}; }
    void* const gameMode = gameModeOf(player);
    if (!gameMode) { why = "the bot has no game mode"; return {}; }
    net::armCaptureAll();
    bool ok = false;
    {
        OverrideScope scope(player);
        NoHitScope noHit;
        ok = run(player, gameMode);
    }
    auto bodies = net::takeCaptureAll();
    if (!ok) { why = "the game's function faulted"; return {}; }
    return bodies;
}
}

void setWorld(const Handle& handle, bool sameDimension)
{
    if (!handle.get() || !actionsAvailable()) return;
    auto* const player = static_cast<std::byte*>(handle.get());
    WeakRef theirs{};
    if (sameDimension) {
        auto* const real = static_cast<std::byte*>(realPlayer());
        if (!real || !memory::copyGuarded(real + g_x.dimension, &theirs, sizeof(theirs))) return;
    }
    if (!assignWeakGuarded(reinterpret_cast<WeakRef*>(player + g_x.dimension), &theirs)) {
        static bool told = false;
        if (!std::exchange(told, true)) (notice::failOnce("GamePlayer.nbD1623", L"Bot: giving a bot's game player its dimension faulted", "Bot: giving a bot's game player its dimension faulted"), log().warn(L"Bot: giving a bot's game player its dimension faulted"));
    }
}

bool setWorldTo(const Handle& handle, void* dimension, void* control)
{
    if (!handle.get() || !actionsAvailable() || !dimension || !control) return false;
    auto* const player = static_cast<std::byte*>(handle.get());
    const WeakRef theirs{dimension, control};
    return assignWeakGuarded(reinterpret_cast<WeakRef*>(player + g_x.dimension), &theirs);
}

Bodies buildBlockBodies(std::int32_t x, std::int32_t y, std::int32_t z, std::uint8_t face, std::string& why)
{
    const std::int32_t pos[3] = {x, y, z};
    int result = 0;
    auto bodies = runAction(why, [&](std::byte*, void* gameMode) { return (result = buildActionGuarded(gameMode, pos, face)) != 0; });
    if (result && bodies.empty()) why = "the game did not click the block (another dimension or too far from you?)";
    return bodies;
}

Bodies useItemBodies(std::uint8_t slot, std::string& why)
{
    auto bodies = runAction(why, [&](std::byte* player, void* gameMode) {
        void* const stack = const_cast<void*>(stackGuarded(player, slot));
        return stack && useActionGuarded(gameMode, stack) == 1;
    });
    if (why.empty() && bodies.empty()) why = "the game did not use the item";
    return bodies;
}

Bodies releaseBodies(std::string& why)
{
    return runAction(why, [&](std::byte*, void* gameMode) { return releaseActionGuarded(gameMode); });
}

Bodies sendTransactionBodies(void* transaction, std::string& why)
{
    return runAction(why, [&](std::byte* player, void*) { return sendTransactionGuarded(player, transaction); });
}

Bodies chunkRadiusBodies(std::int32_t radius, std::string& why)
{
    return runAction(why, [&](std::byte* player, void*) { return chunkRadiusGuarded(player, radius); });
}

std::optional<bool> localScreenGate()
{
    if (t_override || !actionsAvailable() || !g_x.gateSlot) return std::nullopt;
    void* const handler = realHandler();
    void* client = nullptr;
    if (!handler || !memory::copyGuarded(static_cast<std::byte*>(handler) + g_l.handlerClient, &client, 8) || !client) return std::nullopt;
    GateFn gate = g_gate.load(std::memory_order_acquire);
    if (!gate) {
        void** vtable = nullptr;
        if (!memory::copyGuarded(client, &vtable, 8) || !vtable || !memory::copyGuarded(vtable + g_x.gateSlot / 8, &gate, 8) || !gate) return std::nullopt;
    }
    bool open = false;
    if (!gateGuarded(gate, client, open)) return std::nullopt;
    return open;
}

Bodies openInventoryBodies(std::string& why)
{
    if (!actionsAvailable()) { why = "the game's item use for bots is unavailable"; return {}; }
    if (!patchOpenInventory()) { why = "cannot redirect the open inventory checks"; return {}; }
    void* const handler = realHandler();
    void* client = nullptr;
    if (!handler || !memory::copyGuarded(static_cast<std::byte*>(handler) + g_l.handlerClient, &client, 8) || !client) { why = "no client instance"; return {}; }
    return runAction(why, [&](std::byte*, void*) { return openInventoryGuarded(client); });
}

Bodies handCurrentBodies(std::uint16_t id, protocol::Bytes body, std::string& why)
{
    const Handle* const current = t_current;
    if (!current || !current->get()) { why = "the bot has no game player"; return {}; }
    if (!actionsAvailable()) { why = "the game's item use for bots is unavailable"; return {}; }
    if (!patchHostSide()) { why = "cannot redirect the handlers' calls to your client"; return {}; }
    void* const handler = realHandler();
    auto* const real = static_cast<std::byte*>(realPlayer());
    void* connection = nullptr;
    if (!handler || !real || !memory::copyGuarded(real + kPlayerConnection, &connection, 8) || !connection) { why = "no local player"; return {}; }
    auto packet = gamepacket::create(id);
    if (!packet || !gamepacket::read(packet, body)) { why = "the game could not read the packet"; return {}; }
    net::armCaptureAll();
    bool ok = false;
    {
        OverrideScope scope(current->get());
        ok = dispatchGuarded(packet.object(), packet.control(), static_cast<std::byte*>(connection) + kConnectionNetworkId, handler);
    }
    auto bodies = net::takeCaptureAll();
    if (!ok) { packet.abandon(); why = "the game's handler faulted"; return {}; }
    return bodies;
}

Bodies tickOnceBodies(std::string& why)
{
    const Handle* const current = t_current;
    if (!current || !current->get()) { why = "the bot has no game player"; return {}; }
    if (!actionsAvailable()) { why = "the game's item use for bots is unavailable"; return {}; }
    if (!patchHostSide()) { why = "cannot redirect the handlers' calls to your client"; return {}; }
    static std::size_t slot = 0;
    if (!slot) {
        void** vtable = nullptr;
        if (!memory::copyGuarded(current->get(), &vtable, 8) || !vtable) { why = "the player's vtable"; return {}; }
        for (std::size_t i = 0; i < 400 && !slot; ++i) {
            void* fn = nullptr;
            if (!memory::copyGuarded(vtable + i, &fn, 8)) break;
            if (fn == g_x.tick) slot = i;
        }
        if (!slot) { why = "the tick is not in the player's vtable"; return {}; }
        log().info(L"Bot: the local player's tick is vtable slot {}", slot);
    }
    auto* const self = static_cast<std::byte*>(current->get());
    WeakRef had{};
    memory::copyGuarded(self + g_x.dimension, &had, sizeof(had));
    const bool borrowed = !had.control;
    if (borrowed) {
        WeakRef theirs{};
        auto* const real = static_cast<std::byte*>(realPlayer());
        if (!real || !memory::copyGuarded(real + g_x.dimension, &theirs, sizeof(theirs)) || !theirs.control
            || !assignWeakGuarded(reinterpret_cast<WeakRef*>(self + g_x.dimension), &theirs)) { why = "cannot lend your dimension for the tick"; return {}; }
    }
    auto bodies = runAction(why, [&](std::byte* player, void*) { return tickGuarded(player, slot); });
    if (borrowed) {
        const WeakRef none{};
        assignWeakGuarded(reinterpret_cast<WeakRef*>(self + g_x.dimension), &none);
    }
    if (!why.empty() && g_tickFaultAt) {
        const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        why += std::format(" (at RVA {:#x})", g_tickFaultAt >= base ? g_tickFaultAt - base : g_tickFaultAt);
        g_tickFaultAt = 0;
    }
    return bodies;
}

Bodies subChunkRequestBodies(std::int32_t dimension, std::int32_t x, std::int32_t y, std::int32_t z,
                             std::span<const std::array<std::int8_t, 3>> offsets, std::string& why)
{
    std::vector<std::int32_t> positions;
    positions.reserve(offsets.size() * 3);
    for (const auto& o : offsets) { positions.push_back(x + o[0]); positions.push_back(y + o[1]); positions.push_back(z + o[2]); }
    SubChunkCall call{dimension, {x, 0, z}, positions.data(), offsets.size(), 0, 0, 0};
    int result = 0;
    auto bodies = runAction(why, [&](std::byte* player, void*) { return (result = subChunkGuarded(player, &call)) != 0; });
    if (result == 2) why = "the bot's game player has no sub-chunk requester";
    if (result == 3) why = "your client has sub-chunk requests waiting to be sent (try again next tick)";
    if (result == 0 && !why.empty()) {
        const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto rva = [base](std::uintptr_t a) { return a >= base ? a - base : a; };
        why += std::format(" (step {}, at RVA {:#x}, returning to {:#x})", call.stage, rva(call.faultAt), rva(call.returnAt));
    }
    return result == 1 ? bodies : Bodies{};
}

Bodies dimensionChangeBodies(protocol::Bytes body, std::string& why)
{
    if (!actionsAvailable()) { why = "the game's item use for bots is unavailable"; return {}; }
    if (!patchDimensionRequest()) { why = "cannot redirect the dimension change request"; return {}; }
    t_dimensionRequested = false;
    auto handled = handCurrentBodies(0x3d, body, why);
    if (!why.empty()) return {};
    if (!t_dimensionRequested) why = "the game did not make a dimension change request";
    return handled;
}

Bodies dimensionChangeDoneBodies(std::string& why)
{
    const Handle* const current = t_current;
    if (!current || !current->get()) { why = "the bot has no game player"; return {}; }
    alignas(16) std::byte request[kDimensionRequestBytes];
    {
        std::lock_guard lock(g_dimensionMutex);
        const auto it = std::find_if(g_dimensionRequests.begin(), g_dimensionRequests.end(), [&](const auto& e) { return e.first == current->get(); });
        if (it == g_dimensionRequests.end()) { why = "no dimension change request"; return {}; }
        std::memcpy(request, it->second.data(), sizeof(request));
        g_dimensionRequests.erase(it);
    }
    return runAction(why, [&](std::byte* player, void*) { return dimensionDoneGuarded(player, request); });
}

namespace {
using ConnectedFn = void(__fastcall*)(void* handler, const void* networkId);
std::string g_networkSettingsBody;
bool connectedGuarded(ConnectedFn connected, std::byte* handler, const std::byte* networkId)
{
    __try { connected(handler, networkId); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
}

void primeNetworkSettingsRequest()
{
    if (!g_networkSettingsBody.empty()) return;
    auto* const site = net::site(Site::GameConnectedSite);
    void* const handler = realHandler();
    if (!site || !handler) return;
    const std::size_t kCopy = handlerSize();
    if (kCopy == 0) { notice::failOnce("GamePlayer.handlerSize", L"Bot: the size of the game's network handler was not found", "Bot: the size of the game's network handler was not found"); return; }
    std::uint32_t flagField = 0;
    if (!readAt(site + 0x11, flagField) || flagField >= kCopy) { notice::failOnce("GamePlayer.settingsSite", L"Bot: unexpected connection settings field", "Bot: unexpected connection settings field"); return; }
    auto copy = std::make_unique<std::byte[]>(kCopy);
    alignas(16) std::byte networkId[0x200]{};
    if (!memory::copyGuarded(handler, copy.get(), kCopy)) return;
    net::armCaptureAll();
    const bool ok = connectedGuarded(reinterpret_cast<ConnectedFn>(site), copy.get(), networkId);
    auto bodies = net::takeCaptureAll();
    std::erase_if(bodies, [](const auto& b) { return b.first != 0xc1; });
    if (!ok || bodies.size() != 1) {
        notice::failOnce("GamePlayer.settingsRequest", L"Bot: could not build connection settings", "Bot: could not build connection settings");
        return;
    }
    g_networkSettingsBody = std::move(bodies.front().second);
    log().info(L"Bot: the game built a RequestNetworkSettings for bots ({} bytes)", g_networkSettingsBody.size());
}
std::string networkSettingsRequestBody() { return g_networkSettingsBody; }

Bodies loadingScreenBodies(bool pushEnd, std::string& why)
{
    if (!actionsAvailable()) { why = "the game's item use for bots is unavailable"; return {}; }
    const Handle* const current = t_current;
    if (!current || !current->get()) { why = "the bot has no game player"; return {}; }
    if (!g_packetSendSlot) {
        g_packetSendSlot = findPacketSendSlot(static_cast<std::byte*>(current->get()));
        if (!g_packetSendSlot) { why = "the player's packet send slot was not found"; return {}; }
    }
    if (!g_loadingSystem || !g_removeSystem) {
        auto* const loading = static_cast<std::byte*>(hooks::callGameAllocate(g_x.loadingSystemSize));
        auto* const remove = static_cast<std::byte*>(hooks::callGameAllocate(g_x.removeSystemSize));
        if (!loading || !remove || !makeSystemGuarded(loading, g_x.loadingSystemSize, g_x.loadingSystemVtable)
            || !makeSystemGuarded(remove, g_x.removeSystemSize, g_x.removeSystemVtable)) { why = "cannot make the loading screen systems"; return {}; }
        g_loadingSystem = loading;
        g_removeSystem = remove;
    }
    int result = 0;
    auto bodies = runAction(why, [&](std::byte* player, void*) { return (result = loadingScreenGuarded(player, pushEnd)) != 0; });
    return result == 1 ? bodies : Bodies{};
}

Bodies respawnReadyBodies(std::string& why)
{
    return runAction(why, [&](std::byte* player, void*) {
        void* sender = nullptr;
        if (!memory::copyGuarded(player + g_x.playerSender, &sender, 8) || !sender) return false;
        alignas(16) std::byte model[0x1000]{};
        std::memcpy(model + g_x.respawnSender, &sender, 8);
        std::memcpy(model + g_x.respawnPlayer, &player, 8);
        return respawnReadyGuarded(model);
    });
}

Bodies selectSlotBodies(std::uint8_t slot, std::string& why)
{
    if (slot >= 9) { why = "invalid slot"; return {}; }
    return runAction(why, [&](std::byte* player, void*) { return selectGuarded(player, slot); });
}

namespace {
void clearPlayerActions(void* player)
{
    {
        std::lock_guard lock(g_openTimesMutex);
        if (player) std::erase_if(g_openTimes, [&](const auto& entry) { return entry.first == player; });
        else g_openTimes.clear();
    }
    {
        std::lock_guard lock(g_dimensionMutex);
        if (player) std::erase_if(g_dimensionRequests, [&](const auto& entry) { return entry.first == player; });
        else g_dimensionRequests.clear();
    }
}
}
void shutdownActions()
{
    clearPlayerActions(nullptr);
    if (g_levelVtable) {
        unpatchSlot(g_levelVtable + g_x.dimensionRequestSlot / 8, reinterpret_cast<void*>(g_dimensionRequest.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourDimensionRequest));
        g_levelVtable = nullptr;
    }
    if (g_handlerVtable) {
        unpatchSlot(g_handlerVtable + g_x.playerReadySlot / 8, reinterpret_cast<void*>(g_playerReady.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourPlayerReady));
        unpatchSlot(g_hostClientVtable + g_x.localSpawnedSlot / 8, reinterpret_cast<void*>(g_localSpawned.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourLocalSpawned));
        unpatchSlot(g_hostClientVtable + g_x.screenEventSlot / 8, reinterpret_cast<void*>(g_screenEvent.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourScreenEvent));
        unpatchSlot(g_hostClientVtable + g_x.initializedGateSlot / 8, reinterpret_cast<void*>(g_initializedGate.load(std::memory_order_acquire)),
                    reinterpret_cast<void*>(&detourInitializedGate));
        g_handlerVtable = nullptr;
    }
    if (g_openVtable) {
        unpatchSlot(g_openVtable + g_x.gateSlot / 8, reinterpret_cast<void*>(g_gate.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourGate));
        unpatchSlot(g_openVtable + g_x.getTimeSlot / 8, reinterpret_cast<void*>(g_getTime.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourGetTime));
        unpatchSlot(g_openVtable + g_x.setTimeSlot / 8, reinterpret_cast<void*>(g_setTime.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourSetTime));
        g_openVtable = nullptr;
    }
    if (!g_hitVtable) return;
    unpatchSlot(g_hitVtable + g_x.hitSlot / 8, reinterpret_cast<void*>(g_hit.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourHit));
    unpatchSlot(g_hitVtable + g_x.liquidSlot / 8, reinterpret_cast<void*>(g_liquidHit.load(std::memory_order_acquire)), reinterpret_cast<void*>(&detourLiquidHit));
    g_hitVtable = nullptr;
}

namespace {
using FlushFn = void(__fastcall*)(void* manager);
bool flushGuarded(FlushFn flush, void* manager)
{
    __try { flush(manager); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
}
bool flushStackRequests(void* player)
{
    static auto* const flush = reinterpret_cast<FlushFn>(net::site(Site::BotScreenStackFlush));
    if (!flush || !player || !actionsAvailable() || !g_x.managerField) return false;
    void* manager = nullptr;
    if (!memory::copyGuarded(static_cast<std::byte*>(player) + g_x.managerField, &manager, 8) || !manager) return false;
    return flushGuarded(flush, manager);
}

}
