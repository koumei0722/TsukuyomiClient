#pragma once

#include <string>

namespace tsukuyomi::clientchat {
inline const std::string kChatPrefix = "\xC2\xA7" "b[Tsukuyomi]" "\xC2\xA7" "r ";

bool printLocal(const std::string& utf8);
void loadConfig();
bool showActionBar(const std::string& utf8);
}
