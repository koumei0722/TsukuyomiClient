#include <atomic>
#include "game/ModTextDisplay.h"
#include "core/Notice.h"
#include "modules/ClickGuiPages.h"
#include "modules/BotPage.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include "config/WriteSwitches.h"
#include "core/Logger.h"
#include "core/Strings.h"
#include "game/ClickGuiModel.h"
#include "game/StackCount.h"
#include "modules/BlockHighlight.h"
#include "modules/Schematica.h"
#include "modules/Waypoints.h"

namespace tsukuyomi::clickguipages {
namespace {
using json = tsukuyomi::Json;
json button(std::string label, std::string action, bool selected = false, const char* color = "")
{
    return {{"l", label}, {"x", action}, {"sel", selected}, {"c", color}};
}
std::string shortName(std::string name)
{
    return name.starts_with("minecraft:") ? name.substr(10) : name;
}
json cell(std::string text, const char* color = "")
{
    if (*color == '\0' && text.starts_with("\xc2\xa7") && text.size() > 2) {
        switch (text[2]) {
        case 'a': color = "green"; break;
        case 'b': color = "aqua"; break;
        case 'c': color = "red"; break;
        case 'd': color = "purple"; break;
        case '6': color = "gold"; break;
        case '7': color = "gray"; break;
        default: break;
        }
    }
    std::string clean;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 2, "\xc2\xa7") == 0 && i + 2 < text.size()) { i += 2; continue; }
        clean += text[i];
    }
    return {{"t", clean}, {"c", color}};
}
}

