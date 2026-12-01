#pragma once

#include "memory/Patch.h"
#include "modules/Module.h"

namespace tsukuyomi {

class MobileReach : public Module {
public:
    static MobileReach& instance();

    const wchar_t* name() const override { return L"MobileReach"; }
    bool available() const override { return m_mousePatch.valid() && m_gamepadPatch.valid(); }

    void onScansReady() override;
    void shutdown() override;

protected:
    void onEnabledChanged(bool enabled) override;

private:
    MobileReach() = default;

    void setPatches(bool enabled);

    Patch m_mousePatch;
    Patch m_gamepadPatch;
};

}
