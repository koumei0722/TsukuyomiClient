#include "core/Notice.h"
#include "core/Client.h"
#include "PlayerInteract.h"
#include "BotNet.h"
#include "BotSignatures.h"
#include "GameCodec.h"
#include "LocalPlayerIds.h"
#include "core/Logger.h"
#include "game/GameData.h"
#include "input/GameInput.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "memory/Signatures.h"
#include "modules/FastUseItem.h"
#include <Windows.h>
#include <atomic>
#include <cstring>
#include <mutex>
#include <utility>

namespace tsukuyomi::bot::playerinteract {
namespace {
constexpr std::ptrdiff_t kResultText = 0x00, kResultTable = 0x08, kResultTarget = 0x10, kResultPlayer = 0x18, kResultFlags = 0x48;
constexpr std::uint64_t kTextOwned = 1ull << 55;
constexpr std::size_t kTableSlots = 3, kInvokeSlot = 2;

constexpr std::ptrdiff_t kInvContainerOffset = 0xB8, kInvSlotsOffset = 0x198;
constexpr std::size_t kInventorySlots = 36, kArmorSlots = 4;
constexpr std::uint32_t kEquipmentTypeId = 0xB06141A9u;
constexpr std::ptrdiff_t kHandField = 0;
constexpr std::size_t kOffhandSlot = 1, kMaxEquipStride = 0x40;

std::atomic<bool> g_enabled{false};
bool g_hooked = false;
std::uint64_t g_text = 0;
struct ResidentCode {
    std::uint8_t tramp[8];
    std::uint8_t ret[4];
};
struct ResidentData {
    void* table[kTableSlots];
    void* volatile target;
};
ResidentCode* g_code = nullptr;
ResidentData* g_data = nullptr;
std::atomic<int> g_inside{0};

bool makeResident(void* copy, void* destroy, void* call)
{
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const SIZE_T page = info.dwPageSize;
    auto* const base = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, page * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (base == nullptr) return false;
    auto* const code = reinterpret_cast<ResidentCode*>(base);
    auto* const data = reinterpret_cast<ResidentData*>(base + page);
    data->table[0] = copy;
    data->table[1] = destroy;
    data->table[kInvokeSlot] = code->tramp;
    data->target = call;
    const auto disp = static_cast<std::int32_t>(reinterpret_cast<std::uint8_t*>(const_cast<void**>(&data->target)) - (code->tramp + 6));
    code->tramp[0] = 0xFF;
    code->tramp[1] = 0x25;
    std::memcpy(code->tramp + 2, &disp, sizeof(disp));
    code->ret[0] = 0xC3;
    DWORD old = 0;
    if (!VirtualProtect(base, page, PAGE_EXECUTE_READ, &old)) {
        VirtualFree(base, 0, MEM_RELEASE);
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), base, page);
    g_code = code;
    g_data = data;
    return true;
}
std::uint32_t g_categoryField = 0, g_inventoryField = 0, g_itemsOffset = 0, g_stackStride = 0, g_equipStride = 0, g_armorField = 0;
std::atomic<bool> g_layoutRead{false};

std::mutex g_mutex;
bool g_stopping = false;
std::optional<Request> g_request;
std::atomic<int> g_logs{0};
bool canLog() { return g_logs.fetch_add(1, std::memory_order_relaxed) < 40; }

int filter(unsigned code) { return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH; }
std::int32_t disp32(const std::byte* at) { std::int32_t value = 0; std::memcpy(&value, at, 4); return value; }
void* functionStart(const std::byte* site)
{
    DWORD64 imageBase = 0;
    const auto* entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(site), &imageBase, nullptr);
    return entry ? reinterpret_cast<void*>(imageBase + entry->BeginAddress) : nullptr;
}
bool inMainModule(const void* address)
{
    static const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto value = reinterpret_cast<std::uintptr_t>(address);
    return value >= base && value < base + 0x20000000;
}
bool isPlayerGuarded(const void* actor)
{
    __try { return (static_cast<const std::uint8_t*>(actor)[g_categoryField] & 1) != 0; }
    __except (filter(GetExceptionCode())) { return false; }
}

