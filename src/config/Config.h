#pragma once

#include "core/Json.h"

#include <string>
#include <string_view>
#include <initializer_list>
#include <set>

namespace tsukuyomi {

class Config {
public:
    static Config& instance();

    void load();
    bool save();
    bool saveIfChanged();

    tsukuyomi::Json& section(std::string_view name);

    void pruneUnclaimed();
    static bool ensureBool(tsukuyomi::Json& node, std::string_view key, bool fallback);
    static void keepOnly(tsukuyomi::Json& node, std::initializer_list<std::string_view> keys);

    static void noteWrongType(std::string_view key);
    static int getInt(const tsukuyomi::Json& node, std::string_view key, int fallback);
    static float getFloat(const tsukuyomi::Json& node, std::string_view key, float fallback);
    static bool getBool(const tsukuyomi::Json& node, std::string_view key, bool fallback);

private:
    Config() = default;

    tsukuyomi::Json m_root = tsukuyomi::Json::object();
    std::set<std::string, std::less<>> m_claimed;
    std::set<std::string, std::less<>> m_dropped;
    std::string m_written;
    bool m_unreadable = false;
};

}
