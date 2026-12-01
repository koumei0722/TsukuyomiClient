#include <format>
#include "core/Notice.h"
#include "modules/InventoryHUD.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "game/ContainerUi.h"
#include "game/UiProbe.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace tsukuyomi {

namespace {

namespace cui = containerui;

enum BoolSlot { kSlotVisible = 0, kSlotVMid, kSlotVBottom, kSlotHMid, kSlotHRight };
enum FloatSlot { kSlotX = 0, kSlotY };

void writeBool(int slot, bool value)
{
    if (volatile std::uint8_t* const p = cui::persistentBool(slot)) {
        *p = value ? 1 : 0;
    }
}
void writeFloat(int slot, float value)
{
    if (volatile float* const p = cui::persistentFloat(slot)) {
        *p = value;
    }
}

std::atomic<int> g_bindLogs{0};
constexpr int kMaxBindLogs = 4;

}

InventoryHUD& InventoryHUD::instance()
{
    static InventoryHUD module;
    return module;
}

bool InventoryHUD::available() const
{
    return m_definitionRegistered && !m_bindingFailed.load();
}

void InventoryHUD::onScansReady()
{
    if (!cui::bindingsAvailable() || !cui::floatBindingsAvailable() || cui::persistentBool(0) == nullptr) {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("InventoryHUD.notice67", std::format(L"InventoryHUD: NOT usable (bindings {} / float bindings {} / value storage {})",
                   cui::bindingsAvailable() ? L"ready" : L"missing",
                   cui::floatBindingsAvailable() ? L"ready" : L"missing",
                   cui::persistentBool(0) != nullptr ? L"ready" : L"missing"), "InventoryHUD: unavailable because UI bindings or value storage are missing.");
            }
        } while (false);
        return;
    }
    publish();
    cui::addHudObserver(&InventoryHUD::onHudCreated);
    auto layout = tsukuyomi::Json::parse(invhud::layoutJson());
    layout.at(0).at("tk_invhud").at("controls").at(0).at("tk_invhud_on")["visible"] = false;
    uiprobe::registerDefExtension("hud", "hud_content", "", layout.dump());
    m_definitionRegistered = true;
    log().info(L"InventoryHUD: ready (the 27 cells appear in worlds entered after injection)");
}

void InventoryHUD::publish()
{
    const invhud::Placement place = invhud::placementOf(anchor());
    writeBool(kSlotVisible, enabled() && available() && !m_shuttingDown.load(std::memory_order_relaxed));
    writeBool(kSlotVMid, place.vMid);
    writeBool(kSlotVBottom, place.vBottom);
    writeBool(kSlotHMid, place.hMid);
    writeBool(kSlotHRight, place.hRight);
    writeFloat(kSlotX, static_cast<float>(offsetX()) / static_cast<float>(invhud::kWidth));
    writeFloat(kSlotY, static_cast<float>(offsetY()) / static_cast<float>(invhud::kHeight));
}

hudplace::Size InventoryHUD::hudSize() const
{
    return {static_cast<float>(invhud::kWidth), static_cast<float>(invhud::kHeight)};
}

hudplace::Placement InventoryHUD::hudPlacement() const
{
    return {anchor(), offsetX(), offsetY()};
}

void InventoryHUD::setHudPlacement(const hudplace::Placement& placement)
{
    m_anchor.store(invhud::clampAnchor(placement.anchor), std::memory_order_relaxed);
    m_offsetX.store(invhud::clampOffset(placement.offsetX), std::memory_order_relaxed);
    m_offsetY.store(invhud::clampOffset(placement.offsetY), std::memory_order_relaxed);
    publish();
}

void InventoryHUD::onUpdate()
{
    publish();
}

void InventoryHUD::onEnabledChanged(bool)
{
    publish();
}

void InventoryHUD::shutdown()
{
    m_shuttingDown.store(true, std::memory_order_relaxed);
    publish();
}

void InventoryHUD::onHudCreated(void* ctrl)
{
    InventoryHUD& self = instance();
    if (!self.m_definitionRegistered) {
        return;
    }
    self.publish();
    int ok = 0;
    if (!cui::bindPersistentBool(ctrl, invhud::kBindVisible, kSlotVisible)) {
        self.m_bindingFailed.store(true);
        self.publish();
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("InventoryHUD.visible", L"InventoryHUD: stopped because the visibility binding could not be registered; the panel cannot be safely hidden.", "InventoryHUD: stopped because the visibility binding could not be registered; the panel cannot be safely hidden.");
            }
        } while (false);
        return;
    }
    ++ok;
    ok += cui::bindPersistentBool(ctrl, invhud::kBindVMid, kSlotVMid) ? 1 : 0;
    ok += cui::bindPersistentBool(ctrl, invhud::kBindVBottom, kSlotVBottom) ? 1 : 0;
    ok += cui::bindPersistentBool(ctrl, invhud::kBindHMid, kSlotHMid) ? 1 : 0;
    ok += cui::bindPersistentBool(ctrl, invhud::kBindHRight, kSlotHRight) ? 1 : 0;
    ok += cui::bindPersistentFloat(ctrl, invhud::kBindX, kSlotX) ? 1 : 0;
    ok += cui::bindPersistentFloat(ctrl, invhud::kBindY, kSlotY) ? 1 : 0;
    constexpr int kWanted = 7;
    if (g_bindLogs.fetch_add(1, std::memory_order_relaxed) < kMaxBindLogs) {
        if (ok == kWanted) {
            log().info(L"InventoryHUD: bound {} values to the HUD controller", ok);
        } else {
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("InventoryHUD.failure150", std::format(L"InventoryHUD: bound only {} of {} values to the HUD controller", ok, kWanted), "InventoryHUD: some values could not be bound to the HUD controller");
                }
            } while (false);
        }
    }
}

MenuItem InventoryHUD::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());

    MenuItem edit = menu::action(L"Edit position", [] { HUDEditor::instance().requestOpen(); });
    edit.value = [] { return std::wstring(L"Open"); };
    children.push_back(std::move(edit));
    MenuItem reset = menu::action(L"Reset position", [this] {
        setHudPlacement({invhud::kDefaultAnchor, invhud::kDefaultOffsetX, invhud::kDefaultOffsetY});
    });
    reset.value = [] { return std::wstring(L"Reset"); };
    children.push_back(std::move(reset));

    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void InventoryHUD::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_anchor.store(invhud::clampAnchor(Config::getInt(section, "anchor", invhud::kDefaultAnchor)),
                   std::memory_order_relaxed);
    m_offsetX.store(invhud::clampOffset(Config::getInt(section, "offsetX", invhud::kDefaultOffsetX)),
                    std::memory_order_relaxed);
    m_offsetY.store(invhud::clampOffset(Config::getInt(section, "offsetY", invhud::kDefaultOffsetY)),
                    std::memory_order_relaxed);
}

void InventoryHUD::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["anchor"] = anchor();
    section["offsetX"] = offsetX();
    section["offsetY"] = offsetY();
}

}
