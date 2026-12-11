#include "game/SchematicWorld.h"
#include "core/Client.h"

#include "game/UiSound.h"

#include "config/Config.h"
#include "config/WriteSwitches.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "core/Paths.h"
#include "core/ShutdownGate.h"
#include "memory/Patch.h"
#include "core/Version.h"
#include "game/UiProbe.h"
#include "game/OreUiPatch.h"
#include "game/SettingsCommand.h"
#include "game/Rejoin.h"
#include "hooks/Detours.h"
#include "game/AllowDuplicateKeys.h"
#include "game/ContainerUi.h"
#include "game/ExtendedEnchantLevel.h"
#include "game/ExtendedFov.h"
#include "game/ShowSeed.h"
#include "game/PointerGrab.h"
#include "game/CustomGuiScale.h"
#include "game/ExtendedStructureSize.h"
#include "game/GameData.h"
#include "hooks/HookManager.h"
#include "input/Foreground.h"
#include "input/GameButtons.h"
#include "memory/Scanner.h"
#include "modules/AntiEffect.h"
#include "modules/AutoTool.h"
#include "modules/CreativeNoClip.h"
#include "modules/FastBlockBreak.h"
#include "modules/FastBlockPlacement.h"
#include "modules/FastInventory.h"
#include "modules/FastUseItem.h"
#include "game/FlySpeedCommand.h"
#include "game/NoClipCommand.h"
#include "game/ServerCommand.h"
#include "game/ServerPlayers.h"
#include "modules/FreeCamera.h"
#include "modules/Fullbright.h"
#include "modules/ForceUnicodeFont.h"
#include "modules/HandRestock.h"
#include "modules/ModuleManager.h"
#include "modules/FlexiblePlacement.h"
#include "modules/LightOverlay.h"
#include "modules/RedstoneSignal.h"
#include "modules/LiquidView.h"
#include "modules/BlockHighlight.h"
#include "modules/LocatorBar.h"
#include "modules/Waypoints.h"
#include "modules/NameTags.h"
#include "modules/AngleSnap.h"
#include "bot/BotModule.h"
#include "bot/SkinMenu.h"
#include "bot/PlayerInventoryModule.h"
#include "modules/ShowInvisible.h"
#include "modules/ContainerRestock.h"
#include "modules/IgnoreBlock.h"
#include "modules/NoBlockAnimation.h"
#include "modules/BlockOverlay.h"
#include "modules/NoIdleScreen.h"
#include "modules/BeehiveTooltip.h"
#include "modules/MuteChat.h"
#include "modules/NoScreenDelay.h"
#include "modules/MobileReach.h"
#include "modules/FullBlockHitbox.h"
#include "modules/JEI.h"
#include "modules/AirPlace.h"
#include "modules/StreamerMode.h"
#include "modules/OverworldSky.h"
#include "modules/NoRender.h"
#include "modules/OffhandSwap.h"
#include "modules/Scaffold.h"
#include "modules/Schematica.h"
#include "modules/WorldEdit.h"
#include "modules/DebugStick.h"
#include "modules/BlockEntityOptimizer.h"
#include "modules/Replay.h"
#include "modules/TerrainCache.h"
#include "game/EditorMinimap.h"
#include "modules/ClickGui.h"
#include "modules/HUDEditor.h"
#include "modules/MiniMap.h"
#include "modules/InventoryHUD.h"
#include "modules/ArmorHUD.h"
#include "modules/LookInfo.h"
#include "modules/JavaUI.h"
#include "modules/DeathLogger.h"
#include "modules/AppleSkin.h"
#include "modules/ShulkerPreview.h"
#include "modules/ToggleSneakSprint.h"
#include "modules/EffectTimer.h"
#include "modules/Zoom.h"
#include "modules/ItemScroller.h"
#include "modules/TradeUnlock.h"
#include "render/BoxRenderer.h"
#include "render/Overlay.h"
#include "render/WorldMesh.h"

#include <chrono>
#include <utility>

