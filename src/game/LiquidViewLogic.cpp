#include "game/LiquidViewLogic.h"

namespace tsukuyomi::liquid {

Kind kindOfName(std::string_view name)
{
    constexpr std::string_view prefix = "minecraft:";
    if (name.starts_with(prefix)) name.remove_prefix(prefix.size());
    if (name == "water" || name == "flowing_water") return Kind::Water;
    if (name == "lava" || name == "flowing_lava") return Kind::Lava;
    return Kind::None;
}

int depthOf(const std::vector<structure::StateValue>& states)
{
    for (const structure::StateValue& state : states) {
        if (state.name != "liquid_depth") continue;
        if (state.tag == nbt::Tag::String || state.tag == nbt::Tag::End) return -1;
        if (state.number < 0 || state.number > 0xFF) return -1;
        return static_cast<int>(state.number);
    }
    return -1;
}

}
