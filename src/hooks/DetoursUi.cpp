#include <chrono>
#include <condition_variable>
#include <mutex>
#include "hooks/Detours.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/InventoryResync.h"
#include "game/ContainerUi.h"
#include "game/TradeUi.h"
#include "game/InventoryScreen.h"
#include "game/ItemStackRequest.h"
#include "game/UiProbe.h"
#include "game/CustomGuiScale.h"
#include "game/CraftAmount.h"
#include "game/PlaceAmount.h"
#include "bot/BotScreen.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "modules/DebugKeys.h"
#include "modules/OffhandSlot.h"
#include "bot/BotHooks.h"
#include "modules/AppleSkin.h"
#include "modules/BeehiveTooltip.h"
#include "modules/ArmorHUD.h"
#include "modules/LookInfo.h"
#include "modules/FastInventory.h"
#include "modules/ItemScroller.h"
#include "modules/ShulkerPreview.h"
#include "modules/JEI.h"
#include "modules/StreamerMode.h"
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
namespace {

using GameAllocateFn = void*(__fastcall*)(void*, size_t);
}
NotifyInventoryOpenFn g_notifyInventoryOpen = nullptr;
CraftFromOutputFn g_craftFromOutput = nullptr;
ContainerTransferFn g_containerTransfer = nullptr;
InventoryHoveredSlotFn g_inventoryHoveredSlot = nullptr;
containerui::SmHandleFn g_containerSm = nullptr;
ContainerScreenDtorFn g_containerScreenDtor = nullptr;
ContainerScreenTickFn g_containerScreenTick = nullptr;
ContainerScreenCtorFn g_containerScreenCtor = nullptr;
HudScreenCtorFn g_hudScreenCtor = nullptr;
ContainerGetItemFn g_containerGetItem = nullptr;
HudCollResolveFn g_hudCollResolve = nullptr;
HudCollResolveFn g_hudCollBase = nullptr;
TradeInvokeFn g_tradeHoverInvoke = nullptr;
TradeInvokeFn g_tradeSecondaryInvoke = nullptr;
TradeCurrentTierFn g_tradeCurrentTier = nullptr;
TradeSelParseFn g_tradeSelParse = nullptr;
TradeTierCountFn g_tradeSelectorTotal = nullptr;
TradeTierIntFn g_tradeTierTotal = nullptr;
TradeTierBoolFn g_tradeTierVisible = nullptr;
TradeTierBoolFn g_tradeTierUnlocked = nullptr;
TradeTierNameFn g_tradeTierName = nullptr;
UiDefLookupFn g_uiDefLookup = nullptr;
UiEventDispatchFn g_uiEventDispatch = nullptr;
SettingsGroupResolveFn g_settingsGroupResolve = nullptr;
SettingsGroupRegisterFn g_settingsGroupRegister = nullptr;
OpenHowToPlayScreenFn g_openHowToPlayScreen = nullptr;
SettingsProviderCallFn g_settingsProviderCall = nullptr;
SettingsFindComponentFn g_settingsFindComponent = nullptr;
void** g_gameAllocatorGlobal = nullptr;
std::size_t g_gameAllocateSlot = 0;
ItemHoverTextBuildFn g_itemHoverTextBuild = nullptr;
OreKeyRowsBuildFn g_oreKeyRowsBuild = nullptr;
I18nGetFn g_i18nGet = nullptr;
void* g_i18nSelf = nullptr;
I18nGetWithParamsFn g_i18nGetWithParams = nullptr;

void* __fastcall detourCraftFromOutput(void* ctrl, void* out, void* collection, void* amount, void* results)
{
    craftamount::apply(amount);
    return g_craftFromOutput(ctrl, out, collection, amount, results);
}

std::uintptr_t __fastcall detourContainerTransfer(void* ctrl, std::uintptr_t direction, void* from, void* to, void* amount,
                                                 std::uintptr_t flagA, std::uintptr_t flagB)
{
    placeamount::apply(amount);
    return g_containerTransfer(ctrl, direction, from, to, amount, flagA, flagB);
}

void __fastcall detourNotifyInventoryOpen(void* client, int which)
{
    ItemStackRequest& requests = ItemStackRequest::instance();
    InventoryResync::instance().onInventoryOpening();

    const unsigned sendsBefore = requests.inventoryOpenSends();
    if (g_notifyInventoryOpen != nullptr) {
        g_notifyInventoryOpen(client, which);
    }
    const bool sent = requests.inventoryOpenSends() != sendsBefore;

    if (sent) {
        FastInventory::instance().onInventoryOpenSent(client, which);
    }
}

void* __fastcall detourInventoryHoveredSlot(void* controller, void* out)
{
    InventoryScreen::instance().onController();

    return g_inventoryHoveredSlot != nullptr ? g_inventoryHoveredSlot(controller, out) : out;
}

void* __fastcall detourUiDefLookup(void* self, const void* space, const void* name)
{
    void* const value = (g_uiDefLookup != nullptr) ? g_uiDefLookup(self, space, name) : nullptr;
    if (void* const extended = uiprobe::extendDefinition(self, space, name, value)) {
        return extended;
    }
    if (void* const swapped = uiprobe::substituteOwnPage(self, space, name)) {
        return swapped;
    }
    return value;
}

