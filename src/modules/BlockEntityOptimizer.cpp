#include "modules/BlockEntityOptimizer.h"
#include "modules/BlockEntityOptimizerInternal.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BatchMath.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "hooks/Detours.h"
#include "hooks/HookManager.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <initializer_list>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tsukuyomi {

namespace {
using beoptimizer::findPattern;
using beoptimizer::g_freeze;
using beoptimizer::readImm32;

constexpr std::size_t kMeshSize = 0x260;
constexpr std::ptrdiff_t kMeshArrays = 0x58;
constexpr int kArrayCount = 12;
constexpr std::ptrdiff_t kArrayStride = 0x18;
constexpr int kPositionArray = 0;
constexpr int kNormalArray = 1;
constexpr int kBoneArray = 5;
constexpr std::ptrdiff_t kMeshShared[] = {0x0, 0x1b0, 0x1c0};
constexpr std::ptrdiff_t kMeshWeak = 0x40;
constexpr std::ptrdiff_t kMeshExtra = 0x248;
constexpr std::ptrdiff_t kMeshUploadedCount = 0x1d0, kMeshUploaded = 0x1d4;
constexpr std::size_t kHolderSize = 0x538;
constexpr std::ptrdiff_t kHolderMesh = 0x20;
constexpr std::ptrdiff_t kHolderMesh2 = 0x280;
constexpr std::ptrdiff_t kHolderBones = 0x4e0;
constexpr std::ptrdiff_t kHolderBonesPrev = 0x4f8;
constexpr std::ptrdiff_t kHolderBounds = 0x510;
constexpr std::ptrdiff_t kCtxStack = 0x18;
constexpr std::ptrdiff_t kDequeMap = 0x48, kDequeMapSize = 0x50, kDequeOffset = 0x58, kDequeSize = 0x60;

constexpr std::size_t kMaxBones = 64;
constexpr std::size_t kMaxBatchVertices = 60000;
constexpr std::size_t kMaxRebuildVerticesPerPass = 120000;
constexpr int kCellShift = 3;
constexpr int kMissingGracePasses = 30;
constexpr int kUnseenPasses = 1800;
constexpr int kPrunePasses = 300;
constexpr std::uint64_t kDestroyDelayPasses = 8;
constexpr std::uint64_t kVerifyEvery = 8;

using MeshAssignFn = void*(__fastcall*)(void* dst, const void* src);
using MeshDtorFn = void(__fastcall*)(void* mesh);
using InsertFn = void(__fastcall*)(void*, void*, void*, void*, void*, void*, void*, void*, void*, void*, void*, void*);
using DispatchFn = void(__fastcall*)(void*, void*, void*, void*, void*, void*, void*, void*, void*, void*);
using PositionFn = const int*(__fastcall*)(void* actor);
using CopyConstantsFn = void*(__fastcall*)(void* dst, void* ctx);
constexpr std::size_t kConstantsSize = 0x400;
constexpr std::size_t kConstantsHashed = 0x90;
using DrawFn = void*(__fastcall*)(void*, void*, void*, void*, void*, void*, void*, void*, void*, void*, void*, void*);

MeshAssignFn g_meshAssign = nullptr;
MeshDtorFn g_meshDtor = nullptr;
InsertFn g_insert = nullptr;
CopyConstantsFn g_copyConstants = nullptr;
DrawFn g_anyInsert = nullptr;
DrawFn g_meshRender = nullptr;
DrawFn g_renderImmediately = nullptr;
DispatchFn g_dispatch = nullptr;
std::ptrdiff_t g_positionSlot = 0;
std::ptrdiff_t g_listOffset[2] = {};

std::atomic<bool> g_active{false};
std::ptrdiff_t g_cameraXY = 0, g_cameraZ = 0;
float g_camera[3] = {};
bool g_cameraKnown = false;
using FrustumFn = bool(__fastcall*)(const void* frustum, const float* min, const float* max);
using RangeFn = bool(__fastcall*)(void* actor, const float* point);
using AabbFn = const float*(__fastcall*)(void* actor);
constexpr std::size_t kFrustumSize = 0x60;
FrustumFn g_frustumFn = nullptr;
std::ptrdiff_t g_frustumOffset = 0;
std::ptrdiff_t g_rangePointOffset = 0;
std::ptrdiff_t g_rangeSlot = 0;
std::ptrdiff_t g_aabbSlot = 0;
bool g_viewTests = false;
std::atomic<bool> g_capture{false};
std::atomic<bool> g_skipRenders{false};

struct Template {
    std::uint64_t generation = 0;
    std::uint32_t vertices = 0;
    std::array<std::uint32_t, kArrayCount> stride{};
    std::array<std::vector<std::byte>, kArrayCount> data;
    std::array<std::byte, kMeshSize> raw{};
    std::vector<std::byte> extra;
    void* weakCtrl = nullptr;
};

struct Observation {
    void* actor = nullptr;
    const void* holder = nullptr;
    std::uint64_t constants = 0;
    std::array<int, 3> pos{};
    std::array<float, 16> world{};
    std::vector<float> bones;
    std::array<float, 6> box{};
    bool hasBox = false;
};

enum class MemberView : std::uint8_t {
    Listed,
    Culled,
    Hidden,
    Lost,
};

struct Member {
    void* actor = nullptr;
    std::array<int, 3> pos{};
    std::array<float, 16> rel{};
    std::vector<float> bones;
    std::array<float, 6> box{};
    bool hasBox = false;
    bool changed = false;
    MemberView view = MemberView::Listed;
    std::vector<float> pending;
    bool hasPending = false;
};

struct Batch {
    std::uint64_t generation = 0;
    std::uint64_t base = 0;
    std::uint64_t constants = 0;
    const void* source = nullptr;
    std::vector<Member> members;
    void* leader = nullptr;
    void* drawer = nullptr;
    std::array<float, 16> leaderWorld{};
    bool leaderSeen = false;
    std::array<float, 16> builtWorld{};
    float builtCamera[3] = {};
    bool builtCameraKnown = false;
    std::byte* holder = nullptr;
    std::uint32_t vertices = 0;
    bool dirty = false;
    bool active = false;
    bool classified = false;
    bool missing = false;
    bool hidden = false;
    int missingPasses = 0;
    int unseenPasses = 0;
    std::array<int, 3> lo{}, hi{};
    std::array<float, 6> box{};
    std::array<float, 6> drawerBox{};
    std::array<int, 3> drawerPos{};
    bool drawerBoxKnown = false;
};

std::size_t mixPointer(const void* p)
{
    std::uint64_t x = reinterpret_cast<std::uintptr_t>(p);
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return static_cast<std::size_t>(x);
}

class PtrSet {
public:
    void assign(const std::vector<void*>& items)
    {
        std::size_t capacity = 64;
        while (capacity < items.size() * 2) capacity <<= 1;
        m_slots.assign(capacity, nullptr);
        m_mask = capacity - 1;
        for (void* const p : items) {
            if (p == nullptr) continue;
            std::size_t i = mixPointer(p) & m_mask;
            while (m_slots[i] != nullptr && m_slots[i] != p) i = (i + 1) & m_mask;
            m_slots[i] = p;
        }
    }
    bool contains(const void* p) const
    {
        if (m_slots.empty() || p == nullptr) return false;
        for (std::size_t i = mixPointer(p) & m_mask; m_slots[i] != nullptr; i = (i + 1) & m_mask) {
            if (m_slots[i] == p) return true;
        }
        return false;
    }
    void clear()
    {
        m_slots.clear();
        m_mask = 0;
    }

private:
    std::vector<void*> m_slots;
    std::size_t m_mask = 0;
};

struct ActorInfo {
    std::uint32_t parts = 0;
    bool onlyModel = false;
    std::uint8_t inlineKeys = 0;
    std::array<std::uint64_t, 4> keys{};
    std::vector<std::uint64_t> moreKeys;

