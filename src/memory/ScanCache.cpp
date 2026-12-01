#include "memory/ScanCache.h"

#include <charconv>
#include <cstddef>

namespace tsukuyomi::scancache {

namespace {

constexpr std::string_view kMagic = "tsukuyomi-scan-cache 1 ";

std::string_view takeLine(std::string_view& text)
{
    const std::size_t end = text.find('\n');
    std::string_view line = text.substr(0, end);
    text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }
    return line;
}

}

std::string format(std::string_view identity, const Entries& entries)
{
    std::string out;
    out.append(kMagic).append(identity).push_back('\n');
    for (const auto& [signature, rva] : entries) {
        char digits[16];
        const auto written = std::to_chars(digits, digits + sizeof(digits), rva, 16);
        out.append(digits, written.ptr).append(" ").append(signature).push_back('\n');
    }
    return out;
}

Entries parse(std::string_view text, std::string_view identity)
{
    Entries entries;
    std::string_view header = takeLine(text);
    if (!header.starts_with(kMagic) || header.substr(kMagic.size()) != identity) {
        return entries;
    }
    while (!text.empty()) {
        const std::string_view line = takeLine(text);
        const std::size_t space = line.find(' ');
        if (space == std::string_view::npos || space == 0 || space + 1 >= line.size()) {
            continue;
        }
        std::uint32_t rva = 0;
        const auto parsed = std::from_chars(line.data(), line.data() + space, rva, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != line.data() + space) {
            continue;
        }
        entries.insert_or_assign(std::string(line.substr(space + 1)), rva);
    }
    return entries;
}

}
