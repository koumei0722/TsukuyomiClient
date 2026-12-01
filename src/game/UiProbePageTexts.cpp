#include "game/UiProbeInternal.h"
#include "game/ModTextDisplay.h"
#include "core/Strings.h"

namespace tsukuyomi::uiprobe {

char g_pgKeys[kMaxPageRows][kPageKeyBytes]{};

char g_pgTexts[kMaxPageRows][kPageTextBytes]{};
const char* g_pgTabTextKeys[kMaxPageRows]{};

char g_pgCtlNames[kMaxPageRows][kPageKeyBytes]{};

char g_pgBindNames[kMaxPageRows][32]{};

char g_pgLabels[kMaxPageRows][kPageTextBytes]{};

char g_pgHints[kMaxPageRows][kPageTextBytes]{};

bool g_pgIsEdit[kMaxPageRows]{};

constexpr char kColGreen[] = "§a";

constexpr char kColAqua[] = "§b";

constexpr char kColRed[] = "§c";

constexpr char kColGold[] = "§6";

constexpr char kColPurple[] = "§d";

constexpr char kColGray[] = "§7";

int g_pgRowKind[kMaxPageRows]{};

std::int32_t g_pgRowIcon[kMaxPageRows]{};

bool g_pgRowHasIcon[kMaxPageRows]{};

bool g_pgRowIconCol[kMaxPageRows]{};

int g_pgRowNameW[kMaxPageRows]{};

char g_pgCols[kMaxPageRows][2][kPageTextBytes]{};

constexpr int kActItem = 0;

std::atomic<std::uint64_t> g_selectionPageRevision{0};

std::atomic<unsigned long long> g_selectionPageUpdated{0};

std::atomic<unsigned long long> g_selectionPageTypedAt{0};

std::atomic<bool> g_selectionPageActive{false};

std::atomic<std::uint64_t> g_pgPasteRevision{0};

std::atomic<bool> g_pgPasteAwait{false};

std::atomic<bool> g_pgPasteArmed{false};

unsigned long long g_pgPasteUpdated = 0;

std::atomic<std::uint64_t> g_pgMaterialRevision{0};

std::atomic<bool> g_pgMaterialAwait{false};

unsigned long long g_pgMaterialEditAt = 0;

std::atomic<std::uint64_t> g_pgVerifierSerial{0};

std::atomic<bool> g_pgVerifierAwait{false};

std::atomic<int> g_listPages[kScreenCount]{};
int g_pgRowAct[kMaxPageRows]{};

int g_pgRowArg[kMaxPageRows]{};

bool g_pgRowChild[kMaxPageRows]{};

int g_pgRowKids[kMaxPageRows]{};

char g_pgRowWidth[kMaxPageRows][12]{};

constexpr int kSlotBody = 0;

int g_pgRowSlot[kMaxPageRows]{};

char g_pgRowHeight[kMaxPageRows][12]{};

int g_pgRowTabIndex[kMaxPageRows]{};

bool g_pgRowSelected[kMaxPageRows]{};

size_t g_pgRowsDropped = 0;

int g_pgTabSelected = 0;

std::uintptr_t g_pgTopElems[kMaxPageRows]{};

size_t g_pgTopCount = 0;

int g_pgRowMenuTab[kMaxPageRows]{};

int g_pgRowMenuIdx[kMaxPageRows]{};

std::uint64_t g_pgRowPlacement[kMaxPageRows]{};

const char* pageRowControlName(int kind)
{
    switch (kind) {
    case kRowSlider: return "option_slider_control";
    case kRowToggle: return "option_toggle_control";
    default:         return "option_text_edit_control";
    }
}

std::atomic<std::uintptr_t> g_pgCtl[kMaxPageRows]{};

char g_pgLastText[kMaxPageRows][kPageTextBytes]{};

EditBoxBinding g_pgBind[kMaxPageRows]{};

void forgetPageEditBoxes()
{
    for (auto& box : g_pgCtl) {
        box.store(0);
    }
    for (auto& bind : g_pgBind) {
        bind = EditBoxBinding{};
    }
}

std::uintptr_t g_pgElems[kMaxPageRows]{};

std::uintptr_t g_pgVec[4]{};

char g_pgBodyW[16] = "58%";

char g_pgBodyX[16] = "0px";

constexpr char kBodyWideW[] = "78%";

constexpr char kBodyNarrowW[] = "58%";

std::atomic<void*> g_pgBag{nullptr};

std::atomic<int> g_pgPressed{-1};

std::atomic_bool g_pageBuildFailed{false};

std::atomic_bool g_pageClickSeen{false}, g_pageClickHit{false};

UiStamp g_pageClickAt;

std::atomic<unsigned> g_pageMisses{0};

void finishPageHitCheck()
{
    if (!g_pageClickSeen.exchange(false)) return;
    if (g_pageClickHit.exchange(false)) g_pageMisses.store(0);
    else if (g_pageMisses.fetch_add(1) == 19)
        notice::failOnce("UiProbe.pageHit", L"UiProbe: 20 consecutive page presses missed all controls; those presses were discarded", "Settings page clicks could not be matched to controls");
}

void notePageHit(bool inside, bool duplicate)
{
    if (!duplicate) finishPageHitCheck();
    g_pageClickSeen.store(true);
    g_pageClickAt.stamp();
    if (inside) g_pageClickHit.store(true);
}

constexpr size_t kLeftTabCount = 1;

constexpr int kLeftFile = 1;

int g_ptKind[kMaxLeftRows]{};

int g_ptIndex[kMaxLeftRows]{};

size_t g_ptCount = 0;

TreeNode g_ptListHead{};

TreeNode g_ptListNodes[kMaxOwnKeys]{};

std::uintptr_t g_ptListNodePtrs[kListWords]{};

std::uintptr_t g_ptListValue[kListWords]{};

bool g_ptListReady = false;

std::atomic<int> g_pgTab{0};

std::atomic<int> g_ptPressed{-1};

char g_ptTexts[kMaxLeftRows][kPageTextBytes]{};

char g_ptBindNames[kMaxLeftRows][32]{};

alignas(8) unsigned char g_ptSizeRecs[kMaxLeftRows][2][16]{};

std::uintptr_t g_ptSizeElems[kMaxLeftRows][2][4]{};

std::uintptr_t g_ptSizeElemPtrs[kMaxLeftRows][2]{};

std::uintptr_t g_ptSizeVec[kMaxLeftRows][4]{};

UiDeadline g_pgReopenAt;

UiStamp g_ownPageOpenRequestAt;

UiDeadline g_pgSelfEscUntil;

UiDeadline g_pgCloseDeadline;

constexpr unsigned long long kPageAfterCloseMs = 80;

void noteScreenClosed()
{
    if (!g_pgCloseDeadline.take()) {
        return;
    }
    g_pgReopenAt.setIn(kPageAfterCloseMs);
}

bool selfEscapeInFlight()
{
    return g_pgSelfEscUntil.pending();
}

void sendEscapeToGame()
{
    const HWND front = GetForegroundWindow();
    DWORD pid = 0;
    if (front != nullptr) {
        GetWindowThreadProcessId(front, &pid);
    }
    if (pid != GetCurrentProcessId()) {
        static std::atomic<int> saidSkip{0};
        if (saidSkip.fetch_add(1) < 8) {
            log().warn(L"UiProbe: the game is not in the foreground, so ESC was not sent (one "
                       L"screen stays stacked)");
        }
        return;
    }
    INPUT keys[2]{};
    keys[0].type = INPUT_KEYBOARD;
    keys[0].ki.wVk = VK_ESCAPE;
    keys[1] = keys[0];
    keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
    g_pgSelfEscUntil.setIn(500);
    SendInput(2, keys, sizeof(INPUT));
}

void cancelPageReopen()
{
    g_ptPressed.store(-1);
    g_pgPressed.store(-1);
    g_pgReopenAt.clear();
    g_pgCloseDeadline.clear();
    g_ownPageOpenRequestAt.clear();
}

size_t buildPageTexts()
{
    (void)pageHeaderTitle();
    forgetPageSliders();
    forgetToggleState();
    Schematica& mod = Schematica::instance();
    const auto tr = [](std::string_view id, std::string_view english, const std::vector<std::string>& params = {}) {
        return modtext::display("tsukuyomi.page.schematica." + std::string(id), english, params);
    };
    const auto wp = [](std::string_view id, std::string_view english, const std::vector<std::string>& params = {}) {
        return modtext::display("tsukuyomi.page.waypoints." + std::string(id), english, params);
    };
    size_t rows = 0;
    g_pgRowsDropped = 0;
    for (size_t i = 0; i < kMaxPageRows; ++i) {
        g_pgRowIcon[i] = 0;
        g_pgRowHasIcon[i] = false;
        g_pgRowIconCol[i] = false;
        g_pgRowNameW[i] = 0;
        g_pgRowSlot[i] = kSlotBody;
        g_pgRowHeight[i][0] = 0;
        g_pgRowTabIndex[i] = -1;
        g_pgRowSelected[i] = false;
    }
    g_pgTabSelected = 0;

    int slot = kSlotBody;
    int group = -1;

    const auto newRow = [&](const char* width) -> long {
        if (rows >= kMaxPageRows) {
            ++g_pgRowsDropped;
            return -1;
        }
        const size_t at = rows++;
        g_pgTexts[at][0] = 0;
        g_pgTabTextKeys[at] = nullptr;
        g_pgLabels[at][0] = 0;
        g_pgHints[at][0] = 0;
        g_pgRowAct[at] = kActNone;
        g_pgRowArg[at] = 0;
        g_pgRowMenuTab[at] = -1;
        g_pgRowMenuIdx[at] = -1;
        g_pgRowPlacement[at] = 0;
        g_pgRowKind[at] = kRowButton;
        g_pgIsEdit[at] = false;
        g_pgRowChild[at] = (group >= 0);
        g_pgRowKids[at] = 0;
        g_pgRowSlot[at] = slot;
        g_pgRowHeight[at][0] = 0;
        g_pgRowTabIndex[at] = -1;
        g_pgRowSelected[at] = false;
        g_pgRowWidth[at][0] = 0;
        if (width != nullptr) {
            std::snprintf(g_pgRowWidth[at], sizeof(g_pgRowWidth[at]), "%s", width);
        }
        return static_cast<long>(at);
    };

    const auto beginRow = [&](const char* height) {
        const long at = newRow(nullptr);
        if (at < 0) {
            return;
        }
        if (height != nullptr) {
            std::snprintf(g_pgRowHeight[at], sizeof(g_pgRowHeight[at]), "%s", height);
        }
        group = static_cast<int>(at);
    };
    const auto endRow = [&]() {
        if (group >= 0) {
            g_pgRowKids[group] = static_cast<int>(rows) - group - 1;
            group = -1;
        }
    };

    const auto addItemAs = [&](int tab, size_t index, const char* width,
                               bool labelOnly) -> bool {
        const MenuItem* const item = schematicaRowOf(tab, index);
        if (item == nullptr) {
            return false;
        }
        const long at = newRow(width);
        if (at < 0) {
            return false;
        }
        if (labelOnly) {
            copyUtf8(g_pgTexts[at], kPageTextBytes, pageItemLabel(tab, *item));
        } else if (!schematicaRowTextOf(tab, index, g_pgTexts[at], kPageTextBytes)) {
            --rows;
            return false;
        }
        copyUtf8(g_pgLabels[at], kPageTextBytes, pageItemLabel(tab, *item));
        copyUtf8(g_pgHints[at], kPageTextBytes, pageItemValue(tab, *item));
        g_pgRowAct[at] = kActItem;
        g_pgRowMenuTab[at] = tab;
        g_pgRowMenuIdx[at] = static_cast<int>(index);
        g_pgRowPlacement[at] = (tab == 1) ? mod.selectedPlacement() : 0;
        if (item->kind == MenuItemKind::Text && item->getText && item->setText) {
            g_pgRowKind[at] = kRowEdit;
        } else if (item->kind == MenuItemKind::Number && item->getNumber && item->setNumber) {
            g_pgRowKind[at] = kRowSlider;
        } else if (item->kind == MenuItemKind::Toggle) {
            g_pgRowKind[at] = kRowToggle;
        } else {
            g_pgRowKind[at] = kRowButton;
        }
        g_pgIsEdit[at] = (g_pgRowKind[at] == kRowEdit);
        return true;
    };
    const auto addItem = [&](int tab, size_t index, const char* width = nullptr) -> bool {
        return addItemAs(tab, index, width, false);
    };

    const auto addPlain = [&](int kind, std::string_view text, const char* width = nullptr) {
        const long at = newRow(width);
        if (at < 0) {
            return;
        }
        copyUtf8(g_pgTexts[at], kPageTextBytes, text);
        g_pgRowKind[at] = kind;
    };

    const auto addGoto = [&](std::string_view text, int screen, std::uint64_t placement,
                             const char* width = nullptr) {
        const long at = newRow(width);
        if (at < 0) {
            return;
        }
        copyUtf8(g_pgTexts[at], kPageTextBytes, text);
        g_pgRowAct[at] = kActGoto;
        g_pgRowArg[at] = screen;
        g_pgRowPlacement[at] = placement;
        g_pgRowKind[at] = kRowButton;
    };

    struct TabDef {
        const char* key;
        const char* text;
        int screen;
    };
    static constexpr TabDef kMainTabs[] = {
        {"tsukuyomi.page.schematica.load", "Load", kScreenBlueprints},
        {"tsukuyomi.page.schematica.placements", "Placements", kScreenPlacements},
        {"tsukuyomi.page.schematica.configuration", "Configuration", kScreenSettings},
        {"tsukuyomi.page.schematica.layers", "Render Layers", kScreenLayers},
        {"tsukuyomi.page.schematica.area", "Area Selection", kScreenSelection}
    };
    static constexpr TabDef kPlaceTabs[] = {
        {"tsukuyomi.page.schematica.configure", "Configure", kScreenBlueprint},
        {"tsukuyomi.page.schematica.materials", "Material List", kScreenMaterials},
        {"tsukuyomi.page.schematica.verifier", "Verifier", kScreenVerifier}
    };
    const auto addTabStrip = [&](const TabDef* defs, size_t count, int screen) {
        const int before = slot;
        slot = kSlotTop;
        char width[12]{};
        std::snprintf(width, sizeof(width), "%u%%",
                      static_cast<unsigned>(100 / (count > 0 ? count : 1)));
        for (size_t t = 0; t < count; ++t) {
            const long at = newRow(width);
            if (at < 0) {
                break;
            }
            copyUtf8(g_pgTexts[at], kPageTextBytes, defs[t].text);
            g_pgTabTextKeys[at] = defs[t].key;
            g_pgRowKind[at] = kRowTab;
            g_pgRowAct[at] = kActGoto;
            g_pgRowArg[at] = defs[t].screen;
            g_pgRowTabIndex[at] = static_cast<int>(t);
            g_pgRowSelected[at] = (defs[t].screen == screen);
            if (g_pgRowSelected[at]) {
                g_pgTabSelected = static_cast<int>(t);
            }
        }
        slot = before;
    };

    const auto addBottomNav = [&](std::string_view backText, int backScreen) {
        const int before = slot;
        slot = kSlotBottom;
        if (backScreen != kScreenMenu) {
            addGoto(backText, backScreen, 0, "40%");
            addPlain(kRowDivider, {}, "20%");
        } else {
            addPlain(kRowDivider, {}, "60%");
        }
        addGoto(tr("schematicaMenu", "Schematica menu"), kScreenMenu, 0, "40%");
        slot = before;
    };

    const auto addAct = [&](std::string_view text, int act, int arg, const char* width) {
        const long at = newRow(width);
        if (at < 0) {
            return;
        }
        copyUtf8(g_pgTexts[at], kPageTextBytes, text);
        g_pgRowAct[at] = act;
        g_pgRowArg[at] = arg;
        g_pgRowKind[at] = kRowButton;
    };

    const auto addPick = [&](std::string_view text, int act, int arg, bool selected,
                             const char* width) {
        const long at = newRow(width);
        if (at < 0) {
            return;
        }
        copyUtf8(g_pgTexts[at], kPageTextBytes, text);
        g_pgRowAct[at] = act;
        g_pgRowArg[at] = arg;
        g_pgRowKind[at] = kRowPick;
        g_pgRowSelected[at] = selected;
    };

    const auto addColumns = [&](std::string_view name, std::string_view count, bool header, bool iconCol,
                                bool hasIcon, std::int32_t icon, int nameW,
                                std::string_view stacks = {}, std::string_view col3 = {},
                                std::string_view col4 = {}, const char* width = nullptr) {
        const long at = newRow(width);
        if (at < 0) {
            return;
        }
        g_pgCols[at][0][0] = 0;
        g_pgCols[at][1][0] = 0;
        const auto putText = [](char* dest, std::string_view src) {
            copyUtf8(dest, kPageTextBytes, src);
            if (dest[0] == '(') {
                dest[0] = '[';
            }
        };
        putText(g_pgTexts[at], name);
        putText(g_pgHints[at], count);
        if (!stacks.empty()) {
            putText(g_pgLabels[at], stacks);
        }
        if (!col3.empty()) {
            putText(g_pgCols[at][0], col3);
        }
        if (!col4.empty()) {
            putText(g_pgCols[at][1], col4);
        }
        g_pgRowArg[at] = header ? 1 : 0;
        g_pgRowKind[at] = kRowColumns;
        g_pgRowIconCol[at] = iconCol;
        g_pgRowHasIcon[at] = iconCol && hasIcon && !header;
        g_pgRowIcon[at] = icon;
        g_pgRowNameW[at] = nameW;
    };
    const auto nameWidthFor = [](size_t longest) {
        const int want = static_cast<int>(longest) * 6 + 24;
        return std::clamp(want, 96, 420);
    };

    const auto addFileRow=[&](std::size_t which) {
        const auto name = toUtf8(mod.fileName(which));
        int sx=0,sy=0,sz=0;std::size_t solid=0;
        const auto label = mod.fileInfo(which, sx, sy, sz, solid)
            ? std::format("{} [{} x {} x {}]", name, sx, sy, sz)
            : tr("fileNotLoaded", "%s [%s]", {name, tr("notLoaded", "not loaded yet")});
        beginRow(nullptr);
        addPlain(kRowLabel,label,"56%");
        for (int action=0;action<2;++action) {
            const auto row=newRow("22%");if(row<0)continue;
            const bool armed=action==1 && mod.deleteArmed() && mod.m_deleteArmedName==mod.fileName(which);
            copyUtf8(g_pgTexts[row], kPageTextBytes, action == 0 ? tr("load", "Load") :
                     armed ? tr("deleteConfirm", "Delete: sure?") : tr("delete", "Delete"));
            g_pgRowAct[row]=action==0?kActFileLoad:kActFileDelete;
            g_pgRowArg[row]=static_cast<int>(which);
        }
        endRow();
    };
    const auto addPlacementRow=[&](std::size_t which) {
        schematic::PlacementSpec p;
        if(!mod.placementSpec(mod.placementId(which),p))return;
        const auto mirror = p.mirror == schematic::Mirror::None ? tr("mirrorNone", "None") :
                            p.mirror == schematic::Mirror::X ? "X" : "Z";
        const auto label = std::format("{}{} ({}) {}, {}, {} [{}/{}]{}",
            mod.selectedPlacement() == p.id ? kColGreen : kColGray, toUtf8(p.name), toUtf8(p.schematic),
            p.x, p.y, p.z, p.rotation * 90, mirror, p.locked ? tr("lockedSuffix", " [Locked]") : "");
        addPlain(kRowLabel,label);
        beginRow(nullptr);
        const auto enabledRow=newRow("34%");
        if(enabledRow>=0) {
            copyUtf8(g_pgTexts[enabledRow], kPageTextBytes, p.enabled ? tr("enabledOn", "Enabled: ON") : tr("enabledOff", "Enabled: OFF"));
            g_pgRowAct[enabledRow]=kActShow;g_pgRowPlacement[enabledRow]=p.id;
        }
        addGoto(tr("configure", "Configure"),kScreenBlueprint,p.id,"33%");
        const auto remove=newRow("33%");
        if(remove>=0) {
            copyUtf8(g_pgTexts[remove], kPageTextBytes, tr("remove", "Remove"));
            g_pgRowAct[remove]=kActPlacementRemove;g_pgRowPlacement[remove]=p.id;
        }
        endRow();
    };

    const int screen = g_pgScreen.load(std::memory_order_relaxed);
    const auto pageStart = [&](std::size_t count) {
        const int last = count ? static_cast<int>((count - 1) / kListPageSize) : 0;
        const int page = std::clamp(g_listPages[screen].load(), 0, last);
        if (last) {
            beginRow(nullptr);
            if (page > 0) addPick(tr("previousPage", "< Previous"), kActListPage, page - 1, false, "50%");
            if (page < last) addPick(tr("nextPage", "Next >"), kActListPage, page + 1, false, "50%");
            endRow();
        }
        return static_cast<std::size_t>(page) * kListPageSize;
    };
    switch (screen) {
    case kScreenWaypoints: {
        auto& waypointsMod = Waypoints::instance();
        addPlain(kRowHeader, wp("newWaypoint", "New waypoint"));
        const auto nameRow = rows;
        if (addItem(Waypoints::kPageTab, 0)) {
            const auto* item = schematicaRowOf(Waypoints::kPageTab, 0);
            copyUtf8(g_pgHints[nameRow], kPageTextBytes, toUtf8(item->getText()));
        }
        addItem(Waypoints::kPageTab, 1);
        std::size_t colorCount = 0;
        const auto* colors = waypoints::palette(colorCount);
        const auto selectedColor = waypointsMod.draftColor();
        for (std::size_t i = 0; i < colorCount; ++i) {
            if (i % 8 == 0) beginRow(nullptr);
            const auto text = std::string(colors[i].code) + modtext::text(colors[i].colorKey, colors[i].name);
            addPick(text.c_str(), kActWaypoint, 100 + static_cast<int>(i), colors[i].rgb == selectedColor, "12%");
            if (i % 8 == 7) endRow();
        }
        beginRow("100%c");
        for (std::size_t i = 2; i < 5; ++i) addItem(Waypoints::kPageTab, i, "33%");
        endRow();
        beginRow(nullptr);
        addPick(wp("herePlayer", "Here (player)"), kActWaypoint, 1, false, "50%");
        addPick(wp("addWaypoint", "+ Add waypoint"), kActWaypoint, 0, false, "50%");
        endRow();
        addPlain(kRowDivider, {});
        const auto list = waypointsMod.pageRows();
        addPlain(kRowLabel, waypointsMod.hasWorld()
            ? wp("inDimension", "Waypoints in %s (%s)", {waypointsMod.currentDimension(), std::to_string(list.size())})
            : wp("waypointsNotSaved", "Waypoints (not saved on this server)"));
        const auto first = pageStart(list.size());
        for (auto shown = first; shown < std::min(list.size(), first + kListPageSize); ++shown) {
            const auto& row = list[shown];
            beginRow(nullptr);
            addPlain(kRowLabel, row.label, "60%");
            addPick(row.visible ? wp("shown", "Shown") : wp("hidden", "Hidden"), kActWaypoint, shown < 1000 ? 1000 + static_cast<int>(shown) : -1, row.visible, "20%");
            addPick("§c" + wp("remove", "Remove"), kActWaypoint, 2000 + static_cast<int>(shown), false, "20%");
            endRow();
        }
        break;
    }
    case kScreenSelection: {
        addTabStrip(kMainTabs,std::size(kMainTabs),kScreenSelection);
        const auto area=mod.areaSelection();
        g_selectionPageRevision=mod.selectionRevision();
        g_selectionPageUpdated=GetTickCount64();
        g_selectionPageActive.store(true);
        addItem(3,0);
        addPlain(kRowLabel,tr("boxes", "Boxes"));
        for (std::size_t i=0;i<area.boxes.size() && rows+22<kMaxPageRows;++i)
            addPick(area.boxes[i].name.c_str(),kActSelectionBox,static_cast<int>(i),static_cast<int>(i)==area.selected,"100%");
        beginRow(nullptr);
        addPick(tr("addBox", "+ Add box"),kActSelectionAction,2,false,"50%");
        addPick(tr("removeBox", "- Remove"),kActSelectionAction,4,false,"50%");
        endRow();
        for (int corner=0;corner<2;++corner) {
            addPlain(kRowLabel,corner==0?tr("cornerOne", "Corner 1"):tr("cornerTwo", "Corner 2"));
            beginRow("100%c");
            for (int a=0;a<3;++a) addItem(3,static_cast<std::size_t>(1+corner*3+a),"33%");
            endRow();
            beginRow(nullptr);
            addPick(tr("hereCrosshair", "Here (crosshair)"),kActSelectionAction,corner,false,"50%");
            addPick(tr("toPlayer", "To player"),kActSelectionAction,6+corner,false,"50%");
            endRow();
        }
        char text[kPageTextBytes]{};
        if (area.selected>=0 && static_cast<std::size_t>(area.selected)<area.boxes.size()) {
            selection::Area selected; selected.boxes.push_back(area.boxes[area.selected]);
            std::int32_t lo[3]{},hi[3]{};
            if (selected.boundsOf(lo,hi)) {
                copyUtf8(text, sizeof(text), tr("areaSize", "Size: %s x %s x %s (%s blocks)", {std::to_string(static_cast<long long>(hi[0]) - lo[0] + 1), std::to_string(static_cast<long long>(hi[1]) - lo[1] + 1), std::to_string(static_cast<long long>(hi[2]) - lo[2] + 1), std::to_string(selected.blockCount())}));
                addPlain(kRowLabel,text);
            }
        }
        copyUtf8(text, sizeof(text), tr("areaTotal", "Total: %s boxes, %s blocks", {std::to_string(area.boxes.size()), std::to_string(area.blockCount())}));
        addPlain(kRowLabel,text);
        addItem(3,7);
        if (area.originSet) { beginRow("100%c"); for (std::size_t i=8;i<11;++i) addItem(3,i,"33%"); endRow(); }
        addItem(3,11); addItem(3,12);
        addPlain(kRowLabel,"§7" + tr("areaNote", "Blocks only (block entities and entities are not saved)"));
        addPlain(kRowLabel,tr("areaHelp", "Set corners with keys, Here, or numeric fields."));
        const auto status=mod.selectionSaveStatus();
        if (!status.empty()) addPlain(kRowLabel,status.c_str());
        addBottomNav(modtext::text("tsukuyomi.clickgui.back", "< Back"), kScreenMenu);
        break;
    }
    case kScreenBlueprints: {
        addTabStrip(kMainTabs,std::size(kMainTabs),kScreenBlueprints);
        const auto count=mod.fileCount();
        const auto first = pageStart(count);
        for (auto i = first; i < std::min<std::size_t>(count, first + kListPageSize); ++i) addFileRow(i);
        if(count==0)addPlain(kRowLabel,tr("noSchematics", "No schematics: use Import schematic"));
        addItem(0,0);
        addBottomNav(tr("backMenu", "< Schematica menu"),kScreenMenu);
        break;
    }
    case kScreenPlacements: {
        addTabStrip(kMainTabs,std::size(kMainTabs),kScreenPlacements);
        if(!mod.inWorld())addPlain(kRowLabel,tr("notInWorld", "Not in a world"));
        else {
            if(!mod.placementsSaved())addPlain(kRowLabel,tr("placementsNotSaved", "Placements here are not saved"));
            const auto count = mod.placementCount();
            const auto first = pageStart(count);
            for (auto i = first; i < std::min<std::size_t>(count, first + kListPageSize); ++i) addPlacementRow(i);
        }
        addBottomNav(tr("backMenu", "< Schematica menu"),kScreenMenu);
        break;
    }
    case kScreenBlueprint: {
        addTabStrip(kPlaceTabs,std::size(kPlaceTabs),kScreenBlueprint);
        schematic::PlacementSpec p;
        if(!mod.placementSpec(mod.selectedPlacement(),p))addPlain(kRowLabel,tr("selectPlacement", "Select a placement first"));
        else {
            addItem(1,0);
            beginRow(nullptr);for(std::size_t i=1;i<=3;++i)addItem(1,i,"33%");endRow();
            addPlain(kRowHeader,tr("placementOrigin", "Placement origin"));
            beginRow("100%c");for(std::size_t i=4;i<=6;++i)addItem(1,i,"33%");endRow();
            addItem(1,7);
            beginRow(nullptr);for(std::size_t i=8;i<=10;++i)addItem(1,i,"33%");endRow();
            const auto status=mod.pasteStatus();
            if (!status.empty()) addPlain(kRowLabel,status.c_str());
            beginRow(nullptr);
            if (mod.pasting()) addAct(tr("stop", "Stop"),kActPasteStop,0,"100%");
            else {
                addAct(mod.pasteArmed(p.id)?tr("pasteAgain", "Paste again to confirm"):tr("paste", "Paste"),kActPaste,0,"100%");
                g_pgRowPlacement[rows-1]=p.id;
            }
            endRow();
            addPlain(kRowHeader,tr("placementGrid", "Placement grid (size 0 = enclosing size)"));
            addItem(1,11);
            for(std::size_t first=12;first<=18;first+=3) {beginRow("100%c");for(std::size_t i=first;i<first+3;++i)addItem(1,i,"33%");endRow();}
            beginRow(nullptr);addItem(1,21,"50%");addItem(1,22,"50%");endRow();
            addPlain(kRowHeader,tr("pasteSettings", "Paste schematic (creative; cheats/OP required)"));
            for (std::size_t i=23;i<=26;++i) addItem(1,i);
            addPlain(kRowLabel,tr("pasteNote", "Blocks only. Layer 1 (waterlogging) and block entity contents are omitted."));
        }
        g_pgPasteRevision.store(mod.pasteRevision());
        g_pgPasteArmed.store(mod.pasteArmed(mod.selectedPlacement()));
        g_pgPasteAwait.store(true); g_pgPasteUpdated=GetTickCount64();
        addBottomNav("< Placements",kScreenPlacements);
        break;
    }

    case kScreenMaterials: {
        addTabStrip(kPlaceTabs, std::size(kPlaceTabs), kScreenMaterials);
        const int at = selectedIndex(mod);
        g_pgMaterialRevision.store(mod.materialRevision());
        beginRow(nullptr);
        addPick(tr("thisPlacement", "This placement"), kActMatScope, 0, !mod.materialScopeAll(), "50%");
        addPick(tr("allPlacements", "All placements"), kActMatScope, 1, mod.materialScopeAll(), "50%");
        endRow();
        beginRow(nullptr);
        addAct(mod.materialListType() == Schematica::kMaterialAll ? tr("listAll", "List: All") : tr("listMissing", "List: Missing only"), kActMatList, 0, "32%");
        if (const long row = newRow("36%"); row >= 0) {
            g_pgRowKind[row] = kRowEdit;
            g_pgIsEdit[row] = true;
            g_pgRowAct[row] = kActMatMultiplier;
            copyUtf8(g_pgLabels[row], kPageTextBytes, tr("multiplier", "Multiplier"));
            std::snprintf(g_pgHints[row], kPageTextBytes, "%d", mod.materialMultiplier());
        }
        addPick(tr("hideAvailable", "Hide available"), kActMatHide, 0, mod.materialHideAvailable(), "32%");
        endRow();
        beginRow(nullptr);
        const std::string columns[] = {tr("item", "Item"), tr("total", "Total"), tr("missing", "Missing"), tr("available", "Available")};
        for (int column = 0; column < 4; ++column) {
            char text[kPageTextBytes]{};
            copyUtf8(text, sizeof(text), tr("sort", "Sort: %s%s", {columns[column], mod.materialSort() == column ? (mod.materialSortDescending() ? " v" : " ^") : ""}));
            addPick(text, kActMatSort, column, mod.materialSort() == column, "25%");
        }
        endRow();
        beginRow(nullptr);
        addAct(tr("refresh", "Refresh"), kActMatRefresh, 0, "25%");
        addAct(tr("writeToFile", "Write to file"), kActMatWrite, 0, "35%");
        char clear[kPageTextBytes]{};
        copyUtf8(clear, sizeof(clear), tr("clearIgnored", "Clear ignored (%s)", {std::to_string(mod.ignoredMaterialCount())}));
        addAct(clear, kActMatClear, 0, "40%");
        endRow();
        if (!writes::blocked("Schematica:collect")) {
            beginRow(nullptr);
            addPick(mod.materialAutoCollect() ? tr("autoCollectOn", "Auto collect from containers: ON") : tr("autoCollectOff", "Auto collect from containers: OFF"),
                    kActMatCollect, 0, mod.materialAutoCollect(), "100%");
            endRow();
        }
        const auto [done, total] = mod.materialItemProgress();
        g_pgMaterialAwait.store(done < total);
        g_pgMaterialEditAt = 0;
        if (done < total) {
            char progress[kPageTextBytes]{};
            copyUtf8(progress, sizeof(progress), tr("resolvingItems", "Resolving items... %s / %s", {std::to_string(done), std::to_string(total)}));
            addPlain(kRowLabel, progress);
        }
        std::size_t kinds = 0;
        const size_t left = (kMaxPageRows > rows + 10) ? (kMaxPageRows - rows - 10) : 0;
        const size_t room = left / 3;
        const auto list = (at >= 0 || mod.materialScopeAll())
                              ? mod.placementMaterials((at >= 0 ? mod.placementId(static_cast<size_t>(at)) : 0), room, &kinds)
                              : std::vector<Schematica::MaterialRow>{};
        std::vector<std::string> names;
        names.reserve(list.size());
        size_t longest = columns[0].size();
        for (const auto& one : list) {
            char name[kPageTextBytes]{};
            copyUtf8(name, sizeof(name), toUtf8(one.name));
            const char* body = name;
            if (const char* colon = std::strchr(name, ':'); colon != nullptr) {
                body = colon + 1;
            }
            std::string shown(body);
            const std::size_t nameLimit = one.noItem ? 20 : 30;
            if (shown.size() > nameLimit) {
                shown = shown.substr(0, utf8PrefixSize(shown, nameLimit - 3)) + "...";
            }
            if (one.noItem) shown = tr("noItem", "%s (no item)", {shown});
            longest = std::max(longest, shown.size());
            names.push_back(std::move(shown));
        }
        const int nameW = nameWidthFor(longest);
        {
            beginRow("19px");
            addColumns(columns[0], columns[1], true, true, false, 0, nameW, columns[2], columns[3],
                       {}, "88%");
            addPlain(kRowDivider, {}, "12%");
            endRow();
        }
        if (at < 0 && !mod.materialScopeAll()) {
            addPlain(kRowLabel, tr("pickSchematic", "- pick a schematic first"));
        } else if (list.empty() && done == total) {
            addPlain(kRowLabel, (mod.materialListType() == Schematica::kMaterialMissing)
                                    ? tr("nothingMissing", "- nothing missing (or nothing counted yet)")
                                    : tr("nothingLoaded", "- nothing loaded yet: turn Show on once"));
        }
        for (size_t i = 0; i < list.size(); ++i) {
            char count[24]{};
            std::snprintf(count, sizeof(count), "%llu", static_cast<unsigned long long>(list[i].count));
            char rawName[kPageTextBytes]{};
            copyAscii(rawName, sizeof(rawName), list[i].name.c_str());
            const std::string stacks = (list[i].stackSize > 0)
                                           ? stackcount::formatStacks(list[i].available, list[i].stackSize)
                                           : std::string(kColGray) + "-";
            char missing[24]{};
            if (!list[i].missingKnown) {
                std::snprintf(missing, sizeof(missing), "%s-", kColGray);
            } else if (list[i].missing == 0) {
                std::snprintf(missing, sizeof(missing), "%s0", kColGreen);
            } else {
                std::snprintf(missing, sizeof(missing), "%s%llu", kColAqua,
                              static_cast<unsigned long long>(list[i].missing));
            }
            char avail[kPageTextBytes]{};
            if (!list[i].availableKnown) {
                std::snprintf(avail, sizeof(avail), "%s-", kColGray);
            } else {
                const bool enough =
                    !list[i].missingKnown || list[i].available >= list[i].missing;
                std::snprintf(avail, sizeof(avail), "%s%llu (%s)", enough ? kColGreen : kColRed,
                              static_cast<unsigned long long>(list[i].available), stacks.c_str());
            }
            beginRow("19px");
            addColumns(names[i].c_str(), count, false, true, list[i].hasIcon,
                       list[i].iconIdAux, nameW, missing, avail, {}, "88%");
            addAct("X", kActMatIgnore, 0, "12%");
            if (rows > 0 && g_pgRowAct[rows - 1] == kActMatIgnore) {
                std::snprintf(g_pgHints[rows - 1], kPageTextBytes, "%s", rawName);
            }
            endRow();
        }
        if (kinds > list.size()) {
            char more[kPageTextBytes]{};
            copyUtf8(more, sizeof(more), tr("andMoreNotShown", "... and %s more (not shown)", {std::to_string(static_cast<unsigned>(kinds - list.size()))}));
            addPlain(kRowLabel, more);
        }
        addBottomNav(tr("backConfigure", "< Configure"), kScreenBlueprint);
        break;
    }
    case kScreenVerifier: {
        addTabStrip(kPlaceTabs, std::size(kPlaceTabs), kScreenVerifier);
        const auto report = mod.verifierReport();
        const auto selection = mod.verifierSelection();
        const bool all = mod.verifierScopeAll();
        g_pgVerifierSerial.store(report ? report->serial : 0);
        if (!report || !report->complete) g_pgVerifierAwait.store(true);
        beginRow(nullptr);
        addPick(tr("thisPlacement", "This placement"), kActVerScope, 0, !all, "50%");
        addPick(tr("allPlacements", "All placements"), kActVerScope, 1, all, "50%");
        endRow();
        char text[kPageTextBytes]{};
        beginRow(nullptr);
        addAct(tr("refresh", "Refresh"), kActVerRefresh, 0, "25%");
        copyUtf8(text, sizeof(text), tr("sectionsChecked", "Sections %s / %s checked", {std::to_string(report ? report->sectionsDone : 0), std::to_string(report ? report->sectionsTotal : 0)}));
        addPlain(kRowLabel, text, "75%"); endRow();
        if (!report || !report->complete) addPlain(kRowLabel, "§7" + tr("counting", "Counting... (counts update while you play)"));
        const struct { schematic::DiffKind kind; std::string label; const char* color; } kinds[] = {
            {schematic::DiffKind::Missing, tr("missing", "Missing"), kColAqua}, {schematic::DiffKind::Extra, tr("extra", "Extra"), kColPurple},
            {schematic::DiffKind::Wrong, tr("wrongBlock", "Wrong block"), kColRed}, {schematic::DiffKind::State, tr("wrongState", "Wrong state"), kColGold}};
        for (const auto& value : kinds) {
            const auto count = report ? report->counts[static_cast<std::size_t>(value.kind)] : 0;
            copyUtf8(text, sizeof(text), value.color + tr("kindCount", "%s %s", {value.label, std::to_string(count)}));
            addPick(text, kActVerKind, static_cast<int>(value.kind),
                selection.active && selection.kind == value.kind, nullptr);
        }
        if (all) copyUtf8(text, sizeof(text), kColGreen + tr("correctCount", "Correct %s", {std::to_string(report ? report->counts[0] : 0)}));
        else copyUtf8(text, sizeof(text), kColGray + tr("correctUnknown", "Correct -"));
        addPlain(kRowLabel, text);
        addPlain(kRowLabel, selection.active ? tr("selectedPairs", "Selected kind pairs (most first)") : tr("selectKind", "Select a kind to show pairs"));
        const auto shortName = [](const std::string& name) {
            auto result = name.starts_with("minecraft:") ? name.substr(10) : name;
            return result.substr(0, utf8PrefixSize(result, 18));
        };
        std::size_t shown = 0, total = 0;
        const schematicworld::VerifierPair* nearest = nullptr;
        if (report && selection.active) for (std::size_t i = 0; i < report->pairs.size(); ++i) {
            const auto& pair = report->pairs[i];
            if (pair.kind != selection.kind) continue;
            ++total;
            const bool picked = selection.pair && pair.wantEntry == selection.wantEntry && pair.real == selection.real;
            if ((!selection.pair || picked) && (!nearest || pair.nearestDist2 < nearest->nearestDist2)) nearest = &pair;
            if (rows + 12 >= kMaxPageRows) continue;
            const auto want = shortName(pair.wantName), real = shortName(pair.realName);
            std::snprintf(text, sizeof(text), "%s -> %s x%zu", want.c_str(), real.c_str(), pair.count);
            beginRow(nullptr);
            addPick(text, kActVerPair, static_cast<int>(i), picked, "88%");
            addAct("X", kActVerIgnore, static_cast<int>(i), "12%");
            endRow(); ++shown;
        }
        if (total > shown) {
            copyUtf8(text, sizeof(text), tr("andMore", "... and %s more", {std::to_string(total - shown)})); addPlain(kRowLabel, text);
        }
        if (nearest) {
            copyUtf8(text, sizeof(text), tr("nearest", "Nearest: %s %s %s (%s m)", {std::to_string(nearest->nearest[0]), std::to_string(nearest->nearest[1]), std::to_string(nearest->nearest[2]), std::format("{:.0f}", std::sqrt(nearest->nearestDist2))}));
            addPlain(kRowLabel, text);
        } else if (selection.active) addPlain(kRowLabel, tr("nearestUnknown", "Nearest: -"));
        beginRow(nullptr);
        addAct(tr("clearSelection", "Clear selection"), kActVerClearSel, 0, "50%");
        copyUtf8(text, sizeof(text), tr("clearIgnored", "Clear ignored (%s)", {std::to_string(mod.verifierIgnoredCount())}));
        addAct(text, kActVerClearIgnored, 0, "50%"); endRow();
        addBottomNav(tr("backConfigure", "< Configure"), kScreenBlueprint);
        break;
    }
    case kScreenSettings: {
        addTabStrip(kMainTabs, std::size(kMainTabs), kScreenSettings);
        addPlain(kRowHeader, tr("visuals", "Visuals"));
        for (size_t i = 1; i < kMaxPageRows; ++i) {
            if (!addItem(0, i)) {
                break;
            }
        }
        addBottomNav(tr("backMenu", "< Schematica menu"), kScreenMenu);
        break;
    }
    case kScreenLayers: {
        addTabStrip(kMainTabs, std::size(kMainTabs), kScreenLayers);
        const int layerMode = mod.layerMode();
        addPlain(kRowHeader, tr("renderLayer", "Render layer"));
        {
            const std::string kModeText[Schematica::kLayerModeCount] = {
                tr("layerAll", "All"), tr("layerSingle", "Single"), tr("layerBelow", "Below"), tr("layerAbove", "Above"), tr("layerRange", "Range")};
            beginRow(nullptr);
            for (int m = 0; m < Schematica::kLayerModeCount; ++m) {
                addPick(kModeText[m], kActLayerMode, m, m == layerMode, "20%");
            }
            endRow();
        }
        {
            static constexpr const char* kAxisText[3] = {"X", "Y", "Z"};
            const int axisNow = mod.layerAxis();
            beginRow(nullptr);
            addPlain(kRowLabel, tr("axis", "Axis"), "40%");
            for (int a = 0; a < 3; ++a) {
                addPick(kAxisText[a], kActLayerAxis, a, a == axisNow, "20%");
            }
            endRow();
        }
        if (layerMode == Schematica::kLayerSingle || layerMode == Schematica::kLayerBelow
            || layerMode == Schematica::kLayerAbove) {
            addItem(2, 2);
        } else if (layerMode == Schematica::kLayerRange) {
            beginRow("100%c");
            addItem(2, 3, "50%");
            addItem(2, 4, "50%");
            endRow();
        }
        {
            bool on = false;
            int axis = 1;
            int lo = 0;
            int hi = 0;
            mod.layerRangeOffsets(on, axis, lo, hi);
            const char axisName = (axis == 0) ? 'x' : ((axis == 2) ? 'z' : 'y');
            {
                int ox = 0;
                int oy = 0;
                int oz = 0;
                std::wstring who;
                char text[kPageTextBytes]{};
                if (mod.layerOrigin(ox, oy, oz, &who)) {
                    copyUtf8(text, sizeof(text), tr("offsetFrom", "Offset from: %s  [%s, %s, %s]", {toUtf8(who), std::to_string(ox), std::to_string(oy), std::to_string(oz)}));
                } else {
                    copyUtf8(text, sizeof(text), tr("offsetWorld", "Offset from: no schematic - using world coordinates"));
                }
                addPlain(kRowLabel, text);
            }
            char text[kPageTextBytes]{};
            constexpr int kFarShown = 1 << 20;
            const auto edge = [](char* into, size_t room, int value) {
                if (value <= -kFarShown || value >= kFarShown) {
                    std::snprintf(into, room, "...");
                } else {
                    std::snprintf(into, room, "%d", value);
                }
            };
            char lowText[16]{};
            char highText[16]{};
            edge(lowText, sizeof(lowText), lo);
            edge(highText, sizeof(highText), hi);
            if (!on) {
                copyUtf8(text, sizeof(text), tr("showingAll", "Showing: all layers"));
            } else {
                bool worldOn = false;
                int worldAxis = 1;
                int worldLo = 0;
                int worldHi = 0;
                mod.layerRange(worldOn, worldAxis, worldLo, worldHi);
                if (lo == hi) {
                    copyUtf8(text, sizeof(text), tr("showingSingle", "Showing: %1$s offset %2$s  [world %1$s = %3$s]", {std::string(1, axisName), lowText, std::to_string(worldLo)}));
                } else {
                    copyUtf8(text, sizeof(text), tr("showingRange", "Showing: %s <= %s offset <= %s  [world %s..%s]", {lowText, std::string(1, axisName), highText, std::to_string(worldLo), std::to_string(worldHi)}));
                }
            }
            addPlain(kRowLabel, text);
        }
        if (layerMode != Schematica::kLayerAll) {
            beginRow(nullptr);
            addItemAs(2, 5, "34%", true);
            addItem(2, 6, "33%");
            addItem(2, 7, "33%");
            endRow();
        }
        addBottomNav(tr("backMenu", "< Schematica menu"), kScreenMenu);
        break;
    }
    default: {
        char placements[kPageTextBytes]{};
        copyUtf8(placements, sizeof(placements), tr("schematicPlacementCount", "Schematic Placements (%s)", {std::to_string(static_cast<unsigned>(mod.placementCount()))}));
        beginRow(nullptr);
        addGoto(tr("loadSchematics", "Load schematics"),kScreenBlueprints,0,"50%");
        addGoto(placements,kScreenPlacements,0,"50%");
        endRow();
        const std::string kModeNames[Schematica::kLayerModeCount] = {
            tr("layerAll", "All"), tr("singleLayer", "Single layer"), tr("allBelow", "All below"), tr("allAbove", "All above"), tr("layerRangeLabel", "Layer range")};
        char layers[kPageTextBytes]{};
        copyUtf8(layers, sizeof(layers), tr("renderLayersMode", "Render Layers: %s", {kModeNames[std::clamp(mod.layerMode(), 0, Schematica::kLayerModeCount - 1)]}));
        beginRow(nullptr);
        addGoto(tr("configurationMenu", "Configuration menu"), kScreenSettings, 0, "50%");
        addGoto(layers, kScreenLayers, 0, "50%");
        endRow();
        beginRow(nullptr);
        addGoto(tr("area", "Area Selection"),kScreenSelection,0,"50%");
        endRow();
        addPlain(kRowDivider, {});
        {
            const size_t count = mod.placementCount();
            size_t shown = 0;
            for (size_t i = 0; i < count; ++i) {
                shown += placementEnabled(mod, i) ? 1 : 0;
            }
            char left[kPageTextBytes]{};
            char right[kPageTextBytes]{};
            copyUtf8(left, sizeof(left), tr("schematicsCount", "Schematics: %s", {std::to_string(static_cast<unsigned>(count))}));
            copyUtf8(right, sizeof(right), tr("shownCount", "Shown: %s", {std::to_string(static_cast<unsigned>(shown))}));
            beginRow("14px");
            addPlain(kRowLabel, left, "50%");
            addPlain(kRowLabel, right, "50%");
            endRow();
        }
        break;
    }
    }
    endRow();

    if (g_pgRowsDropped > 0) {
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("UiProbe.pageRowsLimit", std::format(L"UiProbe: the page ran out of row slots ({} row(s) dropped, cap {})",
                   g_pgRowsDropped, kMaxPageRows), "Some settings page rows were omitted: the row limit was reached");
        }
    }

