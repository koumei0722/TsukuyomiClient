#pragma once
#include "BotProtocol.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace tsukuyomi::bot::relog {

struct ServerAddress { std::string host; std::uint16_t port = 0; };

std::optional<ServerAddress> parseServerAddress(std::string_view text);

std::optional<ServerAddress> readRequestServerAddress(std::string_view request);
std::optional<std::string> readRequestServerAddressText(std::string_view request);

struct LoginParts { std::int32_t protocolVersion = 0; std::string request, loginJson, clientData; };
std::optional<LoginParts> splitRequest(std::string_view request);

std::string clientDataKey(const LoginParts&);
std::optional<std::string> replaceRequestToken(std::string_view request, const std::string& token);

}
