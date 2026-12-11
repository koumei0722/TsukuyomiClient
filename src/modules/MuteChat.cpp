#include "modules/MuteChat.h"

#include "game/ClientChat.h"

namespace tsukuyomi {

MuteChat& MuteChat::instance()
{
    static MuteChat module;
    return module;
}

void MuteChat::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    clientchat::setMuted(enabled());
}

void MuteChat::onEnabledChanged(bool enabled)
{
    clientchat::setMuted(enabled);
}

}
