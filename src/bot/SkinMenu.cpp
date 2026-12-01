#include "bot/SkinMenu.h"
#include "bot/BotModule.h"

namespace tsukuyomi {
SkinMenu& SkinMenu::instance() { static SkinMenu value; return value; }
bool SkinMenu::available() const { return Bot::instance().available(); }
bool SkinMenu::writeBlocked() const { return Bot::instance().writeBlocked(); }
MenuItem SkinMenu::buildMenu()
{
    MenuItem item = menu::submenu(name(), {});
    item.available = [] { return Bot::instance().available(); };
    item.isOn = [] { return Bot::instance().enabled(); };
    item.hidden = true;
    item.clickGuiPage = "Skin";
    return item;
}
}
