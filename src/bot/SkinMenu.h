#pragma once
#include "modules/Module.h"

namespace tsukuyomi {
class SkinMenu final : public Module {
public:
    static SkinMenu& instance();
    const wchar_t* name() const override { return L"Skin"; }
    bool available() const override;
    bool writeBlocked() const override;
    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json&) override {}
    void saveConfig(tsukuyomi::Json&) const override {}
protected:
    bool persistEnabled() const override { return false; }
private:
    SkinMenu() = default;
};
}
