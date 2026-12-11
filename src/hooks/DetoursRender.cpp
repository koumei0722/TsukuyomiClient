#include "hooks/Detours.h"
#include "core/Logger.h"
#include "game/BlockWrite.h"
#include "game/DebugScreenWorld.h"
#include "game/FmodStats.h"
#include "game/GameData.h"
#include "game/CustomGuiScale.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "modules/DebugScreen.h"
#include "modules/AppleSkin.h"
#include "modules/ForceUnicodeFont.h"
#include "modules/EffectTimer.h"
#include "modules/NoRender.h"
#include "modules/BlockEntityOptimizer.h"
#include "modules/LocatorBar.h"
#include "modules/NameTags.h"
#include <Windows.h>
#include <intrin.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>
#include <utility>
#include <vector>
#include "hooks/DetoursInternal.h"

namespace tsukuyomi::hooks {
RenderCurrentFrameFn g_renderCurrentFrame = nullptr;
LegacyParticleInsertFn g_legacyParticleInsert = nullptr;
bool g_legacyParticlesReady = false;
LegacyParticleRenderFn g_legacyParticleRender = nullptr;
FmodSystemUpdateFn g_fmodSystemUpdate = nullptr;
HoverRendererRenderFn g_hoverRendererRender = nullptr;
HoverRendererRenderFn g_mobEffectsRendererRender = nullptr;
LocatorBar::RenderFn g_locatorBarRendererRender = nullptr;
LocatorBar::IconFn g_locatorBarIcon = nullptr;
NameTags::BuildTagFn g_nameTagBuild = nullptr;
MobEffectsLayoutFn g_mobEffectsLayout = nullptr;
HudRendererUpdateFn g_hungerRendererUpdate = nullptr;
HudRendererUpdateFn g_heartRendererUpdate = nullptr;
namespace {
std::uintptr_t g_legacyParticleSubmitBegin = 0;
std::uintptr_t g_legacyParticleSubmitEnd = 0;
}

void __fastcall detourHoverRendererRender(void* self, void* ctx, void* client, void* owner, int pass)
{
    if (g_hoverRendererRender != nullptr) {
        g_hoverRendererRender(self, ctx, client, owner, pass);
    }
    AppleSkin::instance().onHoverRender(self, ctx, client, owner);
}

void __fastcall detourMobEffectsRendererRender(void* self, void* ctx, void* client, void* owner, int pass)
{
    if (g_mobEffectsRendererRender != nullptr) {
        g_mobEffectsRendererRender(self, ctx, client, owner, pass);
    }
    EffectTimer::instance().onRendered(client, owner);
}

void __fastcall detourLocatorBarRendererRender(void* self, void* ctx, void* client, void* owner, int pass, void* area)
{
    LocatorBar::instance().onRender(g_locatorBarRendererRender, self, ctx, client, owner, pass, area);
}

void __fastcall detourLocatorBarIcon(void* a, void* mesh, void* texture, float x, float y, float u0, float v0, float u1,
                                     float v1, float w, float h, float scale, float alpha, std::uint32_t color,
                                     std::uint32_t tint, float s0, float s1)
{
    LocatorBar::instance().onIcon(g_locatorBarIcon, a, mesh, texture, x, y, u0, v0, u1, v1, w, h, scale, alpha, color,
                                  tint, s0, s1);
}

void* __fastcall detourNameTagBuild(void* a1, void* out, void* a3, void* a4, void* actor, const void* text,
                                    const float* position, float a8, const void* a9)
{
    return NameTags::instance().onBuildTag(g_nameTagBuild, a1, out, a3, a4, actor, text, position, a8, a9);
}

void __fastcall detourMobEffectsLayout(void* layout)
{
    EffectTimer::instance().beforeLayout(layout);
    if (g_mobEffectsLayout != nullptr) {
        g_mobEffectsLayout(layout);
    }
    EffectTimer::instance().afterLayout(layout);
}

std::uintptr_t __fastcall detourHungerRendererUpdate(void* self, void* a, void* b, void* c)
{
    const std::uintptr_t result = (g_hungerRendererUpdate != nullptr) ? g_hungerRendererUpdate(self, a, b, c) : 0;
    AppleSkin::instance().onHungerRendererUpdate(self);
    return result;
}

std::uintptr_t __fastcall detourHeartRendererUpdate(void* self, void* a, void* b, void* c)
{
    const std::uintptr_t result = (g_heartRendererUpdate != nullptr) ? g_heartRendererUpdate(self, a, b, c) : 0;
    AppleSkin::instance().onHeartRendererUpdate(self);
    return result;
}

void __fastcall detourLegacyParticleInsert(void* frameBuilder, void* description)
{
    if (NoRender::instance().particlesSuppressed()) {
        const auto back = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
        if (back >= g_legacyParticleSubmitBegin && back < g_legacyParticleSubmitEnd) {
            return;
        }
    }
    if (g_legacyParticleInsert != nullptr) {
        g_legacyParticleInsert(frameBuilder, description);
    }
}
namespace {

constexpr int kInsertShape[] = {
    0x55, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0xC8, 0x00, 0x00, 0x00, 0x48, 0x8D, 0xAC, 0x24, 0x80, 0x00,
    0x00, 0x00, 0x48, 0xC7, 0x45, 0x40, 0xFE, 0xFF, 0xFF, 0xFF, 0x48, 0x89, 0xD7, 0x48, 0x89, 0xCE, 0x8B,
    0x05, -1,   -1,   -1,   -1,   0x8B, 0x0D, -1,   -1,   -1,   -1,   0x65, 0x48, 0x8B, 0x14, 0x25, 0x58,
    0x00, 0x00, 0x00, 0x48, 0x8B, 0x0C, 0xCA, 0x3B, 0x81, 0x04, 0x00, 0x00, 0x00, 0x7F, -1,   0x48, 0x8D,
    0x0D, -1,   -1,   -1,   -1,   0x48, 0x89, 0x4D, 0x20, 0xC6, 0x45, 0x28, 0x00, 0x48, 0x8D, 0x5D, 0x30,
    0x48, 0xC7, 0x45, 0x38, 0x00, 0x00, 0x00, 0x00, 0xC6, 0x45, 0xE8, 0x00, 0x4C, 0x8D, 0x45, 0xB0, 0x48,
    0x89, 0xDA, 0xE8, -1,   -1,   -1,   -1,   0x88, 0x45, 0x28, 0x48, 0x89, 0x7D, 0x10, 0xC6, 0x45, 0x18,
    0x02, 0x48, 0x8B, 0x06, 0x48, 0x8B, 0x80};

bool functionBounds(const std::byte* inside, std::uintptr_t& begin, std::uintptr_t& end)
{
    DWORD64 base = 0;
    const PRUNTIME_FUNCTION entry =
        RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(inside), &base, nullptr);
    if (entry == nullptr || base == 0 || entry->EndAddress <= entry->BeginAddress) {
        return false;
    }
    begin = static_cast<std::uintptr_t>(base + entry->BeginAddress);
    end = static_cast<std::uintptr_t>(base + entry->EndAddress);
    return true;
}
}

