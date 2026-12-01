#include "core/TextKey.h"

#include "core/Strings.h"

namespace tsukuyomi::textkey {

std::string part(std::string_view utf8)
{
    std::string out;
    out.reserve(utf8.size());
    bool gap = false;
    for (const char c : utf8) {
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!alnum) {
            gap = true;
            continue;
        }
        if (gap && !out.empty()) out += '_';
        gap = false;
        out += c;
    }
    return out.empty() ? std::string("_") : out;
}

std::string join(std::string_view group, const std::vector<std::string_view>& parts)
{
    std::string key(kPrefix);
    key += part(group);
    for (const std::string_view one : parts) {
        key += '.';
        key += part(one);
    }
    return key;
}

std::string substitute(std::string_view pattern, const std::vector<std::string>& params)
{
    std::string out;
    out.reserve(pattern.size());
    std::size_t next = 0;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] != '%' || i + 1 >= pattern.size()) {
            out += pattern[i];
            continue;
        }
        const char c = pattern[i + 1];
        if (c == '%') {
            out += '%';
            ++i;
        } else if (c == 's') {
            if (next < params.size()) {
                out += params[next++];
                ++i;
            } else {
                out += '%';
            }
        } else if (c >= '1' && c <= '9' && i + 3 < pattern.size() && pattern[i + 2] == '$' && pattern[i + 3] == 's') {
            const auto index = static_cast<std::size_t>(c - '1');
            if (index < params.size()) {
                out += params[index];
                i += 3;
            } else {
                out += '%';
            }
        } else {
            out += '%';
        }
    }
    return out;
}

std::string langLine(std::string_view key, std::string_view value)
{
    std::string line(key);
    line += '=';
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\r') continue;
        if (value[i] == '\n') {
            line += "~LINEBREAK~";
        } else {
            line += value[i];
        }
    }
    return line;
}

}
