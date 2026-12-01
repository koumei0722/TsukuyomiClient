#include "game/RedstoneSignalLogic.h"

namespace tsukuyomi::redstone {

int signalOf(const std::vector<structure::StateValue>& states)
{
    for (const structure::StateValue& state : states) {
        if (state.name != "redstone_signal") continue;
        if (state.tag == nbt::Tag::String || state.tag == nbt::Tag::End) return -1;
        if (state.number < 0 || state.number > kMaxSignal) return -1;
        return static_cast<int>(state.number);
    }
    return -1;
}

}