    std::size_t keyCount() const { return inlineKeys + moreKeys.size(); }
    std::uint64_t key(std::size_t i) const { return i < inlineKeys ? keys[i] : moreKeys[i - inlineKeys]; }
    void addKey(std::uint64_t k)
    {
        if (inlineKeys < keys.size()) {
            keys[inlineKeys++] = k;
        } else {
            moreKeys.push_back(k);
        }
    }
    bool hasKey(std::uint64_t k) const
    {
        for (std::size_t i = 0, n = keyCount(); i < n; ++i) {
            if (key(i) == k) return true;
        }
        return false;
    }
    void removeKey(std::uint64_t k)
    {
        for (std::size_t i = 0; i < inlineKeys; ++i) {
            if (keys[i] != k) continue;
            for (std::size_t j = i + 1; j < inlineKeys; ++j) keys[j - 1] = keys[j];
            --inlineKeys;
            if (!moreKeys.empty()) {
                keys[inlineKeys++] = moreKeys.back();
                moreKeys.pop_back();
            }
            return;
        }
        if (const auto it = std::find(moreKeys.begin(), moreKeys.end(), k); it != moreKeys.end()) moreKeys.erase(it);
    }
};

class ActorTable {
public:
    ActorInfo* find(const void* actor)
    {
        if (m_slots.empty() || actor == nullptr) return nullptr;
        for (std::size_t i = mixPointer(actor) & m_mask; m_slots[i].actor != nullptr; i = (i + 1) & m_mask) {
            if (m_slots[i].actor == actor) return &m_slots[i].info;
        }
        return nullptr;
    }
    ActorInfo& get(void* actor)
    {
        if (ActorInfo* const found = find(actor)) return *found;
        if ((m_count + 1) * 2 > m_slots.size()) grow(m_slots.empty() ? 256 : m_slots.size() * 2);
        std::size_t i = mixPointer(actor) & m_mask;
        while (m_slots[i].actor != nullptr) i = (i + 1) & m_mask;
        m_slots[i].actor = actor;
        ++m_count;
        return m_slots[i].info;
    }
    template <class P>
    void keepIf(P&& keep)
    {
        ++m_generation;
        std::vector<Slot> old;
        old.swap(m_slots);
        m_count = 0;
        std::size_t kept = 0;
        for (const Slot& s : old) kept += (s.actor != nullptr && keep(s.actor, s.info)) ? 1 : 0;
        std::size_t capacity = 256;
        while (capacity < kept * 2 + 2) capacity <<= 1;
        m_slots.assign(capacity, Slot{});
        m_mask = capacity - 1;
        for (Slot& s : old) {
            if (s.actor != nullptr && keep(s.actor, s.info)) insertMoved(s);
        }
    }
    void clear()
    {
        ++m_generation;
        m_slots.clear();
        m_mask = 0;
        m_count = 0;
    }
    bool empty() const { return m_count == 0; }
    std::uint64_t generation() const { return m_generation; }

private:
    struct Slot {
        void* actor = nullptr;
        ActorInfo info;
    };
    void insertMoved(Slot& s)
    {
        std::size_t i = mixPointer(s.actor) & m_mask;
        while (m_slots[i].actor != nullptr) i = (i + 1) & m_mask;
        m_slots[i].actor = s.actor;
        m_slots[i].info = std::move(s.info);
        ++m_count;
    }
    void grow(std::size_t capacity)
    {
        ++m_generation;
        std::vector<Slot> old;
        old.swap(m_slots);
        m_slots.assign(capacity, Slot{});
        m_mask = capacity - 1;
        m_count = 0;
        for (Slot& s : old) {
            if (s.actor != nullptr) insertMoved(s);
        }
    }
    std::vector<Slot> m_slots;
    std::size_t m_mask = 0;
    std::size_t m_count = 0;
    std::uint64_t m_generation = 0;
};

class ActiveBatches {
public:
    void reset(std::size_t count)
    {
        std::size_t capacity = 16;
        while (capacity < count * 2) capacity <<= 1;
        m_slots.assign(capacity, Slot{});
        m_mask = capacity - 1;
    }
    void put(std::uint64_t key, void* leader)
    {
        std::size_t i = static_cast<std::size_t>(key * 0x9E3779B97F4A7C15ULL >> 32) & m_mask;
        while (m_slots[i].used) i = (i + 1) & m_mask;
        m_slots[i] = {key, leader, true};
    }
    bool find(std::uint64_t key, void*& leader) const
    {
        if (m_slots.empty()) return false;
        for (std::size_t i = static_cast<std::size_t>(key * 0x9E3779B97F4A7C15ULL >> 32) & m_mask; m_slots[i].used; i = (i + 1) & m_mask) {
            if (m_slots[i].key == key) {
                leader = m_slots[i].leader;
                return true;
            }
        }
        return false;
    }

private:
    struct Slot {
        std::uint64_t key = 0;
        void* leader = nullptr;
        bool used = false;
    };
    std::vector<Slot> m_slots;
    std::size_t m_mask = 0;
};

struct Pending {
    std::byte* holder;
    std::uint64_t due;
};

struct View {
    bool known = false;
    std::array<std::byte, kFrustumSize> frustum{};
    float camera[3] = {};
    float point[3] = {};
    bool operator==(const View& o) const
    {
        return known == o.known && frustum == o.frustum && std::memcmp(camera, o.camera, sizeof(camera)) == 0
               && std::memcmp(point, o.point, sizeof(point)) == 0;
    }
};

struct Touch {
    std::array<int, 3> pos{};
    bool added = false;
};
constexpr std::size_t kViewHistory = 4;

struct Side {
    std::unordered_map<std::uint64_t, std::vector<Observation>> observed, previous;
    std::unordered_map<std::uint64_t, Batch> batches;
    std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> groups;
    ActorTable actors;
    std::vector<void*> list;
    PtrSet listSet;
    std::vector<void*> scratch;
    ActiveBatches active;
    std::unordered_map<void*, std::array<int, 3>> positions;
    bool membersChanged = false;
    int pruneCountdown = 0;
    std::vector<std::uint8_t> skippable;
    std::vector<ActorInfo*> infoAt;
    std::uint64_t infoGeneration = ~0ULL;
    std::size_t cursor = 0;
    bool skippableDirty = true;
    std::uint64_t activeSignature = 0;
    std::array<View, kViewHistory> raws{};
    struct ConstantCheck {
        std::uint64_t key;
        void* actor;
        std::uint64_t constants;
    };
    std::vector<ConstantCheck> constantChecks;
};

std::uint64_t g_generation = ~0ULL;
bool g_freezeSeen = false;
std::unordered_map<const void*, Template> g_templates;
Side g_sides[2];
std::vector<Pending> g_pending;
std::uint64_t g_pass = 0;
bool g_inPass = false;
int g_side = 0;
void* g_currentActor = nullptr;
std::uint32_t g_insertsInDispatch = 0;
std::vector<std::uint64_t> g_dispatchKeys;
std::uint32_t g_otherDraws = 0;
bool g_inOurInsert = false;
DWORD g_passThread = 0;

int g_captureLogs = 0;
int g_buildLogs = 0;

using batchmath::invert;
using batchmath::mul;
using batchmath::sameFloats;

std::byte* allocateBuffer(std::size_t bytes)
{
    if (bytes == 0) return nullptr;
    if (bytes < 0x1000) return static_cast<std::byte*>(hooks::callGameAllocate(bytes));
    auto* const raw = static_cast<std::byte*>(hooks::callGameAllocate(bytes + 0x27));
    if (raw == nullptr) return nullptr;
    auto* const aligned = reinterpret_cast<std::byte*>((reinterpret_cast<std::uintptr_t>(raw) + 0x27) & ~std::uintptr_t{0x1f});
    reinterpret_cast<std::byte**>(aligned)[-1] = raw;
    return aligned;
}

void freeBuffer(std::byte* begin, std::size_t capacityBytes)
{
    if (begin == nullptr) return;
    if (capacityBytes >= 0x1000) {
        hooks::callGameFree(reinterpret_cast<std::byte**>(begin)[-1]);
    } else {
        hooks::callGameFree(begin);
    }
}

struct VectorRef {
    std::byte* begin;
    std::byte* end;
    std::byte* capacity;
};

bool readTopMatrix(void* ctx, float* out)
{
    __try {
        auto* const stack = *reinterpret_cast<std::byte**>(static_cast<std::byte*>(ctx) + kCtxStack);
        auto* const* const map = *reinterpret_cast<std::byte* const* const*>(stack + kDequeMap);
        const std::uintptr_t mapSize = *reinterpret_cast<std::uintptr_t*>(stack + kDequeMapSize);
        const std::uintptr_t offset = *reinterpret_cast<std::uintptr_t*>(stack + kDequeOffset);
        const std::uintptr_t size = *reinterpret_cast<std::uintptr_t*>(stack + kDequeSize);
        if (map == nullptr || size == 0 || mapSize == 0 || (mapSize & (mapSize - 1)) != 0) return false;
        const std::byte* const top = map[(offset + size - 1) & (mapSize - 1)];
        if (top == nullptr) return false;
        std::memcpy(out, top, 64);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool swapTopMatrix(void* ctx, const float* in, float* old)
{
    __try {
        auto* const stack = *reinterpret_cast<std::byte**>(static_cast<std::byte*>(ctx) + kCtxStack);
        auto* const* const map = *reinterpret_cast<std::byte* const* const*>(stack + kDequeMap);
        const std::uintptr_t mapSize = *reinterpret_cast<std::uintptr_t*>(stack + kDequeMapSize);
        const std::uintptr_t offset = *reinterpret_cast<std::uintptr_t*>(stack + kDequeOffset);
        const std::uintptr_t size = *reinterpret_cast<std::uintptr_t*>(stack + kDequeSize);
        if (map == nullptr || size == 0 || mapSize == 0 || (mapSize & (mapSize - 1)) != 0) return false;
        std::byte* const top = map[(offset + size - 1) & (mapSize - 1)];
        if (top == nullptr) return false;
        std::memcpy(old, top, 64);
        std::memcpy(top, in, 64);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool restoreTopMatrix(void* ctx, const float* old)
{
    float ignored[16];
    return swapTopMatrix(ctx, old, ignored);
}

bool readActorPosition(void* actor, int* out)
{
    __try {
        void* const* const table = *reinterpret_cast<void* const* const*>(actor);
        const auto position = reinterpret_cast<PositionFn>(table[g_positionSlot / 8]);
        const int* const pos = position(actor);
        if (pos == nullptr) return false;
        out[0] = pos[0];
        out[1] = pos[1];
        out[2] = pos[2];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool inFrustum(const View& view, const float* box)
{
    const float lo[3] = {box[0] - view.camera[0], box[1] - view.camera[1], box[2] - view.camera[2]};
    const float hi[3] = {box[3] - view.camera[0], box[4] - view.camera[1], box[5] - view.camera[2]};
    __try {
        return g_frustumFn(view.frustum.data(), lo, hi);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}

bool inRange(void* actor, const float* point)
{
    __try {
        void* const* const table = *reinterpret_cast<void* const* const*>(actor);
        return reinterpret_cast<RangeFn>(table[g_rangeSlot / 8])(actor, point);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}

bool readAabb(void* actor, float* out)
{
    __try {
        void* const* const table = *reinterpret_cast<void* const* const*>(actor);
        const float* const box = reinterpret_cast<AabbFn>(table[g_aabbSlot / 8])(actor);
        if (box == nullptr) return false;
        for (int i = 0; i < 6; ++i) {
            if (!std::isfinite(box[i])) return false;
            out[i] = box[i];
        }
        return out[0] <= out[3] && out[1] <= out[4] && out[2] <= out[5];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

View readView(void* renderer)
{
    View v;
    if (!g_viewTests || renderer == nullptr) return v;
    const auto* const r = static_cast<const std::byte*>(renderer);
    float xy[2] = {};
    v.known = memory::copyGuarded(r + g_frustumOffset, v.frustum.data(), kFrustumSize)
              && memory::copyGuarded(r + g_cameraXY, xy, sizeof(xy)) && memory::copyGuarded(r + g_cameraZ, &v.camera[2], sizeof(float))
              && memory::copyGuarded(r + g_rangePointOffset, v.point, sizeof(v.point));
    v.camera[0] = xy[0];
    v.camera[1] = xy[1];
    for (int i = 0; i < 3 && v.known; ++i) v.known = std::isfinite(v.camera[i]) && std::isfinite(v.point[i]);
    return v;
}

bool copyConstantsGuarded(std::byte* buffer, void* ctx)
{
    __try {
        g_copyConstants(buffer, ctx);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool constantsHash(void* ctx, std::uint64_t& out)
{
    alignas(16) std::byte buffer[kConstantsSize] = {};
    if (!copyConstantsGuarded(buffer, ctx)) return false;
    std::uint64_t h = 0xcbf29ce484222325ULL;
    for (std::size_t i = 0; i < kConstantsHashed; ++i) h = (h ^ std::to_integer<std::uint64_t>(buffer[i])) * 0x100000001b3ULL;
    out = h;
    return true;
}

bool readBones(const std::byte* holder, std::vector<float>& out)
{
    VectorRef v{};
    if (!memory::copyGuarded(holder + kHolderBones, &v, sizeof(v))) return false;
    const std::size_t bytes = static_cast<std::size_t>(v.end - v.begin);
    if (v.begin == nullptr || v.end < v.begin || bytes % 64 != 0 || bytes / 64 > kMaxBones) return false;
    out.resize(bytes / 4);
    return bytes == 0 || memory::copyGuarded(v.begin, out.data(), bytes);
}

bool readList(void* renderer, std::ptrdiff_t offset, std::vector<void*>& out)
{
    VectorRef v{};
    out.clear();
    if (renderer == nullptr || offset <= 0 || !memory::copyGuarded(static_cast<std::byte*>(renderer) + offset, &v, sizeof(v))) return false;
    const std::size_t bytes = static_cast<std::size_t>(v.end - v.begin);
    if (v.begin == nullptr || v.end < v.begin || bytes % 8 != 0 || bytes / 8 > (1u << 20)) return bytes == 0;
    out.resize(bytes / 8);
    if (!memory::copyGuarded(v.begin, out.data(), bytes)) {
        out.clear();
        return false;
    }
    return true;
}

std::uint64_t keyOf(const void* holder, const std::array<int, 3>& pos, std::uint64_t constants)
{
    std::uint64_t h = reinterpret_cast<std::uintptr_t>(holder) * 0x9E3779B97F4A7C15ULL ^ constants;
    h ^= (static_cast<std::uint64_t>(static_cast<std::uint32_t>(pos[0] >> kCellShift)) * 0x85EBCA6BULL) + (h << 6);
    h ^= (static_cast<std::uint64_t>(static_cast<std::uint32_t>(pos[1] >> kCellShift)) * 0xC2B2AE35ULL) + (h << 6);
    h ^= (static_cast<std::uint64_t>(static_cast<std::uint32_t>(pos[2] >> kCellShift)) * 0x27D4EB2FULL) + (h << 6);
    return h;
}

bool verifyNow(void* actor)
{
    return ((reinterpret_cast<std::uintptr_t>(actor) >> 4) + g_pass) % kVerifyEvery == 0;
}

void weakAdd(void* ctrl)
{
    if (ctrl != nullptr) InterlockedIncrement(reinterpret_cast<volatile LONG*>(static_cast<std::byte*>(ctrl) + 0xc));
}

void weakRelease(void* ctrl)
{
    if (ctrl == nullptr) return;
    if (InterlockedDecrement(reinterpret_cast<volatile LONG*>(static_cast<std::byte*>(ctrl) + 0xc)) == 0) {
        using DeleteThis = void(__fastcall*)(void*);
        (*reinterpret_cast<DeleteThis* const*>(ctrl))[1](ctrl);
    }
}

void* weakCtrlOf(const std::byte* raw)
{
    void* ctrl = nullptr;
    std::memcpy(&ctrl, raw + kMeshWeak + 8, sizeof(ctrl));
    return ctrl;
}

bool assignFresh(std::byte* at, const std::vector<std::byte>& bytes)
{
    auto* const v = reinterpret_cast<VectorRef*>(at);
    v->begin = v->end = v->capacity = nullptr;
    if (bytes.empty()) return true;
    std::byte* const fresh = allocateBuffer(bytes.size());
    if (fresh == nullptr) return false;
    std::memcpy(fresh, bytes.data(), bytes.size());
    v->begin = fresh;
    v->end = v->capacity = fresh + bytes.size();
    return true;
}

struct MeshBuffers {
    std::array<std::byte*, kArrayCount> begin{};
    std::array<std::size_t, kArrayCount> bytes{};
    void release()
    {
        for (int k = 0; k < kArrayCount; ++k) freeBuffer(begin[k], bytes[k]);
        begin = {};
        bytes = {};
    }
};

bool makeMesh(std::byte* dst, const Template& t, const MeshBuffers* arrays)
{
    std::memcpy(dst, t.raw.data(), kMeshSize);
    for (const std::ptrdiff_t at : kMeshShared) std::memset(dst + at, 0, 16);
    std::memset(dst + kMeshUploadedCount, 0, 4);
    dst[kMeshUploaded] = std::byte{0};
    weakAdd(weakCtrlOf(dst));
    for (int k = 0; k < kArrayCount; ++k) {
        auto* const v = reinterpret_cast<VectorRef*>(dst + kMeshArrays + k * kArrayStride);
        v->begin = arrays != nullptr ? arrays->begin[k] : nullptr;
        v->end = v->capacity = v->begin != nullptr ? v->begin + arrays->bytes[k] : nullptr;
    }
    return assignFresh(dst + kMeshExtra, t.extra);
}

void destroyHolder(std::byte* holder)
{
    if (holder == nullptr) return;
    g_meshDtor(holder + kHolderMesh);
    g_meshDtor(holder + kHolderMesh2);
    for (const std::ptrdiff_t at : {kHolderBones, kHolderBonesPrev}) {
        auto* const v = reinterpret_cast<VectorRef*>(holder + at);
        freeBuffer(v->begin, static_cast<std::size_t>(v->capacity - v->begin));
    }
    hooks::callGameFree(holder);
}

void retire(Batch& batch)
{
    if (batch.holder != nullptr) {
        g_pending.push_back({batch.holder, g_pass + kDestroyDelayPasses});
        batch.holder = nullptr;
    }
}

void collectPending(bool all)
{
    std::size_t kept = 0;
    for (std::size_t i = 0; i < g_pending.size(); ++i) {
        if (all || g_pending[i].due <= g_pass) {
            destroyHolder(g_pending[i].holder);
        } else {
            g_pending[kept++] = g_pending[i];
        }
    }
    g_pending.resize(kept);
}

void resetSides()
{
    for (Side& side : g_sides) {
        for (auto& [key, batch] : side.batches) retire(batch);
        side.batches.clear();
        side.groups.clear();
        side.observed.clear();
        side.previous.clear();
        side.actors.clear();
        side.list.clear();
        side.listSet.clear();
        side.active.reset(0);
        side.positions.clear();
        side.skippable.clear();
        side.infoAt.clear();
        side.infoGeneration = ~0ULL;
        side.cursor = 0;
        side.skippableDirty = true;
        side.activeSignature = 0;
        side.raws = {};
        side.constantChecks.clear();
    }
}

void dropTemplates()
{
    for (auto& [holder, t] : g_templates) weakRelease(t.weakCtrl);
    g_templates.clear();
}

bool fillIdentity(std::byte* holder, std::ptrdiff_t at, std::size_t bones)
{
    auto* const v = reinterpret_cast<VectorRef*>(holder + at);
    v->begin = v->end = v->capacity = nullptr;
    if (bones == 0) return true;
    auto* const buffer = allocateBuffer(bones * 64);
    if (buffer == nullptr) return false;
    for (std::size_t b = 0; b < bones; ++b) {
        const float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        std::memcpy(buffer + b * 64, m, 64);
    }
    v->begin = buffer;
    v->end = v->capacity = buffer + bones * 64;
    return true;
}

std::byte* makeHolder(const void* source, const Template& t, MeshBuffers& arrays, const float* bounds, std::size_t bones)
{
    auto* const holder = static_cast<std::byte*>(hooks::callGameAllocate(kHolderSize + 8));
    if (holder == nullptr) return nullptr;
    if (!memory::copyGuarded(source, holder, kHolderSize)) {
        hooks::callGameFree(holder);
        return nullptr;
    }
    const bool first = makeMesh(holder + kHolderMesh, t, &arrays);
    arrays = {};
    const bool second = makeMesh(holder + kHolderMesh2, t, nullptr);
    const bool current = fillIdentity(holder, kHolderBones, bones);
    const bool previous = fillIdentity(holder, kHolderBonesPrev, bones);
    if (!first || !second || !current || !previous) {
        destroyHolder(holder);
        return nullptr;
    }
    std::memcpy(holder + kHolderBounds, bounds, 24);
    holder[0] = std::byte{1};
    return holder;
}

bool previousArrays(const Template& t, const Batch* previous, std::array<const std::byte*, kArrayCount>& out)
{
    if (previous == nullptr || previous->holder == nullptr || previous->members.empty()) return false;
    for (int k = 0; k < kArrayCount; ++k) {
        VectorRef v{};
        if (!memory::copyGuarded(previous->holder + kHolderMesh + kMeshArrays + k * kArrayStride, &v, sizeof(v))) return false;
        const std::size_t want = t.data[k].size() * previous->members.size();
        if (static_cast<std::size_t>(v.end - v.begin) != want || (want != 0 && v.begin == nullptr)) return false;
        out[k] = v.begin;
    }
    return true;
}

bool buildHolder(const Template& t, const Batch& batch, const Batch* previous, std::byte*& outHolder, std::uint32_t& outVertices,
                 std::size_t& work)
{
    const std::uint32_t n = t.vertices;
    const std::size_t count = batch.members.size();
    MeshBuffers out;
    for (int k = 0; k < kArrayCount; ++k) {
        if (t.data[k].empty()) continue;
        out.bytes[k] = t.data[k].size() * count;
        out.begin[k] = allocateBuffer(out.bytes[k]);
        if (out.begin[k] == nullptr) {
            out.release();
            return false;
        }
    }
    std::array<const std::byte*, kArrayCount> old{};
    const bool reuse = previousArrays(t, previous, old);
    const float* const pos = reinterpret_cast<const float*>(t.data[kPositionArray].data());
    const bool hasNormal = t.stride[kNormalArray] == 16 && t.data[kNormalArray].size() == std::size_t{n} * 16;
    const float* const nrm = hasNormal ? reinterpret_cast<const float*>(t.data[kNormalArray].data()) : nullptr;
    const auto* const boneIds = t.data[kBoneArray].empty() ? nullptr : reinterpret_cast<const std::uint16_t*>(t.data[kBoneArray].data());
    std::size_t boneCount = 1;
    std::size_t j = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const Member& m = batch.members[i];
        const std::size_t nb = m.bones.size() / 16;
        boneCount = std::max(boneCount, nb);
        bool copied = false;
        if (reuse) {
            while (j < previous->members.size() && previous->members[j].actor < m.actor) ++j;
            if (j < previous->members.size()) {
                const Member& p = previous->members[j];
                if (p.actor == m.actor && p.pos == m.pos && p.rel == m.rel && sameFloats(p.bones, m.bones)) {
                    copied = true;
                    for (int k = 0; k < kArrayCount && copied; ++k) {
                        const std::size_t block = t.data[k].size();
                        if (block != 0) copied = memory::copyGuarded(old[k] + j * block, out.begin[k] + i * block, block);
                    }
                }
            }
        }
        if (copied) {
            work += n / 8;
            continue;
        }
        work += n;
        for (int k = 0; k < kArrayCount; ++k) {
            const std::size_t block = t.data[k].size();
            if (block == 0 || k == kPositionArray || (k == kNormalArray && nrm != nullptr)) continue;
            if (k == kBoneArray) {
                std::memset(out.begin[k] + i * block, 0, block);
            } else {
                std::memcpy(out.begin[k] + i * block, t.data[k].data(), block);
            }
        }
        std::array<float, 16 * kMaxBones> mats;
        const std::size_t used = std::max<std::size_t>(nb, 1);
        for (std::size_t b = 0; b < used; ++b) {
            if (nb != 0) {
                mul(m.rel.data(), m.bones.data() + b * 16, mats.data() + b * 16);
            } else {
                std::memcpy(mats.data(), m.rel.data(), 64);
            }
        }
        float* outPos = reinterpret_cast<float*>(out.begin[kPositionArray] + i * t.data[kPositionArray].size());
        float* outNrm = nrm != nullptr ? reinterpret_cast<float*>(out.begin[kNormalArray] + i * t.data[kNormalArray].size()) : nullptr;
        for (std::uint32_t v = 0; v < n; ++v) {
            const std::size_t b = (nb != 0 && boneIds != nullptr) ? std::min<std::size_t>(boneIds[v], nb - 1) : 0;
            const float* const mv = mats.data() + b * 16;
            batchmath::transformPoint(mv, pos + std::size_t{v} * 3, outPos);
            outPos += 3;
            if (outNrm != nullptr) {
                batchmath::transformNormal(mv, nrm + std::size_t{v} * 4, outNrm);
                outNrm[3] = nrm[std::size_t{v} * 4 + 3];
                outNrm += 4;
            }
        }
    }
    float bounds[6] = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
    const float* const allPos = reinterpret_cast<const float*>(out.begin[kPositionArray]);
    for (std::size_t v = 0, total = std::size_t{n} * count; v < total; ++v) {
        for (int i = 0; i < 3; ++i) {
            bounds[i] = std::min(bounds[i], allPos[v * 3 + i]);
            bounds[3 + i] = std::max(bounds[3 + i], allPos[v * 3 + i]);
        }
    }
    outHolder = makeHolder(batch.source, t, out, bounds, boneCount);
    if (outHolder == nullptr) {
        out.release();
        return false;
    }
    outVertices = static_cast<std::uint32_t>(std::size_t{n} * count);
    return true;
}

void markHolderDirty(const void* holder)
{
    for (Side& side : g_sides) {
        for (auto& [key, batch] : side.batches) {
            if (batch.source == holder) batch.dirty = true;
        }
    }
}

void* __fastcall detourMeshAssign(void* dst, const void* src)
{
    if (!g_capture.load(std::memory_order_relaxed) || dst == nullptr || src == nullptr) return g_meshAssign(dst, src);
    const void* const holder = static_cast<const std::byte*>(dst) - kHolderMesh;
    Template t;
    VectorRef arrays[kArrayCount]{};
    VectorRef extra{};
    bool ok = memory::copyGuarded(src, t.raw.data(), kMeshSize);
    std::memcpy(arrays, t.raw.data() + kMeshArrays, sizeof(arrays));
    std::memcpy(&extra, t.raw.data() + kMeshExtra, sizeof(extra));
    const std::size_t posBytes = ok ? static_cast<std::size_t>(arrays[kPositionArray].end - arrays[kPositionArray].begin) : 0;
    ok = ok && posBytes != 0 && posBytes % 12 == 0 && posBytes / 12 <= kMaxBatchVertices;
    if (ok) {
        t.vertices = static_cast<std::uint32_t>(posBytes / 12);
        for (int k = 0; k < kArrayCount && ok; ++k) {
            const std::size_t bytes = static_cast<std::size_t>(arrays[k].end - arrays[k].begin);
            if (bytes == 0) continue;
            if (bytes % t.vertices != 0) {
                ok = false;
                break;
            }
            t.stride[k] = static_cast<std::uint32_t>(bytes / t.vertices);
            t.data[k].resize(bytes);
            ok = memory::copyGuarded(arrays[k].begin, t.data[k].data(), bytes);
        }
        ok = ok && (t.data[kBoneArray].empty() || t.stride[kBoneArray] == 2);
        const std::size_t extraBytes = static_cast<std::size_t>(extra.end - extra.begin);
        if (ok && extraBytes != 0) {
            t.extra.resize(extraBytes);
            ok = extraBytes < (1u << 20) && memory::copyGuarded(extra.begin, t.extra.data(), extraBytes);
        }
    }
    void* const result = g_meshAssign(dst, src);
    if (!ok) {
        if (const auto old = g_templates.find(holder); old != g_templates.end()) {
            weakRelease(old->second.weakCtrl);
            g_templates.erase(old);
            markHolderDirty(holder);
        }
        return result;
    }
    static std::uint64_t generation = 0;
    t.generation = ++generation;
    t.weakCtrl = weakCtrlOf(t.raw.data());
    weakAdd(t.weakCtrl);
    if (g_captureLogs < 2) {
        ++g_captureLogs;
        log().info(L"BlockEntityOptimizer: captured a model mesh ({} vertices)", t.vertices);
    }
    auto& slot = g_templates[holder];
    weakRelease(slot.weakCtrl);
    slot = std::move(t);
    markHolderDirty(holder);
    return result;
}

bool canSkip(const Side& side, const ActorInfo* info, const void* actor)
{
    if (info == nullptr || !info->onlyModel || info->keyCount() == 0 || info->keyCount() != info->parts) return false;
    for (std::size_t i = 0, n = info->keyCount(); i < n; ++i) {
        void* leader = nullptr;
        if (!side.active.find(info->key(i), leader) || leader == actor) return false;
    }
    return true;
}

bool skippableNow(Side& side, void* actor, std::size_t& index)
{
    constexpr std::size_t kLookAhead = 16;
    const std::size_t n = std::min(side.list.size(), side.skippable.size());
    for (std::size_t i = side.cursor, end = std::min(n, side.cursor + kLookAhead); i < end; ++i) {
        if (side.list[i] == actor) {
            side.cursor = i + 1;
            index = i;
            return side.skippable[i] != 0;
        }
    }
    index = SIZE_MAX;
    return canSkip(side, side.actors.find(actor), actor);
}

ActorInfo* infoOf(Side& side, void* actor, std::size_t index)
{
    if (index < side.infoAt.size() && side.infoGeneration == side.actors.generation() && side.list[index] == actor
        && side.infoAt[index] != nullptr) {
        return side.infoAt[index];
    }
    return side.actors.find(actor);
}

void __fastcall detourDispatch(void* a1, void* a2, void* a3, void* actor, void* a5, void* a6, void* a7, void* a8, void* a9,
                               void* a10)
{
    if (!g_inPass || !g_active.load(std::memory_order_relaxed) || actor == nullptr) {
        g_dispatch(a1, a2, a3, actor, a5, a6, a7, a8, a9, a10);
        return;
    }
    Side& side = g_sides[g_side];
    std::size_t index = SIZE_MAX;
    if (g_skipRenders.load(std::memory_order_relaxed) && skippableNow(side, actor, index) && !verifyNow(actor)) {
        return;
    }
    void* const previous = g_currentActor;
    const std::uint32_t previousInserts = g_insertsInDispatch;
    const std::uint32_t otherBefore = g_otherDraws;
    const std::size_t keysBefore = g_dispatchKeys.size();
    g_currentActor = actor;
    g_insertsInDispatch = 0;
    g_dispatch(a1, a2, a3, actor, a5, a6, a7, a8, a9, a10);
    ActorInfo* const mine = infoOf(side, actor, index);
    if (mine != nullptr) {
        for (std::size_t i = 0, n = mine->keyCount(); i < n; ++i) {
            const std::uint64_t key = mine->key(i);
            if (std::find(g_dispatchKeys.begin() + static_cast<std::ptrdiff_t>(keysBefore), g_dispatchKeys.end(), key) != g_dispatchKeys.end()) continue;
            const auto b = side.batches.find(key);
            if (b == side.batches.end()) continue;
            for (Member& m : b->second.members) {
                if (m.actor == actor) {
                    m.changed = true;
                    b->second.dirty = true;
                }
            }
        }
        if (g_insertsInDispatch == 0 && mine->parts != 0) {
            mine->parts = 0;
            side.skippableDirty = true;
        }
    }
    if (g_insertsInDispatch != 0) {
        ActorInfo& slot = mine != nullptr ? *mine : side.actors.get(actor);
        const bool onlyModel = g_otherDraws == otherBefore;
        if (slot.parts != g_insertsInDispatch || slot.onlyModel != onlyModel) side.skippableDirty = true;
        slot.parts = g_insertsInDispatch;
        slot.onlyModel = onlyModel;
    }
    g_dispatchKeys.resize(keysBefore);
    g_currentActor = previous;
    g_insertsInDispatch = previousInserts;
}

void callInsert(void* holder, void* ctx, void* a3, void* a4, void* a5, void* a6, void* a7, void* a8, void* a9, void* a10, void* a11,
                void* a12)
{
    const bool was = g_inOurInsert;
    g_inOurInsert = true;
    g_insert(holder, ctx, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
    g_inOurInsert = was;
}

void countOtherDraw()
{
    if (g_currentActor != nullptr && !g_inOurInsert && GetCurrentThreadId() == g_passThread) ++g_otherDraws;
}

void* __fastcall detourAnyInsert(void* a1, void* a2, void* a3, void* a4, void* a5, void* a6, void* a7, void* a8, void* a9, void* a10,
                                 void* a11, void* a12)
{
    countOtherDraw();
    return g_anyInsert(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
}

void* __fastcall detourMeshRender(void* a1, void* a2, void* a3, void* a4, void* a5, void* a6, void* a7, void* a8, void* a9, void* a10,
                                  void* a11, void* a12)
{
    countOtherDraw();
    return g_meshRender(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
}

void* __fastcall detourRenderImmediately(void* a1, void* a2, void* a3, void* a4, void* a5, void* a6, void* a7, void* a8, void* a9,
                                         void* a10, void* a11, void* a12)
{
    countOtherDraw();
    return g_renderImmediately(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
}

void __fastcall detourInsert(void* holder, void* ctx, void* a3, void* a4, void* a5, void* a6, void* a7, void* a8, void* a9,
                             void* a10, void* a11, void* a12)
{
    void* const actor = g_currentActor;
    if (!g_active.load(std::memory_order_relaxed) || actor == nullptr || holder == nullptr || ctx == nullptr) {
        callInsert(holder, ctx, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
        return;
    }
    ++g_insertsInDispatch;
    Observation o;
    o.actor = actor;
    o.holder = holder;
    std::uint64_t constants = 0;
    static std::vector<float> bones;
    if (!readActorPosition(actor, o.pos.data()) || !readTopMatrix(ctx, o.world.data())
        || !readBones(static_cast<const std::byte*>(holder), bones) || !constantsHash(ctx, constants)) {
        callInsert(holder, ctx, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
        return;
    }
    Side& side = g_sides[g_side];
    o.constants = constants;
    const std::uint64_t key = keyOf(holder, o.pos, constants);
    Batch* found = nullptr;
    std::vector<Member>::iterator it{};
    std::uint64_t memberKey = key;
    if (const auto g = side.groups.find(key); g != side.groups.end()) {
        for (const std::uint64_t k : g->second) {
            const auto f = side.batches.find(k);
            if (f == side.batches.end() || f->second.source != holder) continue;
            auto& members = f->second.members;
            const auto m = std::lower_bound(members.begin(), members.end(), actor, [](const Member& x, void* a) { return x.actor < a; });
            if (m != members.end() && m->actor == actor) {
                found = &f->second;
                it = m;
                memberKey = k;
                break;
            }
        }
    }
    if (found == nullptr) {
        if (const ActorInfo* const info = side.actors.find(actor)) {
            for (std::size_t i = 0, n = info->keyCount(); i < n && found == nullptr; ++i) {
                const auto f = side.batches.find(info->key(i));
                if (f == side.batches.end() || f->second.source != holder) continue;
                auto& members = f->second.members;
                const auto m = std::lower_bound(members.begin(), members.end(), actor, [](const Member& x, void* a) { return x.actor < a; });
                if (m != members.end() && m->actor == actor) {
                    found = &f->second;
                    it = m;
                    memberKey = f->first;
                }
            }
        }
    }
    g_dispatchKeys.push_back(memberKey);
    if (found != nullptr) {
        Batch& b = *found;
        {
            if (actor == b.drawer) {
                b.constants = constants;
            } else if (constants != b.constants) {
                side.constantChecks.push_back({memberKey, actor, constants});
            }
            if (actor == b.drawer) {
                float inv[16];
                if (actor == b.leader) {
                    b.leaderWorld = o.world;
                    b.leaderSeen = true;
                } else if (invert(it->rel.data(), inv)) {
                    mul(o.world.data(), inv, b.leaderWorld.data());
                    b.leaderSeen = true;
                }
            }
            bool drawAsBatch = it->pos == o.pos && sameFloats(it->bones, bones);
            if (drawAsBatch) {
                it->hasPending = false;
            } else if (g_freezeSeen && it->pos == o.pos) {
                if (it->hasPending && sameFloats(it->pending, bones)) {
                    it->hasPending = false;
                } else {
                    it->pending = bones;
                    it->hasPending = true;
                    drawAsBatch = true;
                }
            }
            const auto drawBatch = [&] {
                float matrix[16];
                float old[16];
                bool swapped = false;
                if (g_freezeSeen && g_side == 0 && g_cameraKnown && b.builtCameraKnown) {
                    std::memcpy(matrix, b.builtWorld.data(), sizeof(matrix));
                    for (int i = 0; i < 3; ++i) matrix[12 + i] += b.builtCamera[i] - g_camera[i];
                    swapped = swapTopMatrix(ctx, matrix, old);
                } else if (actor != b.leader) {
                    if (!b.leaderSeen) return false;
                    std::memcpy(matrix, b.leaderWorld.data(), sizeof(matrix));
                    swapped = swapTopMatrix(ctx, matrix, old);
                    if (!swapped) return false;
                }
                callInsert(b.holder, ctx, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
                if (swapped) restoreTopMatrix(ctx, old);
                return true;
            };
            if (drawAsBatch) {
                if (!b.active || b.holder == nullptr) {
                    callInsert(holder, ctx, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
                } else if (actor == b.drawer && !drawBatch()) {
                    callInsert(holder, ctx, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
                }
                return;
            }
            it->changed = true;
            b.dirty = true;
            if (actor == b.drawer && b.active && b.holder != nullptr) drawBatch();
            callInsert(holder, ctx, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
            return;
        }
    }
    o.bones = bones;
    if (g_viewTests) o.hasBox = readAabb(actor, o.box.data());
    side.observed[key].push_back(std::move(o));
    callInsert(holder, ctx, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
}

Batch copyFrame(const Batch& ex)
{
    Batch fresh;
    fresh.base = ex.base;
    fresh.source = ex.source;
    fresh.leader = ex.leader;
    fresh.drawer = ex.drawer;
    fresh.leaderWorld = ex.leaderWorld;
    fresh.leaderSeen = ex.leaderSeen;
    fresh.builtWorld = ex.builtWorld;
    std::memcpy(fresh.builtCamera, ex.builtCamera, sizeof(fresh.builtCamera));
    fresh.builtCameraKnown = ex.builtCameraKnown;
    fresh.constants = ex.constants;
    return fresh;
}

bool keepsMember(const Member& m)
{
    return !m.changed && (m.view == MemberView::Listed || m.view == MemberView::Culled);
}

std::uint64_t freeSubKey(const Side& side, std::uint64_t base)
{
    for (std::uint64_t n = 0;; ++n) {
        const std::uint64_t k = n == 0 ? base : base ^ ((n + 1) * 0x9E3779B97F4A7C15ULL);
        if (side.batches.find(k) == side.batches.end()) return k;
    }
}

void unlinkMembers(Side& side, const Batch& batch, std::uint64_t key)
{
    for (const Member& m : batch.members) {
        if (ActorInfo* const info = side.actors.find(m.actor)) info->removeKey(key);
    }
    side.membersChanged = true;
    side.skippableDirty = true;
}

void linkMembers(Side& side, const Batch& batch, std::uint64_t key)
{
    for (const Member& m : batch.members) {
        ActorInfo& info = side.actors.get(m.actor);
        if (!info.hasKey(key)) info.addKey(key);
    }
    side.membersChanged = true;
    side.skippableDirty = true;
}

void dropBatch(Side& side, std::uint64_t key, Batch& batch)
{
    unlinkMembers(side, batch, key);
    retire(batch);
}

bool installBatch(Side& side, std::uint64_t key, Batch&& fresh, const Template& t, std::size_t& rebuiltVertices, bool keepBuilt)
{
    const auto old = side.batches.find(key);
    fresh.generation = t.generation;
    const Batch* const previous = old != side.batches.end() && old->second.generation == t.generation && old->second.source == fresh.source ? &old->second : nullptr;
    std::size_t work = 0;
    if (!buildHolder(t, fresh, previous, fresh.holder, fresh.vertices, work)) {
        rebuiltVertices += std::size_t{t.vertices} * fresh.members.size();
        return false;
    }
    rebuiltVertices += work;
    if (!keepBuilt) {
        fresh.builtWorld = fresh.leaderWorld;
        fresh.builtCameraKnown = g_cameraKnown;
        std::memcpy(fresh.builtCamera, g_camera, sizeof(fresh.builtCamera));
    }
    if (g_buildLogs < 3) {
        ++g_buildLogs;
        log().info(L"BlockEntityOptimizer: grouped {} block entities into one mesh ({} vertices)", fresh.members.size(), fresh.vertices);
    }
    fresh.lo = fresh.hi = fresh.members.front().pos;
    fresh.box = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
    for (const Member& m : fresh.members) {
        for (int i = 0; i < 3; ++i) {
            fresh.lo[i] = std::min(fresh.lo[i], m.pos[i]);
            fresh.hi[i] = std::max(fresh.hi[i], m.pos[i]);
            const float lo = m.hasBox ? m.box[i] : static_cast<float>(m.pos[i]);
            const float hi = m.hasBox ? m.box[3 + i] : static_cast<float>(m.pos[i] + 1);
            fresh.box[i] = std::min(fresh.box[i], lo);
            fresh.box[3 + i] = std::max(fresh.box[3 + i], hi);
        }
    }
    fresh.classified = false;
    fresh.missing = fresh.hidden = false;
    fresh.missingPasses = fresh.unseenPasses = 0;
    if (old != side.batches.end()) {
        unlinkMembers(side, old->second, key);
        retire(old->second);
    }
    Batch& installed = side.batches[key] = std::move(fresh);
    linkMembers(side, installed, key);
    return true;
}

void sortMembers(std::vector<Member>& members)
{
    std::sort(members.begin(), members.end(), [](const Member& a, const Member& b) { return a.actor < b.actor; });
}

void rebuildSide(Side& side)
{
    std::size_t rebuiltVertices = 0;
    const std::size_t minMembers = g_freezeSeen ? 1 : 2;
    std::vector<std::uint64_t> bases;
    std::unordered_set<std::uint64_t> seenBases;
    bases.reserve(side.observed.size() + 8);
    for (const auto& [key, list] : side.observed) {
        if (seenBases.insert(key).second) bases.push_back(key);
    }
    for (const auto& [key, batch] : side.batches) {
        if (batch.dirty && seenBases.insert(batch.base).second) bases.push_back(batch.base);
    }
    for (const std::uint64_t base : bases) {
        if (rebuiltVertices >= kMaxRebuildVerticesPerPass) break;
        std::vector<std::uint64_t>& subs = side.groups[base];
        for (std::size_t si = 0; si < subs.size();) {
            const std::uint64_t key = subs[si];
            const auto bIt = side.batches.find(key);
            if (bIt == side.batches.end()) {
                subs.erase(subs.begin() + static_cast<std::ptrdiff_t>(si));
                continue;
            }
            Batch& ex = bIt->second;
            if (ex.dirty && rebuiltVertices < kMaxRebuildVerticesPerPass) {
                Batch fresh = copyFrame(ex);
                for (const Member& m : ex.members) {
                    if (keepsMember(m)) fresh.members.push_back(m);
                }
                const auto tIt = g_templates.find(fresh.source);
                if (fresh.members.size() < minMembers || tIt == g_templates.end()) {
                    dropBatch(side, key, ex);
                    side.batches.erase(bIt);
                    subs.erase(subs.begin() + static_cast<std::ptrdiff_t>(si));
                    continue;
                }
                installBatch(side, key, std::move(fresh), tIt->second, rebuiltVertices, true);
            }
            ++si;
        }
        std::vector<const Observation*> newcomers;
        const auto obsIt = side.observed.find(base);
        const auto prevIt = side.previous.find(base);
        if (obsIt != side.observed.end() && (prevIt != side.previous.end() || g_freezeSeen)) {
            std::unordered_map<const void*, const Observation*> previous;
            if (prevIt != side.previous.end()) {
                previous.reserve(prevIt->second.size() * 2);
                for (const Observation& p : prevIt->second) previous.emplace(p.actor, &p);
            }
            std::unordered_set<const void*> taken;
            for (const std::uint64_t key : subs) {
                if (const auto bIt = side.batches.find(key); bIt != side.batches.end()) {
                    for (const Member& m : bIt->second.members) taken.insert(m.actor);
                }
            }
            for (const Observation& o : obsIt->second) {
                const auto pIt = previous.find(o.actor);
                if (g_freezeSeen) {
                    if (pIt != previous.end() && pIt->second->pos != o.pos) continue;
                } else if (pIt == previous.end() || pIt->second->pos != o.pos || !sameFloats(pIt->second->bones, o.bones)) {
                    continue;
                }
                if (taken.insert(o.actor).second) newcomers.push_back(&o);
            }
        }
        if (!newcomers.empty()) {
            std::sort(newcomers.begin(), newcomers.end(), [](const Observation* x, const Observation* y) { return x->actor < y->actor; });
            const void* const source = newcomers.front()->holder;
            const auto tIt = g_templates.find(source);
            if (tIt != g_templates.end()) {
                const std::size_t cap = std::max<std::size_t>(2, kMaxBatchVertices / std::max<std::uint32_t>(tIt->second.vertices, 1));
                std::size_t next = 0;
                auto addTo = [&](Batch& fresh, std::size_t count) {
                    std::array<float, 16> reference = fresh.leaderWorld;
                    if (g_freezeSeen && g_side == 0 && g_cameraKnown && fresh.builtCameraKnown) {
                        reference = fresh.builtWorld;
                        for (int i = 0; i < 3; ++i) reference[12 + i] += fresh.builtCamera[i] - g_camera[i];
                    }
                    float invLeader[16];
                    if (!invert(reference.data(), invLeader)) return false;
                    for (std::size_t i = 0; i < count; ++i) {
                        const Observation* const o = newcomers[next++];
                        Member m;
                        m.actor = o->actor;
                        m.pos = o->pos;
                        mul(invLeader, o->world.data(), m.rel.data());
                        m.bones = o->bones;
                        m.box = o->box;
                        m.hasBox = o->hasBox;
                        fresh.members.push_back(std::move(m));
                    }
                    sortMembers(fresh.members);
                    return true;
                };
                for (const std::uint64_t key : subs) {
                    if (next >= newcomers.size() || rebuiltVertices >= kMaxRebuildVerticesPerPass) break;
                    const auto bIt = side.batches.find(key);
                    if (bIt == side.batches.end() || bIt->second.source != source || !bIt->second.leaderSeen
                        || bIt->second.members.size() >= cap) {
                        continue;
                    }
                    Batch fresh = copyFrame(bIt->second);
                    for (const Member& m : bIt->second.members) {
                        if (keepsMember(m)) fresh.members.push_back(m);
                    }
                    if (!addTo(fresh, std::min(cap - fresh.members.size(), newcomers.size() - next))) continue;
                    installBatch(side, key, std::move(fresh), tIt->second, rebuiltVertices, true);
                }
                while (newcomers.size() - next >= minMembers && rebuiltVertices < kMaxRebuildVerticesPerPass) {
                    Batch fresh;
                    fresh.base = base;
                    fresh.source = source;
                    fresh.leader = newcomers[next]->actor;
                    fresh.leaderWorld = newcomers[next]->world;
                    fresh.constants = newcomers[next]->constants;
                    if (!addTo(fresh, std::min(cap, newcomers.size() - next))) break;
                    const std::uint64_t key = freeSubKey(side, base);
                    if (installBatch(side, key, std::move(fresh), tIt->second, rebuiltVertices, false)) subs.push_back(key);
                }
            }
        }
        if (subs.empty()) side.groups.erase(base);
    }
    if (side.membersChanged) {
        side.membersChanged = false;
        side.skippableDirty = true;
        if (--side.pruneCountdown <= 0) {
            side.pruneCountdown = kPrunePasses;
            side.actors.keepIf([&](void* actor, const ActorInfo& info) { return info.keyCount() != 0 || side.listSet.contains(actor); });
        }
    }
    std::swap(side.previous, side.observed);
    side.observed.clear();
}

Member* findMember(Batch& batch, const void* actor)
{
    const auto m = std::lower_bound(batch.members.begin(), batch.members.end(), actor,
                                    [](const Member& x, const void* a) { return x.actor < a; });
    return m != batch.members.end() && m->actor == actor ? &*m : nullptr;
}

void resolveConstantChecks(Side& side)
{
    for (const Side::ConstantCheck& c : side.constantChecks) {
        const auto b = side.batches.find(c.key);
        if (b == side.batches.end() || c.constants == b->second.constants) continue;
        if (Member* const m = findMember(b->second, c.actor)) {
            m->changed = true;
            b->second.dirty = true;
        }
    }
    side.constantChecks.clear();
}

bool visibleAt(const Batch& batch, const View& view, const std::array<int, 3>& pos)
{
    if (!view.known || !batch.drawerBoxKnown) return true;
    float box[6];
    float point[3];
    for (int i = 0; i < 3; ++i) {
        const float d = static_cast<float>(pos[i] - batch.drawerPos[i]);
        box[i] = batch.drawerBox[i] + d;
        box[3 + i] = batch.drawerBox[3 + i] + d;
        point[i] = view.point[i] - d;
    }
    return inFrustum(view, box) && inRange(batch.drawer, point);
}

View composedView(const Side& side, std::size_t back)
{
    if (back >= kViewHistory) return View{};
    View v = side.raws[back];
    if (back + 1 < kViewHistory && v.known && side.raws[back + 1].known) std::memcpy(v.point, side.raws[back + 1].point, sizeof(v.point));
    return v;
}

bool visibleSteadily(const Batch& batch, const Side& side, std::size_t back, const std::array<int, 3>& pos)
{
    if (back >= kViewHistory) return true;
    return visibleAt(batch, side.raws[back], pos) && visibleAt(batch, composedView(side, back), pos);
}

bool touchedForReal(const std::vector<Touch>& touched, const Batch& batch, const Side& side)
{
    for (const Touch& t : touched) {
        const auto& p = t.pos;
        if (p[0] < batch.lo[0] - 1 || p[0] > batch.hi[0] + 1 || p[1] < batch.lo[1] - 1 || p[1] > batch.hi[1] + 1
            || p[2] < batch.lo[2] - 1 || p[2] > batch.hi[2] + 1) {
            continue;
        }
        if (batch.drawer == nullptr) return true;
        const std::size_t from = t.added ? 1 : 0;
        if (visibleSteadily(batch, side, from, p) && visibleSteadily(batch, side, from + 1, p)) return true;
    }
    return false;
}

void classify(Side& side, Batch& batch, const View& view)
{
    batch.classified = true;
    batch.drawer = nullptr;
    batch.drawerBoxKnown = false;
    batch.missing = batch.hidden = false;
    Member* first = nullptr;
    for (Member& m : batch.members) {
        if (!side.listSet.contains(m.actor)) continue;
        m.view = MemberView::Listed;
        if (m.changed) continue;
        if (m.actor == batch.leader || first == nullptr) first = &m;
    }
    if (first != nullptr) {
        std::array<int, 3> pos{};
        if (readActorPosition(first->actor, pos.data()) && pos == first->pos) {
            batch.drawer = first->actor;
            batch.drawerPos = first->pos;
            batch.drawerBoxKnown = g_viewTests && readAabb(first->actor, batch.drawerBox.data());
        } else {
            first->changed = true;
            batch.dirty = true;
        }
    }
    if (batch.drawer == nullptr) {
        for (Member& m : batch.members) {
            if (m.view == MemberView::Listed && !side.listSet.contains(m.actor)) m.view = MemberView::Culled;
        }
        return;
    }
    const bool tests = view.known && batch.drawerBoxKnown;
    const bool anyInFrustum = !tests || inFrustum(view, batch.box.data());
    for (Member& m : batch.members) {
        if (side.listSet.contains(m.actor)) continue;
        MemberView v = MemberView::Lost;
        if (tests) {
            float box[6];
            for (int i = 0; i < 3; ++i) {
                box[i] = m.hasBox ? m.box[i] : static_cast<float>(m.pos[i]);
                box[3 + i] = m.hasBox ? m.box[3 + i] : static_cast<float>(m.pos[i] + 1);
            }
            if (!anyInFrustum || !inFrustum(view, box)) {
                v = MemberView::Culled;
            } else {
                float point[3];
                for (int i = 0; i < 3; ++i) point[i] = view.point[i] - static_cast<float>(m.pos[i] - batch.drawerPos[i]);
                v = inRange(batch.drawer, point) ? MemberView::Lost : MemberView::Hidden;
            }
        }
        m.view = v;
        batch.missing = batch.missing || v == MemberView::Lost;
        batch.hidden = batch.hidden || v == MemberView::Hidden;
    }
}

void noteListChanges(Side& side, const std::vector<void*>& list, const PtrSet& set, std::vector<Touch>& touched)
{
    for (void* const gone : side.list) {
        if (set.contains(gone)) continue;
        const auto it = side.positions.find(gone);
        if (it == side.positions.end()) continue;
        touched.push_back({it->second, false});
        side.positions.erase(it);
    }
    for (void* const added : list) {
        if (side.listSet.contains(added)) continue;
        std::array<int, 3> pos{};
        if (!readActorPosition(added, pos.data())) continue;
        side.positions[added] = pos;
        touched.push_back({pos, true});
        const ActorInfo* const info = side.actors.find(added);
        if (info == nullptr) continue;
        for (std::size_t i = 0, n = info->keyCount(); i < n; ++i) {
            const auto b = side.batches.find(info->key(i));
            if (b == side.batches.end()) continue;
            if (Member* const m = findMember(b->second, added); m != nullptr && m->pos != pos) {
                m->changed = true;
                b->second.dirty = true;
            }
        }
    }
}

}

bool beoptimizer::readBlockActorPosition(void* be, int* out)
{
    return g_positionSlot != 0 && be != nullptr && readActorPosition(be, out);
}

BlockEntityOptimizer& BlockEntityOptimizer::instance()
{
    static BlockEntityOptimizer module;
    return module;
}

bool BlockEntityOptimizer::available() const
{
    return m_ready;
}

void BlockEntityOptimizer::installHooks(HookManager& hooks)
{
    const auto& scanner = Scanner::instance();
    std::byte* const insert = scanner.address(Target::BePartInsertSite);
    void* const anyInsert = insert != nullptr ? memory::ripTarget(insert + 9, 1) : nullptr;
    std::byte* const meshRender = scanner.address(Target::MeshRender);
    std::byte* const immediate = scanner.address(Target::RenderMeshImmediately);
    m_counting = anyInsert != nullptr && meshRender != nullptr && immediate != nullptr
                 && hooks.create(anyInsert, reinterpret_cast<void*>(&detourAnyInsert), reinterpret_cast<void**>(&g_anyInsert),
                                 L"BlockEntityOptimizer.AnyInsert")
                 && hooks.create(meshRender, reinterpret_cast<void*>(&detourMeshRender), reinterpret_cast<void**>(&g_meshRender),
                                 L"BlockEntityOptimizer.MeshRender")
                 && hooks.create(immediate, reinterpret_cast<void*>(&detourRenderImmediately),
                                 reinterpret_cast<void**>(&g_renderImmediately), L"BlockEntityOptimizer.RenderImmediately");
    g_skipRenders.store(m_counting, std::memory_order_release);

    if (!m_counting) {
        notice::failOnce("BlockEntityOptimizer.rendererCounts", L"BlockEntityOptimizer: renderer skipping is unavailable because the draw counters could not be installed.",
                         "BlockEntityOptimizer: renderer skipping is unavailable because the draw counters could not be installed.");
    }

    m_tickHooked = beoptimizer::installChunkTick(scanner, hooks);
}

void BlockEntityOptimizer::onScansReady()
{
    const auto& scanner = Scanner::instance();
    std::byte* const assign = scanner.address(Target::BeMeshAssignSite);
    std::byte* const insert = scanner.address(Target::BePartInsertSite);
    std::byte* const dispatch = scanner.address(Target::BeDispatchSite);
    const std::byte* const loop = scanner.address(Target::BeRenderLoop);
    if (assign == nullptr || insert == nullptr || dispatch == nullptr || loop == nullptr) {
        notice::failOnce("BlockEntityOptimizer.signature", L"BlockEntityOptimizer: unavailable because its required signature was not found.",
                         "BlockEntityOptimizer: unavailable because its required signature was not found.");
        return;
    }
    const std::size_t loopSize = memory::functionSize(loop);
    const bool readable = loopSize != 0 && loopSize < 0x4000 && memory::isReadable(loop, loopSize);
    const std::byte* const slots =
        readable ? findPattern(loop, loop + loopSize,
                               {0x4C, 0x8B, 0xAF, -1, -1, -1, -1, 0x49, 0x8B, 0x0F, 0x48, 0x8B, 0x01, 0x48, 0x8B, 0x40, -1, 0xFF, 0x15})
                 : nullptr;
    const std::byte* const lists =
        readable ? findPattern(loop, loop + loopSize, {0x84, 0xDB, 0xB8, -1, -1, -1, -1, 0x41, 0xBC, -1, -1, -1, -1, 0x4C, 0x0F, 0x45, 0xE0})
                 : nullptr;
    g_meshDtor = reinterpret_cast<MeshDtorFn>(memory::ripTarget(assign + 17, 1));
    if (slots == nullptr || lists == nullptr || g_meshDtor == nullptr || !memory::inGameModule(reinterpret_cast<const void*>(g_meshDtor))) {
        notice::failOnce("BlockEntityOptimizer.shape", L"BlockEntityOptimizer: the game code did not have the expected shape; it is unavailable",
                         "BlockEntityOptimizer: unavailable (the game code did not match)");
        return;
    }
    g_positionSlot = std::to_integer<int>(slots[16]);
    const std::byte* const insertFn = static_cast<const std::byte*>(memory::ripTarget(insert + 9, 1));
    const std::size_t insertSize = insertFn != nullptr ? memory::functionSize(insertFn) : 0;
    const std::byte* const copySite = insertSize != 0 && insertSize < 0x4000 && memory::isReadable(insertFn, insertSize)
                                          ? findPattern(insertFn, insertFn + insertSize, {0x49, 0x8D, 0x4D, 0x40, 0x48, 0x89, 0xF2, 0xE8})
                                          : nullptr;
    g_copyConstants = copySite != nullptr ? reinterpret_cast<CopyConstantsFn>(memory::ripTarget(copySite + 7, 1)) : nullptr;
    if (g_copyConstants == nullptr || !memory::inGameModule(reinterpret_cast<const void*>(g_copyConstants))) {
        notice::failOnce("BlockEntityOptimizer.constants",
                         L"BlockEntityOptimizer: the draw constants copy was not found; it is unavailable",
                         "BlockEntityOptimizer: unavailable (the game code did not match)");
        return;
    }
    g_listOffset[1] = readImm32(lists + 3);
    g_listOffset[0] = readImm32(lists + 9);
    if (const std::byte* const camera = scanner.address(Target::BeCameraSite);
        camera != nullptr && memory::isReadable(camera - 0x52, 0x52 + 0x5D)) {
        g_cameraZ = readImm32(camera + 16);
        g_cameraXY = readImm32(camera + 33);
        if (g_cameraZ <= 0 || g_cameraZ >= 0x4000 || g_cameraXY <= 0 || g_cameraXY >= 0x4000) g_cameraZ = g_cameraXY = 0;
        const auto at = [&](int i) { return std::to_integer<int>(camera[i]); };
        const bool shape = at(-0x52) == 0x48 && at(-0x51) == 0x8D && at(-0x50) == 0x96 && at(-0x4b) == 0x48 && at(-0x4a) == 0x8B
                           && at(-0x49) == 0x07 && at(-0x48) == 0x48 && at(-0x47) == 0x8B && at(-0x46) == 0x40 && at(-0x10) == 0x48
                           && at(-0x0f) == 0x8B && at(-0x0e) == 0x07 && at(-0x0d) == 0x48 && at(-0x0c) == 0x8B && at(-0x0b) == 0x40
                           && at(0) == 0x48 && at(1) == 0x8D && at(2) == 0x8E && at(0x4e) == 0x48 && at(0x4f) == 0x8D && at(0x50) == 0x54
                           && at(0x53) == 0x4C && at(0x54) == 0x8D && at(0x55) == 0x44 && at(0x58) == 0xE8;
        if (shape && g_cameraZ != 0) {
            g_rangePointOffset = readImm32(camera - 0x52 + 3);
            g_rangeSlot = at(-0x45);
            g_aabbSlot = at(-0x0a);
            g_frustumOffset = readImm32(camera + 3);
            g_frustumFn = reinterpret_cast<FrustumFn>(memory::ripTarget(camera + 0x58, 1));
            g_viewTests = g_rangePointOffset > 0 && g_rangePointOffset < 0x4000 && g_frustumOffset > 0 && g_frustumOffset < 0x4000
                          && g_rangeSlot > 0 && g_rangeSlot % 8 == 0 && g_aabbSlot > 0 && g_aabbSlot % 8 == 0 && g_frustumFn != nullptr
                          && memory::inGameModule(reinterpret_cast<const void*>(g_frustumFn));
        }
    }
    if (g_cameraXY == 0 || g_cameraZ == 0) {
        notice::failOnce("BlockEntityOptimizer.camera", L"BlockEntityOptimizer: optimization stopped because the camera fields could not be found.",
                         "BlockEntityOptimizer: optimization stopped because the camera fields could not be found.");
        return;
    }
    if (!g_viewTests) {
        notice::failOnce("BlockEntityOptimizer.visibility", L"BlockEntityOptimizer: optimization stopped because the visibility tests could not be found.",
                         "BlockEntityOptimizer: optimization stopped because the visibility tests could not be found.");
        return;
    }
    m_assign = makeDirectCallPatch(assign + 7, reinterpret_cast<const void*>(&detourMeshAssign),
                                   reinterpret_cast<void**>(&g_meshAssign), "BlockEntityOptimizer.Assign");
    m_insert = makeDirectCallPatch(insert + 9, reinterpret_cast<const void*>(&detourInsert), reinterpret_cast<void**>(&g_insert),
                                   "BlockEntityOptimizer.Insert");
    m_dispatch = makeDirectCallPatch(dispatch + 3, reinterpret_cast<const void*>(&detourDispatch),
                                     reinterpret_cast<void**>(&g_dispatch), "BlockEntityOptimizer.Dispatch");
    if (!m_assign.valid() || !m_insert.valid() || !m_dispatch.valid()) {
        return;
    }

    if (!m_assign.apply() || !m_insert.apply() || !m_dispatch.apply()) {
        m_dispatch.restore();
        m_insert.restore();
        m_assign.restore();
        notice::failOnce("BlockEntityOptimizer.apply", L"BlockEntityOptimizer: call patches failed", "BlockEntityOptimizer could not be enabled");
        return;
    }
    g_capture.store(true, std::memory_order_release);
    m_ready = true;
    if (enabled()) {
        onEnabledChanged(true);
    }
    applyFreeze();
    log().info(L"BlockEntityOptimizer: ready (skips renderers {}, chunk tick {}, per block entity {}, view tests {}; {}, animations {})", m_counting, m_tickHooked, beoptimizer::perBlockEntityTicks(), g_viewTests, enabled() ? L"on" : L"off", m_animations.load() ? L"on" : L"off");
}

void BlockEntityOptimizer::onEnabledChanged(bool enabled)
{
    if (!m_ready) return;
    g_active.store(enabled, std::memory_order_release);
    applyFreeze();
}

void BlockEntityOptimizer::applyFreeze()
{
    g_freeze.store(m_ready && m_tickHooked && enabled() && !m_animations.load(std::memory_order_acquire), std::memory_order_release);
}

MenuItem BlockEntityOptimizer::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    auto animations = menu::toggle(
        L"Animations", [this] { return m_animations.load(std::memory_order_relaxed); },
        [this] {
            const bool now = !m_animations.load(std::memory_order_relaxed);
            m_animations.store(now, std::memory_order_release);
            applyFreeze();
            log().info(L"BlockEntityOptimizer: animations {}", now ? L"on" : L"off");
        });
    animations.available = [this] { return m_tickHooked; };
    children.push_back(std::move(animations));
    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void BlockEntityOptimizer::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_animations.store(Config::getBool(section, "animations", true), std::memory_order_release);
    applyFreeze();
}

void BlockEntityOptimizer::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["animations"] = m_animations.load(std::memory_order_relaxed);
}

void BlockEntityOptimizer::shutdown()
{
    g_active.store(false, std::memory_order_release);
    g_freeze.store(false, std::memory_order_release);
    beoptimizer::removeEventTap();
    g_capture.store(false, std::memory_order_release);
    m_insert.restore();
    m_dispatch.restore();
    m_assign.restore();
}

void BlockEntityOptimizer::beginPass(void* renderer, bool shadow)
{
    if (!m_ready) return;
    g_passThread = GetCurrentThreadId();
    const std::uint64_t generation = blockwrite::regionGeneration();
    if (generation != g_generation) {
        g_generation = generation;
        resetSides();
        dropTemplates();
    }
    if (const bool freeze = g_freeze.load(std::memory_order_acquire); freeze != g_freezeSeen) {
        g_freezeSeen = freeze;
        resetSides();
    }
    g_side = shadow ? 1 : 0;
    Side& side = g_sides[g_side];
    if (!shadow) {
        float xy[2] = {};
        float z = 0;
        g_cameraKnown = g_cameraXY != 0 && g_cameraZ != 0
                        && memory::copyGuarded(static_cast<std::byte*>(renderer) + g_cameraXY, xy, sizeof(xy))
                        && memory::copyGuarded(static_cast<std::byte*>(renderer) + g_cameraZ, &z, sizeof(z)) && std::isfinite(xy[0])
                        && std::isfinite(xy[1]) && std::isfinite(z);
        if (g_cameraKnown) {
            g_camera[0] = xy[0];
            g_camera[1] = xy[1];
            g_camera[2] = z;
        }
    }
    if (!g_active.load(std::memory_order_acquire)) {
        if (!side.batches.empty() || !side.actors.empty()) resetSides();
        g_inPass = false;
        return;
    }
    std::vector<void*>& fresh = side.scratch;
    const View raw = readView(renderer);
    if (!raw.known || (g_freezeSeen && !shadow && !g_cameraKnown)
        || !readList(renderer, g_listOffset[g_side], fresh)) {
        g_inPass = false;
        notice::failOnce("BlockEntityOptimizer.renderPass", L"BlockEntityOptimizer: optimization skipped a render pass because the camera or block entity list could not be read.",
                         "BlockEntityOptimizer: optimization skipped a render pass because the camera or block entity list could not be read.");
        return;
    }
    const bool changed = fresh != side.list;
    std::vector<Touch> touched;
    if (changed) {
        PtrSet set;
        set.assign(fresh);
        noteListChanges(side, fresh, set, touched);
        side.list.swap(fresh);
        side.listSet = std::move(set);
    }
    std::rotate(side.raws.rbegin(), side.raws.rbegin() + 1, side.raws.rend());
    side.raws[0] = raw;
    const View view = composedView(side, 0);
    const View previous = composedView(side, 1);
    const bool viewChanged = !(view == previous);
    const std::size_t minMembers = g_freezeSeen ? 1 : 2;
    std::size_t rebuiltVertices = 0;
    std::vector<std::uint64_t> dropped;
    std::size_t activeCount = 0;
    for (auto& [key, batch] : side.batches) {
        batch.leaderSeen = false;
        if (changed || viewChanged || !batch.classified) classify(side, batch, view);
        if ((batch.hidden || batch.missing) && !batch.dirty && batch.holder != nullptr && rebuiltVertices < kMaxRebuildVerticesPerPass) {
            const auto tIt = g_templates.find(batch.source);
            Batch shrunk = copyFrame(batch);
            for (const Member& m : batch.members) {
                if (keepsMember(m)) shrunk.members.push_back(m);
            }
            if (shrunk.members.size() < minMembers || tIt == g_templates.end()) {
                dropBatch(side, key, batch);
                dropped.push_back(key);
                continue;
            }
            void* const drawer = batch.drawer;
            const auto drawerBox = batch.drawerBox;
            const auto drawerPos = batch.drawerPos;
            const bool drawerBoxKnown = batch.drawerBoxKnown;
            if (installBatch(side, key, std::move(shrunk), tIt->second, rebuiltVertices, true)) {
                batch.classified = true;
                batch.drawer = drawer;
                batch.drawerBox = drawerBox;
                batch.drawerPos = drawerPos;
                batch.drawerBoxKnown = drawerBoxKnown;
            }
        }
        if (batch.drawer == nullptr) {
            if (++batch.unseenPasses > kUnseenPasses) {
                dropBatch(side, key, batch);
                dropped.push_back(key);
                continue;
            }
        } else {
            batch.unseenPasses = 0;
        }
        if (!batch.missing) {
            batch.missingPasses = 0;
        } else if (++batch.missingPasses > kMissingGracePasses) {
            batch.dirty = true;
        }
        batch.active = batch.holder != nullptr && batch.drawer != nullptr && !batch.dirty && !batch.missing && !batch.hidden
                       && !(changed && touchedForReal(touched, batch, side));
        activeCount += batch.active ? 1 : 0;
    }
    for (const std::uint64_t key : dropped) side.batches.erase(key);
    side.active.reset(activeCount);
    std::uint64_t signature = activeCount;
    for (const auto& [key, batch] : side.batches) {
        if (!batch.active) continue;
        side.active.put(key, batch.drawer);
        signature += (key ^ reinterpret_cast<std::uintptr_t>(batch.drawer)) * 0x9E3779B97F4A7C15ULL;
    }
    if (changed || side.skippableDirty || signature != side.activeSignature) {
        side.skippableDirty = false;
        side.activeSignature = signature;
        side.skippable.resize(side.list.size());
        side.infoAt.resize(side.list.size());
        side.infoGeneration = side.actors.generation();
        for (std::size_t i = 0; i < side.list.size(); ++i) {
            ActorInfo* const info = side.actors.find(side.list[i]);
            side.infoAt[i] = info;
            side.skippable[i] = canSkip(side, info, side.list[i]) ? 1 : 0;
        }
    } else if (side.infoGeneration != side.actors.generation()) {
        side.infoGeneration = side.actors.generation();
        for (std::size_t i = 0; i < side.list.size() && i < side.infoAt.size(); ++i) side.infoAt[i] = side.actors.find(side.list[i]);
    }
    side.cursor = 0;
    g_inPass = true;
}

void BlockEntityOptimizer::endPass()
{
    if (!m_ready) return;
    if (!g_inPass) {
        if (g_side == 0 && !g_pending.empty()) {
            ++g_pass;
            collectPending(false);
        }
        return;
    }
    g_inPass = false;
    resolveConstantChecks(g_sides[g_side]);
    rebuildSide(g_sides[g_side]);
    if (g_side == 0) {
        ++g_pass;
        collectPending(false);
    }
}

}