    {
        const bool wide = (screen == kScreenMaterials) || (screen == kScreenVerifier)
                          || (screen == kScreenBlueprints) || (screen == kScreenPlacements);
        std::snprintf(g_pgBodyW, sizeof(g_pgBodyW), "%s", wide ? kBodyWideW : kBodyNarrowW);
        std::snprintf(g_pgBodyX, sizeof(g_pgBodyX), "%s", "0px");
    }

    return rows;
}

bool pageLeftRowSelected(size_t row)
{
    if (row >= g_ptCount) {
        return false;
    }
    if (g_ptKind[row] == kLeftTab) {
        return g_ptIndex[row] == g_pgTab.load(std::memory_order_relaxed);
    }
    return g_ptIndex[row] == selectedIndex(Schematica::instance());
}

const char* pageLeftLabel(size_t row)
{
    if (row >= kMaxLeftRows) return "";
    if (g_ptKind[row] != kLeftTab) return g_ptTexts[row];

    thread_local char shown[kPageTextBytes]{};
    const auto tab = static_cast<std::size_t>(g_ptIndex[row]);
    if (tab >= kMaxPageTabs) return g_ptTexts[row];
    copyUtf8(shown, sizeof(shown), modtext::text(kPageTabTexts[tab].key, g_ptTexts[row]));
    return shown;
}

