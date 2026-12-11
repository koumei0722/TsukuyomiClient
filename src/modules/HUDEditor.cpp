#include <format>
#include <atomic>
#include "core/Notice.h"
#include "game/GameData.h"
#include "modules/HUDEditor.h"

#include <Windows.h>

#include <array>
#include <cmath>

#include "core/Logger.h"
#include "game/ContainerUi.h"
#include "game/GameModeWheel.h"
#include "game/UiProbe.h"
#include "hooks/Detours.h"
#include "input/Foreground.h"
#include "input/GameButtons.h"
#include "input/GamePointer.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "modules/ArmorHUD.h"
#include "modules/LookInfo.h"
#include "modules/ClickGui.h"
#include "modules/InventoryHUD.h"
#include "modules/MiniMap.h"

namespace tsukuyomi {
namespace {

namespace cui = containerui;
using GuiScaleFn = float(__fastcall*)(void*);

constexpr std::uint64_t kRequestMillis = 5000;
constexpr std::uint64_t kCountMillis = 500;
constexpr std::uint64_t kNoWorldMillis = 1000;

bool callGuiScale(void* fn, void* guiData, float& out)
{
    __try {
        out = reinterpret_cast<GuiScaleFn>(fn)(guiData);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::array<HudPlaceable*, 4> placeables()
{
    return {&MiniMap::instance(), &InventoryHUD::instance(), &ArmorHUD::instance(), &LookInfo::instance()};
}

}

HUDEditor& HUDEditor::instance()
{
    static HUDEditor module;
    return module;
}

bool HUDEditor::available() const
{
    return m_ready;
}

void HUDEditor::onScansReady()
{
    const Scanner& scanner = Scanner::instance();
    m_guiScaleFn = scanner.address(Target::GuiDataGuiScale);
    const std::byte* const site = scanner.address(Target::GuiDataFieldSite);
    if (site != nullptr && !memory::copyGuarded(site + 3, &m_guiDataField, sizeof(m_guiDataField))) m_guiDataField = 0;
    if (m_guiDataField <= 0 || m_guiDataField > 0x10000) m_guiDataField = 0;
    if (m_guiScaleFn == nullptr || m_guiDataField == 0 || !cui::bindingsAvailable() || !cui::floatBindingsAvailable()
        || cui::persistentBool(hudplace::kEditingBoolSlot) == nullptr) {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("HUDEditor.failure70", L"HUDEditor: NOT usable (the GUI scale or the value storage is missing)", "HUDEditor: NOT usable (the GUI scale or the value storage is missing)");
            }
        } while (false);
        return;
    }
    m_pointerButton = GameButtons::instance().watchButton(gamebuttonlogic::button::pointerPressed);
    setEditing(false);
    if (volatile float* const alpha = cui::persistentFloat(hudplace::kEditingFloatSlot)) *alpha = hudplace::kEditingAlpha;
    cui::addHudObserver(&HUDEditor::onHudCreated);
    uiprobe::registerDefExtension("hud", "hud_content", "", hudplace::hintJson("tk.hudEditor.hint"));
    m_ready = true;
    setEnabled(true);
}

void HUDEditor::onHudCreated(void* ctrl)
{
    const bool ok = cui::bindPersistentBool(ctrl, hudplace::kBindEditing, hudplace::kEditingBoolSlot)
                    && cui::bindPersistentFloat(ctrl, hudplace::kBindEditingAlpha, hudplace::kEditingFloatSlot);
    static std::atomic<int> told{0};
    if (!ok && told.fetch_add(1) < 4) do {
        static std::atomic_bool nbTold{false};
        if (!nbTold.exchange(true)) {
            notice::failOnce("HUDEditor.failure87", L"HUDEditor: the editing marks could not be bound to the HUD", "HUDEditor: the editing marks could not be bound to the HUD");
        }
    } while (false);
}

void HUDEditor::setEditing(bool editing)
{
    if (volatile std::uint8_t* const flag = cui::persistentBool(hudplace::kEditingBoolSlot)) *flag = editing ? 1 : 0;
}

MenuItem HUDEditor::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(menu::keybind(
        L"Open key", [this] { return m_openKey.combo(); },
        [this](std::vector<int> combo) { m_openKey.set(std::move(combo)); }, {}));
    MenuItem open = menu::action(L"Edit HUD", [this] { requestOpen(); });
    open.value = [] { return std::wstring(L"Open"); };
    children.push_back(std::move(open));
    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    return item;
}

void HUDEditor::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    if (const auto it = section.find("openKeys"); it != section.end() && it->is_array()) {
        std::vector<int> combo;
        for (const auto& value : *it) {
            if (value.is_number_integer()) combo.push_back(value.get<int>());
        }
        m_openKey.set(std::move(combo));
    }
}

void HUDEditor::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["openKeys"] = m_openKey.combo();
}

