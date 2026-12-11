#include "game/SchematicWorld.h"
#include "hooks/Detours.h"
#include "config/WriteSwitches.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/BuildOver.h"
#include "game/InventoryResync.h"
#include "game/ChatCommand.h"
#include "game/ContainerUi.h"
#include "game/FmodStats.h"
#include "game/TradeUi.h"
#include "game/GameData.h"
#include "game/SessionTickLayout.h"
#include "game/UiSound.h"
#include "game/ItemStackRequest.h"
#include "game/UiProbe.h"
#include "game/OreUiScript.h"
#include "input/GamePointer.h"
#include "game/CustomGuiScale.h"
#include "game/CraftAmount.h"
#include "game/PlaceAmount.h"
#include "input/GameButtons.h"
#include "hooks/HookManager.h"
#include "hooks/HookEngine.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "modules/ModuleManager.h"
#include "modules/DebugScreen.h"
#include "modules/ClickGui.h"
#include "modules/HUDEditor.h"
#include "modules/DebugKeys.h"
#include "game/GameModeState.h"
#include "game/UiReload.h"
#include "game/GameModeWheel.h"
#include "modules/AirPlace.h"
#include "modules/AngleSnap.h"
#include "modules/Zoom.h"
#include "modules/AntiEffect.h"
#include "modules/AutoTool.h"
#include "modules/CreativeNoClip.h"
#include "modules/HandRestock.h"
#include "modules/ContainerRestock.h"
#include "modules/PlayerList.h"
#include "modules/DeathLogger.h"
#include "bot/BotHooks.h"
#include "bot/BotModule.h"
#include "bot/GamePlayer.h"
#include "modules/AppleSkin.h"
#include "modules/ArmorHUD.h"
#include "modules/LookInfo.h"
#include "modules/OffhandSwap.h"
#include "modules/ItemScroller.h"
#include "modules/FreeCamera.h"
#include "modules/Fullbright.h"
#include "modules/BlockOverlay.h"
#include "modules/NoRender.h"
#include "modules/ToggleSneakSprint.h"
#include "modules/Schematica.h"
#include "modules/Replay.h"
#include "modules/TerrainCache.h"
#include "modules/FastBlockPlacement.h"
#include "modules/FlexiblePlacement.h"
#include "modules/IgnoreBlock.h"
#include "modules/WorldEdit.h"
#include "modules/DebugStick.h"
#include "modules/LightOverlay.h"
#include "modules/RedstoneSignal.h"
#include "modules/LiquidView.h"
#include "modules/BlockHighlight.h"
#include "modules/BlockEntityOptimizer.h"
#include "modules/FullBlockHitbox.h"
#include "modules/JEI.h"
#include "modules/LocatorBar.h"
#include "modules/MiniMap.h"
#include "modules/NameTags.h"
#include "modules/Waypoints.h"
#include "game/LookPlacement.h"
#include "render/BoxRenderer.h"
#include "render/Overlay.h"
#include "render/WorldMesh.h"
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

