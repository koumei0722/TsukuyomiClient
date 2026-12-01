#pragma once

#include "modules/Module.h"

#include <atomic>

namespace tsukuyomi {

class BeehiveTooltip : public Module {
public:
    static BeehiveTooltip& instance();

    const wchar_t* name() const override { return L"BeehiveTooltip"; }
    bool available() const override { return m_ready.load(std::memory_order_acquire); }

    void onScansReady() override;
    void shutdown() override;

    void onItemHoverText(const void* stack, void* out);

private:
    BeehiveTooltip() = default;

    std::atomic<bool> m_ready{false};
    std::atomic<bool> m_stopped{false};
};

}
