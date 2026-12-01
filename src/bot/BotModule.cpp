#include "BotModule.h"
#include "bot/BotCommandSyntax.h"
#include "bot/BotManager.h"
#include "bot/BotNet.h"
#include "game/ChatCommand.h"
#include "modules/BotPage.h"

namespace tsukuyomi {
Bot& Bot::instance() { static Bot value; return value; }
bool Bot::available() const { return bot::net::available(); }
MenuItem Bot::buildMenu()
{
    MenuItem item = Module::buildMenu();
    item.hidden = true;
    item.clickGuiPage = "Bot";
    return item;
}
void Bot::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    enabledWasInConfig_ = section.contains("enabled");
}
void Bot::onScansReady()
{
    chatcommand::registerModuleCommand({"bot"}, {bot::syntax::kSummary.key, bot::syntax::kSummary.english},
        [this](const std::vector<std::string>& args) -> chatcommand::TextReply {
            if (!enabled()) return {{modtext::Text{"tsukuyomi.cmd.bot.disabled", "Bot is disabled"}}, true};
            if (!available()) return {{modtext::Text{"tsukuyomi.cmd.bot.unavailable", "Bot is unavailable"}}, true};
            return bot::BotManager::instance().command(args);
        });
    chatcommand::registerModuleCommand({"skin"}, {"tsukuyomi.cmd.skin.usage", "/tk skin reload|steal <gamertag> [name]"},
        [this](const std::vector<std::string>& args) -> chatcommand::TextReply {
            if (!enabled()) return {{modtext::Text{"tsukuyomi.cmd.bot.disabled", "Bot is disabled"}}, true};
            if (!available()) return {{modtext::Text{"tsukuyomi.cmd.bot.unavailable", "Bot is unavailable"}}, true};
            return bot::BotManager::instance().skin(args);
        });
    if (available()) {
        if (!enabledWasInConfig_) setEnabled(true);
        bot::BotManager::instance().initialize();
    }
}
void Bot::onPlayerViewUpdate()
{
    bot::BotManager::instance().onPlayerViewUpdate(enabled());
    botpage::tick();
}
void Bot::shutdown() { botpage::shutdown(); bot::BotManager::instance().shutdown(); }
}
