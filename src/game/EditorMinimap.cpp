#include "game/EditorMinimap.h"
#include "core/Client.h"
#include <format>

#include <windows.h>

#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <deque>
#include "game/GameString.h"
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "bot/GameCodec.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/ChunkResend.h"
#include "game/ChunkMemory.h"
#include "hooks/Detours.h"
#include "hooks/HookManager.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

namespace tsukuyomi::editorminimap {
namespace {

alignas(16) constexpr std::uint64_t kMapId[2] = {0x544B4D4D01020304ull, 0xA0B0C0D0E0F10112ull};

constexpr std::size_t kServiceSize = 0x2D8;
constexpr std::size_t kServiceInterface = 0x28;
constexpr std::size_t kRegionBlockSize = 0x198;
constexpr std::size_t kRegionId = 0x08;
constexpr std::size_t kHandlerInner = 0x08;
constexpr std::size_t kInnerUploader = 0x10;
constexpr std::size_t kInnerList = 0xB0;
constexpr std::size_t kNodeName = 0x30;
constexpr std::size_t kNodeNameSize = 0x40;
constexpr std::size_t kNodeNameCapacity = 0x48;
constexpr std::size_t kHeadNil = 0x19;
constexpr std::size_t kMaxNameLength = 200;
constexpr std::size_t kFactoryUploaderDisp = 3, kFactoryHandlerDisp = 0x24, kRegionBlockDisp = 0x11;
constexpr std::size_t kMapSizeRecordCallDisp = 0x23, kRecordWidth = 0x18, kRecordHeight = 0x1C;
constexpr std::size_t kRecordKeepChunks = 0x44;
constexpr std::int32_t kDefaultKeepChunks = 32, kKeepChunks = 64;
constexpr std::size_t kInterfaceBuildSlot = 0xE0, kInterfaceQuerySlot = 0xF8;
constexpr std::size_t kBuildStateCall = 0x21B, kStateDimension = 0x40;
constexpr std::int32_t kDimensionBlackBackground = 2;
constexpr std::size_t kStateMaxLoad = 0x00, kStateHead = 0x08, kStateSize = 0x10, kStateBuckets = 0x18, kStateBucketsEnd = 0x20,
                      kStateBucketsCap = 0x28, kStateMask = 0x30, kStateBucketCount = 0x38;
constexpr std::size_t kNodeNext = 0x00, kNodePrev = 0x08, kNodeKey = 0x10, kNodeCells = 0x18, kCellsBytes = 0x1000;
constexpr std::size_t kNodeAllocate = 0x103F;
constexpr std::size_t kBigAllocateExtra = 0x27, kBigAllocateThreshold = 0x1000;
constexpr std::size_t kRecordRecenterChunks = 0x48;
constexpr std::size_t kBlockColorCall = 7, kTintCall = 0x19, kSkipFirst = 0x2C, kSkipSecond = 0xF;
constexpr std::size_t kBlockLegacy = 0x68, kLegacyTypeId = 0xE8, kLegacyMapColorSlot = 0x408;
constexpr std::size_t kColorTint = 0x10, kTintCallback = 8;
constexpr std::size_t kRegistryBiomes = 0x3B0;
constexpr std::size_t kLevelBiomeRegistry = 0x3F8;
constexpr int kDtorSearchSlots = 32, kDtorSearchBytes = 0x40;

using Ctor = void*(__fastcall*)(void* self, void* owner);
using Handler = void*(__fastcall*)(void* service, void* payload);
using Tick = void(__fastcall*)(void* service, void* owner);
using Visible = void(__fastcall*)(void* iface, const void* id, std::uint64_t visible);
using Build = int(__fastcall*)(void* iface, const void* id, const float* position);
using Register = void*(__fastcall*)(void* handler, const void* id);
using Update = void*(__fastcall*)(void* handler);
using RegionCtor = void*(__fastcall*)(void* region, void* dimension, void* bounds, void* options);
using AddService = void*(__fastcall*)(void* owner, void* service);
using OneArg = void*(__fastcall*)(void* self);
using PlayerDtor = void*(__fastcall*)(void* self, std::uintptr_t flags);
using RecordGet = void*(__fastcall*)(void* service, const void* id);
using Query = bool(__fastcall*)(void* iface, const void* id, float x, float z, float* y, void* biome, void* block);
using StateGet = void*(__fastcall*)(void* service, const void* id);
using RegionUpdate = void(__fastcall*)(void* region);
using BlockColorGet = const float*(__fastcall*)(const void* block);
using TintGet = void*(__fastcall*)(std::uint32_t type);
using TintCallback = std::uint32_t(__fastcall*)(const void* biome, const std::int32_t* position);
using LegacyMapColor = void*(__fastcall*)(const void* legacy, float* out, void* region, const std::int32_t* position, const void* block);

struct Functions {
    Ctor ctor = nullptr;
    Tick tick = nullptr;
    Handler active = nullptr;
    Handler mapSize = nullptr;
    Handler yLevel = nullptr;
    Visible visible = nullptr;
    Build build = nullptr;
    Register registerImage = nullptr;
    Update update = nullptr;
    RecordGet record = nullptr;
    StateGet state = nullptr;
    RegionUpdate regionUpdate = nullptr;
    BlockColorGet blockColor = nullptr;
    TintGet tint = nullptr;
    const std::uint64_t* skipFirst = nullptr;
    const std::uint64_t* skipSecond = nullptr;
    RegionCtor regionCtor = nullptr;
    const void* regionBlockVtable = nullptr;
    std::uintptr_t handlerVtable = 0;
    std::uintptr_t uploaderVtable = 0;
} g_fn;

AddService g_addService = nullptr;
OneArg g_playerService = nullptr;
OneArg g_regionHost = nullptr;
OneArg g_regionManager = nullptr;
OneArg g_providerGet = nullptr;
PlayerDtor g_playerDtor = nullptr;

using ChunkReady = bool(__fastcall*)(void* region, const std::int32_t* blockPos);
using QueueEmplace = void*(__fastcall*)(void* set, void* out, const void* chunkPos);
constexpr std::size_t kScanEmplaceCall = 0x1C, kScanReadyCall = 0x7C, kRecordQueue = 0x60;
constexpr std::size_t kRegionLoaded = 0x74, kRegionMinX = 0x50, kRegionMinY = 0x54, kRegionMinZ = 0x58, kRegionMaxX = 0x5C,
                      kRegionMaxY = 0x60, kRegionMaxZ = 0x64, kChunkState = 0xF0;
constexpr std::uint8_t kChunkReadyState = 0x0B;
constexpr std::uint64_t kHoldLimitMs = 30000, kTrackKeepMs = 120000, kTendMs = 2000;
constexpr std::size_t kRequeuePerTick = 48;
constexpr int kMaxSubChunks = 64;
ChunkReady g_chunkReady = nullptr;
QueueEmplace g_queueEmplace = nullptr;
thread_local bool g_scanning = false;
thread_local void* g_scanRegion = nullptr;
std::unordered_map<std::uint64_t, std::uint64_t> g_held;
std::deque<std::uint64_t> g_scanOrder;
std::unordered_map<std::uint64_t, std::uint64_t> g_scannedEarly;
std::uint64_t g_lastTend = 0;
std::size_t g_heldCount = 0, g_releasedCount = 0, g_requeuedCount = 0;
bool g_loggedHeld = false, g_loggedReleased = false, g_loggedRequeue = false;

std::uint64_t chunkKey(std::int32_t x, std::int32_t z)
{
    return static_cast<std::uint32_t>(x) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(z)) << 32);
}

