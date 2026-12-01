#pragma once
#include "replay/JavaPackets.h"
#include <functional>

namespace tsukuyomi::replay {
void computeLight(Column& column, const std::function<const Column*(int cx, int cz)>& neighbor);
}
