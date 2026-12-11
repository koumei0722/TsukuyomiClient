#include "game/UiProbeInternal.h"
#include "game/OreUiScript.h"

#include "core/Strings.h"
#include "core/TextKey.h"
#include "game/ModTextDisplay.h"

#include <string>

namespace tsukuyomi::uiprobe {

constexpr char kKeyRowIdFormat[] = "tk.g%d";

constexpr char kChoiceSuffix = 'o';

std::vector<MenuItem> g_ownMenuTree;

OwnItem g_ownItems[kMaxOwnItems]{};

std::atomic<size_t> g_ownItemCount{0};

MenuItem* ownMenuItem(int index)
{
    if (index < 0 || static_cast<size_t>(index) >= g_ownItemCount.load()) {
        return nullptr;
    }
    const OwnItem& item = g_ownItems[static_cast<size_t>(index)];
    if (item.module < 0 || static_cast<size_t>(item.module) >= g_ownMenuTree.size()) {
        return nullptr;
    }
    MenuItem& tab = g_ownMenuTree[static_cast<size_t>(item.module)];
    if (item.child < 0 || static_cast<size_t>(item.child) >= tab.children.size()) {
        return nullptr;
    }
    return &tab.children[static_cast<size_t>(item.child)];
}

void copyAscii(char* dest, size_t cap, const wchar_t* text)
{
    size_t n = 0;
    if (text != nullptr) {
        for (size_t at = 0; text[at] != L'\0' && n + 1 < cap; ++at) {
            const wchar_t ch = text[at];
            if (ch == static_cast<wchar_t>(0x00A7)) {
                if (n + 3 > cap) {
                    break;
                }
                dest[n++] = static_cast<char>(0xC2);
                dest[n++] = static_cast<char>(0xA7);
                continue;
            }
            dest[n++] = (ch >= 0x20 && ch < 0x7F) ? static_cast<char>(ch) : '?';
        }
    }
    dest[n] = '\0';
}

std::atomic<int> g_captureItem{-1};

std::string ownRowPrefix(const char* id)
{
    const char* const dot = std::strrchr(id, '.');
    return (dot == nullptr) ? std::string(id) : std::string(id, dot);
}

int ownCaptureStateOf(int index)
{
    const size_t count = g_ownItemCount.load();
    if (index < 0 || static_cast<size_t>(index) >= count) {
        return -1;
    }
    const std::string want = ownRowPrefix(g_ownItems[index].id) + ".captureState";
    for (size_t i = 0; i < count && i < kMaxOwnItems; ++i) {
        if (want == g_ownItems[i].id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool ownItemValue(int index)
{
    if (index >= 0 && static_cast<size_t>(index) < kMaxOwnItems) {
        const char* const id = g_ownItems[index].id;
        const size_t len = std::strlen(id);
        constexpr size_t kTail = sizeof(".captureState") - 1;
        if (len > kTail && std::strcmp(id + len - kTail, ".captureState") == 0) {
            const int capturing = g_captureItem.load();
            if (capturing < 0 || static_cast<size_t>(capturing) >= kMaxOwnItems) {
                return false;
            }
            return ownRowPrefix(g_ownItems[capturing].id) == ownRowPrefix(id);
        }
    }
    const MenuItem* const item = ownMenuItem(index);
    return (item != nullptr && item->isOn) ? item->isOn() : false;
}

int ownTabOf(int index)
{
    const size_t count = g_ownItemCount.load();
    if (index < 0 || static_cast<size_t>(index) >= count || static_cast<size_t>(index) >= kMaxOwnItems) {
        return -1;
    }
    const int module = g_ownItems[index].module;
    for (size_t i = 0; i < count && i < kMaxOwnItems; ++i) {
        if (g_ownItems[i].module == module && g_ownItems[i].child == -1) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const unsigned char* ownItemComponent(int index)
{
    if (index < 0 || static_cast<size_t>(index) >= g_ownItemCount.load()
        || static_cast<size_t>(index) >= kMaxOwnItems) {
        return nullptr;
    }
    return static_cast<const unsigned char*>(g_ownItems[index].comp);
}

void requestOwnPublishAllTabs()
{
    const size_t count = g_ownItemCount.load();
    for (size_t i = 0; i < count && i < kMaxOwnItems; ++i) {
        if (g_ownItems[i].type == kCompTypeGroupInfo && g_ownItems[i].child < 0) {
            requestOwnPublish(static_cast<int>(i));
        }
    }
}

void requestOwnPublishSiblings(int index)
{
    const size_t count = g_ownItemCount.load();
    if (index < 0 || static_cast<size_t>(index) >= count) {
        return;
    }
    const int module = g_ownItems[index].module;
    if (module < 0) {
        return;
    }
    for (size_t i = 0; i < count && i < kMaxOwnItems; ++i) {
        if (g_ownItems[i].module == module && static_cast<int>(i) != index) {
            requestOwnPublish(static_cast<int>(i));
        }
    }
}

int findOwnItemByComp(const void* comp)
{
    if (comp == nullptr) {
        return -1;
    }
    const size_t count = g_ownItemCount.load();
    for (size_t i = 0; i < count && i < kMaxOwnItems; ++i) {
        if (g_ownItems[i].comp == comp) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool ownKeyRowIsDefault(int index)
{
    if (index < 0 || static_cast<size_t>(index) >= g_ownItemCount.load()) {
        return false;
    }
    const char* const id = g_ownItems[index].id;
    const size_t length = std::strlen(id);
    constexpr size_t kTail = sizeof(".reset") - 1;
    if (length <= kTail || std::strcmp(id + length - kTail, ".reset") != 0) {
        return false;
    }
    const MenuItem* const item = ownMenuItem(index);
    if (item == nullptr || !item->getKeys) {
        return false;
    }
    std::vector<int> now = item->getKeys();
    std::vector<int> want = item->defaultKeys;
    std::sort(now.begin(), now.end());
    std::sort(want.begin(), want.end());
    return now == want;
}

bool refreshOwnPage();

MenuItem* schematicaRowOf(int want, size_t index)
{
    buildOwnItems();
    MenuItem* tab = nullptr;
    for (MenuItem& one : g_ownMenuTree) {
        if (one.labelText() == (want >= 100 ? L"Waypoints" : L"Schematica")) {
            tab = &one;
            break;
        }
    }
    if (tab == nullptr) {
        return nullptr;
    }
    size_t seen = 0;
    for (MenuItem& child : tab->children) {
        if (!child.onPage) {
            continue;
        }
        if (child.hidden) {
            continue;
        }
        if (child.pageTab != want) {
            continue;
        }
        if (seen++ == index) {
            return &child;
        }
    }
    return nullptr;
}

MenuItem* schematicaRow(size_t index)
{
    if (index >= kMaxPageRows) {
        return nullptr;
    }
    const int tab = g_pgRowMenuTab[index];
    const int at = g_pgRowMenuIdx[index];
    if (tab < 0 || at < 0) {
        return nullptr;
    }
    return schematicaRowOf(tab, static_cast<size_t>(at));
}

std::string pageItemLabel(int tab, const MenuItem& item)
{
    const std::string label = toUtf8(item.labelText());
    const auto module = tab == Waypoints::kPageTab ? "Waypoints" : "Schematica";
    return modtext::textOr(textkey::join("menu", {module, label}), textkey::join("label", {label}), label);
}

std::string pageItemValue(int tab, const MenuItem& item)
{
    const std::wstring value = item.valueText();
    if (value.empty()) return {};
    const std::string english = toUtf8(value);
    if (std::find(item.choices.begin(), item.choices.end(), value) == item.choices.end()) return english;
    const auto module = tab == Waypoints::kPageTab ? "Waypoints" : "Schematica";
    return modtext::textOr(textkey::join("menu", {module, toUtf8(item.labelText()), english}),
                           textkey::join("choice", {english}), english);
}

bool schematicaRowTextOf(int tab, size_t index, char* out, size_t cap)
{
    if (out == nullptr || cap == 0) return false;
    out[0] = 0;
    const MenuItem* const child = schematicaRowOf(tab, index);
    if (child == nullptr) return false;
    const auto label = pageItemLabel(tab, *child);
    const auto value = pageItemValue(tab, *child);
    if (!value.empty()) {
        copyUtf8(out, cap, modtext::format("tsukuyomi.page.schematica.itemValue", "%s: %s", {label, value}));
    } else if (child->kind == MenuItemKind::Toggle) {
        copyUtf8(out, cap, child->toggleState()
            ? modtext::format("tsukuyomi.page.schematica.itemOn", "%s: ON", {label})
            : modtext::format("tsukuyomi.page.schematica.itemOff", "%s: OFF", {label}));
    } else {
        copyUtf8(out, cap, label);
    }
    return true;
}

bool schematicaRowTextEnglish(size_t index, char* out, size_t cap)
{
    if (out == nullptr || cap == 0) return false;
    out[0] = 0;
    const MenuItem* const item = schematicaRow(index);
    if (item == nullptr) return false;
    std::wstring text = item->labelText();
    const auto value = item->valueText();
    if (!value.empty()) text += L": " + value;
    else if (item->kind == MenuItemKind::Toggle) text += item->toggleState() ? L": ON" : L": OFF";
    copyAscii(out, cap, text.c_str());
    return true;
}

bool ownItemAvailable(int index)
{
    const MenuItem* const item = ownMenuItem(index);
    return (item == nullptr) ? true : item->isAvailable();
}

float ownItemNumber(int index)
{
    const MenuItem* const item = ownMenuItem(index);
    return (item != nullptr && item->getNumber) ? item->getNumber() : 0.0f;
}

bool ownItemNumberRange(int index, float& min, float& max)
{
    const MenuItem* const item = ownMenuItem(index);
    if (item != nullptr && item->numberRange) return item->numberRange(min, max);
    if (item == nullptr || item->numberMin >= item->numberMax) {
        return false;
    }
    min = item->numberMin;
    max = item->numberMax;
    return true;
}

float ownItemNumberScale(int index)
{
    float min = 0.0f;
    float max = 0.0f;
    if (!ownItemNumberRange(index, min, max) || max <= min) {
        return 1.0f;
    }
    if (const MenuItem* const item = ownMenuItem(index);
        item != nullptr && item->numberIsInteger) {
        return 1.0f;
    }
    constexpr int kWantSteps = 24;
    constexpr float kCandidates[] = {1.0f, 10.0f, 100.0f, 1000.0f, 2.0f,  4.0f,
                                     8.0f, 16.0f, 32.0f,  64.0f,   128.0f};
    const auto isWhole = [](float value) {
        return std::fabs(value - std::round(value)) < 1e-4f;
    };
    for (const float scale : kCandidates) {
        if (!isWhole(min * scale) || !isWhole(max * scale)) {
            continue;
        }
        if ((max - min) * scale >= static_cast<float>(kWantSteps)) {
            return scale;
        }
    }
    return 100.0f;
}

std::atomic<std::uint64_t> g_ownNumberRequest[kMaxOwnItems];

void ownItemSetNumber(int index, float value)
{
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    if (index >= 0 && static_cast<size_t>(index) < kMaxOwnItems)
        g_ownNumberRequest[index].store((1ULL << 32) | bits);
}

void ownItemRequestToggle(int index) { g_ownToggleRequest.store(index); }

bool ownItemText(int index, char* out, size_t cap)
{
    if (out == nullptr || cap == 0) {
        return false;
    }
    out[0] = '\0';
    const MenuItem* const item = ownMenuItem(index);
    if (item == nullptr || !item->getText) {
        return false;
    }
    copyAscii(out, cap, item->getText().c_str());
    return true;
}

std::atomic<int> g_ownTextRequest{-1};

char g_ownTextValue[kOwnTextMax]{};

std::mutex g_ownTextValueMutex;

void ownItemSetText(int index, const char* text, size_t length)
{
    if (length > kOwnTextMax - 1) {
        length = kOwnTextMax - 1;
    }
    {
        const std::lock_guard<std::mutex> lock(g_ownTextValueMutex);
        std::memcpy(g_ownTextValue, text, length);
        g_ownTextValue[length] = '\0';
        g_ownTextRequest.store(index);
    }
}

int ownItemChoice(int index)
{
    const MenuItem* const item = ownMenuItem(index);
    return (item != nullptr && item->getChoice) ? item->getChoice() : 0;
}

std::atomic<std::uint64_t> g_ownChoiceRequest[kMaxOwnItems];

void ownItemSetChoice(int index, int at)
{
    if (index >= 0 && static_cast<size_t>(index) < kMaxOwnItems)
        g_ownChoiceRequest[index].store((1ULL << 32) | static_cast<std::uint32_t>(at));
}

void formatOwnValueText(char* dest, size_t cap, int index)
{
    const MenuItem* const item = ownMenuItem(index);
    if (item == nullptr) {
        copyAscii(dest, cap, L"-");
        return;
    }
    if (item->kind == MenuItemKind::Keybind && item->getKeys) {
        copyAscii(dest, cap, keys::comboName(item->getKeys()).c_str());
        return;
    }
    const std::wstring text = item->valueText();
    copyAscii(dest, cap, text.empty() ? L"-" : text.c_str());
}

namespace {

const char* shownOwnText(size_t index, const std::wstring* choice = nullptr)
{
    thread_local std::string shown;
    const OwnItem& item = g_ownItems[index];
    const MenuItem* const tab = (item.module >= 0 && static_cast<size_t>(item.module) < g_ownMenuTree.size())
                                    ? &g_ownMenuTree[static_cast<size_t>(item.module)]
                                    : nullptr;
    const MenuItem* const row = (tab != nullptr && item.child >= 0 && static_cast<size_t>(item.child) < tab->children.size())
                                    ? &tab->children[static_cast<size_t>(item.child)]
                                    : nullptr;
    const std::string label = row != nullptr ? toUtf8(row->labelText()) : std::string(item.text);
    if (choice == nullptr && std::strncmp(item.nameKey, "tk.kh", 5) == 0) {
        shown = modtext::text("tsukuyomi.page.settings.keys", "Keys");
    } else if (choice == nullptr && customguiscale::isCustomComponentId(item.id)) {
        shown = modtext::text("tsukuyomi.page.settings.customScale", "Custom scale");
    } else if (choice != nullptr) {
        const std::string english = toUtf8(*choice);
        const std::string key = tab != nullptr ? textkey::join("menu", {toUtf8(tab->labelText()), label, english}) : std::string{};
        shown = modtext::textOr(key, textkey::join("choice", {english}), english);
    } else if (item.child == -1 && tab != nullptr) {
        const std::string english = toUtf8(tab->labelText());
        shown = modtext::textOr(textkey::join("module", {english}), {}, english);
    } else {
        const std::string key = (tab != nullptr && row != nullptr) ? textkey::join("menu", {toUtf8(tab->labelText()), label}) : std::string{};
        shown = modtext::textOr(key, textkey::join("label", {label}), label);
    }
    return shown.c_str();
}

}

const char* ownSettingsText(const char* key)
{
    if (key == nullptr || key[0] != 't' || key[1] != 'k' || key[2] != '.') {
        return nullptr;
    }
    const size_t count = g_ownItemCount.load();
    for (size_t i = 0; i < count && i < kMaxOwnItems; ++i) {
        if (std::strcmp(g_ownItems[i].nameKey, key) != 0) {
            continue;
        }
        markItemResolved(static_cast<int>(i));
        return shownOwnText(i);
    }
    const size_t length = std::strlen(key);

    for (size_t at = length; at >= 2; --at) {
        if (key[at - 1] != kChoiceSuffix) {
            continue;
        }
        bool digits = (at < length);
        for (size_t d = at; d < length && digits; ++d) {
            digits = (key[d] >= '0' && key[d] <= '9');
        }
        if (!digits) {
            continue;
        }
        char base[kOwnItemIdMax]{};
        if (at - 1 >= sizeof(base)) {
            break;
        }
        std::memcpy(base, key, at - 1);
        base[at - 1] = '\0';
        const int which = std::atoi(key + at);
        for (size_t i = 0; i < count && i < kMaxOwnItems; ++i) {
            if (g_ownItems[i].type != 3 || std::strcmp(g_ownItems[i].id, base) != 0) {
                continue;
            }
            const MenuItem* const source = ownMenuItem(static_cast<int>(i));
            if (source == nullptr || which < 0
                || static_cast<size_t>(which) >= source->choices.size()) {
                return nullptr;
            }
            return shownOwnText(i, &source->choices[static_cast<size_t>(which)]);
        }
    }

    if (length < 2 || key[length - 1] != kKeyValueSuffix) {
        return nullptr;
    }
    char base[kOwnItemIdMax]{};
    if (length - 1 >= sizeof(base)) {
        return nullptr;
    }
    std::memcpy(base, key, length - 1);
    base[length - 1] = '\0';
    for (size_t i = 0; i < count && i < kMaxOwnItems; ++i) {
        if (g_ownItems[i].type == 5 && std::strcmp(g_ownItems[i].nameKey, base) == 0) {
            static char text[kOwnItemTextMax]{};
            formatOwnValueText(text, sizeof(text), static_cast<int>(i));
            return text;
        }
    }
    return nullptr;
}

int g_keyRowCount = 0;

bool useOwnKeyGroups()
{
    return oreuiscript::keyGroupsReady() && oreui::ownGroupIdCount() > 0;
}

int ownKeyGroupIndex(const char* id)
{
    if (id == nullptr || id[0] == '\0') {
        return -1;
    }
    const int count = oreui::ownGroupIdCount();
    for (int i = 0; i < count; ++i) {
        const char* const mine = oreui::ownGroupId(i);
        if (mine != nullptr && std::strcmp(mine, id) == 0) {
            return i;
        }
    }
    return -1;
}

void buildOwnItems()
{
    if (g_ownItemCount.load() != 0) {
        return;
    }
    g_ownMenuTree = sortedMenuItems();
    size_t count = 0;
    const auto skipKeyRowNumber = [](const MenuItem& child) {
        if (!child.onPage && child.kind == MenuItemKind::Keybind) {
            ++g_keyRowCount;
        }
    };
    for (size_t i = 0; i < g_ownMenuTree.size() && count < kMaxOwnItems; ++i) {
        MenuItem& tabSource = g_ownMenuTree[i];
        if (tabSource.hidden) {
            for (const MenuItem& child : tabSource.children) {
                skipKeyRowNumber(child);
            }
            continue;
        }
        OwnItem& tab = g_ownItems[count];
        std::snprintf(tab.id, sizeof(tab.id), "tk.m%zu", i);
        std::snprintf(tab.nameKey, sizeof(tab.nameKey), "%s", tab.id);
        copyAscii(tab.text, sizeof(tab.text), tabSource.labelText().c_str());
        tab.type = kCompTypeGroupInfo;
        tab.module = static_cast<int>(i);
        tab.child = -1;
        tab.comp = nullptr;
        ++count;
        for (size_t c = 0; c < tabSource.children.size() && count < kMaxOwnItems; ++c) {
            const MenuItem& child = tabSource.children[c];
            if (child.onPage) {
                continue;
            }
            if (child.hidden) {
                skipKeyRowNumber(child);
                continue;
            }
            if (child.kind == MenuItemKind::Keybind && !useOwnKeyGroups()) {
                notice::failOnce("UiProbe.keyGroupsUnavailable",
                                 L"UiProbe: the settings key rows require the Ore UI script hook and key group IDs.",
                                 "Key rows are unavailable in the Tsukuyomi settings (use /tk set to change keys).");
                skipKeyRowNumber(child);
                continue;
            }
            unsigned char type = 0xFF;
            switch (child.kind) {
            case MenuItemKind::Toggle:
                type = 0;
                break;
            case MenuItemKind::Keybind:
                type = 5;
                break;
            case MenuItemKind::Cycle:
                type = (child.choices.size() >= 2 && child.getChoice && child.setChoice) ? 3 : 5;
                if (child.choices.size() == 1) {
                    static std::atomic<bool> told{false};
                    if (!told.exchange(true)) {
                        log().warn(L"UiProbe: a choice has only one option - showing it as a "
                                   L"button instead");
                    }
                }
                break;
            case MenuItemKind::Number:
                type = 2;
                break;
            case MenuItemKind::Text:
                if (!child.getText || !child.setText) {
                    continue;
                }
                type = 4;
                break;
            case MenuItemKind::Action:
                if (!child.opensPage && !child.activate) {
                    continue;
                }
                type = 5;
                break;
            default:
                continue;
            }
            if (child.kind == MenuItemKind::Keybind && count + 6 <= kMaxOwnItems) {
                const int rowNo = g_keyRowCount++;
                char rowId[kOwnItemIdMax]{};
                std::snprintf(rowId, sizeof(rowId), kKeyRowIdFormat, rowNo);

                bool already = false;
                for (size_t k = 0; k < count && !already; ++k) {
                    already = (g_ownItems[k].child == 9999
                               && g_ownItems[k].module == static_cast<int>(i));
                }
                const char* const groupId = oreui::ownGroupId(static_cast<int>(i));
                if (groupId == nullptr) {
                    static std::atomic<bool> told{false};
                    if (!told.exchange(true)) {
                        {
                            static std::atomic_bool nbTold{false};
                            if (!nbTold.exchange(true)) notice::failOnce("UiProbe.NotEnoughKeysForTheKeyRowContainer", std::format(L"UiProbe: not enough keys for the key-row container "
                                   L"({} available, {} modules). Raise kOwnIds in "
                                   L"OreUiPatch.cpp",
                                   oreui::ownGroupIdCount(),
                                   g_ownMenuTree.size()), "Settings rows are incomplete: not enough key-row containers");
                        }
                    }
                }
                if (!already && groupId != nullptr) {
                    OwnItem& holder = g_ownItems[count++];
                    std::snprintf(holder.id, sizeof(holder.id), "%s", groupId);
                    std::snprintf(holder.nameKey, sizeof(holder.nameKey), "tk.kh%zu", i);
                    copyAscii(holder.text, sizeof(holder.text), L"Keys");
                    holder.type = kCompTypeGroupInfo;
                    holder.module = static_cast<int>(i);
                    holder.child = 9999;
                    holder.comp = nullptr;
                }
                const std::wstring rowName = child.labelText();
                OwnItem& keyRow = g_ownItems[count++];
                std::snprintf(keyRow.id, sizeof(keyRow.id), "%s", rowId);
                std::snprintf(keyRow.nameKey, sizeof(keyRow.nameKey), "%s", rowId);
                copyAscii(keyRow.text, sizeof(keyRow.text), rowName.c_str());
                keyRow.type = kCompTypeGroupInfo;
                keyRow.module = static_cast<int>(i);
                keyRow.child = static_cast<int>(c);
                keyRow.comp = nullptr;

                const struct {
                    const char* suffix;
                    unsigned char type;
                } kParts[] = {{".bind", 5}, {".reset", 5}, {".captureState", 0}};
                for (const auto& part : kParts) {
                    OwnItem& one = g_ownItems[count++];
                    std::snprintf(one.id, sizeof(one.id), "%s%s", rowId, part.suffix);
                    std::snprintf(one.nameKey, sizeof(one.nameKey), "%s", one.id);
                    copyAscii(one.text, sizeof(one.text), rowName.c_str());
                    one.type = part.type;
                    one.module = static_cast<int>(i);
                    one.child = static_cast<int>(c);
                    one.comp = nullptr;
                }
                continue;
            }
            OwnItem& row = g_ownItems[count];
            std::snprintf(row.id, sizeof(row.id), "tk.m%zu.%zu", i, c);
            std::snprintf(row.nameKey, sizeof(row.nameKey), "tk.m%zu.%zu", i, c);
            copyAscii(row.text, sizeof(row.text), child.labelText().c_str());
            row.type = type;
            row.module = static_cast<int>(i);
            row.child = static_cast<int>(c);
            row.comp = nullptr;
            ++count;
        }
    }
    if (customguiscale::active() && count < kMaxOwnItems) {
        const int parent = static_cast<int>(g_ownMenuTree.size());
        MenuItem holder;
        holder.hidden = true;
        holder.children.push_back(customguiscale::sliderItem());
        holder.children.push_back(customguiscale::sliderItem());
        g_ownMenuTree.push_back(std::move(holder));
        for (int which = 0; which < 2 && count < kMaxOwnItems; ++which) {
            OwnItem& row = g_ownItems[count];
            std::snprintf(row.id, sizeof(row.id), "%s", customguiscale::kSliderIds[which]);
            std::snprintf(row.nameKey, sizeof(row.nameKey), "%s", row.id);
            copyAscii(row.text, sizeof(row.text), L"Custom scale");
            row.type = 2;
            row.module = parent;
            row.child = which;
            row.comp = nullptr;
            g_guiScaleSliders[which].store(static_cast<int>(count));
            ++count;
        }
    }
    g_ownItemCount.store(count);

    static std::atomic<bool> told{false};
    if (!told.exchange(true)) {
        log().info(L"UiProbe: built {} own item(s) (limit {})", count, kMaxOwnItems);
    }
    if (count >= kMaxOwnItems) {
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true)) {
            {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) notice::failOnce("UiProbe.OwnItemsHitTheLimitTheTreeIs", std::format(L"UiProbe: own items hit the limit ({}) - the tree is cut short",
                       kMaxOwnItems), "Settings rows are incomplete: the item limit was reached");
            }
        }
    }
}

int findOwnItem(const char* id)
{
    const size_t count = g_ownItemCount.load();
    for (size_t i = 0; i < count && i < kMaxOwnItems; ++i) {
        if (std::strcmp(g_ownItems[i].id, id) == 0) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

}
