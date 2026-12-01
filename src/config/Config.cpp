#include "config/Config.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "core/Paths.h"
#include "core/Strings.h"

#include <Windows.h>
#include <limits>
#include <fstream>
#include <algorithm>
#include <mutex>
#include <set>

namespace tsukuyomi {

void Config::noteWrongType(std::string_view key)
{
    static std::mutex mutex;
    static std::set<std::string> told;
    {
        const std::lock_guard lock(mutex);
        if (!told.insert(std::string(key)).second) {
            return;
        }
    }
    log().error(L"Config: \"{}\" has the wrong type in Tsukuyomi.json; it is reset to its default", toUtf16(key));
    notice::failOnce("Config.wrongType",
                     L"Config: some values in Tsukuyomi.json have the wrong type (the first one is \""
                         + toUtf16(key) + L"\"); they are reset to their defaults",
                     "Some settings in Tsukuyomi.json have the wrong type and are reset to their defaults");
}

namespace {

void noteUnreadable(const std::wstring& why)
{
    notice::failOnce("Config.unreadable",
                     L"Could not read the config file (" + why + L"). Running with the defaults and NOT saving, so "
                         L"the file is kept as it is (fix or delete it, then inject again)",
                     "Tsukuyomi.json could not be read: running with default settings, and changes are not saved");
}

}

Config& Config::instance()
{
    static Config config;
    return config;
}

void Config::load()
{
    m_root = tsukuyomi::Json::object();
    m_claimed.clear();
    m_dropped.clear();
    m_unreadable = false;

    const auto path = paths::configFile();
    if (path.empty()) {
        log().warn(L"Could not resolve the config path. Using defaults");
        return;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (errno != ENOENT) {
            m_unreadable = true;
            noteUnreadable(L"open failed");
        }
        return;
    }

    try {
        tsukuyomi::Json parsed = tsukuyomi::Json::parse(file);
        if (!parsed.is_object()) {
            m_unreadable = true;
            noteUnreadable(L"not a JSON object");
            return;
        }
        m_root = std::move(parsed);
        m_written = m_root.dump(4);
        log().info(L"Config loaded");
    } catch (const tsukuyomi::Json::exception& error) {
        m_unreadable = true;
        noteUnreadable(toUtf16(error.what()));
    }
}

bool Config::save()
{
    const auto path = paths::configFile();
    if (path.empty() || m_unreadable) {
        return false;
    }

    std::string text = m_root.dump(4);
    wchar_t temp[MAX_PATH]{};
    if (!GetTempFileNameW(path.parent_path().c_str(), L"tsk", 0, temp)) {
        log().error(L"Could not create a temporary config file");
        return false;
    }
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    file << text;
    file.flush();
    file.close();
    if (!file || !MoveFileExW(temp, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp);
        log().error(L"Could not replace the config file");
        return false;
    }
    m_written = std::move(text);
    return true;
}

bool Config::saveIfChanged()
{
    if (m_root.dump(4) == m_written) {
        return false;
    }
    return save();
}

tsukuyomi::Json& Config::section(std::string_view name)
{
    const std::string key(name);
    m_claimed.insert(key);

    const auto it = m_root.find(key);
    if (it != m_root.end() && !it->is_object()) {
        m_unreadable = true;
        notice::failOnce("Config.section." + key,
                         L"Config: section " + toUtf16(key) + L" is not an object; saving is disabled",
                         modtext::Text{"tsukuyomi.notice.configSectionInvalid", "Invalid settings section: %s; changes will not be saved", {key}});
    }
    if (it == m_root.end() || !it->is_object()) {
        m_root[key] = tsukuyomi::Json::object();
    }
    return m_root[key];
}

void Config::pruneUnclaimed()
{
    for (auto it = m_root.begin(); it != m_root.end();) {
        if (m_claimed.contains(it.key())) {
            ++it;
        } else {
            if (m_dropped.insert(it.key()).second) {
                log().info(L"Config: dropped the unknown section \"{}\"", toUtf16(it.key()));
            }
            it = m_root.erase(it);
        }
    }
}

bool Config::ensureBool(tsukuyomi::Json& node, std::string_view key, bool fallback)
{
    const bool value = getBool(node, key, fallback);
    node[std::string(key)] = value;
    return value;
}

void Config::keepOnly(tsukuyomi::Json& node, std::initializer_list<std::string_view> keys)
{
    for (auto it = node.begin(); it != node.end();) {
        if (std::find(keys.begin(), keys.end(), std::string_view(it.key())) != keys.end()) {
            ++it;
        } else {
            it = node.erase(it);
        }
    }
}

int Config::getInt(const tsukuyomi::Json& node, std::string_view key, int fallback)
{
    const auto it = node.find(std::string(key));
    if (it == node.end()) {
        return fallback;
    }
    if (!it->is_number_integer() || *it < Json((std::numeric_limits<int>::min)())
        || *it > Json((std::numeric_limits<int>::max)())) {
        noteWrongType(key);
        return fallback;
    }
    return it->get<int>();
}

float Config::getFloat(const tsukuyomi::Json& node, std::string_view key, float fallback)
{
    const auto it = node.find(std::string(key));
    if (it == node.end()) {
        return fallback;
    }
    if (!it->is_number()) {
        noteWrongType(key);
        return fallback;
    }
    return it->get<float>();
}

bool Config::getBool(const tsukuyomi::Json& node, std::string_view key, bool fallback)
{
    const auto it = node.find(std::string(key));
    if (it == node.end()) {
        return fallback;
    }
    if (!it->is_boolean()) {
        noteWrongType(key);
        return fallback;
    }
    return it->get<bool>();
}

}
