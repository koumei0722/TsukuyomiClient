#include "game/ChatCommand.h"

#include <optional>
#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <atomic>
#include <mutex>
#include <utility>

#include "core/Logger.h"
#include "core/Notice.h"
#include "core/Strings.h"
#include "game/ChatCommandParse.h"
#include "game/ClientChat.h"
#include "game/CommandSyntax.h"
#include "game/GameCommand.h"

namespace tsukuyomi::chatcommand {
namespace {
struct Command {
    std::vector<std::string> names;
    modtext::Text usage;
    RawHandler handler;
    SuggestionFilter filter;
    bool handlesNoArgs = false;
};
std::vector<Command> g_commands;
std::mutex g_commandsMutex;

std::optional<Command> findCommand(const std::string& name)
{
    std::lock_guard lock(g_commandsMutex);
    const auto found = std::find_if(g_commands.begin(), g_commands.end(), [&](const Command& entry) {
        return std::find(entry.names.begin(), entry.names.end(), name) != entry.names.end();
    });
    if (found == g_commands.end()) return std::nullopt;
    return *found;
}
std::mutex g_queueMutex;
std::vector<std::string> g_queue;
bool g_overflowLogged = false;
int g_loggedCommands = 0;
constexpr std::size_t kMaxReplies = 128;
struct PendingReply {
    modtext::Text line;
    bool error;
    std::vector<modtext::Text> suffix;
};
std::vector<PendingReply> g_pendingReplies;
std::vector<PendingReply> g_notices;
std::size_t g_droppedReplies = 0;
std::atomic<bool> g_completingTk{false};
thread_local bool t_passThrough = false;
std::mutex g_completionMutex;
std::vector<std::string> g_completionWords;
std::size_t g_completionArgument = 0;
std::vector<std::string> g_shownSuggestions;

bool copyGuarded(const void* args, char* dst, std::size_t length)
{
    __try {
        const auto* bytes = static_cast<const unsigned char*>(args);
        const std::size_t storedLength = *reinterpret_cast<const std::size_t*>(bytes + 0x10);
        const std::size_t capacity = *reinterpret_cast<const std::size_t*>(bytes + 0x18);
        if (storedLength != length) return false;
        const char* source = capacity >= 16 ? *reinterpret_cast<const char* const*>(bytes)
                                            : reinterpret_cast<const char*>(bytes);
        std::memcpy(dst, source, length);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION
                    || GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR
                    ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

bool lengthGuarded(const void* args, std::size_t& length)
{
    __try {
        length = *reinterpret_cast<const std::size_t*>(static_cast<const unsigned char*>(args) + 0x10);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION
                    || GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR
                    ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

void queueReply(PendingReply pending)
{
    std::lock_guard lock(g_queueMutex);
    if (g_pendingReplies.size() < kMaxReplies) g_pendingReplies.push_back(std::move(pending));
    else ++g_droppedReplies;
}

void reply(PendingReply pending)
{
    std::string text = (pending.error ? "\xC2\xA7" "c" : clientchat::kChatPrefix) + resolveLine(pending.line);
    for (const auto& part : pending.suffix) text += resolveLine(part);
    if (!clientchat::printLocal(text)) queueReply(std::move(pending));
}

void reply(modtext::Text line, bool error = false)
{
    reply({std::move(line), error, {}});
}
}

Reply TextReply::resolve() const
{
    Reply out{{}, error};
    out.lines.reserve(lines.size());
    for (const auto& line : lines) out.lines.push_back(resolveLine(line));
    return out;
}

void registerModuleCommand(std::vector<std::string> names, modtext::Text usage, Handler handler,
                           SuggestionFilter filter)
{
    registerRawCommand(std::move(names), std::move(usage),
        [handler = std::move(handler)](const auto& args, const auto&) { return handler(args); },
        std::move(filter));
}

void registerRawCommand(std::vector<std::string> names, modtext::Text usage, RawHandler handler,
                        SuggestionFilter filter, bool handlesNoArgs)
{
    std::lock_guard lock(g_commandsMutex);
    g_commands.push_back({std::move(names), std::move(usage), std::move(handler), std::move(filter), handlesNoArgs});
}

bool intercept(const void* args, std::int32_t* out)
{
    if (args == nullptr || t_passThrough) return false;
    std::size_t length = 0;
    if (!lengthGuarded(args, length)) return false;
    std::string text(length, '\0');
    if (!copyGuarded(args, text.data(), length) || !isTsukuyomiCommand(text)) return false;
    {
        std::string message;
        const auto checked = commandsyntax::check(text, message);
        if (checked == commandsyntax::Result::SyntaxError) {
            clientchat::printLocal("\xC2\xA7" "c" + message);
            if (out != nullptr) *out = 0;
            return true;
        }
        if (checked == commandsyntax::Result::Unavailable) {
            queueReply({{"tsukuyomi.cmd.tk.parserUnavailable",
                        "/tk was not run: the game's command parser is unavailable (see Tsukuyomi.log)"}, true, {}});
            if (out != nullptr) *out = 0;
            return true;
        }
    }
    {
        std::lock_guard lock(g_queueMutex);
        if (g_queue.size() < 16) g_queue.push_back(std::move(text));
        else if (!g_overflowLogged) {
            g_overflowLogged = true;
            log().warn(L"ChatCommands: the command queue is full");
        }
    }
    if (out != nullptr) *out = 0;
    return true;
}

bool sendToServer(const std::string& text)
{
    t_passThrough = true;
    bool handled = false;
    const bool ran = gamecommand::run(text, handled);
    t_passThrough = false;
    if (g_loggedCommands < 200) {
        ++g_loggedCommands;
        log().info(L"ChatCommands: sent {} to the server ({})", toUtf16(text), ran ? L"ok" : L"failed");
    }
    return ran;
}

void noteCompletionText(const void* text)
{
    bool tk = false;
    std::size_t length = 0;
    std::string copyText;
    if (text != nullptr && lengthGuarded(text, length) && length >= 4 && length < 512) {
        std::string copy(length, '\0');
        tk = copyGuarded(text, copy.data(), length) && isTsukuyomiCommand(copy)
             && copy.find(' ', copy.find_first_not_of(' ')) != std::string::npos;
        if (tk) copyText = std::move(copy);
    }
    {
        std::lock_guard lock(g_completionMutex);
        g_shownSuggestions.clear();
    }
    if (tk) {
        std::lock_guard lock(g_completionMutex);
        g_completionWords = words(copyText);
        const bool trailingSpace = !copyText.empty() && copyText.back() == ' ';
        g_completionArgument = g_completionWords.empty() ? 0
                               : g_completionWords.size() - (trailingSpace ? 0 : 1);
    }
    g_completingTk.store(tk, std::memory_order_relaxed);
}

bool allowTsukuyomiSuggestion(const void* suggestion)
{
    std::size_t length = 0;
    const auto unreadable = [] {
        static std::atomic_bool told{false};
        if (!told.exchange(true)) log().error(L"ChatCommands: completion candidate text unreadable; candidate left unchanged");
        return true;
    };
    if (suggestion == nullptr || !lengthGuarded(suggestion, length) || length >= 256) return unreadable();
    if (length == 0) return true;
    std::string text(length, ' ');
    if (!copyGuarded(suggestion, text.data(), length)) return unreadable();
    if (text.starts_with("minecraft:")) return false;
    std::lock_guard lock(g_completionMutex);
    if (g_completionWords.size() >= 2) {
        const std::optional<Command> found = findCommand(g_completionWords[1]);
        if (found && found->filter && !found->filter(g_completionWords, g_completionArgument, text)) return false;
    }
    if (std::find(g_shownSuggestions.begin(), g_shownSuggestions.end(), text) != g_shownSuggestions.end()) return false;
    g_shownSuggestions.push_back(std::move(text));
    return true;
}

bool completingTsukuyomiArguments()
{
    return g_completingTk.load(std::memory_order_relaxed);
}

void postNotice(modtext::Text line, std::vector<modtext::Text> suffix)
{
    std::lock_guard lock(g_queueMutex);
    if (g_notices.size() < kMaxReplies) g_notices.push_back({std::move(line), false, std::move(suffix)});
    else ++g_droppedReplies;
}

void pump()
{
    std::vector<std::string> queued;
    std::vector<PendingReply> notices;
    std::vector<PendingReply> replies;
    std::size_t dropped = 0;
    {
        std::lock_guard lock(g_queueMutex);
        queued.swap(g_queue);
        notices.swap(g_notices);
        replies.swap(g_pendingReplies);
        dropped = std::exchange(g_droppedReplies, 0);
    }
    if (dropped != 0) {
        static unsigned logs = 0;
        if (logs++ < 8) log().error(L"ChatCommands: reply queue overflow dropped {} messages", dropped);
    }
    for (auto& pending : replies) reply(std::move(pending));
    for (auto& pending : notices) reply(std::move(pending));
    for (const auto& command : queued) {
        const auto tokens = words(command);
        if (g_loggedCommands < 200) {
            ++g_loggedCommands;
            log().info(L"ChatCommands: received /tk {}", tokens.size() > 1 ? toUtf16(tokens[1]) : std::wstring());
        }
        if (tokens.size() > 2 && tokens[1] == "help") {
            reply({"tsukuyomi.cmd.tk.usage", "Usage: /tk [help]"}, true);
            continue;
        }
        if (tokens.size() == 1 || tokens[1] == "help") {
            reply(modtext::Text{"tsukuyomi.cmd.tk.help", "/tk help"});
            std::vector<modtext::Text> usages;
            {
                std::lock_guard lock(g_commandsMutex);
                for (std::size_t i = 0; i < g_commands.size() && i < 11; ++i) usages.push_back(g_commands[i].usage);
            }
            for (const auto& usage : usages) reply(usage);
            continue;
        }
        const std::optional<Command> found = findCommand(tokens[1]);
        if (!found) {
            reply({"tsukuyomi.cmd.tk.unknownCommand", "Unknown command: %s (try /tk help)", {command}}, true);
            continue;
        }
        const std::vector<std::string> args(tokens.begin() + 2, tokens.end());
        const auto rawTokens = rawWords(command);
        const std::vector<std::string> rawArgs(rawTokens.begin() + 2, rawTokens.end());
        const auto response = args.empty() && !found->handlesNoArgs ? TextReply{{found->usage}, true}
                                                                  : found->handler(args, rawArgs);
        for (std::size_t i = 0; i < response.lines.size() && i < 24; ++i) reply(response.lines[i], response.error);
    }
}
}
