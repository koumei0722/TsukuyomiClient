#include "modules/MobileReach.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <cstdint>

namespace tsukuyomi {

namespace {

constexpr std::size_t kMouseJump = 0x0B;
constexpr std::size_t kTouchJump = 0x15;
constexpr std::size_t kGamepadJump = 0x1F;

constexpr unsigned char kJeShort = 0x74;
constexpr unsigned char kJneShort = 0x75;
constexpr unsigned char kJmpShort = 0xEB;

const std::byte* shortTarget(const std::byte* instruction)
{
    return instruction + 2 + static_cast<std::int8_t>(instruction[1]);
}

bool shortDisp(const std::byte* instruction, const std::byte* target, std::byte& disp)
{
    const std::ptrdiff_t delta = target - (instruction + 2);
    if (delta < -128 || delta > 127) {
        return false;
    }
    disp = static_cast<std::byte>(static_cast<std::int8_t>(delta));
    return true;
}

void failVerify()
{
    notice::failOnce("MobileReach.verify",
                     L"MobileReach: the pick range branches did not match; MobileReach is off",
                     "MobileReach is off: the pick range branches were not found");
}

}

MobileReach& MobileReach::instance()
{
    static MobileReach module;
    return module;
}

void MobileReach::onScansReady()
{
    std::byte* const function = Scanner::instance().address(Target::GameModePickRange);
    if (function == nullptr) {
        notice::failOnce("MobileReach.signature", L"MobileReach: unavailable because its required signature was not found.",
                         "MobileReach: unavailable because its required signature was not found.");
        return;
    }
    if (!memory::isReadable(function, kGamepadJump + 2)) {
        failVerify();
        return;
    }
    std::byte* const mouse = function + kMouseJump;
    const std::byte* const touch = function + kTouchJump;
    std::byte* const gamepad = function + kGamepadJump;
    if (static_cast<unsigned char>(mouse[0]) != kJeShort || static_cast<unsigned char>(touch[0]) != kJneShort
        || static_cast<unsigned char>(gamepad[0]) != kJmpShort) {
        failVerify();
        return;
    }
    const std::byte* const touchBranch = shortTarget(touch);
    std::byte mouseDisp{};
    std::byte gamepadDisp{};
    if (touchBranch <= gamepad + 2 || !shortDisp(mouse, touchBranch, mouseDisp)
        || !shortDisp(gamepad, touchBranch, gamepadDisp)) {
        failVerify();
        return;
    }
    m_mousePatch = makeAtomicPatch(mouse + 1, {mouseDisp}, "MobileReach.Mouse");
    m_gamepadPatch = makeAtomicPatch(gamepad + 1, {gamepadDisp}, "MobileReach.Gamepad");
    if (!m_mousePatch.valid() || !m_gamepadPatch.valid()) {
        m_mousePatch = Patch{};
        m_gamepadPatch = Patch{};
        return;
    }
    if (enabled()) {
        setPatches(true);
    }
    log().info(L"MobileReach: the pick range branches were found ({})", enabled() ? L"on" : L"off");
}

void MobileReach::onEnabledChanged(bool enabled)
{
    if (m_mousePatch.valid() && m_gamepadPatch.valid()) {
        setPatches(enabled);
    }
}

void MobileReach::setPatches(bool enabled)
{
    Patch* const patches[] = {&m_mousePatch, &m_gamepadPatch};
    Patch::setAll(patches, enabled);
}

void MobileReach::shutdown()
{
    setPatches(false);
}

}
