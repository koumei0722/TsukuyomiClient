#include "game/DebugStickLogic.h"

#include <algorithm>

namespace tsukuyomi::debugstick {
namespace {

std::ptrdiff_t indexOf(const States& states, std::string_view name)
{
    const auto it = std::ranges::find(states, name, &structure::StateValue::name);
    return it == states.end() ? -1 : it - states.begin();
}

bool sameExcept(const States& a, const States& b, std::string_view skip)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].name != b[i].name) return false;
        if (a[i].name == skip) continue;
        if (a[i].normalized() != b[i].normalized()) return false;
    }
    return true;
}

}

std::string cycleProperty(const States& current, std::string_view selected, int step)
{
    if (current.empty()) return {};
    const auto count = static_cast<std::ptrdiff_t>(current.size());
    auto at = indexOf(current, selected);
    if (at < 0) at = step >= 0 ? -1 : count;
    const auto next = ((at + (step >= 0 ? 1 : -1)) % count + count) % count;
    return current[static_cast<std::size_t>(next)].name;
}

std::string effectiveProperty(const States& current, std::string_view selected)
{
    if (current.empty()) return {};
    return indexOf(current, selected) >= 0 ? std::string(selected) : current.front().name;
}

std::optional<std::size_t> nextVariant(const std::vector<States>& variants, std::size_t currentIndex,
                                       std::string_view property, int step)
{
    if (currentIndex >= variants.size()) return std::nullopt;
    const auto& current = variants[currentIndex];
    if (indexOf(current, property) < 0) return std::nullopt;
    std::vector<std::size_t> candidates;
    std::ptrdiff_t self = -1;
    for (std::size_t i = 0; i < variants.size(); ++i) {
        if (!sameExcept(variants[i], current, property)) continue;
        if (i == currentIndex) self = static_cast<std::ptrdiff_t>(candidates.size());
        else if (valueOf(variants[i], property) == valueOf(current, property)) continue;
        candidates.push_back(i);
    }
    if (self < 0 || candidates.size() < 2) return std::nullopt;
    const auto count = static_cast<std::ptrdiff_t>(candidates.size());
    const auto next = ((self + (step >= 0 ? 1 : -1)) % count + count) % count;
    return candidates[static_cast<std::size_t>(next)];
}

bool turnsWithStructure(const States& current, std::string_view property)
{
    constexpr std::string_view kTurning[]{"direction", "facing_direction", "ground_sign_direction", "minecraft:cardinal_direction",
                                          "minecraft:facing_direction", "minecraft:block_face", "orientation", "rotation"};
    if (std::ranges::find(kTurning, property) == std::end(kTurning)) return false;
    const auto at = indexOf(current, property);
    if (at < 0) return false;
    const auto& state = current[static_cast<std::size_t>(at)];
    if (state.tag == nbt::Tag::String) return state.text != "down" && state.text != "up";
    return property != "facing_direction" || state.number > 1;
}

bool onlyChanged(const States& before, const States& after, std::string_view property)
{
    return indexOf(before, property) >= 0 && sameExcept(before, after, property)
           && valueOf(before, property) != valueOf(after, property);
}

std::string valueText(const structure::StateValue& state)
{
    if (state.tag == nbt::Tag::String) return state.text;
    if (state.tag == nbt::Tag::Byte && (state.number == 0 || state.number == 1)) return state.number ? "true" : "false";
    return std::to_string(state.number);
}

std::string valueOf(const States& states, std::string_view name)
{
    const auto at = indexOf(states, name);
    return at < 0 ? std::string() : valueText(states[static_cast<std::size_t>(at)]);
}

}
