#include "game/WaypointLogic.h"
#include "game/UiProbeInternal.h"

namespace tsukuyomi::uiprobe {

namespace {
bool pageLog()
{
    static std::atomic<int> lines{0};
    return lines.fetch_add(1, std::memory_order_relaxed) < 200;
}
}

constexpr char kCountColW[] = "72px";

constexpr char kStackColW[] = "108px";

constexpr char kRowLineTexture[] = "textures/ui/list_item_divider_line_light";

constexpr std::int64_t kIconLayer = 5;

const char* pageRowWidthOf(size_t i);

Part buildColumnsRow(size_t i, bool iconsUsable)
{
    const bool header = (g_pgRowArg[i] == 1);
    const bool iconCol = g_pgRowIconCol[i];
    const char* const rowH = header ? "16px" : (iconCol ? "18px" : "14px");
    const char* const outerH = header ? "17px" : (iconCol ? "19px" : "15px");
    const char* const textY = header ? "3px" : (iconCol ? "4px" : "2px");

    Part row;
    row.name = "r";
    row.def = "common.horizontal_stack_panel";
    row.overs.push_back(overPair("size", "100%", rowH));

    int nameW = (g_pgRowNameW[i] > 0) ? g_pgRowNameW[i] : 160;
    if (iconCol) {
        if (header) {
            nameW += 20;
        } else {
            Part ico;
            ico.name = "ico";
            if (g_pgRowHasIcon[i] && iconsUsable) {
                ico.def = "beacon.item_renderer";
                ico.overs.push_back(
                    overBag("property_bag", {overInt("#item_id_aux", g_pgRowIcon[i])}));
                ico.overs.push_back(overInt("layer", kIconLayer));
            } else {
                ico.def = "common.empty_panel";
            }
            ico.overs.push_back(overPair("size", "16px", "16px"));
            row.kids.push_back(std::move(ico));

            Part gap;
            gap.name = "gap";
            gap.def = "common.empty_panel";
            gap.overs.push_back(overPair("size", "4px", rowH));
            row.kids.push_back(std::move(gap));
        }
    }
    const auto cell = [&](const char* cellName, const char* text, const std::string& width,
                          bool right) {
        Part box;
        box.name = cellName;
        box.def = "common.empty_panel";
        box.overs.push_back(overPair("size", width, rowH));
        Part label;
        label.name = "t";
        label.def = "common.single_line_label";
        label.overs.push_back(overText("$single_line_label_text", text));
        label.overs.push_back(overPair("$single_line_label_offset", "2px", textY));
        if (right) {
            label.overs.push_back(overText("anchor_from", "top_right"));
            label.overs.push_back(overText("anchor_to", "top_right"));
        } else {
            label.overs.push_back(overPair("$size", "100%", "100%"));
            label.overs.push_back(overText("anchor_from", "top_left"));
            label.overs.push_back(overText("anchor_to", "top_left"));
        }
        box.kids.push_back(std::move(label));
        return box;
    };
    row.kids.push_back(cell("nm", g_pgTexts[i], std::to_string(nameW) + "px", false));
    row.kids.push_back(cell("ct", g_pgHints[i], kCountColW, true));
    if (g_pgLabels[i][0] != 0) {
        row.kids.push_back(cell("sk", g_pgLabels[i], g_pgRowIconCol[i] ? kCountColW : kStackColW, true));
    }
    if (g_pgCols[i][0][0] != 0) {
        row.kids.push_back(cell("c3", g_pgCols[i][0], g_pgRowIconCol[i] ? "180px" : kCountColW, true));
    }
    if (g_pgCols[i][1][0] != 0) {
        row.kids.push_back(cell("c4", g_pgCols[i][1], kCountColW, true));
    }

    Part line;
    line.name = "ln";
    line.def = "common.dialog_divider";
    line.overs.push_back(overPair("size", "100%", "1px"));
    line.overs.push_back(overText("texture", kRowLineTexture));
    line.overs.push_back(overInt("layer", kIconLayer));

    Part outer;
    outer.name = g_pgKeys[i];
    outer.def = "common.vertical_stack_panel";
    outer.overs.push_back(overPair("size", pageRowWidthOf(i), outerH));
    outer.kids.push_back(std::move(row));
    outer.kids.push_back(std::move(line));
    return outer;
}

Entry g_pgTgTrueRec{};

Entry g_pgTgFalseRec{};

bool g_pgTgRecsReady = false;

const char* pageRowWidthOf(size_t i)
{
    return (g_pgRowWidth[i][0] != 0) ? g_pgRowWidth[i] : kPageRowWidth;
}

std::string pageBorrowedDef(int kind)
{
    switch (kind) {
    case kRowSlider: return "settings_common.option_slider";
    case kRowToggle: return "settings_common.option_toggle";
    default:         return "settings_common.option_text_edit";
    }
}

Part buildPageRowPart(size_t i, size_t rows, bool iconsUsable)
{
    std::snprintf(g_pgKeys[i], kPageKeyBytes, "tk_pg%u", static_cast<unsigned>(i));
    const char* const width = pageRowWidthOf(i);
    const bool hasHeight = (g_pgRowHeight[i][0] != 0);

    if (g_pgRowKids[i] > 0) {
        Part row;
        row.name = g_pgKeys[i];
        row.def = "common.horizontal_stack_panel";
        row.overs.push_back(
            overPair("size", width, hasHeight ? g_pgRowHeight[i] : kPageRowHeight));
        for (int k = 1; k <= g_pgRowKids[i]; ++k) {
            const size_t at = i + static_cast<size_t>(k);
            if (at >= rows) {
                break;
            }
            row.kids.push_back(buildPageRowPart(at, rows, iconsUsable));
        }
        return row;
    }

    switch (g_pgRowKind[i]) {
    case kRowColumns:
        return buildColumnsRow(i, iconsUsable);

    case kRowTab: {
        Part p;
        p.name = g_pgKeys[i];
        p.def = kTabRowDef;
        p.overs.push_back(overText(kTabTopicVar, g_pgKeys[i]));
        const int forced = (g_pgRowTabIndex[i] == g_pgTabSelected)
                               ? 0
                               : (g_pgRowTabIndex[i] + 1);
        p.overs.push_back(overInt(kTabForcedVar, forced));
        p.overs.push_back(overPair("size", width, kTabRowHeight));
        return p;
    }

    case kRowHeader: {
        Part label;
        label.name = "t";
        label.def = "common.single_line_label";
        label.overs.push_back(overText("$single_line_label_text", g_pgTexts[i]));
        label.overs.push_back(overPair("$size", "100%", "13px"));

        Part line;
        line.name = "ln";
        line.def = "common.dialog_divider";
        line.overs.push_back(overPair("size", "100%", "1px"));
        line.overs.push_back(overText("texture", kRowLineTexture));
        line.overs.push_back(overInt("layer", kIconLayer));

        Part p;
        p.name = g_pgKeys[i];
        p.def = "common.vertical_stack_panel";
        p.overs.push_back(overPair("size", width, hasHeight ? g_pgRowHeight[i] : "18px"));
        p.kids.push_back(std::move(label));
        p.kids.push_back(std::move(line));
        return p;
    }

    case kRowDivider: {
        Part p;
        p.name = g_pgKeys[i];
        p.def = "common.empty_panel";
        p.overs.push_back(overPair("size", width, hasHeight ? g_pgRowHeight[i] : "8px"));
        return p;
    }

    case kRowLabel: {
        Part p;
        p.name = g_pgKeys[i];
        p.def = "common.single_line_label";
        p.overs.push_back(overText("$single_line_label_text", g_pgTexts[i]));
        p.overs.push_back(overPair("$size", width, hasHeight ? g_pgRowHeight[i] : "14px"));
        return p;
    }

    case kRowEdit:
    case kRowSlider:
    case kRowToggle: {
        std::snprintf(g_pgCtlNames[i], kPageKeyBytes, "settings_common.tk_pg%u",
                      static_cast<unsigned>(i));
        std::snprintf(g_pgBindNames[i], sizeof(g_pgBindNames[i]), "#tk_pg_%u",
                      static_cast<unsigned>(i));
        Part ctl;
        ctl.name = g_pgKeys[i];
        ctl.def = pageBorrowedDef(g_pgRowKind[i]);
        ctl.overs.push_back(overText(kSecCtlNameVar, g_pgCtlNames[i]));
        ctl.overs.push_back(overText(kSecBindNameVar, g_pgBindNames[i]));
        ctl.overs.push_back(overText(kSecLabelVar, g_pgLabels[i]));
        ctl.overs.push_back(overText(kNumHintVar, g_pgHints[i]));
        if (g_pgRowKind[i] == kRowToggle) {
            const MenuItem* const item = schematicaRow(i);
            const bool on = (item != nullptr) && item->toggleState();
            ctl.overs.push_back(overText(kTgTypeVar, on ? kTgTypeNone : kTgTypeGlobal));
            ctl.overs.push_back(overRaw(kTgDefaultVar, on ? g_pgTgTrueRec : g_pgTgFalseRec));
            ctl.overs.push_back(overText(kTgBindVar, kTgNoBind));
        }
        if (!g_pgRowChild[i]) {
            return ctl;
        }
        Part wrap;
        wrap.name = "hold";
        wrap.def = "common.empty_panel";
        wrap.overs.push_back(overPair("size", width, hasHeight ? g_pgRowHeight[i] : "100%c"));
        wrap.kids.push_back(std::move(ctl));
        return wrap;
    }

    default: {
        Part p;
        p.name = g_pgKeys[i];
        p.def = (g_pgRowKind[i] == kRowPick && !g_pgRowSelected[i])
                    ? "common_buttons.dark_text_button"
                    : "common_buttons.light_text_button";
        p.overs.push_back(overText(kOwnTextVar, g_pgTexts[i]));
        p.overs.push_back(overText(kPageExitVar, kPageExitId));
        p.overs.push_back(
            overPair("size", width, hasHeight ? g_pgRowHeight[i] : kPageRowHeight));
        return p;
    }
    }
}

void* buildSchematicaPage(void* self)
{
    g_pgBag.store(nullptr);
    g_pageArena.reset();
    if (!collectPageDonors(self, g_pgDonors)) {
        notice::failOnce("UiProbe.pageDonors", L"UiProbe: page templates unavailable; page construction stopped", "Settings page stopped: its templates could not be read");
        return nullptr;
    }
    forgetPageEditBoxes();
    for (size_t i = 0; i < kMaxPageRows; ++i) {
        g_pgLastText[i][0] = '\0';
        g_pgIsEdit[i] = false;
        g_pgRowKind[i] = kRowButton;
    }
    static const std::string kBaseSpace = "settings_common";
    static const std::string kBaseName = "dialog_content_fullscreen";
    void* base = nullptr;
    if (!lookupGuarded(self, &kBaseSpace, &kBaseName, base) || base == nullptr
        || !memory::isReadable(base, uitree::kValueWords * sizeof(std::uintptr_t))) {
        log().warn(L"UiProbe: could not look up the page base");
        return nullptr;
    }
    std::vector<Entry> baseEntries;
    std::uintptr_t baseCount = 0;
    if (!collectEntries(base, baseEntries, baseCount) || baseEntries.empty()
        || baseEntries.size() > static_cast<size_t>(kMaxOwnKeys)) {
        log().warn(L"UiProbe: could not walk the page base ({} keys)", baseEntries.size());
        return nullptr;
    }
    std::sort(baseEntries.begin(), baseEntries.end(),
              [](const Entry& a, const Entry& b) { return a.keyText < b.keyText; });

    const Entry* controls = nullptr;
    for (const Entry& one : baseEntries) {
        if (one.keyText == L"controls") {
            controls = &one;
            break;
        }
    }
    if (controls == nullptr
        || !memory::isReadable(reinterpret_cast<const void*>(controls->value), sizeof(g_pgVec))) {
        log().warn(L"UiProbe: the page base has no readable controls");
        return nullptr;
    }
    std::uintptr_t srcVec[4]{};
    std::memcpy(srcVec, reinterpret_cast<const void*>(controls->value), sizeof(srcVec));
    if (srcVec[1] <= srcVec[0]
        || !memory::isReadable(reinterpret_cast<const void*>(srcVec[0]), sizeof(std::uintptr_t))) {
        log().warn(L"UiProbe: the page base controls are empty");
        return nullptr;
    }
    std::uintptr_t firstElem = 0;
    std::memcpy(&firstElem, reinterpret_cast<const void*>(srcVec[0]), sizeof(firstElem));
    if (!memory::isReadable(reinterpret_cast<const void*>(firstElem), sizeof(std::uintptr_t) * kValueWords)) {
        log().warn(L"UiProbe: the first element of the page base is unreadable");
        return nullptr;
    }
    static const std::string kBtnSpace = "common_buttons";
    static const std::string kBtnName = "light_text_button";
    void* btn = nullptr;
    if (!lookupGuarded(self, &kBtnSpace, &kBtnName, btn) || btn == nullptr) {
        log().warn(L"UiProbe: could not look up the row button");
        return nullptr;
    }
    const Entry* tgTrue = nullptr;
    const Entry* tgFalse = nullptr;
    static std::vector<Entry> tgEntries;
    {
        static const std::string kTgSpace = "common";
        static const std::string kTgName = "toggle";
        void* tg = nullptr;
        std::uintptr_t tgCount = 0;
        tgEntries.clear();
        if (lookupGuarded(self, &kTgSpace, &kTgName, tg) && tg != nullptr
            && collectEntries(tg, tgEntries, tgCount)) {
            for (const Entry& one : tgEntries) {
                if (one.keyText == toUtf16(kTgTrueKey)) {
                    tgTrue = &one;
                } else if (one.keyText == toUtf16(kTgFalseKey)) {
                    tgFalse = &one;
                }
            }
        }
    }

    std::vector<Entry> btnEntries;
    std::uintptr_t btnCount = 0;
    if (!collectEntries(btn, btnEntries, btnCount) || btnEntries.empty()) {
        log().warn(L"UiProbe: could not walk the row button ({} keys)", btnEntries.size());
        return nullptr;
    }
    const Entry* textSrc = nullptr;
    for (const Entry& one : btnEntries) {
        if ((one.tag & 0xFF) == kTagString
            && memory::isReadable(reinterpret_cast<const void*>(one.value),
                                  sizeof(unsigned char[16]))) {
            textSrc = &one;
            break;
        }
    }
    if (textSrc == nullptr) {
        log().warn(L"UiProbe: the row button has no string value to copy ({} keys)",
                   btnEntries.size());
        return nullptr;
    }

    buildPageTabTexts();
    const size_t rows = buildPageTexts();
    if (rows == 0) {
        log().warn(L"UiProbe: the page has no rows (left {})", g_ptCount);
        return nullptr;
    }
    bool iconsUsable = false;
    {
        static const std::string kIconSpace = "beacon";
        static const std::string kIconName = "item_renderer";
        void* iconDef = nullptr;
        iconsUsable = g_pgDonors.ok && g_pgDonors.intTag != 0
                      && lookupGuarded(self, &kIconSpace, &kIconName, iconDef)
                      && iconDef != nullptr;
    }
    if (!iconsUsable) notice::failOnce("UiProbe.materialIcons", L"UiProbe: material icon definition unavailable; icons omitted", "Material icons are unavailable: their definition could not be read");
    g_pgTgRecsReady = false;
    if (tgTrue != nullptr && tgFalse != nullptr) {
        g_pgTgTrueRec = *tgTrue;
        g_pgTgFalseRec = *tgFalse;
        g_pgTgRecsReady = true;
    }

    if (!g_pgTgRecsReady) {
        notice::failOnce("UiProbe.toggleRecords", L"UiProbe: boolean donors unavailable; page construction stopped", "Settings page stopped: toggle values could not be read");
        return nullptr;
    }
    g_pgTopCount = 0;
    Part topBar;
    topBar.name = "tk_bar0";
    topBar.def = "common.horizontal_stack_panel";
    topBar.overs.push_back(overPair("size", "100%", kTabRowHeight));
    topBar.overs.push_back(overInt(kTabIndexVar, 0));
    Part bottomBar;
    bottomBar.name = "tk_bar1";
    bottomBar.def = "common.horizontal_stack_panel";
    bottomBar.overs.push_back(overPair("size", "100%", kPageRowHeight));
    for (size_t i = 0; i < rows; ++i) {
        if (g_pgRowChild[i]) {
            continue;
        }
        Part part = buildPageRowPart(i, rows, iconsUsable);
        if (g_pgRowSlot[i] == kSlotTop) {
            topBar.kids.push_back(std::move(part));
            continue;
        }
        if (g_pgRowSlot[i] == kSlotBottom) {
            bottomBar.kids.push_back(std::move(part));
            continue;
        }
        std::uintptr_t* const elem = buildPartElement(g_pageArena, g_pgDonors, part);
        if (elem == nullptr) {
            g_pgRowsDropped += rows - i;
            {
                static std::atomic_bool told{false};
                if (!told.exchange(true)) notice::failOnce("UiProbe.pageArenaLimit", std::format(L"UiProbe: the page ran out of room at row {} - {} row(s) dropped "
                       L"(arena {}/{} nodes, {}/{} words, {}/{} text)",
                       i, rows - i, g_pageArena.usedNodes(),
                       g_pageArena.capacityNodes(), g_pageArena.usedWords(),
                       g_pageArena.capacityWords(), g_pageArena.usedText(),
                       g_pageArena.capacityText()), "Some settings page rows were omitted: the page storage is full");
            }
            break;
        }
        g_pgElems[i] = reinterpret_cast<std::uintptr_t>(elem);
        g_pgTopElems[g_pgTopCount++] = g_pgElems[i];
    }
    const size_t topRows = topBar.kids.size();
    const size_t bottomRows = bottomBar.kids.size();
    std::memcpy(g_pgVec, srcVec, sizeof(g_pgVec));
    g_pgVec[0] = reinterpret_cast<std::uintptr_t>(&g_pgTopElems[0]);
    g_pgVec[1] = reinterpret_cast<std::uintptr_t>(&g_pgTopElems[g_pgTopCount]);
    g_pgVec[2] = reinterpret_cast<std::uintptr_t>(&g_pgTopElems[g_pgTopCount]);

    {
        static const std::string kVSpace = "common";
        static const std::string kVName = "vertical_stack_panel";
        void* vstack = nullptr;
        std::vector<Entry> vEntries;
        std::uintptr_t vCount = 0;
        g_ptListReady = false;
        if (lookupGuarded(self, &kVSpace, &kVName, vstack) && vstack != nullptr
            && collectEntries(vstack, vEntries, vCount) && !vEntries.empty()
            && vEntries.size() + 2 <= static_cast<size_t>(kMaxOwnKeys)) {
            std::uintptr_t* const listRows = g_pgVec;
            bool hasControls = false;
            bool hasSize = false;
            for (Entry& one : vEntries) {
                if (one.keyText == L"controls") {
                    one.value = reinterpret_cast<std::uintptr_t>(listRows);
                    hasControls = true;
                } else if (one.keyText == L"size") {
                    hasSize = true;
                }
            }
            if (!hasControls) {
                Entry one{};
                one.keyText = L"controls";
                one.key = controls->key;
                one.value = reinterpret_cast<std::uintptr_t>(listRows);
                one.tag = controls->tag;
                one.seq = controls->seq;
                vEntries.push_back(one);
            }
            if (!hasSize
                && buildStringPairArray(controls->value, firstElem, textSrc->value, "100%",
                                        "100%c", g_ptSizeRecs[0], g_ptSizeElems[0],
                                        g_ptSizeElemPtrs[0], g_ptSizeVec[0])) {
                Entry one{};
                one.keyText = L"size";
                one.key = reinterpret_cast<std::uintptr_t>(kPageSizeKey);
                one.value = reinterpret_cast<std::uintptr_t>(g_ptSizeVec[0]);
                one.tag = controls->tag;
                one.seq = controls->seq;
                vEntries.push_back(one);
            } else if (!hasSize) {
                notice::failOnce("UiProbe.pageSize", L"UiProbe: page size construction failed; page stopped", "Settings page stopped: its size could not be built");
                return nullptr;
            }
            std::sort(vEntries.begin(), vEntries.end(),
                      [](const Entry& a, const Entry& b) { return a.keyText < b.keyText; });
            for (size_t i = 0; i < vEntries.size(); ++i) {
                g_ptListNodes[i].key = vEntries[i].key;
                g_ptListNodes[i].value = vEntries[i].value;
                g_ptListNodes[i].tag = vEntries[i].tag;
                g_ptListNodes[i].seq = vEntries[i].seq;
            }
            finishMap(&g_ptListHead, g_ptListNodes, static_cast<int>(vEntries.size()),
                      g_ptListNodePtrs);
            if (memory::isReadable(vstack, sizeof(g_ptListValue))) {
                std::memcpy(g_ptListValue, vstack, sizeof(g_ptListValue));
                g_ptListValue[0] = reinterpret_cast<std::uintptr_t>(g_ptListNodePtrs);
                g_ptListReady = true;
            }
        }
    }

    std::vector<Part> stackKids;
    if (topRows > 0) {
        stackKids.push_back(std::move(topBar));
    }
    {
        Part scroll;
        scroll.name = "tk_col0";
        if (!g_ptListReady) {
            notice::failOnce("UiProbe.pageScroll", L"UiProbe: scrolling list could not be built; page stopped", "Settings page stopped: its scrolling list could not be built");
            return nullptr;
        }
        scroll.def = "common.scrolling_panel";
        scroll.overs.push_back(overText(kPtListVar, kPtListName));
        scroll.overs.push_back(overPair(kPtScrollSizeVar, "5px", "100% - 4px"));
        scroll.overs.push_back(overPair("size", "100%", "fill"));
        stackKids.push_back(std::move(scroll));
    }
    if (bottomRows > 0) {
        stackKids.push_back(std::move(bottomBar));
    }
    std::uintptr_t* const page = buildPartDefinition(
        self, g_pageArena, g_pgDonors, "common", "vertical_stack_panel",
        {overPair("offset", g_pgBodyX, kPageInsetY),
         overPair("size", g_pgBodyW, kPageBodyHeight)},
        stackKids);
    if (page == nullptr) {
        log().warn(L"UiProbe: could not build the page body (arena overflow = {})",
                   g_pageArena.overflowed() ? 1 : 0);
        return nullptr;
    }
    if (pageLog()) log().info(L"UiProbe: built the Schematica page (screen {}, {} row(s): {} top / {} body / "
               L"{} bottom, arena {}/{} nodes, {}/{} words, {}/{} text)",
               g_pgScreen.load(), rows, topRows, g_pgTopCount, bottomRows,
               g_pageArena.usedNodes(), g_pageArena.capacityNodes(), g_pageArena.usedWords(),
               g_pageArena.capacityWords(), g_pageArena.usedText(),
               g_pageArena.capacityText());
    return page;
}

void* substituteOwnPage(void* self, const void* space, const void* name)
{
    if (self == nullptr) {
        return nullptr;
    }

    if (g_ownKeyOpenAt.set()) {
        if (g_ownKeyOpenAt.passed(6000)) {
            g_ownKeyOpenAt.clear();
        } else {
            const std::wstring keySpace = readString(space);
            const std::wstring keyName = readString(name);
            if (keySpace == L"how_to_play_common" && keyName == L"dialog_content") {
                if (void* const page = buildSchematicaPage(self)) {
                    if (pageLog()) log().info(L"UiProbe: served our page inside How to Play");
                    return page;
                }
                g_pageBuildFailed.store(true);
                notice::failOnce("UiProbe.borrowedPage", L"UiProbe: borrowed screen page replacement failed; closing the screen", "Settings page could not be built; its screen was closed");
            }
            if (keySpace == L"how_to_play_common" && keyName == L"how_to_play_header") {
                std::lock_guard<std::mutex> guard(g_mutex);
                if (void* const header = buildHeader(self)) {
                    return header;
                }
                g_pageBuildFailed.store(true);
                notice::failOnce("UiProbe.borrowedHeader", L"UiProbe: borrowed screen header replacement failed; closing the screen", "Settings header could not be built; its screen was closed");
            }
        }
    }

    if (!g_ownNavInvokedAt.set() || g_ownNavInvokedAt.passed(4000)) {
        return nullptr;
    }
    const std::wstring spaceText = readString(space);

    if (spaceText != L"settings_common") {
        return nullptr;
    }
    {
        const std::wstring editName = readString(name);
        if (editName == L"tk_ptlist" && g_ptListReady) {
            return g_ptListValue;
        }
        if (editName.rfind(L"tk_pg", 0) == 0) {
            int which = 0;
            for (size_t d = 5; d < editName.size()
                               && editName[d] >= L'0' && editName[d] <= L'9'; ++d) {
                which = which * 10 + (editName[d] - L'0');
            }
            const int kind = (static_cast<size_t>(which) < kMaxPageRows)
                                 ? g_pgRowKind[which] : kRowEdit;
            static const std::string kEditSpace = "settings_common";
            const std::string kEditName = pageRowControlName(kind);
            void* ctl = nullptr;
            if (lookupGuarded(self, &kEditSpace, &kEditName, ctl) && ctl != nullptr) {
                static std::atomic<int> said{0};
                if (said.fetch_add(1) < 3) {
                    log().info(L"UiProbe: served the page edit box ({})", editName);
                }
                return ctl;
            }
            log().warn(L"UiProbe: could not look up option_text_edit_control");
            return nullptr;
        }
    }
    return nullptr;
}

constexpr std::ptrdiff_t kControlChildren = 0x098;

constexpr std::ptrdiff_t kControlPos = 0x10;

constexpr std::ptrdiff_t kControlRect = 0x40;

bool controlHitBy(std::uintptr_t control, float x, float y)
{
    if (control == 0) {
        return false;
    }
    const auto* posAt = reinterpret_cast<const char*>(control) + kControlPos;
    const auto* rectAt = reinterpret_cast<const char*>(control) + kControlRect;
    if (!memory::isReadable(posAt, sizeof(float) * 2)
        || !memory::isReadable(rectAt, sizeof(float) * 4)) {
        return false;
    }
    float pos[2]{};
    float rect[4]{};
    std::memcpy(pos, posAt, sizeof(pos));
    std::memcpy(rect, rectAt, sizeof(rect));
    const float x0 = pos[0];
    const float y0 = pos[1];
    if (!(rect[2] > 0.0f) || !(rect[3] > 0.0f)) {
        return false;
    }
    return x >= x0 && x < x0 + rect[2] && y >= y0 && y < y0 + rect[3];
}

std::uintptr_t childByName(std::uintptr_t control, const wchar_t* want)
{
    if (control == 0) {
        return 0;
    }
    const auto at = reinterpret_cast<const char*>(control) + kControlChildren;
    std::uintptr_t vec[3]{};
    if (!memory::copyGuarded(at, vec, sizeof(vec))) {
        return 0;
    }
    if (vec[0] == 0 || vec[1] <= vec[0] || vec[2] < vec[1]) {
        return 0;
    }
    const std::uintptr_t bytes = vec[1] - vec[0];
    if (bytes % sizeof(void*) != 0) {
        return 0;
    }
    const std::uintptr_t count = bytes / sizeof(void*);
    if (count == 0 || count > 48) {
        return 0;
    }
    std::uintptr_t children[48]{};
    if (!memory::copyGuarded(reinterpret_cast<const void*>(vec[0]), children,
                             static_cast<size_t>(bytes))) {
        return 0;
    }
    for (std::uintptr_t i = 0; i < count; ++i) {
        const std::uintptr_t child = children[i];
        if (child == 0) {
            continue;
        }
        const auto* nameAt = reinterpret_cast<const char*>(child) + kControlName;
        if (readString(nameAt) == want) {
            return child;
        }
    }
    return 0;
}

bool readStdString(const char* at, std::string& out, size_t cap, bool verifyText)
{
    char snapshot[0x20]{};
    if (!memory::copyGuarded(at, snapshot, sizeof(snapshot))) {
        return false;
    }
    std::uintptr_t len = 0;
    std::uintptr_t room = 0;
    std::memcpy(&len, snapshot + 0x10, sizeof(len));
    std::memcpy(&room, snapshot + 0x18, sizeof(room));
    if (len == 0 || room < 15 || room > 0x400 || len > room || len >= cap) {
        return false;
    }
    char buf[80]{};
    if (room > 15) {
        const char* text = nullptr;
        std::memcpy(&text, snapshot, sizeof(text));
        if (len >= sizeof(buf)
            || (verifyText && !memory::isReadable(text, static_cast<size_t>(len) + 1))
            || !memory::copyGuarded(text, buf, static_cast<size_t>(len) + 1)) {
            return false;
        }
    } else {
        std::memcpy(buf, snapshot, static_cast<size_t>(len));
    }
    buf[sizeof(buf) - 1] = '\0';
    out.assign(buf, static_cast<size_t>(len));
    return true;
}

bool findItemNameBinding(std::uintptr_t at, std::uintptr_t& elemOut, std::ptrdiff_t& nameAtOut)
{
    constexpr std::ptrdiff_t kBindSpan = 0x400;
    for (std::ptrdiff_t off = 0; off + 24 <= 0x160; off += sizeof(void*)) {
        if (off == kControlChildren) {
            continue;
        }
        const auto* head = reinterpret_cast<const char*>(at) + off;
        std::uintptr_t vec[3]{};
        if (!memory::copyGuarded(head, vec, sizeof(vec))) {
            continue;
        }
        if (vec[0] == 0 || vec[1] <= vec[0] || vec[2] < vec[1]) {
            continue;
        }
        const std::uintptr_t bytes = vec[1] - vec[0];
        if (bytes % sizeof(void*) != 0 || bytes > 0x200) {
            continue;
        }
        const std::uintptr_t count = bytes / sizeof(void*);
        if (count == 0 || count > 16) {
            continue;
        }
        std::uintptr_t elements[16]{};
        if (!memory::isReadable(reinterpret_cast<const void*>(vec[0]), static_cast<size_t>(bytes))
            || !memory::copyGuarded(reinterpret_cast<const void*>(vec[0]), elements,
                                    static_cast<size_t>(bytes))) {
            continue;
        }
        for (std::uintptr_t i = 0; i < count; ++i) {
            const std::uintptr_t elem = elements[i];
            if (elem == 0 || !memory::isReadable(reinterpret_cast<const void*>(elem), kBindSpan)) {
                continue;
            }
            for (std::ptrdiff_t s = 0; s + 0x20 <= kBindSpan; s += sizeof(void*)) {
                std::string name;
                if (readStdString(reinterpret_cast<const char*>(elem + s), name, 64, true)
                    && name == "#item_name") {
                    elemOut = elem;
                    nameAtOut = s;
                    return true;
                }
            }
        }
    }
    return false;
}

bool readEditBoxText(std::uintptr_t box, std::string& out, EditBoxBinding& bind)
{
    constexpr std::ptrdiff_t kBindSpan = 0x400;
    std::string name;
    if (bind.box != box || bind.elem == 0
        || !readStdString(reinterpret_cast<const char*>(bind.elem + bind.nameAt), name)
        || name != "#item_name") {
        const unsigned long long now = GetTickCount64();
        if (bind.box == box && bind.elem == 0 && bind.missedAt != 0 && now - bind.missedAt < 1000) {
            return false;
        }
        bind = EditBoxBinding{};
        bind.box = box;
        bind.missedAt = now;
        std::uintptr_t at = box;
        for (const wchar_t* step : {L"centering_panel", L"clipper_panel", L"display_text"}) {
            at = childByName(at, step);
            if (at == 0) {
                return false;
            }
        }
        std::uintptr_t elem = 0;
        std::ptrdiff_t nameAt = -1;
        if (!findItemNameBinding(at, elem, nameAt)) {
            return false;
        }
        bind.elem = elem;
        bind.nameAt = nameAt;
        bind.missedAt = 0;
    }
    const std::uintptr_t elem = bind.elem;
    const std::ptrdiff_t nameAt = bind.nameAt;
    for (std::ptrdiff_t s = nameAt + 0x20; s + 0x20 <= kBindSpan; s += sizeof(void*)) {
        std::string text;
        if (!readStdString(reinterpret_cast<const char*>(elem + s), text, 64, true)) {
            continue;
        }
        if (text.empty() || text.size() > 32) {
            continue;
        }
        bool numeric = true;
        for (const char c : text) {
            if ((c < '0' || c > '9') && c != '.' && c != '-' && c != '+') {
                numeric = false;
                break;
            }
        }
        if (!numeric) {
            continue;
        }
        out = text;
        return true;
    }
    return false;
}

bool readEditBoxFreeText(std::uintptr_t box, std::string& out, EditBoxBinding& bind)
{
    constexpr std::ptrdiff_t kBindSpan = 0x400;
    std::string numeric;
    if (readEditBoxText(box, numeric, bind)) {
        out = numeric;
        return true;
    }
    if (bind.box != box || bind.elem == 0) {
        return false;
    }
    std::vector<std::string> seen;
    for (std::ptrdiff_t s = bind.nameAt + 0x20; s + 0x20 <= kBindSpan; s += sizeof(void*)) {
        std::string text;
        std::uint32_t color{};
        if (!readStdString(reinterpret_cast<const char*>(bind.elem + s), text, 64, true) || text.empty()
            || (text.front() == '#' && !waypoints::parseColor(text, color))) {
            continue;
        }
        seen.push_back(std::move(text));
    }
    for (const std::string& candidate : seen) {
        if (std::count(seen.begin(), seen.end(), candidate) >= 2) {
            out = candidate;
            return true;
        }
    }
    return false;
}

bool readEditText(std::uintptr_t box, std::string& out, EditTextState& state)
{
    EditBoxBinding bind{state.box, state.elem, state.nameAt, state.missedAt};
    out.clear();
    const bool ok = readEditBoxFreeText(box, out, bind);
    state = {bind.box, bind.elem, bind.nameAt, bind.missedAt};
    if (!ok) {
        out.clear();
    }
    return ok;
}

void requestPageRebuild(bool closeItOurselves)
{
    forgetPageEditBoxes();
    const bool alreadyBooked = g_pgReopenAt.bookEarliest(kPageReopenDelayMs);
    if (closeItOurselves && !alreadyBooked) {
        g_pgReopenAt.clear();
        g_pgCloseDeadline.setIn(kPageCloseWaitMs);
        sendEscapeToGame();
    }
}

void pumpPagePress()
{
    oreui::pumpPatchFailure();
    if (g_pageClickSeen.load() && g_pageClickAt.passed(120)) finishPageHitCheck();
    if (g_pageBuildFailed.exchange(false)) {
        cancelPageReopen();
        g_ownKeyOpenAt.clear();
        sendEscapeToGame();
        return;
    }
    if (const int row = g_ptPressed.exchange(-1); row >= 0) {
        if (static_cast<size_t>(row) < g_ptCount) {
            if (g_ptKind[row] == kLeftTab) {
                const int tab = g_ptIndex[row];
                const int before = g_pgTab.exchange(tab);
                if (before != tab) {
                    if (pageLog()) log().info(L"UiProbe: page tab {} -> {} ({})", before, tab,
                               toUtf16(kPageTabTexts[tab].english));
                }
            } else {
                Schematica& mod = Schematica::instance();
                const int beforeAt = selectedIndex(mod);
                mod.selectPlacement(mod.placementId(static_cast<size_t>(g_ptIndex[row])));
                if (g_pgTab.load() == kEmptyTab) {
                    g_pgTab.store(1);
                }
                if (beforeAt != selectedIndex(mod)) {
                    if (pageLog()) log().info(L"UiProbe: selected blueprint {}",
                               placementName(mod, static_cast<size_t>(g_ptIndex[row])));
                }
            }
        }
        return;
    }

    const int idx = g_pgPressed.exchange(-1);
    if (idx < 0 || static_cast<size_t>(idx) >= kMaxPageRows) {
        return;
    }
    if (g_pgRowKind[idx] == kRowButton && !g_pgIsEdit[idx]) {
        forgetPageEditBoxes();
    }
    if (g_pgRowAct[idx] == kActGoto) {
        const int want = g_pgRowArg[idx];
        if (want < 0 || want >= kScreenCount) {
            return;
        }
        bool changed = false;
        if (g_pgRowPlacement[idx] != 0
            && Schematica::instance().selectedPlacement() != g_pgRowPlacement[idx]) {
            Schematica::instance().selectPlacement(g_pgRowPlacement[idx]);
            changed = true;
        }
        const int before = g_pgScreen.exchange(want);
        if (want == kScreenVerifier && before != want) {
            Schematica::instance().refreshVerifier(); g_pgVerifierAwait.store(true);
        }
        changed = changed || (before != want);
        if (!changed) {
            return;
        }
        (void)pageHeaderTitle();
        requestPageRebuild(g_pgRowKind[idx] == kRowTab);
        return;
    }
    if (g_pgRowAct[idx] == kActNone) {
        return;
    }
    if (g_pgRowAct[idx] == kActPaste || g_pgRowAct[idx] == kActPasteStop) {
        auto& mod=Schematica::instance();
        if (g_pgRowAct[idx] == kActPaste) mod.pressPaste(g_pgRowPlacement[idx]);
        else mod.stopPaste();
        requestPageRebuild(false); return;
    }
    if (g_pgRowAct[idx] >= kActVerScope && g_pgRowAct[idx] <= kActVerClearIgnored) {
        auto& mod = Schematica::instance();
        const auto serial = g_pgVerifierSerial.load();
        switch (g_pgRowAct[idx]) {
        case kActVerScope: mod.setVerifierScopeAll(g_pgRowArg[idx] != 0); g_pgVerifierAwait.store(true); break;
        case kActVerRefresh: mod.refreshVerifier(); g_pgVerifierAwait.store(true); break;
        case kActVerKind: mod.selectVerifierKind(static_cast<schematic::DiffKind>(g_pgRowArg[idx])); break;
        case kActVerPair: mod.selectVerifierPair(static_cast<std::size_t>(g_pgRowArg[idx]), serial); break;
        case kActVerIgnore: mod.ignoreVerifierPair(static_cast<std::size_t>(g_pgRowArg[idx]), serial); g_pgVerifierAwait.store(true); break;
        case kActVerClearSel: mod.clearVerifierSelection(); break;
        case kActVerClearIgnored: mod.clearVerifierIgnored(); g_pgVerifierAwait.store(true); break;
        default: break;
        }
        requestPageRebuild(g_pgRowKind[idx] == kRowPick);
        return;
    }
    if (g_pgRowAct[idx] == kActMatCollect) {
        Schematica::instance().toggleMaterialAutoCollect();
        requestPageRebuild(g_pgRowKind[idx] == kRowPick);
        return;
    }
    if (g_pgRowAct[idx] >= kActMatScope && g_pgRowAct[idx] <= kActMatMultiplier) {
        auto& mod = Schematica::instance();
        switch (g_pgRowAct[idx]) {
        case kActMatScope: mod.setMaterialScopeAll(g_pgRowArg[idx] != 0); break;
        case kActMatHide: mod.toggleMaterialHideAvailable(); break;
        case kActMatSort: mod.setMaterialSort(g_pgRowArg[idx]); break;
        case kActMatMultiplier: return;
        default: break;
        }
        requestPageRebuild(g_pgRowKind[idx] == kRowPick);
        return;
    }
    if (g_pgRowAct[idx] >= kActMatList && g_pgRowAct[idx] <= kActMatIgnore) {
        Schematica& mod = Schematica::instance();
        switch (g_pgRowAct[idx]) {
        case kActMatList:
            mod.cycleMaterialListType();
            break;
        case kActMatRefresh:
            mod.askMaterialRefresh();
            g_pgMaterialAwait.store(true);
            break;
        case kActMatWrite: {
            const int which = selectedIndex(mod);
            std::wstring path;
            if ((which >= 0 || mod.materialScopeAll()) && mod.writeMaterialList(path)) {
                log().success(L"UiProbe: wrote the material list to {}", path);
            } else {
                log().warn(L"UiProbe: could not write the material list");
            }
            break;
        }
        case kActMatClear:
            mod.clearIgnoredMaterials();
            break;
        case kActMatIgnore: {
            if (g_pgHints[idx][0] != 0) {
                mod.toggleMaterialIgnored(toUtf16(g_pgHints[idx]));
            }
            break;
        }
        default:
            break;
        }
        requestPageRebuild(false);
        return;
    }
    if (g_pgRowAct[idx] == kActLayerMode || g_pgRowAct[idx] == kActLayerAxis) {
        Schematica& mod = Schematica::instance();
        const bool isMode = (g_pgRowAct[idx] == kActLayerMode);
        const int before = isMode ? mod.layerMode() : mod.layerAxis();
        if (before == g_pgRowArg[idx]) {
            return;
        }
        if (isMode) {
            mod.setLayerMode(g_pgRowArg[idx]);
        } else {
            mod.setLayerAxis(g_pgRowArg[idx]);
        }
        if (pageLog()) log().info(L"UiProbe: render layer {} {} -> {}", isMode ? L"mode" : L"axis", before,
                   g_pgRowArg[idx]);
        requestPageRebuild(false);
        return;
    }
    if(g_pgRowAct[idx]==kActFileLoad || g_pgRowAct[idx]==kActFileDelete) {
        auto& mod=Schematica::instance();const auto which=static_cast<std::size_t>(g_pgRowArg[idx]);
        if(g_pgRowAct[idx]==kActFileLoad)mod.loadFileAsPlacement(which);
        else mod.pressDeleteFile(which);
        requestPageRebuild(false);return;
    }
    if (g_pgRowAct[idx]==kActSelectionBox) {
        const int picked=g_pgRowArg[idx];
        Schematica::instance().editSelection([picked](auto& area) {
            if (picked>=0 && static_cast<std::size_t>(picked)<area.boxes.size()) area.selected=picked;
        });
        requestPageRebuild(false); return;
    }
    if (g_pgRowAct[idx]==kActSelectionAction) {
        Schematica::instance().selectionAction(g_pgRowArg[idx]);
        requestPageRebuild(false); return;
    }
    if (g_pgRowAct[idx] == kActListPage) {
        const int screen = g_pgScreen.load();
        if (screen >= 0 && screen < kScreenCount) g_listPages[screen].store(g_pgRowArg[idx]);
        requestPageRebuild(false);
        return;
    }
    if (g_pgRowAct[idx] == kActWaypoint) {
        if (g_pgRowArg[idx] < 0)
            notice::failOnce("Waypoints.showIndex", L"Waypoints: row index exceeds the toggle range", "This waypoint cannot be toggled");
        else Waypoints::instance().pageAction(g_pgRowArg[idx]);
        requestPageRebuild(false); return;
    }
    if(g_pgRowAct[idx]==kActPlacementRemove) {
        Schematica::instance().removePlacement(g_pgRowPlacement[idx]);requestPageRebuild(false);return;
    }
    if (g_pgRowAct[idx] == kActShow) {
        auto& mod=Schematica::instance();schematic::PlacementSpec p;
        if(mod.placementSpec(g_pgRowPlacement[idx],p))mod.setPlacementEnabled(p.id,!p.enabled);
        requestPageRebuild(false);return;
    }

    MenuItem* const row = schematicaRow(static_cast<size_t>(idx));
    if (row == nullptr) {
        log().warn(L"UiProbe: page row {} has no item", idx);
        return;
    }
    if (g_pgIsEdit[idx]) {
        return;
    }
    if (g_pgRowKind[idx] == kRowSlider) {
        return;
    }
    if (g_pgRowPlacement[idx] != 0
        && Schematica::instance().selectedPlacement() != g_pgRowPlacement[idx]) {
        Schematica::instance().selectPlacement(g_pgRowPlacement[idx]);
    }
    const std::wstring before = row->labelText() + L" = " + row->valueText();
    const size_t countBefore = Schematica::instance().placementCount();
    if (row->activate) {
        row->activate();
    }
    if (Schematica::instance().placementCount() < countBefore) {
        g_pgTab.store(kEmptyTab);
        g_pgScreen.store(kScreenPlacements);
    }
    char englishAfter[kPageTextBytes]{};
    schematicaRowTextEnglish(static_cast<size_t>(idx), englishAfter, sizeof(englishAfter));
    if (pageLog()) log().info(L"UiProbe: page row {} pressed ({} -> {})", idx, before,
               toUtf16(englishAfter));

    const std::wstring after = row->labelText() + L" = " + row->valueText();
    const bool layerRow = (g_pgRowMenuTab[idx] == 2);
    if (after == before && g_pgRowKind[idx] != kRowToggle && !layerRow) {
        return;
    }
    const bool needsSelfClose = (g_pgRowKind[idx] != kRowButton);
    requestPageRebuild(needsSelfClose);
}

void pumpPageReopen()
{
    if (g_pgCloseDeadline.set()) {
        if (!g_pgCloseDeadline.due()) {
            return;
        }
        g_pgCloseDeadline.clear();
        log().warn(L"UiProbe: no close signal after {} ms, reopening the page",
                   kPageCloseWaitMs);
        openOwnPage(true);
        g_pgReopenAt.clear();
        return;
    }
    if (!g_pgReopenAt.due()) {
        return;
    }
    g_pgReopenAt.clear();
    openOwnPage(true);
}

void pumpPageEntry()
{
    static unsigned long long lastPoll = 0;
    const unsigned long long at = GetTickCount64();
    if (lastPoll != 0 && at - lastPoll < 50) {
        return;
    }
    lastPoll = at;
    Schematica& mod = Schematica::instance();
    const auto keepEditing = mod.selectedPlacement();
    auto nowEditing = keepEditing;
    for (size_t i = 0; i < kMaxPageRows; ++i) {
        if (!g_pgIsEdit[i]) {
            continue;
        }
        const std::uintptr_t box = g_pgCtl[i].load();
        if (box == 0) {
            continue;
        }
        wchar_t want[24]{};
        std::swprintf(want, 24, L"tk_pg%u", static_cast<unsigned>(i));
        const size_t wantLen = std::wcslen(want);
        const std::wstring name = readString(reinterpret_cast<const char*>(box) + kControlName);
        if (name.size() < wantLen || name.compare(name.size() - wantLen, wantLen, want) != 0) {
            g_pgCtl[i].store(0);
            continue;
        }
        std::string text;
        MenuItem* const row = schematicaRow(i);
        const bool freeText = row != nullptr && row->textInput == TextInputKind::FreeText;
        if (!(freeText ? readEditBoxFreeText(box, text, g_pgBind[i]) : readEditBoxText(box, text, g_pgBind[i]))
            || text.empty()) {
            continue;
        }
        if (std::strncmp(text.c_str(), g_pgLastText[i], kPageTextBytes) == 0) {
            continue;
        }
        std::snprintf(g_pgLastText[i], kPageTextBytes, "%s", text.c_str());
        if (g_pgRowAct[i] == kActMatMultiplier) {
            int value = 0;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            if (parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size())
                mod.setMaterialMultiplier(value);
            g_pgMaterialAwait.store(true);
            g_pgMaterialEditAt = at;
            continue;
        }
        if (row == nullptr || !row->setText) {
            continue;
        }
        if (g_pgRowPlacement[i] != 0 && nowEditing != g_pgRowPlacement[i]) {
            mod.selectPlacement(g_pgRowPlacement[i]);
            nowEditing = g_pgRowPlacement[i];
        }
        row->setText(toUtf16(text));
        if (g_pgRowMenuTab[i]==3) g_selectionPageTypedAt.store(GetTickCount64());
        if (g_pgRowMenuTab[i] != Waypoints::kPageTab)
            if (pageLog()) log().info(L"UiProbe: page row {} typed", i);
    }
    if (nowEditing != keepEditing && keepEditing != 0) {
        mod.selectPlacement(keepEditing);
    }
}

constexpr std::uintptr_t kSliderRaw = 0x38;

constexpr std::uintptr_t kSliderStep = 0x3C;

constexpr std::uintptr_t kSliderSteps = 0x40;

constexpr std::uintptr_t kSliderFlags = 0x58;

float g_pgLastSlider[kMaxPageRows]{};

constexpr std::ptrdiff_t kSliderOwner = 0x88;

int pageSliderRowOf(void* self)
{
    if (self == nullptr || !memory::isReadable(reinterpret_cast<const char*>(self) + 8, 8)) {
        return -1;
    }
    const void* const ctl =
        *reinterpret_cast<void* const*>(reinterpret_cast<const char*>(self) + 8);
    if (ctl == nullptr || !memory::isReadable(reinterpret_cast<const char*>(ctl) + kSliderOwner, 8)) {
        return -1;
    }
    const void* const owner =
        *reinterpret_cast<void* const*>(reinterpret_cast<const char*>(ctl) + kSliderOwner);
    if (owner == nullptr
        || !memory::isReadable(reinterpret_cast<const char*>(owner) + kControlName, 0x20)) {
        return -1;
    }
    const std::wstring name = readString(reinterpret_cast<const char*>(owner) + kControlName);
    const size_t at = name.rfind(L"tk_pg");
    if (at == std::wstring::npos) {
        return -1;
    }
    int row = -1;
    for (size_t d = at + 5; d < name.size() && name[d] >= L'0' && name[d] <= L'9'; ++d) {
        row = (row < 0 ? 0 : row) * 10 + (name[d] - L'0');
    }
    return (row >= 0 && static_cast<size_t>(row) < kMaxPageRows) ? row : -1;
}

void writeSliderRatio(void* self, float ratio)
{
    if (!memory::isReadable(reinterpret_cast<const char*>(self) + kSliderFlags, 8)) {
        return;
    }
    unsigned char flags = 0;
    std::memcpy(&flags, reinterpret_cast<const char*>(self) + kSliderFlags, sizeof(flags));
    std::memcpy(reinterpret_cast<char*>(self) + kSliderRaw, &ratio, sizeof(ratio));
    if ((flags & 1u) != 0) {
        std::int32_t steps = 0;
        std::memcpy(&steps, reinterpret_cast<const char*>(self) + kSliderSteps, sizeof(steps));
        if (steps > 1) {
            const std::int32_t step = static_cast<std::int32_t>(
                std::lround(static_cast<double>(ratio) * (steps - 1)));
            const std::int32_t clamped = std::clamp(step, 0, steps - 1);
            std::memcpy(reinterpret_cast<char*>(self) + kSliderStep, &clamped, sizeof(clamped));
        }
    }
}

bool g_pgSliderSeeded[kMaxPageRows]{};

void forgetPageSliders()
{
    for (size_t i = 0; i < kMaxPageRows; ++i) {
        g_pgSliderSeeded[i] = false;
        g_pgLastSlider[i] = -1.0F;
    }
}

bool onSliderPublishImpl(void* self, float value, float& reseed)
{
    const int row = pageSliderRowOf(self);
    if (row < 0 || g_pgRowKind[row] != kRowSlider) {
        return false;
    }
    MenuItem* const item = schematicaRow(static_cast<size_t>(row));
    if (item == nullptr || !item->setNumber || !item->getNumber) {
        return false;
    }
    const float low = item->numberMin;
    const float high = item->numberMax;
    if (!(high > low)) {
        return false;
    }

    const float want = std::clamp((item->getNumber() - low) / (high - low), 0.0F, 1.0F);
    if (!g_pgSliderSeeded[row]) {
        g_pgSliderSeeded[row] = true;
        g_pgLastSlider[row] = want;
        if (std::fabs(value - want) < 0.0005F) {
            return false;
        }
        writeSliderRatio(self, want);
        reseed = want;
        return true;
    }

    if (!(value >= 0.0F) || value > 1.0F) {
        return false;
    }
    if (std::fabs(value - g_pgLastSlider[row]) < 0.0005F) {
        return false;
    }
    g_pgLastSlider[row] = value;
    const float made = low + value * (high - low);
    item->setNumber(made);
    if (pageLog()) log().info(L"UiProbe: {} set to {}", item->labelText(), made);
    return false;
}

void onPageBag(void* bag)
{
    g_pgBag.store(bag);
}

float g_pgToldToggle[kMaxPageRows]{};

bool g_pgToldOnce[kMaxPageRows]{};

float g_ptTold[kMaxLeftRows]{};

bool g_ptToldOnce[kMaxLeftRows]{};

void pumpToggleState()
{
    static unsigned long long lastPoll = 0;
    const unsigned long long at = GetTickCount64();
    if (lastPoll != 0 && at - lastPoll < 50) {
        return;
    }
    lastPoll = at;
    void* const holder = g_pgBag.load();
    std::byte holderHead[32]{};
    if (!memory::copyGuarded(holder, holderHead, sizeof(holderHead))) {
        return;
    }
    Schematica& mod = Schematica::instance();
    const auto keepEditing = mod.selectedPlacement();
    auto nowEditing = keepEditing;
    for (size_t i = 0; i < kMaxPageRows; ++i) {
        if (g_pgRowKind[i] != kRowToggle) {
            continue;
        }
        const MenuItem* const item = schematicaRow(i);
        if (item == nullptr) {
            continue;
        }
        if (g_pgRowPlacement[i] != 0 && nowEditing != g_pgRowPlacement[i]) {
            mod.selectPlacement(g_pgRowPlacement[i]);
            nowEditing = g_pgRowPlacement[i];
        }
        const float want = item->toggleState() ? 1.0F : 0.0F;
        if (g_pgToldOnce[i] && g_pgToldToggle[i] == want) {
            continue;
        }
        char name[24]{};
        const int len = std::snprintf(name, sizeof(name), "#tk_pg_%u",
                                      static_cast<unsigned>(i));
        if (len <= 0) {
            continue;
        }
        if (!hooks::setUiBagNumber(holder, name, static_cast<size_t>(len), want)) {
            break;
        }
        g_pgToldToggle[i] = want;
        g_pgToldOnce[i] = true;
    }
    if (nowEditing != keepEditing && keepEditing != 0) {
        mod.selectPlacement(keepEditing);
    }

    for (size_t t = 0; t < g_ptCount; ++t) {
        const float want = pageLeftRowSelected(t) ? 1.0F : 0.0F;
        if (g_ptToldOnce[t] && g_ptTold[t] == want) {
            continue;
        }
        const int len = std::snprintf(g_ptBindNames[t], sizeof(g_ptBindNames[t]), "#tk_pt_%u",
                                      static_cast<unsigned>(t));
        if (len <= 0) {
            continue;
        }
        if (!hooks::setUiBagNumber(holder, g_ptBindNames[t], static_cast<size_t>(len), want)) {
            return;
        }
        g_ptTold[t] = want;
        g_ptToldOnce[t] = true;
    }
}

void forgetToggleState()
{
    for (size_t i = 0; i < kMaxPageRows; ++i) {
        g_pgToldOnce[i] = false;
    }
    for (size_t t = 0; t < kMaxLeftRows; ++t) {
        g_ptToldOnce[t] = false;
    }
}

bool onSliderPublish(void* self, float value, float& reseed)
{
    if (self == nullptr) {
        return false;
    }
    return onSliderPublishImpl(self, value, reseed);
}

bool openWaypointPage()
{
    const int before = g_pgScreen.load();
    if (before >= kScreenMenu && before < kScreenWaypoints) g_pgLastSchematicaScreen.store(before);
    g_pgScreen.store(kScreenWaypoints);
    g_waypointOpening = true;
    const bool opened = openOwnPage(false);
    g_waypointOpening = false;
    if (!opened) g_pgScreen.store(before);
    return opened;
}

bool openOwnPage(bool force)
{
    static std::atomic<unsigned long long> lastAt{0};
    const unsigned long long now = GetTickCount64();
    if (!force && now - lastAt.load() < 500) {
        return false;
    }
    lastAt.store(now);
    if (!force) {
        Schematica& mod = Schematica::instance();
        const int beforeAt = selectedIndex(mod);
        const std::wstring beforeName =
            (beforeAt >= 0) ? placementName(mod, static_cast<size_t>(beforeAt)) : std::wstring{};
        mod.refreshFiles();
        const int afterAt = selectedIndex(mod);
        const std::wstring afterName =
            (afterAt >= 0) ? placementName(mod, static_cast<size_t>(afterAt)) : std::wstring{};
        int screen = g_pgScreen.load();
        const int was = screen;
        if (screen == kScreenWaypoints && !g_waypointOpening) {
            const int previous = g_pgLastSchematicaScreen.load();
            screen = previous >= kScreenMenu && previous < kScreenWaypoints ? previous : kScreenMenu;
        }
        const bool perBlueprint = screen == kScreenBlueprint || screen == kScreenMaterials
                                  || screen == kScreenVerifier;
        if (screen < 0 || screen >= kScreenCount) {
            screen = kScreenMenu;
        } else if (perBlueprint && (afterName.empty() || afterName != beforeName)) {
            screen = kScreenPlacements;
        }
        if (screen != was) {
            g_pgScreen.store(screen);
        }
        (void)pageHeaderTitle();
    }
    g_ownNavInvokedAt.stamp();

    g_pageBuildFailed.store(false);
    g_ownKeyOpenAt.stamp();
    if (hooks::callOpenHowToPlayScreen()) {
        if (pageLog()) log().info(L"UiProbe: opened the borrowed How to Play screen for the page");
        return true;
    }
    g_ownKeyOpenAt.clear();
    {
        static std::atomic_bool nbTold{false};
        if (!nbTold.exchange(true)) notice::failOnce("UiProbe.CouldNotOpenAScreenNoClientInstance", L"UiProbe: could not open a screen (no client instance yet?)", "Settings page could not be opened: no client instance yet");
    }
    return false;
}

bool refreshOwnPage()
{
    if (findRegistryComponent(kOwnNavId) == nullptr) {
        return false;
    }
    return openOwnPage();
}

}
