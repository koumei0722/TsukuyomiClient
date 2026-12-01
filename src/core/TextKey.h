#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace tsukuyomi::textkey {

inline constexpr std::string_view kPrefix = "tsukuyomi.";

std::string part(std::string_view utf8);

std::string join(std::string_view group, const std::vector<std::string_view>& parts);

std::string substitute(std::string_view pattern, const std::vector<std::string>& params);

std::string langLine(std::string_view key, std::string_view value);

}