void __fastcall invoke(void* callable)
{
    struct Inside {
        Inside() { g_inside.fetch_add(1, std::memory_order_acq_rel); }
        ~Inside() { g_inside.fetch_sub(1, std::memory_order_acq_rel); }
    } inside;
    void* actor = nullptr;
    if (!memory::copyGuarded(static_cast<const std::byte*>(callable) + 8, &actor, sizeof actor) || !actor) return;
    const auto runtime = readActorRuntimeId(actor);
    if (!runtime) {
        if (canLog()) log().warn(L"Bot: right-clicked a player whose runtime id is unreadable; nothing is opened");
        return;
    }
    void* presser = nullptr;
    memory::copyGuarded(static_cast<const std::byte*>(callable) + 0x10, &presser, sizeof presser);
    const bool sneaking = FastUseItem::actorSneaking(presser) || input::sneakHeld();
    {
        std::lock_guard lock(g_mutex);
        if (!g_enabled.load(std::memory_order_relaxed)) return;
        g_request = Request{actor, *runtime, sneaking};
    }
    if (canLog()) log().info(L"Bot: right-clicked a player (runtime id {}{})", *runtime, sneaking ? L", sneaking" : L"");
}

bool fillGuarded(std::byte* out, void* self, void* player)
{
    __try {
        if (*reinterpret_cast<void**>(out + kResultTable) != nullptr) return false;
        if (*reinterpret_cast<std::uint64_t*>(out + kResultText) & kTextOwned) return false;
        if ((static_cast<const std::uint8_t*>(self)[g_categoryField] & 1) == 0) return false;
        *reinterpret_cast<std::uint64_t*>(out + kResultText) = g_text;
        *reinterpret_cast<void**>(out + kResultTarget) = self;
        *reinterpret_cast<void**>(out + kResultPlayer) = player;
        out[kResultFlags] = static_cast<std::byte>(static_cast<std::uint8_t>(out[kResultFlags]) | 1);
        *reinterpret_cast<void**>(out + kResultTable) = g_data->table;
        return true;
    } __except (filter(GetExceptionCode())) { return false; }
}

const void* stackAt(const std::byte* vector, std::size_t index, std::size_t minimum)
{
    std::uintptr_t range[2] = {};
    if (!g_stackStride || !memory::copyGuarded(vector, range, sizeof range) || range[1] <= range[0]
        || (range[1] - range[0]) % g_stackStride != 0 || (range[1] - range[0]) / g_stackStride < minimum || index >= minimum)
        return nullptr;
    void* first = nullptr;
    void* vtable = nullptr;
    const auto* stack = reinterpret_cast<const std::byte*>(range[0]) + index * g_stackStride;
    if (!memory::copyGuarded(reinterpret_cast<const void*>(range[0]), &first, sizeof first) || !inMainModule(first)
        || !memory::copyGuarded(stack, &vtable, sizeof vtable) || vtable != first)
        return nullptr;
    return stack;
}
const std::byte* pointerAt(const void* base, std::ptrdiff_t offset)
{
    const std::byte* value = nullptr;
    if (!memory::copyGuarded(static_cast<const std::byte*>(base) + offset, &value, sizeof value) || !memory::plausiblePointer(value)) return nullptr;
    return value;
}
}

