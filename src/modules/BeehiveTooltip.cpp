#include "modules/BeehiveTooltip.h"
#include "game/ModTextDisplay.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BeehiveTooltipText.h"
#include "game/ContainerUi.h"
#include "game/GameString.h"
#include "memory/Scanner.h"

#include <string>

namespace tsukuyomi {

BeehiveTooltip& BeehiveTooltip::instance()
{
    static BeehiveTooltip module;
    return module;
}

void BeehiveTooltip::onScansReady()
{
    if (Scanner::instance().address(Target::ItemHoverTextBuild) == nullptr || !gamestring::available()) {
        notice::failOnce("BeehiveTooltip.signature", L"BeehiveTooltip: unavailable because the tooltip builder was not found",
                         "BeehiveTooltip: unavailable because its required signature was not found.");
        return;
    }
    m_ready.store(true, std::memory_order_release);
}

void BeehiveTooltip::shutdown()
{
    m_stopped.store(true, std::memory_order_release);
}

void BeehiveTooltip::onItemHoverText(const void* stack, void* out)
{
    if (!enabled() || !available() || m_stopped.load(std::memory_order_acquire) || stack == nullptr || out == nullptr) return;
    if (!beehivetooltip::isHive(containerui::itemName(stack))) return;
    int honey = 0;
    int bees = 0;
    if (!containerui::beehiveContents(stack, honey, bees)) {
        notice::failOnce("BeehiveTooltip.read", L"BeehiveTooltip: could not read the honey level or the bees of a beehive item",
                         "BeehiveTooltip: the honey level and bees of an item could not be read");
        return;
    }
    std::string text;
    if (!gamestring::read(out, text)) {
        notice::failOnce("BeehiveTooltip.textRead", L"BeehiveTooltip: could not read the tooltip text", "BeehiveTooltip: the tooltip text could not be read");
        return;
    }
    text += beehivetooltip::lines(honey, bees, &modtext::display);
    if (!gamestring::assign(out, text)) {
        notice::failOnce("BeehiveTooltip.textWrite", L"BeehiveTooltip: could not write the tooltip text", "BeehiveTooltip: the tooltip text could not be written");
    }
}

}
