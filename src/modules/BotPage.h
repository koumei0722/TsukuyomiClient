#pragma once
#include "core/Json.h"
#include <string>
#include <string_view>

namespace tsukuyomi::botpage {
tsukuyomi::Json build(std::string& tab, bool back);
tsukuyomi::Json buildSkin(std::string& tab, bool back);
std::string apply(std::string_view action);
void onEnterSkinPage();
void tick();
void shutdown();
}