std::byte* directCallTarget(const std::byte* at)
{
    if (static_cast<unsigned char>(*at) != 0xE8) {
        return nullptr;
    }
    std::int32_t rel = 0;
    std::memcpy(&rel, at + 1, sizeof(rel));
    auto* const target = const_cast<std::byte*>(at) + 5 + rel;
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    if (!memory::inGameModule(target) || !functionBounds(target, begin, end)
        || begin != reinterpret_cast<std::uintptr_t>(target)) {
        return nullptr;
    }
    return target;
}
namespace {

bool hasInsertShape(const std::byte* fn)
{
    for (std::size_t i = 0; i < std::size(kInsertShape); ++i) {
        if (kInsertShape[i] >= 0 && static_cast<int>(static_cast<unsigned char>(fn[i])) != kInsertShape[i]) {
            return false;
        }
    }
    return true;
}
}

std::byte* resolveLegacyParticleInsert()
{
    std::byte* const anchor = Scanner::instance().address(Target::LegacyParticleRender);
    std::uintptr_t anchorBegin = 0;
    std::uintptr_t anchorEnd = 0;
    if (anchor == nullptr || !functionBounds(anchor, anchorBegin, anchorEnd)) {
        return nullptr;
    }
    std::byte* submit = nullptr;
    int calls = 0;
    auto* const anchorStop = reinterpret_cast<std::byte*>(anchorEnd) - 5;
    for (auto* at = reinterpret_cast<std::byte*>(anchorBegin); at <= anchorStop; ++at) {
        std::byte* const target = directCallTarget(at);
        if (target == nullptr) {
            continue;
        }
        if (submit != nullptr && target != submit) {
            log().warn(L"NoRender: the legacy particle submit calls do not agree; particles from the "
                       L"legacy engine will stay visible");
            return nullptr;
        }
        submit = target;
        ++calls;
        at += 4;
    }
    std::uintptr_t submitBegin = 0;
    std::uintptr_t submitEnd = 0;
    if (submit == nullptr || calls < 2 || !functionBounds(submit, submitBegin, submitEnd)) {
        log().warn(L"NoRender: the legacy particle submit was not found ({} call(s))", calls);
        return nullptr;
    }
    std::byte* insert = nullptr;
    auto* const submitStop = reinterpret_cast<std::byte*>(submitEnd) - 5;
    for (auto* at = reinterpret_cast<std::byte*>(submitBegin); at <= submitStop; ++at) {
        std::byte* const target = directCallTarget(at);
        if (target == nullptr || !hasInsertShape(target)) {
            continue;
        }
        if (insert != nullptr && target != insert) {
            log().warn(L"NoRender: more than one legacy particle insert was found; leaving it alone");
            return nullptr;
        }
        insert = target;
        at += 4;
    }
    if (insert == nullptr) {
        log().warn(L"NoRender: the legacy particle insert was not found");
        return nullptr;
    }
    g_legacyParticleSubmitBegin = submitBegin;
    g_legacyParticleSubmitEnd = submitEnd;
    return insert;
}