namespace tsukuyomi {

Client& Client::instance()
{
    static Client client;
    return client;
}

bool Client::run()
{
    startup();
    mainLoop();
    return shutdown();
}

void Client::registerModules()
{
    ModuleManager::instance().registerModule(&FreeCamera::instance());
    ModuleManager::instance().registerModule(&FastBlockPlacement::instance());
    ModuleManager::instance().registerModule(&FastBlockBreak::instance());
    ModuleManager::instance().registerModule(&AntiEffect::instance());
    ModuleManager::instance().registerModule(&AutoTool::instance());
    ModuleManager::instance().registerModule(&Scaffold::instance());
    ModuleManager::instance().registerModule(&CreativeNoClip::instance());
    ModuleManager::instance().registerModule(&FastUseItem::instance());
    ModuleManager::instance().registerModule(&HandRestock::instance());
    ModuleManager::instance().registerModule(&OffhandSwap::instance());
    ModuleManager::instance().registerModule(&Schematica::instance());

    ModuleManager::instance().registerModule(&FastInventory::instance());
    ModuleManager::instance().registerModule(&Fullbright::instance());
    ModuleManager::instance().registerModule(&NoRender::instance());
    ModuleManager::instance().registerModule(&Zoom::instance());
    ModuleManager::instance().registerModule(&ItemScroller::instance());
    ModuleManager::instance().registerModule(&ShulkerPreview::instance());
    ModuleManager::instance().registerModule(&InventoryHUD::instance());
    ModuleManager::instance().registerModule(&JavaUI::instance());
    ModuleManager::instance().registerModule(&DeathLogger::instance());
    ModuleManager::instance().registerModule(&AppleSkin::instance());
    ModuleManager::instance().registerModule(&ArmorHUD::instance());
    ModuleManager::instance().registerModule(&ToggleSneakSprint::instance());
    ModuleManager::instance().registerModule(&EffectTimer::instance());
    ModuleManager::instance().registerModule(&NoBlockAnimation::instance());
    ModuleManager::instance().registerModule(&FlexiblePlacement::instance());
    ModuleManager::instance().registerModule(&LightOverlay::instance());
    ModuleManager::instance().registerModule(&ShowInvisible::instance());
    ModuleManager::instance().registerModule(&IgnoreBlock::instance());
    ModuleManager::instance().registerModule(&LocatorBar::instance());
    ModuleManager::instance().registerModule(&NameTags::instance());
    ModuleManager::instance().registerModule(&Waypoints::instance());
    ModuleManager::instance().registerModule(&OverworldSky::instance());
    ModuleManager::instance().registerModule(&AngleSnap::instance());
    ModuleManager::instance().registerModule(&Bot::instance());
    ModuleManager::instance().registerModule(&PlayerInventory::instance());
    ModuleManager::instance().registerModule(&Replay::instance());
    ModuleManager::instance().registerModule(&TerrainCache::instance());
    ModuleManager::instance().registerModule(&MiniMap::instance());
    ModuleManager::instance().registerModule(&ClickGui::instance());
    ModuleManager::instance().registerModule(&NoScreenDelay::instance());
    ModuleManager::instance().registerModule(&NoIdleScreen::instance());
    ModuleManager::instance().registerModule(&HUDEditor::instance());
    ModuleManager::instance().registerModule(&StreamerMode::instance());
    ModuleManager::instance().registerModule(&BlockOverlay::instance());
    ModuleManager::instance().registerModule(&MobileReach::instance());
    ModuleManager::instance().registerModule(&AirPlace::instance());
    ModuleManager::instance().registerModule(&RedstoneSignal::instance());
    ModuleManager::instance().registerModule(&LiquidView::instance());
    ModuleManager::instance().registerModule(&FullBlockHitbox::instance());
    ModuleManager::instance().registerModule(&BeehiveTooltip::instance());
    ModuleManager::instance().registerModule(&JEI::instance());
    ModuleManager::instance().registerModule(&SkinMenu::instance());
    ModuleManager::instance().registerModule(&TradeUnlock::instance());
    ModuleManager::instance().registerModule(&WorldEdit::instance());
    ModuleManager::instance().registerModule(&DebugStick::instance());
    ModuleManager::instance().registerModule(&BlockEntityOptimizer::instance());
    ModuleManager::instance().registerModule(&BlockHighlight::instance());
    ModuleManager::instance().registerModule(&LookInfo::instance());
    ModuleManager::instance().registerModule(&ContainerRestock::instance());
    ModuleManager::instance().registerModule(&ForceUnicodeFont::instance());
    ModuleManager::instance().registerModule(&MuteChat::instance());
}

void Client::startup()
{
    m_startupComplete = false;
    log().info(L"Tsukuyomi {} loaded", TSUKUYOMI_VERSION_W);
    log().info(L"Config and log directory: {}", paths::dataDir().wstring());

    Config::instance().load();
    writes::finishStartup();
    oreui::flushPatchNotes();
    if (const wchar_t* const why = oreui::patchFailure()) {
        log().warn(L"The title screen version patch is unavailable: {}", why);
    }

    HookManager::instance().initialize();

    Scanner::instance().scanAll();

    GameData::instance().onScansReady();
    serverplayers::onScansReady();
    flyspeed::onScansReady();
    servercommand::onScansReady();

    registerModules();
    ModuleManager::instance().loadConfig();
    ModuleManager::instance().applyWriteBlocks();
    loadHotkeys();

    UiSound::instance().onScansReady();

    GameButtons::instance().install();

    allowduplicatekeys::install();
    extendedenchantlevel::install();

    editorminimap::prepare(Scanner::instance(), HookManager::instance());

    hooks::installAll();

    ModuleManager::instance().onScansReady();
    clickgui::writeLangFileAtStartup();
    containerui::armHudCatchUp();
    settingscommand::registerCommand();
    rejoin::registerCommand();
    flyspeed::registerCommand();
    noclip::registerCommand();
    settingscommand::loadPadKeys();

    extendedfov::start();
    pointergrab::pump();
    customguiscale::start();

    extendedstructuresize::start();
    showseed::start();

    saveScanCache();

    m_startupComplete = true;
    log().info(L"Settings are in Minecraft's settings screen under Tsukuyomi (END to unload)");
}

void Client::loadHotkeys()
{
    m_unloadKey.useLegacyOnly();
    m_unloadKey.set({VK_END});
}

namespace {

void pumpThreadMessages()
{
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

}

void Client::mainLoop()
{
    m_settingsCheckAt = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!unloadRequested()) {
        pumpThreadMessages();
        pointergrab::pump();

        if (!m_lateHooksDone) {
            m_lateHooksDone = hooks::installLate();
        }

        worldmesh::report();

        ModuleManager::instance().update();
        extendedfov::update();
        customguiscale::update();
        uiprobe::pumpSettingsToggle();
        ClickGui::instance().pumpEvents();
        HUDEditor::instance().pump();

        if (uiprobe::takeSettingsDirty()) {
            m_settingsSaveAt = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            m_settingsSavePending = true;
        }
        if (m_settingsSavePending && std::chrono::steady_clock::now() >= m_settingsSaveAt) {
            m_settingsSavePending = false;
            ModuleManager::instance().saveConfig();
            settingscommand::savePadKeys();
            if (m_startupComplete) Config::instance().pruneUnclaimed();
            if (Config::instance().save()) {
                log().info(L"Saved the changed settings (settings screen / toggle key)");
            }
        }
        if (!m_settingsSavePending && std::chrono::steady_clock::now() >= m_settingsCheckAt) {
            m_settingsCheckAt = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            saveScanCache();
            ModuleManager::instance().saveConfig();
            settingscommand::savePadKeys();
            if (m_startupComplete) Config::instance().pruneUnclaimed();
            if (Config::instance().saveIfChanged()) {
                log().info(L"Saved the settings that changed outside the settings screen");
            }
        }

        const bool unload = m_unloadKey.triggered();
        if (unload && input::isGameForeground()) {
            if (input::isInGameplay()) {
                requestUnload();
            } else {
                log().warn(L"END was ignored: close every screen (back to the world) before unloading");
                ModuleManager::instance().postNotice({"tsukuyomi.chat.client.closeScreen", "Close the screen before pressing END"}, true);
            }
        }

        Sleep(10);
    }
}

bool Client::shutdown()
{
    log().info(L"Shutting down");
    if (!hooks::closeOffstackScreen()) {
        markUnsafeToUnload();
    }

    extendedfov::shutdown();
    customguiscale::shutdown();
    extendedstructuresize::shutdown();
    showseed::shutdown();

    hooks::freezeHookGroups();

    ModuleManager::instance().shutdown();
    if (ShutdownGate::closureTimedOut()) {
        notice::failOnce("Client.shutdownGate", L"An active call did not leave its shutdown gate in time; the DLL stays loaded",
                         "Unload stopped while waiting for an active call");
        markUnsafeToUnload();
    }

    schematicworld::waitUntilIdle();

    render::shutdownOverlay();

    worldmesh::shutdown();

    uiprobe::restoreKeyRows();

    GameButtons::instance().shutdown();
    const bool detached = HookManager::instance().shutdown();
    uiprobe::removeCrashWatch();

    ModuleManager::instance().saveConfig();

    settingscommand::savePadKeys();
    if (m_startupComplete) Config::instance().pruneUnclaimed();
    Config::instance().save();
    if (Patch::hasAppliedCallPatches()) {
        log().warn(L"A call still points into Tsukuyomi; the DLL stays loaded");
        markUnsafeToUnload();
    }
    return detached && !m_unsafeToUnload.load(std::memory_order_acquire);
}

void Client::requestUnload()
{
    m_unloadRequested.store(true, std::memory_order_relaxed);
}

bool Client::unloadRequested() const
{
    return m_unloadRequested.load(std::memory_order_relaxed);
}

}
