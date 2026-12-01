#pragma once

#include "game/ModText.h"
#include <cstdint>
#include <functional>
#include <string_view>
#include <string>
#include <vector>

namespace tsukuyomi::chatcommand {

struct Reply { std::vector<std::string> lines; bool error = false; };
struct TextReply {
    std::vector<modtext::Text> lines;
    bool error = false;

    Reply resolve() const;
};

inline std::string resolveLine(const modtext::Text& line)
{
    return line.key.empty() ? line.english() : line.resolve();
}

using Handler = std::function<TextReply(const std::vector<std::string>&)>;
using RawHandler = std::function<TextReply(const std::vector<std::string>& args,
                                                        const std::vector<std::string>& rawArgs)>;
using SuggestionFilter =
    std::function<bool(const std::vector<std::string>& words, std::size_t argument, std::string_view suggestion)>;
void registerModuleCommand(std::vector<std::string> names, modtext::Text usage, Handler handler,
                           SuggestionFilter filter = {});
void registerRawCommand(std::vector<std::string> names, modtext::Text usage, RawHandler handler,
                        SuggestionFilter filter = {}, bool handlesNoArgs = false);
bool intercept(const void* args, std::int32_t* out);
bool sendToServer(const std::string& text);
void pump();
void postNotice(modtext::Text line, std::vector<modtext::Text> suffix = {});
void noteCompletionText(const void* text);
bool completingTsukuyomiArguments();
bool allowTsukuyomiSuggestion(const void* suggestion);

}