void __fastcall detourRenderCurrentFrame(void* self, float delta)
{
    customguiscale::onFrame();
    ForceUnicodeFont::instance().onFrame();
    DebugScreen::onFrameRendered();
    GameData::instance().noteFrame();
    if (g_renderCurrentFrame != nullptr) {
        g_renderCurrentFrame(self, delta);
    }
}

void* __fastcall detourLegacyParticleRender(void* engine, void* out, void* a3, void* a4, void* a5, float a6)
{
    if (DebugScreen::wantsParticles()) {
        int legacy = 0;
        int dataDriven = 0;
        if (debugworld::countLegacyParticles(engine, legacy)
            && debugworld::countDataDrivenParticles(engine, a5, dataDriven)) {
            DebugScreen::onParticles(legacy + dataDriven);
        }
    }
    return g_legacyParticleRender != nullptr ? g_legacyParticleRender(engine, out, a3, a4, a5, a6) : out;
}

int __fastcall detourFmodSystemUpdate(void* system)
{
    const int result = g_fmodSystemUpdate != nullptr ? g_fmodSystemUpdate(system) : 0;
    if (DebugScreen::wantsSounds() && DebugScreen::soundSampleDue()) {
        fmodstats::Counts counts{};
        if (fmodstats::sample(system, counts)) {
            DebugScreen::onSounds(counts.statics, counts.streams, counts.cap, counts.loadedSounds,
                                  counts.memoryBytes);
        }
    }
    return result;
}
BeRenderLoopFn g_beRenderLoop = nullptr;

void __fastcall detourBeRenderLoop(void* renderer, void* ctx, unsigned int shadow)
{
    void* source = nullptr;
    if (renderer != nullptr) {
        auto* const at = static_cast<unsigned char*>(renderer) + 0x980;
        if (!memory::copyGuarded(at, &source, sizeof(source))) {
            source = nullptr;
        }
        observeBlockSourceMethods(source);
        blockwrite::noteRenderRegion(source);
    }
    BlockEntityOptimizer::instance().beginPass(renderer, (shadow & 0xFF) != 0);
    if (g_beRenderLoop != nullptr) {
        g_beRenderLoop(renderer, ctx, shadow);
    }
    BlockEntityOptimizer::instance().endPass();
}
LevelBuildDispatchFn g_levelBuildDispatch = nullptr;

bool readBuilderStats(void* params, int& pending, int& freeBuffers)
{
    __try {
        const auto* const builder = *reinterpret_cast<const std::uint8_t* const*>(static_cast<std::uint8_t*>(params) + 8);
        if (builder == nullptr) {
            return false;
        }
        const std::int64_t limit = *reinterpret_cast<const std::int64_t*>(builder + 0x70);
        const std::int64_t nearBuilds = *reinterpret_cast<const std::int64_t*>(builder + 0x78);
        const std::int64_t farBuilds = *reinterpret_cast<const std::int64_t*>(builder + 0x80);
        const auto poolBegin = *reinterpret_cast<const std::uintptr_t*>(builder + 0x88);
        const auto poolEnd = *reinterpret_cast<const std::uintptr_t*>(builder + 0x90);
        if (limit < 0 || limit > 4096 || nearBuilds < 0 || farBuilds < 0 || nearBuilds + farBuilds > 4096 || poolEnd < poolBegin
            || (poolEnd - poolBegin) % 8 != 0 || (poolEnd - poolBegin) / 8 > 4096) {
            return false;
        }
        pending = static_cast<int>(nearBuilds + farBuilds);
        freeBuffers = static_cast<int>((poolEnd - poolBegin) / 8);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                                   : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

void* __fastcall detourLevelBuildDispatch(void* ret, void* params, void* third, void* fourth)
{
    if (DebugScreen::wantsChunkRender()) {
        int pending = 0;
        int freeBuffers = 0;
        if (readBuilderStats(params, pending, freeBuffers)) {
            DebugScreen::onBuilderStats(pending, freeBuffers);
        }
    }
    return g_levelBuildDispatch != nullptr ? g_levelBuildDispatch(ret, params, third, fourth) : ret;
}
bool legacyParticlesAvailable() { return g_legacyParticlesReady; }
}
