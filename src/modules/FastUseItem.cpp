#include "modules/HandRestock.h"
#include <format>
#include <atomic>
#include "core/Notice.h"
#include "modules/FastUseItem.h"
#include "input/GameButtons.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "hooks/Detours.h"
#include "input/Foreground.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "ui/Menu.h"

#include <Windows.h>

#include <cstdint>

namespace tsukuyomi {

void FastUseItem::onScansReady()
{
    m_useButton = GameButtons::instance().watchButton(gamebuttonlogic::button::buildOrInteract);
}

namespace {

int accessViolationFilter(unsigned long code)
{
    return (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR)
               ? EXCEPTION_EXECUTE_HANDLER
               : EXCEPTION_CONTINUE_SEARCH;
}

bool callTransactionGuarded(void* gameMode, void* itemStack, int extra)
{
    __try {
        hooks::callUseItemTransaction(gameMode, itemStack, extra);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

using SneakingCheckFn = bool(__fastcall*)(void*);

bool askSneakingGuarded(SneakingCheckFn check, void* gameMode, std::size_t playerOffset,
                        std::size_t contextOffset, bool& sneaking)
{
    __try {
        void* const player = *static_cast<void* const*>(
            static_cast<void*>(static_cast<std::uint8_t*>(gameMode) + playerOffset));
        if (player == nullptr) {
            return false;
        }
        sneaking = check(static_cast<std::uint8_t*>(player) + contextOffset);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

bool askActorSneakingGuarded(SneakingCheckFn check, void* player, std::size_t contextOffset, bool& sneaking)
{
    __try {
        sneaking = check(static_cast<std::uint8_t*>(player) + contextOffset);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

}

bool FastUseItem::actorSneaking(void* player)
{
    const auto check = Scanner::instance().addressAs<SneakingCheckFn>(Target::SneakingCheck);
    bool sneaking = false;
    return player && check && askActorSneakingGuarded(check, player, kPlayerContextOffset, sneaking) && sneaking;
}

FastUseItem& FastUseItem::instance()
{
    static FastUseItem module;
    return module;
}

bool FastUseItem::available() const
{
    return (Scanner::instance().found(Target::UseItem)
            || Scanner::instance().found(Target::UseItemTransaction));
}

MenuItem FastUseItem::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    children.push_back(menu::toggle(L"Sneak only", [this] { return m_sneakOnly.load(); },
                                    [this] { m_sneakOnly = !m_sneakOnly; }));
    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void FastUseItem::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_sneakOnly = Config::getBool(section, "sneakOnly", true);
}

bool FastUseItem::playerSneaking(void* gameMode)
{
    if (gameMode == nullptr) {
        return false;
    }
    const auto check = Scanner::instance().addressAs<SneakingCheckFn>(Target::SneakingCheck);
    if (check == nullptr) {
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("FastUseItem.sneakCheck", L"FastUseItem: extra uses stopped because the sneak-check function is unavailable.", "FastUseItem: extra uses stopped because the sneak-check function is unavailable.");
            }
        } while (false);
        return false;
    }
    bool sneaking = false;
    if (!askSneakingGuarded(check, gameMode, kGameModePlayerOffset, kPlayerContextOffset,
                            sneaking)) {
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("FastUseItem.sneakRead", L"FastUseItem: this burst stopped because the player sneak state could not be read.", "FastUseItem: this burst stopped because the player sneak state could not be read.");
            }
        } while (false);
        return false;
    }
    return sneaking;
}

void FastUseItem::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["sneakOnly"] = m_sneakOnly.load();

}

bool FastUseItem::shouldRepeat(void* gameMode) const
{
    if (!GameButtons::instance().buttonHeld(m_useButton) || !input::isInGameplay()) {
        return false;
    }
    if (!m_sneakOnly) {
        return true;
    }
    if (!Scanner::instance().found(Target::SneakingCheck)) {
        if (!m_missingSneakingLogged) {
            m_missingSneakingLogged = true;
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("FastUseItem.failure141", L"FastUseItem: sneak check not found; Sneak only prevents extra uses", "FastUseItem: sneak check not found; Sneak only prevents extra uses");
                }
            } while (false);
        }
        return false;
    }
    if (!playerSneaking(gameMode)) {
        if (!m_notSneakingLogged) {
            m_notSneakingLogged = true;
            log().info(L"FastUseItem: not sneaking, so this use is not repeated (it only "
                       L"repeats while you sneak)");
        }
        return false;
    }
    return true;
}

