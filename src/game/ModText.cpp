#include "game/ModText.h"

#include "bot/GameString.h"
#include "core/Logger.h"
#include "core/Strings.h"
#include "core/TextKey.h"
#include "game/GameString.h"
#include "hooks/Detours.h"

#include <windows.h>

#include <cstddef>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace tsukuyomi::modtext {

namespace {

constexpr unsigned long long kCacheMillis = 1000;

std::mutex g_mutex;
std::unordered_map<std::string, std::optional<std::string>> g_cache;
struct Formatted {
    std::vector<std::string> params;
    std::string text;
};
std::unordered_map<std::string, Formatted> g_formatted;
unsigned long long g_cacheAt = 0;
std::map<std::string, std::string, std::less<>> g_known;

void expireCache(unsigned long long now)
{
    if (now - g_cacheAt < kCacheMillis) return;
    g_cache.clear();
    g_formatted.clear();
    g_cacheAt = now;
}

void note(std::string_view key, std::string_view english)
{
    const auto found = g_known.find(key);
    if (found == g_known.end()) g_known.emplace(std::string(key), std::string(english));
}

void checkCatalog(std::string_view key)
{
    static const std::unordered_set<std::string_view> known = [] {
        std::unordered_set<std::string_view> out;
        for (std::size_t i = 0; i < catalogSize(); ++i) out.insert(catalogData()[i].key);
        return out;
    }();
    if (known.contains(key)) return;
    static std::mutex mutex;
    static std::unordered_set<std::string> told;
    const std::lock_guard lock(mutex);
    if (told.size() >= 20 || !told.insert(std::string(key)).second) return;
    log().warn(L"ModText: no built-in text for the key {}", toUtf16(key));
}

std::optional<std::string> lookup(std::string_view key)
{
    std::string name(key);
    unsigned long long generation = 0;
    {
        const std::lock_guard lock(g_mutex);
        expireCache(GetTickCount64());
        generation = g_cacheAt;
        if (const auto found = g_cache.find(name); found != g_cache.end()) return found->second;
    }
    std::optional<std::string> result;
    alignas(16) std::byte out[0x20]{};
    if (hooks::translate(out, name.c_str())) {
        std::string read;
        const bool ok = gamestring::read(out, read);
        gamestring::release(out);
        if (ok && !read.empty() && read != name) result = std::move(read);
    }
    const std::lock_guard lock(g_mutex);
    expireCache(GetTickCount64());
    if (g_cacheAt == generation) g_cache[name] = result;
    return result;
}

}

std::string text(std::string_view key, std::string_view english)
{
    checkCatalog(key);
    {
        const std::lock_guard lock(g_mutex);
        note(key, english);
    }
    if (auto found = lookup(key)) return std::move(*found);
    return std::string(english);
}

std::string textOr(std::string_view key, std::string_view shared, std::string_view english)
{
    if (!key.empty()) {
        if (auto found = lookup(key)) return std::move(*found);
    }
    if (!shared.empty()) {
        if (auto found = lookup(shared)) return std::move(*found);
    }
    return std::string(english);
}

std::string format(std::string_view key, std::string_view pattern, const std::vector<std::string>& params)
{
    checkCatalog(key);
    const std::string name(key);
    unsigned long long generation = 0;
    {
        const std::lock_guard lock(g_mutex);
        note(key, pattern);
        expireCache(GetTickCount64());
        generation = g_cacheAt;
        if (const auto found = g_formatted.find(name); found != g_formatted.end() && found->second.params == params)
            return found->second.text;
    }
    if (lookup(key)) {
        std::string out;
        if (gameFormat(key, params, out)) {
            const std::lock_guard lock(g_mutex);
            expireCache(GetTickCount64());
            if (g_cacheAt == generation) g_formatted.insert_or_assign(name, Formatted{params, out});
            return out;
        }
    }
    return textkey::substitute(pattern, params);
}

bool gameFormat(std::string_view key, const std::vector<std::string>& params, std::string& text)
{
    namespace gs = bot::gamestring;
    text.clear();
    if (params.size() > (std::numeric_limits<std::size_t>::max)() / sizeof(std::string)) return false;
    alignas(16) std::byte keyString[sizeof(std::string)]{}, out[sizeof(std::string)]{};
    gs::initialize(keyString);
    if (!gs::assign(keyString, key)) return false;
    const std::size_t bytes = params.size() * sizeof(std::string);
    auto* const data = bytes ? static_cast<std::byte*>(gs::allocate(bytes)) : nullptr;
    if (bytes && !data) {
        gs::destroy(keyString);
        return false;
    }
    for (std::size_t i = 0; i < params.size(); ++i) gs::initialize(data + i * sizeof(std::string));
    bool built = true;
    for (std::size_t i = 0; i < params.size() && built; ++i) built = gs::assign(data + i * sizeof(std::string), params[i]);
    bool done = false;
    if (built) {
        std::byte* const end = data ? data + bytes : nullptr;
        std::byte* const list[3] = {data, end, end};
        if (hooks::translateWith(out, keyString, list)) {
            if (auto read = gs::read(out); read && !read->empty() && *read != key) {
                text = std::move(*read);
                done = true;
            }
            gs::destroy(out);
        }
    }
    for (std::size_t i = 0; i < params.size(); ++i) gs::destroy(data + i * sizeof(std::string));
    if (data) gs::free(data, bytes);
    gs::destroy(keyString);
    return done;
}

std::string Text::resolve() const
{
    return params.empty() ? modtext::text(key, pattern) : modtext::format(key, pattern, params);
}

std::string Text::english() const
{
    return params.empty() ? pattern : textkey::substitute(pattern, params);
}

void remember(std::string_view key, std::string_view english)
{
    const std::lock_guard lock(g_mutex);
    note(key, english);
}

bool writeLangFile(const std::filesystem::path& path, const std::vector<std::pair<std::string, std::string>>& extra,
                   std::size_t& lines, bool& written)
{
    lines = 0;
    written = false;
    std::map<std::string, std::string, std::less<>> all;
    for (std::size_t i = 0; i < catalogSize(); ++i) all.emplace(catalogData()[i].key, catalogData()[i].english);
    for (const auto& [key, english] : extra) all.emplace(key, english);
    {
        const std::lock_guard lock(g_mutex);
        for (const auto& [key, english] : g_known) all.emplace(key, english);
    }
    std::string text =
        "## Tsukuyomi: every key the mod shows, with its English text (written when the mod is injected).\r\n"
        "## Copy the lines you want into texts/<language>.lang of a resource pack and change the text after '='.\r\n"
        "## %s and %1$s are filled in by the game. Rows of a module can also use tsukuyomi.menu.<Module>.<Label>\r\n"
        "## (it wins over tsukuyomi.label.<Label> for that module only).\r\n";
    for (const auto& [key, english] : all) {
        text += textkey::langLine(key, english);
        text += "\r\n";
        ++lines;
    }
    {
        std::ifstream in(path, std::ios::binary);
        if (in) {
            std::ostringstream old;
            old << in.rdbuf();
            if (old.str() == text) return true;
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto temp = path;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        out.close();
        if (!out.good()) return false;
    }
    if (MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) == FALSE) return false;
    written = true;
    return true;
}

}
