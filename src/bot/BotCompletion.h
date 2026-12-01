#pragma once
#include "core/DisplayText.h"
#include "game/ChatCommandComplete.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tsukuyomi::bot {
inline constexpr displaytext::Literal kUserLabelText{"tsukuyomi.cmd.bot.yourAccountLabel", "your account"};
inline constexpr const char* kUserLabel = kUserLabelText.english;
std::string guestKey(const std::string& host, std::uint8_t sub);
bool isGuest(const std::string& name);
inline constexpr const char* kAccountSoftEnum = "TsukuyomiBotAccount";
std::vector<std::string> accountEnumValues(const std::vector<std::string>& names);
void addCompletion(chatcommand::TkCommandSpec& spec, std::uint32_t firstEnumIndex, const std::vector<std::string>& accounts);
}