void* __fastcall detourItemHoverTextBuild(const void* stack, void* out, void* level, bool flag)
{
    void* const result = (g_itemHoverTextBuild != nullptr) ? g_itemHoverTextBuild(stack, out, level, flag) : out;
    BeehiveTooltip::instance().onItemHoverText(stack, out);
    DebugKeys::instance().onItemHoverText(stack, out);
    AppleSkin::instance().onItemHoverText(stack, out);
    return result;
}

void* __fastcall detourOreKeyRowsBuild(void* out, void* rdx, void* r8)
{
    uiprobe::substituteKeyRows(rdx);
    void* const result =
        (g_oreKeyRowsBuild != nullptr) ? g_oreKeyRowsBuild(out, rdx, r8) : nullptr;
    return result;
}

void* __fastcall detourI18nGet(void* self, void* out, const void* key, void* r9)
{
    void* const result = (g_i18nGet != nullptr) ? g_i18nGet(self, out, key, r9) : nullptr;
    uiprobe::overrideTranslation(key, out);
    return result;
}

void* __fastcall detourI18nGetWithParams(void* self, void* out, const void* key, const void* params, const void* shared)
{
    return g_i18nGetWithParams(self, out, key, StreamerMode::trustMessageParams(key, params), shared);
}
namespace {

bool translateGuarded(void* out, const void* key, void* params)
{
    __try {
        g_i18nGet(g_i18nSelf, out, key, params);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool translateWithParamsGuarded(void* out, const void* key, const void* params)
{
    alignas(16) std::byte shared[16]{};
    __try {
        g_i18nGetWithParams(g_i18nSelf, out, key, params, shared);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
}

bool translateInto(void* out, const char* key)
{
    if (g_i18nGet == nullptr || g_i18nSelf == nullptr || out == nullptr || key == nullptr) {
        return false;
    }
    struct alignas(8) MsvcString {
        union {
            char buf[16];
            const char* ptr;
        };
        std::uint64_t size;
        std::uint64_t cap;
    } k{};
    const std::size_t len = std::strlen(key);
    if (len < 16) {
        std::memcpy(k.buf, key, len);
        k.cap = 15;
    } else {
        k.ptr = key;
        k.cap = len;
    }
    k.size = len;
    alignas(8) std::byte params[32]{};
    return translateGuarded(out, &k, params);
}

void* __fastcall detourSettingsGroupResolve(void* registry, void* out, const void* idView, void* r9)
{
    uiprobe::beforeSettingsGroupResolve(registry, idView);
    return g_settingsGroupResolve != nullptr ? g_settingsGroupResolve(registry, out, idView, r9) : nullptr;
}

void* __fastcall detourSettingsGroupRegister(void* registry, const void* idView, void* provider,
                                             void* r9)
{
    uiprobe::onSettingsGroupRegister(registry, idView, provider);
    void* const result = (g_settingsGroupRegister != nullptr)
                             ? g_settingsGroupRegister(registry, idView, provider, r9)
                             : nullptr;
    uiprobe::afterSettingsGroupRegister(registry, idView, provider);
    return result;
}

void* __fastcall detourSettingsProviderCall(void* self, void* out, void* r8, void* r9)
{
    void* const result =
        (g_settingsProviderCall != nullptr) ? g_settingsProviderCall(self, out, r8, r9) : nullptr;
    uiprobe::onSettingsProviderCall(self, out);
    return result;
}

void* __fastcall detourSettingsFindComponent(void* self, void* out, const void* idView, void* r9)
{
    void* const result = (g_settingsFindComponent != nullptr)
                             ? g_settingsFindComponent(self, out, idView, r9)
                             : nullptr;
    uiprobe::onSettingsFindComponent(self, out, idView);
    return result;
}
UiSliderPublishFn g_uiSliderPublish = nullptr;
namespace {

using UiCtlBagFn = void*(__fastcall*)(void*);
UiCtlBagFn g_uiCtlBag = nullptr;

struct UiName {
    const char* data;
    unsigned long long size;
};
using UiBagSetFn = void(__fastcall*)(void*, const UiName*, const float*);
UiBagSetFn g_uiBagSet = nullptr;
}

void resolveCtlBag(void* publish)
{
    constexpr std::ptrdiff_t kCallAt = 0x31;
    if (publish == nullptr) {
        return;
    }
    const auto* at = reinterpret_cast<const unsigned char*>(publish) + kCallAt;
    if (!memory::isReadable(at, 5) || at[0] != 0xE8) {
        (notice::failOnce("Detours.nbD1952", L"Schematica: the backup getter was not found (+0x31 is not E8)", "Schematica: the backup getter was not found (+0x31 is not E8)"), log().warn(L"Schematica: the backup getter was not found (+0x31 is not E8)"));
        return;
    }
    std::int32_t rel = 0;
    std::memcpy(&rel, at + 1, sizeof(rel));
    const auto target = reinterpret_cast<std::uintptr_t>(at + 5) + static_cast<std::intptr_t>(rel);
    if (!memory::inGameModule(reinterpret_cast<const void*>(target))
        || !memory::isExecutable(reinterpret_cast<const void*>(target), 1)) {
        (notice::failOnce("Detours.nbD1960", L"Schematica: the backup getter jumps outside the game", "Schematica: the backup getter jumps outside the game"), log().warn(L"Schematica: the backup getter jumps outside the module ({:#x})", target));
        return;
    }
    g_uiCtlBag = reinterpret_cast<UiCtlBagFn>(target);

    constexpr std::ptrdiff_t kSetAt = 0x58;
    const auto* const setAt = reinterpret_cast<const unsigned char*>(publish) + kSetAt;
    if (!memory::isReadable(setAt, 5) || setAt[0] != 0xE8) {
        (notice::failOnce("Detours.nbD1969", L"Schematica: the backup setter was not found (+0x58 is not E8)", "Schematica: the backup setter was not found (+0x58 is not E8)"), log().warn(L"Schematica: the backup setter was not found (+0x58 is not E8)"));
        return;
    }
    std::int32_t setRel = 0;
    std::memcpy(&setRel, setAt + 1, sizeof(setRel));
    const auto setTarget =
        reinterpret_cast<std::uintptr_t>(setAt + 5) + static_cast<std::intptr_t>(setRel);
    if (!memory::inGameModule(reinterpret_cast<const void*>(setTarget))
        || !memory::isExecutable(reinterpret_cast<const void*>(setTarget), 1)) {
        (notice::failOnce("Detours.nbD1978", L"Schematica: the backup setter jumps outside the game", "Schematica: the backup setter jumps outside the game"), log().warn(L"Schematica: the backup setter jumps outside the module ({:#x})", setTarget));
        return;
    }
    g_uiBagSet = reinterpret_cast<UiBagSetFn>(setTarget);
}

void __fastcall detourUiSliderPublish(void* self, float value)
{
    if (g_uiCtlBag != nullptr && self != nullptr
        && memory::isReadable(reinterpret_cast<const char*>(self) + 8, 8)) {
        void* const owner =
            *reinterpret_cast<void* const*>(reinterpret_cast<const char*>(self) + 8);
        if (owner != nullptr) {
            uiprobe::onPageBag(g_uiCtlBag(owner));
        }
    }
    g_uiSliderPublish(self, value);
    float reseed = 0.0F;
    if (uiprobe::onSliderPublish(self, value, reseed)) {
        g_uiSliderPublish(self, reseed);
    }
}
ScenePushFn g_scenePush = nullptr;
const void* g_tradePushReturn = nullptr;
namespace {

struct OffstackScreen {
    void* scene = nullptr;
    void* counts = nullptr;
    void* ctrl = nullptr;
    void* tick = nullptr;
    unsigned long thread = 0;
};
OffstackScreen g_offstack;
std::recursive_mutex g_screenLock;
std::condition_variable_any g_screenReleased;
bool g_screenClosing = false;
std::atomic<bool> g_releaseRequested{false};
bool g_tickingScreen = false;

using CtrlTickFn = std::uint32_t(__fastcall*)(void*);
using SceneCountsReleaseFn = void(__fastcall*)(void*);

void* findControllerTick(void* ctrl, const std::uint8_t* base)
{
    if (ctrl == nullptr || base == nullptr) {
        return nullptr;
    }
    __try {
        const auto* const vt = *static_cast<void* const* const*>(ctrl);
        if (vt == nullptr || !memory::inGameModule(vt)) {
            return nullptr;
        }
        for (int i = 0; i < 16; ++i) {
            const auto* const fn = static_cast<const std::uint8_t*>(vt[i]);
            if (fn == nullptr || !memory::inGameModule(fn) || !memory::isReadable(fn, 0x40)) {
                continue;
            }
            if (fn == base) {
                return const_cast<std::uint8_t*>(fn);
            }
            for (int off = 0; off + 5 <= 0x40; ++off) {
                if (fn[off] != 0xE8) {
                    continue;
                }
                std::int32_t rel = 0;
                std::memcpy(&rel, fn + off + 1, sizeof(rel));
                if (fn + off + 5 + rel == base) {
                    return const_cast<std::uint8_t*>(fn);
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return nullptr;
}

bool readSceneGuarded(void* scene, void** object, void** counts)
{
    __try {
        *object = static_cast<void* const*>(scene)[0];
        *counts = static_cast<void* const*>(scene)[1];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool tickControllerGuarded(CtrlTickFn fn, void* ctrl)
{
    __try {
        fn(ctrl);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void releaseCountsGuarded(void* counts)
{
    if (counts == nullptr) {
        return;
    }
    __try {
        auto* const c = static_cast<std::uint8_t*>(counts);
        void* const* cvt = *reinterpret_cast<void* const* const*>(c);
        if (_InterlockedDecrement(reinterpret_cast<volatile long*>(c + 8)) == 0) {
            reinterpret_cast<SceneCountsReleaseFn>(cvt[0])(c);
            if (_InterlockedDecrement(reinterpret_cast<volatile long*>(c + 0xc)) == 0) {
                reinterpret_cast<SceneCountsReleaseFn>(cvt[1])(c);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool takeTradeScreen(void* scene)
{
    const std::lock_guard lock(g_screenLock);
    if (g_screenClosing || g_offstack.scene) return false;
    void* const ctrl = ItemScroller::instance().offstackTradeController();
    if (ctrl == nullptr) {
        return false;
    }
    void* object = nullptr;
    void* counts = nullptr;
    if (!readSceneGuarded(scene, &object, &counts) || object == nullptr) {
        return false;
    }
    void* const tick = findControllerTick(
        ctrl, reinterpret_cast<const std::uint8_t*>(Scanner::instance().address(Target::ContainerScreenTick)));
    if (tick == nullptr) {
        static bool warned = false;
        if (!warned) {
            warned = true;
            log().warn(L"Hooks: could not find the tick of the trade screen controller; the auto trade is off");
        }
        return false;
    }
    g_offstack = OffstackScreen{object, counts, ctrl, tick, GetCurrentThreadId()};
    ItemScroller::instance().onTradeScreenHeldOffstack();
    return true;
}
}

namespace {
struct BotOffstack { void* player = nullptr; OffstackScreen screen; };
BotOffstack g_botOffstack[bot::botscreen::kMaxScreens];

bool takeBotScreen(void* scene)
{
    void* object = nullptr;
    void* counts = nullptr;
    if (!readSceneGuarded(scene, &object, &counts) || object == nullptr) return false;
    void* const player = bot::botscreen::claimsScene(object);
    if (!player) return false;
    for (auto& held : g_botOffstack) {
        if (held.player) continue;
        held = BotOffstack{player, OffstackScreen{object, counts, bot::botscreen::controller(player), nullptr, GetCurrentThreadId()}};
        bot::botscreen::setHeld(player, true);
        log().info(L"Hooks: kept the bot's screen off the stack");
        return true;
    }
    return false;
}
}

void __fastcall detourSceneStackPush(void* stack, void* scene, void* a3, void* a4)
{
    if (scene != nullptr && g_tradePushReturn != nullptr && _ReturnAddress() == g_tradePushReturn
        && takeTradeScreen(scene)) {
        return;
    }
    if (scene != nullptr && takeBotScreen(scene)) {
        return;
    }
    if (g_scenePush != nullptr) {
        g_scenePush(stack, scene, a3, a4);
    }
    if (offstackScreenHeld()) {
        releaseOffstackScreen(L"another screen was pushed");
    }
}

std::uint32_t __fastcall detourContainerScreenTick(void* self)
{
    const std::uint32_t dirty = (g_containerScreenTick != nullptr) ? g_containerScreenTick(self) : 0;
    return dirty | containerui::onScreenTickHook(self);
}

int __fastcall detourTradeHoverInvoke(void* self, void* const* bag)
{
    if (bag != nullptr) {
        tradeui::onHoverInvoke(*bag);
    }
    return (g_tradeHoverInvoke != nullptr) ? g_tradeHoverInvoke(self, bag) : 0;
}

int __fastcall detourTradeSecondaryInvoke(void* self, void* const* bag)
{
    const int result = (g_tradeSecondaryInvoke != nullptr) ? g_tradeSecondaryInvoke(self, bag) : 0;
    if (self != nullptr && bag != nullptr) {
        void* ctrl = nullptr;
        std::memcpy(&ctrl, static_cast<const std::byte*>(self) + 8, sizeof(ctrl));
        tradeui::onSecondaryInvoke(ctrl, *bag);
    }
    return result;
}

void* __fastcall detourTradeSelParse(void* sel, const void* bag)
{
    void* const result = g_tradeSelParse(sel, bag);
    tradeui::afterSelParse(sel);
    return result;
}
int __fastcall detourTradeSelectorTotal(void* self)
{
    const int n = g_tradeSelectorTotal(self);
    return (n > 0 && tradeui::favoriteTierShown(self)) ? n + 1 : n;
}
int __fastcall detourTradeTierTotal(void* self, const int* tier)
{
    if (tier != nullptr && tradeui::favoriteTierShown(self)) {
        if (*tier == 0) {
            return tradeui::favoriteTierRows();
        }
        const int raw = *tier - 1;
        int count = 0;
        bool emptied = false;
        if (tradeui::restRows(raw, count, emptied)) {
            return count;
        }
        return g_tradeTierTotal(self, &raw);
    }
    return g_tradeTierTotal(self, tier);
}
bool __fastcall detourTradeTierVisible(void* self, const int* tier)
{
    if (tier != nullptr && tradeui::favoriteTierShown(self)) {
        if (*tier == 0) {
            return true;
        }
        const int raw = *tier - 1;
        int count = 0;
        bool emptied = false;
        if (tradeui::restRows(raw, count, emptied) && emptied) {
            return false;
        }
        return g_tradeTierVisible(self, &raw);
    }
    return g_tradeTierVisible(self, tier);
}
bool __fastcall detourTradeTierUnlocked(void* self, const int* tier)
{
    if (tier != nullptr && tradeui::favoriteTierShown(self)) {
        if (*tier == 0) {
            return true;
        }
        const int raw = *tier - 1;
        return g_tradeTierUnlocked(self, &raw);
    }
    return g_tradeTierUnlocked(self, tier);
}
void* __fastcall detourTradeTierName(void* ret, void* self, const int* tier)
{
    if (tier != nullptr && tradeui::favoriteTierShownAny()) {
        if (*tier == 0) {
            tradeui::writeFavoriteTierName(ret);
            return ret;
        }
        const int raw = *tier - 1;
        return g_tradeTierName(ret, self, &raw);
    }
    return g_tradeTierName(ret, self, tier);
}
int __fastcall detourTradeCurrentTier(void* owner)
{
    const int value = g_tradeCurrentTier(owner);
    return tradeui::overrideTier(owner, value, _ReturnAddress());
}

void* __fastcall detourContainerScreenCtor(void* self, void* a2, void* a3, void* a4)
{
    void* const result = (g_containerScreenCtor != nullptr) ? g_containerScreenCtor(self, a2, a3, a4) : self;
    bot::botscreen::onConstructed(self);
    if (!bot::botscreen::isHiddenController(self)) {
        containerui::onScreenConstructed(self);
    }
    return result;
}

void* __fastcall detourHudScreenCtor(void* self, void* a2, void* a3, void* a4)
{
    void* const result = (g_hudScreenCtor != nullptr) ? g_hudScreenCtor(self, a2, a3, a4) : self;
    containerui::onHudConstructed(self);
    return result;
}
SettingsGroupBuildFn g_accessibilitySettingsBuild = nullptr;
SettingsGroupBuildFn g_videoSettingsBuild = nullptr;

void* __fastcall detourAccessibilitySettingsBuild(void* self, void* out)
{
    void* const result = g_accessibilitySettingsBuild(self, out);
    uiprobe::onGuiScaleGroupBuilt(out, 1);
    return result;
}

void* __fastcall detourVideoSettingsBuild(void* self, void* out)
{
    void* const result = g_videoSettingsBuild(self, out);
    uiprobe::onGuiScaleGroupBuilt(out, 0);
    return result;
}

const void* __fastcall detourContainerGetItem(void* mc, const void* collectionName, int index)
{
    if (mc != nullptr && mc == OffhandSlot::hudManager()) {
        if (const void* const own = OffhandSlot::offhandStackFor(collectionName, index)) {
            return own;
        }
    }
    if (mc != nullptr && mc == ArmorHUD::hudManager()) {
        if (const void* const own = ArmorHUD::stackFor(collectionName, index)) {
            return own;
        }
    }
    if (mc != nullptr && mc == LookInfo::hudManager()) {
        if (const void* const own = LookInfo::stackFor(collectionName, index)) {
            return own;
        }
    }
    if (const void* const own = ShulkerPreview::stackFor(collectionName, index)) {
        return own;
    }
    if (const void* const own = JEI::stackFor(collectionName, index)) {
        return own;
    }
    return g_containerGetItem(mc, collectionName, index);
}

bool __fastcall detourHudCollResolve(void* self, void* coll, std::uintptr_t collHash, std::uintptr_t index, void* name,
                                     std::uintptr_t nameHash, void* out1, void* out2)
{
    containerui::onHudResolving(self);
    if (g_hudCollBase != nullptr && containerui::hudForwardsToBase(static_cast<std::uint32_t>(nameHash))) {
        return g_hudCollBase(self, coll, collHash, index, name, nameHash, out1, out2);
    }
    return g_hudCollResolve(self, coll, collHash, index, name, nameHash, out1, out2);
}

void* __fastcall detourContainerScreenDtor(void* self)
{
    containerui::onScreenDestroyed(self);
    bot::botscreen::DestroyScope scope(self);
    return (g_containerScreenDtor != nullptr) ? g_containerScreenDtor(self) : self;
}

int __fastcall detourContainerSm(void* sm, std::uint32_t id, int state, const void* coll, int index)
{
    int result = 0;
    if (containerui::onSmHandle(sm, id, state, coll, index, result)) {
        return result;
    }
    return (g_containerSm != nullptr) ? g_containerSm(sm, id, state, coll, index) : 0;
}

int __fastcall detourUiEventDispatch(void* self, const void* event, void* r8, void* r9)
{
    uiprobe::onUiEvent(self, event);
    return (g_uiEventDispatch != nullptr) ? g_uiEventDispatch(self, event, r8, r9) : 0;
}

void* callUiDefLookup(void* self, const void* space, const void* name)
{
    if (g_uiDefLookup == nullptr || self == nullptr) {
        return nullptr;
    }
    return g_uiDefLookup(self, space, name);
}

bool setUiBagNumber(void* holder, const char* name, unsigned long long size, float value)
{
    if (g_uiBagSet == nullptr || holder == nullptr || name == nullptr) {
        return false;
    }
    const UiName key{name, size};
    g_uiBagSet(holder, &key, &value);
    return true;
}

void* uiBagSetFunction()
{
    return reinterpret_cast<void*>(g_uiBagSet);
}

void* gameClientInstance() { return g_clientInstance.load(std::memory_order_relaxed); }
bool streamerModeAvailable() { return g_i18nGet != nullptr && g_i18nGetWithParams != nullptr && g_streamerMaskReady; }
bool translate(void* out, const char* key) { return translateInto(out, key); }

bool translateWith(void* out, const void* key, const void* params)
{
    if (g_i18nGetWithParams == nullptr || g_i18nSelf == nullptr || out == nullptr || key == nullptr || params == nullptr) {
        return false;
    }
    return translateWithParamsGuarded(out, key, params);
}

bool callOpenHowToPlayScreen()
{
    void* const client = g_clientInstance.load(std::memory_order_relaxed);
    if (g_openHowToPlayScreen == nullptr || client == nullptr) {
        return false;
    }
    void* fake[2] = {nullptr, client};
    __try {
        g_openHowToPlayScreen(&fake[0]);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
namespace {

std::ptrdiff_t g_getSceneStackSlot = -1;
std::ptrdiff_t g_popScreenSlot = -1;

bool resolvePopSlots()
{
    if (g_getSceneStackSlot > 0 && g_popScreenSlot > 0) {
        return true;
    }
    const auto* open = reinterpret_cast<const std::uint8_t*>(Scanner::instance().address(Target::OpenHowToPlayScreen));
    const auto* pop = reinterpret_cast<const std::uint8_t*>(Scanner::instance().address(Target::ScenePopCall));
    if (open == nullptr || pop == nullptr || !memory::isReadable(open, 40) || !memory::isReadable(pop, 16)) {
        return false;
    }
    if (open[30] != 0x48 || open[31] != 0x8B || open[32] != 0x80 || pop[7] != 0x48 || pop[8] != 0x8B || pop[9] != 0x80) {
        return false;
    }
    std::int32_t a = 0;
    std::int32_t b = 0;
    std::memcpy(&a, open + 33, 4);
    std::memcpy(&b, pop + 10, 4);
    if (a <= 0 || a > 0x2000 || (a % 8) != 0 || b <= 0 || b > 0x400 || (b % 8) != 0) {
        return false;
    }
    g_getSceneStackSlot = a;
    g_popScreenSlot = b;
    return true;
}

struct alignas(8) SceneStackRef {
    void* alive = nullptr;
    void* counts = nullptr;
    void* stack = nullptr;
};

using GetSceneStackFn = SceneStackRef*(__fastcall*)(void* client, SceneStackRef* out);
using PopScreenFn = void(__fastcall*)(void* stack, int count);
using CountsReleaseFn = void(__fastcall*)(void* counts);

bool popTopScreenGuarded(void* client)
{
    __try {
        void* const* vt = *static_cast<void* const* const*>(client);
        const auto get = reinterpret_cast<GetSceneStackFn>(vt[g_getSceneStackSlot / 8]);
        SceneStackRef ref;
        get(client, &ref);
        bool ok = false;
        if (ref.alive != nullptr && *static_cast<const volatile std::uint8_t*>(ref.alive) != 0 && ref.stack != nullptr) {
            void* const* svt = *static_cast<void* const* const*>(ref.stack);
            reinterpret_cast<PopScreenFn>(svt[g_popScreenSlot / 8])(ref.stack, 1);
            ok = true;
        }
        if (ref.counts != nullptr) {
            auto* const c = static_cast<std::uint8_t*>(ref.counts);
            void* const* cvt = *reinterpret_cast<void* const* const*>(c);
            if (_InterlockedDecrement(reinterpret_cast<volatile long*>(c + 8)) == 0) {
                reinterpret_cast<CountsReleaseFn>(cvt[0])(c);
                if (_InterlockedDecrement(reinterpret_cast<volatile long*>(c + 0xc)) == 0) {
                    reinterpret_cast<CountsReleaseFn>(cvt[1])(c);
                }
            }
        }
        return ok;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
}

bool popTopScreen()
{
    void* const client = g_clientInstance.load(std::memory_order_relaxed);
    if (client == nullptr || !resolvePopSlots()) {
        return false;
    }
    const bool ok = popTopScreenGuarded(client);
    static int said = 0;
    if (said < 4) {
        ++said;
        log().info(L"Hooks: popped the top screen {} (scene stack slots +{:#x} / +{:#x})", ok ? L"ok" : L"FAILED",
                   g_getSceneStackSlot, g_popScreenSlot);
    }
    return ok;
}
namespace {

constexpr std::string_view kClientOpenShape =
    "48 8B 06 48 8B 80 ? ? ? ? 48 8D 55 ? 48 89 F1 FF 15 ? ? ? ? 48 8B 45 ? 48 85 C0 75 ? "
    "C7 04 25 00 00 00 00 DE C0 AD DE 80 38 00 75 ? C7 04 25 00 00 00 00 DE C0 AD DE "
    "48 8B 5D ? 48 8B 06 48 8B 80 ? ? ? ? 48 89 F1 FF 15 ? ? ? ? 90 48 8D 55 ? 48 89 C1 41 89 F8 "
    "E8 ? ? ? ? 90 48 8B 03 48 8B 80 ? ? ? ? 48 8D 55 ? 48 89 D9 45 31 C0 FF 15";
constexpr std::size_t kNotifyBodyBytes = 0x500;

using CreateInventoryScreenFn = void(__fastcall*)(void* context, void* screenOut, int which);
using PushScreenFn = void(__fastcall*)(void* stack, void* screen, int flags);

struct InventoryScreenOpener {
    std::ptrdiff_t stackSlot = 0;
    std::ptrdiff_t contextSlot = 0;
    std::ptrdiff_t pushSlot = 0;
    CreateInventoryScreenFn create = nullptr;
};
InventoryScreenOpener g_inventoryOpener;
std::atomic<int> g_inventoryOpenerState{0};

bool validSlot(std::int32_t slot, std::int32_t limit)
{
    return slot > 0 && slot < limit && (slot % 8) == 0;
}

bool resolveInventoryOpener()
{
    if (const int state = g_inventoryOpenerState.load(std::memory_order_acquire); state != 0) {
        return state > 0;
    }
    auto* const notify = Scanner::instance().address(Target::NotifyInventoryOpen);
    int state = -1;
    std::size_t hits = 0;
    if (notify != nullptr && memory::isReadable(notify, kNotifyBodyBytes)) {
        const ScanHit hit = scanRange(std::span(notify, kNotifyBodyBytes), kClientOpenShape);
        hits = hit.count;
        if (hit.count == 1) {
            const auto* const at = reinterpret_cast<const std::uint8_t*>(hit.address);
            std::int32_t stack = 0, context = 0, push = 0, rel = 0;
            std::memcpy(&stack, at + 6, 4);
            std::memcpy(&context, at + 69, 4);
            std::memcpy(&push, at + 105, 4);
            std::memcpy(&rel, at + 94, 4);
            const auto refAt = static_cast<std::int8_t>(at[13]);
            const auto stackAt = static_cast<std::int8_t>(at[62]);
            std::byte* const create = hit.address + 98 + rel;
            if (validSlot(stack, 0x2000) && validSlot(context, 0x2000) && validSlot(push, 0x400)
                && stackAt - refAt == static_cast<int>(offsetof(SceneStackRef, stack))
                && memory::isExecutable(create, 1)) {
                g_inventoryOpener = {stack, context, push, reinterpret_cast<CreateInventoryScreenFn>(create)};
                state = 1;
            }
        }
    }
    if (state < 0) {
        log().warn(L"Hooks: the client-side inventory branch of notifyInventoryOpen has another shape ({} hit(s)); "
                   L"FastInventory is unavailable", hits);
    }
    g_inventoryOpenerState.store(state, std::memory_order_release);
    return state > 0;
}

InventoryOpenResult openInventoryScreenGuarded(void* client, int which)
{
    __try {
        void* const* vt = *static_cast<void* const* const*>(client);
        SceneStackRef ref;
        reinterpret_cast<GetSceneStackFn>(vt[g_inventoryOpener.stackSlot / 8])(client, &ref);
        InventoryOpenResult result = InventoryOpenResult::NotReady;
        if (ref.alive != nullptr && *static_cast<const volatile std::uint8_t*>(ref.alive) != 0 && ref.stack != nullptr) {
            void* const context = reinterpret_cast<void*(__fastcall*)(void*)>(vt[g_inventoryOpener.contextSlot / 8])(client);
            void* screen[2]{};
            if (context != nullptr) {
                g_inventoryOpener.create(context, screen, which);
            }
            if (screen[0] != nullptr) {
                void* const* svt = *static_cast<void* const* const*>(ref.stack);
                reinterpret_cast<PushScreenFn>(svt[g_inventoryOpener.pushSlot / 8])(ref.stack, screen, 0);
                result = InventoryOpenResult::Opened;
            } else {
                releaseCountsGuarded(screen[1]);
            }
        }
        releaseCountsGuarded(ref.counts);
        return result;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return InventoryOpenResult::Faulted;
    }
}
}

bool canOpenInventoryScreen()
{
    return resolveInventoryOpener();
}

InventoryOpenResult openInventoryScreen(void* client, int which)
{
    if (client == nullptr || !resolveInventoryOpener()) {
        return InventoryOpenResult::NotReady;
    }
    return openInventoryScreenGuarded(client, which);
}
namespace {

constexpr std::ptrdiff_t kSceneStackBegin = 0x18;
constexpr std::ptrdiff_t kSceneStackEnd = 0x20;
constexpr std::ptrdiff_t kSceneStackStride = 0x20;
constexpr std::ptrdiff_t kSceneStackMaxCount = 64;

int sceneStackCountGuarded(void* client)
{
    __try {
        void* const* vt = *static_cast<void* const* const*>(client);
        SceneStackRef ref;
        reinterpret_cast<GetSceneStackFn>(vt[g_getSceneStackSlot / 8])(client, &ref);
        int count = -1;
        if (ref.alive != nullptr && *static_cast<const volatile std::uint8_t*>(ref.alive) != 0 && ref.stack != nullptr) {
            const auto* const bytes = static_cast<const std::byte*>(ref.stack);
            const std::ptrdiff_t size = *reinterpret_cast<const char* const*>(bytes + kSceneStackEnd)
                                        - *reinterpret_cast<const char* const*>(bytes + kSceneStackBegin);
            if (size >= 0 && size % kSceneStackStride == 0 && size / kSceneStackStride <= kSceneStackMaxCount) {
                count = static_cast<int>(size / kSceneStackStride);
            }
        }
        if (ref.counts != nullptr) {
            auto* const c = static_cast<std::uint8_t*>(ref.counts);
            void* const* cvt = *reinterpret_cast<void* const* const*>(c);
            if (_InterlockedDecrement(reinterpret_cast<volatile long*>(c + 8)) == 0) {
                reinterpret_cast<CountsReleaseFn>(cvt[0])(c);
                if (_InterlockedDecrement(reinterpret_cast<volatile long*>(c + 0xc)) == 0) {
                    reinterpret_cast<CountsReleaseFn>(cvt[1])(c);
                }
            }
        }
        return count;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
}

int sceneStackCount()
{
    void* const client = g_clientInstance.load(std::memory_order_relaxed);
    if (client == nullptr || !resolvePopSlots()) {
        return -1;
    }
    return sceneStackCountGuarded(client);
}

bool offstackScreenHeld()
{
    const std::lock_guard lock(g_screenLock);
    return g_offstack.scene != nullptr;
}

bool tickOffstackScreen()
{
    std::unique_lock lock(g_screenLock);
    if (!g_offstack.scene || !g_offstack.tick) return false;
    if (GetCurrentThreadId() != g_offstack.thread || g_tickingScreen) return true;
    g_tickingScreen = true;
    auto tick = reinterpret_cast<CtrlTickFn>(g_offstack.tick);
    void* const controller = g_offstack.ctrl;
    lock.unlock();
    const bool ok = tickControllerGuarded(tick, controller);
    lock.lock();
    g_tickingScreen = false;
    if (g_releaseRequested) releaseOffstackScreen(L"release requested during tick");
    return ok;
}

void serviceOffstackRelease()
{
    if (!g_releaseRequested.load(std::memory_order_acquire)) return;
    const std::lock_guard lock(g_screenLock);
    if (g_releaseRequested && g_offstack.thread == GetCurrentThreadId())
        releaseOffstackScreen(L"owner thread release");
}

void closeOffstackScreen()
{
    std::unique_lock lock(g_screenLock);
    g_screenClosing = true;
    if (!g_offstack.scene) return;
    g_releaseRequested = true;
    if (!g_screenReleased.wait_for(lock, std::chrono::seconds(3), [] { return !g_offstack.scene; })) {
        log().warn(L"Hooks: the kept trade screen was not released on its thread within 3 s; leaving it to the game");
        g_offstack = OffstackScreen{};
        g_releaseRequested = false;
    }
}

void releaseOffstackScreen(const wchar_t* why)
{
    const std::lock_guard lock(g_screenLock);
    if (!g_offstack.scene) return;
    if (GetCurrentThreadId() != g_offstack.thread || g_tickingScreen) {
        g_releaseRequested = true;
        return;
    }
    g_releaseRequested = false;
    const OffstackScreen held = g_offstack;
    g_offstack = OffstackScreen{};
    ItemScroller::instance().onOffstackTradeReleased();
    releaseCountsGuarded(held.counts);
    g_screenReleased.notify_all();
    static int said = 0;
    if (said < 8) {
        ++said;
        log().info(L"Hooks: released the trade screen that was never pushed — {}", why);
    }
}

bool botScreenHeld(void* player)
{
    for (const auto& held : g_botOffstack) if (held.player == player && held.screen.scene) return true;
    return false;
}
void releaseBotScreen(void* player, const wchar_t* why)
{
    for (auto& entry : g_botOffstack) {
        if (!player || entry.player != player) continue;
        if (bot::botscreen::worldEnded(player)) {
            bot::botscreen::dropEnded();
            return;
        }
        const OffstackScreen held = entry.screen;
        entry = BotOffstack{};
        if (held.thread != 0 && GetCurrentThreadId() != held.thread) {
            static bool warned = false;
            if (!warned) {
                warned = true;
                log().warn(L"Hooks: releasing the bot's kept screen from thread {} (it was kept on thread {})",
                           GetCurrentThreadId(), held.thread);
            }
        }
        bot::botscreen::setHeld(player, false);
        releaseCountsGuarded(held.counts);
        static int said = 0;
        if (said < 16) {
            ++said;
            log().info(L"Hooks: released the bot's screen that was never pushed — {}", why);
        }
        return;
    }
}
void forgetBotScreen(void* player)
{
    for (auto& entry : g_botOffstack) if (player && entry.player == player) entry = BotOffstack{};
}
void releaseAllBotScreens(const wchar_t* why)
{
    for (auto& entry : g_botOffstack) if (entry.player) releaseBotScreen(entry.player, why);
}

bool callSettingsGroupRegister(void* registry, const void* idView, void* provider)
{
    if (g_settingsGroupRegister == nullptr || registry == nullptr || idView == nullptr
        || provider == nullptr) {
        return false;
    }
    __try {
        g_settingsGroupRegister(registry, idView, provider, nullptr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool callClientRefreshScreenSize(void* client)
{
    using Fn = void(__fastcall*)(void*);
    const auto fn = Scanner::instance().addressAs<Fn>(Target::ClientRefreshScreenSize);
    if (fn == nullptr || client == nullptr) return false;
    __try {
        fn(client);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool executableGameFunction(const void* fn, std::atomic<const void*>& checked)
{
    if (fn == checked.load(std::memory_order_relaxed)) return true;
    if (!memory::inGameModule(fn) || !memory::isExecutable(fn, 1)) return false;
    checked.store(fn, std::memory_order_relaxed);
    return true;
}
static std::atomic<const void*> g_checkedAllocate{nullptr};
static std::atomic<const void*> g_checkedFree{nullptr};

void* callGameAllocate(size_t size)
{
    constexpr size_t kMaxGameAllocation = 64u << 20;
    if (g_gameAllocatorGlobal == nullptr || size == 0 || size > kMaxGameAllocation) {
        return nullptr;
    }
    __try {
        void* allocator = *g_gameAllocatorGlobal;
        if (!allocator) return nullptr;
        auto* vtable = *static_cast<unsigned char**>(allocator);
        if (!memory::inGameModule(vtable)) return nullptr;
        const auto fn = *reinterpret_cast<GameAllocateFn*>(vtable + g_gameAllocateSlot);
        if (!executableGameFunction(reinterpret_cast<void*>(fn), g_checkedAllocate)) return nullptr;
        return fn(allocator, size);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool callGameFree(void* data)
{
    if (!data) return true;
    if (!g_gameAllocatorGlobal) return false;
    constexpr std::size_t kFreeSlot = 0x10;
    using FreeFn = void(__fastcall*)(void*, void*);
    __try {
        void* allocator = *g_gameAllocatorGlobal;
        if (!allocator) return false;
        auto* vtable = *static_cast<unsigned char**>(allocator);
        if (!memory::inGameModule(vtable)) return false;
        const auto fn = *reinterpret_cast<FreeFn*>(vtable + kFreeSlot);
        if (!executableGameFunction(reinterpret_cast<void*>(fn), g_checkedFree)) return false;
        fn(allocator, data);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void* callSettingsFindComponent(void* registry, const void* idView)
{
    if (g_settingsFindComponent == nullptr || registry == nullptr || idView == nullptr) {
        return nullptr;
    }
    unsigned char out[16]{};
    __try {
        g_settingsFindComponent(registry, out, idView, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
    if (out[8] != 1) {
        return nullptr;
    }
    void* found = nullptr;
    std::memcpy(&found, out, sizeof(found));
    return found;
}
}
