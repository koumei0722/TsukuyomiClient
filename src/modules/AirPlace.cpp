#include "game/ModText.h"
#include "modules/AirPlace.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/ClientChat.h"
#include "game/UiProbe.h"
#include "input/Foreground.h"
#include "input/GameButtons.h"
#include "memory/Memory.h"
#include "modules/AirPlaceLogic.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace tsukuyomi {

namespace {
constexpr std::size_t kHitStart = 0x00;
constexpr std::size_t kHitDir = 0x0C;
constexpr std::size_t kHitKind = 0x18;
constexpr std::size_t kHitFace = 0x1C;
constexpr std::size_t kHitPos = 0x20;
constexpr std::size_t kHitPoint = 0x2C;
constexpr std::size_t kHitRead = 0x38;
}

AirPlace& AirPlace::instance()
{
    static AirPlace module;
    return module;
}

void AirPlace::onScansReady()
{
    m_wheelLeftButton = GameButtons::instance().watchButton(gamebuttonlogic::button::inventoryLeft);
    m_wheelRightButton = GameButtons::instance().watchButton(gamebuttonlogic::button::inventoryRight);
}

void AirPlace::onUpdate()
{
    const bool on = enabled() && input::isInGameplay();
    m_active.store(on, std::memory_order_release);
    if (!on) m_selected.store(false, std::memory_order_release);
    const bool down = on && !m_key.empty() && m_key.isDown();
    const bool was = m_adjusting.exchange(down, std::memory_order_acq_rel);
    const auto& buttons = GameButtons::instance();
    const std::uint64_t left = buttons.buttonPressSeq(m_wheelLeftButton);
    const std::uint64_t right = buttons.buttonPressSeq(m_wheelRightButton);
    const int wheel = down && was ? gamebuttonlogic::wheelNotches(left, m_wheelLeftSeen, right, m_wheelRightSeen) : 0;
    m_wheelLeftSeen = left;
    m_wheelRightSeen = right;
    if (wheel == 0) return;
    const float cap = airplacelogic::reachCap(m_reach.load(std::memory_order_acquire), kMinDistance, kMaxDistance);
    const float before = std::min(distance(), cap);
    const float after = airplacelogic::stepDistance(before, wheel, kDistanceStep, kMinDistance, cap);
    if (after != distance()) {
        m_distance.store(after, std::memory_order_release);
        uiprobe::markSettingsDirty();
        log().info(L"AirPlace: distance {:.0f} -> {:.0f} (wheel)", before, after);
    }
    m_changedAt.store(GetTickCount64(), std::memory_order_release);
}

void AirPlace::onEnabledChanged(bool enabled)
{
    if (!enabled) {
        m_active.store(false, std::memory_order_release);
        m_adjusting.store(false, std::memory_order_release);
        m_selected.store(false, std::memory_order_release);
    }
}

void AirPlace::shutdown()
{
    m_active.store(false, std::memory_order_release);
    m_adjusting.store(false, std::memory_order_release);
    m_selected.store(false, std::memory_order_release);
}

bool AirPlace::applyToHit(void* hit)
{
    m_selected.store(false, std::memory_order_release);
    if (!active() || hit == nullptr) return false;
    unsigned char raw[kHitRead]{};
    if (!memory::copyGuarded(hit, raw, sizeof(raw))) return false;
    float start[3]{}, dir[3]{}, gamePoint[3]{};
    std::int32_t kind = 0, gamePos[3]{};
    std::memcpy(start, raw + kHitStart, sizeof(start));
    std::memcpy(dir, raw + kHitDir, sizeof(dir));
    std::memcpy(&kind, raw + kHitKind, sizeof(kind));
    std::memcpy(gamePos, raw + kHitPos, sizeof(gamePos));
    std::memcpy(gamePoint, raw + kHitPoint, sizeof(gamePoint));

    const float reach = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (std::isfinite(reach) && reach > 0.0F) m_reach.store(reach, std::memory_order_release);
    const airplacelogic::Aim aim = airplacelogic::aimAt(start, dir, effectiveDistance());
    if (!aim.ok || airplacelogic::keepGameHit(kind, gamePos, gamePoint, start, aim)) return false;

    unsigned char fields[kHitRead - kHitKind]{};
    const std::int32_t block = airplacelogic::kKindBlock;
    const std::int32_t face = aim.face;
    std::memcpy(fields + (kHitKind - kHitKind), &block, 4);
    std::memcpy(fields + (kHitFace - kHitKind), &face, 4);
    std::memcpy(fields + (kHitPos - kHitKind), aim.pos, 12);
    std::memcpy(fields + (kHitPoint - kHitKind), aim.point, 12);
    if (!memory::writeGuarded(static_cast<unsigned char*>(hit) + kHitKind, fields, sizeof(fields))) return false;
    m_selX.store(aim.pos[0], std::memory_order_relaxed);
    m_selY.store(aim.pos[1], std::memory_order_relaxed);
    m_selZ.store(aim.pos[2], std::memory_order_relaxed);
    m_selected.store(m_outlineGeneration.load(std::memory_order_acquire) == blockwrite::worldGeneration(),
                     std::memory_order_release);

    if (!m_loggedApply.exchange(true)) {
        log().info(L"AirPlace: selected air ({}, {}, {}) face {} (game kind {}, reach {:.3f}, distance {:.2f})",
                   aim.pos[0], aim.pos[1], aim.pos[2], aim.face, kind, reach, effectiveDistance());
    }
    return true;
}