json build(const std::string& pageId, std::string& tab, bool back, const std::vector<MenuItem>& tree)
{
    if (pageId == "Bot") return botpage::build(tab, back);
    if (pageId == "Skin") return botpage::buildSkin(tab, back);
    if (pageId == "BlockHighlight") { tab = "blocks"; return BlockHighlight::instance().buildPage(back); }
    auto& mod = Schematica::instance();
    const bool wp = pageId == "Waypoints";
    const std::wstring module = wp ? L"Waypoints" : L"Schematica";
    const auto tr = [wp](std::string_view id, std::string_view english, const std::vector<std::string>& params = {}) {
        const std::string key = wp ? "tsukuyomi.page.waypoints." : "tsukuyomi.page.schematica.";
        return modtext::display(key + std::string(id), english, params);
    };
    const auto menuBase = clickgui::menuKeyBase(module);
    json tabs = json::array();
    constexpr displaytext::Literal kWaypointsTitle{"tsukuyomi.page.waypoints.title", "Waypoints"};
    constexpr displaytext::Literal kSchematicaTitle{"tsukuyomi.page.schematica.title", "Schematica"};
    if (wp) tabs.push_back({{"id", "waypoints"}, {"l", modtext::text(kWaypointsTitle.key, kWaypointsTitle.english)}});
    else {
        constexpr struct {
            const char* id;
            displaytext::Literal title;
        } kTabs[] = {
            {"load", {"tsukuyomi.page.schematica.load", "Load"}},
            {"placements", {"tsukuyomi.page.schematica.placements", "Placements"}},
            {"configure", {"tsukuyomi.page.schematica.configure", "Configure"}},
            {"materials", {"tsukuyomi.page.schematica.materials", "Material List"}},
            {"verifier", {"tsukuyomi.page.schematica.verifier", "Verifier"}},
            {"layers", {"tsukuyomi.page.schematica.layers", "Render Layers"}},
            {"area", {"tsukuyomi.page.schematica.area", "Area Selection"}},
            {"settings", {"tsukuyomi.page.schematica.settings", "Settings"}},
        };
        for (const auto& [id, title] : kTabs) tabs.push_back({{"id", id}, {"l", modtext::text(title.key, title.english)}});
    }
    if (std::none_of(tabs.begin(), tabs.end(), [&](const json& t) { return t["id"] == tab; })) tab = tabs[0]["id"];
    json rows = json::array();
    const auto add = [&](std::string key, json row) { row["key"] = key; rows.push_back(std::move(row)); };
    const auto text = [&](std::string key, std::string label, const char* color = "") {
        const auto value = cell(label, color);
        add(key, {{"k", "t"}, {"l", value["t"]}, {"c", value["c"]}});
    };
    const auto heading = [&](std::string key, std::string label) { add(key, {{"k", "h"}, {"l", label}}); };
    const auto buttons = [&](std::string key, json items) {
        if (!items.is_array()) { json one = json::array(); one.push_back(std::move(items)); items = std::move(one); }
        add(key, {{"k", "btns"}, {"items", items}});
    };
    const auto item = [&](int pageTab, std::size_t index) -> json {
        std::string path;
        const auto* found = clickgui::pageItem(tree, module, pageTab, index, &path);
        if (!found) return nullptr;
        auto row = clickgui::serializeItem(*found, path, &clickgui::gameTranslate(), menuBase); row["key"] = path; return row;
    };
    const auto addItem = [&](int pageTab, std::size_t index) {
        auto row = item(pageTab, index); if (!row.is_null()) rows.push_back(std::move(row));
    };
    const auto grid = [&](std::string key, int pageTab, std::size_t first, std::size_t count) {
        json items = json::array();
        for (auto i = first; i < first + count; ++i) { auto row = item(pageTab, i); if (!row.is_null()) items.push_back(std::move(row)); }
        add(key, {{"k", "grid"}, {"items", items}});
    };
    std::string sub;
    if (wp) {
        auto& way = Waypoints::instance(); const auto list = way.guiRows();
        sub = way.hasWorld() ? std::format("{} ({})", way.currentDimension(), list.size()) : tr("notSaved", "not saved on this server");
        heading("new", tr("newWaypoint", "New waypoint")); addItem(Waypoints::kPageTab, 0); addItem(Waypoints::kPageTab, 1);
        std::size_t count = 0; const auto* colors = waypoints::palette(count); json swatches = json::array();
        for (std::size_t i = 0; i < count; ++i) swatches.push_back({{"c", waypoints::formatColor(colors[i].rgb)},
            {"l", modtext::text(colors[i].colorKey, colors[i].name)}, {"x", "wp:" + std::to_string(100 + i)}, {"sel", colors[i].rgb == way.draftColor()}});
        add("colors", {{"k", "sw"}, {"items", swatches}});
        grid("coords", Waypoints::kPageTab, 2, 3);
        buttons("add", {button(tr("herePlayer", "Here (player)"), "wp:1"), button(tr("addWaypoint", "+ Add waypoint"), "wp:0")});
        heading("list", tr("waypointCount", "Waypoints (%s)", {std::to_string(list.size())}));
        for (std::size_t i = 0; i < list.size(); ++i) {
            const auto& row = list[i];
            add("wp." + std::to_string(i), {{"k", "row"}, {"l", row.name}, {"dot", waypoints::formatColor(row.rgb)},
                {"s", tr("coordinatesDistance", "%s, %s, %s  %sm", {std::to_string(row.x), std::to_string(row.y), std::to_string(row.z), std::to_string(row.distance)})},
                {"btns", {button(row.visible ? tr("shown", "Shown") : tr("hidden", "Hidden"), "wpShow:" + std::to_string(i), row.visible),
                          button(tr("remove", "Remove"), "wpRemove:" + std::to_string(i), false, "red")}}});
        }
    } else {
        std::size_t shown = 0;
        for (std::size_t i = 0; i < mod.placementCount(); ++i) { schematic::PlacementSpec p; if (mod.placementSpec(mod.placementId(i), p) && p.enabled) ++shown; }
        const auto count = mod.placementCount() == 1
            ? displaytext::Literal{"tsukuyomi.page.schematica.placementCountOne", "%s placement, %s shown"}
            : displaytext::Literal{"tsukuyomi.page.schematica.placementCount", "%s placements, %s shown"};
        sub = modtext::format(count.key, count.english, {std::to_string(mod.placementCount()), std::to_string(shown)});
        if (tab == "load") {
            for (std::size_t i = 0; i < mod.fileCount(); ++i) {
                int x = 0, y = 0, z = 0; std::size_t solid = 0; const auto name = mod.fileName(i);
                add("file." + toUtf8(name), {{"k", "row"}, {"l", toUtf8(name)},
                    {"s", mod.fileInfo(i, x, y, z, solid) ? std::format("{} x {} x {}", x, y, z) : tr("notLoaded", "not loaded yet")},
                    {"btns", {button(tr("load", "Load"), "load:" + std::to_string(i)), button(mod.deleteArmed() && mod.m_deleteArmedName == name ? tr("deleteConfirm", "Delete: sure?") : tr("delete", "Delete"), "del:" + std::to_string(i), false, "red")}}});
            }
            if (!mod.fileCount()) text("empty", tr("noSchematics", "No schematics: use Import schematic"));
            addItem(0, 0);
        } else if (tab == "placements") {
            if (!mod.inWorld()) text("world", tr("notInWorld", "Not in a world"));
            else {
                if (!mod.placementsSaved()) text("saved", tr("placementsNotSaved", "Placements here are not saved"));
                for (std::size_t i = 0; i < mod.placementCount(); ++i) {
                    schematic::PlacementSpec p; if (!mod.placementSpec(mod.placementId(i), p)) continue;
                    const auto id = std::to_string(p.id);
                    add("pl." + id, {{"k", "row"}, {"l", toUtf8(p.name)}, {"c", mod.selectedPlacement() == p.id ? "green" : "gray"},
                        {"s", std::format("{}  {}, {}, {}  [{}/{}]{}", toUtf8(p.schematic), p.x, p.y, p.z, p.rotation * 90,
                            p.mirror == schematic::Mirror::None ? tr("mirrorNone", "None") : p.mirror == schematic::Mirror::X ? std::string("X") : std::string("Z"), p.locked ? tr("lockedSuffix", " [Locked]") : "")},
                        {"btns", {button(tr("enabled", "Enabled"), "pl.on:" + id, p.enabled), button(tr("configure", "Configure"), "pl.cfg:" + id), button(tr("remove", "Remove"), "pl.rm:" + id, false, "red")}}});
                }
            }
        } else if (tab == "configure") {
            schematic::PlacementSpec p;
            if (!mod.placementSpec(mod.selectedPlacement(), p)) text("empty", tr("selectPlacement", "Select a placement first"));
            else {
                addItem(1, 0); for (std::size_t i = 1; i <= 3; ++i) addItem(1, i);
                heading("origin", tr("placementOrigin", "Placement origin")); grid("pos", 1, 4, 3); addItem(1, 7);
                for (std::size_t i = 8; i <= 10; ++i) addItem(1, i);
                if (auto status = mod.pasteStatus(); !status.empty()) text("paste.status", std::move(status));
                buttons("paste", {mod.pasting() ? button(tr("stop", "Stop"), "paste.stop") : button(mod.pasteArmed(p.id) ? tr("pasteAgain", "Paste again to confirm") : tr("paste", "Paste"), "paste:" + std::to_string(p.id))});
                heading("grid", tr("placementGrid", "Placement grid (size 0 = enclosing size)")); addItem(1, 11);
                for (std::size_t i = 12; i <= 18; i += 3) grid("grid." + std::to_string(i), 1, i, 3);
                addItem(1, 21); addItem(1, 22);
                heading("paste.settings", tr("pasteSettings", "Paste schematic (creative; cheats/OP required)"));
                for (std::size_t i = 23; i <= 26; ++i) addItem(1, i);
                text("paste.note", tr("pasteNote", "Blocks only. Layer 1 (waterlogging) and block entity contents are omitted."));
            }
        } else if (tab == "materials") {
            buttons("scope", {button(tr("thisPlacement", "This placement"), "mat.scope:0", !mod.materialScopeAll()), button(tr("allPlacements", "All placements"), "mat.scope:1", mod.materialScopeAll())});
            buttons("filter", {button(mod.materialListType() == Schematica::kMaterialAll ? tr("listAll", "List: All") : tr("listMissing", "List: Missing only"), "mat.list"), button(tr("hideAvailable", "Hide available"), "mat.hide", mod.materialHideAvailable())});
            add("multiplier", {{"k", "inp"}, {"l", tr("multiplier", "Multiplier")}, {"v", std::to_string(mod.materialMultiplier())}, {"x", "mat.mul"}});
            json sorts = json::array(); const std::string columns[] = {tr("item", "Item"), tr("total", "Total"), tr("missing", "Missing"), tr("available", "Available")};
            for (int i = 0; i < 4; ++i) sorts.push_back(button(tr("sort", "Sort: %s%s", {columns[i], mod.materialSort() == i ? (mod.materialSortDescending() ? " v" : " ^") : ""}), "mat.sort:" + std::to_string(i), mod.materialSort() == i));
            buttons("sort", sorts);
            buttons("tools", {button(tr("refresh", "Refresh"), "mat.refresh"), button(tr("writeToFile", "Write to file"), "mat.write"), button(tr("clearIgnored", "Clear ignored (%s)", {std::to_string(mod.ignoredMaterialCount())}), "mat.clear")});
            if (!writes::blocked("Schematica:collect")) buttons("collect", {button(mod.materialAutoCollect() ? tr("autoCollectOn", "Auto collect from containers: ON") : tr("autoCollectOff", "Auto collect from containers: OFF"), "mat.collect", mod.materialAutoCollect())});
            const auto [done, total] = mod.materialItemProgress();
            if (done < total) text("progress", tr("resolvingItems", "Resolving items... %s / %s", {std::to_string(done), std::to_string(total)}));
            std::size_t kinds = 0;
            const auto list = mod.selectedPlacement() || mod.materialScopeAll() ? mod.placementMaterials(mod.selectedPlacement(), 300, &kinds) : std::vector<Schematica::MaterialRow>{};
            const json widths = {44, 14, 16, 26};
            add("header", {{"k", "tr"}, {"hdr", true}, {"w", widths}, {"cells", {cell(tr("item", "Item")), cell(tr("total", "Total")), cell(tr("missing", "Missing")), cell(tr("available", "Available"))}}});
            if (!mod.selectedPlacement() && !mod.materialScopeAll()) text("empty", tr("pickSchematic", "- pick a schematic first"));
            else if (list.empty() && done == total) text("empty", mod.materialListType() == Schematica::kMaterialMissing ? tr("nothingMissing", "- nothing missing (or nothing counted yet)") : tr("nothingLoaded", "- nothing loaded yet: turn Show on once"));
            for (const auto& row : list) {
                const auto name = toUtf8(row.name);
                const auto stacks = row.stackSize > 0 ? stackcount::formatStacks(row.available, row.stackSize) : "-";
                add("mat." + name, {{"k", "tr"}, {"w", widths}, {"cells", {
                    cell(row.noItem ? tr("noItem", "%s (no item)", {shortName(name)}) : shortName(name)), cell(std::to_string(row.count)),
                    cell(row.missingKnown ? std::to_string(row.missing) : "-", !row.missingKnown ? "gray" : row.missing == 0 ? "green" : "aqua"),
                    cell(row.availableKnown ? std::format("{} ({})", row.available, stacks) : "-", !row.availableKnown ? "gray" : !row.missingKnown || row.available >= row.missing ? "green" : "red")}}, {"btn", button("X", "mat.ign:" + name)}});
            }
            if (kinds > list.size()) text("more", tr("andMore", "... and %s more", {std::to_string(kinds - list.size())}));
        } else if (tab == "verifier") {
            const auto report = mod.verifierReport(); const auto selection = mod.verifierSelection(); const bool all = mod.verifierScopeAll();
            buttons("scope", {button(tr("thisPlacement", "This placement"), "ver.scope:0", !all), button(tr("allPlacements", "All placements"), "ver.scope:1", all)});
            buttons("refresh", {button(tr("refresh", "Refresh"), "ver.refresh")});
            text("sections", tr("sectionsChecked", "Sections %s / %s checked", {std::to_string(report ? report->sectionsDone : 0), std::to_string(report ? report->sectionsTotal : 0)}));
            if (!report || !report->complete) text("counting", tr("counting", "Counting... (counts update while you play)"), "gray");
            const schematic::DiffKind kinds[] = {schematic::DiffKind::Missing, schematic::DiffKind::Extra, schematic::DiffKind::Wrong, schematic::DiffKind::State};
            const std::string labels[] = {tr("missing", "Missing"), tr("extra", "Extra"), tr("wrongBlock", "Wrong block"), tr("wrongState", "Wrong state")}; const char* colors[] = {"aqua", "purple", "red", "gold"};
            for (int i = 0; i < 4; ++i) buttons("kind." + std::to_string(i), {button(tr("kindCount", "%s %s", {labels[i], std::to_string(report ? report->counts[static_cast<std::size_t>(kinds[i])] : 0)}), "ver.kind:" + std::to_string(static_cast<int>(kinds[i])), selection.active && selection.kind == kinds[i], colors[i])});
            text("correct", all ? tr("correctCount", "Correct %s", {std::to_string(report ? report->counts[0] : 0)}) : tr("correctUnknown", "Correct -"), all ? "green" : "gray");
            text("pairs", selection.active ? tr("selectedPairs", "Selected kind pairs (most first)") : tr("selectKind", "Select a kind to show pairs"));
            const schematicworld::VerifierPair* nearest = nullptr;
            if (report && selection.active) for (std::size_t i = 0; i < report->pairs.size(); ++i) {
                const auto& pair = report->pairs[i]; if (pair.kind != selection.kind) continue;
                const bool picked = selection.pair && pair.wantEntry == selection.wantEntry && pair.real == selection.real;
                if ((!selection.pair || picked) && (!nearest || pair.nearestDist2 < nearest->nearestDist2)) nearest = &pair;
                const auto arg = std::format("{}:{}", i, report->serial);
                buttons("pair." + arg, {button(std::format("{} -> {} x{}", shortName(pair.wantName), shortName(pair.realName), pair.count), "ver.pair:" + arg, picked), button("X", "ver.ign:" + arg)});
            }
            if (nearest) text("nearest", tr("nearest", "Nearest: %s %s %s (%s m)", {std::to_string(nearest->nearest[0]), std::to_string(nearest->nearest[1]), std::to_string(nearest->nearest[2]), std::format("{:.0f}", std::sqrt(nearest->nearestDist2))}));
            else if (selection.active) text("nearest", tr("nearestUnknown", "Nearest: -"));
            buttons("clear", {button(tr("clearSelection", "Clear selection"), "ver.clear"), button(tr("clearIgnored", "Clear ignored (%s)", {std::to_string(mod.verifierIgnoredCount())}), "ver.clearign")});
        } else if (tab == "layers") {
            heading("layer", tr("renderLayer", "Render layer")); json modes = json::array(); const std::string labels[] = {tr("layerAll", "All"), tr("layerSingle", "Single"), tr("layerBelow", "Below"), tr("layerAbove", "Above"), tr("layerRange", "Range")};
            for (int i = 0; i < 5; ++i) modes.push_back(button(labels[i], "lay.mode:" + std::to_string(i), mod.layerMode() == i));
            buttons("modes", modes); json axes = json::array(); const char* axisNames[] = {"X", "Y", "Z"};
            for (int i = 0; i < 3; ++i) axes.push_back(button(axisNames[i], "lay.axis:" + std::to_string(i), mod.layerAxis() == i));
            heading("axis", tr("axis", "Axis")); buttons("axes", axes);
            if (mod.layerMode() == Schematica::kLayerRange) grid("range", 2, 3, 2);
            else if (mod.layerMode() != Schematica::kLayerAll) addItem(2, 2);
            int x = 0, y = 0, z = 0; std::wstring who;
            text("origin", mod.layerOrigin(x, y, z, &who) ? tr("offsetFrom", "Offset from: %s  [%s, %s, %s]", {toUtf8(who), std::to_string(x), std::to_string(y), std::to_string(z)}) : tr("offsetWorld", "Offset from: no schematic - using world coordinates"));
            bool on = false; int axis = 1, lo = 0, hi = 0; mod.layerRangeOffsets(on, axis, lo, hi);
            const auto edge = [](int n) { return n <= -(1 << 20) || n >= (1 << 20) ? std::string("...") : std::to_string(n); };
            bool worldOn = false; int worldAxis = 1, worldLo = 0, worldHi = 0; mod.layerRange(worldOn, worldAxis, worldLo, worldHi);
            const char axisName = axis == 0 ? 'x' : axis == 2 ? 'z' : 'y';
            text("showing", !on ? tr("showingAll", "Showing: all layers") : lo == hi ? tr("showingSingle", "Showing: %1$s offset %2$s  [world %1$s = %3$s]", {std::string(1, axisName), edge(lo), std::to_string(worldLo)}) : tr("showingRange", "Showing: %s <= %s offset <= %s  [world %s..%s]", {edge(lo), std::string(1, axisName), edge(hi), std::to_string(worldLo), std::to_string(worldHi)}));
            if (mod.layerMode() != Schematica::kLayerAll) for (std::size_t i = 5; i <= 7; ++i) addItem(2, i);
        } else if (tab == "area") {
            const auto area = mod.areaSelection(); addItem(3, 0); heading("boxes", tr("boxes", "Boxes"));
            for (std::size_t i = 0; i < area.boxes.size(); ++i) buttons("box." + std::to_string(i), {button(area.boxes[i].name, "area.box:" + std::to_string(i), static_cast<int>(i) == area.selected)});
            buttons("box.tools", {button(tr("addBox", "+ Add box"), "area.act:2"), button(tr("removeBox", "- Remove"), "area.act:4")});
            for (int corner = 0; corner < 2; ++corner) {
                heading("corner." + std::to_string(corner), corner == 0 ? tr("cornerOne", "Corner 1") : tr("cornerTwo", "Corner 2"));
                grid("corner.pos." + std::to_string(corner), 3, static_cast<std::size_t>(1 + corner * 3), 3);
                buttons("corner.tools." + std::to_string(corner), {button(tr("hereCrosshair", "Here (crosshair)"), "area.act:" + std::to_string(corner)), button(tr("toPlayer", "To player"), "area.act:" + std::to_string(6 + corner))});
            }
            if (area.selected >= 0 && static_cast<std::size_t>(area.selected) < area.boxes.size()) {
                selection::Area selected; selected.boxes.push_back(area.boxes[area.selected]); std::int32_t lo[3]{}, hi[3]{};
                if (selected.boundsOf(lo, hi)) text("size", tr("areaSize", "Size: %s x %s x %s (%s blocks)", {std::to_string(static_cast<long long>(hi[0]) - lo[0] + 1), std::to_string(static_cast<long long>(hi[1]) - lo[1] + 1), std::to_string(static_cast<long long>(hi[2]) - lo[2] + 1), std::to_string(selected.blockCount())}));
            }
            text("total", tr("areaTotal", "Total: %s boxes, %s blocks", {std::to_string(area.boxes.size()), std::to_string(area.blockCount())})); addItem(3, 7);
            if (area.originSet) grid("origin", 3, 8, 3);
            addItem(3, 11); addItem(3, 12);
            text("note", tr("areaNote", "Blocks only (block entities and entities are not saved)"), "gray");
            text("help", tr("areaHelp", "Set corners with keys, Here, or numeric fields."));
            if (auto status = mod.selectionSaveStatus(); !status.empty()) text("status", std::move(status));
        } else if (tab == "settings") {
            heading("visuals", tr("visuals", "Visuals"));
            for (std::size_t i = 1;; ++i) {
                std::string path; const auto* found = clickgui::pageItem(tree, L"Schematica", 0, i, &path); if (!found) break;
                bool keyCopy = false;
                if (found->kind == MenuItemKind::Text) for (const auto& moduleRow : tree) if (moduleRow.labelText() == L"Schematica")
                    for (const auto& child : moduleRow.children) if (child.kind == MenuItemKind::Keybind && child.labelText() == found->labelText()) keyCopy = true;
                if (!keyCopy) addItem(0, i);
            }
            heading("keys", tr("keys", "Keys"));
            for (std::size_t m = 0; m < tree.size(); ++m) if (tree[m].labelText() == L"Schematica")
                for (std::size_t i = 0; i < tree[m].children.size(); ++i) {
                    const auto& child = tree[m].children[i];
                    if (!child.hidden && !child.onPage && child.kind == MenuItemKind::Keybind) {
                        const auto path = std::to_string(m) + "." + std::to_string(i); add(path, clickgui::serializeItem(child, path, &clickgui::gameTranslate(), menuBase));
                    }
                }
        }
    }
    const auto& title = wp ? kWaypointsTitle : kSchematicaTitle;
    return {{"id", pageId}, {"title", modtext::text(title.key, pageId)}, {"sub", sub}, {"back", back}, {"tab", tab}, {"tabs", tabs}, {"rows", rows}};
}

