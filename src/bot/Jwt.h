#pragma once
#include "Crypto.h"
#include "core/Json.h"
#include <string_view>

namespace tsukuyomi::bot::jwt {
std::string signEs384(const crypto::EcKey&, const tsukuyomi::Json& header, const tsukuyomi::Json& payload);
std::optional<tsukuyomi::Json> readHeader(std::string_view token);
std::optional<tsukuyomi::Json> readPayload(std::string_view token);
}