bool readyLayoutMatches(const void* function)
{
    struct Piece { std::size_t at; const char* bytes; std::size_t size; };
    static constexpr Piece kPieces[] = {
        {0x14, "\x83\x79\x74\x00", 4},
        {0x28, "\x3B\x4E\x50", 3},
        {0x31, "\x3B\x4E\x5C", 3},
        {0x3A, "\x44\x8B\x46\x60\x44\x39\x46\x54", 8},
        {0x48, "\x8B\x52\x08\xC1\xFA\x04\x3B\x56\x58", 9},
        {0x57, "\x3B\x56\x64", 3},
        {0x88, "\x0F\xB6\x80\xF0\x00\x00\x00\x3C\x0B", 9},
    };
    for (const Piece& piece : kPieces) {
        unsigned char code[16] = {};
        if (!memory::copyGuarded(static_cast<const std::uint8_t*>(function) + piece.at, code, piece.size)
            || std::memcmp(code, piece.bytes, piece.size) != 0) {
            return false;
        }
    }
    return true;
}

bool stillArriving(void* chunk)
{
    chunkmem::ChunkShape shape{};
    if (chunk == nullptr || !chunkmem::shapeOf(chunk, shape) || shape.subCount > kMaxSubChunks) {
        return false;
    }
    std::int32_t status[kMaxSubChunks] = {};
    int topArrived = -1;
    for (int i = 0; i < shape.subCount; ++i) {
        chunkmem::SubView sub{};
        if (!chunkmem::viewSub(shape.table + i * chunkmem::kSubChunkBytes, sub)) {
            return false;
        }
        status[i] = sub.status;
        if (sub.status == 7) {
            topArrived = i;
        }
    }
    for (int i = topArrived + 1; i < shape.subCount; ++i) {
        if (status[i] >= 2 && status[i] <= 6) {
            return true;
        }
    }
    return false;
}

