#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace tsukuyomi::scancache {

using Entries = std::map<std::string, std::uint32_t, std::less<>>;

std::string format(std::string_view identity, const Entries& entries);

Entries parse(std::string_view text, std::string_view identity);

}
