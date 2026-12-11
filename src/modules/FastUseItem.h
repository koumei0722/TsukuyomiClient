#pragma once

#include <chrono>
#include <cstddef>

#include "modules/Module.h"

namespace tsukuyomi {

class FastUseItem : public Module {
public:
    static FastUseItem& instance();

    const wchar_t* name() const override { return L"FastUseItem"; }
    bool available() const override;
    void onScansReady() override;
    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;

    void saveConfig(tsukuyomi::Json& section) const override;

    void* onUseItem(void* gameMode, void* result, void* itemStack, int extra);

    int onUseItemTransaction(void* gameMode, void* itemStack, int extra);

    static bool playerSneaking(void* gameMode);
    static bool actorSneaking(void* player);

protected:

private:
    FastUseItem() = default;

    using Clock = std::chrono::steady_clock;

    bool shouldRepeat(void* gameMode) const;

    static constexpr std::size_t kGameModePlayerOffset = 0x08;
    static constexpr std::size_t kPlayerContextOffset = 0x08;

    static constexpr int kUsesPerBurst = 64;

    static constexpr std::size_t kItemStackCountOffset = 0x22;

    static thread_local bool m_repeating;
    int m_useButton = -1;

    static thread_local bool m_inTransaction;
    bool ownsGameMode(const void* gameMode) const;
    std::atomic_bool m_sneakOnly = true;

    mutable std::atomic_bool m_notSneakingLogged{false};
    mutable std::atomic_bool m_missingSneakingLogged{false};
};

}
