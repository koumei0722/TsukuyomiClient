#pragma once

#include "memory/Patch.h"
#include "modules/Module.h"

namespace tsukuyomi {

class NoScreenDelay : public Module {
public:
    static NoScreenDelay& instance();

    const wchar_t* name() const override { return L"NoScreenDelay"; }
    bool available() const override { return m_patch.valid(); }

    void onScansReady() override;
    void shutdown() override;

protected:
    void onEnabledChanged(bool enabled) override;

private:
    NoScreenDelay() = default;

    Patch m_patch;
};

}
