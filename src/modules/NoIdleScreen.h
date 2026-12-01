#pragma once

#include "memory/Patch.h"
#include "modules/Module.h"

namespace tsukuyomi {

class NoIdleScreen : public Module {
public:
    static NoIdleScreen& instance();

    const wchar_t* name() const override { return L"NoIdleScreen"; }
    bool available() const override { return m_patch.valid(); }

    void onScansReady() override;
    void shutdown() override;

protected:
    void onEnabledChanged(bool enabled) override;

private:
    NoIdleScreen() = default;

    Patch m_patch;
};

}