namespace tsukuyomi {
namespace hooks {

static void refreshHookGroups();
}

extern "C" {

void tsukuyomiCameraTrampolineEntry();
void* tsukuyomiCameraTrampoline = nullptr;

void tsukuyomiPlayerViewTrampolineEntry();
void* tsukuyomiPlayerViewTrampoline = nullptr;

void tsukuyomiPacketSendTrampolineEntry();
void* tsukuyomiPacketSendTrampoline = nullptr;

void tsukuyomiSessionTickFirstEntry();
void tsukuyomiSessionTickCatchupEntry();
void* tsukuyomiSessionTickFirstTrampoline = nullptr;
void* tsukuyomiSessionTickCatchupTrampoline = nullptr;

void tsukuyomiCameraHook(void* cameraBase, void* source, void* frame)
{
    FreeCamera::instance().onCameraWrite(cameraBase, frame);

    boxes::noteCamera(cameraBase, source);
}

using ViewVectorFn = void*(__fastcall*)(void* actor, float* out, float partial);
ViewVectorFn g_viewVector = nullptr;

void* __fastcall detourViewVector(void* actor, float* out, float partial)
{
    void* const result = (g_viewVector != nullptr) ? g_viewVector(actor, out, partial) : nullptr;
    if (!FreeCamera::instance().active() && !GameData::instance().hasLivePlayer()) {
        GameData::instance().adoptPlayerFromEntity(actor);
    }
    if (FreeCamera::instance().freezesAim() && GameData::instance().isPlayerEntity(actor)) {
        FreeCamera::instance().freezeViewVector(out);
    }
    return result;
}

static const float* zoomScaledLookDelta(const float* delta, float (&scaled)[2])
{
    const float scale = Zoom::instance().lookScale();
    if (scale == 1.0f || delta == nullptr || !memory::copyGuarded(delta, scaled, sizeof(scaled))) {
        return delta;
    }
    scaled[0] *= scale;
    scaled[1] *= scale;
    return scaled;
}

using CameraDirectLookTurnFn = void(__fastcall*)(void*, void*, float*, const float*);
CameraDirectLookTurnFn g_cameraDirectLookTurn = nullptr;

void __fastcall detourCameraDirectLookTurn(void* rcx, void* rdx, float* look, const float* delta)
{
    AngleSnap& snap = AngleSnap::instance();
    float before[3]{};
    const bool snapping = snap.active() && look != nullptr && memory::copyGuarded(look, before, sizeof(before));
    float scaled[2]{};
    g_cameraDirectLookTurn(rcx, rdx, look, zoomScaledLookDelta(delta, scaled));
    if (snapping) {
        snap.afterTurn(look, before);
    }
}

using CameraOrbitTurnFn = void(__fastcall*)(void*, void*, float*, const float*);
CameraOrbitTurnFn g_cameraOrbitTurn = nullptr;

void __fastcall detourCameraOrbitTurn(void* rcx, void* rdx, float* orbit, const float* delta)
{
    AngleSnap& snap = AngleSnap::instance();
    float before[2]{};
    const bool snapping =
        snap.active() && orbit != nullptr && memory::copyGuarded(orbit + 0x34 / sizeof(float), before, sizeof(before));
    float scaled[2]{};
    g_cameraOrbitTurn(rcx, rdx, orbit, zoomScaledLookDelta(delta, scaled));
    if (snapping) {
        snap.afterOrbitTurn(orbit, before);
    }
}

using DismountButtonFn = void(__fastcall*)(void*);
DismountButtonFn g_dismountButton = nullptr;

void __fastcall detourDismountButton(void* client)
{
    if (FreeCamera::instance().blocksDismount()) {
        return;
    }
    g_dismountButton(client);
}

using HotbarScrollButtonFn = void(__fastcall*)(void*, int);
HotbarScrollButtonFn g_hotbarScrollButton = nullptr;

void __fastcall detourHotbarScrollButton(void* client, int direction)
{
    if (FreeCamera::instance().blocksHotbarScroll() || AirPlace::instance().blocksHotbarScroll()) {
        return;
    }
    g_hotbarScrollButton(client, direction);
}

using HudHotbarScrollFn = std::uint32_t(__fastcall*)(void*, void*);
HudHotbarScrollFn g_hudHotbarScrollNext = nullptr;
HudHotbarScrollFn g_hudHotbarScrollPrev = nullptr;

std::uint32_t __fastcall detourHudHotbarScrollNext(void* self, void* event)
{
    if (FreeCamera::instance().blocksHotbarScroll() || AirPlace::instance().blocksHotbarScroll()) {
        return 0;
    }
    return g_hudHotbarScrollNext(self, event);
}

std::uint32_t __fastcall detourHudHotbarScrollPrev(void* self, void* event)
{
    if (FreeCamera::instance().blocksHotbarScroll() || AirPlace::instance().blocksHotbarScroll()) {
        return 0;
    }
    return g_hudHotbarScrollPrev(self, event);
}
namespace {

constexpr unsigned kAdoptAfter = 32;
void* g_viewLeader = nullptr;
unsigned g_viewMisses = 0;

bool isLeadingView(void* viewBase)
{
    if (viewBase != g_viewLeader) {
        if (++g_viewMisses <= kAdoptAfter) {
            return false;
        }
        g_viewLeader = viewBase;
    }
    g_viewMisses = 0;
    return true;
}

void adoptLocalPlayerIfLost()
{
    auto& data = GameData::instance();
    if (data.hasLivePlayer()) {
        return;
    }
    static unsigned long long triedAt = 0;
    const unsigned long long now = GetTickCount64();
    if (triedAt != 0 && now - triedAt < 1000) {
        return;
    }
    triedAt = now;
    if (data.adoptLocalPlayer(bot::gameplayer::clientLocalPlayer(hooks::gameClientInstance()))) {
        triedAt = 0;
    }
}
}

void tsukuyomiPlayerViewHook(void* viewBase)
{
    hooks::serviceOffstackRelease();
    if (!isLeadingView(viewBase)) {
        return;
    }
    hooks::refreshHookGroups();

    blocks::setSimThread(GetCurrentThreadId());

    constexpr size_t kViewSize = sizeof(float) * 5;
    float fields[5];
    if (!memory::copyGuarded(viewBase, fields, kViewSize)) {
        return;
    }

    PlayerView view;
    view.x = fields[0];
    view.y = fields[1];
    view.z = fields[2];
    view.pitch = fields[3];
    view.yaw = fields[4];

    const bool finite = std::isfinite(view.x) && std::isfinite(view.y) && std::isfinite(view.z)
                        && std::isfinite(view.pitch) && std::isfinite(view.yaw);
    if (!finite) {
        return;
    }

    constexpr float kWorldLimit = 3.0e7f;
    if (std::fabs(view.x) > kWorldLimit || std::fabs(view.y) > kWorldLimit
        || std::fabs(view.z) > kWorldLimit) {
        return;
    }

    GameData::instance().setPlayerView(view);

    static std::atomic<bool> announced{false};
    if (!announced.exchange(true)) {
        log().info(L"Entered a world (view updates are arriving)");
    }
    adoptLocalPlayerIfLost();
    if (blockwrite::renderLoopSkipped()) {
        void* const source = buildover::localBlockSource();
        blockwrite::notePlayerRegion(source);
        hooks::observeBlockSourceMethods(source);
    }

    AutoTool::instance().onPlayerViewUpdate();

    GameModeState::instance().onPlayerView(GetTickCount64(), GameData::instance().viewGapFrames());

    UiSound::instance().pump();
    ModuleManager::instance().pumpToggleNotices();

    InventoryResync::instance().onPlayerViewUpdate();

    chatcommand::pump();
    GameButtons::instance().pumpNotice();
    uireload::pump();
    notice::pump();
    HandRestock::instance().onPlayerViewUpdate();
    ContainerRestock::instance().onPlayerViewUpdate();

    OffhandSwap::instance().onPlayerViewUpdate();

    ItemScroller::instance().onPlayerViewUpdate();
    AirPlace::instance().onPlayerViewUpdate();
    FullBlockHitbox::instance().onPlayerViewUpdate();
    CreativeNoClip::instance().onPlayerViewUpdate();

    static std::uint64_t placementGeneration = 0;
    const auto generation = blockwrite::regionGeneration();
    if (generation != placementGeneration) { placementGeneration = generation; lookplace::cancel(); }
    lookplace::pump();
    Schematica::instance().onPlayerViewUpdate();
    Replay::instance().onPlayerViewUpdate();
    TerrainCache::instance().onPlayerViewUpdate();
    FlexiblePlacement::instance().onPlayerViewUpdate();
    IgnoreBlock::instance().onPlayerViewUpdate();
    WorldEdit::instance().onPlayerViewUpdate();
    DebugStick::instance().onPlayerViewUpdate();
    LightOverlay::instance().onPlayerViewUpdate();
    RedstoneSignal::instance().onPlayerViewUpdate();
    LiquidView::instance().onPlayerViewUpdate();
    BlockHighlight::instance().onPlayerViewUpdate();
    LocatorBar::instance().onPlayerViewUpdate();
    MiniMap::instance().onPlayerViewUpdate();
    Waypoints::instance().onPlayerViewUpdate();
    FreeCamera::instance().onPlayerViewUpdate();

    DebugScreen::instance().onPlayerViewUpdate();
    PlayerList::instance().onPlayerViewUpdate();
    DeathLogger::instance().onPlayerViewUpdate();
    Bot::instance().onPlayerViewUpdate();
    AppleSkin::instance().onPlayerViewUpdate();
    DebugKeys::instance().onPlayerViewUpdate();
    ClickGui::instance().onPlayerViewUpdate();
    HUDEditor::instance().onPlayerViewUpdate();
    JEI::instance().onPlayerViewUpdate();
    NameTags::instance().onPlayerViewUpdate();
    ArmorHUD::instance().onPlayerViewUpdate();
    LookInfo::instance().onPlayerViewUpdate();

    uiprobe::pumpMenuSelection();

    uiprobe::pumpControlsKeybind();
}

void zeroAuthInputMove(void* packet)
{
    constexpr std::size_t kMoveAt = 0x080;
    constexpr std::size_t kFlagsAt = 0x014;

    auto* const base = static_cast<std::byte*>(packet);
    constexpr float kZeroMove[2]{};
    memory::writeGuarded(base + kMoveAt, kZeroMove, sizeof(kZeroMove));
    constexpr std::uint32_t kZeroFlags = 0;
    memory::writeGuarded(base + 0x088, &kZeroFlags, sizeof(kZeroFlags));
    memory::writeGuarded(base + kFlagsAt, &kZeroFlags, sizeof(kZeroFlags));
}

int tsukuyomiOnPacketSend(void* packet, void* sender)
{
    if (hooks::dryRunActive()) { hooks::noteDryPacket(); return 1; }
    bot::onPacketSend(packet, sender);
    lookplace::onPacketSend(packet);
    if (ItemStackRequest::packetId(packet) == 0x90) OffhandSwap::instance().onAuthInputSent(packet);
    if (FreeCamera::instance().active()
        && ItemStackRequest::packetId(packet) == 0x90) {
        zeroAuthInputMove(packet);
    }

    ItemStackRequest::instance().observePacket(packet);
    return 0;
}
}
}
namespace tsukuyomi::hooks {
namespace {
std::atomic_bool g_useItemHooksReady{false};

using GetActorEffectFn = void*(__fastcall*)(void*, int);
GetActorEffectFn g_getActorEffect = nullptr;

void* __fastcall detourGetActorEffect(void* context, int effectId)
{
    void* const original = (g_getActorEffect != nullptr) ? g_getActorEffect(context, effectId)
                                                         : nullptr;
    void* const shown = AntiEffect::instance().onGetEffect(effectId, original);
    return Fullbright::instance().onGetEffect(effectId, shown, _ReturnAddress());
}

void installSessionTicks(HookManager& hooks, const Scanner& scanner)
{
    std::byte* const first = scanner.address(Target::ServerLevelTick);
    if (!writes::allowed("ServerLevelTick")) return;
    if (first == nullptr || !memory::isReadable(first, 0x280)) {
        notice::failOnce("Hooks.sessionTickSite", L"ServerLevelTick: tick sites are unavailable; session timing disabled", "Session tick timing is unavailable");
        return;
    }
    const ScanHit second = scanRange(std::span(first + 0x100, std::size_t{0x180}), kGameSessionCatchupTickShape);
    std::uint8_t a[0x4C]{}, b[0x4C]{};
    if (second.count != 1 || !memory::copyGuarded(first, a, sizeof(a))
        || !memory::copyGuarded(second.address, b, sizeof(b))
        || !sessiontick::siteLooksRight(a, false) || !sessiontick::siteLooksRight(b, true)) {
        (notice::failOnce("Detours.nbD2395", L"ServerLevelTick: the two inlined session ticks did not match; leaving them alone", "ServerLevelTick: the two inlined session ticks did not match; leaving them alone"), log().warn(L"ServerLevelTick: the two inlined session ticks did not match; leaving them alone"));
        return;
    }
    DWORD64 firstImage = 0, secondImage = 0;
    const auto* const firstEntry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(first), &firstImage, nullptr);
    const auto* const secondEntry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(second.address), &secondImage, nullptr);
    RUNTIME_FUNCTION entry{};
    constexpr std::uint8_t kFrame[] = {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x56,0x57,0x53,
                                      0x48,0x81,0xEC};
    std::uint8_t frame[sizeof(kFrame) + 4]{};
    if (firstEntry == nullptr || firstEntry != secondEntry || firstImage != secondImage
        || !memory::copyGuarded(firstEntry, &entry, sizeof(entry))
        || !memory::copyGuarded(reinterpret_cast<const void*>(firstImage + entry.BeginAddress), frame, sizeof(frame))
        || std::memcmp(frame, kFrame, sizeof(kFrame)) != 0
        || (static_cast<std::uint32_t>(frame[sizeof(kFrame)]) | (static_cast<std::uint32_t>(frame[sizeof(kFrame) + 1]) << 8)
            | (static_cast<std::uint32_t>(frame[sizeof(kFrame) + 2]) << 16) | (static_cast<std::uint32_t>(frame[sizeof(kFrame) + 3]) << 24))
               % 16 != 8) {
        notice::failOnce("Hooks.sessionTickFrame", L"ServerLevelTick: function frame did not match; session timing disabled", "Session tick timing is unavailable: function frame mismatch");
        return;
    }
    void* const levelTick = memory::ripTarget(first, 5);
    if (levelTick != memory::ripTarget(second.address, 5) || !memory::inGameModule(levelTick)
        || !memory::isExecutable(levelTick, 1)) {
        notice::failOnce("Hooks.sessionTickTarget", L"ServerLevelTick: tick call target is invalid; session timing disabled", "Session tick timing is unavailable: invalid tick target");
        return;
    }
    g_sessionTickReturns[0] = first + sessiontick::kReturnOffset;
    g_sessionTickReturns[1] = second.address + sessiontick::kReturnOffset;
    bool ready = hooks.create(levelTick, &detourServerLevelTick, reinterpret_cast<void**>(&g_serverLevelTick), L"ServerLevelTick");
    ready &= hooks.create(first + sessiontick::kFinishOffset, &tsukuyomiSessionTickFirstEntry,
                          &tsukuyomiSessionTickFirstTrampoline, L"ServerLevelTick");
    ready &= hooks.create(second.address + sessiontick::kCatchupFinishOffset, &tsukuyomiSessionTickCatchupEntry,
                          &tsukuyomiSessionTickCatchupTrampoline, L"ServerLevelTick");
    g_sessionTicksReady = ready;
    if (!ready) notice::failOnce("Hooks.sessionTickInstall", L"ServerLevelTick: hooks could not be installed; timing disabled", "Session tick timing hooks could not be installed");
}
}
namespace {

void* resolveI18nGet()
{
    void* const anchor = Scanner::instance().address(Target::I18nAnchor);
    if (anchor == nullptr) {
        return nullptr;
    }
    const auto at = reinterpret_cast<const unsigned char*>(anchor);
    if (!memory::isReadable(at, 21)) {
        return nullptr;
    }
    std::int32_t disp = 0;
    std::memcpy(&disp, at + 17, sizeof(disp));
    const auto global = reinterpret_cast<void* const*>(at + 21 + disp);
    if (!memory::isReadable(global, sizeof(void*))) {
        return nullptr;
    }
    const auto vtable = reinterpret_cast<void* const*>(*global);
    if (vtable == nullptr || !memory::isReadable(vtable, 0x88)) {
        return nullptr;
    }
    g_i18nSelf = const_cast<void*>(reinterpret_cast<const void*>(global));
    void* const get = vtable[0x80 / sizeof(void*)];
    constexpr unsigned char kCallParams[] = {0x4C, 0x8D, 0x4D, 0xC0, 0x48, 0x89, 0xF2, 0xE8};
    unsigned char head[0x90]{};
    if (memory::copyGuarded(get, head, sizeof(head))) {
        for (std::size_t i = 0; i + sizeof(kCallParams) + 4 <= sizeof(head); ++i) {
            if (std::memcmp(head + i, kCallParams, sizeof(kCallParams)) != 0) continue;
            void* const body = memory::ripTarget(static_cast<const std::byte*>(get) + i + 7, 1);
            if (memory::inGameModule(body) && memory::isExecutable(body, 1)) {
                g_i18nGetWithParams = reinterpret_cast<I18nGetWithParamsFn>(body);
            }
            break;
        }
    }
    return get;
}

std::atomic<void*> g_renderGetBlock{}, g_renderGetExtra{};
std::atomic_flag g_renderMethodsClaimed{};
void* g_inventoryOpenHandleTarget = nullptr;
void* g_inventoryPacketSendTarget = nullptr;
std::atomic_bool g_inventoryHooksPrepared{false};
}

