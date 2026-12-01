#pragma once

#include <vector>

namespace tsukuyomi::containerrestock {

struct Slot {
    int count = 0;
    int maxStack = 0;
};

int roomOf(const Slot& slot);

}
