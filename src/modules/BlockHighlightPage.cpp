#include "modules/BlockHighlight.h"
#include "game/ModTextDisplay.h"

#include "core/Strings.h"
#include "game/WaypointLogic.h"

#include <Windows.h>

#include <algorithm>
#include <charconv>
#include <format>
#include <mutex>

namespace tsukuyomi {

namespace {

using json = tsukuyomi::Json;

std::string tr(std::string_view id, std::string_view english, const std::vector<std::string>& params = {})
{
    return modtext::display("tsukuyomi.page.blockHighlight." + std::string(id), english, params);
}

json button(std::string label, std::string action, bool selected = false, const char* color = "")
{
    return {{"l", std::move(label)}, {"x", std::move(action)}, {"sel", selected}, {"c", color}};
}

json array(std::initializer_list<json> items)
{
    json out = json::array();
    for (const json& one : items) out.push_back(one);
    return out;
}

std::string shortName(const std::string& id)
{
    return id.starts_with("minecraft:") ? id.substr(10) : id;
}

json swatches(const std::string& actionPrefix, bool rainbow, std::uint32_t rgb)
{
    std::size_t count = 0;
    const auto* colors = waypoints::palette(count);
    json items = json::array();
    for (std::size_t i = 0; i < count; ++i) {
        items.push_back({{"c", waypoints::formatColor(colors[i].rgb)},
                         {"l", modtext::text(colors[i].colorKey, colors[i].name)},
                         {"x", actionPrefix + std::to_string(i)},
                         {"sel", !rainbow && (colors[i].rgb & 0xFFFFFF) == (rgb & 0xFFFFFF)}});
    }
    return items;
}

bool paletteColor(std::string_view text, std::uint32_t& rgb)
{
    std::size_t index = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), index);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) return false;
    std::size_t count = 0;
    const auto* colors = waypoints::palette(count);
    if (index >= count) return false;
    rgb = colors[index].rgb & 0xFFFFFF;
    return true;
}

modtext::Text listStatus(displaytext::Literal text, displaytext::Literal more, const std::vector<std::string>& list)
{
    constexpr std::size_t limit = 3;
    std::string out;
    for (std::size_t i = 0; i < list.size() && i < limit; ++i) {
        if (!out.empty()) out += ", ";
        out += list[i];
    }
    if (list.size() > limit) {
        return {more.key, more.english, {std::move(out), std::to_string(list.size() - limit)}};
    }
    return {text.key, text.english, {std::move(out)}};
}

}

void BlockHighlight::onEnterPage()
{
    std::lock_guard lock(m_lock);
    m_status.clear();
}