bool inventoryHooksEnabled()
{
    return g_inventoryHooksPrepared.load(std::memory_order_acquire)
        && hookengine::enabled(g_inventoryOpenHandleTarget) && hookengine::enabled(g_inventoryPacketSendTarget);
}

void observeBlockSourceMethods(void* source)
{
    if (!source || g_renderGetBlock.load(std::memory_order_acquire)) return;
    const std::byte* table = nullptr;
    if (!memory::copyGuarded(source, &table, sizeof(table)) || !table) return;
    const auto readMethod = [&](std::size_t offset) -> void* {
        void* fn = nullptr;
        if (!memory::copyGuarded(table + offset, &fn, sizeof(fn)) || !memory::inGameModule(fn)
            || !memory::isExecutable(fn, 1)) return nullptr;
        return fn;
    };
    void* const block = readMethod(0x10);
    void* const extra = readMethod(0x20);
    if (!block || g_renderMethodsClaimed.test_and_set(std::memory_order_relaxed)) return;
    g_renderGetExtra.store(extra, std::memory_order_relaxed);
    g_renderGetBlock.store(block, std::memory_order_release);
}

bool g_streamerMaskReady = false;
namespace {
bool g_lateI18nSettled = false;
bool g_lateBlockGetSettled = false;
bool g_hookApplyPending = false;
ULONGLONG g_nextHookApply = 0;
}
namespace {

bool g_presentSettled = false;

bool installPresentOnce()
{
    if (g_presentSettled || !render::graphicsModulesLoaded()) {
        return false;
    }
    g_presentSettled = true;
    return render::installOverlayHooks();
}
}

