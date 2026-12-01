#include "modules/ContainerRestockLogic.h"

#include <algorithm>

namespace tsukuyomi::containerrestock {

int roomOf(const Slot& slot)
{
    if (slot.maxStack <= 1 || slot.count <= 0) return 0;
    return std::max(0, slot.maxStack - slot.count);
}

}