json BlockHighlight::buildPage(bool back)
{
    const std::uint64_t now = GetTickCount64();
    const int speed = m_rainbowSpeed.load(std::memory_order_relaxed);
    std::lock_guard lock(m_lock);
    json rows = json::array();
    const auto add = [&](std::string key, json row) {
        row["key"] = std::move(key);
        rows.push_back(std::move(row));
    };
    const auto text = [&](std::string key, std::string label, const char* color = "") {
        add(std::move(key), {{"k", "t"}, {"l", std::move(label)}, {"c", color}});
    };
    const auto heading = [&](std::string key, std::string label) {
        add(std::move(key), {{"k", "h"}, {"l", std::move(label)}});
    };
    const auto colorText = [](bool rainbow, std::uint32_t rgb) {
        return rainbow ? std::string("rainbow") : waypoints::formatColor(rgb & 0xFFFFFF);
    };

    heading("new", tr("addBlocks", "Add blocks"));
    add("new.id", {{"k", "inp"}, {"l", tr("blockId", "Block id")}, {"v", m_draftText}, {"x", "bh.id"}, {"go", "bh.add"}});
    add("new.colors", {{"k", "sw"}, {"items", swatches("bh.dc:", m_draftRainbow, m_draftRgb)}});
    add("new.color", {{"k", "inp"}, {"l", tr("color", "Color")}, {"v", colorText(m_draftRainbow, m_draftRgb)}, {"x", "bh.dhex"}});
    add("new.btns", {{"k", "btns"},
                     {"items", array({button(tr("rainbow", "Rainbow"), "bh.dr", m_draftRainbow), button(tr("add", "+ Add"), "bh.add"),
                                      button(tr("addLookedAt", "+ Block you are looking at"), "bh.look")})}});
    if (!m_status.empty() && now - m_statusAt < kStatusMs) {
        std::string status;
        for (const auto& part : m_status) {
            if (!status.empty()) status += ". ";
            status += part.resolve();
        }
        text("new.status", std::move(status), "aqua");
    }
    else text("new.status", tr("addHint", "Enter adds. Several at once: diamond_ore, gold_ore #ffd700"), "gray");

    heading("list", tr("blocksCount", "Blocks (%s / %s)", {std::to_string(m_entries.size()), std::to_string(highlight::kMaxEntries)}));
    if (m_entries.empty()) text("list.empty", tr("noBlocks", "No blocks yet"), "gray");
    for (const highlight::Entry& e : m_entries) {
        const bool editing = e.id == m_editing;
        const std::uint32_t dot = e.rainbow ? highlight::rainbowRgb(now, speed) : e.rgb;
        add("e." + e.id, {{"k", "row"},
                          {"l", shortName(e.id)},
                          {"c", e.enabled ? "" : "gray"},
                          {"dot", waypoints::formatColor(dot)},
                          {"s", e.rainbow ? tr("rainbowValue", "rainbow") : highlight::formatColor(e)},
                          {"btns", array({button(e.enabled ? tr("shown", "Shown") : tr("hidden", "Hidden"), "bh.on:" + e.id, e.enabled),
                                          button(tr("color", "Color"), "bh.edit:" + e.id, editing),
                                          button(tr("remove", "Remove"), "bh.rm:" + e.id, false, "red")})}});
        if (!editing) continue;
        add("e.sw." + e.id, {{"k", "sw"}, {"items", swatches("bh.c:" + e.id + "|", e.rainbow, e.rgb)}});
        add("e.hex." + e.id, {{"k", "inp"}, {"l", tr("color", "Color")}, {"v", highlight::formatColor(e)}, {"x", "bh.hex:" + e.id}});
        add("e.btns." + e.id, {{"k", "btns"},
                               {"items", array({button(tr("rainbow", "Rainbow"), "bh.r:" + e.id, e.rainbow), button(tr("done", "Done"), "bh.edit:" + e.id)})}});
    }
    if (!m_entries.empty()) {
        add("list.tools", {{"k", "btns"}, {"items", array({button(tr("showAll", "Show all"), "bh.all:1"), button(tr("hideAll", "Hide all"), "bh.all:0")})}});
    }
    text("list.note", tr("rangeNote", "Range, opacity and the rainbow speed are on the module row."), "gray");

    const std::size_t shown =
        static_cast<std::size_t>(std::count_if(m_entries.begin(), m_entries.end(), [](const highlight::Entry& e) { return e.enabled; }));
    const auto count = m_entries.size() == 1
        ? displaytext::Literal{"tsukuyomi.page.blockHighlight.countOne", "%s block, %s shown%s"}
        : displaytext::Literal{"tsukuyomi.page.blockHighlight.count", "%s blocks, %s shown%s"};
    const std::string sub = modtext::format(count.key, count.english,
        {std::to_string(m_entries.size()), std::to_string(shown), enabled() ? "" : tr("moduleOff", " (module is off)")});
    return {{"id", "BlockHighlight"}, {"title", tr("title", "BlockHighlight")}, {"sub", sub},        {"back", back},
            {"tab", "blocks"},        {"tabs", array({json{{"id", "blocks"}, {"l", tr("blocks", "Blocks")}}})}, {"rows", rows}};
}

