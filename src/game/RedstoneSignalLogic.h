#pragma once

#include <vector>

#include "game/Structure.h"

namespace tsukuyomi::redstone {

inline constexpr int kMaxSignal = 15;

int signalOf(const std::vector<structure::StateValue>& states);

}