float AirPlace::effectiveDistance() const
{
    return airplacelogic::usedDistance(distance(), m_reach.load(std::memory_order_acquire));
}

float AirPlace::shownDistance() const
{
    return std::min(distance(), airplacelogic::reachCap(m_reach.load(std::memory_order_acquire), kMinDistance, kMaxDistance));
}

const void* AirPlace::outlineBlockAt(const void* pos) const
{
    if (pos == nullptr || !m_selected.load(std::memory_order_acquire)) return nullptr;
    const void* const block = m_outlineBlock.load(std::memory_order_acquire);
    std::int32_t at[3]{};
    if (block == nullptr || !memory::copyGuarded(pos, at, sizeof(at))) return nullptr;
    if (at[0] != m_selX.load(std::memory_order_relaxed) || at[1] != m_selY.load(std::memory_order_relaxed)
        || at[2] != m_selZ.load(std::memory_order_relaxed)) {
        return nullptr;
    }
    return block;
}

void AirPlace::noteOutlineBroken()
{
    notice::failOnce("AirPlace.outline", L"AirPlace: the outline of the selected air could not be drawn",
                     "AirPlace: the outline of the selected air could not be drawn");
}

void AirPlace::onPlayerViewUpdate()
{
    if (active()) {
        const std::uint64_t generation = blockwrite::worldGeneration();
        if (generation != m_outlineGeneration.load(std::memory_order_relaxed)
            || m_outlineBlock.load(std::memory_order_relaxed) == nullptr) {
            blocks::Table table;
            const void* stone = nullptr;
            if (blocks::resolve({"minecraft:stone"}, table)) {
                const auto found = table.find("minecraft:stone");
                stone = found != table.end() ? found->second : nullptr;
            }
            m_outlineBlock.store(stone, std::memory_order_release);
            m_outlineGeneration.store(generation, std::memory_order_release);
            if (stone == nullptr) noteOutlineBroken();
        }
    }
    const unsigned long long changedAt = m_changedAt.load(std::memory_order_acquire);
    const bool want = adjusting() && changedAt != 0 && GetTickCount64() - changedAt < kShownMs;
    if (!want) {
        if (m_barShown) {
            clientchat::showActionBar(std::string());
            m_barShown = false;
            m_lastBar.clear();
        }
        return;
    }
    char distance[64];
    std::snprintf(distance, sizeof(distance), "%.0f", shownDistance());
    const auto text = modtext::format("tsukuyomi.actionbar.airPlace.distance", "AirPlace distance: %s", {distance});
    if (m_barShown && m_lastBar == text) return;
    if (clientchat::showActionBar(text)) {
        m_barShown = true;
        m_lastBar = text;
    }
}

MenuItem AirPlace::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    children.push_back(menu::keybind(
        L"Distance key", [this] { return m_key.combo(); },
        [this](std::vector<int> combo) {
            m_key.set(std::move(combo));
            log().info(L"AirPlace: distance key set to {}", m_key.name());
        },
        {}));
    bindPad(children.back(), m_key);
    children.push_back(menu::number(
        L"Distance", [this] { return distance(); },
        [this](float value) {
            m_distance.store(airplacelogic::stepDistance(value, 0, kDistanceStep, kMinDistance, kMaxDistance),
                             std::memory_order_release);
        },
        true, kMinDistance, kMaxDistance));

    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void AirPlace::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_key.set(readConfigKeys(section, "distanceKeys"));
    m_distance.store(airplacelogic::stepDistance(Config::getFloat(section, "distance", kDefaultDistance), 0,
                                                 kDistanceStep, kMinDistance, kMaxDistance),
                     std::memory_order_release);
}

void AirPlace::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["distanceKeys"] = m_key.combo();
    section["distance"] = distance();
}

}
