#include "memory/Scanner.h"
#include "hooks/HookManager.h"
#include "game/SchematicWorld.h"
#include "hooks/Detours.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/ChatCommand.h"
#include "game/AvailableCommandsPatch.h"
#include "game/GameData.h"
#include "input/GameInput.h"
#include "memory/Memory.h"
#include "modules/BlockEntityOptimizer.h"
#include "modules/DebugScreen.h"
#include "game/GameModeState.h"
#include "game/PlayerContext.h"
#include "modules/AutoTool.h"
#include "modules/FullBlockHitbox.h"
#include "modules/CreativeNoClip.h"
#include "modules/FastBlockBreak.h"
#include "modules/FastBlockPlacement.h"
#include "modules/FastUseItem.h"
#include "game/ServerCommand.h"
#include "bot/BotNet.h"
#include "bot/GamePlayer.h"
#include "modules/HandRestock.h"
#include "bot/BotHooks.h"
#include "modules/FreeCamera.h"
#include "modules/ToggleSneakSprint.h"
#include "modules/Zoom.h"
#include "modules/Schematica.h"
#include "replay/ReplayCapture.h"
#include "modules/FlexiblePlacement.h"
#include "modules/IgnoreBlock.h"
#include "modules/WorldEdit.h"
#include "modules/DebugStick.h"
#include "modules/AirPlace.h"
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
SendCommandFn g_sendCommandRequest = nullptr;
availablecommands::LoadPacketFn g_commandRegistryLoadPacket = nullptr;
void __fastcall detourCommandRegistryLoadPacket(void* registry, const void* packet)
{
    availablecommands::loadWithTk(g_commandRegistryLoadPacket, registry, packet);
}
CommandAutoCompleteFn g_commandAutoComplete = nullptr;
CommandAutoCompleteFilterFn g_commandAutoCompleteFilter = nullptr;
void* __fastcall detourCommandAutoComplete(void* registry, void* out, const void* origin, const void* text,
                                           std::uint32_t cursor)
{
    availablecommands::ensureTk(g_commandRegistryLoadPacket, registry);
    chatcommand::noteCompletionText(text);
    return g_commandAutoComplete(registry, out, origin, text, cursor);
}
bool __fastcall detourCommandAutoCompleteFilter(void* registry, const void* suggestion, const void* originFlag,
                                                bool cheatsEnabled, bool playerFlag, bool sixth)
{
    const bool keep = g_commandAutoCompleteFilter(registry, suggestion, originFlag, cheatsEnabled, playerFlag, sixth);
    if (!chatcommand::completingTsukuyomiArguments()) {
        return keep;
    }
    return chatcommand::allowTsukuyomiSuggestion(suggestion);
}

