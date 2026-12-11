#include "modules/BlockOverlay.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "core/Client.h"
#include "core/Strings.h"
#include "game/BlockHighlightLogic.h"
#include "game/GameScreen.h"
#include "game/WaypointLogic.h"
#include "hooks/HookManager.h"
#include "memory/Memory.h"
#include "memory/Patch.h"
#include "memory/Scanner.h"
#include "memory/Signatures.h"
#include "modules/AirPlace.h"
#include "modules/FullBlockHitbox.h"
#include "render/BoxRenderer.h"
#include "render/OutlineStroke.h"
#include "render/MeshKit.h"
#include "render/TessellatorLayout.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace tsukuyomi {

namespace {

using HitSelectFn = void(__fastcall*)(void* lrp, void* renderCtx, void* region, void* pos, std::uint64_t flag);
HitSelectFn g_original = nullptr;

constexpr std::string_view kSlotNames[] = {
    "selection_overlay",
    "selection_overlay_opaque",
    "selection_overlay_double_sided",
    "selection_box",
};
constexpr std::size_t kSlotCount = std::size(kSlotNames);
constexpr std::string_view kBeSlotNames[] = {
    "selection_overlay_block_entity.skinning",
    "selection_overlay_block_entity.skinning_color",
};
constexpr std::size_t kBeSlotCount = std::size(kBeSlotNames);
constexpr std::ptrdiff_t kScanBegin = 0xF00, kScanEnd = 0x1400;
constexpr std::ptrdiff_t kInfoHash = 0x10;
constexpr std::ptrdiff_t kColorDirty = 0x10;

constexpr std::string_view kMaterialNames[] = {"name_tag", "name_tag_depth_tested"};

meshkit::Material g_materials[std::size(kMaterialNames)]{};
bool g_materialTried[std::size(kMaterialNames)]{};
bool g_hashesReady = false;
void* g_slotsOf = nullptr;
bool g_slotsFound = false;
std::ptrdiff_t g_slots[kSlotCount]{};
std::uint64_t g_hashes[kSlotCount]{};
std::uint64_t g_beHashes[kBeSlotCount]{};
const std::byte* g_beSlotAt[kBeSlotCount]{};
bool g_beSlotsFound = false;
std::atomic<bool> g_beLogged{false};

bool g_swapping = false;
const float* g_outlineRgba = nullptr;
const float* g_overlayRgba = nullptr;
int g_draw = BlockOverlay::kGame;
std::uint8_t g_entryFlag = 0;

std::atomic<bool> g_broken{false};

bool readHash(const std::byte* lrp, std::ptrdiff_t offset, std::uint64_t& hash, bool probe)
{
    void* info = nullptr;
    if (!memory::copyGuarded(lrp + offset, &info, sizeof(info)) || info == nullptr) {
        return false;
    }
    const auto* const at = static_cast<const std::byte*>(info) + kInfoHash;
    if (probe && (reinterpret_cast<std::uintptr_t>(info) % alignof(void*) != 0 || !memory::isReadable(at, sizeof(hash)))) {
        return false;
    }
    return memory::copyGuarded(at, &hash, sizeof(hash));
}

bool findSlots(void* lrp)
{
    if (!g_hashesReady) {
        g_hashesReady = true;
        for (std::size_t i = 0; i < kSlotCount; ++i) {
            g_hashes[i] = meshkit::fnv1(kSlotNames[i]);
        }
        for (std::size_t i = 0; i < kBeSlotCount; ++i) {
            g_beHashes[i] = meshkit::fnv1(kBeSlotNames[i]);
        }
    }
    if (g_slotsOf == lrp) {
        return g_slotsFound;
    }
    g_slotsOf = lrp;
    g_slotsFound = false;
    g_beSlotsFound = false;
    const auto* const base = static_cast<const std::byte*>(lrp);
    if (!memory::isWritable(base + kScanBegin, static_cast<std::size_t>(kScanEnd - kScanBegin))) {
        return false;
    }
    bool found[kSlotCount]{};
    std::ptrdiff_t beSlots[kBeSlotCount]{};
    bool beFound[kBeSlotCount]{};
    for (std::ptrdiff_t off = kScanBegin; off + 16 <= kScanEnd; off += 8) {
        std::uint64_t hash = 0;
        if (!readHash(base, off, hash, true)) {
            continue;
        }
        for (std::size_t i = 0; i < kSlotCount; ++i) {
            if (!found[i] && hash == g_hashes[i]) {
                found[i] = true;
                g_slots[i] = off;
            }
        }
        for (std::size_t i = 0; i < kBeSlotCount; ++i) {
            if (!beFound[i] && hash == g_beHashes[i]) {
                beFound[i] = true;
                beSlots[i] = off;
            }
        }
    }
    if (beFound[0] && beFound[1]) {
        for (std::size_t i = 0; i < kBeSlotCount; ++i) {
            g_beSlotAt[i] = base + beSlots[i];
        }
        g_beSlotsFound = true;
    } else if (!g_beLogged.exchange(true)) {
        log().warn(L"BlockOverlay: the block entity selection materials were not found in LevelRendererPlayer ({} / {})",
                   beFound[0], beFound[1]);
    }
    for (const bool one : found) {
        if (!one) {
            return false;
        }
    }
    g_slotsFound = true;
    return true;
}

bool slotsStillMatch(void* lrp)
{
    const auto* const base = static_cast<const std::byte*>(lrp);
    for (std::size_t i = 0; i < kSlotCount; ++i) {
        std::uint64_t hash = 0;
        if (!readHash(base, g_slots[i], hash, false) || hash != g_hashes[i]) {
            return false;
        }
    }
    return true;
}

const meshkit::Material* ensureMaterial(std::size_t which)
{
    if (!g_materialTried[which]) {
        g_materialTried[which] = true;
        if (!meshkit::makeMaterial(meshkit::g_matGroup, kMaterialNames[which], g_materials[which])) {
            log().warn(L"BlockOverlay: the {} material could not be made (group {})", toUtf16(kMaterialNames[which]),
                       meshkit::g_matGroup != nullptr);
        }
    }
    return g_materials[which].ok ? &g_materials[which] : nullptr;
}

void tellBroken(const wchar_t* why)
{
    if (!g_broken.exchange(true)) {
        notice::failOnce("BlockOverlay.broken",
                         std::wstring(L"BlockOverlay: ") + why + L"; the selection is drawn as usual",
                         "BlockOverlay is not working: the selection materials were not found");
    }
}

class ScreenColorScope {
public:
    ScreenColorScope(void* screen, const float* rgba)
    {
        if (rgba == nullptr || screen == nullptr
            || !memory::copyGuarded(static_cast<const std::byte*>(screen) + tesslayout::kCtxColor, &m_color,
                                    sizeof(m_color))
            || m_color == nullptr || !memory::copyGuarded(m_color, m_saved, sizeof(m_saved))) {
            m_color = nullptr;
            return;
        }
        std::memcpy(m_color, rgba, sizeof(float) * 4);
        m_color[kColorDirty] = 1;
    }
    ~ScreenColorScope()
    {
        if (m_color != nullptr) {
            std::memcpy(m_color, m_saved, kColorDirty);
            m_color[kColorDirty] = 1;
        }
    }
    ScreenColorScope(const ScreenColorScope&) = delete;
    ScreenColorScope& operator=(const ScreenColorScope&) = delete;

private:
    unsigned char* m_color = nullptr;
    unsigned char m_saved[kColorDirty + 1]{};
};

using RenderMeshFn = void(__fastcall*)(void* screen, void* tess, const void* material, void* texture);
RenderMeshFn g_outlineRender = nullptr;

void __fastcall outlineRender(void* screen, void* tess, const void* material, void* texture)
{
    const ScreenColorScope color(screen, g_swapping ? g_outlineRgba : nullptr);
    g_outlineRender(screen, tess, material, texture);
}

using OverlayRenderFn = void(__fastcall*)(void* screen, void* tess, void* material, void* textures, void* a5);
OverlayRenderFn g_overlayRender = nullptr;

void __fastcall overlayRender(void* screen, void* tess, void* material, void* textures, void* a5)
{
    const ScreenColorScope color(screen, g_swapping ? g_overlayRgba : nullptr);
    g_overlayRender(screen, tess, material, textures, a5);
}

using OverlayItemFn = void*(__fastcall*)(void* item, void* matrix, void* mesh, void* a4, void* a5, void* material,
                                         void* color, std::uint64_t a8, void* a9, void* a10);
OverlayItemFn g_overlayItem = nullptr;

void* __fastcall overlayItem(void* item, void* matrix, void* mesh, void* a4, void* a5, void* material, void* color,
                             std::uint64_t a8, void* a9, void* a10)
{
    const float* const rgba = g_swapping ? g_overlayRgba : nullptr;
    unsigned char savedColor[sizeof(float) * 4]{};
    const bool changed = rgba != nullptr && color != nullptr && memory::copyGuarded(color, savedColor, sizeof(savedColor));
    if (changed) {
        std::memcpy(color, rgba, sizeof(savedColor));
    }
    __try {
        return g_overlayItem(item, matrix, mesh, a4, a5, material, color, a8, a9, a10);
    } __finally {
        if (changed) std::memcpy(color, savedColor, sizeof(savedColor));
    }
}

using OverlayTessellateFn = std::uint64_t(__fastcall*)(void* tessellator, void* tess, const void* block, const void* pos,
                                                       std::uint8_t flag);
OverlayTessellateFn g_overlayTessellate = nullptr;
std::ptrdiff_t g_tessRegion = 0;
bool g_allFaces = false;

std::uint64_t __fastcall overlayTessellate(void* tessellator, void* tess, const void* block, const void* pos,
                                           std::uint8_t flag)
{
    void* region = nullptr;
    void** const slot = g_swapping && g_allFaces && tessellator != nullptr && g_tessRegion != 0
                            ? reinterpret_cast<void**>(static_cast<std::byte*>(tessellator) + g_tessRegion)
                            : nullptr;
    if (slot == nullptr || !memory::copyGuarded(slot, &region, sizeof(region))) {
        return g_overlayTessellate(tessellator, tess, block, pos, flag);
    }
    *slot = nullptr;
    __try {
        return g_overlayTessellate(tessellator, tess, block, pos, flag);
    } __finally {
        *slot = region;
    }
}

using ThickEdgeFn = void(__fastcall*)(void* closure, const float* p0, const float* p1);
ThickEdgeFn g_thickEdge = nullptr;
using VertexFn = void(__fastcall*)(void* tess, float x, float y, float z);
VertexFn g_vertex = nullptr;
constexpr std::ptrdiff_t kEdgeTess = 0, kEdgeView = 0x08, kEdgeEye = 0x10, kEdgeWidth = 0x18;
constexpr unsigned char kEdgeReadsWidth[] = {0x48, 0x8B, 0x41, static_cast<unsigned char>(kEdgeWidth), 0xF3, 0x0F, 0x10, 0x00};
float g_thickPixels = 0.0F;
outlinestroke::Camera g_thickCamera;

void __fastcall thickEdge(void* closure, const float* p0, const float* p1)
{
    void* tess = nullptr;
    const float* viewAt = nullptr;
    const float* eyeAt = nullptr;
    float view[3]{}, eye[3]{}, a[3]{}, b[3]{};
    const auto* const base = static_cast<const std::byte*>(closure);
    if (!(g_thickPixels > 0.0F) || base == nullptr || !memory::copyGuarded(base + kEdgeTess, &tess, sizeof(tess))
        || !memory::copyGuarded(base + kEdgeView, &viewAt, sizeof(viewAt))
        || !memory::copyGuarded(base + kEdgeEye, &eyeAt, sizeof(eyeAt)) || tess == nullptr
        || !memory::copyGuarded(viewAt, view, sizeof(view)) || !memory::copyGuarded(eyeAt, eye, sizeof(eye))
        || !memory::copyGuarded(p0, a, sizeof(a)) || !memory::copyGuarded(p1, b, sizeof(b))) {
        g_thickEdge(closure, p0, p1);
        return;
    }
    double from[3]{}, to[3]{};
    for (int k = 0; k < 3; ++k) {
        from[k] = static_cast<double>(a[k]) - eye[k];
        to[k] = static_cast<double>(b[k]) - eye[k];
    }
    double quads[outlinestroke::kMaxQuads][4][3]{};
    const int count = outlinestroke::build(g_thickCamera, from, to, g_thickPixels, quads);
    const double edge[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    const double side[3] = {edge[1] * view[2] - edge[2] * view[1], edge[2] * view[0] - edge[0] * view[2],
                            edge[0] * view[1] - edge[1] * view[0]};
    const bool reversed = count > 0 && !outlinestroke::sameSide(g_thickCamera, quads[0][0], quads[0][1], from, side);
    for (int quad = 0; quad < count; ++quad) {
        for (int i = 0; i < 4; ++i) {
            const auto& corner = quads[quad][reversed ? 3 - i : i];
            g_vertex(tess, static_cast<float>(eye[0] + corner[0]), static_cast<float>(eye[1] + corner[1]),
                     static_cast<float>(eye[2] + corner[2]));
        }
    }
}

Patch g_thickModePatch;
Patch g_thickBranchPatch;
bool g_thickApplied = false;
int g_thickScaleMisses = 0;

void setThickBranch(bool want)
{
    if (want == g_thickApplied) return;
    if (want) {
        if (!g_thickBranchPatch.apply() || !g_thickModePatch.apply()) {
            g_thickModePatch.restore();
            g_thickBranchPatch.restore();
            return;
        }
    } else {
        g_thickModePatch.restore();
        g_thickBranchPatch.restore();
    }
    g_thickApplied = want;
}

bool readThickCamera()
{
    float eye[3]{};
    float vp[16]{};
    float screenWidth = 0.0F;
    float screenHeight = 0.0F;
    return boxes::cameraSnapshot(eye, vp) && gamescreen::pixelSize(screenWidth, screenHeight)
        && outlinestroke::makeCamera(vp, screenWidth, screenHeight, g_thickCamera);
}

void prepareThick(float px)
{
    const bool wanted = px > 1.0F && g_thickEdge != nullptr && g_vertex != nullptr && g_thickModePatch.valid() && g_thickBranchPatch.valid();
    g_thickPixels = wanted && readThickCamera() ? px : 0.0F;
    if (g_thickPixels > 0.0F || !wanted) {
        g_thickScaleMisses = 0;
    } else if (++g_thickScaleMisses == 600) {
        notice::failOnce("BlockOverlay.width",
                         L"BlockOverlay: the camera or the screen size could not be read; the outline is drawn at the game width",
                         "BlockOverlay: Outline width is not applied (the screen size could not be read)");
    }
    setThickBranch(g_thickPixels > 0.0F);
}

using OutlineDrawFn = void(__fastcall*)(void* lrp, void* ctx, const void* block, void* region, const void* pos);
using OverlayDrawFn = void(__fastcall*)(void* lrp, void* ctx, void* region, const void* block, const void* pos,
                                        std::uint8_t one, std::uint8_t flag);
OutlineDrawFn g_drawOutline = nullptr;
OverlayDrawFn g_drawOverlay = nullptr;

struct OutlineOption {
    std::int32_t clientField = 0;
    std::int32_t optionsSlot = 0;
    std::int32_t lookupSlot = 0;
    std::int32_t id = 0;
    std::int32_t overrideField = 0;
    std::uint8_t valueField = 0;
};
OutlineOption g_outlineOption;
bool readOutlineOption(void* lrp, bool& outline)
{
    const auto& option = g_outlineOption;
    if (lrp == nullptr || option.clientField == 0) return false;
    __try {
        void* const client = *reinterpret_cast<void**>(static_cast<std::byte*>(lrp) + option.clientField);
        auto** const clientTable = *static_cast<void***>(client);
        using GetOptions = void*(__fastcall*)(void*);
        void* const options = reinterpret_cast<GetOptions>(clientTable[option.optionsSlot / sizeof(void*)])(client);
        auto** const optionsTable = *static_cast<void***>(options);
        using Lookup = void(__fastcall*)(void*, void**, int);
        void* found = nullptr;
        reinterpret_cast<Lookup>(optionsTable[option.lookupSlot / sizeof(void*)])(options, &found, option.id);
        if (found == nullptr) return false;
        auto* current = static_cast<const std::byte*>(found);
        for (;;) {
            const auto* holder = *reinterpret_cast<const std::byte* const*>(current + 8);
            const auto* next = *reinterpret_cast<const std::byte* const*>(holder + option.overrideField);
            if (next == nullptr) break;
            current = next;
        }
        outline = static_cast<std::uint8_t>(current[option.valueField]) == 1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void __fastcall outlineSite(void* lrp, void* ctx, const void* block, void* region, const void* pos)
{
    if (g_draw == BlockOverlay::kOverlay || g_draw == BlockOverlay::kBoth) {
        g_drawOverlay(lrp, ctx, region, block, pos, 1, g_entryFlag);
    }
    if (g_draw != BlockOverlay::kOverlay) {
        g_drawOutline(lrp, ctx, block, region, pos);
    }
}

void __fastcall overlaySite(void* lrp, void* ctx, void* region, const void* block, const void* pos, std::uint8_t one,
                            std::uint8_t flag)
{
    if (g_draw != BlockOverlay::kOutline) {
        g_drawOverlay(lrp, ctx, region, block, pos, one, flag);
    }
    if (g_draw == BlockOverlay::kOutline || g_draw == BlockOverlay::kBoth) {
        g_drawOutline(lrp, ctx, block, region, pos);
    }
}

bool drawSubstitute(void* lrp, void* renderCtx, void* region, const void* pos, std::uint8_t flag, const void* substitute,
                    int draw)
{
    if (g_drawOutline == nullptr || g_drawOverlay == nullptr) return false;
    if (draw == BlockOverlay::kGame) {
        bool outline = false;
        if (!readOutlineOption(lrp, outline)) {
            notice::failOnce("BlockOverlay.outlineSelection", L"BlockOverlay: the selection could not be drawn because Outline Selection could not be read.", "BlockOverlay: the selection could not be drawn because Outline Selection could not be read.");
            return false;
        }
        draw = outline ? BlockOverlay::kOutline : BlockOverlay::kOverlay;
    }
    __try {
        if (draw == BlockOverlay::kOverlay || draw == BlockOverlay::kBoth) {
            g_drawOverlay(lrp, renderCtx, region, substitute, pos, 1, flag);
        }
        if (draw != BlockOverlay::kOverlay) g_drawOutline(lrp, renderCtx, substitute, region, pos);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void drawSelection(const BlockOverlay::Look& look, void* lrp, void* renderCtx, void* region, void* pos,
                   std::uint64_t flag, const void* substitute)
{
    g_draw = g_drawOutline != nullptr && g_drawOverlay != nullptr ? look.draw : BlockOverlay::kGame;
    g_entryFlag = static_cast<std::uint8_t>(flag);
    prepareThick(look.width);

    std::size_t first = kSlotCount;
    meshkit::MaterialPtr saved[kSlotCount]{};
    auto* const base = static_cast<std::byte*>(lrp);
    if (look.through || look.custom) {
        const meshkit::Material* const material = ensureMaterial(look.through ? 0 : 1);
        if (material == nullptr) {
            tellBroken(L"the name_tag material was not made");
        } else if (!findSlots(lrp) || !slotsStillMatch(lrp)) {
            g_slotsOf = nullptr;
            tellBroken(L"the selection materials were not found in LevelRendererPlayer");
        } else {
            first = g_overlayRender != nullptr && g_overlayItem != nullptr ? 0 : kSlotCount - 1;
            for (std::size_t i = first; i < kSlotCount; ++i) {
                std::memcpy(&saved[i], base + g_slots[i], sizeof(saved[i]));
                std::memcpy(base + g_slots[i], &material->ptr, sizeof(material->ptr));
            }
            g_outlineRgba = look.custom ? look.outline : nullptr;
            g_overlayRgba = look.custom ? look.overlay : BlockOverlay::kOverlayRgba;
            g_allFaces = look.through;
            g_swapping = true;
        }
    }
    if (substitute == nullptr) {
        g_original(lrp, renderCtx, region, pos, flag);
    } else if (!drawSubstitute(lrp, renderCtx, region, pos, static_cast<std::uint8_t>(flag), substitute,
                               g_drawOutline != nullptr && g_drawOverlay != nullptr ? look.draw : BlockOverlay::kGame)) {
        if (AirPlace::instance().outlineBlockAt(pos) != nullptr) {
            AirPlace::instance().noteOutlineBroken();
        } else {
            FullBlockHitbox::instance().noteOutlineBroken();
        }
    }
    g_swapping = false;
    g_allFaces = false;
    g_thickPixels = 0.0F;
    g_outlineRgba = nullptr;
    g_overlayRgba = nullptr;
    g_draw = BlockOverlay::kGame;
    for (std::size_t i = first; i < kSlotCount; ++i) {
        std::memcpy(base + g_slots[i], &saved[i], sizeof(saved[i]));
    }
}

using RenderCtxCtorFn = void*(__fastcall*)(void* ctx, void* screen, void* clientInstance, void* fourth);
using RenderCtxDtorFn = void(__fastcall*)(void* ctx);
RenderCtxCtorFn g_ctxCtor = nullptr;
RenderCtxDtorFn g_ctxDtor = nullptr;
constexpr std::ptrdiff_t kCtxClient = 0x18, kCtxFourth = 0x20, kCtxScreen = 0x28;
static_assert(kCtxFourth == kCtxClient + 8 && kCtxScreen == kCtxClient + 16);
constexpr std::size_t kRenderCtxSize = 0x200;

struct Pending {
    bool has = false;
    void* lrp = nullptr;
    void* client = nullptr;
    void* fourth = nullptr;
    void* screen = nullptr;
    void* region = nullptr;
    void* pos = nullptr;
    std::uint64_t flag = 0;
    const void* substitute = nullptr;
};
Pending g_pending;
int g_pendingMisses = 0;
std::atomic<bool> g_lateBroken{false};
std::atomic<bool> g_lateLogged{false};
std::atomic<bool> g_shuttingDown{false};

void __fastcall detourHitSelectDraw(void* lrp, void* renderCtx, void* region, void* pos, std::uint64_t flag)
{
    BlockOverlay& module = BlockOverlay::instance();
    const void* substitute = nullptr;
    if (lrp != nullptr && renderCtx != nullptr) {
        substitute = AirPlace::instance().outlineBlockAt(pos);
        if (substitute == nullptr) substitute = FullBlockHitbox::instance().outlineBlockAt(pos);
    }
    if (!module.enabled() || lrp == nullptr || renderCtx == nullptr || g_shuttingDown.load(std::memory_order_acquire)) {
        g_pending.has = false;
        if (substitute != nullptr && !g_shuttingDown.load(std::memory_order_acquire)) {
            drawSelection(BlockOverlay::Look{false, false, BlockOverlay::kGame, {}, {}}, lrp, renderCtx, region, pos,
                          flag, substitute);
            return;
        }
        if (!g_shuttingDown.load(std::memory_order_acquire)) setThickBranch(false);
        g_original(lrp, renderCtx, region, pos, flag);
        return;
    }
    const BlockOverlay::Look look = module.look();
    findSlots(lrp);
    if (look.through && g_ctxCtor != nullptr && g_ctxDtor != nullptr && !g_lateBroken.load(std::memory_order_relaxed)) {
        if (g_pending.has && ++g_pendingMisses >= 3) {
            g_lateBroken.store(true);
            log().warn(L"BlockOverlay: the name tag stage did not take the selection; it is drawn at the cursor stage "
                       L"(entities can cover it)");
        } else {
            void* fields[3]{};
            if (memory::copyGuarded(static_cast<const std::byte*>(renderCtx) + kCtxClient, fields, sizeof(fields))) {
                g_pending = {true, lrp, fields[0], fields[1], fields[2], region, pos, flag, substitute};
                return;
            }
        }
    }
    g_pending.has = false;
    drawSelection(look, lrp, renderCtx, region, pos, flag, substitute);
}

bool constructRenderCtx(void* ctx, void* screen, const Pending& p)
{
    __try {
        g_ctxCtor(ctx, screen, p.client, p.fourth);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

using BeSubmitFn = void(__fastcall*)(void* a1, void* a2, void* a3, void* a4, void* a5, const void* material, void* a7);
BeSubmitFn g_beSubmit = nullptr;

void __fastcall detourBeSubmit(void* a1, void* a2, void* a3, void* a4, void* a5, const void* material, void* a7)
{
    if (material != nullptr && g_beSlotsFound && (material == g_beSlotAt[0] || material == g_beSlotAt[1])
        && !g_shuttingDown.load(std::memory_order_acquire) && BlockOverlay::instance().enabled()
        && BlockOverlay::instance().look().draw == BlockOverlay::kOutline && g_drawOutline != nullptr) {
        return;
    }
    g_beSubmit(a1, a2, a3, a4, a5, material, a7);
}

struct CallSite {
    std::byte* site;
    std::byte* target;
};
std::vector<CallSite> directCalls(std::byte* function)
{
    std::vector<CallSite> out;
    ULONG64 imageBase = 0;
    if (function == nullptr) {
        return out;
    }
    const auto* const entry = RtlLookupFunctionEntry(reinterpret_cast<ULONG64>(function), &imageBase, nullptr);
    if (entry == nullptr) {
        return out;
    }
    auto* const begin = reinterpret_cast<std::byte*>(imageBase + entry->BeginAddress);
    auto* const end = reinterpret_cast<std::byte*>(imageBase + entry->EndAddress);
    if (begin != function || end - begin < 8 || !memory::isReadable(begin, static_cast<std::size_t>(end - begin))) {
        return out;
    }
    for (std::byte* at = begin; at + 5 <= end; ++at) {
        if (std::to_integer<unsigned>(*at) != 0xE8U) {
            continue;
        }
        auto* const target = static_cast<std::byte*>(memory::ripTarget(at, 1));
        if (target != nullptr && memory::inGameModule(target)) {
            out.push_back({at, target});
        }
    }
    return out;
}

constexpr unsigned char kLoadColorPointer[] = {0x4C, 0x8B, 0x79, static_cast<unsigned char>(tesslayout::kCtxColor)};
constexpr unsigned char kStoreColorArg[] = {0x4C, 0x89, 0x7C, 0x24, 0x30};
constexpr unsigned char kOverlayOneArg[] = {0xC6, 0x44, 0x24, 0x28, 0x01};

template <std::size_t N>
bool hasBytes(const std::byte* function, const unsigned char (&bytes)[N])
{
    ULONG64 imageBase = 0;
    const auto* const entry =
        function != nullptr ? RtlLookupFunctionEntry(reinterpret_cast<ULONG64>(function), &imageBase, nullptr) : nullptr;
    if (entry == nullptr) {
        return false;
    }
    const auto* const begin = reinterpret_cast<const unsigned char*>(imageBase + entry->BeginAddress);
    const auto* const end = reinterpret_cast<const unsigned char*>(imageBase + entry->EndAddress);
    if (!memory::isReadable(begin, static_cast<std::size_t>(end - begin))) {
        return false;
    }
    for (const unsigned char* at = begin; at + N <= end; ++at) {
        if (std::memcmp(at, bytes, N) == 0) {
            return true;
        }
    }
    return false;
}

std::vector<std::byte*> findInFunction(std::byte* function, const unsigned char* pattern, const unsigned char* mask,
                                       std::size_t size)
{
    std::vector<std::byte*> out;
    ULONG64 imageBase = 0;
    const auto* const entry =
        function != nullptr ? RtlLookupFunctionEntry(reinterpret_cast<ULONG64>(function), &imageBase, nullptr) : nullptr;
    if (entry == nullptr) {
        return out;
    }
    auto* const begin = reinterpret_cast<std::byte*>(imageBase + entry->BeginAddress);
    auto* const end = reinterpret_cast<std::byte*>(imageBase + entry->EndAddress);
    if (begin != function || !memory::isReadable(begin, static_cast<std::size_t>(end - begin))) {
        return out;
    }
    for (std::byte* at = begin; at + size <= end; ++at) {
        std::size_t i = 0;
        while (i < size && (mask[i] == 0 || std::to_integer<unsigned char>(at[i]) == pattern[i])) {
            ++i;
        }
        if (i == size) {
            out.push_back(at);
        }
    }
    return out;
}

template <std::size_t N>
bool bytesBefore(const std::byte* site, std::size_t span, const unsigned char (&bytes)[N])
{
    const auto* const end = reinterpret_cast<const unsigned char*>(site);
    const auto* const begin = end - span;
    if (!memory::isReadable(begin, span)) {
        return false;
    }
    for (const unsigned char* at = begin; at + N <= end; ++at) {
        if (std::memcmp(at, bytes, N) == 0) {
            return true;
        }
    }
    return false;
}

bool callsWithin(const std::byte* function, std::size_t span, const std::byte* callee)
{
    if (function == nullptr || callee == nullptr || !memory::isReadable(function, span)) {
        return false;
    }
    for (std::size_t i = 0; i + 5 <= span; ++i) {
        if (std::to_integer<unsigned>(function[i]) == 0xE8U && memory::ripTarget(function + i, 1) == callee) {
            return true;
        }
    }
    return false;
}

bool applyPair(Patch& a, Patch& b)
{
    if (a.valid() && b.valid() && a.apply() && b.apply()) {
        return true;
    }
    a.restore();
    b.restore();
    return false;
}

void toRgba(std::uint32_t rgb, int opacity, float out[4])
{
    out[0] = static_cast<float>((rgb >> 16) & 0xFF) / 255.0F;
    out[1] = static_cast<float>((rgb >> 8) & 0xFF) / 255.0F;
    out[2] = static_cast<float>(rgb & 0xFF) / 255.0F;
    out[3] = static_cast<float>(std::clamp(opacity, 0, 100)) / 100.0F;
}

std::uint32_t rainbowRgb(int speed)
{
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count();
    return highlight::rainbowRgb(static_cast<std::uint64_t>(ms), speed);
}

bool parseRgb(std::wstring_view typed, std::uint32_t& rgb)
{
    while (!typed.empty() && typed.front() == L' ') typed.remove_prefix(1);
    while (!typed.empty() && typed.back() == L' ') typed.remove_suffix(1);
    return !typed.empty() && waypoints::parseColor(toUtf8(typed), rgb);
}

constexpr const char* kDrawConfigNames[] = {"game", "outline", "overlay", "both"};

}

BlockOverlay& BlockOverlay::instance()
{
    static BlockOverlay module;
    return module;
}

void BlockOverlay::drawLate(void* lrp, void* screen)
{
    if (!g_pending.has || g_pending.lrp != lrp || screen == nullptr) {
        return;
    }
    const Pending pending = g_pending;
    g_pending.has = false;
    g_pendingMisses = 0;
    if (!instance().enabled() || g_shuttingDown.load(std::memory_order_acquire)) {
        return;
    }
    if (!g_lateLogged.exchange(true)) {
        log().info(L"BlockOverlay: the selection is drawn at the name tag stage (the screen context {} the cursor stage's)",
                   screen == pending.screen ? L"is" : L"differs from");
    }
    alignas(16) unsigned char ctx[kRenderCtxSize]{};
    if (!constructRenderCtx(ctx, screen, pending)) {
        g_lateBroken.store(true);
        log().warn(L"BlockOverlay: making the selection render context faulted; it is drawn at the cursor stage");
        return;
    }
    drawSelection(instance().look(), lrp, ctx, pending.region, pending.pos, pending.flag, pending.substitute);
    g_ctxDtor(ctx);
}

BlockOverlay::Look BlockOverlay::look() const
{
    Look out;
    out.through = m_through.load(std::memory_order_acquire);
    out.custom = m_custom.load(std::memory_order_acquire) && m_overlayColored.load(std::memory_order_acquire)
                 && m_outlineColored.load(std::memory_order_acquire);
    out.draw = std::clamp(m_draw.load(std::memory_order_acquire), 0, kDrawCount - 1);
    std::uint32_t outlineRgb = m_outlineRgb.load(std::memory_order_acquire);
    std::uint32_t overlayRgb = m_overlayRgb.load(std::memory_order_acquire);
    if (m_rainbow.load(std::memory_order_acquire)) {
        outlineRgb = overlayRgb = rainbowRgb(m_rainbowSpeed.load(std::memory_order_acquire));
    }
    toRgba(outlineRgb, m_outlineOpacity.load(std::memory_order_acquire), out.outline);
    toRgba(overlayRgb, m_overlayOpacity.load(std::memory_order_acquire), out.overlay);
    out.width = m_widthReady.load(std::memory_order_acquire)
                    ? std::clamp(m_outlineWidth.load(std::memory_order_acquire), 1.0F, kMaxOutlineWidth)
                    : kDefaultOutlineWidth;
    return out;
}

MenuItem BlockOverlay::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    children.push_back(menu::toggle(
        L"Through blocks", [this] { return m_through.load(); }, [this] { m_through.store(!m_through.load()); }));
    MenuItem draw = menu::choice(
        L"Draw", {L"Game setting", L"Outline", L"Overlay", L"Both"}, [this] { return m_draw.load(); },
        [this](int value) { m_draw.store(std::clamp(value, 0, kDrawCount - 1)); });
    draw.available = [this] { return m_drawPatched.load(); };
    children.push_back(std::move(draw));
    MenuItem custom = menu::toggle(
        L"Custom colors", [this] { return m_custom.load(); }, [this] { m_custom.store(!m_custom.load()); });
    custom.available = [this] { return m_outlineColored.load() && m_overlayColored.load(); };
    children.push_back(std::move(custom));
    MenuItem width = menu::number(
        L"Outline width", [this] { return m_outlineWidth.load(); },
        [this](float value) {
            if (std::isfinite(value)) m_outlineWidth.store(std::clamp(value, 1.0F, kMaxOutlineWidth));
        },
        false, 1.0F, kMaxOutlineWidth);
    width.available = [this] { return m_widthReady.load(); };
    children.push_back(std::move(width));

    const auto colorRow = [this](const wchar_t* label, std::atomic<std::uint32_t>& rgb) {
        MenuItem item = menu::text(
            label, [&rgb] { return toUtf16(waypoints::formatColor(rgb.load())); },
            [&rgb](std::wstring typed) {
                std::uint32_t parsed = 0;
                if (parseRgb(typed, parsed)) rgb.store(parsed & 0xFFFFFF);
            },
            TextInputKind::FreeText);
        item.textOnCommit = true;
        item.available = [this] { return m_custom.load() && !m_rainbow.load(); };
        return item;
    };
    const auto opacityRow = [this](const wchar_t* label, std::atomic<int>& opacity) {
        MenuItem item = menu::number(
            label, [&opacity] { return static_cast<float>(opacity.load()); },
            [&opacity](float value) {
                if (std::isfinite(value)) opacity.store(std::clamp(static_cast<int>(std::lround(value)), 0, 100));
            },
            true, 0.0F, 100.0F);
        item.available = [this] { return m_custom.load(); };
        return item;
    };
    MenuItem rainbow = menu::toggle(
        L"Rainbow", [this] { return m_rainbow.load(); }, [this] { m_rainbow.store(!m_rainbow.load()); });
    rainbow.available = [this] { return m_custom.load(); };
    children.push_back(std::move(rainbow));
    MenuItem speed = menu::number(
        L"Rainbow speed", [this] { return static_cast<float>(m_rainbowSpeed.load()); },
        [this](float value) {
            if (std::isfinite(value)) m_rainbowSpeed.store(std::clamp(static_cast<int>(std::lround(value)), 1, 10));
        },
        true, 1.0F, 10.0F);
    speed.available = [this] { return m_custom.load() && m_rainbow.load(); };
    children.push_back(std::move(speed));
    children.push_back(colorRow(L"Outline color", m_outlineRgb));
    children.push_back(opacityRow(L"Outline opacity", m_outlineOpacity));
    children.push_back(colorRow(L"Overlay color", m_overlayRgb));
    children.push_back(opacityRow(L"Overlay opacity", m_overlayOpacity));

    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void BlockOverlay::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_through.store(Config::getBool(section, "throughBlocks", true));
    m_custom.store(Config::getBool(section, "customColors", false));
    int draw = kGame;
    if (const auto it = section.find("draw"); it != section.end() && it->is_string()) {
        const std::string text = it->get<std::string>();
        for (int i = 0; i < kDrawCount; ++i) {
            if (text == kDrawConfigNames[i]) draw = i;
        }
    }
    m_draw.store(draw);
    const auto color = [&section](const char* key, std::atomic<std::uint32_t>& out, std::uint32_t fallback) {
        std::uint32_t rgb = fallback;
        if (const auto it = section.find(key); it != section.end() && it->is_string()) {
            if (!waypoints::parseColor(it->get<std::string>(), rgb)) rgb = fallback;
        }
        out.store(rgb & 0xFFFFFF);
    };
    color("outlineColor", m_outlineRgb, kDefaultOutlineRgb);
    color("overlayColor", m_overlayRgb, kDefaultOverlayRgb);
    m_outlineOpacity.store(std::clamp(Config::getInt(section, "outlineOpacity", kDefaultOutlineOpacity), 0, 100));
    m_overlayOpacity.store(std::clamp(Config::getInt(section, "overlayOpacity", kDefaultOverlayOpacity), 0, 100));
    m_rainbow.store(Config::getBool(section, "rainbow", false));
    m_rainbowSpeed.store(std::clamp(Config::getInt(section, "rainbowSpeed", kDefaultRainbowSpeed), 1, 10));
    const float width = Config::getFloat(section, "outlineWidth", kDefaultOutlineWidth);
    m_outlineWidth.store(std::isfinite(width) ? std::clamp(width, 1.0F, kMaxOutlineWidth) : kDefaultOutlineWidth);
}

void BlockOverlay::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["throughBlocks"] = m_through.load();
    section["draw"] = kDrawConfigNames[std::clamp(m_draw.load(), 0, kDrawCount - 1)];
    section["customColors"] = m_custom.load();
    section["outlineColor"] = waypoints::formatColor(m_outlineRgb.load());
    section["outlineOpacity"] = m_outlineOpacity.load();
    section["overlayColor"] = waypoints::formatColor(m_overlayRgb.load());
    section["overlayOpacity"] = m_overlayOpacity.load();
    section["rainbow"] = m_rainbow.load();
    section["rainbowSpeed"] = m_rainbowSpeed.load();
    section["outlineWidth"] = m_outlineWidth.load();
}

void BlockOverlay::installHook(HookManager& hooks)
{
    const Scanner& scanner = Scanner::instance();
    std::byte* const entry = scanner.address(Target::HitSelectDraw);
    std::byte* const outline = scanner.address(Target::BlockOutlineDraw);
    if (entry == nullptr) {
        notice::failOnce("BlockOverlay.signature",
                         L"BlockOverlay: unavailable because its required signature was not found.",
                         "BlockOverlay: unavailable because its required signature was not found.");
        return;
    }
    constexpr unsigned char kOptionChain[] = {0x48, 0x8B, 0x49, 0x08, 0x48, 0x8B, 0x89};
    constexpr unsigned char kValueCompare[] = {0x80, 0x78};
    if (memory::isReadable(entry, 0xB7) && hasBytes(entry + 0xA3, kOptionChain)
        && hasBytes(entry + 0xB3, kValueCompare)) {
        OutlineOption option;
        std::memcpy(&option.clientField, entry + 0x5B, sizeof(option.clientField));
        std::memcpy(&option.optionsSlot, entry + 0x65, sizeof(option.optionsSlot));
        std::memcpy(&option.lookupSlot, entry + 0x75, sizeof(option.lookupSlot));
        std::memcpy(&option.id, entry + 0x83, sizeof(option.id));
        std::memcpy(&option.overrideField, entry + 0xAA, sizeof(option.overrideField));
        option.valueField = static_cast<std::uint8_t>(entry[0xB5]);
        if (option.clientField > 0 && option.clientField % 8 == 0
            && option.optionsSlot > 0 && option.optionsSlot % 8 == 0
            && option.lookupSlot > 0 && option.lookupSlot % 8 == 0
            && option.id > 0 && option.overrideField > 0 && option.overrideField % 8 == 0
            && option.valueField > 0 && entry[0xB6] == std::byte{1}) {
            g_outlineOption = option;
        }
    }
    const std::vector<CallSite> calls = directCalls(entry);
    std::byte* overlay = nullptr;
    std::byte* outlineCall = nullptr;
    std::byte* overlayCall = nullptr;
    for (std::size_t i = 0; i < calls.size(); ++i) {
        if (calls[i].target == outline) {
            outlineCall = calls[i].site;
            if (i + 1 < calls.size()) {
                overlay = calls[i + 1].target;
                overlayCall = calls[i + 1].site;
            }
            break;
        }
    }
    if (outlineCall == nullptr) {
        notice::failOnce("BlockOverlay.verify",
                         L"BlockOverlay: the selection entry does not call the block outline draw; it is off",
                         "BlockOverlay is off: the selection drawing was not found");
        return;
    }
    const std::byte* const tessEnd = scanner.address(Target::TessellatorEnd);
    const std::byte* const immediate = scanner.address(Target::RenderMeshImmediately);

    const std::vector<CallSite> overlayCalls = directCalls(overlay);
    std::byte* renderSite = nullptr;
    int renderSites = 0;
    for (const CallSite& call : overlayCalls) {
        if (call.target != immediate && callsWithin(call.target, 0xA0, tessEnd)) {
            renderSite = call.site;
            ++renderSites;
        }
    }
    std::byte* itemSite = nullptr;
    int itemSites = 0;
    if (!overlayCalls.empty() && hasBytes(overlay, kLoadColorPointer)) {
        for (const CallSite& call : overlayCalls) {
            if (bytesBefore(call.site, 0x40, kStoreColorArg)) {
                itemSite = call.site;
                ++itemSites;
            }
        }
    }
    void* renderOriginal = nullptr;
    void* itemOriginal = nullptr;
    if (renderSites == 1 && itemSites == 1) {
        m_overlayPatch = makeDirectCallPatch(renderSite, reinterpret_cast<const void*>(&overlayRender), &renderOriginal,
                                             "BlockOverlay.overlayColor");
        m_overlayItemPatch = makeDirectCallPatch(itemSite, reinterpret_cast<const void*>(&overlayItem), &itemOriginal,
                                                 "BlockOverlay.overlayItemColor");
        g_overlayRender = reinterpret_cast<OverlayRenderFn>(renderOriginal);
        g_overlayItem = reinterpret_cast<OverlayItemFn>(itemOriginal);
        if (renderOriginal == nullptr || itemOriginal == nullptr || !applyPair(m_overlayPatch, m_overlayItemPatch)) {
            g_overlayRender = nullptr;
            g_overlayItem = nullptr;
        }
    }
    m_overlayColored.store(g_overlayRender != nullptr && g_overlayItem != nullptr);
    if (!m_overlayColored.load()) {
        notice::failOnce("BlockOverlay.overlay",
                         std::format(L"BlockOverlay: the overlay draw calls were not found (immediate {} / "
                                     L"deferred {}); the overlay keeps its look and colors cannot be changed",
                                     renderSites, itemSites),
                         "BlockOverlay: the overlay keeps its look (only the outline is changed)");
    }

    {
        constexpr unsigned char kLoadRegion[] = {0x49, 0x8B, 0x4E, 0x08};
        constexpr unsigned char kLoadMask[] = {1, 1, 1, 1};
        constexpr unsigned char kStoreRegion[] = {0x49, 0x89, 0x8E};
        constexpr unsigned char kTessCall[] = {0xC6, 0x44, 0x24, 0x20, 0x00, 0x4C, 0x89, 0xF1, 0x4C, 0x89,
                                               0xE2, 0x4C, 0x8B, 0x85, 0x00, 0x00, 0x00, 0x00, 0xE8};
        constexpr unsigned char kTessMask[] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1};
        constexpr std::size_t kTessCallAt = sizeof(kTessCall) - 1;
        std::int32_t disp = 0;
        int stores = 0;
        for (std::byte* load : findInFunction(overlay, kLoadRegion, kLoadMask, sizeof(kLoadRegion))) {
            for (std::byte* at = load + sizeof(kLoadRegion); at < load + 0x40; ++at) {
                if (std::memcmp(at, kStoreRegion, sizeof(kStoreRegion)) == 0) {
                    std::memcpy(&disp, at + sizeof(kStoreRegion), sizeof(disp));
                    ++stores;
                    break;
                }
            }
        }
        const std::vector<std::byte*> tessCalls = findInFunction(overlay, kTessCall, kTessMask, sizeof(kTessCall));
        if (stores == 1 && disp > 0x100 && disp < 0x10000 && tessCalls.size() == 1) {
            void* original = nullptr;
            m_overlayFacesPatch = makeDirectCallPatch(tessCalls[0] + kTessCallAt,
                                                      reinterpret_cast<const void*>(&overlayTessellate), &original,
                                                      "BlockOverlay.overlayAllFaces");
            g_tessRegion = disp;
            g_overlayTessellate = reinterpret_cast<OverlayTessellateFn>(original);
            if (original == nullptr || !m_overlayFacesPatch.valid() || !m_overlayFacesPatch.apply()) {
                m_overlayFacesPatch.restore();
                g_overlayTessellate = nullptr;
                g_tessRegion = 0;
            }
        }
        if (g_overlayTessellate == nullptr) {
            notice::failOnce("BlockOverlay.faces",
                             std::format(L"BlockOverlay: the overlay shape call was not found (region stores {} / "
                                         L"calls {}); faces hidden by neighbours are not drawn through blocks",
                                         stores, tessCalls.size()),
                             "BlockOverlay: hidden faces of the overlay are not drawn through blocks");
        } else {
            log().info(L"BlockOverlay: the overlay draws hidden faces through blocks");
        }
    }

    std::byte* outlineRenderSite = nullptr;
    int outlineRenderSites = 0;
    for (const CallSite& call : directCalls(outline)) {
        if (call.target == immediate) {
            outlineRenderSite = call.site;
            ++outlineRenderSites;
        }
    }
    if (outlineRenderSites == 1) {
        void* original = nullptr;
        m_outlinePatch = makeDirectCallPatch(outlineRenderSite, reinterpret_cast<const void*>(&outlineRender), &original,
                                             "BlockOverlay.outlineColor");
        g_outlineRender = reinterpret_cast<RenderMeshFn>(original);
        if (original == nullptr || !m_outlinePatch.valid() || !m_outlinePatch.apply()) {
            m_outlinePatch.restore();
            g_outlineRender = nullptr;
        }
    }
    m_outlineColored.store(g_outlineRender != nullptr);
    if (!m_outlineColored.load()) {
        notice::failOnce("BlockOverlay.outline",
                         std::format(L"BlockOverlay: the outline draw call was not found ({}); colors cannot be changed",
                                     outlineRenderSites),
                         "BlockOverlay: colors cannot be changed");
    }

    {
        constexpr unsigned char kModePattern[] = {0xFF, 0x15, 0, 0, 0, 0, 0x3C, 0, 0x75};
        constexpr unsigned char kModeMask[] = {1, 1, 0, 0, 0, 0, 1, 0, 1};
        constexpr std::size_t kModeJne = sizeof(kModePattern) - 1;
        std::byte* edge = nullptr;
        std::vector<std::byte*> edgeCalls;
        {
            const std::vector<CallSite> outlineCalls = directCalls(outline);
            for (const CallSite& call : outlineCalls) {
                const auto count = std::count_if(outlineCalls.begin(), outlineCalls.end(),
                                                 [&call](const CallSite& other) { return other.target == call.target; });
                if (count == 12 && hasBytes(call.target, kEdgeReadsWidth)) {
                    edge = call.target;
                    break;
                }
            }
            for (const CallSite& call : outlineCalls) {
                if (call.target == edge) edgeCalls.push_back(call.site);
            }
        }
        std::byte* modeJne = nullptr;
        std::byte* branchJne = nullptr;
        int shapes = 0;
        for (std::byte* hit : findInFunction(outline, kModePattern, kModeMask, sizeof(kModePattern))) {
            std::byte* const jne = hit + kModeJne;
            std::byte* const lines = jne + 2 + static_cast<std::int8_t>(std::to_integer<unsigned char>(jne[1]));
            for (std::byte* at = jne + 2; at + 6 <= jne + 2 + 0x7F && at + 6 <= lines; ++at) {
                if (std::to_integer<unsigned>(at[0]) != 0x0FU || std::to_integer<unsigned>(at[1]) != 0x85U) continue;
                std::int32_t rel = 0;
                std::memcpy(&rel, at + 2, sizeof(rel));
                std::byte* const thick = at + 6 + rel;
                const bool callsInside = !edgeCalls.empty() && std::all_of(edgeCalls.begin(), edgeCalls.end(),
                                                                           [thick](std::byte* site) { return site > thick; });
                if (thick > lines && callsInside) {
                    modeJne = jne;
                    branchJne = at;
                    ++shapes;
                    break;
                }
            }
        }
        if (edge != nullptr) {
            const std::vector<CallSite> edgeInner = directCalls(edge);
            for (const CallSite& call : edgeInner) {
                if (std::count_if(edgeInner.begin(), edgeInner.end(),
                                  [&call](const CallSite& other) { return other.target == call.target; }) == 3) {
                    g_vertex = reinterpret_cast<VertexFn>(call.target);
                    break;
                }
            }
        }
        if (edge != nullptr && g_vertex != nullptr && shapes == 1) {
            const auto toBranch = static_cast<unsigned char>(branchJne - (modeJne + 2));
            g_thickModePatch = makeAtomicPatch(modeJne, {std::byte{0xEB}, std::byte{toBranch}}, "BlockOverlay.thickMode");
            g_thickBranchPatch = makeAtomicPatch(branchJne, {std::byte{0x3E}, std::byte{0xE9}}, "BlockOverlay.thickBranch");
            if (g_thickModePatch.valid() && g_thickBranchPatch.valid()
                && hooks.create(edge, reinterpret_cast<void*>(&thickEdge), reinterpret_cast<void**>(&g_thickEdge),
                                L"BlockOutlineEdge")) {
                m_widthReady.store(true);
            } else {
                g_thickModePatch = Patch();
                g_thickBranchPatch = Patch();
                g_thickEdge = nullptr;
            }
        }
        if (!m_widthReady.load()) {
            notice::failOnce("BlockOverlay.thick",
                             std::format(L"BlockOverlay: the thick outline branch was not found (edge {} / vertex {} / branches {}); "
                                         L"Outline width is unavailable",
                                         edge != nullptr, g_vertex != nullptr, shapes),
                             "BlockOverlay: Outline width is unavailable");
        } else {
            log().info(L"BlockOverlay: found the thick outline branch");
        }
    }

    if (overlayCall != nullptr && outlineCall < overlayCall && bytesBefore(overlayCall, 0x20, kOverlayOneArg)) {
        void* outlineOriginal = nullptr;
        void* overlayOriginal = nullptr;
        m_drawOutlinePatch = makeDirectCallPatch(outlineCall, reinterpret_cast<const void*>(&outlineSite),
                                                 &outlineOriginal, "BlockOverlay.drawOutline");
        m_drawOverlayPatch = makeDirectCallPatch(overlayCall, reinterpret_cast<const void*>(&overlaySite),
                                                 &overlayOriginal, "BlockOverlay.drawOverlay");
        g_drawOutline = reinterpret_cast<OutlineDrawFn>(outlineOriginal);
        g_drawOverlay = reinterpret_cast<OverlayDrawFn>(overlayOriginal);
        if (outlineOriginal == nullptr || overlayOriginal == nullptr
            || !applyPair(m_drawOutlinePatch, m_drawOverlayPatch)) {
            g_drawOutline = nullptr;
            g_drawOverlay = nullptr;
        }
    }
    m_drawPatched.store(g_drawOutline != nullptr && g_drawOverlay != nullptr);
    if (!m_drawPatched.load()) {
        notice::failOnce("BlockOverlay.draw",
                         L"BlockOverlay: the outline / overlay calls in the selection entry were not found; "
                         L"Draw follows the game setting",
                         "BlockOverlay: Draw follows the game setting");
    }

    if (std::byte* const site = scanner.address(Target::SelectionCursorSite)) {
        constexpr unsigned char kCtorStores[] = {0x4C, 0x89, 0x41, 0x18, 0x4C, 0x89, 0x49, 0x20, 0x48, 0x89, 0x51, 0x28};
        constexpr std::ptrdiff_t kCtorCall = 0x0E, kEntryCall = 0x40, kDtorCall = 0x4A;
        const auto isCall = [site](std::ptrdiff_t at) { return std::to_integer<unsigned>(site[at]) == 0xE8U; };
        const bool shaped = isCall(kCtorCall) && isCall(kEntryCall) && isCall(kDtorCall);
        auto* const ctor = shaped ? static_cast<std::byte*>(memory::ripTarget(site + kCtorCall, 1)) : nullptr;
        auto* const dtor = shaped ? static_cast<std::byte*>(memory::ripTarget(site + kDtorCall, 1)) : nullptr;
        if (shaped && memory::ripTarget(site + kEntryCall, 1) == entry && ctor != nullptr && dtor != nullptr
            && memory::inGameModule(ctor) && memory::inGameModule(dtor) && bytesBefore(ctor + 0x40, 0x40, kCtorStores)) {
            g_ctxCtor = reinterpret_cast<RenderCtxCtorFn>(ctor);
            g_ctxDtor = reinterpret_cast<RenderCtxDtorFn>(dtor);
        }
    }
    if (g_ctxCtor == nullptr) {
        notice::failOnce("BlockOverlay.late",
                         L"BlockOverlay: the selection render context was not found; entities can cover the selection",
                         "BlockOverlay: entities can cover the selection");
    }

    if (std::byte* const submit = scanner.address(Target::BlockActorMeshSubmit)) {
        hooks.create(submit, reinterpret_cast<void*>(&detourBeSubmit), reinterpret_cast<void**>(&g_beSubmit),
                     L"BlockActorMeshSubmit");
    } else {
        notice::failOnce("BlockOverlay.blockEntity",
                         L"BlockOverlay: the block entity mesh submit was not found; chests keep their overlay with Draw Outline",
                         "BlockOverlay: chests keep their overlay with Draw Outline");
    }

    if (hooks.create(entry, reinterpret_cast<void*>(&detourHitSelectDraw), reinterpret_cast<void**>(&g_original),
                     L"HitSelectDraw")) {
        m_hooked.store(true, std::memory_order_release);
    }
}

void BlockOverlay::shutdown()
{
    g_shuttingDown.store(true, std::memory_order_release);
    Patch* const patches[] = {&m_drawOutlinePatch, &m_drawOverlayPatch, &m_outlinePatch, &m_overlayPatch,
                              &m_overlayItemPatch, &m_overlayFacesPatch, &g_thickModePatch, &g_thickBranchPatch};
    bool restored = true;
    for (Patch* patch : patches) {
        if (patch->applied() && !patch->restore()) restored = false;
    }
    if (!restored) {
        Client::instance().markUnsafeToUnload();
        notice::failOnce("BlockOverlay.unload", L"BlockOverlay: the selection patches could not all be restored",
                         modtext::Text{"tsukuyomi.notice.BlockOverlay.unload", "A selection patch is still in use. The DLL will stay loaded."});
    }
}

}
