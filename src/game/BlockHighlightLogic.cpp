#include "game/BlockHighlightLogic.h"

#include "game/WaypointLogic.h"

#include <algorithm>
#include <cmath>

namespace tsukuyomi::highlight {

namespace {

bool isSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::string_view trim(std::string_view text)
{
    while (!text.empty() && isSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && isSpace(text.back())) text.remove_suffix(1);
    return text;
}

char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i])) return false;
    }
    return true;
}

bool validId(std::string_view id)
{
    if (id.empty() || id.front() == ':' || id.back() == ':') return false;
    std::size_t colons = 0;
    for (const char c : id) {
        if (c == ':') {
            ++colons;
            continue;
        }
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-' || c == '/';
        if (!ok) return false;
    }
    return colons <= 1;
}

}

std::string normalizeId(std::string_view id)
{
    id = trim(id);
    std::string out;
    out.reserve(id.size() + 10);
    for (const char c : id) out.push_back(lower(c));
    if (!out.empty() && out.find(':') == std::string::npos) out.insert(0, "minecraft:");
    return out;
}

std::vector<Entry> parseList(std::string_view text, std::vector<std::string>* bad)
{
    std::vector<Entry> out;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find_first_of(",;\n", start);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view piece = trim(text.substr(start, end - start));
        start = end + 1;
        if (piece.empty()) continue;

        const std::size_t split = piece.find_first_of(" \t=");
        const std::string_view idText = piece.substr(0, split);
        std::string_view colorText = split == std::string_view::npos ? std::string_view{} : piece.substr(split + 1);
        colorText = trim(colorText);
        if (!colorText.empty() && colorText.front() == '=') colorText = trim(colorText.substr(1));

        Entry entry;
        entry.id = normalizeId(idText);
        bool ok = validId(entry.id);
        if (ok && !colorText.empty()) {
            entry.hasColor = true;
            ok = parseColor(colorText, entry.rainbow, entry.rgb);
        }
        if (!ok || out.size() >= kMaxEntries) {
            if (bad != nullptr) bad->emplace_back(piece);
            continue;
        }
        const bool duplicate =
            std::any_of(out.begin(), out.end(), [&entry](const Entry& e) { return e.id == entry.id; });
        if (!duplicate) out.push_back(std::move(entry));
    }
    return out;
}

bool parseColor(std::string_view text, bool& rainbow, std::uint32_t& rgb)
{
    text = trim(text);
    if (equalsIgnoreCase(text, "rainbow")) {
        rainbow = true;
        return true;
    }
    std::uint32_t parsed = 0;
    if (text.empty() || !waypoints::parseColor(text, parsed)) return false;
    rainbow = false;
    rgb = parsed & 0xFFFFFF;
    return true;
}

std::string formatColor(const Entry& entry)
{
    return entry.rainbow ? std::string("rainbow") : waypoints::formatColor(entry.rgb & 0xFFFFFF);
}

AddResult addEntries(std::vector<Entry>& list, std::string_view text, bool rainbow, std::uint32_t rgb)
{
    AddResult result;
    std::vector<Entry> incoming = parseList(text, &result.bad);
    for (Entry& entry : incoming) {
        if (indexOf(list, entry.id) >= 0) {
            result.duplicates.push_back(entry.id);
            continue;
        }
        if (list.size() >= kMaxEntries) {
            result.bad.push_back(entry.id);
            continue;
        }
        if (!entry.hasColor) {
            entry.hasColor = true;
            entry.rainbow = rainbow;
            entry.rgb = rgb & 0xFFFFFF;
        }
        entry.enabled = true;
        result.added.push_back(entry.id);
        list.push_back(std::move(entry));
    }
    return result;
}

tsukuyomi::Json toJson(const std::vector<Entry>& list)
{
    tsukuyomi::Json out = tsukuyomi::Json::array();
    for (const Entry& entry : list) {
        tsukuyomi::Json one = tsukuyomi::Json::object();
        one["id"] = entry.id;
        one["color"] = formatColor(entry);
        one["enabled"] = entry.enabled;
        out.push_back(std::move(one));
    }
    return out;
}

bool fromJson(const tsukuyomi::Json& json, std::vector<Entry>& out)
{
    out.clear();
    if (!json.is_array()) return false;
    for (const auto& one : json) {
        if (!one.is_object() || out.size() >= kMaxEntries) continue;
        const auto id = one.find("id");
        const auto color = one.find("color");
        if (id == one.end() || !id->is_string() || color == one.end() || !color->is_string()) continue;
        Entry entry;
        entry.id = normalizeId(id->get<std::string>());
        if (!validId(entry.id) || indexOf(out, entry.id) >= 0) continue;
        entry.hasColor = true;
        if (!parseColor(color->get<std::string>(), entry.rainbow, entry.rgb)) continue;
        if (const auto enabled = one.find("enabled"); enabled != one.end() && enabled->is_boolean()) {
            entry.enabled = enabled->get<bool>();
        }
        out.push_back(std::move(entry));
    }
    return true;
}

std::vector<Entry> enabledOnly(const std::vector<Entry>& entries)
{
    std::vector<Entry> out;
    for (const Entry& entry : entries) {
        if (entry.enabled) out.push_back(entry);
    }
    return out;
}

bool sameIds(const std::vector<Entry>& a, const std::vector<Entry>& b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Entry& x, const Entry& y) { return x.id == y.id; });
}

int indexOf(const std::vector<Entry>& entries, std::string_view blockName)
{
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].id == blockName) return static_cast<int>(i);
    }
    return -1;
}

std::uint32_t hueToRgb(double hue)
{
    const double h = (hue - std::floor(hue)) * 6.0;
    const int sector = static_cast<int>(h) % 6;
    const double f = h - std::floor(h);
    const auto byte = [](double v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };
    double r = 1.0, g = 1.0, b = 1.0;
    switch (sector) {
    case 0: r = 1; g = f; b = 0; break;
    case 1: r = 1 - f; g = 1; b = 0; break;
    case 2: r = 0; g = 1; b = f; break;
    case 3: r = 0; g = 1 - f; b = 1; break;
    case 4: r = f; g = 0; b = 1; break;
    default: r = 1; g = 0; b = 1 - f; break;
    }
    return (byte(r) << 16) | (byte(g) << 8) | byte(b);
}

std::uint32_t rainbowRgb(std::uint64_t ms, int speed)
{
    const std::uint64_t cycle = 24000ULL / static_cast<std::uint64_t>(std::clamp(speed, 1, 10));
    return hueToRgb(static_cast<double>(ms % cycle) / static_cast<double>(cycle));
}

}
