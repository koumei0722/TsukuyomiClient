#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tsukuyomi::bot::gamekey {

void noteClientData(const void* loginInfo);
std::optional<std::vector<std::uint8_t>> sign(const std::string& x5u, const std::string& content);
void release();

}
