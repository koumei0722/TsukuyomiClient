#pragma once
#include "hooks/Detours.h"
#include "game/AvailableCommandsPatch.h"
#include "game/ContainerUi.h"
#include "modules/LocatorBar.h"
#include "modules/NameTags.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
namespace tsukuyomi {

using SendCommandFn = void(__fastcall*)(void*, std::int32_t*, const void*, std::int32_t);
extern SendCommandFn g_sendCommandRequest;
extern availablecommands::LoadPacketFn g_commandRegistryLoadPacket;
void __fastcall detourCommandRegistryLoadPacket(void* registry, const void* packet);
using CommandAutoCompleteFn = void*(__fastcall*)(void* registry, void* out, const void* origin, const void* text,
                                                  std::uint32_t cursor);
using CommandAutoCompleteFilterFn = bool(__fastcall*)(void* registry, const void* suggestion, const void* originFlag,
                                                      bool cheatsEnabled, bool playerFlag, bool sixth);
extern CommandAutoCompleteFn g_commandAutoComplete;
extern CommandAutoCompleteFilterFn g_commandAutoCompleteFilter;
void* __fastcall detourCommandAutoComplete(void* registry, void* out, const void* origin, const void* text,
                                           std::uint32_t cursor);
bool __fastcall detourCommandAutoCompleteFilter(void* registry, const void* suggestion, const void* originFlag,
                                                bool cheatsEnabled, bool playerFlag, bool sixth);
void __fastcall detourSendCommandRequest(void* sender, std::int32_t* out,
                                         const void* command, std::int32_t flags);

using SerializeAvailableCommandsFn = void*(__fastcall*)(const void* registry, void* out);
extern SerializeAvailableCommandsFn g_serializeAvailableCommands;
void* __fastcall detourSerializeAvailableCommands(const void* registry, void* out);

using ExecuteCommandCoreFn = std::int32_t*(__fastcall*)(void* commands, std::int32_t* out, const void* context, bool suppress);
extern ExecuteCommandCoreFn g_executeCommandCore;
std::int32_t* __fastcall detourExecuteCommandCore(void* commands, std::int32_t* out, const void* context, bool suppress);
}
namespace tsukuyomi::hooks {

using GetDestroySpeedFn = float(__fastcall*)(void*, void*, void*, void*);
using SetSelectedSlotFn = void(__fastcall*)(void*, void*, void*, void*);
using BuildBlockFn = bool(__fastcall*)(void*, void*, unsigned char, unsigned char, bool);
using MobSwingFn = bool(__fastcall*)(void*, unsigned char, unsigned char);
using AbilitiesAccessFn = std::byte*(__fastcall*)(void*);
using PoseDecisionFn = void(__fastcall*)(void*, void*, void*, void*, void*, std::uint64_t*, void*, void*,
                                          void*, void*);
using InsideBlockCollectFn = void(__fastcall*)(void*, const void*, const void*);

using UseItemFn = void*(__fastcall*)(void*, void*, void*, int);

using UseItemTransactionFn = void*(__fastcall*)(void*, void*, void*, int);

using SetGameModeFn = void(__fastcall*)(void*, int, int);

using NotifyInventoryOpenFn = void(__fastcall*)(void*);

using MoveInputHandlerFn = void*(__fastcall*)(void*, void*, void*, void*);

using ContainerOpenHandleFn = void(__fastcall*)(void*, void*, void*, void*);

using InventoryContentReadFn = void*(__fastcall*)(void*, void*, void*, void*);

using CraftFromOutputFn = void*(__fastcall*)(void*, void*, void*, void*, void*);
using ContainerTransferFn = std::uintptr_t(__fastcall*)(void*, std::uintptr_t, void*, void*, void*, std::uintptr_t, std::uintptr_t);

using InventoryHoveredSlotFn = void*(__fastcall*)(void*, void*);

using UiDefLookupFn = void*(__fastcall*)(void*, const void*, const void*);

using SettingsGroupResolveFn = void*(__fastcall*)(void*, void*, const void*, void*);
using SettingsGroupRegisterFn = void*(__fastcall*)(void*, const void*, void*, void*);

using OpenHowToPlayScreenFn = void(__fastcall*)(void*);

using SettingsProviderCallFn = void*(__fastcall*)(void*, void*, void*, void*);

using SettingsFindComponentFn = void*(__fastcall*)(void*, void*, const void*, void*);

using OreKeyRowsBuildFn = void*(__fastcall*)(void*, void*, void*);

using I18nGetFn = void*(__fastcall*)(void*, void*, const void*, void*);

using UiEventDispatchFn = int(__fastcall*)(void*, const void*, void*, void*);
extern GetDestroySpeedFn g_getDestroySpeed;
extern SetSelectedSlotFn g_setSelectedSlot;
extern BuildBlockFn g_buildBlock;
extern std::uint8_t g_keptClickFlag;
extern std::uint8_t g_keptClickPoint;
extern MobSwingFn g_mobSwing;
using GameModeContinueDestroyBlockFn = bool(__fastcall*)(void*, const void*, std::uint8_t,
                                                          const void*, bool*);
using GameModeDestroyBlockFn = bool(__fastcall*)(void*, const void*, std::uint8_t);
extern GameModeContinueDestroyBlockFn g_gameModeContinueDestroyBlock;
extern GameModeDestroyBlockFn g_gameModeDestroyBlock;
using GameModeStartDestroyWrapperFn = bool(__fastcall*)(void*, const void*, void*, std::uint8_t, bool*);
extern GameModeStartDestroyWrapperFn g_gameModeStartDestroyWrapper;
extern AbilitiesAccessFn g_abilitiesAccess;
extern PoseDecisionFn g_poseDecision;
extern InsideBlockCollectFn g_insideBlockCollect;
extern UseItemFn g_useItem;
extern UseItemTransactionFn g_useItemTransaction;
extern SetGameModeFn g_setGameMode;
extern NotifyInventoryOpenFn g_notifyInventoryOpen;
extern MoveInputHandlerFn g_moveInputHandler;
using InputGatherFn = void*(__fastcall*)(void*, void*, void*, void*);
extern InputGatherFn g_inputGather;
extern std::atomic<const void*> g_inputGatherKeyReturn;
using MoveIntentFn = void*(__fastcall*)(void*, void*, void*, void*, std::uint64_t, void*);
extern MoveIntentFn g_moveIntent;
extern ContainerOpenHandleFn g_containerOpenHandle;
extern InventoryContentReadFn g_inventoryContentRead;
extern CraftFromOutputFn g_craftFromOutput;
extern ContainerTransferFn g_containerTransfer;
extern InventoryHoveredSlotFn g_inventoryHoveredSlot;
extern containerui::SmHandleFn g_containerSm;
extern containerui::ScreenViewDispatchFn g_screenViewDispatch;
using ContainerScreenDtorFn = void*(__fastcall*)(void*);
extern ContainerScreenDtorFn g_containerScreenDtor;
using ContainerScreenTickFn = std::uint32_t(__fastcall*)(void*);
extern ContainerScreenTickFn g_containerScreenTick;
using ContainerScreenCtorFn = void*(__fastcall*)(void*, void*, void*, void*);
extern ContainerScreenCtorFn g_containerScreenCtor;
using HudScreenCtorFn = void*(__fastcall*)(void*, void*, void*, void*);
extern HudScreenCtorFn g_hudScreenCtor;

using RenderCurrentFrameFn = void(__fastcall*)(void* self, float delta);
extern RenderCurrentFrameFn g_renderCurrentFrame;

using ServerLevelTickFn = void(__fastcall*)(void* level);
extern ServerLevelTickFn g_serverLevelTick;
extern const void* g_sessionTickReturns[2];
extern bool g_sessionTicksReady;

using PacketCheckSizeFn = std::uint64_t(__fastcall*)(void* self, void* a2, void* a3,
                                                     unsigned int receiverIsServer);
extern PacketCheckSizeFn g_packetCheckSize;

using NetworkSendFn = std::uint64_t(__fastcall*)(void* self, void* a2, void* a3, unsigned int a4);
extern NetworkSendFn g_networkSend;
using StartGameHandleFn = void(__fastcall*)(void*, const void*, const void*);
extern StartGameHandleFn g_startGameHandle;
using LevelChunkTickFn = std::uintptr_t(__fastcall*)(void*, void*, void*, void*);
extern LevelChunkTickFn g_levelChunkTick;
using ContainerGetItemFn = const void*(__fastcall*)(void*, const void*, int);
extern ContainerGetItemFn g_containerGetItem;
using HudCollResolveFn = bool(__fastcall*)(void*, void*, std::uintptr_t, std::uintptr_t, void*, std::uintptr_t, void*,
                                           void*);
extern HudCollResolveFn g_hudCollResolve;
extern HudCollResolveFn g_hudCollBase;
using TradeInvokeFn = int(__fastcall*)(void*, void* const*);
extern TradeInvokeFn g_tradeSecondaryInvoke;
using TradeCurrentTierFn = int(__fastcall*)(void*);
extern TradeCurrentTierFn g_tradeCurrentTier;
using TradeSelParseFn = void*(__fastcall*)(void*, const void*);
using TradeTierCountFn = int(__fastcall*)(void*);
using TradeTierIntFn = int(__fastcall*)(void*, const int*);
using TradeTierBoolFn = bool(__fastcall*)(void*, const int*);
using TradeTierNameFn = void*(__fastcall*)(void*, void*, const int*);
extern TradeSelParseFn g_tradeSelParse;
extern TradeTierCountFn g_tradeSelectorTotal;
extern TradeTierIntFn g_tradeTierTotal;
extern TradeTierBoolFn g_tradeTierVisible;
extern TradeTierBoolFn g_tradeTierUnlocked;
extern TradeTierNameFn g_tradeTierName;
extern UiDefLookupFn g_uiDefLookup;
extern UiEventDispatchFn g_uiEventDispatch;
extern SettingsGroupResolveFn g_settingsGroupResolve;
extern SettingsGroupRegisterFn g_settingsGroupRegister;
extern OpenHowToPlayScreenFn g_openHowToPlayScreen;
extern std::atomic<void*> g_clientInstance;
extern SettingsProviderCallFn g_settingsProviderCall;
extern SettingsFindComponentFn g_settingsFindComponent;
extern void** g_gameAllocatorGlobal;
extern std::size_t g_gameAllocateSlot;
using LegacyParticleInsertFn = void(__fastcall*)(void* frameBuilder, void* description);
extern LegacyParticleInsertFn g_legacyParticleInsert;
extern bool g_legacyParticlesReady;
using LegacyParticleRenderFn = void*(__fastcall*)(void* engine, void* out, void* a3, void* a4, void* a5,
                                                  float a6);
extern LegacyParticleRenderFn g_legacyParticleRender;
using FmodSystemUpdateFn = int(__fastcall*)(void* system);
extern FmodSystemUpdateFn g_fmodSystemUpdate;
using ItemHoverTextBuildFn = void*(__fastcall*)(const void* stack, void* out, void* level, bool flag);
extern ItemHoverTextBuildFn g_itemHoverTextBuild;
using HoverRendererRenderFn = void(__fastcall*)(void* self, void* ctx, void* client, void* owner, int pass);
extern HoverRendererRenderFn g_hoverRendererRender;
extern HoverRendererRenderFn g_mobEffectsRendererRender;
extern LocatorBar::RenderFn g_locatorBarRendererRender;
extern LocatorBar::IconFn g_locatorBarIcon;
extern NameTags::BuildTagFn g_nameTagBuild;
using MobEffectsLayoutFn = void(__fastcall*)(void* layout);
extern MobEffectsLayoutFn g_mobEffectsLayout;
using HudRendererUpdateFn = std::uintptr_t(__fastcall*)(void* self, void* a, void* b, void* c);
extern HudRendererUpdateFn g_hungerRendererUpdate;
extern HudRendererUpdateFn g_heartRendererUpdate;
using AttackCoreFn = bool(__fastcall*)(void* gameMode, void* target, bool direct, const void* hitPos);
extern AttackCoreFn g_attackCore;
using SendComplexTxFn = void(__fastcall*)(void* player, void** transaction);
extern SendComplexTxFn g_sendComplexTx;
extern OreKeyRowsBuildFn g_oreKeyRowsBuild;
extern I18nGetFn g_i18nGet;
extern void* g_i18nSelf;
using I18nGetWithParamsFn = void*(__fastcall*)(void*, void*, const void*, const void*, const void*);
extern I18nGetWithParamsFn g_i18nGetWithParams;
float __fastcall detourGetDestroySpeed(void* rcx, void* rdx, void* r8, void* r9);
void __fastcall detourSetSelectedSlot(void* rcx, void* rdx, void* r8, void* r9);
void* __fastcall detourCraftFromOutput(void* ctrl, void* out, void* collection, void* amount, void* results);
std::uintptr_t __fastcall detourContainerTransfer(void* ctrl, std::uintptr_t direction, void* from, void* to, void* amount,
                                                 std::uintptr_t flagA, std::uintptr_t flagB);
bool __fastcall detourBuildBlock(void* gameMode, void* blockPos, unsigned char face,
                                 unsigned char extra, bool simTick);
bool __fastcall detourMobSwing(void* mob, unsigned char source, unsigned char r8);
bool __fastcall detourGameModeContinueDestroyBlock(void* gameMode, const void* pos,
                                                   std::uint8_t face, const void* playerPos, bool* out);
bool __fastcall detourGameModeDestroyBlock(void* gameMode, const void* pos, std::uint8_t face);
bool __fastcall detourGameModeStartDestroyWrapper(void* gameMode, const void* pos, void* unused,
                                                std::uint8_t face, bool* out);
std::byte* __fastcall detourAbilitiesAccess(void* actor);
void __fastcall detourPoseDecision(void* a1, void* input, void* gameType, void* room, void* flags,
                                   std::uint64_t* actions, void* a7, void* a8, void* a9, void* a10);
void __fastcall detourInsideBlockCollect(void* closure, const void* block, const void* pos);
void* __fastcall detourUseItem(void* gameMode, void* result, void* itemStack, int extra);
void* __fastcall detourUseItemTransaction(void* gameMode, void* result, void* itemStack, int extra);

using SubChunkSetBlockFn = void(__fastcall*)(void*, unsigned int, unsigned int, const void*);
extern SubChunkSetBlockFn g_subChunkSetBlock;
void __fastcall detourSubChunkSetBlock(void* self, unsigned int layer, unsigned int index, const void* block);

using BlockSourceGetBlockFn = const void*(__fastcall*)(void*, const void*);
extern BlockSourceGetBlockFn g_blockSourceGetBlock;
using BlockSourceGetExtraFn = const void*(__fastcall*)(void*, const void*);
extern BlockSourceGetExtraFn g_blockSourceGetExtra;
const void* __fastcall detourBlockSourceGetExtra(void* region, const void* pos);

using HitAssignFn = void*(__fastcall*)(void*, const void*);
extern HitAssignFn g_hitAssign;
void* __fastcall detourHitAssign(void* dst, const void* src);

using HitPickFn = void(__fastcall*)(void*, void*, void*, void*);
extern HitPickFn g_hitPick;
void __fastcall detourHitPick(void* self, void* frame, void* a3, void* a4);

using HitMoveAssignFn = void*(__fastcall*)(void*, void*);
extern HitMoveAssignFn g_hitMoveAssign;
void* __fastcall detourHitMoveAssign(void* dst, void* src);
const void* __fastcall detourBlockSourceGetBlock(void* region, const void* pos);
void __fastcall detourSetGameMode(void* self, int mode, int extra);
void __fastcall detourNotifyInventoryOpen(void* client);
void* __fastcall detourInputGather(void* a1, void* out, void* a3, void* a4);
void* __fastcall detourMoveIntent(void* out, void* input, void* a3, void* a4, std::uint64_t a5, void* a6);
void* __fastcall detourMoveInputHandler(void* client, void* a2, void* a3, void* a4);
void __fastcall detourContainerOpenHandle(void* packet, void* result, void* callback,
                                          void* network);
void* __fastcall detourInventoryContentRead(void* packet, void* out, void* stream, void* network);
void* __fastcall detourInventoryHoveredSlot(void* controller, void* out);
void* __fastcall detourUiDefLookup(void* self, const void* space, const void* name);
void* __fastcall detourItemHoverTextBuild(const void* stack, void* out, void* level, bool flag);
void __fastcall detourHoverRendererRender(void* self, void* ctx, void* client, void* owner, int pass);
void __fastcall detourMobEffectsRendererRender(void* self, void* ctx, void* client, void* owner, int pass);
void __fastcall detourLocatorBarRendererRender(void* self, void* ctx, void* client, void* owner, int pass, void* area);
void __fastcall detourLocatorBarIcon(void* a, void* mesh, void* texture, float x, float y, float u0, float v0, float u1,
                                     float v1, float w, float h, float scale, float alpha, std::uint32_t color,
                                     std::uint32_t tint, float s0, float s1);
void* __fastcall detourNameTagBuild(void* a1, void* out, void* a3, void* a4, void* actor, const void* text,
                                    const float* position, float a8, const void* a9);
void __fastcall detourMobEffectsLayout(void* layout);
std::uintptr_t __fastcall detourHungerRendererUpdate(void* self, void* a, void* b, void* c);
std::uintptr_t __fastcall detourHeartRendererUpdate(void* self, void* a, void* b, void* c);
bool __fastcall detourAttackCore(void* gameMode, void* target, bool direct, const void* hitPos);
void __fastcall detourSendComplexTx(void* player, void** transaction);
void __fastcall detourLegacyParticleInsert(void* frameBuilder, void* description);
std::byte* directCallTarget(const std::byte* at);
std::byte* resolveLegacyParticleInsert();
void* __fastcall detourOreKeyRowsBuild(void* out, void* rdx, void* r8);
void* __fastcall detourI18nGet(void* self, void* out, const void* key, void* r9);
void* __fastcall detourI18nGetWithParams(void* self, void* out, const void* key, const void* params, const void* shared);
bool translateInto(void* out, const char* key);
void* __fastcall detourSettingsGroupResolve(void* registry, void* out, const void* idView, void* r9);
void* __fastcall detourSettingsGroupRegister(void* registry, const void* idView, void* provider,
                                             void* r9);
void* __fastcall detourSettingsProviderCall(void* self, void* out, void* r8, void* r9);
void* __fastcall detourSettingsFindComponent(void* self, void* out, const void* idView, void* r9);

using UiSliderPublishFn = void(__fastcall*)(void*, float);
extern UiSliderPublishFn g_uiSliderPublish;
void resolveCtlBag(void* publish);
void __fastcall detourUiSliderPublish(void* self, float value);

using ScenePushFn = void(__fastcall*)(void* stack, void* scene, void* a3, void* a4);
extern ScenePushFn g_scenePush;
extern const void* g_tradePushReturn;
void __fastcall detourSceneStackPush(void* stack, void* scene, void* a3, void* a4);
std::uint32_t __fastcall detourContainerScreenTick(void* self);
int __fastcall detourTradeSecondaryInvoke(void* self, void* const* bag);
void* __fastcall detourTradeSelParse(void* sel, const void* bag);
int __fastcall detourTradeSelectorTotal(void* self);
int __fastcall detourTradeTierTotal(void* self, const int* tier);
bool __fastcall detourTradeTierVisible(void* self, const int* tier);
bool __fastcall detourTradeTierUnlocked(void* self, const int* tier);
void* __fastcall detourTradeTierName(void* ret, void* self, const int* tier);
int __fastcall detourTradeCurrentTier(void* owner);
void* __fastcall detourContainerScreenCtor(void* self, void* a2, void* a3, void* a4);
void* __fastcall detourHudScreenCtor(void* self, void* a2, void* a3, void* a4);

using SettingsGroupBuildFn = void*(__fastcall*)(void* self, void* out);
extern SettingsGroupBuildFn g_accessibilitySettingsBuild;
extern SettingsGroupBuildFn g_videoSettingsBuild;
void* __fastcall detourAccessibilitySettingsBuild(void* self, void* out);
void* __fastcall detourVideoSettingsBuild(void* self, void* out);
void __fastcall detourRenderCurrentFrame(void* self, float delta);
void __fastcall detourServerLevelTick(void* level);
void* __fastcall detourLegacyParticleRender(void* engine, void* out, void* a3, void* a4, void* a5, float a6);
int __fastcall detourFmodSystemUpdate(void* system);
void __fastcall detourStartGameHandle(void* self, const void* identifier, const void* packet);
std::uintptr_t __fastcall detourLevelChunkTick(void* chunk, void* a2, void* a3, void* a4);
std::uint64_t __fastcall detourPacketCheckSize(void* self, void* a2, void* a3,
                                               unsigned int receiverIsServer);
std::uint64_t __fastcall detourNetworkSend(void* self, void* a2, void* a3, unsigned int a4);
const void* __fastcall detourContainerGetItem(void* mc, const void* collectionName, int index);
bool __fastcall detourHudCollResolve(void* self, void* coll, std::uintptr_t collHash, std::uintptr_t index, void* name,
                                     std::uintptr_t nameHash, void* out1, void* out2);
void* __fastcall detourContainerScreenDtor(void* self);
int __fastcall detourContainerSm(void* sm, std::uint32_t id, int state, const void* coll, int index);
std::uint64_t __fastcall detourScreenViewDispatch(void* view, void* events);
int __fastcall detourUiEventDispatch(void* self, const void* event, void* r8, void* r9);

using BeRenderLoopFn = void(__fastcall*)(void*, void*, unsigned int);
extern BeRenderLoopFn g_beRenderLoop;
void observeBlockSourceMethods(void* source);
void __fastcall detourBeRenderLoop(void* renderer, void* ctx, unsigned int shadow);
extern bool g_streamerMaskReady;
bool inventoryHooksEnabled();

using LevelBuildDispatchFn = void*(__fastcall*)(void*, void*, void*, void*);
extern LevelBuildDispatchFn g_levelBuildDispatch;
void* __fastcall detourLevelBuildDispatch(void* ret, void* params, void* third, void* fourth);
}
