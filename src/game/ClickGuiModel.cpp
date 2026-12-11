#include "game/ClickGuiModel.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <string>

#include "core/Strings.h"
#include "core/TextKey.h"

namespace tsukuyomi::clickgui {
namespace {

using json = tsukuyomi::Json;

std::string utf8(const std::wstring& text)
{
    return toUtf8(text);
}

std::string shown(const Translate* translate, const std::string& key, const std::string& shared, const std::string& english)
{
    return translate != nullptr && *translate ? (*translate)(key, shared, english) : english;
}

std::string labelShared(const std::string& label)
{
    return textkey::join("label", {label});
}

std::string choiceShared(const std::string& choice)
{
    return textkey::join("choice", {choice});
}

void collectItem(const MenuItem& item, std::vector<std::pair<std::string, std::string>>& out)
{
    const std::string label = utf8(item.labelText());
    if (!label.empty()) out.emplace_back(labelShared(label), label);
    for (const std::wstring& one : item.choices) {
        const std::string choice = utf8(one);
        out.emplace_back(choiceShared(choice), choice);
    }
    for (const MenuItem& child : item.children) collectItem(child, out);
}

}

std::string menuKeyBase(std::wstring_view moduleName)
{
    return textkey::join("menu", {toUtf8(moduleName)});
}

void collectKeys(const std::vector<MenuItem>& tree, std::vector<std::pair<std::string, std::string>>& out)
{
    out.emplace_back(textkey::join("category", {kFavorites}), kFavorites);
    for (const char* const name : kCategories) out.emplace_back(textkey::join("category", {name}), name);
    for (const MenuItem& tab : tree) {
        const std::string name = utf8(tab.labelText());
        out.emplace_back(textkey::join("module", {name}), name);
        for (const MenuItem& child : tab.children) collectItem(child, out);
    }
}

json serializeItem(const MenuItem& item, const std::string& path, const Translate* translate, const std::string& keyBase)
{
    json row;
    row["id"] = path;
    const std::string label = utf8(item.labelText());
    const std::string key = keyBase.empty() ? std::string{} : keyBase + "." + textkey::part(label);
    row["l"] = keyBase.empty() ? label : shown(translate, key, labelShared(label), label);
    row["a"] = item.isAvailable();
    const auto choiceText = [&](const std::string& choice) {
        return keyBase.empty() ? choice : shown(translate, key + "." + textkey::part(choice), choiceShared(choice), choice);
    };
    switch (item.kind) {
    case MenuItemKind::Submenu: {
        row["k"] = "sub";
        json children = json::array();
        for (std::size_t i = 0; i < item.children.size(); ++i) {
            const MenuItem& child = item.children[i];
            if (child.hidden || child.onPage) continue;
            children.push_back(serializeItem(child, path + "." + std::to_string(i), translate, key));
        }
        row["items"] = std::move(children);
        break;
    }
    case MenuItemKind::Toggle:
        row["k"] = "tgl";
        row["on"] = item.toggleState();
        break;
    case MenuItemKind::Cycle: {
        row["k"] = "cyc";
        row["v"] = choiceText(utf8(item.valueText()));
        if (!item.choices.empty() && item.getChoice && item.setChoice) {
            json list = json::array();
            for (const std::wstring& one : item.choices) list.push_back(choiceText(utf8(one)));
            row["cs"] = std::move(list);
            row["c"] = item.getChoice();
            if (item.choiceSlider) row["sl"] = true;
        }
        break;
    }
    case MenuItemKind::Keybind:
        row["k"] = "key";
        row["v"] = utf8(item.valueText());
        break;
    case MenuItemKind::Number: {
        row["k"] = "num";
        row["n"] = item.getNumber ? item.getNumber() : 0.0f;
        row["int"] = item.numberIsInteger;
        float low = item.numberMin;
        float high = item.numberMax;
        if (item.numberRange) item.numberRange(low, high);
        row["min"] = low;
        row["max"] = high;
        break;
    }
    case MenuItemKind::Text:
        row["k"] = "txt";
        row["v"] = utf8(item.getText ? item.getText() : item.valueText());
        row["color"] = label.ends_with("color") || label.ends_with("Color");
        break;
    case MenuItemKind::Action:
    default:
        row["k"] = item.opensPage ? "page" : "act";
        row["v"] = choiceText(utf8(item.valueText()));
        break;
    }
    return row;
}

const MenuItem* pageItem(const std::vector<MenuItem>& tree, std::wstring_view module,
                         int tab, std::size_t index, std::string* path)
{
    if (path) path->clear();
    for (std::size_t m = 0; m < tree.size(); ++m) {
        if (tree[m].hidden || tree[m].labelText() != module) continue;
        for (std::size_t i = 0; i < tree[m].children.size(); ++i) {
            const auto& item = tree[m].children[i];
            if (!item.onPage || item.hidden || item.pageTab != tab) continue;
            if (index-- != 0) continue;
            if (path) *path = std::to_string(m) + "." + std::to_string(i);
            return &item;
        }
    }
    return nullptr;
}

bool splitAction(std::string_view text, std::string& verb, std::string& arg)
{
    const auto colon = text.find(':');
    verb = text.substr(0, colon);
    arg = colon == std::string_view::npos ? std::string_view{} : text.substr(colon + 1);
    return !verb.empty();
}

int presetFromConfig(const tsukuyomi::Json& value, int fallback)
{
    if (!value.is_string()) return fallback;
    const std::string name = value.get<std::string>();
    for (int i = 0; i < kPresetCount; ++i) {
        if (toUtf8(kPresets[i].name) == name) return i;
    }
    return name == "Custom" ? kPresetCount : fallback;
}

const char* presetConfigName(int index)
{
    static const auto names = [] {
        std::vector<std::string> out;
        for (const Preset& preset : kPresets) out.push_back(toUtf8(preset.name));
        return out;
    }();
    return index >= 0 && index < kPresetCount ? names[static_cast<std::size_t>(index)].c_str() : "Custom";
}

bool parseHexColor(std::wstring_view typed, std::string& out)
{
    while (!typed.empty() && typed.front() == L' ') typed.remove_prefix(1);
    while (!typed.empty() && typed.back() == L' ') typed.remove_suffix(1);
    if (!typed.empty() && typed.front() == L'#') typed.remove_prefix(1);
    if (typed.size() != 3 && typed.size() != 6) return false;
    std::string digits;
    for (const wchar_t c : typed) {
        if (c >= L'0' && c <= L'9') {
            digits += static_cast<char>(c);
        } else if (c >= L'a' && c <= L'f') {
            digits += static_cast<char>(c);
        } else if (c >= L'A' && c <= L'F') {
            digits += static_cast<char>(c - L'A' + L'a');
        } else {
            return false;
        }
    }
    if (digits.size() == 3) {
        digits = {digits[0], digits[0], digits[1], digits[1], digits[2], digits[2]};
    }
    out = "#" + digits;
    return true;
}

constexpr std::wstring_view kHudEditor = L"HUDEditor";

const char* categoryOf(std::wstring_view name)
{
    struct Row {
        const wchar_t* module;
        const char* category;
    };
    static constexpr Row kRows[] = {
        {L"FreeCamera", "Movement"}, {L"CreativeNoClip", "Movement"}, {L"ToggleSneakSprint", "Movement"},
        {L"AngleSnap", "Movement"}, {L"Zoom", "Movement"},
        {L"FastBlockPlacement", "Building"}, {L"FastBlockBreak", "Building"}, {L"FlexiblePlacement", "Building"},
        {L"Scaffold", "Building"}, {L"Schematica", "Building"}, {L"IgnoreBlock", "Building"}, {L"WorldEdit", "Building"}, {L"DebugStick", "Building"},
        {L"AutoTool", "Building"}, {L"NoBlockAnimation", "Building"}, {L"MobileReach", "Building"}, {L"FullBlockHitbox", "Building"},
        {L"AirPlace", "Building"},
        {L"FastInventory", "Inventory"}, {L"FastUseItem", "Inventory"}, {L"HandRestock", "Inventory"}, {L"ContainerRestock", "Inventory"},
        {L"ItemScroller", "Inventory"}, {L"TradeUnlock", "Inventory"}, {L"OffhandSwap", "Inventory"}, {L"ShulkerPreview", "Inventory"}, {L"BeehiveTooltip", "Inventory"}, {L"JEI", "Inventory"},
        {L"InventoryHUD", "Inventory"},
        {L"HUDEditor", "HUD"}, {L"ArmorHUD", "HUD"}, {L"LookInfo", "HUD"}, {L"EffectTimer", "HUD"}, {L"JavaUI", "HUD"}, {L"MiniMap", "HUD"},
        {L"LocatorBar", "HUD"}, {L"Waypoints", "HUD"}, {L"AppleSkin", "HUD"}, {L"DeathLogger", "HUD"},
        {L"Fullbright", "Render"}, {L"NoRender", "Render"}, {L"OverworldSky", "Render"},
        {L"LightOverlay", "Render"}, {L"RedstoneSignal", "Render"}, {L"LiquidView", "Render"}, {L"BlockHighlight", "Render"}, {L"ShowInvisible", "Render"}, {L"NameTags", "Render"}, {L"AntiEffect", "Render"},
        {L"NoIdleScreen", "Render"}, {L"BlockOverlay", "Render"}, {L"BlockEntityOptimizer", "Render"}, {L"ForceUnicodeFont", "Render"},
    };
    for (const Row& row : kRows) {
        if (name == row.module) return row.category;
    }
    return "Misc";
}

std::string percentDecode(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    const auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() + 0 && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0) {
            out += static_cast<char>(hex(text[i + 1]) * 16 + hex(text[i + 2]));
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

tsukuyomi::Json serializeModules(const std::vector<MenuItem>& tree, const Translate* translate)
{
    json cats = json::array();
    const auto categoryRow = [&](const char* name) {
        return json{{"name", name}, {"t", shown(translate, textkey::join("category", {name}), {}, name)}, {"mods", json::array()}};
    };
    cats.push_back(categoryRow(kFavorites));
    for (const char* const name : kCategories) {
        cats.push_back(categoryRow(name));
    }
    for (std::size_t i = 0; i < tree.size(); ++i) {
        const MenuItem& tab = tree[i];
        if (tab.hidden && tab.clickGuiPage.empty()) continue;
        const std::wstring label = tab.labelText();
        const std::string path = std::to_string(i);
        json mod;
        mod["id"] = path;
        mod["name"] = utf8(label);
        mod["t"] = shown(translate, textkey::join("module", {toUtf8(label)}), {}, toUtf8(label));
        const std::string keyBase = menuKeyBase(label);
        const bool opensPage = !tab.clickGuiPage.empty();
        mod["on"] = opensPage ? false : tab.toggleState();
        mod["a"] = tab.isAvailable() && (!opensPage || tab.toggleState());
        if (opensPage) mod["page"] = tab.clickGuiPage;
        mod["tid"] = "";
        const bool opensEditor = label == kHudEditor;
        if (opensEditor) mod["open"] = true;
        json items = json::array();
        if (!opensPage && (label == L"Waypoints" || label == L"BlockHighlight")) {
            items.push_back({{"id", path + ".page"}, {"k", "page"},
                             {"l", shown(translate, keyBase + ".Menu", labelShared("Menu"), "Menu")}, {"a", true}, {"v", ""}});
        }
        for (std::size_t c = 0; c < tab.children.size(); ++c) {
            if (opensPage) break;
            const MenuItem& child = tab.children[c];
            if (child.hidden) continue;
            const std::string childPath = path + "." + std::to_string(c);
            if (child.kind == MenuItemKind::Toggle && !child.onPage && child.labelText() == L"Enabled") {
                mod["tid"] = childPath;
                continue;
            }
            if (child.onPage) continue;
            if (opensEditor && child.kind != MenuItemKind::Keybind) continue;
            items.push_back(serializeItem(child, childPath, translate, keyBase));
        }
        mod["items"] = std::move(items);
        if (tab.isFavorite && tab.isFavorite()) cats[0]["mods"].push_back(mod);
        const char* const category = categoryOf(label);
        for (auto& cat : cats) {
            if (cat["name"] == category) {
                cat["mods"].push_back(std::move(mod));
                break;
            }
        }
    }
    return cats;
}

const MenuItem* findItem(const std::vector<MenuItem>& tree, std::string_view path)
{
    const std::vector<MenuItem>* level = &tree;
    const MenuItem* found = nullptr;
    while (!path.empty()) {
        const std::size_t dot = path.find('.');
        const std::string_view part = path.substr(0, dot);
        std::size_t index = 0;
        const auto parsed = std::from_chars(part.data(), part.data() + part.size(), index);
        if (parsed.ec != std::errc{} || parsed.ptr != part.data() + part.size() || index >= level->size()) {
            return nullptr;
        }
        found = &(*level)[index];
        level = &found->children;
        path = (dot == std::string_view::npos) ? std::string_view{} : path.substr(dot + 1);
    }
    return found;
}

bool parseEvent(std::string_view text, Event& out)
{
    if (text.size() < 2 || text[1] != ':') return false;
    Event event;
    event.op = text[0];
    text.remove_prefix(2);
    const std::size_t colon = text.find(':');
    event.path = std::string(text.substr(0, colon));
    if (colon != std::string_view::npos) event.arg = std::string(text.substr(colon + 1));
    out = std::move(event);
    return true;
}

bool applyEvent(const MenuItem& item, const Event& event)
{
    if (!item.isAvailable()) return false;
    switch (event.op) {
    case 'a':
        if (!item.activate) return false;
        item.activate();
        return true;
    case 'n': {
        if (!item.setNumber) return false;
        char* end = nullptr;
        const float value = std::strtof(event.arg.c_str(), &end);
        if (end == event.arg.c_str()) return false;
        item.setNumber(value);
        return true;
    }
    case 'c': {
        if (!item.setChoice) return false;
        int value = 0;
        const auto parsed = std::from_chars(event.arg.data(), event.arg.data() + event.arg.size(), value);
        if (parsed.ec != std::errc{} || value < 0 || static_cast<std::size_t>(value) >= item.choices.size()) {
            return false;
        }
        item.setChoice(value);
        return true;
    }
    case 'k': {
        if (!item.setKeys) return false;
        std::vector<int> keys;
        std::string_view rest = event.arg;
        while (!rest.empty()) {
            const std::size_t comma = rest.find(',');
            const std::string_view part = rest.substr(0, comma);
            int key = 0;
            const auto parsed = std::from_chars(part.data(), part.data() + part.size(), key);
            if (parsed.ec != std::errc{} || key <= 0 || key > 255) return false;
            if (std::find(keys.begin(), keys.end(), key) == keys.end()) keys.push_back(key);
            rest = (comma == std::string_view::npos) ? std::string_view{} : rest.substr(comma + 1);
        }
        item.setKeys(std::move(keys));
        return true;
    }
    case 'K':
        if (!item.setKeys) return false;
        item.setKeys(item.defaultKeys);
        return true;
    case 't':
        if (!item.setText) return false;
        item.setText(toUtf16(percentDecode(event.arg)));
        return true;
    default:
        return false;
    }
}

}