int FastUseItem::onUseItem(void* gameMode, void* itemStack, int extra)
{
    const int result = hooks::callUseItem(gameMode, itemStack, extra);

    if (m_repeating || m_inTransaction || !enabled() || !shouldRepeat(gameMode)) {
        return result;
    }

    constexpr int kExtra = kUsesPerBurst - 1;

    m_repeating = true;
    for (int i = 0; i < kExtra; ++i) {
        hooks::callUseItem(gameMode, itemStack, extra);
    }
    m_repeating = false;

    return result;
}

int FastUseItem::onUseItemTransaction(void* gameMode, void* itemStack, int extra)
{
    const bool wasInTransaction = m_inTransaction;
    m_inTransaction = true;

    std::int32_t identity = 0;
    const bool identified = enabled() && !m_repeating && HandRestock::instance().heldStackIdentity(itemStack, identity);
    const int result = hooks::callUseItemTransaction(gameMode, itemStack, extra);

    if (m_repeating || !enabled() || !shouldRepeat(gameMode)) {
        m_inTransaction = wasInTransaction;
        return result;
    }

    constexpr int kExtra = kUsesPerBurst - 1;

    void* owner = nullptr;
    if (memory::copyGuarded(static_cast<std::uint8_t*>(gameMode) + kGameModePlayerOffset, &owner, sizeof(owner))
        && HandRestock::instance().knownNotLocalPlayer(owner)) {
        m_inTransaction = wasInTransaction;
        return result;
    }

    auto* const countByte = static_cast<std::uint8_t*>(itemStack) + kItemStackCountOffset;
    std::uint8_t original = 0;
    if (!memory::copyGuarded(countByte, &original, sizeof(original))) {
        m_inTransaction = wasInTransaction;
        return result;
    }

    int limit = static_cast<int>(original) - 1;
    if (limit > kExtra) {
        limit = kExtra;
    }
    if (limit <= 0) {
        m_inTransaction = wasInTransaction;
        return result;
    }

    const auto sameStack = [&] {
        std::int32_t current = 0;
        return identified && HandRestock::instance().heldStackIdentity(itemStack, current) && current == identity;
    };
    if (!sameStack() || !memory::isWritable(itemStack, kItemStackCountOffset + 1)) {
        notice::failOnce("FastUseItem.stackIdentity", L"FastUseItem: cannot identify the selected stack", "FastUseItem skipped extra uses because the stack could not be verified");
        m_inTransaction = wasInTransaction;
        return result;
    }

    m_repeating = true;
    bool faulted = false;
    int done = 0;
    for (; done < limit; ++done) {
        const auto count = static_cast<std::uint8_t>(original - (done + 1));
        if (!sameStack() || !memory::writeGuarded(countByte, &count, sizeof(count))) {
            faulted = true;
            break;
        }
        if (!callTransactionGuarded(gameMode, itemStack, extra)) {
            faulted = true;
            break;
        }
    }
    if (!sameStack() || !memory::writeGuarded(countByte, &original, sizeof(original))) faulted = true;
    m_repeating = false;
    m_inTransaction = wasInTransaction;

    if (faulted) {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("FastUseItem.notice263", std::format(L"FastUseItem: the game faulted on extra use {}; stopped this burst",
                   done + 1), "FastUseItem: the game faulted on an extra use; stopped this burst");
            }
        } while (false);
    }

    return result;
}

}
