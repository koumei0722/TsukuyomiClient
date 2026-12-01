#pragma once

#include "game/UiProbe.h"
#include "core/DisplayText.h"

#include "config/WriteSwitches.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "core/Strings.h"
#include "game/GameVersion.h"
#include "game/CustomGuiScale.h"
#include "game/GameData.h"
#include "game/KeyRowBuffers.h"
#include "game/OreUiPatch.h"
#include "game/StackCount.h"
#include "game/UiTree.h"
#include "hooks/Detours.h"
#include "hooks/HookManager.h"
#include "input/Keys.h"
#include "input/GameButtons.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "modules/Module.h"
#include "modules/ModuleManager.h"
#include "modules/Schematica.h"
#include "modules/Waypoints.h"

#include <chrono>
#include <Windows.h>

#include <algorithm>
#include <charconv>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <format>
#include <functional>
#include <mutex>
#include <set>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/Json.h"

namespace tsukuyomi::uiprobe {

inline bool uiPassedFrom(unsigned long long atMs, std::uint64_t atFrame, unsigned long long ms)
{
    return GameData::instance().uiPassed(atMs, atFrame, ms);
}

class UiStamp {
public:
    void stamp()
    {
        const GameData::Moment now = GameData::instance().now();
        m_frame.store(now.frame, std::memory_order_relaxed);
        m_ms.store(now.ms, std::memory_order_relaxed);
    }
    void clear() { m_ms.store(0, std::memory_order_relaxed); }
    bool set() const { return m_ms.load(std::memory_order_relaxed) != 0; }
    bool passed(unsigned long long ms) const
    {
        return uiPassedFrom(m_ms.load(std::memory_order_relaxed), m_frame.load(std::memory_order_relaxed), ms);
    }
    bool takeFresh(unsigned long long ms)
    {
        const std::uint64_t frame = m_frame.load(std::memory_order_relaxed);
        const unsigned long long at = m_ms.exchange(0, std::memory_order_relaxed);
        return at != 0 && !uiPassedFrom(at, frame, ms);
    }

private:
    std::atomic<unsigned long long> m_ms{0};
    std::atomic<std::uint64_t> m_frame{0};
};

class UiDeadline {
public:
    void clear() { m_ms.store(0, std::memory_order_relaxed); }
    bool set() const { return m_ms.load(std::memory_order_relaxed) != 0; }
    bool take() { return m_ms.exchange(0, std::memory_order_relaxed) != 0; }
    void setIn(unsigned long long ms)
    {
        const GameData::Moment now = GameData::instance().now();
        m_frame.store(now.frame + GameData::framesFor(ms), std::memory_order_relaxed);
        m_ms.store(now.ms + ms, std::memory_order_relaxed);
    }
    bool bookEarliest(unsigned long long ms)
    {
        const GameData::Moment now = GameData::instance().now();
        const unsigned long long want = now.ms + ms;
        unsigned long long have = m_ms.load(std::memory_order_relaxed);
        while (true) {
            if (have != 0 && have <= want) return true;
            if (m_ms.compare_exchange_weak(have, want, std::memory_order_relaxed)) break;
        }
        m_frame.store(now.frame + GameData::framesFor(ms), std::memory_order_relaxed);
        return false;
    }
    bool due() const
    {
        const unsigned long long at = m_ms.load(std::memory_order_relaxed);
        if (at == 0) return false;
        const GameData::Moment now = GameData::instance().now();
        return now.ms >= at && (now.frame == 0 || now.frame >= m_frame.load(std::memory_order_relaxed));
    }
    bool pending() const { return set() && !due(); }

private:
    std::atomic<unsigned long long> m_ms{0};
    std::atomic<std::uint64_t> m_frame{0};
};

constexpr char kOwnNavId[] = "json-navigation-level_texture_pack-jsonui";

constexpr std::ptrdiff_t kStringSize = 0x10;

constexpr std::ptrdiff_t kStringCapacity = 0x18;

constexpr size_t kSsoCapacity = 15;

constexpr unsigned kTagString = 4;

using uitree::TreeNode;

constexpr int kMaxOwnKeys = 256;

constexpr char kOwnTextVar[] = "$button_text";

constexpr int kScreenMenu = 0;

constexpr int kScreenBlueprints = 1;

constexpr int kScreenBlueprint = 2;

constexpr int kScreenSettings = 3;

constexpr int kScreenMaterials = 4;

constexpr int kScreenVerifier = 5;

constexpr int kScreenLayers = 6;

constexpr int kScreenPlacements = 7;

constexpr int kScreenSelection = 8;

constexpr int kScreenWaypoints = 9;

constexpr int kScreenCount = 10;

constexpr char kSecCtlNameVar[] = "$control_name";

constexpr char kSecBindNameVar[] = "$option_binding_name";

constexpr char kSecLabelVar[] = "$option_label";

constexpr char kNumHintVar[] = "$option_place_holder_text";

constexpr char kTgTypeVar[] = "$toggle_binding_type";

constexpr char kTgTypeNone[] = "none";

constexpr char kTgTypeGlobal[] = "global";

constexpr char kTgDefaultVar[] = "$toggle_default_state";

constexpr char kTgBindVar[] = "$toggle_state_binding_name";

constexpr char kTgNoBind[] = "#not_data_bound";

constexpr char kTgTrueKey[] = "focus_magnet_enabled";

constexpr char kTgFalseKey[] = "$toggle_default_state|default";

using uitree::finishMap;

struct Entry {
    std::wstring keyText;
    std::uintptr_t key = 0;
    std::uintptr_t value = 0;
    std::uintptr_t tag = 0;
    std::uintptr_t seq = 0;
};

struct PageDonors {
    std::uintptr_t arrTag = 0;
    std::uintptr_t arrSeq = 0;
    std::uintptr_t strTag = 0;
    std::uintptr_t strSeq = 0;
    std::uintptr_t objTag = 0;
    std::uintptr_t elemVal[uitree::kValueWords]{};
    std::uintptr_t vecSrc[uitree::kVectorWords]{};
    unsigned char strRec[uitree::kRecordBytes]{};
    std::uintptr_t intTag = 0;
    std::uintptr_t intSeq = 0;
    bool ok = false;
};

struct DonorSources {
    const void* vec = nullptr;
    const void* elem = nullptr;
    const void* str = nullptr;
};

struct Over {
    enum class Kind { Text, Pair, Raw, Int, Bag, Objects };
    const char* key = nullptr;
    Kind kind = Kind::Text;
    std::string text;
    std::string second;
    std::uintptr_t value = 0;
    std::uintptr_t tag = 0;
    std::uintptr_t seq = 0;
    std::int64_t number = 0;
    std::vector<Over> items;
    std::vector<std::vector<Over>> rows;
};

struct Part {
    std::string name;
    std::string def;
    std::vector<Over> overs;
    std::vector<Part> kids;
};

constexpr size_t kMaxPageRows = 256;

constexpr size_t kPageKeyBytes = 96;

constexpr size_t kPageTextBytes = 64;

using uitree::kValueWords;

constexpr int kRowButton = 0;

constexpr int kRowEdit = 1;

constexpr int kRowSlider = 2;

constexpr int kRowToggle = 3;

constexpr int kRowLabel = 4;

constexpr int kRowHeader = 5;

constexpr int kRowDivider = 6;

constexpr int kRowColumns = 7;

constexpr int kRowTab = 8;

constexpr char kTabRowDef[] = "how_to_play_common.section_toggle_button";

constexpr char kTabRowHeight[] = "30px";

constexpr int kRowPick = 9;

constexpr int kActGoto = 1;

constexpr int kActNone = 2;

constexpr int kActShow = 3;

constexpr int kActLayerMode = 4;

constexpr int kActLayerAxis = 5;

constexpr int kActMatList = 6;

constexpr int kActMatRefresh = 7;

constexpr int kActMatWrite = 8;

constexpr int kActMatClear = 9;

constexpr int kActFileLoad=11;

constexpr int kActFileDelete=12;

constexpr int kActPlacementRemove=13;

constexpr int kActSelectionBox=21, kActSelectionAction=22;

constexpr int kActWaypoint = 30;
constexpr int kActListPage = 31;
constexpr int kListPageSize = 24;
extern std::atomic<int> g_listPages[kScreenCount];

constexpr int kActMatScope = 23, kActMatHide = 24, kActMatSort = 25, kActMatMultiplier = 26;

constexpr int kActPaste = 27, kActPasteStop = 28;

constexpr int kActMatCollect = 29;

constexpr int kActMatIgnore = 10;

constexpr int kActVerScope = 14, kActVerRefresh = 15, kActVerKind = 16, kActVerPair = 17,
    kActVerIgnore = 18, kActVerClearSel = 19, kActVerClearIgnored = 20;

constexpr int kSlotTop = 1;

constexpr int kSlotBottom = 2;

struct EditBoxBinding {
    std::uintptr_t box = 0;
    std::uintptr_t elem = 0;
    std::ptrdiff_t nameAt = 0;
    unsigned long long missedAt = 0;
};

constexpr char kPageSizeKey[] = "size";

constexpr char kPageRowWidth[] = "100% - 4px";

constexpr char kPageRowHeight[] = "24px";

constexpr char kPageInsetY[] = "21px";

constexpr char kPageBodyHeight[] = "100% - 42px";

constexpr displaytext::Literal kPageTabTexts[] = {
    {"tsukuyomi.page.schematica.general", "General"},
    {"tsukuyomi.page.schematica.blueprint", "Blueprint"},
};

constexpr size_t kMaxPageTabs = std::size(kPageTabTexts);

constexpr int kEmptyTab = 1;

constexpr size_t kMaxPageFiles = 14;

constexpr size_t kMaxLeftRows = kMaxPageTabs + kMaxPageFiles;

constexpr int kLeftTab = 0;

constexpr char kPtListName[] = "settings_common.tk_ptlist";

constexpr char kPtListVar[] = "$scrolling_content";

constexpr char kPtScrollSizeVar[] = "$scroll_size";

constexpr size_t kListWords = 8;

constexpr char kPageExitId[] = "button.menu_exit";

constexpr char kPageExitVar[] = "$pressed_button_name";

constexpr unsigned long long kPageCloseWaitMs = 2000;

constexpr unsigned long long kPageReopenDelayMs = 120;

bool schematicaRowTextEnglish(size_t index, char* out, size_t cap);

MenuItem* schematicaRow(size_t index);

MenuItem* schematicaRowOf(int tab, size_t index);

std::string pageItemLabel(int tab, const MenuItem& item);
std::string pageItemValue(int tab, const MenuItem& item);
bool schematicaRowTextOf(int tab, size_t index, char* out, size_t cap);

void copyAscii(char* dest, size_t cap, const wchar_t* text);

void forgetPageSliders();

void forgetToggleState();

constexpr char kTabTopicVar[] = "$section_topic";

constexpr char kTabIndexVar[] = "$default_selector_toggle_index";

constexpr char kTabForcedVar[] = "$toggle_group_forced_index";

constexpr std::ptrdiff_t kControlName = 0x20;

constexpr size_t kMaxOwnKeyRows = 128;

struct OwnKeyRow {
    char id[16]{};
    char label[64]{};
    int keyCode = 0;
    int lastSeen = 0;
    int defaultKey = 0;
    int module = -1;
    int child = -1;
    bool hidden = false;
    char moduleName[48]{};
    char itemName[48]{};
};

bool copyStdStringFast(const void* at, char* out, size_t cap) noexcept;

constexpr char kOwnSettingsNameKey[] = "tk.tsukuyomi";

const char* ownSettingsText(const char* key);

void flushOwnPublishes();

constexpr size_t kMaxOwnItems = 1024;

constexpr size_t kOwnItemIdMax = 48;

constexpr size_t kOwnItemTextMax = 48;

constexpr char kKeyValueSuffix = 'v';

bool useOwnKeyGroups();

int ownKeyGroupIndex(const char* id);

extern void* g_ownActionVtable[6];

bool prepareOwnActionVtable(const void* donorCallable);

bool prepareOwnEnabledVtable(const void* donorCallable);

bool prepareOwnVisibleVtable();

int findOwnItemByComp(const void* comp);

bool ownKeyRowIsDefault(int index);

extern void* g_ownVisibleVtable[6];

extern void* g_ownEnabledVtable[6];

constexpr std::ptrdiff_t kCompPubList = 0x148;

constexpr std::ptrdiff_t kCompVisibleFn = 0x0F8;

constexpr std::ptrdiff_t kCompActionFn = 0x388;

constexpr size_t kCompSize = 0x3D0;

constexpr unsigned char kCompTypeGroupInfo = 7;

constexpr size_t kPublishWords = (kMaxOwnItems + 63) / 64;

void flushGuiScalePublishes();

const unsigned char* ownItemComponent(int index);

int ownTabOf(int index);

void requestOwnPublishSiblings(int index);

void writeSsoString(void* slot, const char* text, size_t length);

constexpr size_t kBoolProviderSize = 0x100;

constexpr size_t kBoolVtableSlots = 16;

struct ProviderLink {
    void* provider;
    int index;
};

struct OwnPending {
    std::atomic<bool> has{false};
    std::atomic<float> value{0.0f};
};

void flushOwnPublishes();

void requestOwnPublish(int index);

bool ownItemValue(int index);

void ownItemRequestToggle(int index);

void buildOwnItems();

bool ownItemAvailable(int index);

const unsigned char* ownItemComponent(int index);

float ownItemNumber(int index);

void ownItemSetNumber(int index, float value);

bool ownItemNumberRange(int index, float& min, float& max);

constexpr std::ptrdiff_t kOptionProviderList = 0xD8;

int ownItemChoice(int index);

void ownItemSetChoice(int index, int at);

MenuItem* ownMenuItem(int index);

void copyAscii(char* dest, size_t cap, const wchar_t* text);

constexpr size_t kOwnTextMax = 64;

struct OwnPendingText {
    bool has = false;
    char text[kOwnTextMax]{};
};

struct TextSettle {
    std::atomic<int> index{-1};
    std::atomic<bool> read{false};
    UiStamp readAt;
    UiStamp startedAt;
    char typed[kOwnTextMax]{};
};

constexpr unsigned long long kTextSettleGapMs = 150;

constexpr unsigned long long kTextSettleGiveUpMs = 1500;

bool ownItemText(int index, char* out, size_t cap);

void ownItemSetText(int index, const char* text, size_t length);

void ownItemActivated(const void* callable);

struct ActionCopyLink {
    const void* callable;
    int index;
};

constexpr size_t kMaxActionCopies = 32;

int indexOfActionCallable(const void* callable);

int findOwnItemByComp(const void* comp);

bool ownKeyRowIsDefault(int index);

struct OwnItem {
    char id[kOwnItemIdMax];
    char nameKey[kOwnItemIdMax];
    char text[kOwnItemTextMax];
    unsigned char type;
    int module;
    int child;
    void* comp;
    bool weakBody;
    bool optionFailed;
};

void* findRegistryComponent(const char* id);

extern UiStamp g_ownNavInvokedAt;
extern UiStamp g_ownKeyOpenAt;
extern std::mutex g_mutex;
std::wstring readString(const void* text);
bool lookupGuarded(void* self, const void* space, const void* name, void*& out);
extern std::atomic<int> g_pgScreen;
extern std::atomic<int> g_pgLastSchematicaScreen;
extern bool g_waypointOpening;
int selectedIndex(const Schematica& mod);
std::wstring placementName(const Schematica& mod, std::size_t index);
bool placementEnabled(const Schematica& mod, std::size_t index);
const char* pageHeaderTitle();
bool collectEntries(const void* value, std::vector<Entry>& out, std::uintptr_t& count);
bool buildStringPairArray(std::uintptr_t vecSrc, std::uintptr_t elemSrc, std::uintptr_t strSrc, const char* first, const char* second, unsigned char (&recs)[2][16], std::uintptr_t (&elems)[2][4], std::uintptr_t (&ptrs)[2], std::uintptr_t (&vec)[4]);
extern uitree::Arena g_pageArena;
bool collectPageDonors(void* self, PageDonors& out, DonorSources* sources = nullptr);
extern PageDonors g_pgDonors;
Over overText(const char* key, std::string text);
Over overPair(const char* key, std::string first, std::string second);
Over overRaw(const char* key, const Entry& donor);
Over overInt(const char* key, std::int64_t number);
Over overBag(const char* key, std::vector<Over> items);
bool fillOverride(uitree::Arena& arena, const PageDonors& donors, const Over& over, uitree::KeyValue& out);
std::uintptr_t* buildPartElement(uitree::Arena& arena, const PageDonors& donors, const Part& part);
std::uintptr_t* buildPartDefinition(void* self, uitree::Arena& arena, const PageDonors& donors, const char* space, const char* name, const std::vector<Over>& overs, const std::vector<Part>& kids);
void* buildHeader(void* self);
extern char g_pgKeys[kMaxPageRows][kPageKeyBytes];
extern char g_pgTexts[kMaxPageRows][kPageTextBytes];
extern char g_pgCtlNames[kMaxPageRows][kPageKeyBytes];
extern char g_pgBindNames[kMaxPageRows][32];
extern char g_pgLabels[kMaxPageRows][kPageTextBytes];
extern char g_pgHints[kMaxPageRows][kPageTextBytes];
extern bool g_pgIsEdit[kMaxPageRows];
extern int g_pgRowKind[kMaxPageRows];
extern std::int32_t g_pgRowIcon[kMaxPageRows];
extern bool g_pgRowHasIcon[kMaxPageRows];
extern bool g_pgRowIconCol[kMaxPageRows];
extern int g_pgRowNameW[kMaxPageRows];
extern char g_pgCols[kMaxPageRows][2][kPageTextBytes];
extern std::atomic<std::uint64_t> g_selectionPageRevision;
extern std::atomic<unsigned long long> g_selectionPageUpdated;
extern std::atomic<unsigned long long> g_selectionPageTypedAt;
extern std::atomic<bool> g_selectionPageActive;
extern std::atomic<std::uint64_t> g_pgPasteRevision;
extern std::atomic<bool> g_pgPasteAwait;
extern std::atomic<bool> g_pgPasteArmed;
extern unsigned long long g_pgPasteUpdated;
extern std::atomic<std::uint64_t> g_pgMaterialRevision;
extern std::atomic<bool> g_pgMaterialAwait;
extern unsigned long long g_pgMaterialEditAt;
extern std::atomic<std::uint64_t> g_pgVerifierSerial;
extern std::atomic<bool> g_pgVerifierAwait;
extern int g_pgRowAct[kMaxPageRows];
extern int g_pgRowArg[kMaxPageRows];
extern bool g_pgRowChild[kMaxPageRows];
extern int g_pgRowKids[kMaxPageRows];
extern char g_pgRowWidth[kMaxPageRows][12];
extern int g_pgRowSlot[kMaxPageRows];
extern char g_pgRowHeight[kMaxPageRows][12];
extern int g_pgRowTabIndex[kMaxPageRows];
extern bool g_pgRowSelected[kMaxPageRows];
extern size_t g_pgRowsDropped;
extern int g_pgTabSelected;
extern std::uintptr_t g_pgTopElems[kMaxPageRows];
extern size_t g_pgTopCount;
extern int g_pgRowMenuTab[kMaxPageRows];
extern int g_pgRowMenuIdx[kMaxPageRows];
extern std::uint64_t g_pgRowPlacement[kMaxPageRows];
const char* pageRowControlName(int kind);
extern std::atomic<std::uintptr_t> g_pgCtl[kMaxPageRows];
extern char g_pgLastText[kMaxPageRows][kPageTextBytes];
extern EditBoxBinding g_pgBind[kMaxPageRows];
void forgetPageEditBoxes();
extern std::uintptr_t g_pgElems[kMaxPageRows];
extern std::uintptr_t g_pgVec[4];
extern char g_pgBodyW[16];
extern char g_pgBodyX[16];
extern std::atomic<void*> g_pgBag;
extern std::atomic<int> g_pgPressed;
extern std::atomic_bool g_pageBuildFailed;
extern std::atomic_bool g_pageClickSeen;
extern UiStamp g_pageClickAt;
void finishPageHitCheck();
void notePageHit(bool inside, bool duplicate);
extern int g_ptKind[kMaxLeftRows];
extern int g_ptIndex[kMaxLeftRows];
extern size_t g_ptCount;
extern TreeNode g_ptListHead;
extern TreeNode g_ptListNodes[kMaxOwnKeys];
extern std::uintptr_t g_ptListNodePtrs[kListWords];
extern std::uintptr_t g_ptListValue[kListWords];
extern bool g_ptListReady;
extern std::atomic<int> g_pgTab;
extern std::atomic<int> g_ptPressed;
extern char g_ptBindNames[kMaxLeftRows][32];
extern unsigned char g_ptSizeRecs[kMaxLeftRows][2][16];
extern std::uintptr_t g_ptSizeElems[kMaxLeftRows][2][4];
extern std::uintptr_t g_ptSizeElemPtrs[kMaxLeftRows][2];
extern std::uintptr_t g_ptSizeVec[kMaxLeftRows][4];
extern UiDeadline g_pgReopenAt;
extern UiStamp g_ownPageOpenRequestAt;
extern UiDeadline g_pgCloseDeadline;
void noteScreenClosed();
bool selfEscapeInFlight();
void sendEscapeToGame();
void cancelPageReopen();
size_t buildPageTexts();
bool pageLeftRowSelected(size_t row);
const char* pageLeftLabel(size_t row);
const char* pageTabLabel(size_t row);
int pageLeftRowFromKey(const char* key);
int pageTabRowFromKey(const char* key);
void buildPageTabTexts();
bool controlHitBy(std::uintptr_t control, float x, float y);
bool readStdString(const char* at, std::string& out, size_t cap = 64, bool verifyText = false);
extern OwnKeyRow g_ownKeyRows[kMaxOwnKeyRows];
std::vector<MenuItem> sortedMenuItems();
int ownKeyRowIndexFromCompId(const char* id) noexcept;
void publishOwnComponent(const unsigned char* comp);
extern std::atomic<unsigned long long> g_publishMask[kPublishWords];
extern std::atomic<bool> g_guiScalePublish;
extern std::atomic<const unsigned char*> g_guiScaleComponents[2];
extern std::atomic<int> g_guiScaleSliders[2];
extern std::atomic<void*> g_guiScaleInserted[2];
void markGameThread();
bool writeOwnString(void* slot, const char* text, size_t length);
extern void* g_ownBoolVtable[kBoolVtableSlots];
extern ProviderLink g_providerLinks[kMaxOwnItems];
extern std::atomic<size_t> g_providerLinkCount;
extern std::atomic<int> g_ownToggleRequest;
extern OwnPending g_ownPending[kMaxOwnItems];
void clearOwnPending(int index);
extern std::atomic<size_t> g_ownOptionSetCount;
extern void* g_ownOptionVtable[kBoolVtableSlots];
bool prepareOwnOptionVtable(const void* donorProvider);
extern void* g_ownNumberVtable[kBoolVtableSlots];
bool prepareOwnNumberVtable(const void* donorProvider);
extern OwnPendingText g_ownPendingText[kMaxOwnItems];
extern std::mutex g_ownPendingTextMutex;
void clearOwnPendingText(int index);
bool ownPendingText(int index, char* out, size_t cap);
extern TextSettle g_textSettle;
extern std::atomic<int> g_ownTextCommit;
extern void* g_ownTextVtable[kBoolVtableSlots];
bool prepareOwnTextVtable();
extern std::atomic<int> g_ownCaptureRequest;
extern ActionCopyLink g_actionCopies[kMaxActionCopies];
bool prepareOwnBoolVtable(const void* donorProvider);
extern std::vector<MenuItem> g_ownMenuTree;
extern OwnItem g_ownItems[kMaxOwnItems];
extern std::atomic<size_t> g_ownItemCount;
extern std::atomic<int> g_captureItem;
int ownCaptureStateOf(int index);
void requestOwnPublishAllTabs();
void requestPageRebuild(bool closeItOurselves);
void pumpPagePress();
void pumpPageReopen();
void pumpPageEntry();
void pumpToggleState();
float ownItemNumberScale(int index);
extern std::atomic<std::uint64_t> g_ownNumberRequest[kMaxOwnItems];
extern std::atomic<int> g_ownTextRequest;
extern char g_ownTextValue[kOwnTextMax];
extern std::mutex g_ownTextValueMutex;
extern std::atomic<std::uint64_t> g_ownChoiceRequest[kMaxOwnItems];
bool buildOwnOptionSet(int index, const MenuItem& item);
void markItemResolved(int item);
int findOwnItem(const char* id);
bool openOwnPage(bool force);

}
