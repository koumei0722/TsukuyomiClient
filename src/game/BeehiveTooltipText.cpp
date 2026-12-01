#include "game/BeehiveTooltipText.h"

namespace tsukuyomi::beehivetooltip {

bool isHive(std::string_view id)
{
    return id == "minecraft:beehive" || id == "minecraft:bee_nest";
}

std::string lines(int honey, int bees, displaytext::Translate translate)
{
    return displaytext::show(translate, "tsukuyomi.hud.beehiveTooltip.honey", "\n§7Honey: %s/%s",
                             {std::to_string(honey), std::to_string(kMaxHoney)}) +
           displaytext::show(translate, "tsukuyomi.hud.beehiveTooltip.bees", "\n§7Bees: %s", {std::to_string(bees)});
}

}
