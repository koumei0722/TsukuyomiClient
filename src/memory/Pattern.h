#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace tsukuyomi::pattern {

struct Element {
    std::uint8_t value = 0;
    std::uint8_t mask = 0;
};

struct Pattern {
    std::vector<Element> elements;
    std::size_t anchor = 0;
    bool pairAnchor = false;

    std::size_t size() const { return elements.size(); }
};

std::optional<Pattern> parse(std::string_view text);

const std::byte* find(const std::byte* begin, const std::byte* end, const Pattern& pattern);

bool matchesAt(const std::byte* at, const Pattern& pattern);

}
