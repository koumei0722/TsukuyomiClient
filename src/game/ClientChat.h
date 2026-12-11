#pragma once

#include <string>

namespace tsukuyomi::clientchat {
inline const std::string kChatPrefix = "\xC2\xA7" "b[Tsukuyomi]" "\xC2\xA7" "r ";

bool printLocal(const std::string& utf8);
void setMuted(bool muted);
bool showActionBar(const std::string& utf8);
}
