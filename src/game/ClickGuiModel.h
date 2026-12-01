#pragma once

#include "core/Json.h"

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/Menu.h"

namespace tsukuyomi::clickgui {

struct Theme {
    std::string accent;
    std::string panel;
    std::string text;
    int opacity = 94;
    bool rainbow = false;
    int rainbowSpeed = 4;
};

struct Preset {
    const wchar_t* name;
    const char* accent;
    const char* panel;
    const char* text;
    bool rainbow = false;
};
inline constexpr Preset kPresets[] = {
    {L"Violet", "#6a58e0", "#181828", "#ffffff"},
    {L"Ocean", "#2f8fe0", "#101c28", "#ffffff"},
    {L"Emerald", "#2fb37a", "#10201a", "#ffffff"},
    {L"Rose", "#e0588a", "#241420", "#ffffff"},
    {L"Amber", "#e0a030", "#211a10", "#ffffff"},
    {L"Mono", "#9aa0a8", "#18181a", "#ffffff"},
    {L"Rainbow", "#6a58e0", "#181828", "#ffffff", true},
};
inline constexpr int kPresetCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));
int presetFromConfig(const tsukuyomi::Json& value, int fallback);
const char* presetConfigName(int index);

bool parseHexColor(std::wstring_view typed, std::string& out);

const char* categoryOf(std::wstring_view moduleName);
inline constexpr const char* kFavorites = "Favorites";
inline constexpr const char* kCategories[] = {"Movement", "Building", "Inventory", "HUD", "Render", "Misc"};

std::string percentDecode(std::string_view text);

using Translate = std::function<std::string(const std::string& key, const std::string& shared, const std::string& english)>;
const Translate& gameTranslate();

void collectKeys(const std::vector<MenuItem>& tree, std::vector<std::pair<std::string, std::string>>& out);

tsukuyomi::Json serializeModules(const std::vector<MenuItem>& tree, const Translate* translate = nullptr);
tsukuyomi::Json serializeItem(const MenuItem& item, const std::string& path, const Translate* translate = nullptr,
                              const std::string& keyBase = {});
std::string menuKeyBase(std::wstring_view moduleName);
const MenuItem* pageItem(const std::vector<MenuItem>& tree, std::wstring_view module,
                         int tab, std::size_t index, std::string* path = nullptr);
bool splitAction(std::string_view text, std::string& verb, std::string& arg);

const MenuItem* findItem(const std::vector<MenuItem>& tree, std::string_view path);

struct Event {
    char op = 0;
    std::string path;
    std::string arg;
};
bool parseEvent(std::string_view text, Event& out);

bool applyEvent(const MenuItem& item, const Event& event);

}
