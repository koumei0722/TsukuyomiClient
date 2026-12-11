#pragma once

#include <atomic>

#include "input/ToggleInputLogic.h"
#include "modules/Module.h"

namespace tsukuyomi {

class ToggleSneakSprint : public Module {
public:
    static ToggleSneakSprint& instance();

    const wchar_t* name() const override { return L"ToggleSneakSprint"; }
    bool available() const override { return m_keyCallReturn.load(std::memory_order_acquire) != nullptr; }

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;

    void setKeyCallReturn(const void* returnAddress);

    void onInputGatherBefore(void* out, const void* returnAddress);

private:
    ToggleSneakSprint() = default;

    std::atomic<const void*> m_keyCallReturn{nullptr};
    std::atomic<bool> m_sneak{true};
    std::atomic<bool> m_sprint{true};
    std::atomic<bool> m_alwaysSprint{false};

    toggleinput::ToggleInput m_state;
    bool m_forced = false;
};

}
