#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace tsukuyomi {

std::string toUtf8(std::wstring_view text);
std::wstring toUtf16(std::string_view text);

bool parseTypedInt(std::wstring_view typed, int& out);

std::size_t utf8PrefixSize(std::string_view text, std::size_t maxBytes);
void copyUtf8(char* dest, std::size_t capacity, std::string_view text);

}
