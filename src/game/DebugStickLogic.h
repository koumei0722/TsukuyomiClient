#pragma once

#include "game/Structure.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tsukuyomi::debugstick {

using States = std::vector<structure::StateValue>;

std::string cycleProperty(const States& current, std::string_view selected, int step);

std::string effectiveProperty(const States& current, std::string_view selected);

std::optional<std::size_t> nextVariant(const std::vector<States>& variants, std::size_t currentIndex,
                                       std::string_view property, int step);

bool turnsWithStructure(const States& current, std::string_view property);
bool onlyChanged(const States& before, const States& after, std::string_view property);

std::string valueText(const structure::StateValue& state);
std::string valueOf(const States& states, std::string_view name);

}