bool initialize()
{
    auto* const function = net::site(Site::ActorGetInteraction);
    auto* const site = net::site(Site::ActorInteractionSite);
    if (!function || !site) return false;
    if (functionStart(site) != function) {
        (notice::failOnce("PlayerInteract.nbD129", L"Bot: the open-container interaction is not inside the actor's interaction check; right-clicking players is unavailable", "Bot: the open-container interaction is not inside the actor's interaction check; right-clicking players is unavailable"), log().warn(L"Bot: the open-container interaction is not inside the actor's interaction check; right-clicking players is unavailable"));
        return false;
    }
    const auto* text = site + 7 + disp32(site + 3);
    std::uint64_t mark = 0;
    std::memcpy(&mark, site + 0x16, sizeof mark);
    g_text = (reinterpret_cast<std::uint64_t>(text) & 0xff00ffffffffffffull) | mark;
    const auto* table = site + 0x33 + disp32(site + 0x2f);
    void* entries[kTableSlots] = {};
    if (!memory::copyGuarded(table, entries, sizeof entries) || !inMainModule(entries[0]) || !inMainModule(entries[1]) || !inMainModule(entries[2])
        || (mark & kTextOwned) || (mark & 0xff00ffffffffffffull) != 0) {
        (notice::failOnce("PlayerInteract.nbD141", L"Bot: cannot read the open-container interaction; right-clicking players is unavailable", "Bot: cannot read the open-container interaction; right-clicking players is unavailable"), log().warn(L"Bot: cannot read the open-container interaction; right-clicking players is unavailable"));
        return false;
    }
    if (g_data == nullptr && !makeResident(entries[0], entries[1], reinterpret_cast<void*>(&invoke))) {
        (notice::failOnce("PlayerInteract.resident", L"Bot: could not allocate the resident interaction table; right-clicking players is unavailable", "Bot: could not allocate the resident interaction table; right-clicking players is unavailable"), log().warn(L"Bot: could not allocate the resident interaction table ({})", GetLastError()));
        return false;
    }
    g_hooked = true;
    return true;
}
void* target() { return net::site(Site::ActorGetInteraction); }
void* onGetInteraction(GetInteractionFn original, void* self, void* out, void* player, void* position, std::uintptr_t fifth)
{
    void* const result = original(self, out, player, position, fifth);
    if (!g_enabled.load(std::memory_order_relaxed) || !g_categoryField || !out || !self || self == player
        || player != GameData::instance().player())
        return result;
    std::lock_guard lock(g_mutex);
    if (g_enabled.load(std::memory_order_relaxed)) fillGuarded(static_cast<std::byte*>(out), self, player);
    return result;
}
void readLayout()
{
    Scanner& scanner = Scanner::instance();
    if (const auto* at = scanner.address(Target::TargetCategorySite); at && memory::isReadable(at, 12))
        if (const auto field = disp32(at + 8); field > 0 && field < 0x2000) g_categoryField = static_cast<std::uint32_t>(field);
    if (const auto* at = scanner.address(Target::AnnouncedSlotSite); at && memory::isReadable(at, 8))
        if (const auto field = disp32(at + 3); field > 0 && field < 0x4000 && field % 8 == 0) g_inventoryField = static_cast<std::uint32_t>(field);
    if (const auto* at = scanner.address(Target::SimpleContainerGetItem); at && memory::isReadable(at, 0x58)) {
        const auto items = disp32(at + 0x33), stride = disp32(at + 0x54);
        if (items > 0 && items < 0x1000 && items % 8 == 0 && stride >= 0x40 && stride < 0x400) {
            g_itemsOffset = static_cast<std::uint32_t>(items); g_stackStride = static_cast<std::uint32_t>(stride);
        }
    }
    if (const auto* at = scanner.address(Target::ArmorContainerGetter); at && memory::isReadable(at, 0xD0)) {
        const unsigned shift = static_cast<unsigned>(at[0xC9]);
        const std::size_t field = static_cast<std::size_t>(at[0xCE]);
        if (shift >= 3 && shift <= 6 && (std::size_t{1} << shift) <= kMaxEquipStride && field + 8 <= (std::size_t{1} << shift) && field % 8 == 0
            && field != kHandField) {
            g_equipStride = 1u << shift; g_armorField = static_cast<std::uint32_t>(field);
        }
    }
    g_layoutRead.store(true, std::memory_order_release);
    log().info(L"Bot: player inventory view: hook {}", g_hooked ? L"ready" : L"missing");
    if (!g_categoryField) (notice::failOnce("PlayerInteract.nbD184", L"Bot: the actor category field is unreadable; right-clicking players is unavailable", "Bot: the actor category field is unreadable; right-clicking players is unavailable"), log().warn(L"Bot: the actor category field is unreadable; right-clicking players is unavailable"));
}
bool available() { return g_hooked && g_layoutRead.load(std::memory_order_acquire) && g_categoryField != 0; }
bool layoutReady() { return g_layoutRead.load(std::memory_order_acquire) && g_inventoryField != 0 && g_stackStride != 0; }
void setEnabled(bool enabled)
{
    std::lock_guard lock(g_mutex);
    g_enabled.store(enabled && !g_stopping, std::memory_order_relaxed);
    if (!enabled) g_request.reset();
}
void shutdown()
{
    {
        std::lock_guard lock(g_mutex);
        g_stopping = true;
        g_enabled.store(false, std::memory_order_relaxed);
        g_request.reset();
    }
    if (g_data == nullptr) return;
    InterlockedExchangePointer(const_cast<void* volatile*>(&g_data->target), g_code->ret);
    const ULONGLONG deadline = GetTickCount64() + 1000;
    while (g_inside.load(std::memory_order_acquire) != 0 && GetTickCount64() < deadline) Sleep(1);
    if (g_inside.load(std::memory_order_acquire) != 0) {
        log().warn(L"Bot: a player right-click was still running at unload; the DLL stays loaded");
        Client::instance().markUnsafeToUnload();
    }
}
std::optional<Request> takeRequest()
{
    std::lock_guard lock(g_mutex);
    return std::exchange(g_request, std::nullopt);
}
bool stillValid(const Request& request)
{
    return request.actor && isPlayerGuarded(request.actor) && readActorRuntimeId(request.actor) == request.runtimeId;
}
bool visitStacks(void* actor, void (*visitor)(void*, int, const void*), void* context)
{
    if (!visitor) return false;
    const std::byte* inventory = g_inventoryField && g_stackStride ? pointerAt(actor, g_inventoryField) : nullptr;
    const std::byte* container = inventory ? pointerAt(inventory, kInvContainerOffset) : nullptr;
    if (!container) {
        if (canLog()) (notice::failOnce("PlayerInteract.nbD209", L"Bot: the player's inventory could not be read", "Bot: the player's inventory could not be read"), log().warn(L"Bot: cannot read the player's inventory (inventory +{:#x}, stride {:#x})", g_inventoryField, g_stackStride));
        return false;
    }
    int unreadable = 0;
    for (std::size_t i = 0; i < kInventorySlots; ++i) {
        const void* stack = stackAt(container + kInvSlotsOffset, i, kInventorySlots);
        if (!stack) { ++unreadable; continue; }
        visitor(context, static_cast<int>(i), stack);
    }
    if (unreadable != 0) {
        if (canLog()) (notice::failOnce("PlayerInteract.nbD219", L"Bot: the player's inventory items are unreadable", "Bot: the player's inventory items are unreadable"), log().warn(L"Bot: the player's inventory items are unreadable"));
        return false;
    }
    alignas(8) std::byte component[kMaxEquipStride] = {};
    if (g_equipStride && g_itemsOffset && GameData::copyComponent(actor, kEquipmentTypeId, g_equipStride, component)) {
        const std::byte* armorContainer = nullptr;
        const std::byte* handContainer = nullptr;
        std::memcpy(&armorContainer, component + g_armorField, sizeof armorContainer);
        std::memcpy(&handContainer, component + kHandField, sizeof handContainer);
        const auto equipmentUnavailable = [] {
            notice::failOnce("PlayerInteract.equipment", L"Bot: player equipment is unreadable; inventory display refused", "Player inventory display refused: equipment is unreadable");
            return false;
        };
        if (!memory::plausiblePointer(armorContainer) || !memory::plausiblePointer(handContainer)) return equipmentUnavailable();
        for (std::size_t i = 0; i < kArmorSlots; ++i) {
            const void* stack = stackAt(armorContainer + g_itemsOffset, i, kArmorSlots);
            if (stack == nullptr) return equipmentUnavailable();
            visitor(context, 36 + static_cast<int>(i), stack);
        }
        const void* offhand = stackAt(handContainer + g_itemsOffset, kOffhandSlot, kOffhandSlot + 1);
        if (offhand == nullptr) return equipmentUnavailable();
        visitor(context, 40, offhand);
    } else {
        notice::failOnce("PlayerInteract.equipment", L"Bot: player equipment is unreadable; inventory display refused", "Player inventory display refused: equipment is unreadable");
        return false;
    }
    return true;
}
std::optional<BotSession::InventorySnapshot> snapshot(void* actor)
{
    BotSession::InventorySnapshot out{};
    const bool ok = visitStacks(actor, [](void* context, int slot, const void* stack) {
        auto& snapshot = *static_cast<BotSession::InventorySnapshot*>(context);
        auto item = gamecodec::itemFromStack(stack);
        if (slot < 36) snapshot.slots[slot] = std::move(item);
        else if (slot < 40) snapshot.armor[slot - 36] = std::move(item);
        else snapshot.offhand = std::move(item);
    }, &out);
    if (!ok) return std::nullopt;
    return out;
}

}