const char* pageTabLabel(std::size_t row)
{
    if (row >= kMaxPageRows) return "";
    if (g_pgTabTextKeys[row] == nullptr) return g_pgTexts[row];
    thread_local char shown[kPageTextBytes]{};
    copyUtf8(shown, sizeof(shown), modtext::text(g_pgTabTextKeys[row], g_pgTexts[row]));
    return shown;
}

int pageLeftRowFromKey(const char* key)
{
    constexpr char kPrefix[] = "howtoplay.tk_pt";
    constexpr size_t kLen = sizeof(kPrefix) - 1;
    if (key == nullptr || std::strncmp(key, kPrefix, kLen) != 0) {
        return -1;
    }
    int row = -1;
    for (size_t d = kLen; key[d] >= '0' && key[d] <= '9'; ++d) {
        row = (row < 0 ? 0 : row) * 10 + (key[d] - '0');
    }
    return (row >= 0 && static_cast<size_t>(row) < kMaxLeftRows) ? row : -1;
}

int pageTabRowFromKey(const char* key)
{
    constexpr char kPrefix[] = "howtoplay.tk_pg";
    constexpr size_t kLen = sizeof(kPrefix) - 1;
    if (key == nullptr || std::strncmp(key, kPrefix, kLen) != 0) {
        return -1;
    }
    int row = -1;
    for (size_t d = kLen; key[d] >= '0' && key[d] <= '9'; ++d) {
        row = (row < 0 ? 0 : row) * 10 + (key[d] - '0');
    }
    if (row < 0 || static_cast<size_t>(row) >= kMaxPageRows) {
        return -1;
    }
    return (g_pgRowKind[row] == kRowTab) ? row : -1;
}