bool inRegionAndLoaded(const void* region, const std::int32_t* blockPos, const void* chunk)
{
    __try {
        const auto* const r = static_cast<const std::uint8_t*>(region);
        const auto at = [r](std::size_t offset) { return *reinterpret_cast<const std::int32_t*>(r + offset); };
        const std::int32_t x = blockPos[0] >> 4;
        const std::int32_t z = blockPos[2] >> 4;
        if (at(kRegionLoaded) <= 0 || x < at(kRegionMinX) || x > at(kRegionMaxX) || at(kRegionMinY) > at(kRegionMaxY)
            || z < at(kRegionMinZ) || z > at(kRegionMaxZ)) {
            return false;
        }
        return *(static_cast<const std::uint8_t*>(chunk) + kChunkState) >= kChunkReadyState;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool __fastcall detourChunkReady(void* region, const std::int32_t* blockPos)
{
    const bool ready = g_chunkReady(region, blockPos);
    if (!g_scanning || g_scanRegion == nullptr || (!ready && g_held.empty())) {
        return ready;
    }
    const std::uint64_t key = chunkKey(blockPos[0] >> 4, blockPos[2] >> 4);
    if (ready) {
        if (!stillArriving(chunkmem::gridChunkAt(g_scanRegion, blockPos[0], blockPos[2]))) {
            g_held.erase(key);
            return true;
        }
        const std::uint64_t now = GetTickCount64();
        const auto [entry, fresh] = g_held.try_emplace(key, now);
        g_heldCount += fresh ? 1 : 0;
        if (now - entry->second < kHoldLimitMs) {
            return false;
        }
        g_held.erase(entry);
        if (!g_scannedEarly.contains(key)) g_scanOrder.push_back(key);
        g_scannedEarly[key] = now;
        return true;
    }
    const auto entry = g_held.find(key);
    if (entry == g_held.end()) {
        return false;
    }
    void* const chunk = chunkmem::gridChunkAt(g_scanRegion, blockPos[0], blockPos[2]);
    if (chunk == nullptr || stillArriving(chunk) || !inRegionAndLoaded(region, blockPos, chunk)) {
        return false;
    }
    g_held.erase(entry);
    ++g_releasedCount;
    return true;
}

void tendHeldChunks(void* record)
{
    const std::uint64_t now = GetTickCount64();
    if (!g_loggedHeld && g_heldCount > 0) {
        g_loggedHeld = true;
        log().info(L"MiniMap: held back a chunk whose sub chunks were still on the way");
    }
    if (!g_loggedReleased && g_releasedCount > 0) {
        g_loggedReleased = true;
        log().info(L"MiniMap: scanned a held-back chunk once its sub chunks arrived");
    }
    if (g_scanRegion != nullptr && now - g_lastTend >= kTendMs) {
        g_lastTend = now;
        std::erase_if(g_held, [now](const auto& entry) {
            const auto x = static_cast<std::int32_t>(static_cast<std::uint32_t>(entry.first));
            const auto z = static_cast<std::int32_t>(static_cast<std::uint32_t>(entry.first >> 32));
            return now - entry.second > kTrackKeepMs || chunkmem::gridChunkAt(g_scanRegion, x * 16, z * 16) == nullptr;
        });
    }
    if (g_scannedEarly.empty() || g_queueEmplace == nullptr || g_scanRegion == nullptr || record == nullptr) {
        return;
    }
    const auto budget = (std::min)(g_scanOrder.size(), kRequeuePerTick);
    for (std::size_t checked = 0; checked < budget; ++checked) {
        const auto key = g_scanOrder.front();
        const auto entry = g_scannedEarly.find(key);
        const auto x = static_cast<std::int32_t>(static_cast<std::uint32_t>(entry->first));
        const auto z = static_cast<std::int32_t>(static_cast<std::uint32_t>(entry->first >> 32));
        void* const chunk = chunkmem::gridChunkAt(g_scanRegion, x * 16, z * 16);
        if (chunk == nullptr || now - entry->second > kTrackKeepMs) {
            g_scanOrder.pop_front();
            g_scannedEarly.erase(entry);
            continue;
        }
        if (stillArriving(chunk)) {
            g_scanOrder.push_back(key);
            g_scanOrder.pop_front();
            continue;
        }
        const std::int32_t position[2] = {x, z};
        alignas(16) std::uint8_t result[16] = {};
        g_queueEmplace(static_cast<std::uint8_t*>(record) + kRecordQueue, result, position);
        g_held[entry->first] = now;
        ++g_requeuedCount;
        g_scanOrder.pop_front();
        g_scannedEarly.erase(entry);
    }
    if (!g_loggedRequeue && g_requeuedCount > 0) {
        g_loggedRequeue = true;
        log().info(L"MiniMap: a chunk scanned before its sub chunks arrived was queued again once they did");
    }
}

struct Owner {
    void* head = nullptr;
    std::uint64_t size = 0;
    std::uint8_t pad[0x100] = {};
};
Owner g_owner;
alignas(16) std::uint8_t g_ownerHead[0x60] = {};

constexpr std::size_t kStubSlots = 64;
std::array<void*, kStubSlots> g_playerVtable{};
std::array<void*, kStubSlots> g_hostVtable{};
std::array<void*, kStubSlots> g_managerVtable{};
void* g_playerStub[1] = {};
void* g_hostStub[1] = {};
void* g_managerStub[1] = {};

struct Region {
    std::uint64_t id[2];
    std::uint8_t* block;
};
std::vector<Region> g_regions;

std::recursive_mutex g_mutex;
std::atomic_bool g_ready{false};
std::atomic_bool g_broken{false};
bool g_running = false;
std::atomic_bool g_needsCleanup{false};
void* g_service = nullptr;
void* g_handler = nullptr;
std::atomic<void*> g_player{nullptr};
std::atomic_bool g_providerOn{false};
bool g_dtorHooked = false;

void markBroken(const wchar_t* what, unsigned long code)
{
    g_broken = true;
    {
        static std::atomic_bool nbTold{false};
        if (!nbTold.exchange(true)) notice::failOnce("EditorMinimap.failedExceptionXTheMinimapStaysOffUntilThe", std::format(L"MiniMap: {} failed (exception {:#x}); the minimap stays off until the game restarts", what, code), "MiniMap stopped: a game function failed");
    }
}

void* __fastcall stubNull(void*)
{
    return nullptr;
}

void* __fastcall stubPlayer(void*)
{
    return g_player;
}

void* __fastcall stubHost(void* self)
{
    return self;
}

void releaseBlock(std::uint8_t* block)
{
    using Dispose = void(__fastcall*)(void*);
    void** const vtable = *reinterpret_cast<void***>(block);
    if (_InterlockedDecrement(reinterpret_cast<long*>(block + 8)) == 0) {
        reinterpret_cast<Dispose>(vtable[0])(block);
        if (_InterlockedDecrement(reinterpret_cast<long*>(block + 0xC)) == 0) {
            reinterpret_cast<Dispose>(vtable[1])(block);
        }
    }
}

void* __fastcall stubCreateRegion(void*, void** out, void* dimension, void* bounds, const void* options)
{
    auto* const block = static_cast<std::uint8_t*>(hooks::callGameAllocate(kRegionBlockSize));
    out[0] = nullptr;
    out[1] = nullptr;
    if (block == nullptr) {
        return out;
    }
    *reinterpret_cast<const void**>(block) = g_fn.regionBlockVtable;
    *reinterpret_cast<std::uint64_t*>(block + 8) = 0x100000001ull;
    std::uint8_t* const region = block + 0x10;
    alignas(16) std::uint8_t copy[16];
    std::memcpy(copy, options, sizeof(copy));
    g_fn.regionCtor(region, dimension, bounds, copy);
    Region entry{};
    std::memcpy(entry.id, region + kRegionId, sizeof(entry.id));
    entry.block = block;
    g_regions.push_back(entry);
    out[0] = region;
    out[1] = block;
    _InterlockedIncrement(reinterpret_cast<long*>(block + 0xC));
    return out;
}

void* __fastcall stubDestroyRegion(void*, void* out, const void* id)
{
    std::memset(out, 0, 0x30);
    std::uint64_t wanted[2];
    std::memcpy(wanted, id, sizeof(wanted));
    for (auto entry = g_regions.begin(); entry != g_regions.end(); ++entry) {
        if (entry->id[0] == wanted[0] && entry->id[1] == wanted[1]) {
            std::uint8_t* const block = entry->block;
            g_regions.erase(entry);
            releaseBlock(block);
            break;
        }
    }
    return out;
}

void* __fastcall detourAddService(void* owner, void* service)
{
    return owner == &g_owner ? nullptr : g_addService(owner, service);
}

void* __fastcall detourPlayerService(void* owner)
{
    return owner == &g_owner ? g_playerStub : g_playerService(owner);
}

void* __fastcall detourRegionHost(void* owner)
{
    return owner == &g_owner ? g_hostStub : g_regionHost(owner);
}

void* __fastcall detourRegionManager(void* host)
{
    return host == g_hostStub ? g_managerStub : g_regionManager(host);
}

void* __fastcall detourProviderGet(void* provider)
{
    return g_providerOn ? g_service : g_providerGet(provider);
}

void* __fastcall detourPlayerDtor(void* self, std::uintptr_t flags)
{
    if (self == g_player) {
        stop();
    }
    return g_playerDtor(self, flags);
}

bool isHandler(const std::uintptr_t* candidate)
{
    __try {
        const std::uintptr_t inner = candidate[1];
        const std::uintptr_t uploader = *reinterpret_cast<const std::uintptr_t*>(inner + kInnerUploader);
        return *reinterpret_cast<const std::uintptr_t*>(uploader) == g_fn.uploaderVtable;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void* findHandler()
{
    void* hit = nullptr;
    return memory::scanHeapWords(g_fn.handlerVtable, &hit, 1, SIZE_MAX, nullptr, &isHandler) == 1 ? hit : nullptr;
}

bool callCtor(unsigned long* code)
{
    __try {
        g_fn.ctor(g_service, &g_owner);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool callHandler(Handler handler, void* payload, unsigned long* code)
{
    __try {
        handler(g_service, payload);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool callStart(unsigned long* code)
{
    __try {
        g_fn.visible(static_cast<std::uint8_t*>(g_service) + kServiceInterface, kMapId, 1);
        g_fn.registerImage(g_handler, kMapId);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool g_trimRequested = false;
std::int32_t g_keepChunks = kKeepChunks;

void buildWithBlackBackground(const float* center)
{
    auto* const state = static_cast<std::uint8_t*>(g_fn.state(g_service, kMapId));
    std::int32_t* const dimension = state != nullptr ? reinterpret_cast<std::int32_t*>(state + kStateDimension) : nullptr;
    const std::int32_t savedDimension = dimension != nullptr ? *dimension : 0;
    if (dimension != nullptr) {
        *dimension = kDimensionBlackBackground;
    }
    g_fn.build(static_cast<std::uint8_t*>(g_service) + kServiceInterface, kMapId, center);
    if (dimension != nullptr) {
        *dimension = savedDimension;
    }
}

bool callTick(const float* position, bool rebuild, unsigned long* code)
{
    g_scanning = false;
    __try {
        std::int32_t* recenter = nullptr;
        std::int32_t savedRecenter = 0;
        if (g_trimRequested && g_fn.record != nullptr) {
            g_trimRequested = false;
            recenter = reinterpret_cast<std::int32_t*>(static_cast<std::uint8_t*>(g_fn.record(g_service, kMapId)) + kRecordRecenterChunks);
            savedRecenter = *recenter;
            *recenter = 0;
        }
        if (g_fn.regionUpdate != nullptr) {
            for (const Region& region : g_regions) {
                g_fn.regionUpdate(region.block + 0x10);
            }
        }
        g_scanRegion = nullptr;
        if (g_chunkReady != nullptr && chunkresend::subChunkStatusOffset() > 0) {
            void* const region = blockwrite::renderRegion();
            if (region != nullptr && blockwrite::regionIsAlive(region)) {
                g_scanRegion = region;
            }
        }
        if (g_fn.record != nullptr) {
            tendHeldChunks(g_fn.record(g_service, kMapId));
        }
        g_scanning = true;
        __try {
            g_fn.tick(g_service, &g_owner);
        } __finally {
            g_scanning = false;
            g_scanRegion = nullptr;
            if (recenter != nullptr) *recenter = savedRecenter;
        }
        if (rebuild) {
            buildWithBlackBackground(position);
            g_fn.update(g_handler);
        }
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool callUpdate(unsigned long* code)
{
    __try {
        g_fn.update(g_handler);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool widenKeptArea()
{
    __try {
        auto* const record = static_cast<std::uint8_t*>(g_fn.record(g_service, kMapId));
        auto* const keep = reinterpret_cast<std::int32_t*>(record + kRecordKeepChunks);
        if (*keep == kDefaultKeepChunks) {
            *keep = kKeepChunks;
        }
        return *keep == kKeepChunks;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

constexpr std::size_t kStateHeaderBytes = 0x40;
std::uint8_t* g_swappedState = nullptr;
alignas(16) std::uint8_t g_swappedHeader[kStateHeaderBytes] = {};

void restoreSwappedHeader()
{
    __try {
        if (g_swappedState != nullptr) {
            std::memcpy(g_swappedState, g_swappedHeader, kStateHeaderBytes);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    g_swappedState = nullptr;
}

bool callBuildWindow(const float* center, int width, int height, const std::uint8_t* header, unsigned long* code)
{
    __try {
        auto* const record = static_cast<std::uint8_t*>(g_fn.record(g_service, kMapId));
        auto* const fieldWidth = reinterpret_cast<std::int32_t*>(record + kRecordWidth);
        auto* const fieldHeight = reinterpret_cast<std::int32_t*>(record + kRecordHeight);
        const std::int32_t savedWidth = *fieldWidth;
        const std::int32_t savedHeight = *fieldHeight;
        *fieldWidth = width;
        *fieldHeight = height;
        if (header != nullptr) {
            auto* const state = static_cast<std::uint8_t*>(g_fn.state(g_service, kMapId));
            std::memcpy(g_swappedHeader, state, kStateHeaderBytes);
            g_swappedState = state;
            std::memcpy(state, header, kStateHeaderBytes);
        }
        buildWithBlackBackground(center);
        restoreSwappedHeader();
        *fieldWidth = savedWidth;
        *fieldHeight = savedHeight;
        g_fn.update(g_handler);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        restoreSwappedHeader();
        return false;
    }
}

struct GameString {
    union {
        char inlineText[16];
        char* heap;
    };
    std::size_t size;
    std::size_t capacity;
};

void initGameString(GameString& text)
{
    std::memset(&text, 0, sizeof(text));
    text.capacity = 15;
}

void takeGameString(GameString& text, char* out, std::size_t cap)
{
    const char* const source = text.capacity >= 16 ? text.heap : text.inlineText;
    const std::size_t length = text.size < cap - 1 ? text.size : cap - 1;
    std::memcpy(out, source, length);
    out[length] = 0;

}

bool callQuery(float x, float z, float* y, GameString* block, GameString* biome, bool* found)
{
    __try {
        auto* const iface = static_cast<std::uint8_t*>(g_service) + kServiceInterface;
        const auto* const vtable = *reinterpret_cast<const std::uint8_t* const*>(iface);
        const void* const buildSlot = *reinterpret_cast<const void* const*>(vtable + kInterfaceBuildSlot);
        if (buildSlot != reinterpret_cast<const void*>(g_fn.build)) {
            return false;
        }
        const auto query = *reinterpret_cast<Query const*>(vtable + kInterfaceQuerySlot);
        *found = query(iface, kMapId, x, z, y, biome, block);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void fillPayload(std::uint8_t* payload)
{
    std::memset(payload, 0, 0x40);
    std::memcpy(payload + 8, kMapId, sizeof(kMapId));
}

bool createService()
{
    if (g_service != nullptr) {
        return true;
    }
    g_handler = findHandler();
    if (g_handler == nullptr) {
        g_broken = true;
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("EditorMinimap.theResourceHandlerWasNotFoundTheMinimapStays", L"MiniMap: the resource handler was not found; the minimap stays off", "EditorMinimap: the resource handler was not found");
        }
        return false;
    }
    std::memset(g_ownerHead, 0, sizeof(g_ownerHead));
    *reinterpret_cast<void**>(g_ownerHead + 0x00) = g_ownerHead;
    *reinterpret_cast<void**>(g_ownerHead + 0x08) = g_ownerHead;
    *reinterpret_cast<void**>(g_ownerHead + 0x10) = g_ownerHead;
    g_ownerHead[kHeadNil - 1] = 1;
    g_ownerHead[kHeadNil] = 1;
    g_owner.head = g_ownerHead;

    g_playerVtable.fill(reinterpret_cast<void*>(&stubNull));
    g_playerVtable[1] = reinterpret_cast<void*>(&stubPlayer);
    g_playerStub[0] = g_playerVtable.data();
    g_hostVtable.fill(reinterpret_cast<void*>(&stubNull));
    g_hostVtable[1] = reinterpret_cast<void*>(&stubHost);
    g_hostStub[0] = g_hostVtable.data();
    g_managerVtable.fill(reinterpret_cast<void*>(&stubNull));
    g_managerVtable[1] = reinterpret_cast<void*>(&stubCreateRegion);
    g_managerVtable[3] = reinterpret_cast<void*>(&stubDestroyRegion);
    g_managerStub[0] = g_managerVtable.data();

    g_service = hooks::callGameAllocate(kServiceSize);
    if (g_service == nullptr) {
        g_broken = true;
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("EditorMinimap.couldNotAllocateTheServiceTheMinimapStaysOff", L"MiniMap: could not allocate the service; the minimap stays off", "EditorMinimap: could not allocate the service");
        }
        return false;
    }
    std::memset(g_service, 0, kServiceSize);
    unsigned long code = 0;
    if (!callCtor(&code)) {
        g_service = nullptr;
        markBroken(L"building the service", code);
        return false;
    }
    log().info(L"MiniMap: service built (handler found)");
    return true;
}

void* findPlayerDtor(void* player)
{
    __try {
        const auto vtable = *reinterpret_cast<const std::uintptr_t*>(player);
        const auto* const slots = reinterpret_cast<const std::uint8_t* const*>(vtable);
        for (int slot = 0; slot < kDtorSearchSlots; ++slot) {
            const std::uint8_t* const code = slots[slot];
            if (!memory::inGameModule(code)) {
                continue;
            }
            for (int at = 0; at < kDtorSearchBytes; ++at) {
                if ((code[at] & 0xFB) == 0x48 && code[at + 1] == 0x8D && (code[at + 2] & 0xC7) == 0x05) {
                    std::int32_t disp = 0;
                    std::memcpy(&disp, code + at + 3, sizeof(disp));
                    if (reinterpret_cast<std::uintptr_t>(code + at + 7) + disp == vtable) {
                        return const_cast<std::uint8_t*>(code);
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return nullptr;
}

bool hookPlayerDtor(void* player)
{
    if (g_dtorHooked) {
        return true;
    }
    void* const destructor = findPlayerDtor(player);
    auto& hooks = HookManager::instance();
    if (destructor == nullptr
        || !hooks.create(destructor, reinterpret_cast<void*>(&detourPlayerDtor), reinterpret_cast<void**>(&g_playerDtor), L"MiniMapPlayerDtor")
        || !hooks.applyQueued()) {
        g_broken = true;
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("EditorMinimap.thePlayerDestructorWasNotFoundTheMinimapStays", L"MiniMap: the player destructor was not found; the minimap stays off", "EditorMinimap: the player destructor was not found");
        }
        return false;
    }
    g_dtorHooked = true;
    return true;
}

}

bool prepare(Scanner& scanner, HookManager& hooks)
{
    const auto address = [&scanner](Target target) { return scanner.address(target); };
    const std::byte* const ctor = address(Target::MiniMapServiceCtor);
    const std::byte* const tick = address(Target::MiniMapServiceTick);
    const std::byte* const active = address(Target::MiniMapServiceActive);
    const std::byte* const mapSize = address(Target::MiniMapServiceMapSize);
    const std::byte* const yLevel = address(Target::MiniMapServiceYLevel);
    const std::byte* const visible = address(Target::MiniMapServiceVisible);
    const std::byte* const build = address(Target::MiniMapServiceBuild);
    const std::byte* const registerImage = address(Target::MiniMapHandlerRegister);
    const std::byte* const update = address(Target::MiniMapHandlerUpdate);
    const std::byte* const factory = address(Target::MiniMapHandlerFactorySite);
    std::byte* const addService = address(Target::MiniMapAddService);
    std::byte* const playerService = address(Target::MiniMapPlayerService);
    std::byte* const regionHost = address(Target::MiniMapRegionHost);
    std::byte* const regionManager = address(Target::MiniMapRegionManager);
    std::byte* const providerGet = address(Target::MiniMapProviderGet);
    const std::byte* const regionCtor = address(Target::MiniMapRegionCtor);
    const std::byte* const regionBlock = address(Target::MiniMapRegionBlockSite);
    if (ctor == nullptr || tick == nullptr || active == nullptr || mapSize == nullptr || yLevel == nullptr
        || visible == nullptr || build == nullptr || registerImage == nullptr || update == nullptr
        || factory == nullptr || addService == nullptr || playerService == nullptr || regionHost == nullptr
        || regionManager == nullptr || providerGet == nullptr || regionCtor == nullptr || regionBlock == nullptr) {
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("EditorMinimap.nOTUsableSomeOfTheEditorMinimapFunctionsWere", L"MiniMap: NOT usable (some of the editor minimap functions were not found)", "EditorMinimap: NOT usable");
        }
        return false;
    }
    if (const wchar_t* const line = GetCommandLineW(); line != nullptr && wcsstr(line, L"Editor=true") != nullptr) {
        log().info(L"MiniMap: off because the game was started in editor mode");
        return false;
    }
    g_fn.ctor = reinterpret_cast<Ctor>(const_cast<std::byte*>(ctor));
    g_fn.tick = reinterpret_cast<Tick>(const_cast<std::byte*>(tick));
    g_fn.active = reinterpret_cast<Handler>(const_cast<std::byte*>(active));
    g_fn.mapSize = reinterpret_cast<Handler>(const_cast<std::byte*>(mapSize));
    g_fn.yLevel = reinterpret_cast<Handler>(const_cast<std::byte*>(yLevel));
    g_fn.visible = reinterpret_cast<Visible>(const_cast<std::byte*>(visible));
    g_fn.build = reinterpret_cast<Build>(const_cast<std::byte*>(build));
    g_fn.registerImage = reinterpret_cast<Register>(const_cast<std::byte*>(registerImage));
    g_fn.update = reinterpret_cast<Update>(const_cast<std::byte*>(update));
    if (const std::byte* const site = address(Target::MiniMapBlockColorSite); site != nullptr) {
        g_fn.blockColor = reinterpret_cast<BlockColorGet>(memory::ripTarget(site, kBlockColorCall));
        g_fn.tint = reinterpret_cast<TintGet>(memory::ripTarget(site, kTintCall));
    }
    if (const std::byte* const site = address(Target::MiniMapSkipBlockSite); site != nullptr) {
        g_fn.skipFirst = static_cast<const std::uint64_t*>(memory::ripTarget(site, kSkipFirst));
        g_fn.skipSecond = static_cast<const std::uint64_t*>(memory::ripTarget(site, kSkipSecond));
    }
    if (const std::byte* const regionUpdate = address(Target::MiniMapRegionUpdate); regionUpdate != nullptr) {
        g_fn.regionUpdate = reinterpret_cast<RegionUpdate>(const_cast<std::byte*>(regionUpdate));
    } else {
        notice::failOnce("MiniMap.regionUpdate", L"MiniMap: region update unavailable; minimap preparation stopped", "MiniMap stopped: region updates are unavailable");
        return false;
    }
    g_fn.record = reinterpret_cast<RecordGet>(memory::ripTarget(mapSize, kMapSizeRecordCallDisp));
    if (unsigned char code[8]{}; memory::copyGuarded(build + kBuildStateCall, code, sizeof(code)) && code[0] == 0xE8
        && code[5] == 0x90 && code[6] == 0x49) {
        g_fn.state = reinterpret_cast<StateGet>(memory::ripTarget(build, kBuildStateCall + 1));
    }
    if (g_fn.record == nullptr || g_fn.state == nullptr) {
        notice::failOnce("MiniMap.state", L"MiniMap: map record or dimension state unavailable; minimap preparation stopped", "MiniMap stopped: map dimension state is unavailable");
        return false;
    }
    g_fn.regionCtor = reinterpret_cast<RegionCtor>(const_cast<std::byte*>(regionCtor));
    g_fn.regionBlockVtable = memory::ripTarget(regionBlock, kRegionBlockDisp);
    g_fn.uploaderVtable = reinterpret_cast<std::uintptr_t>(memory::ripTarget(factory, kFactoryUploaderDisp));
    g_fn.handlerVtable = reinterpret_cast<std::uintptr_t>(memory::ripTarget(factory, kFactoryHandlerDisp));

    bool ok = hooks.create(addService, reinterpret_cast<void*>(&detourAddService), reinterpret_cast<void**>(&g_addService), L"MiniMapAddService");
    ok = hooks.create(playerService, reinterpret_cast<void*>(&detourPlayerService), reinterpret_cast<void**>(&g_playerService), L"MiniMapPlayerService") && ok;
    ok = hooks.create(regionHost, reinterpret_cast<void*>(&detourRegionHost), reinterpret_cast<void**>(&g_regionHost), L"MiniMapRegionHost") && ok;
    ok = hooks.create(regionManager, reinterpret_cast<void*>(&detourRegionManager), reinterpret_cast<void**>(&g_regionManager), L"MiniMapRegionManager") && ok;
    ok = hooks.create(providerGet, reinterpret_cast<void*>(&detourProviderGet), reinterpret_cast<void**>(&g_providerGet), L"MiniMapProviderGet") && ok;
    const std::byte* const scanSite = address(Target::MiniMapScanChunkSite);
    void* const chunkReady = scanSite != nullptr ? const_cast<void*>(memory::ripTarget(scanSite, kScanReadyCall)) : nullptr;
    g_queueEmplace = scanSite != nullptr ? reinterpret_cast<QueueEmplace>(const_cast<void*>(memory::ripTarget(scanSite, kScanEmplaceCall))) : nullptr;
    if (chunkReady == nullptr || g_queueEmplace == nullptr || !readyLayoutMatches(chunkReady)
        || !hooks.create(chunkReady, reinterpret_cast<void*>(&detourChunkReady), reinterpret_cast<void**>(&g_chunkReady), L"MiniMapChunkReady")) {
        g_chunkReady = nullptr;
        notice::failOnce("MiniMap.chunkReady", L"MiniMap: the scan's chunk-ready check is unavailable; chunks that arrive late on servers may stay white",
                         "MiniMap: late chunks may stay white");
    }
    if (!ok) {
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("EditorMinimap.nOTUsableAHookCouldNotBeCreated", L"MiniMap: NOT usable (a hook could not be created)", "EditorMinimap: NOT usable");
        }
        return false;
    }
    g_ready = true;
    return true;
}

bool ready()
{
    return g_ready && !g_broken;
}

bool running()
{
    return g_needsCleanup.load(std::memory_order_acquire);
}

void* boundPlayer()
{
    return g_player;
}

bool start(void* player, int blocks, int yLevel)
{
    std::scoped_lock lock(g_mutex);
    if (!ready() || g_running || player == nullptr) {
        return false;
    }
    if (!createService()) {
        return false;
    }
    if (!hookPlayerDtor(player)) {
        return false;
    }
    g_player = player;
    g_providerOn = true;
    g_running = true;
    g_needsCleanup.store(true, std::memory_order_release);

    alignas(16) std::uint8_t payload[0x40];
    fillPayload(payload);
    const std::int32_t size[2] = {blocks, blocks};
    std::memcpy(payload + 0x18, size, sizeof(size));
    unsigned long code = 0;
    bool ok = callHandler(g_fn.mapSize, payload, &code);
    if (ok) {
        fillPayload(payload);
        std::memcpy(payload + 0x18, &yLevel, sizeof(yLevel));
        ok = callHandler(g_fn.yLevel, payload, &code);
    }
    if (ok) {
        fillPayload(payload);
        payload[0x18] = 1;
        ok = callHandler(g_fn.active, payload, &code);
    }
    ok = ok && callStart(&code);
    if (!ok) {
        markBroken(L"starting the map", code);
        stop();
        return false;
    }
    if (!widenKeptArea()) {
        stop();
        notice::failOnce("MiniMap.keepArea", L"MiniMap: kept area could not be widened; minimap start stopped", "MiniMap stopped: its kept area could not be widened");
        return false;
    }
    return true;
}

void stop()
{
    std::scoped_lock lock(g_mutex);
    if (!g_running) {
        return;
    }
    g_running = false;
    g_held.clear();
    g_scannedEarly.clear();
    g_scanOrder.clear();
    alignas(16) std::uint8_t payload[0x40];
    fillPayload(payload);
    payload[0x19] = 1;
    unsigned long code = 0;
    if (!callHandler(g_fn.active, payload, &code)) {
        Client::instance().markUnsafeToUnload();
        markBroken(L"stopping the map", code);
    }
    g_providerOn = false;
    if (!callUpdate(&code)) {
        Client::instance().markUnsafeToUnload();
        markBroken(L"cleaning up the map image", code);
    }
    g_player = nullptr;
    g_needsCleanup.store(false, std::memory_order_release);
}

bool tick(const float* position, bool rebuild)
{
    std::scoped_lock lock(g_mutex);
    if (!g_running) {
        return false;
    }
    unsigned long code = 0;
    if (!callTick(position, rebuild, &code)) {
        markBroken(L"updating the map", code);
        stop();
        return false;
    }
    return true;
}

bool setSize(int blocks)
{
    std::scoped_lock lock(g_mutex);
    if (!g_running) {
        return false;
    }
    alignas(16) std::uint8_t payload[0x40];
    fillPayload(payload);
    const std::int32_t size[2] = {blocks, blocks};
    std::memcpy(payload + 0x18, size, sizeof(size));
    unsigned long code = 0;
    if (!callHandler(g_fn.mapSize, payload, &code)) {
        markBroken(L"changing the map size", code);
        return false;
    }
    return true;
}

bool setYLevel(int yLevel)
{
    std::scoped_lock lock(g_mutex);
    if (!g_running) {
        return false;
    }
    alignas(16) std::uint8_t payload[0x40];
    fillPayload(payload);
    std::memcpy(payload + 0x18, &yLevel, sizeof(yLevel));
    unsigned long code = 0;
    if (!callHandler(g_fn.yLevel, payload, &code)) {
        markBroken(L"changing the map height", code);
        return false;
    }
    return true;
}

bool buildWindow(const float* center, int width, int height, const std::uint8_t* header)
{
    std::scoped_lock lock(g_mutex);
    if (!g_running || g_fn.record == nullptr) {
        return false;
    }
    unsigned long code = 0;
    if (!callBuildWindow(center, width, height, header, &code)) {
        markBroken(L"building the big map", code);
        stop();
        return false;
    }
    return true;
}

bool queryPosition(float x, float z, PositionInfo& out)
{
    std::scoped_lock lock(g_mutex);
    if (!g_running) {
        return false;
    }
    GameString block;
    GameString biome;
    initGameString(block);
    initGameString(biome);
    bool found = false;
    const bool called = callQuery(x, z, &out.y, &block, &biome, &found);
    if (called) {
        takeGameString(block, out.block, sizeof(out.block));
        takeGameString(biome, out.biome, sizeof(out.biome));
    }
    const bool blockReleased = block.capacity < 16 || gamestring::release(&block);
    const bool biomeReleased = biome.capacity < 16 || gamestring::release(&biome);
    if (!called || !blockReleased || !biomeReleased) {
        static std::atomic_bool told{false};
        if (!told.exchange(true)) notice::failOnce("MiniMap.positionQuery", L"MiniMap: position query failed or interface slot mismatched; position information omitted", "MiniMap position information stopped: the query is unavailable");
    }
    return called && found && blockReleased && biomeReleased;
}

namespace {

struct SavedBlock {
    float rgba[4] = {};
    TintCallback tint = nullptr;
};
std::unordered_map<std::uint32_t, SavedBlock> g_savedBlocks;
std::vector<std::uint32_t> g_savedSkip;
std::vector<const void*> g_savedBiomes;
bool g_savedReady = false;

std::uint64_t hashWord(std::uint32_t word)
{
    std::uint64_t hash = 0xCBF29CE484222325ull;
    for (int i = 0; i < 4; ++i) {
        hash = (hash ^ ((word >> (i * 8)) & 0xFF)) * 0x100000001B3ull;
    }
    return hash + 0x9E3779B9ull;
}

std::uint64_t hashChunk(std::int32_t x, std::int32_t z)
{
    const std::uint64_t first = hashWord(static_cast<std::uint32_t>(x));
    return first ^ (hashWord(static_cast<std::uint32_t>(z)) + (first << 6) + (first >> 2));
}

template <typename T>
T& field(void* base, std::size_t offset)
{
    return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(base) + offset);
}

void* findNode(void* state, std::uint64_t hash, std::uint64_t key)
{
    auto* const head = field<void*>(state, kStateHead);
    auto** const buckets = field<void**>(state, kStateBuckets);
    const std::uint64_t bucket = hash & field<std::uint64_t>(state, kStateMask);
    void* const first = buckets[bucket * 2];
    void* node = buckets[bucket * 2 + 1];
    if (node == head) {
        return nullptr;
    }
    for (;;) {
        if (field<std::uint64_t>(node, kNodeKey) == key) {
            return node;
        }
        if (node == first) {
            return nullptr;
        }
        node = field<void*>(node, kNodePrev);
    }
}

void linkNode(void* state, void* node, std::uint64_t hash)
{
    auto* const head = field<void*>(state, kStateHead);
    auto** const buckets = field<void**>(state, kStateBuckets);
    const std::uint64_t bucket = hash & field<std::uint64_t>(state, kStateMask);
    void*& low = buckets[bucket * 2];
    void*& high = buckets[bucket * 2 + 1];
    void* const before = low == head ? head : field<void*>(high, kNodeNext);
    void* const after = field<void*>(before, kNodePrev);
    field<void*>(node, kNodeNext) = before;
    field<void*>(node, kNodePrev) = after;
    field<void*>(after, kNodeNext) = node;
    field<void*>(before, kNodePrev) = node;
    if (low == head) {
        low = node;
    }
    high = node;
}

void* allocateBig(std::size_t bytes)
{
    auto* const raw = static_cast<std::uint8_t*>(hooks::callGameAllocate(bytes + kBigAllocateExtra));
    if (raw == nullptr) {
        return nullptr;
    }
    auto* const aligned = reinterpret_cast<std::uint8_t*>((reinterpret_cast<std::uintptr_t>(raw) + kBigAllocateExtra) & ~std::uintptr_t{0x1F});
    reinterpret_cast<void**>(aligned)[-1] = raw;
    return aligned;
}

bool growBuckets(void* state)
{
    const std::uint64_t oldCount = field<std::uint64_t>(state, kStateBucketCount);
    const std::uint64_t newCount = oldCount < 512 ? oldCount * 8 : oldCount * 2;
    const std::size_t bytes = static_cast<std::size_t>(newCount) * 2 * sizeof(void*);
    void** const fresh = static_cast<void**>(bytes >= kBigAllocateThreshold ? allocateBig(bytes) : hooks::callGameAllocate(bytes));
    if (fresh == nullptr) {
        return false;
    }
    auto* const head = field<void*>(state, kStateHead);
    std::vector<void*> nodes;
    nodes.reserve(field<std::uint64_t>(state, kStateSize));
    for (void* node = field<void*>(head, kNodeNext); node != head; node = field<void*>(node, kNodeNext)) {
        nodes.push_back(node);
    }
    void** const old = field<void**>(state, kStateBuckets);
    const std::size_t oldBytes = static_cast<std::size_t>(field<std::uint8_t*>(state, kStateBucketsCap) - reinterpret_cast<std::uint8_t*>(old));
    for (std::uint64_t i = 0; i < newCount * 2; ++i) {
        fresh[i] = head;
    }
    field<void**>(state, kStateBuckets) = fresh;
    field<std::uint8_t*>(state, kStateBucketsEnd) = reinterpret_cast<std::uint8_t*>(fresh) + bytes;
    field<std::uint8_t*>(state, kStateBucketsCap) = reinterpret_cast<std::uint8_t*>(fresh) + bytes;
    field<std::uint64_t>(state, kStateMask) = newCount - 1;
    field<std::uint64_t>(state, kStateBucketCount) = newCount;
    field<void*>(head, kNodeNext) = head;
    field<void*>(head, kNodePrev) = head;
    for (void* const node : nodes) {
        const std::uint64_t key = field<std::uint64_t>(node, kNodeKey);
        linkNode(state, node, hashChunk(static_cast<std::int32_t>(key & 0xFFFFFFFF), static_cast<std::int32_t>(key >> 32)));
    }
    if (old != nullptr) {
        hooks::callGameFree(oldBytes >= kBigAllocateThreshold ? reinterpret_cast<void**>(old)[-1] : old);
    }
    return true;
}

bool insertGuarded(std::int32_t x, std::int32_t z, const float (*cells)[4])
{
    __try {
        void* const state = g_fn.state(g_service, kMapId);
        const std::uint64_t hash = hashChunk(x, z);
        const std::uint64_t key = chunkKey(x, z);
        if (findNode(state, hash, key) != nullptr) {
            return true;
        }
        const auto size = field<std::uint64_t>(state, kStateSize);
        if (static_cast<float>(size + 1) / static_cast<float>(field<std::uint64_t>(state, kStateBucketCount))
                > field<float>(state, kStateMaxLoad)
            && !growBuckets(state)) {
            return false;
        }
        void* const node = allocateBig(kNodeAllocate - kBigAllocateExtra);
        if (node == nullptr) {
            return false;
        }
        field<std::uint64_t>(node, kNodeKey) = key;
        std::memcpy(static_cast<std::uint8_t*>(node) + kNodeCells, cells, kCellsBytes);
        linkNode(state, node, hash);
        field<std::uint64_t>(state, kStateSize) = size + 1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool hasGuarded(std::int32_t x, std::int32_t z, bool* found)
{
    __try {
        *found = findNode(g_fn.state(g_service, kMapId), hashChunk(x, z), chunkKey(x, z)) != nullptr;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool keysGuarded(std::uint64_t* out, std::size_t capacity, std::size_t* count)
{
    *count = 0;
    __try {
        void* const state = g_fn.state(g_service, kMapId);
        void* const head = field<void*>(state, kStateHead);
        std::size_t used = 0;
        for (void* node = field<void*>(head, kNodeNext); node != head && used < capacity; node = field<void*>(node, kNodeNext)) {
            out[used++] = field<std::uint64_t>(node, kNodeKey);
        }
        *count = used;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool copyGuarded(std::int32_t x, std::int32_t z, float (*cells)[4], bool* found)
{
    __try {
        void* const node = findNode(g_fn.state(g_service, kMapId), hashChunk(x, z), chunkKey(x, z));
        *found = node != nullptr;
        if (node != nullptr) {
            std::memcpy(cells, static_cast<const std::uint8_t*>(node) + kNodeCells, kCellsBytes);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::size_t keptGuarded()
{
    __try {
        return field<std::uint64_t>(g_fn.state(g_service, kMapId), kStateSize);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void setKeepGuarded(std::int32_t chunks)
{
    __try {
        field<std::int32_t>(g_fn.record(g_service, kMapId), kRecordKeepChunks) = chunks;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool readBlockColor(const void* block, void* region, const std::int32_t* position, SavedBlock& out, bool* skip)
{
    __try {
        const void* const legacy = *reinterpret_cast<const void* const*>(static_cast<const std::uint8_t*>(block) + kBlockLegacy);
        const std::uint64_t type = *reinterpret_cast<const std::uint64_t*>(static_cast<const std::uint8_t*>(legacy) + kLegacyTypeId);
        *skip = type == *g_fn.skipFirst || type == *g_fn.skipSecond;
        if (*skip) {
            return true;
        }
        if (const float* const color = g_fn.blockColor(block); color != nullptr) {
            std::memcpy(out.rgba, color, sizeof(out.rgba));
            const std::uint8_t tintType = *(reinterpret_cast<const std::uint8_t*>(color) + kColorTint);
            if (tintType != 0) {
                if (g_fn.tint == nullptr) return false;
                void* const provider = g_fn.tint(tintType);
                const void* const callback = provider != nullptr
                    ? *reinterpret_cast<const void* const*>(static_cast<const std::uint8_t*>(provider) + kTintCallback)
                    : nullptr;
                if (memory::inGameModule(callback)) {
                    out.tint = reinterpret_cast<TintCallback>(const_cast<void*>(callback));
                } else return false;
            }
            return true;
        }
        const auto* const vtable = *reinterpret_cast<const std::uint8_t* const*>(legacy);
        const auto get = *reinterpret_cast<LegacyMapColor const*>(vtable + kLegacyMapColorSlot);
        get(legacy, out.rgba, region, position, block);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

const void* readPointerChecked(const void* at)
{
    const void* value = nullptr;
    return memory::isReadable(at, sizeof(value)) && memory::copyGuarded(at, &value, sizeof(value)) ? value : nullptr;
}

bool readBiomeList(const void* registry, const void* known, std::vector<const void*>& out)
{
    const auto* const bytes = static_cast<const std::uint8_t*>(registry);
    const auto* const begin = static_cast<const void* const*>(readPointerChecked(bytes + kRegistryBiomes));
    const auto* const end = static_cast<const void* const*>(readPointerChecked(bytes + kRegistryBiomes + 8));
    if (!memory::plausiblePointer(begin) || end <= begin || end - begin < 8 || end - begin > 4096
        || !memory::isReadable(begin, static_cast<std::size_t>(end - begin) * sizeof(void*))) {
        return false;
    }
    std::vector<const void*> list(static_cast<std::size_t>(end - begin));
    if (!memory::copyGuarded(begin, list.data(), list.size() * sizeof(void*))
        || std::find(list.begin(), list.end(), known) == list.end()) {
        return false;
    }
    out = std::move(list);
    return true;
}

bool findBiomeList(const void* level, const void* known, std::vector<const void*>& out)
{
    const void* const holder = readPointerChecked(static_cast<const std::uint8_t*>(level) + kLevelBiomeRegistry);
    const void* const registry = memory::plausiblePointer(holder) ? readPointerChecked(holder) : nullptr;
    return memory::plausiblePointer(registry) && readBiomeList(registry, known, out);
}

std::uint16_t biomeId(const void* biome)
{
    std::uint16_t id = 0;
    chunkmem::biomeNetworkId(biome, id);
    return id;
}

const void* biomeById(std::uint16_t id)
{
    const auto at = std::lower_bound(g_savedBiomes.begin(), g_savedBiomes.end(), id,
                                     [](const void* biome, std::uint16_t wanted) { return biomeId(biome) < wanted; });
    return at != g_savedBiomes.end() && biomeId(*at) == id ? *at : nullptr;
}

bool tintGuarded(TintCallback tint, const void* biome, const std::int32_t* position, std::uint32_t* out)
{
    __try {
        *out = tint(biome, position);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}

bool hasChunk(int chunkX, int chunkZ)
{
    std::scoped_lock lock(g_mutex);
    bool found = false;
    return g_running && g_fn.state != nullptr && hasGuarded(chunkX, chunkZ, &found) && found;
}

std::size_t keptChunks()
{
    std::scoped_lock lock(g_mutex);
    return g_running && g_fn.state != nullptr ? keptGuarded() : 0;
}

bool chunkKeys(std::vector<std::uint64_t>& out)
{
    std::scoped_lock lock(g_mutex);
    out.clear();
    if (!g_running || g_fn.state == nullptr) {
        return false;
    }
    out.resize(keptGuarded() + 64);
    std::size_t count = 0;
    const bool ok = keysGuarded(out.data(), out.size(), &count);
    out.resize(count);
    return ok;
}

bool copyChunk(int chunkX, int chunkZ, float (*cells)[4])
{
    std::scoped_lock lock(g_mutex);
    bool found = false;
    return g_running && g_fn.state != nullptr && copyGuarded(chunkX, chunkZ, cells, &found) && found;
}

bool insertChunk(int chunkX, int chunkZ, const float (*cells)[4])
{
    std::scoped_lock lock(g_mutex);
    return g_running && g_fn.state != nullptr && insertGuarded(chunkX, chunkZ, cells);
}

void setKeepChunks(int chunks)
{
    std::scoped_lock lock(g_mutex);
    if (g_running && g_fn.record != nullptr && chunks != g_keepChunks) {
        g_keepChunks = chunks;
        setKeepGuarded(chunks);
    }
}

int defaultKeepChunks()
{
    return kKeepChunks;
}

void requestTrim()
{
    std::scoped_lock lock(g_mutex);
    g_trimRequested = true;
}

bool buildSavedColors(void* region, const float* position, void* level)
{
    g_savedReady = false;
    g_savedBlocks.clear();
    g_savedSkip.clear();
    g_savedBiomes.clear();
    if (g_fn.blockColor == nullptr || g_fn.skipFirst == nullptr || g_fn.skipSecond == nullptr
        || !bot::gamecodec::blockNetworkIdAvailable()) {
        notice::failOnce("MiniMap.savedColors", L"MiniMap: the block colors could not be found; saved terrain is not drawn on the big map",
                         "MiniMap: saved terrain cannot be drawn on the big map");
        return false;
    }
    const std::int32_t feet[3] = {static_cast<std::int32_t>(std::floor(position[0])), static_cast<std::int32_t>(std::floor(position[1])),
                                  static_cast<std::int32_t>(std::floor(position[2]))};
    void* const chunk = chunkmem::gridChunkAt(region, feet[0], feet[2]);
    const void* const here = chunk != nullptr ? chunkmem::biomeAt(chunk, feet[0], feet[1], feet[2]) : nullptr;
    if (here == nullptr) {
        return false;
    }
    if (!findBiomeList(level, here, g_savedBiomes)) {
        notice::failOnce("MiniMap.biomes", L"MiniMap: the biome list was not found; saved terrain is not drawn on the big map",
                         "MiniMap: saved terrain cannot be drawn on the big map");
        return false;
    }
    log().info(L"MiniMap: {} biomes", g_savedBiomes.size());
    std::vector<const void*> states;
    if (!blocks::allStates(states)) {
        notice::failOnce("MiniMap.blockStates", L"MiniMap: block states unavailable; saved terrain colors stopped", "MiniMap saved terrain stopped: block states are unavailable");
        return false;
    }
    std::size_t failed = 0;
    for (const void* const state : states) {
        SavedBlock color;
        bool skip = false;
        if (!readBlockColor(state, region, feet, color, &skip)) {
            ++failed;
            continue;
        }
        const std::uint32_t id = bot::gamecodec::blockNetworkId(state);
        if (skip) {
            g_savedSkip.push_back(id);
        } else {
            g_savedBlocks.emplace(id, color);
        }
    }
    std::sort(g_savedSkip.begin(), g_savedSkip.end());
    log().info(L"MiniMap: block colors ready ({} states, {} skipped, {} failed)", g_savedBlocks.size(), g_savedSkip.size(), failed);
    g_savedReady = !g_savedBlocks.empty() && !g_savedSkip.empty();
    return g_savedReady;
}

void clearSavedColors()
{
    g_savedReady = false;
    g_savedBlocks.clear();
    g_savedSkip.clear();
    g_savedBiomes.clear();
}

bool savedColorsReady()
{
    return g_savedReady;
}

const std::vector<std::uint32_t>& savedSkipIds()
{
    return g_savedSkip;
}

bool savedColor(std::uint32_t block, std::uint16_t biome, int x, int y, int z, float* rgba)
{
    const auto found = g_savedBlocks.find(block);
    if (found == g_savedBlocks.end()) {
        return false;
    }
    if (found->second.tint == nullptr) {
        std::memcpy(rgba, found->second.rgba, sizeof(found->second.rgba));
        return true;
    }
    const void* const at = biomeById(biome);
    const std::int32_t position[3] = {x, y, z};
    std::uint32_t tint = 0;
    if (at == nullptr || !tintGuarded(found->second.tint, at, position, &tint)) {
        static std::atomic_bool told{false};
        if (!told.exchange(true))
            notice::failOnce("MiniMap.tint", std::format(L"MiniMap: no tint for saved block {} in biome {}; those cells stay black", block, biome),
                             "MiniMap: some saved terrain cannot be colored");
        return false;
    }
    std::memcpy(rgba, found->second.rgba, sizeof(found->second.rgba));
    rgba[0] *= static_cast<float>((tint >> 16) & 0xFF) / 255.0f;
    rgba[1] *= static_cast<float>((tint >> 8) & 0xFF) / 255.0f;
    rgba[2] *= static_cast<float>(tint & 0xFF) / 255.0f;
    return true;
}

std::size_t textureName(char* out, std::size_t capacity)
{
    if (g_handler == nullptr || capacity == 0) {
        return 0;
    }
    __try {
        const auto handler = reinterpret_cast<std::uintptr_t>(g_handler);
        const std::uintptr_t inner = *reinterpret_cast<const std::uintptr_t*>(handler + kHandlerInner);
        const std::uintptr_t head = *reinterpret_cast<const std::uintptr_t*>(inner + kInnerList);
        const std::uintptr_t node = *reinterpret_cast<const std::uintptr_t*>(head);
        if (node == head) {
            return 0;
        }
        const std::size_t length = *reinterpret_cast<const std::size_t*>(node + kNodeNameSize);
        const std::size_t storage = *reinterpret_cast<const std::size_t*>(node + kNodeNameCapacity);
        if (length == 0 || length > capacity || length > kMaxNameLength) {
            return 0;
        }
        const char* const text = storage >= 16 ? *reinterpret_cast<const char* const*>(node + kNodeName)
                                               : reinterpret_cast<const char*>(node + kNodeName);
        std::memcpy(out, text, length);
        return length;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

}
