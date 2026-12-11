#include "config/WriteSwitches.h"

#include "core/Json.h"

#include <algorithm>
#include <map>
#include <set>

namespace tsukuyomi::writes {

namespace {

constexpr const char* kPlayerViewNeeds =
    "AntiEffect,AutoTool,CreativeNoClip,FastBlockPlacement,FreeCamera,Fullbright,HandRestock,"
    "OffhandSwap,Scaffold,Schematica,FlexiblePlacement,LightOverlay,RedstoneSignal,LiquidView,BlockHighlight,NoRender:fog,DebugScreen,ChatCommands,AppleSkin,ArmorHUD,IgnoreBlock,LocatorBar,NameTags:showPlatform,FullBlockHitbox,WorldEdit,DebugStick,LookInfo";

const std::vector<Entry> kTable = {
    {"AbilitiesAccess", Kind::Hook, "CreativeNoClip", "", ""},
    {"AccessibilitySettingsBuild", Kind::Hook, "CustomGuiScale", "", ""},
    {"AttackCore", Kind::Hook, "AutoTool:attack", "", ""},
    {"BeRenderLoop", Kind::Hook, "DebugScreen,Schematica,FlexiblePlacement,LightOverlay,RedstoneSignal,LiquidView,BlockHighlight,IgnoreBlock,LocatorBar,NameTags:showPlatform,BlockEntityOptimizer", "Scaffold,Bot", ""},
    {"BlockEntityOptimizer.AnyInsert", Kind::Hook, "", "BlockEntityOptimizer", ""},
    {"BlockEntityOptimizer.MeshRender", Kind::Hook, "", "BlockEntityOptimizer", ""},
    {"BlockEntityOptimizer.RenderImmediately", Kind::Hook, "", "BlockEntityOptimizer", ""},
    {"BlockEntityOptimizer.ChunkTick", Kind::Hook, "", "BlockEntityOptimizer", ""},
    {"BlockActorMeshSubmit", Kind::Hook, "", "BlockOverlay", ""},
    {"BlockOutlineEdge", Kind::Hook, "", "BlockOverlay:width", ""},
    {"BlockSourceGetBlock", Kind::Hook, "Schematica", "", ""},
    {"BlockSourceGetExtra", Kind::Hook, "", "Schematica", ""},
    {"CameraDirectLookTurn", Kind::Hook, "AngleSnap", "Zoom:sensitivity", ""},
    {"CameraOrbitTurn", Kind::Hook, "AngleSnap", "Zoom:sensitivity", ""},
    {"CameraUpdate", Kind::Hook, "FreeCamera", "Schematica", ""},
    {"CommandAutoComplete", Kind::Hook, "", "ChatCommand:complete", ""},
    {"CommandAutoCompleteFilter", Kind::Hook, "", "ChatCommand:complete", ""},
    {"CommandRegistryLoadPacket", Kind::Hook, "", "ChatCommand:complete", ""},
    {"ContainerGetItem", Kind::Hook, "ArmorHUD,OffhandSlot,ShulkerPreview:tooltip", "", ""},
    {"ContainerOpenHandle", Kind::Hook, "HandRestock,OffhandSwap,FastInventory", "", ""},
    {"ContainerScreenCtor", Kind::Hook, "ArmorHUD,EffectTimer,InventoryEffects,InventoryHUD,ItemScroller,Schematica:collect,ContainerRestock,ShulkerPreview,TradeUnlock", "", ""},
    {"ContainerScreenDtor", Kind::Hook, "InventoryEffects,ItemScroller,Schematica:collect,ContainerRestock,ShulkerPreview,TradeUnlock", "", ""},
    {"ContainerScreenTick", Kind::Hook, "InventoryEffects,ItemScroller,Schematica:collect,ContainerRestock,ShulkerPreview,TradeUnlock", "", ""},
    {"ContainerSm", Kind::Hook, "ItemScroller,Schematica:collect,ContainerRestock", "", ""},
    {"ContainerTransfer", Kind::Hook, "", "ItemScroller", ""},
    {"CraftFromOutput", Kind::Hook, "", "ItemScroller", ""},
    {"DismountButton", Kind::Hook, "", "FreeCamera", ""},
    {"EmoteWheelCtor", Kind::Hook, "DebugScreen:gameModeWheel", "", ""},
    {"EmoteWheelDtor", Kind::Hook, "DebugScreen:gameModeWheel", "", ""},
    {"EmoteWheelSelected", Kind::Hook, "DebugScreen:gameModeWheel", "", ""},
    {"EmoteWheelImage", Kind::Hook, "DebugScreen:gameModeWheel", "", ""},
    {"EmoteWheelImageValid", Kind::Hook, "DebugScreen:gameModeWheel", "", ""},
    {"EmoteWheelFileSystem", Kind::Hook, "DebugScreen:gameModeWheel", "", ""},
    {"EmoteWheelEmoteValid", Kind::Hook, "DebugScreen:gameModeWheel", "", ""},
    {"EmoteWheelName", Kind::Hook, "DebugScreen:gameModeWheel", "", ""},
    {"GameButtonApplyMapping", Kind::Hook, "", "Zoom,FreeCamera", ""},
    {"GameButtonBindAction", Kind::Hook, "Hotkeys", "", ""},
    {"GameButtonFindKeymap", Kind::Hook, "Hotkeys", "", ""},
    {"GameButtonInputUpdate", Kind::Hook, "Hotkeys", "", ""},
    {"GameButtonPadBind", Kind::Hook, "Hotkeys", "", ""},
    {"GameModeContinueDestroyBlock", Kind::Hook, "FastBlockBreak", "", ""},
    {"GameModeDestroyBlock", Kind::Hook, "FastBlockBreak", "", ""},
    {"GameModeStartDestroyWrapper", Kind::Hook, "WorldEdit,DebugStick", "", ""},
    {"GetActorEffect", Kind::Hook, "AntiEffect,Fullbright", "", ""},
    {"GetDestroySpeed", Kind::Hook, "AutoTool", "", ""},
    {"GuiScaleCompute", Kind::Hook, "CustomGuiScale", "", ""},
    {"GuiScaleOptionGet", Kind::Hook, "CustomGuiScale", "", ""},
    {"GuiScaleOptionList", Kind::Hook, "CustomGuiScale", "", ""},
    {"GuiScaleOptionSet", Kind::Hook, "CustomGuiScale", "", ""},
    {"HeartRendererUpdate", Kind::Hook, "AppleSkin", "", ""},
    {"HitResultAssign", Kind::Hook, "AirPlace,FastBlockPlacement,FlexiblePlacement,Scaffold,Schematica,DebugStick", "DebugScreen", ""},
    {"HitResultMoveAssign", Kind::Hook, "", "DebugScreen", ""},
    {"HitResultPick", Kind::Hook, "AirPlace,FastBlockPlacement,FullBlockHitbox", "", ""},
    {"BlockAabbClip", Kind::Hook, "FullBlockHitbox", "", ""},
    {"HitSelectDraw", Kind::Hook, "BlockOverlay", "", ""},
    {"HotbarScrollButton", Kind::Hook, "", "FreeCamera,AirPlace", ""},
    {"HoverRendererRender", Kind::Hook, "AppleSkin", "", ""},
    {"HudHotbarScrollNext", Kind::Hook, "", "FreeCamera,AirPlace", ""},
    {"HudHotbarScrollPrev", Kind::Hook, "", "FreeCamera,AirPlace", ""},
    {"HudCollectionResolve", Kind::Hook, "", "AppleSkin,ArmorHUD,DebugScreen,EffectTimer,InventoryHUD,OffhandSlot,PlayerList,ShulkerPreview:icons", ""},
    {"HudScreenCtor", Kind::Hook, "ArmorHUD,EffectTimer,InventoryEffects,InventoryHUD,OffhandSlot", "", ""},
    {"HungerRendererUpdate", Kind::Hook, "AppleSkin", "", ""},
    {"I18nGet", Kind::Hook, "", "EffectTimer,InventoryEffects,Menu:settings", ""},
    {"I18nGetWithParams", Kind::Hook, "", "StreamerMode", ""},
    {"InputGather", Kind::Hook, "FreeCamera,ToggleSneakSprint,Schematica:autosneak", "FastBlockPlacement,ItemScroller", ""},
    {"InventoryContentRead", Kind::Hook, "OffhandSwap", "HandRestock", ""},
    {"InventoryHoveredSlot", Kind::Hook, "FastInventory", "OffhandSwap", ""},
    {"ItemHoverTextBuild", Kind::Hook, "AppleSkin,BeehiveTooltip", "DebugScreen", ""},
    {"JeiSearchFilter", Kind::Hook, "JEI", "", ""},
    {"JeiTabFilter", Kind::Hook, "JEI", "", ""},
    {"KeyBindingUnassignConflicts", Kind::Hook, "AllowDuplicateKeys", "", ""},
    {"KeyBindingUnassignOthers", Kind::Hook, "AllowDuplicateKeys", "", ""},
    {"EnchantCommandExecute", Kind::Hook, "ExtendedEnchantLevel", "", ""},
    {"EnchantLevelRangeCheck", Kind::Hook, "ExtendedEnchantLevel", "", ""},
    {"EnchantCanEnchant", Kind::Hook, "ExtendedEnchantLevel", "", ""},
    {"LegacyParticleInsert", Kind::Hook, "", "NoRender:particle", ""},
    {"LevelBuildDispatch", Kind::Hook, "", "DebugScreen", ""},
    {"LiquidLayerLookup", Kind::Hook, "LiquidView:lava", "", ""},
    {"LiquidTessellate", Kind::Hook, "LiquidView:lava", "", ""},
    {"LocatorBarIcon", Kind::Hook, "LocatorBar", "", ""},
    {"MiniMapAddService", Kind::Hook, "MiniMap", "", ""},
    {"MiniMapPlayerService", Kind::Hook, "MiniMap", "", ""},
    {"MiniMapRegionHost", Kind::Hook, "MiniMap", "", ""},
    {"MiniMapRegionManager", Kind::Hook, "MiniMap", "", ""},
    {"MiniMapProviderGet", Kind::Hook, "MiniMap", "", ""},
    {"MiniMapPlayerDtor", Kind::Hook, "MiniMap", "", ""},
    {"MiniMapChunkReady", Kind::Hook, "", "MiniMap", ""},
    {"LocatorBarRendererRender", Kind::Hook, "LocatorBar", "", ""},
    {"MobSwing", Kind::Hook, "", "FastBlockPlacement,Scaffold", ""},
    {"MobEffectsRendererRender", Kind::Hook, "EffectTimer", "", ""},
    {"MobEffectsLayout", Kind::Hook, "", "EffectTimer", ""},
    {"MoveInputHandler", Kind::Hook, "Schematica:page", "FreeCamera,HandRestock,ItemScroller", ""},
    {"MoveIntentFromInput", Kind::Hook, "FreeCamera", "", ""},
    {"NameTagBuild", Kind::Hook, "NameTags:showPlatform", "", ""},
    {"NotifyInventoryOpen", Kind::Hook, "FastInventory,HandRestock,OffhandSwap", "", ""},
    {"OptionsRouteBuild", Kind::Hook, "ClickGUI", "", ""},
    {"OreKeyRowsBuild", Kind::Hook, "", "Menu:keys", ""},
    {"OreUiDispatch", Kind::Hook, "ClickGUI", "StreamerMode", ""},
    {"OreUiRunScript", Kind::Hook, "ClickGUI", "", ""},
    {"OreUiViewAdvance", Kind::Hook, "", "Menu:keys,StreamerMode", ""},
    {"PacketSend", Kind::Hook, "FreeCamera,HandRestock,OffhandSwap,FlexiblePlacement,Schematica,Bot,FastInventory", "", ""},
    {"PoseDecision", Kind::Hook, "", "CreativeNoClip:pose", ""},
    {"InsideBlockCollect", Kind::Hook, "", "CreativeNoClip:honey", ""},
    {"PlayerView", Kind::Hook, kPlayerViewNeeds, "NoRender:particle,ItemScroller,AirPlace:distance", ""},
    {"NetworkSend", Kind::Hook, "", "DebugScreen", ""},
    {"PacketCheckSize", Kind::Hook, "", "DebugScreen", ""},
    {"RenderCurrentFrame", Kind::Hook, "ForceUnicodeFont", "DebugScreen,CustomGuiScale", ""},
    {"ServerLevelTick", Kind::Hook, "FastBlockPlacement,FlySpeed,Scaffold", "DebugScreen", ""},
    {"StartGameHandle", Kind::Hook, "", "DebugScreen", ""},
    {"LevelChunkTick", Kind::Hook, "", "DebugScreen", ""},
    {"FmodSystemUpdate", Kind::Hook, "", "DebugScreen", ""},
    {"LegacyParticleRender", Kind::Hook, "", "DebugScreen", ""},
    {"SceneStackPush", Kind::Hook, "", "ItemScroller", ""},
    {"ScreenViewDispatch", Kind::Hook, "", "ItemScroller,JEI", ""},
    {"SendCommandRequest", Kind::Hook, "ChatCommands", "", ""},
    {"ExecuteCommandCore", Kind::Hook, "", "ChatCommands:other players", ""},
    {"SerializeAvailableCommands", Kind::Hook, "", "ChatCommands:other players", ""},
    {"SendComplexTransaction", Kind::Hook, "AutoTool:attack", "", ""},
    {"SetGameMode", Kind::Hook, "ArmorHUD,EffectTimer,InventoryEffects,OffhandSlot,Schematica", "Scaffold", ""},
    {"SetSelectedSlot", Kind::Hook, "AutoTool,HandRestock,OffhandSwap", "Zoom", ""},
    {"SettingsFindComponent", Kind::Hook, "", "Menu:settings", ""},
    {"SettingsGroupRegister", Kind::Hook, "", "Menu:settings", ""},
    {"SettingsGroupResolve", Kind::Hook, "", "Menu:settings", ""},
    {"SettingsProviderCall", Kind::Hook, "", "Menu:settings", ""},
    {"SubChunkSetBlock", Kind::Hook, "Schematica", "", ""},
    {"TradeCurrentTier", Kind::Hook, "TradeUnlock", "", ""},
    {"TradeSecondaryInvoke", Kind::Hook, "", "ItemScroller", ""},
    {"TradeSelParse", Kind::Hook, "", "ItemScroller", ""},
    {"TradeSelectorTotal", Kind::Hook, "", "ItemScroller", ""},
    {"TradeTierName", Kind::Hook, "", "ItemScroller", ""},
    {"TradeTierTotal", Kind::Hook, "", "ItemScroller", ""},
    {"TradeTierUnlocked", Kind::Hook, "", "ItemScroller", ""},
    {"TradeTierVisible", Kind::Hook, "", "ItemScroller", ""},
    {"UiDefLookup", Kind::Hook, "ArmorHUD,EffectTimer,InventoryEffects,InventoryHUD,OffhandSlot,Schematica:page,ShulkerPreview:icons,ShulkerPreview:tooltip", "ItemScroller", ""},
    {"UiEventDispatch", Kind::Hook, "Schematica:page", "", ""},
    {"PointerLocation", Kind::Hook, "HUDEditor", "ItemScroller", ""},
    {"UiSliderPublish", Kind::Hook, "", "Schematica:page", ""},
    {"VideoSettingsBuild", Kind::Hook, "CustomGuiScale", "", ""},
    {"ViewVector", Kind::Hook, "", "FreeCamera,Scaffold", ""},
    {"buildBlock", Kind::Hook, "FastBlockPlacement,Scaffold,FlexiblePlacement,Schematica,IgnoreBlock,WorldEdit,DebugStick", "", ""},
    {"useItem", Kind::Hook, "", "", "FastUseItem"},
    {"useItemTransaction", Kind::Hook, "", "", "FastUseItem"},
    {"PeekMessageW", Kind::Hook, "", "Menu:settings", ""},
    {"PlaySound", Kind::Hook, "", "Menu:sound", ""},
    {"Present", Kind::Hook, "", "DebugScreen", ""},
    {"NameTagStage", Kind::Hook, "Schematica:boxes,Schematica:ghost,LightOverlay,RedstoneSignal,LiquidView:boxes,BlockHighlight,WorldEdit", "FlexiblePlacement,BlockOverlay", ""},
    {"NtCreateFile", Kind::Hook, "", "Menu:keys,Menu:titleVersion", ""},
    {"NtOpenFile", Kind::Hook, "", "Menu:keys,Menu:titleVersion", ""},
    {"NetworkReceivePacket", Kind::Hook, "Bot", "", ""},
    {"NetworkSendInternal", Kind::Hook, "", "Bot", ""},
    {"NetherNetIdentity", Kind::Hook, "", "Bot", ""},
    {"TerrainJobEnqueue", Kind::Hook, "", "Bot", ""},
    {"TerrainJobConsume", Kind::Hook, "", "Bot", ""},
    {"TerrainJobFinish", Kind::Hook, "", "Bot", ""},
    {"ActorGetInteraction", Kind::Hook, "PlayerInventory", "", ""},
    {"ContainerAtPosition", Kind::Hook, "PlayerInventory,ContainerRestock:shulkerOnly", "Bot", ""},
    {"LevelContainerInRange", Kind::Hook, "PlayerInventory", "Bot", ""},
    {"LevelContainerWeakRef", Kind::Hook, "PlayerInventory", "Bot", ""},
    {"ContainerNameAt", Kind::Hook, "PlayerInventory", "Bot", ""},
    {"ContainerCustomNameAt", Kind::Hook, "PlayerInventory", "Bot", ""},
    {"ContainerOpenActorLock", Kind::Hook, "", "Bot", ""},
    {"GameUpdate", Kind::Hook, "", "Bot", ""},
    {"ClientDataBuild", Kind::Hook, "", "Bot", ""},
    {"FriendWorldFind", Kind::Hook, "", "Bot", ""},
    {"FreeCamera.CameraPosition", Kind::Patch, "FreeCamera", "", ""},
    {"FreeCamera.BodyRotation", Kind::Patch, "", "FreeCamera", ""},
    {"FreeCamera.HeadRotation", Kind::Patch, "", "FreeCamera", ""},
    {"FreeCamera.ThirdPerson", Kind::Patch, "", "FreeCamera", ""},
    {"FreeCamera.VehicleLook", Kind::Patch, "", "FreeCamera", ""},
    {"Zoom.Fov", Kind::Patch, "Zoom", "", ""},
    {"NoRender.block", Kind::Patch, "NoRender:block", "", ""},
    {"NoRender.blockEntity", Kind::Patch, "NoRender:blockEntity", "", ""},
    {"NoRender.entity", Kind::Patch, "NoRender:entity", "", ""},
    {"NoRender.item", Kind::Patch, "NoRender:item", "", ""},
    {"NoRender.fog", Kind::Patch, "NoRender:fog", "", ""},
    {"NoRender.sky", Kind::Patch, "NoRender:sky", "", ""},
    {"NoRender.particle", Kind::Patch, "NoRender:particle", "", ""},
    {"NoRender.weather", Kind::Patch, "NoRender:weather", "", ""},
    {"NoRender.nameTag", Kind::Patch, "NoRender:nameTag", "", ""},
    {"NoRender.shadow", Kind::Patch, "NoRender:shadow", "", ""},
    {"NoRender.cursor", Kind::Patch, "NoRender:cursor", "", ""},
    {"NoBlockAnimation.Render", Kind::Patch, "NoBlockAnimation", "", ""},
    {"BlockEntityOptimizer.Assign", Kind::Patch, "BlockEntityOptimizer", "", ""},
    {"BlockEntityOptimizer.Insert", Kind::Patch, "BlockEntityOptimizer", "", ""},
    {"BlockEntityOptimizer.Dispatch", Kind::Patch, "BlockEntityOptimizer", "", ""},
    {"NoScreenDelay.CanPop", Kind::Patch, "NoScreenDelay", "", ""},
    {"NoIdleScreen.Loop", Kind::Patch, "NoIdleScreen", "", ""},
    {"MobileReach.Mouse", Kind::Patch, "MobileReach", "", ""},
    {"MobileReach.Gamepad", Kind::Patch, "MobileReach", "", ""},
    {"BlockOverlay.overlayColor", Kind::Patch, "", "BlockOverlay", ""},
    {"BlockOverlay.overlayItemColor", Kind::Patch, "", "BlockOverlay", ""},
    {"BlockOverlay.outlineColor", Kind::Patch, "", "BlockOverlay", ""},
    {"BlockOverlay.drawOutline", Kind::Patch, "", "BlockOverlay", ""},
    {"BlockOverlay.drawOverlay", Kind::Patch, "", "BlockOverlay", ""},
    {"BlockOverlay.overlayAllFaces", Kind::Patch, "", "BlockOverlay", ""},
    {"BlockOverlay.thickMode", Kind::Patch, "", "BlockOverlay:width", ""},
    {"BlockOverlay.thickBranch", Kind::Patch, "", "BlockOverlay:width", ""},
    {"SpectatorView.render", Kind::Patch, "", "CreativeNoClip:render,FreeCamera", ""},
    {"CreativeNoClip.shulkerPush", Kind::Patch, "", "CreativeNoClip:shulker", ""},
    {"CreativeNoClip.shulkerPushSend", Kind::Patch, "", "CreativeNoClip:shulker", ""},
    {"CreativeNoClip.pistonPush", Kind::Patch, "", "CreativeNoClip:piston", ""},
    {"OverworldSky.dimension", Kind::Patch, "OverworldSky", "", ""},
    {"OverworldSky.timeOfDay", Kind::Patch, "OverworldSky", "", ""},
    {"OverworldSky.skyColor", Kind::Patch, "OverworldSky", "", ""},
    {"OverworldSky.dome", Kind::Patch, "OverworldSky", "", ""},
    {"OverworldSky.fade", Kind::Patch, "OverworldSky", "", ""},
    {"ShowInvisible.barrier", Kind::Patch, "ShowInvisible:barrier", "", ""},
    {"ShowInvisible.light", Kind::Patch, "ShowInvisible:light", "", ""},
    {"ShowInvisible.structureVoid", Kind::Patch, "ShowInvisible:structureVoid", "", ""},
    {"ShowInvisible.spectator", Kind::Patch, "ShowInvisible:spectator", "", ""},
    {"NameTags.mobs", Kind::Patch, "NameTags:alwaysShow", "", ""},
    {"NameTags.sneaking", Kind::Patch, "NameTags:alwaysShow", "", ""},
    {"NameTags.self", Kind::Patch, "NameTags:alwaysShow", "", ""},
    {"ExtendedFov.RenderClamp", Kind::Patch, "ExtendedFov", "", ""},
    {"ExtendedStructureSize.Screen", Kind::Patch, "ExtendedStructureSize", "", ""},
    {"ExtendedStructureSize.Server", Kind::Patch, "ExtendedStructureSize", "", ""},
    {"ShowSeed.Visible", Kind::Patch, "ShowSeed", "", ""},
};

bool listHas(std::string_view list, std::string_view feature)
{
    std::size_t at = 0;
    while (at <= list.size()) {
        const std::size_t comma = list.find(',', at);
        const std::string_view one = list.substr(at, comma == std::string_view::npos ? list.npos : comma - at);
        if (one == feature) {
            return true;
        }
        if (comma == std::string_view::npos) {
            break;
        }
        at = comma + 1;
    }
    return false;
}

void appendSection(std::string& out, const char* title, Kind kind,
                   const std::map<std::string, bool>& values)
{
    out += "  \"";
    out += title;
    out += "\": {\n";
    std::vector<const Entry*> rows;
    for (const Entry& e : kTable) {
        if (e.kind == kind) {
            rows.push_back(&e);
        }
    }
    std::sort(rows.begin(), rows.end(), [](const Entry* a, const Entry* b) {
        return std::string_view(a->name) < std::string_view(b->name);
    });
    const std::size_t total = rows.size();
    std::size_t written = 0;
    for (const Entry* e : rows) {
        const auto it = values.find(e->name);
        const bool on = (it == values.end()) ? true : it->second;
        out += "    \"";
        out += e->name;
        out += "\": ";
        out += on ? "true" : "false";
        if (++written < total) {
            out += ",";
        }
        std::string note;
        if (*e->required != 0) {
            note += "required by: ";
            note += e->required;
        }
        if (*e->anyOf != 0) {
            if (!note.empty()) {
                note += " / ";
            }
            note += "one of these is enough: ";
            note += e->anyOf;
        }
        if (*e->optional != 0) {
            if (!note.empty()) {
                note += " / ";
            }
            note += "partly lost without it: ";
            note += e->optional;
        }
        if (note.empty()) {
            note = "no feature depends on it (diagnostics / pass-through)";
        }
        out += "   // ";
        out += note;
        out += "\n";
    }

    out += "  }";
}

}

const std::vector<Entry>& table()
{
    return kTable;
}

bool blockedBy(std::string_view feature, const std::vector<std::string>& off)
{
    if (feature.empty()) {
        return false;
    }
    const auto isOff = [&off](const char* name) {
        return std::find(off.begin(), off.end(), name) != off.end();
    };
    bool anyOfSeen = false;
    bool anyOfAlive = false;
    for (const Entry& e : kTable) {
        if (listHas(e.required, feature) && isOff(e.name)) {
            return true;
        }
        if (listHas(e.anyOf, feature)) {
            anyOfSeen = true;
            anyOfAlive = anyOfAlive || !isOff(e.name);
        }
    }
    return anyOfSeen && !anyOfAlive;
}

std::string render(const std::vector<std::pair<std::string, bool>>& values)
{
    const std::map<std::string, bool> map(values.begin(), values.end());
    std::string out;
    out += "// Tsukuyomi: turns each write into the game's protected memory on or off.\n";
    out += "//   hooks   = hooks that rewrite the head of a function / patches = patches that rewrite instructions.\n";
    out += "//   Anything set to false is never written into the game's memory. Features that cannot work without\n";
    out += "//   it (\"required by\" in the comments) disappear from the settings screen and cannot be turned on.\n";
    out += "//   Features marked \"partly lost without it\" still show up, but that part does not work.\n";
    out += "//   Changes take effect after restarting the game and injecting again (read once, on injection).\n";
    out += "//   Names missing here are treated as on (true). Names added by a game update are written as true.\n";
    out += "//   Everything defaults to true.\n";
    out += "{\n";
    appendSection(out, "hooks", Kind::Hook, map);
    out += ",\n";
    appendSection(out, "patches", Kind::Patch, map);
    out += "\n}\n";
    return out;
}

bool parse(std::string_view text, std::vector<std::pair<std::string, bool>>& hooks,
           std::vector<std::pair<std::string, bool>>& patches, std::vector<std::string>* invalid,
           std::size_t* misplaced)
{
    hooks.clear();
    patches.clear();
    if (invalid != nullptr) {
        invalid->clear();
    }
    if (misplaced != nullptr) {
        *misplaced = 0;
    }
    const tsukuyomi::Json root = tsukuyomi::Json::parse(text.begin(), text.end(), nullptr,  false,
                                                       true);
    if (root.is_discarded() || !root.is_object()) {
        return false;
    }
    for (const char* key : {"hooks", "patches"}) {
        if (const auto it = root.find(key); it != root.end() && !it->is_object()) {
            return false;
        }
    }
    const auto read = [&root, invalid, misplaced](const char* key, Kind kind,
                                                 std::vector<std::pair<std::string, bool>>& out) {
        const auto it = root.find(key);
        if (it == root.end()) {
            return;
        }
        for (const auto& [name, value] : it->items()) {
            const auto entry = std::find_if(kTable.begin(), kTable.end(), [&](const Entry& e) {
                return name == e.name;
            });
            if (entry != kTable.end() && entry->kind != kind) {
                if (misplaced != nullptr) ++*misplaced;
                continue;
            }
            if (value.is_boolean()) {
                out.emplace_back(name, value.get<bool>());
            } else {
                out.emplace_back(name, true);
                if (invalid != nullptr) invalid->push_back(std::string(key) + "." + name);
            }
        }
    };
    read("hooks", Kind::Hook, hooks);
    read("patches", Kind::Patch, patches);
    return true;
}

}
