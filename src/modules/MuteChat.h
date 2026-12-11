#pragma once

#include "modules/Module.h"

namespace tsukuyomi {

class MuteChat : public Module {
public:
    static MuteChat& instance();

    const wchar_t* name() const override { return L"MuteChat"; }

    void loadConfig(const tsukuyomi::Json& section) override;

protected:
    void onEnabledChanged(bool enabled) override;

private:
    MuteChat() = default;
};

}