void __fastcall detourSendCommandRequest(void* sender, std::int32_t* out,
                                         const void* command, std::int32_t flags)
{
    const unsigned long clientThread = blocks::simThread();
    const bool client = clientThread == 0 || GetCurrentThreadId() == clientThread;
    if (client && !bot::net::commandCaptureArmed() && chatcommand::intercept(command, out)) return;
    if (g_sendCommandRequest != nullptr) g_sendCommandRequest(sender, out, command, flags);
}
SerializeAvailableCommandsFn g_serializeAvailableCommands = nullptr;
void* __fastcall detourSerializeAvailableCommands(const void* registry, void* out)
{
    const unsigned long clientThread = blocks::simThread();
    if (clientThread == 0 || GetCurrentThreadId() != clientThread) {
        availablecommands::addRemoteTk(g_commandRegistryLoadPacket, const_cast<void*>(registry), DebugScreen::worldEntry());
    }
    return g_serializeAvailableCommands(registry, out);
}
ExecuteCommandCoreFn g_executeCommandCore = nullptr;
std::int32_t* __fastcall detourExecuteCommandCore(void* commands, std::int32_t* out, const void* context, bool suppress)
{
    const unsigned long clientThread = blocks::simThread();
    if (clientThread != 0 && GetCurrentThreadId() != clientThread && servercommand::intercept(context, out)) return out;
    return g_executeCommandCore(commands, out, context, suppress);
}
}
namespace tsukuyomi::hooks {

GetDestroySpeedFn g_getDestroySpeed = nullptr;
SetSelectedSlotFn g_setSelectedSlot = nullptr;
BuildBlockFn g_buildBlock = nullptr;
std::uint8_t g_keptClickFlag = 0;
std::uint8_t g_keptClickPoint = 0;
MobSwingFn g_mobSwing = nullptr;
namespace {
thread_local bool t_suppressSwing = false;
thread_local bool t_modBuild = false;
}
GameModeContinueDestroyBlockFn g_gameModeContinueDestroyBlock = nullptr;
GameModeDestroyBlockFn g_gameModeDestroyBlock = nullptr;
GameModeStartDestroyWrapperFn g_gameModeStartDestroyWrapper = nullptr;
AbilitiesAccessFn g_abilitiesAccess = nullptr;
PoseDecisionFn g_poseDecision = nullptr;
InsideBlockCollectFn g_insideBlockCollect = nullptr;
UseItemFn g_useItem = nullptr;
UseItemTransactionFn g_useItemTransaction = nullptr;
SetGameModeFn g_setGameMode = nullptr;
MoveInputHandlerFn g_moveInputHandler = nullptr;
InputGatherFn g_inputGather = nullptr;
std::atomic<const void*> g_inputGatherKeyReturn{nullptr};
MoveIntentFn g_moveIntent = nullptr;

std::atomic<void*> g_clientInstance{nullptr};
AttackCoreFn g_attackCore = nullptr;
SendComplexTxFn g_sendComplexTx = nullptr;

float __fastcall detourGetDestroySpeed(void* rcx, void* rdx, void* r8, void* r9)
{
    return AutoTool::instance().onGetDestroySpeed(rcx, rdx, r8, r9);
}

void __fastcall detourSetSelectedSlot(void* rcx, void* rdx, void* r8, void* r9)
{
    if (Zoom::instance().suppressHotbar(rcx)) {
        return;
    }
    if (FastBlockPlacement::instance().suppressHotbarSlot(static_cast<int>(reinterpret_cast<std::uintptr_t>(rdx) & 0xFFFFFFFFu))
        && GameData::instance().player() != nullptr && AutoTool::playerOfHolder(rcx) == GameData::instance().player()) {
        return;
    }

    HandRestock::instance().onSetSelectedSlot(rcx);

    AutoTool::instance().onSetSelectedSlot(rcx, rdx, r8, r9);
}

bool __fastcall detourBuildBlock(void* gameMode, void* blockPos, unsigned char face,
                                 unsigned char extra, bool simTick)
{
    GameData::instance().setGameMode(gameMode);
    if (t_modBuild) return hooks::callBuildBlock(gameMode, blockPos, face, extra, simTick);
    bool handled = false;
    const bool ignoreResult = IgnoreBlock::instance().onBuildBlock(blockPos, handled);
    if (handled) return ignoreResult;
    const bool wandResult = WorldEdit::instance().onBuildBlock(gameMode, blockPos, handled);
    if (handled) return wandResult;
    const bool stickResult = DebugStick::instance().onBuildBlock(gameMode, blockPos, handled);
    if (handled) return stickResult;
    const bool result = Schematica::instance().onBuildBlock(gameMode, blockPos, face, extra, simTick, handled);
    if (handled) return result;

    const bool flexibleResult = FlexiblePlacement::instance().onBuildBlock(gameMode, blockPos, face, extra, simTick, handled);
    if (handled) return flexibleResult;

    return FastBlockPlacement::instance().onBuildBlock(gameMode, blockPos, face, extra, simTick);
}

bool __fastcall detourMobSwing(void* mob, unsigned char source, unsigned char r8)
{
    if (t_suppressSwing) {
        return false;
    }
    return g_mobSwing != nullptr ? g_mobSwing(mob, source, r8) : false;
}

bool __fastcall detourGameModeContinueDestroyBlock(void* gameMode, const void* pos,
                                                   std::uint8_t face, const void* playerPos, bool* out)
{
    return FastBlockBreak::instance().onContinueDestroyBlock(gameMode, pos, face, playerPos, out);
}

bool __fastcall detourGameModeStartDestroyWrapper(void* gameMode, const void* pos, void* unused,
                                                std::uint8_t face, bool* out)
{
    if (WorldEdit::instance().onStartDestroyBlock(gameMode, pos, out)) return false;
    if (DebugStick::instance().onStartDestroyBlock(gameMode, pos, out)) return false;
    return g_gameModeStartDestroyWrapper(gameMode, pos, unused, face, out);
}

bool __fastcall detourGameModeDestroyBlock(void* gameMode, const void* pos, std::uint8_t face)
{
    return FastBlockBreak::instance().onDestroyBlock(gameMode, pos, face);
}

std::byte* __fastcall detourAbilitiesAccess(void* actor)
{
    std::byte* const layered = g_abilitiesAccess != nullptr ? g_abilitiesAccess(actor) : nullptr;
    CreativeNoClip::instance().onAbilitiesAccess(actor, layered);
    return layered;
}

void __fastcall detourPoseDecision(void* a1, void* input, void* gameType, void* room, void* flags,
                                   std::uint64_t* actions, void* a7, void* a8, void* a9, void* a10)
{
    const bool lent = CreativeNoClip::instance().beforePoseDecision(room);
    if (g_poseDecision != nullptr) {
        g_poseDecision(a1, input, gameType, room, flags, actions, a7, a8, a9, a10);
    }
    if (lent) {
        CreativeNoClip::instance().afterPoseDecision(room);
    }
}

void __fastcall detourInsideBlockCollect(void* closure, const void* block, const void* pos)
{
    if (CreativeNoClip::instance().skipsInsideBlock(closure, block)) {
        return;
    }
    if (g_insideBlockCollect != nullptr) {
        g_insideBlockCollect(closure, block, pos);
    }
}

void* __fastcall detourUseItem(void* gameMode, void* result, void* itemStack, int extra)
{
    if (!t_modBuild && gameMode != nullptr) {
        void* owner = nullptr;
        if (memory::copyGuarded(static_cast<const std::byte*>(gameMode) + 8, &owner, sizeof(owner))
            && owner != nullptr && owner == GameData::instance().player()) {
            GameData::instance().setGameMode(gameMode);
        }
    }
    if (!t_modBuild) {
        bool handled = false;
        Schematica::instance().onUseItem(gameMode, handled);
        if (handled) {
            if (result != nullptr) {
                *static_cast<std::int32_t*>(result) = 3;
                *(static_cast<std::uint8_t*>(result) + 4) = 0;
            }
            return result;
        }
    }
    return FastUseItem::instance().onUseItem(gameMode, result, itemStack, extra);
}

namespace { thread_local void* t_transactionResult = nullptr; }
void* __fastcall detourUseItemTransaction(void* gameMode, void* result, void* itemStack, int extra)
{
    t_transactionResult = result;
    FastUseItem::instance().onUseItemTransaction(gameMode, itemStack, extra);
    t_transactionResult = nullptr;
    return result;
}
SubChunkSetBlockFn g_subChunkSetBlock = nullptr;

void __fastcall detourSubChunkSetBlock(void* self, unsigned int layer, unsigned int index, const void* block)
{
    if (dryRunActive()) { noteDryWrite(self, layer, index, block); return; }
    if (schematicworld::active()) schematicworld::onSubChunkWrite(self, layer, index);
    BlockEntityOptimizer::noteSubChunkWrite(self, index);
    if (g_subChunkSetBlock != nullptr) g_subChunkSetBlock(self, layer, index, block);
    replay::onSubChunkWrite(self, layer, index);
}
BlockSourceGetBlockFn g_blockSourceGetBlock = nullptr;
BlockSourceGetExtraFn g_blockSourceGetExtra = nullptr;

const void* __fastcall detourBlockSourceGetExtra(void* region, const void* pos)
{
    const void* out = nullptr;
    if (pos && schematicworld::answerForBuild(static_cast<const std::int32_t*>(pos), 1, out)) return out;
    return g_blockSourceGetExtra != nullptr ? g_blockSourceGetExtra(region, pos) : nullptr;
}
namespace {
constexpr std::size_t kHitSize = 0x85;
}
HitAssignFn g_hitAssign = nullptr;
namespace {

struct HitSeat {
    std::atomic<std::uint32_t> slot{0};
    std::atomic<void*> dst{nullptr};
    std::atomic<std::uint64_t> generation{0};
    unsigned char raw[kHitSize] = {};
};
HitSeat g_hitSeats[2];

void publishHitTo(HitSeat& seat, const unsigned char* p)
{
    seat.generation.fetch_add(1, std::memory_order_acq_rel);
    std::memcpy(seat.raw, p, kHitSize);
    seat.generation.fetch_add(1, std::memory_order_acq_rel);
}

std::uint32_t getterSlotOf(const void* returnAddress)
{
    unsigned char code[32]{};
    const auto* const end = static_cast<const unsigned char*>(returnAddress);
    if (!memory::copyGuarded(end - sizeof(code), code, sizeof(code)) || code[27] != 0xE8) return 0;
    for (int call = 20; call >= 27 - 6 - 14; --call) {
        if (code[call] != 0xFF || code[call + 1] != 0x15) continue;
        for (int load = call - 10; load >= 0 && load >= call - 13; --load) {
            if (code[load] != 0x48 || code[load + 1] != 0x8B || (code[load + 2] & 0xC0) != 0x80 || (code[load + 2] & 7) == 4) continue;
            std::uint32_t slot = 0;
            std::memcpy(&slot, code + load + 3, sizeof(slot));
            return slot != 0 && slot < 0x10000 && (slot % 8) == 0 ? slot : 0;
        }
    }
    return 0;
}

HitSeat* seatForSlot(std::uint32_t slot)
{
    for (HitSeat& seat : g_hitSeats) {
        std::uint32_t mine = seat.slot.load(std::memory_order_acquire);
        if (mine == slot) return &seat;
        if (mine == 0 && (seat.slot.compare_exchange_strong(mine, slot, std::memory_order_acq_rel) || mine == slot)) return &seat;
    }
    return nullptr;
}

HitSeat& mainSeat()
{
    const std::uint32_t a = g_hitSeats[0].slot.load(std::memory_order_acquire);
    const std::uint32_t b = g_hitSeats[1].slot.load(std::memory_order_acquire);
    return (b != 0 && (a == 0 || b < a)) ? g_hitSeats[1] : g_hitSeats[0];
}

HitSeat& liquidSeat()
{
    return &mainSeat() == &g_hitSeats[0] ? g_hitSeats[1] : g_hitSeats[0];
}

void publishHit(void* returnAddress, void* dst, const unsigned char* p)
{
    const std::uint32_t slot = getterSlotOf(returnAddress);
    HitSeat* const seat = slot != 0 ? seatForSlot(slot) : nullptr;
    if (seat == nullptr) {
        return;
    }
    seat->dst.store(dst, std::memory_order_release);
    publishHitTo(*seat, p);
}

bool readSeat(const HitSeat& seat, unsigned char* out)
{
    for (int attempt = 0; attempt < 4; ++attempt) {
        const std::uint64_t before = seat.generation.load(std::memory_order_acquire);
        if ((before & 1) != 0) {
            continue;
        }
        std::memcpy(out, seat.raw, kHitSize);
        if (seat.generation.load(std::memory_order_acquire) == before) {
            return before != 0;
        }
    }
    return false;
}
}

void* __fastcall detourHitAssign(void* dst, const void* src)
{
    void* const site = _ReturnAddress();
    void* const out = g_hitAssign != nullptr ? g_hitAssign(dst, src) : dst;
    if (dst != nullptr) publishHit(site, dst, static_cast<const unsigned char*>(dst));
    return out;
}
HitPickFn g_hitPick = nullptr;
namespace {
struct PickArgs { void* self; void* frame; void* a3; void* a4; };
thread_local const PickArgs* t_pickArgs = nullptr;
}

namespace {
void applyAirPlace()
{
    if (!AirPlace::instance().active()) return;
    void* const hit = mainSeat().dst.load(std::memory_order_acquire);
    if (hit == nullptr || !AirPlace::instance().applyToHit(hit)) return;
    unsigned char raw[kHitSize]{};
    if (memory::copyGuarded(hit, raw, sizeof(raw))) publishHitTo(mainSeat(), raw);
}
}

namespace {
bool parseThroughHit(const unsigned char* raw, pickpass::Hit& out)
{
    std::int32_t kind = -1;
    std::memcpy(&kind, raw + 0x18, sizeof(kind));
    float start[3]{}, dir[3]{};
    std::memcpy(start, raw, sizeof(start));
    std::memcpy(dir, raw + 0x0c, sizeof(dir));
    for (int a = 0; a < 3; ++a) if (!std::isfinite(start[a]) || !std::isfinite(dir[a])) return false;
    std::copy_n(start, 3, out.start);
    if (kind == 0) {
        out.block = true;
        std::memcpy(out.pos, raw + 0x20, sizeof(std::int32_t) * 3);
        std::memcpy(out.point, raw + 0x2c, sizeof(float) * 3);
        return std::isfinite(out.point[0]) && std::isfinite(out.point[1]) && std::isfinite(out.point[2]);
    }
    if (kind != 3) return false;
    out.block = false;
    out.range = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    return std::isfinite(out.range) && out.range > 0.0F;
}
}

bool readThroughHit(pickpass::Hit& out)
{
    unsigned char raw[kHitSize]{};
    return readSeat(mainSeat(), raw) && parseThroughHit(raw, out);
}

void __fastcall detourHitPick(void* self, void* frame, void* a3, void* a4)
{
    const FullBlockHitbox::PickScope hitboxScope;
    if (g_hitPick != nullptr) g_hitPick(self, frame, a3, a4);
    applyAirPlace();
    if (!FastBlockPlacement::instance().wantsPick()) return;
    const PickArgs args{self, frame, a3, a4};
    const PickArgs* const previous = t_pickArgs;
    t_pickArgs = &args;
    FastBlockPlacement::instance().onPicked();
    t_pickArgs = previous;
}
HitMoveAssignFn g_hitMoveAssign = nullptr;

void* __fastcall detourHitMoveAssign(void* dst, void* src)
{
    void* const out = g_hitMoveAssign != nullptr ? g_hitMoveAssign(dst, src) : dst;
    if (dst == nullptr) {
        return out;
    }
    for (HitSeat& seat : g_hitSeats) {
        if (seat.slot.load(std::memory_order_acquire) != 0 && seat.dst.load(std::memory_order_acquire) == dst) {
            publishHitTo(seat, static_cast<unsigned char*>(dst));
            break;
        }
    }
    return out;
}

const void* __fastcall detourBlockSourceGetBlock(void* region, const void* pos)
{
    const void* out = nullptr;
    if (pos && schematicworld::answerForBuild(static_cast<const std::int32_t*>(pos), 0, out)) return out;
    return g_blockSourceGetBlock != nullptr ? g_blockSourceGetBlock(region, pos) : nullptr;
}

void __fastcall detourSetGameMode(void* self, int mode, int extra)
{
    if (self && bot::gameplayer::isBotPlayer(static_cast<std::byte*>(self) - 8)) {
        if (g_setGameMode != nullptr) {
            g_setGameMode(self, mode, extra);
        }
        return;
    }
    if (PlayerContext::instance().onEntityContext(self)) GameModeState::instance().onSetGameMode(mode, GetTickCount64());

    if (g_setGameMode != nullptr) {
        g_setGameMode(self, mode, extra);
    }
}
namespace {

void noteSneakInput(void* out)
{
    if (out == nullptr) {
        return;
    }
    std::uint32_t bits = 0;
    __try {
        bits = *static_cast<const volatile std::uint32_t*>(out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    input::noteRawMoveBits(bits);
}
}

void* __fastcall detourInputGather(void* a1, void* out, void* a3, void* a4)
{
    const void* const keyReturn = g_inputGatherKeyReturn.load(std::memory_order_acquire);
    const bool fromKeys = keyReturn != nullptr && _ReturnAddress() == keyReturn;
    if (fromKeys) {
        FreeCamera::instance().onInputGatherBefore(out);
    }
    ToggleSneakSprint::instance().onInputGatherBefore(out, _ReturnAddress());
    if (fromKeys) {
        noteSneakInput(out);
    }

    void* const result = (g_inputGather != nullptr) ? g_inputGather(a1, out, a3, a4) : nullptr;

    if (fromKeys) {
        FreeCamera::instance().onInputGather(out, a1);
    }
    return result;
}

void* __fastcall detourMoveIntent(void* out, void* input, void* a3, void* a4, std::uint64_t a5, void* a6)
{
    void* const result = (g_moveIntent != nullptr) ? g_moveIntent(out, input, a3, a4, a5, a6) : nullptr;
    FreeCamera::instance().onMoveIntent(out, input);
    return result;
}

void* __fastcall detourMoveInputHandler(void* client, void* a2, void* a3, void* a4)
{
    if (client != nullptr) {
        g_clientInstance.store(client, std::memory_order_relaxed);
    }
    void* const input =
        (g_moveInputHandler != nullptr) ? g_moveInputHandler(client, a2, a3, a4) : nullptr;

    if (input != nullptr) {
        FreeCamera::instance().onMoveInput(input);
    }
    return input;
}

bool __fastcall detourAttackCore(void* gameMode, void* target, bool direct, const void* hitPos)
{
    return AutoTool::instance().onAttack(gameMode, target, direct, hitPos);
}

void __fastcall detourSendComplexTx(void* player, void** transaction)
{
    if (AutoTool::instance().onSendTransaction(player, transaction)) {
        return;
    }
    if (g_sendComplexTx != nullptr) {
        g_sendComplexTx(player, transaction);
    }
}

bool readHitResult(unsigned char out[kHitResultBytes])
{
    static_assert(kHitSize == kHitResultBytes);
    return out != nullptr && readSeat(mainSeat(), out);
}
void* hitResultAddress()
{
    return mainSeat().dst.load(std::memory_order_acquire);
}

bool repickHitResult()
{
    const PickArgs* const args = t_pickArgs;
    if (args == nullptr || g_hitPick == nullptr) return false;
    g_hitPick(args->self, args->frame, args->a3, args->a4);
    applyAirPlace();
    return true;
}

bool readLiquidHitResult(unsigned char out[kHitResultBytes])
{
    if (out == nullptr || g_hitSeats[0].slot.load(std::memory_order_acquire) == 0
        || g_hitSeats[1].slot.load(std::memory_order_acquire) == 0) {
        return false;
    }
    return readSeat(liquidSeat(), out);
}

float callGetDestroySpeed(void* rcx, void* rdx, void* r8, void* r9)
{
    return g_getDestroySpeed != nullptr ? g_getDestroySpeed(rcx, rdx, r8, r9) : 0.0f;
}

void callSetSelectedSlot(void* rcx, void* rdx, void* r8, void* r9)
{
    if (g_setSelectedSlot != nullptr) {
        g_setSelectedSlot(rcx, rdx, r8, r9);
    }
}

bool callAttackCore(void* gameMode, void* target, bool direct, const void* hitPos)
{
    return g_attackCore != nullptr && g_attackCore(gameMode, target, direct, hitPos);
}

bool attackHooksInstalled()
{
    return g_attackCore != nullptr && g_sendComplexTx != nullptr;
}

bool callSendComplexTx(void* player, void** transaction)
{
    if (g_sendComplexTx == nullptr) {
        return false;
    }
    g_sendComplexTx(player, transaction);
    return true;
}

void* callUseItem(void* gameMode, void* result, void* itemStack, int extra)
{
    return g_useItem != nullptr ? g_useItem(gameMode, result, itemStack, extra) : result;
}

int callUseItemTransaction(void* gameMode, void* itemStack, int extra)
{
    if (g_useItemTransaction == nullptr) return 0;
    alignas(8) std::uint8_t scratch[16] = {};
    void* const result = t_transactionResult != nullptr ? t_transactionResult : scratch;
    t_transactionResult = nullptr;
    g_useItemTransaction(gameMode, result, itemStack, extra);
    int code = 0;
    std::memcpy(&code, result, sizeof(code));
    return code;
}
namespace {

int gameModeFaultFilter(unsigned long code)
{
    return (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR)
               ? EXCEPTION_EXECUTE_HANDLER
               : EXCEPTION_CONTINUE_SEARCH;
}

bool callBuildBlockGuarded(BuildBlockFn fn, void* gameMode, void* blockPos, unsigned char face,
                           unsigned char extra, bool simTick, bool& out)
{
    __try {
        out = fn(gameMode, blockPos, face, extra, simTick);
        return true;
    } __except (gameModeFaultFilter(GetExceptionCode())) {
        return false;
    }
}

bool redirectBuildRaw(BuildBlockFn fn, void* gameMode, std::int32_t* pos, unsigned char face,
                      const float* click, unsigned char extra, bool simTick, void* hit, bool& out)
{
    auto* const fields = static_cast<unsigned char*>(hit) + 0x18;
    unsigned char saved[0x20]{};
    if (!memory::isWritable(fields, sizeof(saved)) || !memory::copyGuarded(fields, saved, sizeof(saved))) return false;
    unsigned char* kept = nullptr;
    unsigned char* keptFlag = nullptr;
    unsigned char keptSaved[12]{};
    unsigned char keptFlagSaved = 0;
    if (g_keptClickFlag != 0 && g_keptClickPoint != 0) {
        auto* const base = static_cast<unsigned char*>(gameMode);
        if (memory::isWritable(base + g_keptClickFlag, 1) && memory::isWritable(base + g_keptClickPoint, sizeof(keptSaved))
            && memory::copyGuarded(base + g_keptClickFlag, &keptFlagSaved, 1)
            && memory::copyGuarded(base + g_keptClickPoint, keptSaved, sizeof(keptSaved))) {
            kept = base + g_keptClickPoint; keptFlag = base + g_keptClickFlag;
        }
    }
    if (kept == nullptr) {
        notice::failOnce("Hooks.modPlacementWrite", L"buildBlock: kept click fields cannot be written; placement cancelled", "Mod block placement was cancelled: click fields are unreadable or unwritable");
        return false;
    }
    const bool previous = t_modBuild;
    __try {
        __try {
            t_modBuild = true;
            const int type = 0, side = face;
            float point[3]{};
            for (int a = 0; a < 3; ++a) point[a] = static_cast<float>(pos[a]) + click[a];
            std::memcpy(fields, &type, 4); std::memcpy(fields + 4, &side, 4);
            std::memcpy(fields + 8, pos, 12); std::memcpy(fields + 20, point, 12);
            std::memcpy(kept, point, sizeof(point));
            out = fn(gameMode, pos, face, extra, simTick);
        } __finally {
            std::memcpy(fields, saved, sizeof(saved));
            std::memcpy(kept, keptSaved, sizeof(keptSaved));
            *keptFlag = keptFlagSaved;
            t_modBuild = previous;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { t_modBuild = previous; return false; }
}
}

bool callBuildBlock(void* gameMode, void* blockPos, unsigned char face, unsigned char extra,
                    bool simTick)
{
    if (!modPlacementAvailable() || g_buildBlock == nullptr || gameMode == nullptr) {
        return false;
    }

    bool placed = false;
    const bool previous = t_modBuild;
    t_modBuild = true;
    const bool called = callBuildBlockGuarded(g_buildBlock, gameMode, blockPos, face, extra, simTick, placed);
    t_modBuild = previous;
    if (called) {
        return placed;
    }

    (notice::failOnce("Detours.nbD3710", L"Block placement faulted; the remembered game mode was dropped", "Block placement faulted; the remembered game mode was dropped"), log().error(L"buildBlock faulted for game mode {:#x}, dropping it",
                reinterpret_cast<std::uintptr_t>(gameMode)));
    GameData::instance().setGameMode(nullptr);
    return false;
}

bool callOriginalBuildBlock(void* gameMode, std::int32_t blockPos[3], unsigned char face,
                            const float click[3], unsigned char extra, bool simTick)
{
    void* const hit = hitResultAddress();
    if (!modPlacementAvailable() || !g_buildBlock || !gameMode || !hit || !blockPos || !click || face > 5) return false;
    bool placed = false;
    if (!redirectBuildRaw(g_buildBlock, gameMode, blockPos, face, click, extra, simTick, hit, placed)) {
        notice::failOnce("EasyPlace.hitResult", L"Easy Place: redirecting the hit position or the placement call failed.",
                         "Easy Place: could not redirect the placement hit result.");
        return false;
    }
    return placed;
}
namespace {

std::atomic<unsigned long> g_dryThread{0};
DryRun* g_dry = nullptr;
}

bool dryRunActive()
{
    const auto thread = g_dryThread.load(std::memory_order_relaxed);
    return thread != 0 && thread == GetCurrentThreadId();
}

void noteDryPacket()
{
    if (g_dry) ++g_dry->m_dropped;
}

void noteDryWrite(void* subChunk, unsigned layer, unsigned index, const void* block)
{
    if (!g_dry) return;
    DryWrite write;
    write.subChunk = subChunk; write.layer = layer; write.index = index; write.block = block;
    write.before = blockwrite::readBlockOf(subChunk, layer, index);
    g_dry->m_writes.push_back(write);
    if (g_dry->m_apply && write.before && g_subChunkSetBlock) {
        g_subChunkSetBlock(subChunk, layer, index, block);
        blockwrite::noteLiveSubChunk(subChunk);
    }
}

DryRun::DryRun(bool apply, bool quiet) : m_apply(apply)
{
    unsigned long expected = 0;
    if (!g_dryThread.compare_exchange_strong(expected, GetCurrentThreadId())) return;
    const auto& scanner = Scanner::instance();
    if (!HookManager::instance().beginDryRun(scanner.address(Target::SubChunkSetBlock), scanner.address(Target::PacketSend))) {
        g_dryThread.store(0);
        if (!quiet) notice::failOnce("DryRun.unavailable", L"Trial placement requires active write and send hooks", "Trial placement is unavailable");
        return;
    }
    g_dry = this; m_ok = true;
}

DryRun::~DryRun()
{
    if (!m_ok) return;
    if (m_apply && g_subChunkSetBlock)
        for (auto it = m_writes.rbegin(); it != m_writes.rend(); ++it)
            if (it->before) {
                g_subChunkSetBlock(it->subChunk, it->layer, it->index, it->before);
                blockwrite::noteLiveSubChunk(it->subChunk);
            }
    g_dry = nullptr;
    HookManager::instance().endDryRun();
    g_dryThread.store(0, std::memory_order_relaxed);
}

bool DryRun::click(void* gameMode, std::int32_t blockPos[3], unsigned char face, const float click[3], bool& used)
{
    used = false;
    if (!m_ok) return false;
    const bool previous = t_suppressSwing;
    t_suppressSwing = true;
    used = callOriginalBuildBlock(gameMode, blockPos, face, click, 0, false);
    t_suppressSwing = previous;
    return true;
}

bool callBuildBlockAimedWithoutSwing(void* gameMode, std::int32_t blockPos[3], unsigned char face,
                                     const float click[3], unsigned char extra, bool simTick)
{
    void* const hit = hitResultAddress();
    if (!modPlacementAvailable() || !g_buildBlock || !gameMode || !hit || !blockPos || !click || face > 5) return false;
    const bool previous = t_suppressSwing;
    t_suppressSwing = true;
    bool placed = false;
    const bool called = redirectBuildRaw(g_buildBlock, gameMode, blockPos, face, click, extra, simTick, hit, placed);
    t_suppressSwing = previous;
    if (called) return placed;

    (notice::failOnce("Detours.nbD3810", L"Aimed block placement faulted; the remembered game mode was dropped", "Aimed block placement faulted; the remembered game mode was dropped"), log().error(L"buildBlock (aimed) faulted for game mode {:#x}, dropping it",
                reinterpret_cast<std::uintptr_t>(gameMode)));
    GameData::instance().setGameMode(nullptr);
    return false;
}

bool modPlacementAvailable() { return g_buildBlock != nullptr && g_keptClickFlag != 0 && g_keptClickPoint != 0; }

bool callGameModeContinueDestroyBlock(void* gameMode, const void* pos, std::uint8_t face,
                                      const void* playerPos, bool* out)
{
    return g_gameModeContinueDestroyBlock != nullptr
        ? g_gameModeContinueDestroyBlock(gameMode, pos, face, playerPos, out) : false;
}

bool callGameModeDestroyBlock(void* gameMode, const void* pos, std::uint8_t face)
{
    return g_gameModeDestroyBlock != nullptr ? g_gameModeDestroyBlock(gameMode, pos, face) : false;
}

bool hasGameModeContinueDestroyBlock() { return g_gameModeContinueDestroyBlock != nullptr; }
bool hasGameModeDestroyBlock() { return g_gameModeDestroyBlock != nullptr; }
}
