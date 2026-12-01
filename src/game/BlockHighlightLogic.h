#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/Json.h"

namespace tsukuyomi::highlight {

struct Entry {
    std::string id;
    bool hasColor = false;
    bool rainbow = false;
    std::uint32_t rgb = 0;
    bool enabled = true;
    bool operator==(const Entry&) const = default;
};

inline constexpr std::size_t kMaxEntries = 64;

std::vector<Entry> parseList(std::string_view text, std::vector<std::string>* bad = nullptr);

std::string normalizeId(std::string_view id);

bool parseColor(std::string_view text, bool& rainbow, std::uint32_t& rgb);
std::string formatColor(const Entry& entry);

struct AddResult {
    std::vector<std::string> added;
    std::vector<std::string> duplicates;
    std::vector<std::string> bad;
};
AddResult addEntries(std::vector<Entry>& list, std::string_view text, bool rainbow, std::uint32_t rgb);

tsukuyomi::Json toJson(const std::vector<Entry>& list);
bool fromJson(const tsukuyomi::Json& json, std::vector<Entry>& out);

int indexOf(const std::vector<Entry>& entries, std::string_view blockName);
std::vector<Entry> enabledOnly(const std::vector<Entry>& entries);
bool sameIds(const std::vector<Entry>& a, const std::vector<Entry>& b);

std::uint32_t hueToRgb(double hue);
std::uint32_t rainbowRgb(std::uint64_t ms, int speed);

}