bool installLate()
{
    HookManager& hooks = HookManager::instance();
    bool created = false;

    created = installPresentOnce() || created;

    if (!g_lateI18nSettled) {
        static const auto firstI18nAttempt = GetTickCount64();
        static std::atomic_bool toldI18n{false};
        if (GetTickCount64() - firstI18nAttempt >= 10000 && !toldI18n.exchange(true)) {
            notice::failOnce("Hooks.i18n", L"Localization hook is still unavailable after startup; translation-dependent features stopped", "Translation-dependent features are unavailable");
        }
        if (void* const fn = resolveI18nGet(); fn != nullptr) {
            g_lateI18nSettled = true;
            created = hooks.create(fn, &detourI18nGet, reinterpret_cast<void**>(&g_i18nGet),
                                   L"I18nGet")
                      || created;
            if (void* const body = reinterpret_cast<void*>(g_i18nGetWithParams); body != nullptr) {
                g_streamerMaskReady = hooks.create(body, reinterpret_cast<void*>(&detourI18nGetWithParams),
                                       reinterpret_cast<void**>(&g_i18nGetWithParams), L"I18nGetWithParams");
                created = g_streamerMaskReady || created;
                if (!g_streamerMaskReady) notice::failOnce("Hooks.streamerMode", L"StreamerMode: parameterized translation hook failed; masking is unavailable", "StreamerMode masking is unavailable");
            } else {
                notice::failOnce("Hooks.streamerMode", L"StreamerMode: parameterized translation body is unavailable; masking is disabled", "StreamerMode masking is unavailable");
            }
        }
    }

    if (!g_lateBlockGetSettled && !writes::allowed(std::string_view("BlockSourceGetBlock"))) {
        g_lateBlockGetSettled = true;
    }
    if (!g_lateBlockGetSettled) {
        bool got = false;
        if (void* const fn = g_renderGetBlock.load(std::memory_order_acquire); fn != nullptr) {
            got = hooks.create(fn, &detourBlockSourceGetBlock,
                               reinterpret_cast<void**>(&g_blockSourceGetBlock),
                               L"BlockSourceGetBlock", HookGroup::Ghost);
            created = got || created;
        }
        if (got) {
            if (void* const extra = g_renderGetExtra.load(std::memory_order_relaxed); extra != nullptr) {
                created = hooks.create(extra, &detourBlockSourceGetExtra,
                                       reinterpret_cast<void**>(&g_blockSourceGetExtra),
                                       L"BlockSourceGetExtra", HookGroup::Ghost)
                          || created;
            }
            g_lateBlockGetSettled = true;
        }
    }

    g_hookApplyPending |= created;
    if (g_hookApplyPending && GetTickCount64() >= g_nextHookApply) {
        g_hookApplyPending = !hooks.applyQueued();
        if (g_hookApplyPending) g_nextHookApply = GetTickCount64() + 100;
    }

    return !g_hookApplyPending && g_lateI18nSettled && g_lateBlockGetSettled && g_presentSettled;
}

void installGhostChunkBuilder()
{
    HookManager::instance().create(Scanner::instance().address(Target::LevelBuildDispatch),
        &detourLevelBuildDispatch, reinterpret_cast<void**>(&g_levelBuildDispatch), L"LevelBuildDispatch");
}

std::atomic<bool> g_groupsFrozen{false};

void freezeHookGroups()
{
    g_groupsFrozen.store(true, std::memory_order_release);
}

static void refreshHookGroups()
{
    if (g_groupsFrozen.load(std::memory_order_acquire)) {
        return;
    }

    static bool now[static_cast<std::size_t>(HookGroup::Count)] = {};
    static unsigned long long offSince[static_cast<std::size_t>(HookGroup::Count)] = {};
    static unsigned long long retryAt[static_cast<std::size_t>(HookGroup::Count)] = {};
    constexpr unsigned long long kOffDelayMs = 2000;

    const struct {
        HookGroup group;
        bool on;
    } wants[] = {
        {HookGroup::Ghost, Schematica::instance().wantsGhostHooks() || schematicworld::active()},
        {HookGroup::BlockWrite, Schematica::instance().wantsGhostHooks() || schematicworld::active() || Replay::instance().wantsBlockWriteHook()
                                    || BlockEntityOptimizer::instance().wantsBlockWriteHook()
                                    || FastBlockPlacement::instance().enabled() || FlexiblePlacement::instance().enabled()},
        {HookGroup::Fullbright, Fullbright::instance().enabled() || AntiEffect::instance().enabled()},
        {HookGroup::Ability,
         CreativeNoClip::instance().enabled()},
        {HookGroup::Tool, AutoTool::instance().enabled()},
        {HookGroup::Particles, NoRender::instance().particlesSuppressed()},
        {HookGroup::Liquid, LiquidView::instance().wantsLavaHooks()},
        {HookGroup::Hitbox, FullBlockHitbox::instance().wantsHook()},
    };
    const unsigned long long at = GetTickCount64();
    for (const auto& want : wants) {
        const auto index = static_cast<std::size_t>(want.group);
        bool& remembered = now[index];
        if (want.on == remembered) {
            offSince[index] = 0;
            continue;
        }
        if (at < retryAt[index]) continue;
        if (want.on) {
            offSince[index] = 0;
            if (HookManager::instance().setGroupEnabled(want.group, true)) remembered = true;
            else retryAt[index] = at + kOffDelayMs;
            continue;
        }
        if (offSince[index] == 0) {
            offSince[index] = at;
        } else if (at - offSince[index] >= kOffDelayMs) {
            offSince[index] = 0;
            if (HookManager::instance().setGroupEnabled(want.group, false)) remembered = false;
        }
    }

}

