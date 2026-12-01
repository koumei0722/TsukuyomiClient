#pragma once
#include <string>
#include <string_view>

namespace tsukuyomi::deflate {
std::string compress(std::string_view input);
}
