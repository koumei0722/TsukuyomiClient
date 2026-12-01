#pragma once

#include <string>
#include <string_view>
#include <vector>
#include "core/Json.h"
#include "ui/Menu.h"

namespace tsukuyomi::clickguipages {
tsukuyomi::Json build(const std::string& pageId, std::string& tab, bool back, const std::vector<MenuItem>& tree);
std::string apply(const std::string& pageId, std::string_view action);
void onEnterTab(const std::string& pageId, const std::string& tab);
void onEnterPage(const std::string& pageId);
}