void installAll()
{
    const Scanner& scanner = Scanner::instance();
    HookManager& hooks = HookManager::instance();
    if (customguiscale::prepareHooks()) {
        const bool compute = hooks.create(scanner.address(Target::GuiScaleCompute), &customguiscale::detourCompute,
            reinterpret_cast<void**>(&customguiscale::originalCompute), L"GuiScaleCompute");
        const bool list = hooks.create(customguiscale::providerFunction(3), &customguiscale::detourList,
            reinterpret_cast<void**>(&customguiscale::originalList), L"GuiScaleOptionList");
        const bool get = hooks.create(customguiscale::providerFunction(4), &customguiscale::detourGet,
            reinterpret_cast<void**>(&customguiscale::originalGet), L"GuiScaleOptionGet");
        const bool set = hooks.create(customguiscale::providerFunction(5), &customguiscale::detourSet,
            reinterpret_cast<void**>(&customguiscale::originalSet), L"GuiScaleOptionSet");
        const bool accessibility = hooks.create(scanner.address(Target::AccessibilitySettingsBuild),
            &detourAccessibilitySettingsBuild, reinterpret_cast<void**>(&g_accessibilitySettingsBuild),
            L"AccessibilitySettingsBuild");
        const bool video = hooks.create(scanner.address(Target::VideoSettingsBuild), &detourVideoSettingsBuild,
            reinterpret_cast<void**>(&g_videoSettingsBuild), L"VideoSettingsBuild");
        customguiscale::setHooksReady(compute && list && get && set && accessibility && video);
    }

    hooks.create(scanner.address(Target::CommandAutoComplete), &detourCommandAutoComplete,
                 reinterpret_cast<void**>(&g_commandAutoComplete), L"CommandAutoComplete");
    hooks.create(scanner.address(Target::CommandAutoCompleteFilter), &detourCommandAutoCompleteFilter,
                 reinterpret_cast<void**>(&g_commandAutoCompleteFilter), L"CommandAutoCompleteFilter");
    hooks.create(scanner.address(Target::SendCommandRequest), &detourSendCommandRequest,
                 reinterpret_cast<void**>(&g_sendCommandRequest), L"SendCommandRequest");
    hooks.create(scanner.address(Target::ExecuteCommandCore), &detourExecuteCommandCore,
                 reinterpret_cast<void**>(&g_executeCommandCore), L"ExecuteCommandCore");
    hooks.create(scanner.address(Target::SerializeAvailableCommands), &detourSerializeAvailableCommands,
                 reinterpret_cast<void**>(&g_serializeAvailableCommands), L"SerializeAvailableCommands");
    hooks.create(scanner.address(Target::CommandRegistryLoadPacket), &detourCommandRegistryLoadPacket,
                 reinterpret_cast<void**>(&g_commandRegistryLoadPacket), L"CommandRegistryLoadPacket");

    hooks.create(scanner.address(Target::GetDestroySpeed), &detourGetDestroySpeed,
                 reinterpret_cast<void**>(&g_getDestroySpeed), L"GetDestroySpeed", HookGroup::Tool);

    hooks.create(scanner.address(Target::SetSelectedSlot), &detourSetSelectedSlot,
                 reinterpret_cast<void**>(&g_setSelectedSlot), L"SetSelectedSlot");

    hooks.create(scanner.address(Target::SubChunkSetBlock), &detourSubChunkSetBlock,
                 reinterpret_cast<void**>(&g_subChunkSetBlock), L"SubChunkSetBlock", HookGroup::BlockWrite);

    installGhostChunkBuilder();

    hooks.create(scanner.address(Target::HitResultAssign), &detourHitAssign,
                 reinterpret_cast<void**>(&g_hitAssign), L"HitResultAssign");
    hooks.create(scanner.address(Target::HitResultMoveAssign), &detourHitMoveAssign,
                 reinterpret_cast<void**>(&g_hitMoveAssign), L"HitResultMoveAssign");
    hooks.create(scanner.address(Target::HitResultPick), &detourHitPick,
                 reinterpret_cast<void**>(&g_hitPick), L"HitResultPick");

    hooks.create(scanner.address(Target::BeRenderLoop), &detourBeRenderLoop,
                 reinterpret_cast<void**>(&g_beRenderLoop), L"BeRenderLoop");

    hooks.create(scanner.address(Target::BuildBlock), &detourBuildBlock,
                 reinterpret_cast<void**>(&g_buildBlock), L"buildBlock");
    if (scanner.found(Target::BuildBlockKeptClickSite)) {
        const auto* const site = reinterpret_cast<const std::uint8_t*>(scanner.address(Target::BuildBlockKeptClickSite));
        std::uint8_t bytes[25]{};
        if (memory::copyGuarded(site, bytes, sizeof(bytes)) && bytes[17] == 0x80 && bytes[21] == 0x48 && bytes[23] == 0x47) {
            g_keptClickFlag = bytes[19]; g_keptClickPoint = bytes[24];
        } else {
            notice::failOnce("Hooks.modPlacement", L"buildBlock: kept click fields unavailable; mod placement is disabled", "Mod block placement is unavailable: kept click fields could not be read");
        }
    } else {
        notice::failOnce("Hooks.modPlacement", L"buildBlock: kept click fields unavailable; mod placement is disabled", "Mod block placement is unavailable: kept click fields could not be read");
    }
    {
        std::int32_t readDisp = 0;
        std::int32_t writeDisp = 0;
        const auto* const site = reinterpret_cast<const std::uint8_t*>(scanner.address(Target::PlayerGameModeSite));
        if (site != nullptr && memory::copyGuarded(site + 3, &readDisp, sizeof(readDisp))
            && memory::copyGuarded(site + 17, &writeDisp, sizeof(writeDisp)) && readDisp == writeDisp && readDisp > 8
            && readDisp < 0x4000) {
            GameData::instance().setPlayerGameModeOffset(static_cast<std::size_t>(readDisp));
        } else {
            notice::failOnce("Detours.playerGameMode",
                             L"buildBlock: the player's game mode field could not be read (PlayerGameModeSite); Scaffold, "
                             L"FastBlockPlacement and Easy Place do not place blocks",
                             "Scaffold, FastBlockPlacement and Easy Place are off: the player's game mode could not be found");
        }
    }
    hooks.create(scanner.address(Target::MobSwing), &detourMobSwing,
                 reinterpret_cast<void**>(&g_mobSwing), L"MobSwing");

    hooks.create(scanner.address(Target::GameModeContinueDestroyBlock), &detourGameModeContinueDestroyBlock,
                 reinterpret_cast<void**>(&g_gameModeContinueDestroyBlock),
                 L"GameModeContinueDestroyBlock", HookGroup::Always);
    hooks.create(scanner.address(Target::GameModeDestroyBlock), &detourGameModeDestroyBlock,
                 reinterpret_cast<void**>(&g_gameModeDestroyBlock),
                 L"GameModeDestroyBlock", HookGroup::Always);
    hooks.create(scanner.address(Target::GameModeStartDestroyWrapper), &detourGameModeStartDestroyWrapper,
                 reinterpret_cast<void**>(&g_gameModeStartDestroyWrapper),
                 L"GameModeStartDestroyWrapper", HookGroup::Always);

    hooks.create(scanner.address(Target::ViewVector), &detourViewVector,
                 reinterpret_cast<void**>(&g_viewVector), L"ViewVector");

    hooks.create(scanner.address(Target::CameraDirectLookTurn), &detourCameraDirectLookTurn,
                 reinterpret_cast<void**>(&g_cameraDirectLookTurn), L"CameraDirectLookTurn");
    hooks.create(scanner.address(Target::CameraOrbitTurn), &detourCameraOrbitTurn,
                 reinterpret_cast<void**>(&g_cameraOrbitTurn), L"CameraOrbitTurn");
    hooks.create(scanner.address(Target::DismountButton), &detourDismountButton,
                 reinterpret_cast<void**>(&g_dismountButton), L"DismountButton");
    hooks.create(scanner.address(Target::HotbarScrollButton), &detourHotbarScrollButton,
                 reinterpret_cast<void**>(&g_hotbarScrollButton), L"HotbarScrollButton");
    hooks.create(scanner.address(Target::HudHotbarScrollNext), &detourHudHotbarScrollNext,
                 reinterpret_cast<void**>(&g_hudHotbarScrollNext), L"HudHotbarScrollNext");
    hooks.create(scanner.address(Target::HudHotbarScrollPrev), &detourHudHotbarScrollPrev,
                 reinterpret_cast<void**>(&g_hudHotbarScrollPrev), L"HudHotbarScrollPrev");

    if (const std::byte* const abilitySite = scanner.address(Target::AbilitiesAccess);
        abilitySite != nullptr && memory::isReadable(abilitySite, 8)) {
        hooks.create(directCallTarget(abilitySite + 3), &detourAbilitiesAccess,
                     reinterpret_cast<void**>(&g_abilitiesAccess), L"AbilitiesAccess", HookGroup::Ability);
    }
    hooks.create(scanner.address(Target::PoseDecision), &detourPoseDecision,
                 reinterpret_cast<void**>(&g_poseDecision), L"PoseDecision", HookGroup::Ability);
    hooks.create(scanner.address(Target::InsideBlockCollect), &detourInsideBlockCollect,
                 reinterpret_cast<void**>(&g_insideBlockCollect), L"InsideBlockCollect", HookGroup::Ability);

    const bool useItem = hooks.create(scanner.address(Target::UseItem), &detourUseItem,
                                      reinterpret_cast<void**>(&g_useItem), L"useItem");
    const bool useTransaction = hooks.create(scanner.address(Target::UseItemTransaction), &detourUseItemTransaction,
                                             reinterpret_cast<void**>(&g_useItemTransaction), L"useItemTransaction");
    g_useItemHooksReady.store(useItem && useTransaction, std::memory_order_release);

    hooks.create(scanner.address(Target::SetGameMode), &detourSetGameMode,
                 reinterpret_cast<void**>(&g_setGameMode), L"SetGameMode");

    hooks.create(scanner.address(Target::NotifyInventoryOpen), &detourNotifyInventoryOpen,
                 reinterpret_cast<void**>(&g_notifyInventoryOpen), L"NotifyInventoryOpen");

    hooks.create(scanner.address(Target::MoveInputHandler), &detourMoveInputHandler,
                 reinterpret_cast<void**>(&g_moveInputHandler), L"MoveInputHandler");

    if (hooks.create(scanner.address(Target::InputGather), &detourInputGather,
                     reinterpret_cast<void**>(&g_inputGather), L"InputGather")) {
        const auto* const site = reinterpret_cast<const std::uint8_t*>(scanner.address(Target::InputGatherKeyCallSite));
        const auto* const gather = reinterpret_cast<const std::uint8_t*>(scanner.address(Target::InputGather));
        const void* keyReturn = nullptr;
        if (site != nullptr && gather != nullptr && memory::isReadable(site, 0x16) && site[0x11] == 0xE8) {
            std::int32_t rel = 0;
            std::memcpy(&rel, site + 0x12, sizeof(rel));
            if (site + 0x16 + rel == gather) keyReturn = site + 0x16;
        }
        ToggleSneakSprint::instance().setKeyCallReturn(keyReturn);
        g_inputGatherKeyReturn.store(keyReturn, std::memory_order_release);
        FreeCamera::instance().setKeyInputFound(keyReturn != nullptr);
        if (keyReturn == nullptr) {
            notice::failOnce("ToggleSneakSprint.keyCall",
                             L"Hooks: could not locate the raw key call of InputGather; ToggleSneakSprint and FreeCamera are unavailable",
                             "ToggleSneakSprint and FreeCamera are unavailable (the key input call was not found)");
        }
    }

    hooks.create(scanner.address(Target::MoveIntentFromInput), &detourMoveIntent,
                 reinterpret_cast<void**>(&g_moveIntent), L"MoveIntentFromInput");

    if (hooks.create(scanner.address(Target::GetActorEffect), &detourGetActorEffect,
                     reinterpret_cast<void**>(&g_getActorEffect), L"GetActorEffect", HookGroup::Fullbright)) {
        const auto* const site =
            reinterpret_cast<const std::uint8_t*>(scanner.address(Target::FogColorNightVisionSite));
        const auto* const effect = reinterpret_cast<const std::uint8_t*>(scanner.address(Target::GetActorEffect));
        const void* returns[2]{};
        int found = 0;
        if (site != nullptr && effect != nullptr && memory::isReadable(site, 0x40)) {
            for (int i = 0; i + 10 <= 0x40 && found < 2; ++i) {
                if (site[i] != 0xBA || site[i + 1] != 0x10 || site[i + 2] != 0 || site[i + 3] != 0 || site[i + 4] != 0
                    || site[i + 5] != 0xE8) {
                    continue;
                }
                std::int32_t rel = 0;
                std::memcpy(&rel, site + i + 6, sizeof(rel));
                if (site + i + 10 + rel == effect) returns[found++] = site + i + 10;
            }
        }
        if (found == 2) {
            Fullbright::instance().setFogColorReturns(returns[0], returns[1]);
            log().info(L"Hooks: the fog color asks for night vision from two places (Fullbright leaves the sky alone)");
        } else {
            log().error(L"Hooks: could not locate the fog color night vision calls ({} of 2); Fullbright is unavailable",
                        found);
        }
    }

    if (hooks.create(scanner.address(Target::CraftFromOutput), &detourCraftFromOutput,
                     reinterpret_cast<void**>(&g_craftFromOutput), L"CraftFromOutput")) {
        craftamount::markAvailable();
    }
    if (hooks.create(scanner.address(Target::ContainerTransfer), &detourContainerTransfer,
                     reinterpret_cast<void**>(&g_containerTransfer), L"ContainerTransfer")) {
        placeamount::markAvailable();
    }

    if (hooks.create(scanner.address(Target::ContainerSmHandle), &detourContainerSm,
                     reinterpret_cast<void**>(&g_containerSm), L"ContainerSm")) {
        containerui::setSmOriginal(g_containerSm);
    }
    hooks.create(scanner.address(Target::ScreenViewDispatch), &detourScreenViewDispatch,
                 reinterpret_cast<void**>(&g_screenViewDispatch), L"ScreenViewDispatch");
    hooks.create(scanner.address(Target::ContainerScreenDtor), &detourContainerScreenDtor,
                 reinterpret_cast<void**>(&g_containerScreenDtor), L"ContainerScreenDtor");
    hooks.create(scanner.address(Target::ContainerScreenTick), &detourContainerScreenTick,
                 reinterpret_cast<void**>(&g_containerScreenTick), L"ContainerScreenTick");

    if (hooks.create(scanner.address(Target::SceneStackPush), &detourSceneStackPush,
                     reinterpret_cast<void**>(&g_scenePush), L"SceneStackPush")) {
        const auto* const site =
            reinterpret_cast<const std::uint8_t*>(scanner.address(Target::OpenTradingScreenPush));
        if (site != nullptr && memory::isReadable(site, 0x50)) {
            int found = 0;
            for (int i = 0; i + 6 <= 0x50; ++i) {
                if (site[i] != 0xFF || site[i + 1] != 0x15) {
                    continue;
                }
                if (++found == 2) {
                    g_tradePushReturn = site + i + 6;
                    break;
                }
            }
        }
        if (g_tradePushReturn != nullptr) {
            log().info(L"Hooks: found where the trade screen push returns (auto trade keeps it off the stack)");
        } else {
            log().warn(L"Hooks: could not locate the trade screen push site; the auto trade is off");
        }
    }
    if (hooks.create(scanner.address(Target::ContainerScreenCtor), &detourContainerScreenCtor,
                     reinterpret_cast<void**>(&g_containerScreenCtor), L"ContainerScreenCtor")) {
        containerui::setCtorAddress(scanner.address(Target::ContainerScreenCtor));
    }
    if (hooks.create(scanner.address(Target::HudScreenCtor), &detourHudScreenCtor,
                     reinterpret_cast<void**>(&g_hudScreenCtor), L"HudScreenCtor")) {
        containerui::setHudCtorAddress(scanner.address(Target::HudScreenCtor));
    }
    hooks.create(scanner.address(Target::RenderCurrentFrame), &detourRenderCurrentFrame,
                 reinterpret_cast<void**>(&g_renderCurrentFrame), L"RenderCurrentFrame");
    installSessionTicks(hooks, scanner);
    hooks.create(scanner.address(Target::PacketCheckSize), &detourPacketCheckSize,
                 reinterpret_cast<void**>(&g_packetCheckSize), L"PacketCheckSize");
    hooks.create(scanner.address(Target::NetworkSend), &detourNetworkSend,
                 reinterpret_cast<void**>(&g_networkSend), L"NetworkSend");
    hooks.create(scanner.address(Target::StartGameHandle), &detourStartGameHandle,
                 reinterpret_cast<void**>(&g_startGameHandle), L"StartGameHandle");
    if (std::byte* const site = scanner.address(Target::LevelChunkTickCall);
        site != nullptr && memory::isReadable(site, 42) && site[37] == std::byte{0xE8}) {
        void* const target = memory::ripTarget(site, 38);
        if (memory::inGameModule(target) && memory::isExecutable(target, 1)) {
            if (hooks.create(target, &detourLevelChunkTick, reinterpret_cast<void**>(&g_levelChunkTick),
                             L"LevelChunkTick")) {
                DebugScreen::onChunkTickHookReady();
            }
        }
    }
    hooks.create(scanner.address(Target::LegacyParticleRender), &detourLegacyParticleRender,
                 reinterpret_cast<void**>(&g_legacyParticleRender), L"LegacyParticleRender");
    if (void* const fmodUpdate = fmodstats::updateAddress(); fmodUpdate != nullptr) {
        hooks.create(fmodUpdate, &detourFmodSystemUpdate, reinterpret_cast<void**>(&g_fmodSystemUpdate),
                     L"FmodSystemUpdate");
    } else {
        log().info(L"DebugScreen: fmod.dll (or one of its functions) was not found; Sounds will not be shown");
    }
    if (scanner.found(Target::HudGetItemSite) && scanner.found(Target::ContainerGetItem)
        && hooks.create(scanner.address(Target::ContainerGetItem), &detourContainerGetItem,
                        reinterpret_cast<void**>(&g_containerGetItem), L"ContainerGetItem")) {
        containerui::setHudGetItemSite(scanner.address(Target::HudGetItemSite),
                                       scanner.address(Target::ContainerGetItem));
    }
    if (scanner.found(Target::HudGetItemSite)) {
        void* resolver = nullptr;
        void* base = nullptr;
        if (containerui::locateHudCollectionResolver(scanner.address(Target::HudGetItemSite), resolver, base)) {
            g_hudCollBase = reinterpret_cast<HudCollResolveFn>(base);
            hooks.create(resolver, &detourHudCollResolve, reinterpret_cast<void**>(&g_hudCollResolve),
                         L"HudCollectionResolve");
        }
    }
    hooks.create(scanner.address(Target::TradeSecondaryInvoke), &detourTradeSecondaryInvoke,
                 reinterpret_cast<void**>(&g_tradeSecondaryInvoke), L"TradeSecondaryInvoke");
    {
        bool all = hooks.create(scanner.address(Target::TradeSelParse), &detourTradeSelParse,
                                reinterpret_cast<void**>(&g_tradeSelParse), L"TradeSelParse");
        struct TierHook {
            tradeui::TierBinding which;
            void* detour;
            void** original;
            const wchar_t* name;
        };
        const TierHook tierHooks[] = {
            {tradeui::TierBinding::SelectorTotal, reinterpret_cast<void*>(&detourTradeSelectorTotal),
             reinterpret_cast<void**>(&g_tradeSelectorTotal), L"TradeSelectorTotal"},
            {tradeui::TierBinding::TierTotal, reinterpret_cast<void*>(&detourTradeTierTotal),
             reinterpret_cast<void**>(&g_tradeTierTotal), L"TradeTierTotal"},
            {tradeui::TierBinding::TierVisible, reinterpret_cast<void*>(&detourTradeTierVisible),
             reinterpret_cast<void**>(&g_tradeTierVisible), L"TradeTierVisible"},
            {tradeui::TierBinding::TierUnlocked, reinterpret_cast<void*>(&detourTradeTierUnlocked),
             reinterpret_cast<void**>(&g_tradeTierUnlocked), L"TradeTierUnlocked"},
            {tradeui::TierBinding::TierName, reinterpret_cast<void*>(&detourTradeTierName),
             reinterpret_cast<void**>(&g_tradeTierName), L"TradeTierName"},
        };
        for (const TierHook& h : tierHooks) {
            const void* const at = tradeui::resolveTierBinding(h.which);
            if (at == nullptr) {
                (notice::failOnce("Detours.nbD3382", L"Detours: a trade tier binding was not found in the trade screen constructor", "Detours: a trade tier binding was not found in the trade screen constructor"), log().warn(L"Detours: the trade tier binding {} was not found in the trade screen constructor", h.name));
                all = false;
                continue;
            }
            all = hooks.create(const_cast<void*>(at), h.detour, h.original, h.name) && all;
        }
        tradeui::setFavoriteTierHooked(all);
        tradeui::setTranslator(&translateInto);
    }
    if (hooks.create(scanner.address(Target::TradeCurrentTier), &detourTradeCurrentTier,
                     reinterpret_cast<void**>(&g_tradeCurrentTier), L"TradeCurrentTier")) {
        tradeui::setCurrentTierOriginal(reinterpret_cast<const void*>(g_tradeCurrentTier));
    }

    hooks.create(scanner.address(Target::InventoryHoveredSlot), &detourInventoryHoveredSlot,
                 reinterpret_cast<void**>(&g_inventoryHoveredSlot), L"InventoryHoveredSlot");

    hooks.create(scanner.address(Target::UiDefLookup), &detourUiDefLookup,
                 reinterpret_cast<void**>(&g_uiDefLookup), L"UiDefLookup");

    hooks.create(scanner.address(Target::SettingsGroupResolve), &detourSettingsGroupResolve,
                 reinterpret_cast<void**>(&g_settingsGroupResolve), L"SettingsGroupResolve");
    hooks.create(scanner.address(Target::SettingsGroupRegister), &detourSettingsGroupRegister,
                 reinterpret_cast<void**>(&g_settingsGroupRegister), L"SettingsGroupRegister");
    g_openHowToPlayScreen = reinterpret_cast<OpenHowToPlayScreenFn>(
        scanner.address(Target::OpenHowToPlayScreen));

    hooks.create(scanner.address(Target::SettingsProviderCall), &detourSettingsProviderCall,
                 reinterpret_cast<void**>(&g_settingsProviderCall), L"SettingsProviderCall");

    hooks.create(scanner.address(Target::SettingsFindComponent), &detourSettingsFindComponent,
                 reinterpret_cast<void**>(&g_settingsFindComponent), L"SettingsFindComponent");

    const auto* allocatorSite = scanner.address(Target::GameAllocate);
    unsigned char allocatorCode[14]{};
    if (allocatorSite && memory::copyGuarded(allocatorSite, allocatorCode, sizeof(allocatorCode))
        && allocatorCode[0] == 0x48 && allocatorCode[1] == 0x8b && allocatorCode[2] == 0x0d
        && std::memcmp(allocatorCode + 7, "\x48\x8b\x01\x48\x8b\x40\x08", 7) == 0) {
        auto* global = static_cast<void**>(memory::ripTarget(allocatorSite, 3));
        if (memory::inGameModule(global) && memory::isReadable(global, sizeof(void*))) {
            g_gameAllocatorGlobal = global;
            g_gameAllocateSlot = allocatorCode[13];
        }
    }
    if (!g_gameAllocatorGlobal) notice::failOnce("Hooks.allocator", L"Game allocator fields are unavailable; game UI allocation stopped", "Game UI components cannot be allocated");

    if (void* const pointer = scanner.address(Target::PointerLocation); pointer != nullptr) {
        hooks.create(pointer, gamepointer::detour(), gamepointer::original(), L"PointerLocation");
    } else {
        notice::failOnce("Hooks.pointerLocation", L"PointerLocation was not found; HUDEditor dragging and the container hover checks are stopped",
                         "HUDEditor dragging and container hover checks stopped: the pointer location hook is unavailable");
    }
    hooks.create(scanner.address(Target::UiEventDispatch), &detourUiEventDispatch,
                 reinterpret_cast<void**>(&g_uiEventDispatch), L"UiEventDispatch");

    hooks.create(scanner.address(Target::UiSliderPublish), &detourUiSliderPublish,
                 reinterpret_cast<void**>(&g_uiSliderPublish), L"UiSliderPublish");
    resolveCtlBag(scanner.address(Target::UiSliderPublish));

    hooks.create(scanner.address(Target::ItemHoverTextBuild), &detourItemHoverTextBuild,
                 reinterpret_cast<void**>(&g_itemHoverTextBuild), L"ItemHoverTextBuild");
    hooks.create(scanner.address(Target::HoverRendererRender), &detourHoverRendererRender,
                 reinterpret_cast<void**>(&g_hoverRendererRender), L"HoverRendererRender");
    hooks.create(scanner.address(Target::MobEffectsRendererRender), &detourMobEffectsRendererRender,
                 reinterpret_cast<void**>(&g_mobEffectsRendererRender), L"MobEffectsRendererRender");
    hooks.create(scanner.address(Target::MobEffectsLayout), &detourMobEffectsLayout,
                 reinterpret_cast<void**>(&g_mobEffectsLayout), L"MobEffectsLayout");
    hooks.create(scanner.address(Target::LocatorBarRendererRender), &detourLocatorBarRendererRender,
                 reinterpret_cast<void**>(&g_locatorBarRendererRender), L"LocatorBarRendererRender");
    if (const std::byte* const iconCall = scanner.address(Target::LocatorBarIconCall)) {
        hooks.create(memory::ripTarget(iconCall, 85), &detourLocatorBarIcon,
                     reinterpret_cast<void**>(&g_locatorBarIcon), L"LocatorBarIcon");
    }
    NameTags::instance().setBuildHooked(hooks.create(scanner.address(Target::NameTagBuild), &detourNameTagBuild,
                                                     reinterpret_cast<void**>(&g_nameTagBuild), L"NameTagBuild"));
    hooks.create(scanner.address(Target::HungerRendererUpdate), &detourHungerRendererUpdate,
                 reinterpret_cast<void**>(&g_hungerRendererUpdate), L"HungerRendererUpdate");
    hooks.create(scanner.address(Target::HeartRendererUpdate), &detourHeartRendererUpdate,
                 reinterpret_cast<void**>(&g_heartRendererUpdate), L"HeartRendererUpdate");
    hooks.create(scanner.address(Target::AttackCore), &detourAttackCore, reinterpret_cast<void**>(&g_attackCore),
                 L"AttackCore", HookGroup::Tool);
    hooks.create(scanner.address(Target::SendComplexTransaction), &detourSendComplexTx,
                 reinterpret_cast<void**>(&g_sendComplexTx), L"SendComplexTransaction", HookGroup::Tool);
    if (std::byte* const insert = resolveLegacyParticleInsert(); insert != nullptr) {
        g_legacyParticlesReady = hooks.create(insert, &detourLegacyParticleInsert, reinterpret_cast<void**>(&g_legacyParticleInsert),
                     L"LegacyParticleInsert", HookGroup::Particles);
    }
    if (!legacyParticlesAvailable()) notice::failOnce("Hooks.legacyParticles", L"NoRender: legacy particle hook unavailable; Particle suppression is unavailable", "NoRender Particle suppression is unavailable");

    hooks.create(scanner.address(Target::OreKeyRowsBuild), &detourOreKeyRowsBuild,
                 reinterpret_cast<void**>(&g_oreKeyRowsBuild), L"OreKeyRowsBuild");

    oreuiscript::installAdvanceHook(hooks);
    if (void* const dispatch = oreuiscript::dispatchAddress(); dispatch != nullptr) {
        hooks.create(dispatch, oreuiscript::dispatchDetour(), oreuiscript::dispatchOriginal(), L"OreUiDispatch");
    } else {
        (notice::failOnce("Detours.nbD3511", L"OreUiScript: the cohtml event dispatch was not found; ClickGUI cannot receive clicks", "OreUiScript: the cohtml event dispatch was not found; ClickGUI cannot receive clicks"), log().warn(L"OreUiScript: the cohtml event dispatch was not found; ClickGUI cannot receive clicks"));
    }
    if (void* const runScript = oreuiscript::runScriptAddress(); runScript != nullptr) {
        hooks.create(runScript, oreuiscript::runScriptDetour(), oreuiscript::runScriptOriginal(), L"OreUiRunScript");
    } else {
        notice::failOnce("Hooks.clickGuiScript", L"OreUiScript: script runner unavailable; opening ClickGUI may stall", "ClickGUI may open slowly: the script runner is unavailable");
    }
    hooks.create(ClickGui::instance().routeAddress(), ClickGui::instance().routeDetour(),
                 ClickGui::instance().routeOriginal(), L"OptionsRouteBuild");

    g_inventoryOpenHandleTarget = ItemStackRequest::findContainerOpenHandle();
    const bool inventoryOpenPrepared = hooks.create(g_inventoryOpenHandleTarget, &detourContainerOpenHandle,
                          reinterpret_cast<void**>(&g_containerOpenHandle), L"ContainerOpenHandle");

    hooks.create(ItemStackRequest::findInventoryContentReader(), &detourInventoryContentRead,
                 reinterpret_cast<void**>(&g_inventoryContentRead), L"InventoryContentRead");

    if (std::byte* const cameraBase = scanner.address(Target::CameraUpdate)) {
        hooks.create(cameraBase + FreeCamera::kTrampolineOffset,
                     reinterpret_cast<void*>(&tsukuyomiCameraTrampolineEntry),
                     &tsukuyomiCameraTrampoline, L"CameraUpdate");
    }

    hooks.create(scanner.address(Target::PlayerView),
                 reinterpret_cast<void*>(&tsukuyomiPlayerViewTrampolineEntry),
                 &tsukuyomiPlayerViewTrampoline, L"PlayerView");

    g_inventoryPacketSendTarget = scanner.address(Target::PacketSend);
    const bool packetSendHooked = hooks.create(g_inventoryPacketSendTarget,
                 reinterpret_cast<void*>(&tsukuyomiPacketSendTrampolineEntry),
                 &tsukuyomiPacketSendTrampoline, L"PacketSend");
    bot::installHooks(hooks, packetSendHooked);
    g_inventoryHooksPrepared.store(inventoryOpenPrepared && packetSendHooked, std::memory_order_release);

    installPresentOnce();

    worldmesh::installHooks();
    gamemodewheel::installHooks();
    BlockOverlay::instance().installHook(hooks);
    LiquidView::instance().installHooks(hooks);
    FullBlockHitbox::instance().installHooks(hooks);
    JEI::instance().installHooks(hooks);
    BlockEntityOptimizer::instance().installHooks(hooks);

    uiprobe::installPublishPump();

    g_hookApplyPending = !hooks.applyQueued();
    if (g_hookApplyPending) g_nextHookApply = GetTickCount64() + 100;

    installLate();
}
bool hasUseItemHooks() { return g_useItemHooksReady.load(std::memory_order_acquire); }

}
