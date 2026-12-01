#include "game/AdvancedTooltipText.h"

#include <cstdio>

namespace tsukuyomi::advancedtooltip {

std::string suffix(std::string_view id, int maxDamage, int damage, std::int32_t dyeColor, int nbtTags,
                   displaytext::Translate translate)
{
    if (id.empty()) return {};
    std::string text;
    if (dyeColor >= 0) {
        char color[16]{};
        std::snprintf(color, sizeof(color), "#%06X", static_cast<unsigned>(dyeColor) & 0xFFFFFFu);
        text += displaytext::show(translate, "tsukuyomi.hud.advancedTooltip.color", "\n§7Color: %s", {color});
    }
    if (maxDamage > 0 && damage > 0) {
        text += displaytext::show(translate, "tsukuyomi.hud.advancedTooltip.durability", "\n§fDurability: %s / %s",
                                  {std::to_string(maxDamage - damage), std::to_string(maxDamage)});
    }
    text += "\n§8";
    text += id;
    if (nbtTags > 0) {
        text += displaytext::show(translate, "tsukuyomi.hud.advancedTooltip.nbtTags", "\n§8NBT: %s tag(s)",
                                  {std::to_string(nbtTags)});
    }
    return text;
}

}
