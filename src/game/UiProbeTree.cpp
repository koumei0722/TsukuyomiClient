#include "game/UiProbeInternal.h"
#include "game/ModTextDisplay.h"

namespace tsukuyomi::uiprobe {

UiStamp g_ownNavInvokedAt;

UiStamp g_ownKeyOpenAt;

namespace {

constexpr size_t kMaxNameLength = 64;

}

std::mutex g_mutex;

namespace {

constexpr std::ptrdiff_t kNodeLeft = 0x00;

constexpr std::ptrdiff_t kNodeParent = 0x08;

constexpr std::ptrdiff_t kNodeIsNil = 0x19;

constexpr std::ptrdiff_t kNodeValue = 0x20;

constexpr std::ptrdiff_t kNodeRight = 0x10;

constexpr unsigned kTagObject = 7;

constexpr int kMaxNodes = 256;

constexpr size_t kMaxKeyLength = 96;

}

std::wstring readString(const void* text)
{
    std::byte snapshot[kStringCapacity + sizeof(size_t)]{};
    if (!memory::copyGuarded(text, snapshot, sizeof(snapshot))) {
        return {};
    }
    size_t length = 0;
    size_t capacity = 0;
    std::memcpy(&length, snapshot + kStringSize, sizeof(length));
    std::memcpy(&capacity, snapshot + kStringCapacity, sizeof(capacity));
    if (length == 0 || length > kMaxNameLength || capacity < length) {
        return {};
    }

    char chars[kMaxNameLength + 1]{};
    if (capacity <= kSsoCapacity) {
        std::memcpy(chars, snapshot, length);
    } else {
        const char* heap = nullptr;
        std::memcpy(&heap, snapshot, sizeof(heap));
        if (!memory::copyGuarded(heap, chars, length)) {
            return {};
        }
    }

    std::wstring out;
    out.reserve(length);
    for (size_t i = 0; i < length; ++i) {
        const unsigned char ch = static_cast<unsigned char>(chars[i]);
        if (ch < 0x20 || ch > 0x7E) {
            return {};
        }
        out.push_back(static_cast<wchar_t>(ch));
    }
    return out;
}

namespace {

std::wstring readKey(std::uintptr_t at)
{
    if (at == 0 || !memory::isReadable(reinterpret_cast<const void*>(at), 1)) {
        return {};
    }
    const auto* const chars = reinterpret_cast<const char*>(at);
    std::wstring out;
    for (size_t i = 0; i < kMaxKeyLength; ++i) {
        if (!memory::isReadable(chars + i, 1)) {
            return {};
        }
        const unsigned char ch = static_cast<unsigned char>(chars[i]);
        if (ch == 0) {
            return out;
        }
        if (ch < 0x20 || ch > 0x7E) {
            return {};
        }
        out.push_back(static_cast<wchar_t>(ch));
    }
    return {};
}

int accessViolationFilter(unsigned long code)
{
    return (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR)
               ? EXCEPTION_EXECUTE_HANDLER
               : EXCEPTION_CONTINUE_SEARCH;
}

}

bool lookupGuarded(void* self, const void* space, const void* name, void*& out)
{
    __try {
        out = hooks::callUiDefLookup(self, space, name);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

namespace {

constexpr int kMaxNavKeys = 32;

}

std::atomic<int> g_pgScreen{kScreenMenu};

std::atomic<int> g_pgLastSchematicaScreen{kScreenMenu};

bool g_waypointOpening = false;

namespace {

char g_hdrTitleText[96] = "Schematica";

}

int selectedIndex(const Schematica& mod)
{
    const auto selected=mod.selectedPlacement();
    for (std::size_t i=0;i<mod.placementCount();++i) if (mod.placementId(i)==selected) return static_cast<int>(i);
    return -1;
}

std::wstring placementName(const Schematica& mod, std::size_t index)
{
    schematic::PlacementSpec p;
    mod.placementSpec(mod.placementId(index),p);
    return p.name;
}

bool placementEnabled(const Schematica& mod, std::size_t index)
{
    schematic::PlacementSpec p;
    return mod.placementSpec(mod.placementId(index),p) && p.enabled;
}

const char* pageHeaderTitle()
{
    const auto tr = [](std::string_view id, std::string_view english, const std::vector<std::string>& params = {}) {
        return modtext::display("tsukuyomi.page.schematica." + std::string(id), english, params);
    };
    const int screen = g_pgScreen.load(std::memory_order_relaxed);
    if (screen == kScreenWaypoints) {
        copyUtf8(g_hdrTitleText, sizeof(g_hdrTitleText), modtext::text("tsukuyomi.page.waypoints.title", "Waypoints"));
        return g_hdrTitleText;
    }
    const auto title = modtext::text("tsukuyomi.page.schematica.title", "Schematica");
    std::string text;
    switch (screen) {
    case kScreenBlueprints: text = tr("loadHeader", "%s => Load Schematics", {title}); break;
    case kScreenPlacements: text = tr("placementsHeader", "%s => Schematic Placements", {title}); break;
    case kScreenSelection: text = tr("areaHeader", "%s => %s", {title, tr("area", "Area Selection")}); break;
    case kScreenSettings: text = tr("settingsHeader", "%s => %s", {title, tr("configurationMenu", "Configuration menu")}); break;
    case kScreenLayers: text = tr("layersHeader", "%s => %s", {title, tr("layers", "Render Layers")}); break;
    case kScreenBlueprint:
    case kScreenMaterials:
    case kScreenVerifier: {
        auto& mod = Schematica::instance();
        const int at = selectedIndex(mod);
        const auto name = at < 0 ? std::string{} : toUtf8(placementName(mod, static_cast<std::size_t>(at)));
        const auto section = screen == kScreenBlueprint ? tr("configure", "Configure") :
                             screen == kScreenMaterials ? tr("materials", "Material List") :
                             tr("schematicVerifier", "Schematic Verifier");
        text = tr("placementHeader", "%s => %s: %s", {title, section, name.empty() ? tr("noPlacement", "(none)") : name});
        break;
    }
    default: text = title; break;
    }
    copyUtf8(g_hdrTitleText, sizeof(g_hdrTitleText), text);
    return g_hdrTitleText;
}

namespace {

constexpr char kHeaderBindNone[] = "none";

alignas(8) unsigned char g_hdrTitleRec[16]{};

constexpr char kHeaderSizeKey[] = "size";

constexpr char kHeaderWidth[] = "100%";

constexpr char kHeaderHeight[] = "23px";

constexpr char kHeaderAnchorFromKey[] = "anchor_from";

constexpr char kHeaderAnchorToKey[] = "anchor_to";

constexpr char kHeaderAnchor[] = "top_left";

alignas(8) unsigned char g_hdrAnchorRecs[2][16]{};

alignas(8) unsigned char g_hdrSizeRecs[2][16]{};

std::uintptr_t g_hdrSizeElems[2][4]{};

std::uintptr_t g_hdrSizeElemPtrs[2]{};

std::uintptr_t g_hdrSizeVec[4]{};

alignas(8) unsigned char g_hdrBindRec[16]{};

constexpr size_t kMaxHdrElems = 16;

TreeNode g_hdrTitleHead{};

TreeNode g_hdrTitleNodes[kMaxNavKeys]{};

std::uintptr_t g_hdrTitleNode[4]{};

TreeNode g_hdrTitleWrapHead{};

TreeNode g_hdrTitleWrapNodes[1]{};

std::uintptr_t g_hdrTitleWrapNode[4]{};

std::uintptr_t g_hdrTitleWrapValue[4]{};

std::uintptr_t g_hdrBarElems[kMaxHdrElems]{};

std::uintptr_t g_hdrBarVec[4]{};

TreeNode g_hdrBarHead{};

TreeNode g_hdrBarNodes[kMaxNavKeys]{};

std::uintptr_t g_hdrBarNode[4]{};

TreeNode g_hdrBarWrapHead{};

TreeNode g_hdrBarWrapNodes[1]{};

std::uintptr_t g_hdrBarWrapNode[4]{};

std::uintptr_t g_hdrBarWrapValue[4]{};

std::uintptr_t g_hdrElems[1]{};

std::uintptr_t g_hdrVec[4]{};

TreeNode g_hdrHead{};

TreeNode g_hdrNodes[kMaxNavKeys]{};

std::uintptr_t g_hdrNode[4]{};

std::uintptr_t g_hdrValue[4]{};

bool g_hdrReady = false;

}

bool collectEntries(const void* value, std::vector<Entry>& out, std::uintptr_t& count)
{
    if (!memory::isReadable(value, sizeof(void*) * 2)) {
        return false;
    }
    const std::uintptr_t node = *static_cast<const std::uintptr_t*>(value);
    if (!memory::isReadable(reinterpret_cast<const void*>(node), sizeof(void*) * 2)) {
        return false;
    }
    const auto* const nodeBytes = reinterpret_cast<const std::byte*>(node);
    std::uintptr_t head = 0;
    std::memcpy(&head, nodeBytes, sizeof(head));
    std::memcpy(&count, nodeBytes + sizeof(std::uintptr_t), sizeof(count));
    if (!memory::isReadable(reinterpret_cast<const void*>(head), kNodeValue)) {
        return false;
    }

    std::uintptr_t stack[kMaxNodes]{};
    int top = 0;
    std::memcpy(&stack[top++], reinterpret_cast<const std::byte*>(head) + kNodeParent,
                sizeof(std::uintptr_t));

    int visited = 0;
    while (top > 0 && visited < kMaxNodes) {
        const std::uintptr_t at = stack[--top];
        if (at == 0 || at == head
            || !memory::isReadable(reinterpret_cast<const void*>(at),
                                   static_cast<size_t>(kNodeValue) + 0x20)) {
            continue;
        }
        const auto* const entry = reinterpret_cast<const std::byte*>(at);
        if (entry[kNodeIsNil] != std::byte{0}) {
            continue;
        }
        ++visited;
        const auto* const myval = reinterpret_cast<const std::uintptr_t*>(entry + kNodeValue);
        Entry item;
        item.keyText = readKey(myval[0]);
        if (item.keyText.empty()) {
            return false;
        }
        item.key = myval[0];
        item.value = myval[1];
        item.tag = myval[2];
        item.seq = myval[3];
        out.push_back(std::move(item));
        if (top + 2 <= kMaxNodes) {
            std::memcpy(&stack[top++], entry + kNodeLeft, sizeof(std::uintptr_t));
            std::memcpy(&stack[top++], entry + kNodeRight, sizeof(std::uintptr_t));
        }
    }
    return visited == static_cast<int>(count);
}

namespace {

bool retargetString(std::vector<Entry>& entries, const wchar_t* key, const char* text,
                    unsigned char (&record)[16])
{
    for (Entry& item : entries) {
        if (item.keyText != key) {
            continue;
        }
        if (!memory::isReadable(reinterpret_cast<const void*>(item.value), sizeof(record))) {
            log().warn(L"UiProbe: cannot read the value record of {}", key);
            return false;
        }
        std::memcpy(record, reinterpret_cast<const void*>(item.value), sizeof(record));
        std::memcpy(record, &text, sizeof(text));
        item.value = reinterpret_cast<std::uintptr_t>(record);
        return true;
    }
    log().warn(L"UiProbe: the donor has no {}", key);
    return false;
}

}

bool buildStringPairArray(std::uintptr_t vecSrc, std::uintptr_t elemSrc, std::uintptr_t strSrc,
                          const char* first, const char* second, unsigned char (&recs)[2][16],
                          std::uintptr_t (&elems)[2][4], std::uintptr_t (&ptrs)[2],
                          std::uintptr_t (&vec)[4])
{
    if (!memory::isReadable(reinterpret_cast<const void*>(vecSrc), sizeof(vec))
        || !memory::isReadable(reinterpret_cast<const void*>(elemSrc), sizeof(elems[0]))
        || !memory::isReadable(reinterpret_cast<const void*>(strSrc), sizeof(recs[0]))) {
        log().warn(L"UiProbe: cannot read the array donor");
        return false;
    }
    const char* const parts[2] = {first, second};
    for (size_t e = 0; e < 2; ++e) {
        std::memcpy(recs[e], reinterpret_cast<const void*>(strSrc), sizeof(recs[e]));
        std::memcpy(recs[e], &parts[e], sizeof(parts[e]));

        std::memcpy(elems[e], reinterpret_cast<const void*>(elemSrc), sizeof(elems[e]));
        elems[e][0] = reinterpret_cast<std::uintptr_t>(recs[e]);
        elems[e][1] = kTagString;
        ptrs[e] = reinterpret_cast<std::uintptr_t>(elems[e]);
    }
    std::memcpy(vec, reinterpret_cast<const void*>(vecSrc), sizeof(vec));
    vec[0] = reinterpret_cast<std::uintptr_t>(ptrs);
    vec[1] = reinterpret_cast<std::uintptr_t>(ptrs + 2);
    vec[2] = vec[1];
    return true;
}

namespace {

constexpr size_t kArenaNodes = 24576;

constexpr size_t kArenaWords = 98304;

constexpr size_t kArenaRecords = 24576;

constexpr size_t kArenaText = 262144;

uitree::TreeNode g_arenaNodes[kArenaNodes]{};

std::uintptr_t g_arenaWords[kArenaWords]{};

alignas(8) unsigned char g_arenaRecords[kArenaRecords][uitree::kRecordBytes]{};

char g_arenaText[kArenaText]{};

}

uitree::Arena g_pageArena(g_arenaNodes, kArenaNodes, g_arenaWords, kArenaWords,
                          &g_arenaRecords[0][0], kArenaRecords, g_arenaText, kArenaText);

bool collectPageDonors(void* self, PageDonors& out, DonorSources* sources)
{
    out = PageDonors{};
    static const std::string kBaseSpace = "settings_common";
    static const std::string kBaseName = "dialog_content_fullscreen";
    void* base = nullptr;
    if (!lookupGuarded(self, &kBaseSpace, &kBaseName, base) || base == nullptr) {
        log().warn(L"UiProbe: could not resolve the template (dialog_content_fullscreen)");
        return false;
    }
    std::vector<Entry> baseEntries;
    std::uintptr_t baseCount = 0;
    if (!collectEntries(base, baseEntries, baseCount) || baseEntries.empty()) {
        log().warn(L"UiProbe: could not walk the template");
        return false;
    }
    const Entry* controls = nullptr;
    for (const Entry& one : baseEntries) {
        if (one.keyText == L"controls") {
            controls = &one;
            break;
        }
    }
    if (controls == nullptr
        || !memory::isReadable(reinterpret_cast<const void*>(controls->value),
                               sizeof(out.vecSrc))) {
        log().warn(L"UiProbe: the template has no readable controls");
        return false;
    }
    std::memcpy(out.vecSrc, reinterpret_cast<const void*>(controls->value), sizeof(out.vecSrc));
    if (sources != nullptr) sources->vec = reinterpret_cast<const void*>(controls->value);
    out.arrTag = controls->tag;
    out.arrSeq = controls->seq;
    if (out.vecSrc[1] <= out.vecSrc[0]
        || !memory::isReadable(reinterpret_cast<const void*>(out.vecSrc[0]),
                               sizeof(std::uintptr_t))) {
        log().warn(L"UiProbe: the template's controls are empty");
        return false;
    }
    std::uintptr_t firstElem = 0;
    std::memcpy(&firstElem, reinterpret_cast<const void*>(out.vecSrc[0]), sizeof(firstElem));
    if (!memory::isReadable(reinterpret_cast<const void*>(firstElem), sizeof(out.elemVal))) {
        log().warn(L"UiProbe: the template's elements could not be read");
        return false;
    }
    std::memcpy(out.elemVal, reinterpret_cast<const void*>(firstElem), sizeof(out.elemVal));
    if (sources != nullptr) sources->elem = reinterpret_cast<const void*>(firstElem);
    {
        std::vector<Entry> sample;
        std::uintptr_t sampleCount = 0;
        if (collectEntries(reinterpret_cast<const void*>(firstElem), sample, sampleCount)
            && !sample.empty()) {
            out.objTag = sample[0].tag;
        } else {
            return false;
        }
    }
    static const std::string kBtnSpace = "common_buttons";
    static const std::string kBtnName = "light_text_button";
    void* btn = nullptr;
    if (!lookupGuarded(self, &kBtnSpace, &kBtnName, btn) || btn == nullptr) {
        log().warn(L"UiProbe: could not resolve the string template (light_text_button)");
        return false;
    }
    std::vector<Entry> btnEntries;
    std::uintptr_t btnCount = 0;
    if (!collectEntries(btn, btnEntries, btnCount) || btnEntries.empty()) {
        log().warn(L"UiProbe: could not walk the string template");
        return false;
    }
    for (const Entry& one : btnEntries) {
        if ((one.tag & 0xFF) == kTagString
            && memory::isReadable(reinterpret_cast<const void*>(one.value), sizeof(out.strRec))) {
            std::memcpy(out.strRec, reinterpret_cast<const void*>(one.value), sizeof(out.strRec));
            if (sources != nullptr) sources->str = reinterpret_cast<const void*>(one.value);
            out.strTag = one.tag;
            out.strSeq = one.seq;
            break;
        }
    }
    if (out.strTag == 0) {
        log().warn(L"UiProbe: could not borrow a string value record");
        return false;
    }
    {
        static const std::string kIntSpace = "common";
        static const std::string kIntName = "toggle";
        void* tg = nullptr;
        std::vector<Entry> tgEntries;
        std::uintptr_t tgCount = 0;
        if (lookupGuarded(self, &kIntSpace, &kIntName, tg) && tg != nullptr
            && collectEntries(tg, tgEntries, tgCount)) {
            for (const Entry& one : tgEntries) {
                if (one.keyText == L"layer" && (one.tag & 0xFF) == 1) {
                    out.intTag = one.tag;
                    out.intSeq = one.seq;
                    break;
                }
            }
        }
    }
    if (out.intTag == 0) notice::failOnce("UiProbe.iconInteger", L"UiProbe: integer donor unavailable; material icons omitted", "Material icons are unavailable: their integer template could not be read");
    out.ok = true;
    return true;
}

PageDonors g_pgDonors;

Over overText(const char* key, std::string text)
{
    Over over;
    over.key = key;
    over.kind = Over::Kind::Text;
    over.text = std::move(text);
    return over;
}

Over overPair(const char* key, std::string first, std::string second)
{
    Over over;
    over.key = key;
    over.kind = Over::Kind::Pair;
    over.text = std::move(first);
    over.second = std::move(second);
    return over;
}

Over overRaw(const char* key, const Entry& donor)
{
    Over over;
    over.key = key;
    over.kind = Over::Kind::Raw;
    over.value = donor.value;
    over.tag = donor.tag;
    over.seq = donor.seq;
    return over;
}

Over overInt(const char* key, std::int64_t number)
{
    Over over;
    over.key = key;
    over.kind = Over::Kind::Int;
    over.number = number;
    return over;
}

Over overBag(const char* key, std::vector<Over> items)
{
    Over over;
    over.key = key;
    over.kind = Over::Kind::Bag;
    over.items = std::move(items);
    return over;
}

bool fillOverride(uitree::Arena& arena, const PageDonors& donors, const Over& over,
                  uitree::KeyValue& out)
{
    out = uitree::KeyValue{};
    out.key = over.key;
    switch (over.kind) {
    case Over::Kind::Raw:
        out.value = over.value;
        out.tag = over.tag;
        out.seq = over.seq;
        return true;
    case Over::Kind::Text: {
        const char* const body = arena.takeText(over.text.c_str());
        const unsigned char* const record = arena.makeStringRecord(donors.strRec, body);
        if (record == nullptr) {
            return false;
        }
        out.value = reinterpret_cast<std::uintptr_t>(record);
        out.tag = donors.strTag;
        out.seq = donors.strSeq;
        return true;
    }
    case Over::Kind::Pair: {
        const unsigned char* const firstRec =
            arena.makeStringRecord(donors.strRec, arena.takeText(over.text.c_str()));
        const unsigned char* const secondRec =
            arena.makeStringRecord(donors.strRec, arena.takeText(over.second.c_str()));
        if (firstRec == nullptr || secondRec == nullptr) {
            return false;
        }
        const std::uintptr_t* const firstElem =
            arena.makeStringElement(donors.elemVal, firstRec);
        const std::uintptr_t* const secondElem =
            arena.makeStringElement(donors.elemVal, secondRec);
        if (firstElem == nullptr || secondElem == nullptr) {
            return false;
        }
        const std::uintptr_t* const pair[2] = {firstElem, secondElem};
        const std::uintptr_t* const vec = arena.makeVector(donors.vecSrc, pair, 2);
        if (vec == nullptr) {
            return false;
        }
        out.value = reinterpret_cast<std::uintptr_t>(vec);
        out.tag = donors.arrTag;
        out.seq = donors.arrSeq;
        return true;
    }
    case Over::Kind::Int: {
        if (donors.intTag == 0) {
            return false;
        }
        out.value = static_cast<std::uintptr_t>(over.number);
        out.tag = donors.intTag;
        out.seq = donors.intSeq;
        return true;
    }
    case Over::Kind::Bag: {
        std::vector<uitree::KeyValue> inner;
        inner.reserve(over.items.size());
        for (const Over& one : over.items) {
            uitree::KeyValue kv{};
            if (!fillOverride(arena, donors, one, kv)) {
                return false;
            }
            inner.push_back(kv);
        }
        const std::uintptr_t* const node =
            arena.makeMap(inner.empty() ? nullptr : inner.data(), inner.size());
        if (node == nullptr) {
            return false;
        }
        out.value = reinterpret_cast<std::uintptr_t>(node);
        out.tag = donors.objTag;
        out.seq = 0;
        return true;
    }
    case Over::Kind::Objects: {
        std::vector<const std::uintptr_t*> elements;
        elements.reserve(over.rows.size());
        for (const std::vector<Over>& row : over.rows) {
            std::vector<uitree::KeyValue> inner;
            inner.reserve(row.size());
            for (const Over& one : row) {
                uitree::KeyValue kv{};
                if (!fillOverride(arena, donors, one, kv)) {
                    return false;
                }
                inner.push_back(kv);
            }
            const std::uintptr_t* const node =
                arena.makeMap(inner.empty() ? nullptr : inner.data(), inner.size());
            if (node == nullptr) {
                return false;
            }
            const std::uintptr_t* const element = arena.makeValue(donors.elemVal, node);
            if (element == nullptr) {
                return false;
            }
            elements.push_back(element);
        }
        const std::uintptr_t* const vec = arena.makeVector(
            donors.vecSrc, elements.empty() ? nullptr : elements.data(), elements.size());
        if (vec == nullptr) {
            return false;
        }
        out.value = reinterpret_cast<std::uintptr_t>(vec);
        out.tag = donors.arrTag;
        out.seq = donors.arrSeq;
        return true;
    }
    }
    return false;
}

namespace {

bool fillChildren(uitree::Arena& arena, const PageDonors& donors, const std::vector<Part>& kids,
                  uitree::KeyValue& out);

}

std::uintptr_t* buildPartElement(uitree::Arena& arena, const PageDonors& donors, const Part& part)
{
    if (!donors.ok) {
        return nullptr;
    }
    std::vector<uitree::KeyValue> items;
    items.reserve(part.overs.size() + 1);

    if (!part.kids.empty()) {
        uitree::KeyValue kv{};
        if (!fillChildren(arena, donors, part.kids, kv)) {
            return nullptr;
        }
        items.push_back(kv);
    }
    for (const Over& over : part.overs) {
        uitree::KeyValue kv{};
        if (!fillOverride(arena, donors, over, kv)) {
            return nullptr;
        }
        items.push_back(kv);
    }

    const std::uintptr_t* const overNode =
        arena.makeMap(items.empty() ? nullptr : items.data(), items.size());
    if (overNode == nullptr) {
        return nullptr;
    }
    std::string keyText = part.name;
    if (!part.def.empty()) {
        keyText += '@';
        keyText += part.def;
    }
    const char* const key = arena.takeText(keyText.c_str());
    if (key == nullptr) {
        return nullptr;
    }
    uitree::KeyValue one{};
    one.key = key;
    one.value = reinterpret_cast<std::uintptr_t>(overNode);
    one.tag = donors.objTag;
    one.seq = 0;
    const std::uintptr_t* const elemNode = arena.makeMap(&one, 1);
    if (elemNode == nullptr) {
        return nullptr;
    }
    return arena.makeValue(donors.elemVal, elemNode);
}

namespace {

bool fillChildren(uitree::Arena& arena, const PageDonors& donors, const std::vector<Part>& kids,
                  uitree::KeyValue& out)
{
    std::vector<const std::uintptr_t*> built;
    built.reserve(kids.size());
    for (const Part& kid : kids) {
        const std::uintptr_t* const one = buildPartElement(arena, donors, kid);
        if (one == nullptr) {
            return false;
        }
        built.push_back(one);
    }
    const std::uintptr_t* const vec = arena.makeVector(donors.vecSrc, built.data(), built.size());
    if (vec == nullptr) {
        return false;
    }
    out = uitree::KeyValue{};
    out.key = "controls";
    out.value = reinterpret_cast<std::uintptr_t>(vec);
    out.tag = donors.arrTag;
    out.seq = donors.arrSeq;
    return true;
}

}

std::uintptr_t* buildPartDefinition(void* self, uitree::Arena& arena, const PageDonors& donors,
                                    const char* space, const char* name,
                                    const std::vector<Over>& overs, const std::vector<Part>& kids)
{
    if (!donors.ok) {
        return nullptr;
    }
    const std::string spaceText = space;
    const std::string nameText = name;
    void* donor = nullptr;
    if (!lookupGuarded(self, &spaceText, &nameText, donor) || donor == nullptr) {
        return nullptr;
    }
    std::vector<Entry> entries;
    std::uintptr_t count = 0;
    if (!collectEntries(donor, entries, count) || entries.empty()) {
        return nullptr;
    }
    std::uintptr_t donorWords[uitree::kValueWords]{};
    if (!memory::isReadable(donor, sizeof(donorWords))) {
        return nullptr;
    }
    std::memcpy(donorWords, donor, sizeof(donorWords));

    std::vector<uitree::KeyValue> items;
    items.reserve(entries.size() + overs.size() + 1);
    for (const Entry& one : entries) {
        uitree::KeyValue kv{};
        kv.key = reinterpret_cast<const char*>(one.key);
        kv.value = one.value;
        kv.tag = one.tag;
        kv.seq = one.seq;
        items.push_back(kv);
    }
    if (!kids.empty()) {
        uitree::KeyValue kv{};
        if (!fillChildren(arena, donors, kids, kv)) {
            return nullptr;
        }
        items.push_back(kv);
    }
    for (const Over& over : overs) {
        uitree::KeyValue kv{};
        if (!fillOverride(arena, donors, over, kv)) {
            return nullptr;
        }
        items.push_back(kv);
    }

    const std::uintptr_t* const node = arena.makeMap(items.data(), items.size());
    if (node == nullptr) {
        return nullptr;
    }
    return arena.makeValue(donorWords, node);
}

namespace {

bool copyHeaderPayload(uitree::Arena& arena, std::uintptr_t& value, std::uintptr_t tag,
                       std::vector<std::uintptr_t>& parents)
{
    const auto type = tag & 0xFF;
    if (type != kTagString && type != 6 && type != kTagObject) return true;
    if (std::find(parents.begin(), parents.end(), value) != parents.end()) return false;
    parents.push_back(value);
    const auto copy = [&]() -> bool {
        if (type == kTagString) {
            unsigned char record[uitree::kRecordBytes]{};
            if (!memory::copyGuarded(reinterpret_cast<const void*>(value), record, sizeof(record))) return false;
            std::uintptr_t body = 0;
            std::memcpy(&body, record, sizeof(body));
            std::string text;
            const auto room = arena.capacityText() - arena.usedText();
            for (std::size_t i = 0; i < room; ++i) {
                char ch = 0;
                if (!memory::copyGuarded(reinterpret_cast<const void*>(body + i), &ch, 1)) return false;
                if (ch == '\0') {
                    const auto* const copied = arena.makeStringRecord(record, arena.takeText(text.c_str(), true));
                    if (copied == nullptr) return false;
                    value = reinterpret_cast<std::uintptr_t>(copied);
                    return true;
                }
                text.push_back(ch);
            }
            return false;
        }
        if (type == kTagObject) {
            const std::uintptr_t source[2]{value, tag};
            std::vector<Entry> entries;
            std::uintptr_t count = 0;
            if (!collectEntries(source, entries, count)) return false;
            std::vector<uitree::KeyValue> items;
            for (auto& entry : entries) {
                if (!copyHeaderPayload(arena, entry.value, entry.tag, parents)) return false;
                items.push_back({reinterpret_cast<const char*>(entry.key), entry.value, entry.tag, entry.seq});
            }
            const auto* const node = arena.makeMap(items.empty() ? nullptr : items.data(), items.size());
            if (node == nullptr) return false;
            value = reinterpret_cast<std::uintptr_t>(node);
            return true;
        }
        std::uintptr_t vec[uitree::kVectorWords]{};
        if (!memory::copyGuarded(reinterpret_cast<const void*>(value), vec, sizeof(vec))
            || vec[1] < vec[0] || (vec[1] - vec[0]) % sizeof(std::uintptr_t) != 0) return false;
        const auto count = (vec[1] - vec[0]) / sizeof(std::uintptr_t);
        if (count > (arena.capacityWords() - arena.usedWords()) / uitree::kValueWords) return false;
        std::vector<const std::uintptr_t*> elements;
        for (std::size_t i = 0; i < count; ++i) {
            std::uintptr_t at = 0;
            std::uintptr_t element[uitree::kValueWords]{};
            if (!memory::copyGuarded(reinterpret_cast<const void*>(vec[0] + i * sizeof(at)), &at, sizeof(at))
                || !memory::copyGuarded(reinterpret_cast<const void*>(at), element, sizeof(element))
                || !copyHeaderPayload(arena, element[0], element[1], parents)) return false;
            auto* const own = arena.takeWords(uitree::kValueWords);
            if (own == nullptr) return false;
            std::memcpy(own, element, sizeof(element));
            elements.push_back(own);
        }
        const auto* const copied = arena.makeVector(vec, elements.empty() ? nullptr : elements.data(), elements.size());
        if (copied == nullptr) return false;
        value = reinterpret_cast<std::uintptr_t>(copied);
        return true;
    };
    const bool ok = copy();
    parents.pop_back();
    return ok;
}

void* copyHeaderDefinition(const void* source)
{
    static uitree::TreeNode nodes[kArenaNodes]{};
    static std::uintptr_t words[kArenaWords]{};
    static unsigned char records[kArenaRecords][uitree::kRecordBytes]{};
    static char text[kArenaText]{};
    static uitree::Arena arena(nodes, kArenaNodes, words, kArenaWords, &records[0][0], kArenaRecords, text, kArenaText);
    std::uintptr_t value[uitree::kValueWords]{};
    if (!memory::copyGuarded(source, value, sizeof(value))) return nullptr;
    arena.reset();
    std::vector<std::uintptr_t> parents;
    if (!copyHeaderPayload(arena, value[0], kTagObject, parents)) return nullptr;
    auto* const own = arena.takeWords(uitree::kValueWords);
    if (own == nullptr) return nullptr;
    std::memcpy(own, value, sizeof(value));
    return own;
}

}

void* buildHeader(void* self)
{
    if (g_hdrReady) {
        return g_hdrValue;
    }

    static const std::string kSpace = "how_to_play_common";
    static const std::string kName = "how_to_play_header";

    void* top = nullptr;
    if (!lookupGuarded(self, &kSpace, &kName, top) || top == nullptr
        || !memory::isReadable(top, sizeof(g_hdrValue))) {
        log().warn(L"UiProbe: could not look up the header original");
        return nullptr;
    }

    top = copyHeaderDefinition(top);
    if (top == nullptr) {
        static int failures = 0;
        if (failures++ < 8) log().warn(L"UiProbe: could not copy the header original");
        return nullptr;
    }

    struct Step {
        std::vector<Entry> entries;
        const Entry* controls;
        std::uintptr_t vec[4];
        size_t count;
        std::vector<std::uintptr_t> elems;
    };
    auto readControls = [](const void* value, Step& out, const wchar_t* label) -> bool {
        std::uintptr_t n = 0;
        if (!collectEntries(value, out.entries, n) || out.entries.empty()
            || out.entries.size() > static_cast<size_t>(kMaxNavKeys)) {
            log().warn(L"UiProbe: could not walk the {} node ({} keys)", label, out.entries.size());
            return false;
        }
        std::sort(out.entries.begin(), out.entries.end(),
                  [](const Entry& a, const Entry& b) { return a.keyText < b.keyText; });
        out.controls = nullptr;
        for (const Entry& one : out.entries) {
            if (one.keyText == L"controls") {
                out.controls = &one;
                break;
            }
        }
        if (out.controls == nullptr
            || !memory::isReadable(reinterpret_cast<const void*>(out.controls->value),
                                   sizeof(out.vec))) {
            log().warn(L"UiProbe: cannot read the {} controls ({} keys)",
                       label, out.entries.size());
            return false;
        }
        std::memcpy(out.vec, reinterpret_cast<const void*>(out.controls->value), sizeof(out.vec));
        out.count = (out.vec[1] > out.vec[0])
                        ? (out.vec[1] - out.vec[0]) / sizeof(std::uintptr_t)
                        : 0;
        if (out.count == 0 || out.count > kMaxHdrElems) {
            log().warn(L"UiProbe: {} element count out of range ({})", label, out.count);
            return false;
        }
        out.elems.assign(out.count, 0);
        std::memcpy(out.elems.data(), reinterpret_cast<const void*>(out.vec[0]),
                    out.count * sizeof(std::uintptr_t));
        return true;
    };

    Step outer;
    if (!readControls(top, outer, L"header")) {
        return nullptr;
    }
    std::vector<Entry> barWrap;
    std::uintptr_t n = 0;
    if (!collectEntries(reinterpret_cast<const void*>(outer.elems[0]), barWrap, n)
        || barWrap.size() != 1) {
        log().warn(L"UiProbe: the header wrapper is not a single-key node ({} keys)",
                   barWrap.size());
        return nullptr;
    }

    std::uintptr_t barBox[4]{};
    barBox[0] = barWrap[0].value;
    Step bar;
    if (!readControls(barBox, bar, L"top row")) {
        return nullptr;
    }

    size_t titleAt = bar.count;
    std::vector<Entry> titleWrap;
    for (size_t i = 0; i < bar.count; ++i) {
        std::vector<Entry> one;
        std::uintptr_t m = 0;
        if (!collectEntries(reinterpret_cast<const void*>(bar.elems[i]), one, m)
            || one.size() != 1) {
            continue;
        }
        if (one[0].keyText.rfind(L"how_to_play_title", 0) == 0) {
            titleAt = i;
            titleWrap = one;
        }
    }
    if (titleAt >= bar.count || titleWrap.size() != 1) {
        log().warn(L"UiProbe: the header has no title element");
        return nullptr;
    }

    std::uintptr_t titleBox[4]{};
    titleBox[0] = titleWrap[0].value;
    std::vector<Entry> titleEntries;
    std::uintptr_t titleCount = 0;
    if (!collectEntries(titleBox, titleEntries, titleCount) || titleEntries.empty()
        || titleEntries.size() > static_cast<size_t>(kMaxNavKeys)) {
        log().warn(L"UiProbe: could not walk the title override ({} keys)", titleEntries.size());
        return nullptr;
    }
    std::sort(titleEntries.begin(), titleEntries.end(),
              [](const Entry& a, const Entry& b) { return a.keyText < b.keyText; });
    std::uintptr_t hdrStrDonor = 0;
    std::uintptr_t hdrStrTag = kTagString;
    std::uintptr_t hdrStrSeq = 0;
    for (const Entry& one : titleEntries) {
        if ((one.tag & 0xFF) == kTagString
            && memory::isReadable(reinterpret_cast<const void*>(one.value),
                                  sizeof(g_hdrSizeRecs[0]))) {
            hdrStrDonor = one.value;
            hdrStrTag = one.tag;
            hdrStrSeq = one.seq;
            break;
        }
    }
    if (!retargetString(titleEntries, L"$screen_header_title", pageHeaderTitle(), g_hdrTitleRec)
        || !retargetString(titleEntries, L"$screen_header_title_binding_type", kHeaderBindNone,
                           g_hdrBindRec)) {
        return nullptr;
    }
    for (size_t i = 0; i < titleEntries.size(); ++i) {
        g_hdrTitleNodes[i].key = titleEntries[i].key;
        g_hdrTitleNodes[i].value = titleEntries[i].value;
        g_hdrTitleNodes[i].tag = titleEntries[i].tag;
        g_hdrTitleNodes[i].seq = titleEntries[i].seq;
    }
    finishMap(&g_hdrTitleHead, g_hdrTitleNodes, static_cast<int>(titleEntries.size()),
              g_hdrTitleNode);

    g_hdrTitleWrapNodes[0].key = titleWrap[0].key;
    g_hdrTitleWrapNodes[0].value = reinterpret_cast<std::uintptr_t>(g_hdrTitleNode);
    g_hdrTitleWrapNodes[0].tag = titleWrap[0].tag;
    g_hdrTitleWrapNodes[0].seq = titleWrap[0].seq;
    finishMap(&g_hdrTitleWrapHead, g_hdrTitleWrapNodes, 1, g_hdrTitleWrapNode);
    std::memcpy(g_hdrTitleWrapValue, reinterpret_cast<const void*>(bar.elems[titleAt]),
                sizeof(g_hdrTitleWrapValue));
    g_hdrTitleWrapValue[0] = reinterpret_cast<std::uintptr_t>(g_hdrTitleWrapNode);

    std::memcpy(g_hdrBarElems, bar.elems.data(), bar.count * sizeof(std::uintptr_t));
    g_hdrBarElems[titleAt] = reinterpret_cast<std::uintptr_t>(g_hdrTitleWrapValue);
    std::memcpy(g_hdrBarVec, bar.vec, sizeof(g_hdrBarVec));
    g_hdrBarVec[0] = reinterpret_cast<std::uintptr_t>(&g_hdrBarElems[0]);
    g_hdrBarVec[1] = reinterpret_cast<std::uintptr_t>(&g_hdrBarElems[bar.count]);
    g_hdrBarVec[2] = reinterpret_cast<std::uintptr_t>(&g_hdrBarElems[bar.count]);

    for (size_t i = 0; i < bar.entries.size(); ++i) {
        g_hdrBarNodes[i].key = bar.entries[i].key;
        g_hdrBarNodes[i].value = (bar.entries[i].keyText == L"controls")
                                     ? reinterpret_cast<std::uintptr_t>(g_hdrBarVec)
                                     : bar.entries[i].value;
        g_hdrBarNodes[i].tag = bar.entries[i].tag;
        g_hdrBarNodes[i].seq = bar.entries[i].seq;
    }
    finishMap(&g_hdrBarHead, g_hdrBarNodes, static_cast<int>(bar.entries.size()), g_hdrBarNode);

    g_hdrBarWrapNodes[0].key = barWrap[0].key;
    g_hdrBarWrapNodes[0].value = reinterpret_cast<std::uintptr_t>(g_hdrBarNode);
    g_hdrBarWrapNodes[0].tag = barWrap[0].tag;
    g_hdrBarWrapNodes[0].seq = barWrap[0].seq;
    finishMap(&g_hdrBarWrapHead, g_hdrBarWrapNodes, 1, g_hdrBarWrapNode);
    std::memcpy(g_hdrBarWrapValue, reinterpret_cast<const void*>(outer.elems[0]),
                sizeof(g_hdrBarWrapValue));
    g_hdrBarWrapValue[0] = reinterpret_cast<std::uintptr_t>(g_hdrBarWrapNode);

    g_hdrElems[0] = reinterpret_cast<std::uintptr_t>(g_hdrBarWrapValue);
    std::memcpy(g_hdrVec, outer.vec, sizeof(g_hdrVec));
    g_hdrVec[0] = reinterpret_cast<std::uintptr_t>(&g_hdrElems[0]);
    g_hdrVec[1] = reinterpret_cast<std::uintptr_t>(&g_hdrElems[1]);
    g_hdrVec[2] = reinterpret_cast<std::uintptr_t>(&g_hdrElems[1]);

    if (hdrStrDonor != 0
        && buildStringPairArray(outer.controls->value, outer.elems[0], hdrStrDonor, kHeaderWidth,
                                kHeaderHeight, g_hdrSizeRecs, g_hdrSizeElems, g_hdrSizeElemPtrs,
                                g_hdrSizeVec)) {
        Entry* found = nullptr;
        for (Entry& one : outer.entries) {
            if (one.keyText == L"size") {
                found = &one;
                break;
            }
        }
        if (found != nullptr) {
            found->value = reinterpret_cast<std::uintptr_t>(g_hdrSizeVec);
            found->tag = outer.controls->tag;
        } else if (outer.entries.size() + 1 <= static_cast<size_t>(kMaxNavKeys)) {
            Entry add;
            add.keyText = L"size";
            add.key = reinterpret_cast<std::uintptr_t>(kHeaderSizeKey);
            add.value = reinterpret_cast<std::uintptr_t>(g_hdrSizeVec);
            add.tag = outer.controls->tag;
            add.seq = outer.controls->seq;
            outer.entries.push_back(add);
        } else return nullptr;
        const struct {
            const wchar_t* keyText;
            const char* key;
            unsigned char* rec;
        } kAnchors[] = {
            {L"anchor_from", kHeaderAnchorFromKey, g_hdrAnchorRecs[0]},
            {L"anchor_to", kHeaderAnchorToKey, g_hdrAnchorRecs[1]},
        };
        for (const auto& one : kAnchors) {
            std::memcpy(one.rec, reinterpret_cast<const void*>(hdrStrDonor), 16);
            const char* const anchor = kHeaderAnchor;
            std::memcpy(one.rec, &anchor, sizeof(anchor));
            Entry* found = nullptr;
            for (Entry& e : outer.entries) {
                if (e.keyText == one.keyText) {
                    found = &e;
                    break;
                }
            }
            if (found != nullptr) {
                found->value = reinterpret_cast<std::uintptr_t>(one.rec);
                found->tag = hdrStrTag;
                continue;
            }
            if (outer.entries.size() + 1 > static_cast<size_t>(kMaxNavKeys)) return nullptr;
            Entry add;
            add.keyText = one.keyText;
            add.key = reinterpret_cast<std::uintptr_t>(one.key);
            add.value = reinterpret_cast<std::uintptr_t>(one.rec);
            add.tag = hdrStrTag;
            add.seq = hdrStrSeq;
            outer.entries.push_back(add);
        }
        std::sort(outer.entries.begin(), outer.entries.end(),
                  [](const Entry& a, const Entry& b) { return a.keyText < b.keyText; });
    }
    else return nullptr;
    for (size_t i = 0; i < outer.entries.size(); ++i) {
        g_hdrNodes[i].key = outer.entries[i].key;
        g_hdrNodes[i].value = (outer.entries[i].keyText == L"controls")
                                  ? reinterpret_cast<std::uintptr_t>(g_hdrVec)
                                  : outer.entries[i].value;
        g_hdrNodes[i].tag = outer.entries[i].tag;
        g_hdrNodes[i].seq = outer.entries[i].seq;
    }
    finishMap(&g_hdrHead, g_hdrNodes, static_cast<int>(outer.entries.size()), g_hdrNode);
    std::memcpy(g_hdrValue, top, sizeof(g_hdrValue));
    g_hdrValue[0] = reinterpret_cast<std::uintptr_t>(g_hdrNode);

    g_hdrReady = true;
    return g_hdrValue;
}

}