void HUDEditor::requestOpen()
{
    const std::uint64_t now = GetTickCount64();
    if (!available() || m_open.load() || GameData::instance().viewLost(GameData::kViewLiveFrames, kNoWorldMillis)) return;
    m_closesItself.store(ClickGui::instance().isOpen());
    m_requestedAt.store(now);
    ClickGui::instance().requestClose();
}

float HUDEditor::readGuiScale() const
{
    void* const ci = hooks::gameClientInstance();
    void* gui = nullptr;
    float scale = 0;
    if (ci == nullptr || !memory::copyGuarded(static_cast<const std::byte*>(ci) + m_guiDataField, &gui, sizeof(gui))
        || !memory::plausiblePointer(gui) || !callGuiScale(m_guiScaleFn, gui, scale)) {
        return 0;
    }
    return std::isfinite(scale) && scale >= 0.25f && scale <= 64.0f ? scale : 0;
}

void HUDEditor::onPlayerViewUpdate()
{
    if (!m_ready) return;
    const auto requestedAt = m_requestedAt.load();
    const std::uint64_t now = GetTickCount64();
    if (m_open.load()) m_scale.store(readGuiScale());
    if (requestedAt != 0) {
        openWhenReady(requestedAt, now);
    } else if (now - m_countedAt >= kCountMillis && input::isInGameplay()) {
        m_countedAt = now;
        m_worldScreens = hooks::sceneStackCount();
        m_poppedAt = 0;
    }
}

void HUDEditor::openWhenReady(std::uint64_t requestedAt, std::uint64_t now)
{
    if (now - requestedAt > kRequestMillis) {
        if (!m_requestedAt.compare_exchange_strong(requestedAt, 0)) return;
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("HUDEditor.failure171", L"HUDEditor: the open screens did not close; not opening", "HUDEditor: the open screens did not close; not opening");
            }
        } while (false);
        return;
    }
    const int screens = hooks::sceneStackCount();
    if (screens <= 0 || m_worldScreens <= 0 || m_open.load() || ClickGui::instance().isOpen()) return;
    if (screens > m_worldScreens) {
        if (!m_closesItself.load() && m_poppedAt != screens) {
            m_poppedAt = screens;
            hooks::popTopScreen();
        }
        return;
    }
    if (!m_requestedAt.compare_exchange_strong(requestedAt, 0)) return;
    m_scale.store(readGuiScale());
    m_closed.store(false);
    if (gamemodewheel::open(gamemodewheel::Purpose::HudEdit)) {
        m_open.store(true);
        setEditing(true);
    } else {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("HUDEditor.failure191", L"HUDEditor: could not open its screen", "HUDEditor: could not open its screen");
            }
        } while (false);
    }
}

void HUDEditor::onWheelClosed()
{
    setEditing(false);
    m_open.store(false);
    m_closed.store(true);
}

void HUDEditor::pump()
{
    if (!m_ready) return;
    if (m_openKey.triggered() && input::isInGameplay()) requestOpen();
    if (m_closed.exchange(false)) {
        m_grabbed = nullptr;
        m_wasDown = false;
        uiprobe::markSettingsDirty();
        return;
    }
    if (m_open.load()) drag();
}

void HUDEditor::drag()
{
    GameButtons& buttons = GameButtons::instance();
    const bool down = buttons.buttonHeld(m_pointerButton);
    const bool pressed = down && !m_wasDown;
    m_wasDown = down;
    const float scale = m_scale.load();
    const HWND window = GetForegroundWindow();
    RECT client{};
    POINT cursor{};
    if (scale <= 0 || !input::isGameForeground() || !GetClientRect(window, &client) || !gamepointer::position(cursor)) {
        return;
    }
    const hudplace::Size screen{static_cast<float>(client.right) / scale, static_cast<float>(client.bottom) / scale};
    const float x = static_cast<float>(cursor.x) / scale;
    const float y = static_cast<float>(cursor.y) / scale;
    if (pressed) {
        m_grabbed = nullptr;
        for (HudPlaceable* const one : placeables()) {
            if (!one->hudShown()) continue;
            const hudplace::Rect rect = hudplace::rectOf(one->hudPlacement(), one->hudSize(), screen);
            if (rect.contains(x, y)) {
                m_grabbed = one;
                m_grabX = x - rect.x;
                m_grabY = y - rect.y;
                break;
            }
        }
    }
    if (m_grabbed == nullptr) return;
    const hudplace::Size box = m_grabbed->hudSize();
    const float left = hudplace::settleAxis(x - m_grabX, box.width, screen.width);
    const float top = hudplace::settleAxis(y - m_grabY, box.height, screen.height);
    const int anchor = down ? m_grabbed->hudPlacement().anchor : hudplace::nearestAnchor(left, top, box, screen);
    m_grabbed->setHudPlacement(hudplace::placementAt(anchor, left, top, box, screen));
    if (!down) {
        m_grabbed = nullptr;
        uiprobe::markSettingsDirty();
    }
}

void HUDEditor::shutdown()
{
    m_requestedAt.store(0);
    setEditing(false);
}

}
