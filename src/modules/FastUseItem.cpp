#include "modules/HandRestock.h"
#include <format>
#include <atomic>
#include "core/Notice.h"
#include "modules/FastUseItem.h"
#include "input/GameButtons.h"
#include "game/GameData.h"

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

thread_local bool FastUseItem::m_repeating = false;
thread_local bool FastUseItem::m_inTransaction = false;

void FastUseItem::onScansReady()
{
    if (!available()) {
        notice::failOnce("FastUseItem.useHooks", L"FastUseItem: extra uses require both item-use hooks.",
                         "FastUseItem: extra uses require both item-use hooks.");
        return;
    }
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
    return Scanner::instance().found(Target::UseItem)
        && Scanner::instance().found(Target::UseItemTransaction)
        && hooks::hasUseItemHooks();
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

bool FastUseItem::ownsGameMode(const void* gameMode) const
{
    void* owner = nullptr;
    return gameMode != nullptr
        && memory::copyGuarded(static_cast<const std::uint8_t*>(gameMode) + kGameModePlayerOffset, &owner, sizeof(owner))
        && owner != nullptr && owner == GameData::instance().player();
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
        if (!m_missingSneakingLogged.exchange(true)) {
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
        if (!m_notSneakingLogged.exchange(true)) {
            log().info(L"FastUseItem: not sneaking, so this use is not repeated (it only "
                       L"repeats while you sneak)");
        }
        return false;
    }
    return true;
}

void* FastUseItem::onUseItem(void* gameMode, void* result, void* itemStack, int extra)
{
    void* const returned = hooks::callUseItem(gameMode, result, itemStack, extra);

    if (m_repeating || m_inTransaction || !enabled() || !available() || !ownsGameMode(gameMode) || !shouldRepeat(gameMode)) {
        return returned;
    }

    constexpr int kExtra = kUsesPerBurst - 1;

    m_repeating = true;
    alignas(8) std::uint8_t scratch[32]{};
    for (int i = 0; i < kExtra; ++i) {
        hooks::callUseItem(gameMode, scratch, itemStack, extra);
    }
    m_repeating = false;

    return returned;
}

int FastUseItem::onUseItemTransaction(void* gameMode, void* itemStack, int extra)
{
    if (!enabled() || !available() || m_inTransaction || m_repeating || !ownsGameMode(gameMode)) {
        return hooks::callUseItemTransaction(gameMode, itemStack, extra);
    }
    struct TransactionScope {
        explicit TransactionScope(bool& flag) : flag(flag) { flag = true; }
        ~TransactionScope() { flag = false; }
        bool& flag;
    } transaction(m_inTransaction);

    const bool identified = HandRestock::instance().heldStackSameItem(itemStack);
    const int result = hooks::callUseItemTransaction(gameMode, itemStack, extra);

    if (!enabled() || !ownsGameMode(gameMode) || !shouldRepeat(gameMode)) return result;
    constexpr int kExtra = kUsesPerBurst - 1;

    auto* const countByte = static_cast<std::uint8_t*>(itemStack) + kItemStackCountOffset;
    std::uint8_t original = 0;
    if (!memory::copyGuarded(countByte, &original, sizeof(original))) {
        return result;
    }

    int limit = static_cast<int>(original) - 1;
    if (limit > kExtra) {
        limit = kExtra;
    }
    if (limit <= 0) {
        return result;
    }

    const auto sameStack = [&] {
        return identified && HandRestock::instance().heldStackSameItem(itemStack);
    };
    if (!sameStack() || !memory::isWritable(itemStack, kItemStackCountOffset + 1)) {
        notice::failOnce("FastUseItem.stackIdentity", L"FastUseItem: cannot identify the selected stack", "FastUseItem skipped extra uses because the stack could not be verified");
        return result;
    }

    m_repeating = true;
    bool faulted = false;
    int done = 0;
    for (; done < limit; ++done) {
        const auto count = static_cast<std::uint8_t>(original - (done + 1));
        if (!sameStack()) {
            if (HandRestock::instance().heldStack() != nullptr) faulted = true;
            break;
        }
        if (!memory::writeGuarded(countByte, &count, sizeof(count))) {
            faulted = true;
            break;
        }
        if (!callTransactionGuarded(gameMode, itemStack, extra)) {
            faulted = true;
            break;
        }
    }
    if (!memory::writeGuarded(countByte, &original, sizeof(original))) faulted = true;
    m_repeating = false;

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
