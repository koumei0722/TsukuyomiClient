#include "core/Strings.h"
#include <cstring>

#include <Windows.h>

#include <limits>

namespace tsukuyomi {

namespace {

bool fitsInInt(size_t size)
{
    return size <= static_cast<size_t>((std::numeric_limits<int>::max)());
}

}

std::string toUtf8(std::wstring_view text)
{
    if (text.empty() || !fitsInInt(text.size())) {
        return {};
    }

    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return {};
    }

    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), length, nullptr, nullptr);
    return result;
}

std::wstring toUtf16(std::string_view text)
{
    if (text.empty() || !fitsInInt(text.size())) {
        return {};
    }

    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0);
    if (length <= 0) {
        return {};
    }

    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), length);
    return result;
}

bool parseTypedInt(std::wstring_view typed, int& out)
{
    size_t at = 0;
    while (at < typed.size() && typed[at] == L' ') {
        ++at;
    }
    bool negative = false;
    if (at < typed.size() && (typed[at] == L'-' || typed[at] == L'+')) {
        negative = (typed[at] == L'-');
        ++at;
    }
    const size_t digits = at;
    constexpr long long kLimit = static_cast<long long>((std::numeric_limits<int>::max)()) + 1;
    long long magnitude = 0;
    while (at < typed.size() && typed[at] >= L'0' && typed[at] <= L'9') {
        magnitude = magnitude * 10 + (typed[at] - L'0');
        if (magnitude > kLimit) {
            return false;
        }
        ++at;
    }
    if (at == digits) {
        return false;
    }
    while (at < typed.size() && typed[at] == L' ') {
        ++at;
    }
    if (at != typed.size()) {
        return false;
    }
    const long long value = negative ? -magnitude : magnitude;
    if (value < (std::numeric_limits<int>::min)() || value > (std::numeric_limits<int>::max)()) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

std::size_t utf8PrefixSize(std::string_view text, std::size_t maxBytes)
{
    if (text.size() <= maxBytes) return text.size();
    while (maxBytes != 0 && (static_cast<unsigned char>(text[maxBytes]) & 0xc0) == 0x80) {
        --maxBytes;
    }
    return maxBytes;
}

void copyUtf8(char* dest, std::size_t capacity, std::string_view text)
{
    if (capacity == 0) return;
    const auto length = utf8PrefixSize(text, capacity - 1);
    if (length != 0) std::memcpy(dest, text.data(), length);
    dest[length] = '\0';
}

}