void buildPageTabTexts()
{
    {
        static unsigned long long lastScanAt = 0;
        const unsigned long long now = GetTickCount64();
        if (now - lastScanAt > 400) {
            lastScanAt = now;
            Schematica::instance().refreshFiles();
        }
    }
    size_t rows = 0;
    for (size_t i = 0; i < kLeftTabCount && rows < kMaxLeftRows; ++i) {
        std::snprintf(g_ptTexts[rows], kPageTextBytes, "%s", kPageTabTexts[i].english);
        g_ptKind[rows] = kLeftTab;
        g_ptIndex[rows] = static_cast<int>(i);
        ++rows;
    }

    Schematica& mod = Schematica::instance();
    const size_t count = mod.placementCount();
    for (size_t i = 0; i < count && rows < kMaxLeftRows; ++i) {
        const bool shown = placementEnabled(mod, i);
        copyUtf8(g_ptTexts[rows], kPageTextBytes, (shown ? "* " : " ") + toUtf8(placementName(mod, i)));
        g_ptKind[rows] = kLeftFile;
        g_ptIndex[rows] = static_cast<int>(i);
        ++rows;
    }
    if (count > kMaxPageFiles) {
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("UiProbe.leftRowsLimit", std::format(L"UiProbe: {} schematics found - only {} of them can be listed on the left",
                   count,
                   kMaxPageFiles), "Some settings page rows were omitted: the row limit was reached");
        }
    }
    g_ptCount = rows;
}

}