std::string apply(const std::string& pageId, std::string_view action)
{
    if (pageId == "Bot" || pageId == "Skin") return botpage::apply(action);
    std::string verb, arg; if (!clickgui::splitAction(action, verb, arg)) return {};
    if (pageId == "Schematica" && writes::blocked("Schematica:page")) return {};
    const auto number = [](std::string_view text, auto& value) {
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
    };
    if (pageId == "BlockHighlight") { BlockHighlight::instance().pageAction(verb, arg); return {}; }
    if (pageId == "Waypoints") {
        int index = 0;
        if (!number(arg, index) || index < 0) return {};
        auto& way = Waypoints::instance();
        if (verb == "wp" && index < 1000) way.pageAction(index);
        if (verb == "wpShow") way.toggleRow(static_cast<std::size_t>(index));
        if (verb == "wpRemove") way.removeRow(static_cast<std::size_t>(index));
        return {};
    }
    if (pageId != "Schematica") return {};
    auto& mod = Schematica::instance();
    if (verb == "mat.ign") mod.toggleMaterialIgnored(toUtf16(arg));
    else if (verb == "mat.mul") { int n = 0; if (number(arg, n)) mod.setMaterialMultiplier(n); }
    else if (verb == "mat.list") mod.cycleMaterialListType();
    else if (verb == "mat.hide") mod.toggleMaterialHideAvailable();
    else if (verb == "mat.refresh") mod.askMaterialRefresh();
    else if (verb == "mat.write") {
        std::wstring path;
        if (mod.writeMaterialList(path)) log().success(L"ClickGUI: wrote the material list to {}", path);
        else do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("ClickGuiPages.failure277", L"ClickGUI: could not write the material list", "ClickGUI: could not write the material list");
            }
        } while (false);
    }
    else if (verb == "mat.clear") mod.clearIgnoredMaterials();
    else if (verb == "mat.collect" && !writes::blocked("Schematica:collect")) mod.toggleMaterialAutoCollect();
    else if (verb == "ver.refresh") mod.refreshVerifier();
    else if (verb == "ver.clear") mod.clearVerifierSelection();
    else if (verb == "ver.clearign") mod.clearVerifierIgnored();
    else if (verb == "paste.stop") mod.stopPaste();
    else if (verb == "ver.pair" || verb == "ver.ign") {
        const auto colon = arg.find(':'); std::size_t i = 0; std::uint64_t serial = 0;
        if (colon != std::string::npos && number(std::string_view(arg).substr(0, colon), i) && number(std::string_view(arg).substr(colon + 1), serial)) {
            if (verb == "ver.pair") mod.selectVerifierPair(i, serial); else mod.ignoreVerifierPair(i, serial);
        }
    } else {
        std::uint64_t n = 0; if (!number(arg, n)) return {};
        if (verb == "load") mod.loadFileAsPlacement(static_cast<std::size_t>(n));
        else if (verb == "del") mod.pressDeleteFile(static_cast<std::size_t>(n));
        else if (verb == "pl.cfg") { if (mod.selectPlacement(n)) return "configure"; }
        else if (verb == "pl.rm") { const bool selected = n == mod.selectedPlacement(); if (mod.removePlacement(n) && selected) return "placements"; }
        else if (verb == "pl.on") { schematic::PlacementSpec p; if (mod.placementSpec(n, p)) mod.setPlacementEnabled(n, !p.enabled); }
        else if (verb == "paste") mod.pressPaste(n);
        else if (verb == "mat.scope") mod.setMaterialScopeAll(n != 0);
        else if (verb == "mat.sort" && n < 4) mod.setMaterialSort(static_cast<int>(n));
        else if (verb == "ver.scope") mod.setVerifierScopeAll(n != 0);
        else if (verb == "ver.kind" && (n == static_cast<std::uint64_t>(schematic::DiffKind::Missing) ||
                 n == static_cast<std::uint64_t>(schematic::DiffKind::Extra) ||
                 n == static_cast<std::uint64_t>(schematic::DiffKind::Wrong) ||
                 n == static_cast<std::uint64_t>(schematic::DiffKind::State))) mod.selectVerifierKind(static_cast<schematic::DiffKind>(n));
        else if (verb == "lay.mode" && n < Schematica::kLayerModeCount) mod.setLayerMode(static_cast<int>(n));
        else if (verb == "lay.axis" && n < 3) mod.setLayerAxis(static_cast<int>(n));
        else if (verb == "area.act" && n < 8) mod.selectionAction(static_cast<int>(n));
        else if (verb == "area.box") mod.editSelection([n](auto& area) { if (n < area.boxes.size()) area.selected = static_cast<int>(n); });
    }
    return {};
}
void onEnterTab(const std::string& pageId, const std::string& tab)
{
    if (pageId == "Schematica" && tab == "verifier") Schematica::instance().refreshVerifier();
}
void onEnterPage(const std::string& pageId)
{
    if (pageId == "Waypoints") Waypoints::instance().prepareDraft();
    if (pageId == "Skin") botpage::onEnterSkinPage();
    if (pageId == "BlockHighlight") BlockHighlight::instance().onEnterPage();
}
}