void BlockHighlight::pageAction(std::string_view verb, std::string_view arg)
{
    if (verb == "bh.look") {
        m_lookRequested.store(true, std::memory_order_release);
        return;
    }
    std::lock_guard lock(m_lock);
    const auto entryOf = [this](std::string_view id) -> highlight::Entry* {
        const int index = highlight::indexOf(m_entries, id);
        return index < 0 ? nullptr : &m_entries[static_cast<std::size_t>(index)];
    };
    if (verb == "bh.id") {
        m_draftText = std::string(arg);
    } else if (verb == "bh.add") {
        if (m_draftText.find_first_not_of(" \t\r\n,;") == std::string::npos) {
            setStatusLocked({{"tsukuyomi.page.blockHighlight.typeBlockId", "Type a block id first (for example diamond_ore)", {}}});
            return;
        }
        const highlight::AddResult result = highlight::addEntries(m_entries, m_draftText, m_draftRainbow, m_draftRgb);
        std::vector<modtext::Text> status;
        if (!result.added.empty()) status.push_back(listStatus(
            {"tsukuyomi.page.blockHighlight.added", "Added %s"},
            {"tsukuyomi.page.blockHighlight.addedMore", "Added %s and %s more"}, result.added));
        if (!result.duplicates.empty()) status.push_back(listStatus(
            {"tsukuyomi.page.blockHighlight.alreadyListed", "Already listed: %s"},
            {"tsukuyomi.page.blockHighlight.alreadyListedMore", "Already listed: %s and %s more"}, result.duplicates));
        if (!result.bad.empty()) status.push_back(listStatus(
            {"tsukuyomi.page.blockHighlight.skipped", "Skipped: %s"},
            {"tsukuyomi.page.blockHighlight.skippedMore", "Skipped: %s and %s more"}, result.bad));
        setStatusLocked(std::move(status));
        m_draftText.clear();
        if (!result.added.empty()) listChangedLocked();
    } else if (verb == "bh.dc") {
        std::uint32_t rgb = 0;
        if (paletteColor(arg, rgb)) {
            m_draftRgb = rgb;
            m_draftRainbow = false;
        }
    } else if (verb == "bh.dr") {
        m_draftRainbow = !m_draftRainbow;
    } else if (verb == "bh.dhex") {
        highlight::parseColor(arg, m_draftRainbow, m_draftRgb);
    } else if (verb == "bh.on") {
        if (auto* e = entryOf(arg)) {
            e->enabled = !e->enabled;
            listChangedLocked();
        }
    } else if (verb == "bh.all") {
        const bool on = arg == "1";
        for (highlight::Entry& e : m_entries) e.enabled = on;
        listChangedLocked();
    } else if (verb == "bh.edit") {
        m_editing = m_editing == arg ? std::string{} : std::string(arg);
    } else if (verb == "bh.rm") {
        const int index = highlight::indexOf(m_entries, arg);
        if (index >= 0) {
            setStatusLocked({{"tsukuyomi.page.blockHighlight.removed", "Removed %s", {m_entries[static_cast<std::size_t>(index)].id}}});
            m_entries.erase(m_entries.begin() + index);
            if (m_editing == arg) m_editing.clear();
            listChangedLocked();
        }
    } else if (verb == "bh.r") {
        if (auto* e = entryOf(arg)) {
            e->rainbow = !e->rainbow;
            listChangedLocked();
        }
    } else if (verb == "bh.c") {
        const std::size_t bar = arg.rfind('|');
        std::uint32_t rgb = 0;
        if (bar == std::string_view::npos || !paletteColor(arg.substr(bar + 1), rgb)) return;
        if (auto* e = entryOf(arg.substr(0, bar))) {
            e->rgb = rgb;
            e->rainbow = false;
            listChangedLocked();
        }
    } else if (verb == "bh.hex") {
        const std::size_t colon = arg.rfind(':');
        if (colon == std::string_view::npos) return;
        if (auto* e = entryOf(arg.substr(0, colon))) {
            if (highlight::parseColor(arg.substr(colon + 1), e->rainbow, e->rgb)) listChangedLocked();
        }
    }
}

}
