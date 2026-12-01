#include "core/Notice.h"

#include "core/Logger.h"
#include "core/TextKey.h"
#include "game/ClientChat.h"
#include "game/ModText.h"

#include <mutex>
#include <set>
#include <vector>
#include <map>
#include <cstdint>

namespace tsukuyomi::notice {

namespace {

std::mutex g_mutex;
std::set<std::string, std::less<>> g_told;
std::map<std::string, std::uint64_t, std::less<>> g_counts;
struct Pending {
    std::string key;
    std::string english;
    modtext::Text text;
};
std::vector<Pending> g_pending;

std::string chatLine(const Pending& pending)
{
    const std::string body = !pending.text.key.empty() ? pending.text.resolve()
                                                      : modtext::text(textkey::join("notice", {pending.key}), pending.english);
    const std::string tail = modtext::text("tsukuyomi.notice.seeLog", "(see Tsukuyomi.log)");
    return clientchat::kChatPrefix + "\xC2\xA7" "c" + body + "\xC2\xA7" "r " + tail;
}

}

void failOnce(const char* key, const std::wstring& logText, const std::string& chatText)
{
    {
        const std::lock_guard lock(g_mutex);
        if (key == nullptr || !g_told.insert(key).second) {
            return;
        }
        if (g_pending.size() < 1024) {
            g_pending.push_back({key, chatText, {}});
        }
    }
    log().write(LogLevel::Error, logText);
}

void failOnce(const std::string& key, const std::wstring& logText, modtext::Text chat)
{
    {
        const std::lock_guard lock(g_mutex);
        if (!g_told.insert(key).second) return;
        if (g_pending.size() < 1024) {
            std::string english = chat.english();
            g_pending.push_back({key, std::move(english), std::move(chat)});
        }
    }
    log().write(LogLevel::Error, logText);
}

void failOnce(const char* key, const wchar_t* logText, const char* chatText)
{
    {
        const std::lock_guard lock(g_mutex);
        if (key == nullptr || g_told.contains(key)) return;
    }
    failOnce(key, std::wstring(logText), std::string(chatText));
}

void failCounted(const char* key, const char* reason)
{
    std::uint64_t count = 0;
    {
        const std::lock_guard lock(g_mutex);
        const auto found = g_counts.find(key);
        count = found == g_counts.end() ? g_counts.emplace(key, 1).first->second : ++found->second;
    }
    if (count <= 8) log().error(L"{}: {} failure(s)", std::wstring(key, key + std::char_traits<char>::length(key)), count);
    if (count == 1) {
        const std::string text = std::string(reason) + " (count: 1; details in log)";
        failOnce(key, std::wstring(text.begin(), text.end()), text);
    }
}

void pump()
{
    std::vector<Pending> pending;
    {
        const std::lock_guard lock(g_mutex);
        if (g_pending.empty()) {
            return;
        }
        pending.swap(g_pending);
    }
    std::vector<Pending> left;
    for (Pending& one : pending) {
        if (!clientchat::printLocal(chatLine(one))) {
            left.push_back(std::move(one));
        }
    }
    if (!left.empty()) {
        const std::lock_guard lock(g_mutex);
        g_pending.insert(g_pending.begin(), std::make_move_iterator(left.begin()), std::make_move_iterator(left.end()));
    }
}

}
