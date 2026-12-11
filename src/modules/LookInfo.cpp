#include "modules/LookInfo.h"
#include "game/ModText.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/ChunkMemory.h"
#include "game/ContainerUi.h"
#include "game/DebugScreenWorld.h"
#include "game/GameData.h"
#include "game/GameString.h"
#include "game/InventoryHudLayout.h"
#include "game/ItemStackOps.h"
#include "game/PickItem.h"
#include "game/PlayerListMemory.h"
#include "game/LookInfoLayout.h"
#include "game/UiProbe.h"
#include "hooks/Detours.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <string>
#include <vector>

namespace tsukuyomi {

namespace {

namespace cui = containerui;
namespace li = lookinfo;

static_assert(li::kFirstBool + li::kBoolCount <= cui::kPersistentSlots);
static_assert(li::kFirstFloat + li::kFloatCount <= cui::kPersistentSlots);
static_assert(li::kFirstText + li::kTextCount <= cui::kPersistentTextSlots);

constexpr std::size_t kHitKind = 0x18;
constexpr std::size_t kHitBlockPos = 0x20;
constexpr std::size_t kHitEntityId = 0x48;
constexpr std::int32_t kHitBlock = 0;
constexpr std::int32_t kHitEntity = 1;

constexpr std::uint32_t kActorDefinitionTypeId = 0xDEB6534Fu;
constexpr std::size_t kActorDefinitionStride = 0xb8;
constexpr std::ptrdiff_t kActorDefinitionName = 0x88;
constexpr std::uint32_t kActorUniqueIdTypeId = 0x18F957AFu;
constexpr std::uint32_t kAttributesTypeId = 0xFD3B0613u;
constexpr std::size_t kAttributesSize = 0x50;
constexpr std::size_t kAttributeId = 4;
constexpr std::ptrdiff_t kActorRegistry = 0x10;
constexpr std::ptrdiff_t kActorEntityId = 0x18;

constexpr const char* kGray = "\xC2\xA7" "7";
constexpr const char* kBlue = "\xC2\xA7" "9";

constexpr std::uint64_t kBlockRefreshMs = 500;
constexpr std::uint64_t kEntityRefreshMs = 100;
constexpr std::size_t kMaxExtra = 200;

void writeBool(int slot, bool value)
{
    if (volatile std::uint8_t* const p = cui::persistentBool(slot)) *p = value ? 1 : 0;
}
void writeFloat(int slot, float value)
{
    if (volatile float* const p = cui::persistentFloat(slot)) *p = value;
}
bool editingHud()
{
    const volatile std::uint8_t* const p = cui::persistentBool(hudplace::kEditingBoolSlot);
    return p != nullptr && *p != 0;
}

LONG accessFilter(DWORD code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER
                                                                                 : EXCEPTION_CONTINUE_SEARCH;
}

bool isOwnCollection(const void* str)
{
    constexpr std::size_t kLength = sizeof(li::kCollection) - 1;
    __try {
        const auto* const bytes = static_cast<const std::byte*>(str);
        if (*reinterpret_cast<const std::size_t*>(bytes + 0x10) != kLength) return false;
        const std::size_t capacity = *reinterpret_cast<const std::size_t*>(bytes + 0x18);
        const char* const text = capacity >= 16 ? *reinterpret_cast<const char* const*>(bytes) : reinterpret_cast<const char*>(bytes);
        return std::memcmp(text, li::kCollection, kLength) == 0;
    } __except (accessFilter(GetExceptionCode())) {
        return false;
    }
}

using HoverNameFn = void(__fastcall*)(const void* stack, void* out);
bool callHoverName(void* fn, const void* stack, void* out)
{
    __try {
        reinterpret_cast<HoverNameFn>(fn)(stack, out);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool takeGameString(void* str, std::string& out)
{
    const bool read = gamestring::read(str, out);
    gamestring::release(str);
    return read;
}

std::atomic<void*> g_hudMc{nullptr};

}

LookInfo& LookInfo::instance()
{
    static LookInfo module;
    return module;
}

bool LookInfo::available() const
{
    return m_registered.load(std::memory_order_relaxed) && !m_stopped.load(std::memory_order_relaxed);
}

bool LookInfo::wanted() const
{
    return enabled() && available() && !m_shuttingDown.load(std::memory_order_relaxed);
}

void LookInfo::onScansReady()
{
    if (!cui::bindingsAvailable() || !cui::floatBindingsAvailable()
        || cui::persistentBool(li::kFirstBool + li::kBoolCount - 1) == nullptr
        || cui::persistentFloat(li::kFirstFloat + li::kFloatCount - 1) == nullptr
        || !cui::writePersistentText(li::kFirstText + li::kTextCount - 1, "", 0)) {
        notice::failOnce("LookInfo.bindings", L"LookInfo: NOT usable (HUD bindings or persistent storage missing)",
                         "LookInfo: unavailable because UI bindings or value storage are missing.");
        return;
    }
    const Scanner& scanner = Scanner::instance();
    ItemStackOps::instance().onScansReady();
    m_hoverNameFn = scanner.address(Target::ItemStackHoverName);
    if (std::byte* const site = scanner.address(Target::HealthAttributeLoad)) {
        m_healthAttribute = memory::ripTarget(site, 3);
    }
    if (m_hoverNameFn == nullptr) {
        notice::failOnce("LookInfo.hoverName", L"LookInfo: the item display name function was not found; names use the ids",
                         "LookInfo: names are shown as ids");
    }
    if (m_healthAttribute == nullptr) {
        notice::failOnce("LookInfo.health", L"LookInfo: the health attribute was not found; mob health is not shown",
                         "LookInfo: mob health is not shown");
    }
    if (!ItemStackOps::instance().available() || !ItemStackOps::instance().canMake()) {
        notice::failOnce("LookInfo.stacks", L"LookInfo: cannot make item stacks; block icons are not shown",
                         "LookInfo: block icons are not shown");
    }
    cui::addHudObserver(&LookInfo::onHudCreated);
    uiprobe::registerDefExtension("hud", "hud_content", "", li::layoutJson());
    m_registered.store(true, std::memory_order_relaxed);
    publish();
    log().info(L"LookInfo: ready (the panel appears in worlds entered after injection)");
}

void LookInfo::publish()
{
    if (!m_registered.load(std::memory_order_relaxed)) return;
    const int anchor = m_anchor.load(std::memory_order_relaxed);
    const invhud::Placement place = invhud::placementOf(anchor);
    writeBool(li::kVMidSlot, place.vMid);
    writeBool(li::kVBottomSlot, place.vBottom);
    writeBool(li::kHMidSlot, place.hMid);
    writeBool(li::kHRightSlot, place.hRight);
    const int column = anchor % 3;
    for (int i = 0; i < 3; ++i) writeBool(li::kAlignSlot + i, i == column);
    writeFloat(li::kOffsetXSlot, static_cast<float>(m_offsetX.load(std::memory_order_relaxed)) / li::kBoxWidth);
    writeFloat(li::kOffsetYSlot, static_cast<float>(m_offsetY.load(std::memory_order_relaxed)) / li::kBoxHeight);
    writeBool(li::kVisibleSlot, wanted() && (m_hasTarget.load(std::memory_order_relaxed) || editingHud()));
}

bool LookInfo::hudShown() const
{
    return wanted();
}

hudplace::Size LookInfo::hudSize() const
{
    return {static_cast<float>(li::kBoxWidth), static_cast<float>(li::kBoxHeight)};
}

hudplace::Placement LookInfo::hudPlacement() const
{
    return {m_anchor.load(std::memory_order_relaxed), m_offsetX.load(std::memory_order_relaxed),
            m_offsetY.load(std::memory_order_relaxed)};
}

void LookInfo::setHudPlacement(const hudplace::Placement& placement)
{
    m_anchor.store(std::clamp(placement.anchor, 0, 8), std::memory_order_relaxed);
    m_offsetX.store(std::clamp(placement.offsetX, li::kOffsetMin, li::kOffsetMax), std::memory_order_relaxed);
    m_offsetY.store(std::clamp(placement.offsetY, li::kOffsetMin, li::kOffsetMax), std::memory_order_relaxed);
    publish();
}

void* LookInfo::hudManager()
{
    return g_hudMc.load(std::memory_order_relaxed);
}

const void* LookInfo::stackFor(const void* collectionName, int index)
{
    if (collectionName == nullptr || index != 0 || !isOwnCollection(collectionName)) return nullptr;
    LookInfo& self = instance();
    const int shown = self.m_shownStack.load(std::memory_order_acquire);
    if (!self.wanted() || shown < 0 || shown >= kStacks) return nullptr;
    return self.m_stacks[shown].bytes;
}

std::string LookInfo::translated(const std::string& key)
{
    if (key.empty()) return {};
    if (const auto found = m_translations.find(key); found != m_translations.end()) return found->second;
    std::string text;
    alignas(8) unsigned char str[0x20]{};
    if (!hooks::translate(str, key.c_str()) || !takeGameString(str, text) || text == key) text.clear();
    if (m_translations.size() > 4096) m_translations.clear();
    m_translations.emplace(key, text);
    return text;
}

std::string LookInfo::hoverName(const void* stack)
{
    std::string name;
    if (m_hoverNameFn == nullptr || stack == nullptr || cui::itemKey(stack) == 0) return name;
    alignas(8) std::byte str[32]{};
    if (!callHoverName(m_hoverNameFn, stack, str)) return name;
    takeGameString(str, name);
    return name;
}

void LookInfo::describeItem(const void* stack, View& view)
{
    view.name = hoverName(stack);
    if (view.name.empty()) view.name = li::prettyName(view.id);
    const int category = cui::creativeCategoryOf(stack);
    std::string text = translated(li::categoryKey(category));
    if (text.empty() && category >= 1 && category <= 4) {
        const auto label = li::categoryLabel(category);
        text = modtext::text(label.key, label.english);
    }
    view.category = text;
}

bool LookInfo::showStack(const void* instance)
{
    ItemStackOps& ops = ItemStackOps::instance();
    if (!m_stacksMade) {
        if (!ops.available() || !ops.canMake()) return false;
        for (int i = 0; i < kStacks; ++i) {
            if (!ops.makeEmpty(m_stacks[i].bytes, kStackBytes)) {
                for (int j = 0; j < i; ++j) ops.destroyMade(m_stacks[j].bytes);
                notice::failOnce("LookInfo.makeStacks", L"LookInfo: making the item stacks faulted; block icons are not shown",
                                 "LookInfo: block icons are not shown");
                m_stacksMade = false;
                return false;
            }
        }
        m_stacksMade = true;
    }
    const int shown = m_shownStack.load(std::memory_order_relaxed);
    if (shown >= 0 && cui::itemKey(m_stacks[shown].bytes) == cui::itemKey(instance)
        && cui::auxOf(m_stacks[shown].bytes) == cui::auxOf(instance)) {
        return true;
    }
    const int next = (m_nextStack + 1) % kStacks;
    if (!ops.assignBaseIntoOwned(m_stacks[next].bytes, instance)) return false;
    m_nextStack = next;
    m_shownStack.store(next, std::memory_order_release);
    return true;
}

bool LookInfo::readBlock(const unsigned char* hit, View& view)
{
    std::int32_t pos[3] = {};
    std::memcpy(pos, hit + kHitBlockPos, sizeof(pos));
    const void* const block = debugworld::worldBlockAt(pos);
    char id[blocks::kStateTextBytes] = {};
    if (block == nullptr || !blocks::nameOfBlock(block, id, sizeof(id)) || id[0] == '\0'
        || std::strcmp(id, "minecraft:air") == 0) {
        return false;
    }
    view.kind = 1;
    view.id = id;
    const bool frame = view.id == "minecraft:frame" || view.id == "minecraft:glow_frame";
    alignas(16) std::byte instance[pickitem::kInstanceBytes]{};
    const int built = pickitem::constructAt(block, blockwrite::renderRegion(), pos, instance);
    bool hasItem = false;
    if (built == 1) {
        hasItem = cui::itemKey(instance) != 0;
        if (hasItem) {
            const std::string itemId = li::withNamespace(cui::itemName(instance));
            if (frame && !itemId.empty() && itemId != view.id && !cui::isEmpty(instance)) {
                view.id = itemId;
            }
            describeItem(instance, view);
            view.icon = !cui::isEmpty(instance) && showStack(instance);
        }
        if (!pickitem::destroy(instance)) {
            m_stopped.store(true, std::memory_order_relaxed);
            notice::failOnce("LookInfo.destroy", L"LookInfo: stopped because destroying a picked item failed",
                             "LookInfo: stopped because destroying a picked item failed.");
        }
    }
    if (!hasItem) {
        const std::size_t colon = view.id.find(':');
        view.name = translated("tile." + view.id.substr(colon == std::string::npos ? 0 : colon + 1) + ".name");
        if (view.name.empty()) view.name = li::prettyName(view.id);
        if (built < 0) {
            notice::failOnce("LookInfo.pick", L"LookInfo: the pick item call failed; block icons are not shown",
                             "LookInfo: block icons are not shown");
        }
    }
    if (m_showStates.load(std::memory_order_relaxed)) {
        char states[8][blocks::kStateTextBytes] = {};
        const int rows = blocks::statesOfBlock(block, states, 8);
        for (int i = 0; i < rows && view.extra.size() < kMaxExtra; ++i) {
            if (!view.extra.empty()) view.extra += ", ";
            view.extra += states[i];
        }
    }
    return true;
}

bool LookInfo::readEntity(const unsigned char* hit, View& view)
{
    std::uint32_t entity = 0;
    std::memcpy(&entity, hit + kHitEntityId, sizeof(entity));
    if (entity == 0xffffffffu) return false;
    void* const player = GameData::instance().player();
    void* registry = nullptr;
    if (!memory::plausiblePointer(player)
        || !memory::copyGuarded(static_cast<const std::byte*>(player) + kActorRegistry, &registry, sizeof(registry))
        || !memory::plausiblePointer(registry)) {
        return false;
    }
    alignas(8) std::byte probe[0x20]{};
    std::memcpy(probe + kActorRegistry, &registry, sizeof(registry));
    std::memcpy(probe + kActorEntityId, &entity, sizeof(entity));
    const auto* const definition =
        static_cast<const std::byte*>(GameData::componentAddress(probe, kActorDefinitionTypeId, kActorDefinitionStride));
    char name[96] = {};
    if (definition == nullptr || !chunkmem::readGameString(definition + kActorDefinitionName, name, sizeof(name))
        || std::strchr(name, ':') == nullptr) {
        return false;
    }
    view.kind = 2;
    view.id = name;
    view.player = view.id == "minecraft:player";
    view.name = translated(li::entityNameKey(view.id));
    if (view.name.empty()) view.name = li::prettyName(view.id);
    std::int64_t unique = 0;
    if (GameData::copyComponent(probe, kActorUniqueIdTypeId, sizeof(unique), &unique) && unique != 0) {
        view.entityId = std::to_string(unique);
    }
    float box[GameData::kAabbShapeStride / sizeof(float)] = {};
    if (GameData::copyComponent(probe, GameData::kAabbShapeTypeId, GameData::kAabbShapeStride, box)) {
        view.mobVariant = li::mobVariant(box[6], box[7]);
    }
    std::uint32_t healthId = 0;
    std::uint8_t attributes[kAttributesSize] = {};
    float current = 0.0f, maximum = 0.0f;
    if (m_healthAttribute != nullptr
        && memory::copyGuarded(static_cast<const std::byte*>(m_healthAttribute) + kAttributeId, &healthId, sizeof(healthId))
        && GameData::copyComponent(probe, kAttributesTypeId, kAttributesSize, attributes)
        && playerlist::mem::readAttribute(attributes, healthId, current, maximum)) {
        view.health = li::healthText(current, maximum);
    }
    return true;
}

void LookInfo::writeView(const View& view)
{
    const bool item = view.kind == 1;
    const bool entity = view.kind == 2;
    if (!item || !view.icon) m_shownStack.store(-1, std::memory_order_release);
    writeBool(li::kIconSlot, item && view.icon);
    const bool mob = entity && m_showPreview.load(std::memory_order_relaxed) && !view.entityId.empty();
    for (int i = 0; i < li::kMobVariants; ++i) writeBool(li::kMobVariantSlot + i, mob && i == view.mobVariant);
    writeBool(li::kMobPlayerSlot, mob && view.player);
    writeBool(li::kMobOtherSlot, mob && !view.player);
    writeBool(li::kIdSlot, m_showId.load(std::memory_order_relaxed) && !view.id.empty());
    writeBool(li::kCategorySlot, m_showCategory.load(std::memory_order_relaxed) && !view.category.empty());
    writeBool(li::kHealthSlot, m_showHealth.load(std::memory_order_relaxed) && !view.health.empty());
    writeBool(li::kExtraSlot, !view.extra.empty());
    const std::string texts[li::kTextCount] = {
        view.name,
        view.id.empty() ? std::string() : kGray + view.id,
        view.category.empty() ? std::string() : kBlue + view.category,
        view.health,
        view.entityId,
        view.extra.empty() ? std::string() : kGray + view.extra};
    for (int i = 0; i < li::kTextCount; ++i) {
        if (m_textInit && texts[i] == m_written[i]) continue;
        m_written[i] = texts[i];
        cui::writePersistentText(li::kFirstText + i, texts[i].data(), texts[i].size());
    }
    m_textInit = true;
}

void LookInfo::onPlayerViewUpdate()
{
    if (!m_registered.load(std::memory_order_relaxed) || m_shuttingDown.load(std::memory_order_relaxed)) return;
    View view;
    bool have = false;
    unsigned char hit[hooks::kHitResultBytes] = {};
    std::int32_t kind = -1;
    if (wanted() && hooks::readHitResult(hit)) {
        std::memcpy(&kind, hit + kHitKind, sizeof(kind));
    }
    unsigned char key[0x50] = {};
    std::memcpy(key, &kind, sizeof(kind));
    if (kind == kHitBlock) std::memcpy(key + 4, hit + kHitBlockPos, 12);
    if (kind == kHitEntity) std::memcpy(key + 4, hit + kHitEntityId, 4);
    const std::uint64_t now = GetTickCount64();
    const bool sameKey = !m_refreshHit.exchange(false) && std::memcmp(key, m_lastHit, sizeof(key)) == 0;
    const std::uint64_t interval = kind == kHitEntity ? kEntityRefreshMs : kBlockRefreshMs;
    if (kind == kHitBlock && sameKey) {
        std::int32_t pos[3] = {};
        std::memcpy(pos, hit + kHitBlockPos, sizeof(pos));
        if (debugworld::worldBlockAt(pos) != m_lastBlock) m_lastRead = 0;
    }
    if (sameKey && m_lastRead != 0 && now - m_lastRead < interval && (kind == kHitBlock || kind == kHitEntity)) {
        return;
    }
    std::memcpy(m_lastHit, key, sizeof(key));
    m_lastRead = now;
    m_lastBlock = nullptr;
    if (kind == kHitBlock) {
        have = readBlock(hit, view);
        std::int32_t pos[3] = {};
        std::memcpy(pos, hit + kHitBlockPos, sizeof(pos));
        m_lastBlock = debugworld::worldBlockAt(pos);
    } else if (kind == kHitEntity) {
        have = readEntity(hit, view);
    }
    if (!have) {
        view = View{};
        if (wanted() && editingHud()) view.name = "LookInfo";
    }
    m_hasTarget.store(have, std::memory_order_relaxed);
    writeView(view);
    publish();
}

void LookInfo::onUpdate()
{
    publish();
}

void LookInfo::onEnabledChanged(bool)
{
    m_refreshHit.store(true);
    publish();
}

void LookInfo::shutdown()
{
    m_shuttingDown.store(true, std::memory_order_relaxed);
    m_shownStack.store(-1, std::memory_order_release);
    writeBool(li::kVisibleSlot, false);
}

void LookInfo::onHudCreated(void* ctrl)
{
    LookInfo& self = instance();
    if (!self.m_registered.load(std::memory_order_relaxed)) return;
    void* const mc = cui::hudContainerManager(ctrl);
    g_hudMc.store(mc, std::memory_order_relaxed);
    self.m_refreshHit.store(true);
    self.publish();
    int ok = 0;
    const struct { const char* name; int slot; } bools[] = {
        {li::kBindVisible, li::kVisibleSlot}, {li::kBindVMid, li::kVMidSlot}, {li::kBindVBottom, li::kVBottomSlot},
        {li::kBindHMid, li::kHMidSlot}, {li::kBindHRight, li::kHRightSlot}, {li::kBindAlign[0], li::kAlignSlot},
        {li::kBindAlign[1], li::kAlignSlot + 1}, {li::kBindAlign[2], li::kAlignSlot + 2}, {li::kBindIcon, li::kIconSlot},
        {li::kBindShowId, li::kIdSlot}, {li::kBindShowCategory, li::kCategorySlot},
        {li::kBindShowHealth, li::kHealthSlot}, {li::kBindShowExtra, li::kExtraSlot}};
    for (const auto& b : bools) ok += cui::bindPersistentBool(ctrl, b.name, b.slot) ? 1 : 0;
    for (int i = 0; i < li::kMobVariants; ++i) {
        ok += cui::bindPersistentBool(ctrl, li::mobVariantBinding(i).c_str(), li::kMobVariantSlot + i) ? 1 : 0;
    }
    ok += cui::bindPersistentBool(ctrl, li::kBindMobPlayer, li::kMobPlayerSlot) ? 1 : 0;
    ok += cui::bindPersistentBool(ctrl, li::kBindMobOther, li::kMobOtherSlot) ? 1 : 0;
    ok += cui::bindPersistentFloat(ctrl, li::kBindX, li::kOffsetXSlot) ? 1 : 0;
    ok += cui::bindPersistentFloat(ctrl, li::kBindY, li::kOffsetYSlot) ? 1 : 0;
    const struct { const char* name; int slot; } texts[] = {
        {li::kBindName, li::kNameText}, {li::kBindId, li::kIdText}, {li::kBindCategory, li::kCategoryText},
        {li::kBindHealth, li::kHealthText}, {li::kBindEntityId, li::kEntityIdText}, {li::kBindExtra, li::kExtraText}};
    for (const auto& t : texts) ok += cui::bindPersistentText(ctrl, t.name, t.slot) ? 1 : 0;
    constexpr int kWanted = static_cast<int>(std::size(bools)) + li::kMobVariants + 4 + static_cast<int>(std::size(texts));
    if (ok != kWanted) {
        notice::failOnce("LookInfo.bound", std::format(L"LookInfo: bound only {} of {} values to the HUD controller", ok, kWanted),
                         "LookInfo: some HUD values could not be bound");
    }
    if (mc == nullptr) {
        notice::failOnce("LookInfo.hudManager", L"LookInfo: the HUD container manager is unknown; the icon stays empty",
                         "LookInfo: the block icon stays empty");
    }
}

MenuItem LookInfo::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    auto toggle = [&children](const wchar_t* label, std::atomic<bool>& value) {
        children.push_back(menu::toggle(
            label, [&value] { return value.load(std::memory_order_relaxed); },
            [&value] { value.store(!value.load(std::memory_order_relaxed), std::memory_order_relaxed); }));
    };
    toggle(L"Show ID", m_showId);
    toggle(L"Show category", m_showCategory);
    toggle(L"Show health", m_showHealth);
    toggle(L"Mob preview", m_showPreview);
    toggle(L"Block states", m_showStates);
    {
        MenuItem edit = menu::action(L"Edit position", [] { HUDEditor::instance().requestOpen(); });
        edit.value = [] { return std::wstring(L"Open"); };
        children.push_back(std::move(edit));
        MenuItem reset = menu::action(L"Reset position", [this] {
            setHudPlacement({li::kDefaultAnchor, li::kDefaultOffsetX, li::kDefaultOffsetY});
        });
        reset.value = [] { return std::wstring(L"Reset"); };
        children.push_back(std::move(reset));
    }
    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void LookInfo::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_anchor.store(std::clamp(Config::getInt(section, "anchor", li::kDefaultAnchor), 0, 8), std::memory_order_relaxed);
    m_offsetX.store(std::clamp(Config::getInt(section, "offsetX", li::kDefaultOffsetX), li::kOffsetMin, li::kOffsetMax),
                    std::memory_order_relaxed);
    m_offsetY.store(std::clamp(Config::getInt(section, "offsetY", li::kDefaultOffsetY), li::kOffsetMin, li::kOffsetMax),
                    std::memory_order_relaxed);
    m_showId.store(Config::getBool(section, "showId", true), std::memory_order_relaxed);
    m_showCategory.store(Config::getBool(section, "showCategory", true), std::memory_order_relaxed);
    m_showHealth.store(Config::getBool(section, "showHealth", true), std::memory_order_relaxed);
    m_showPreview.store(Config::getBool(section, "mobPreview", true), std::memory_order_relaxed);
    m_showStates.store(Config::getBool(section, "blockStates", false), std::memory_order_relaxed);
}

void LookInfo::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["anchor"] = m_anchor.load(std::memory_order_relaxed);
    section["offsetX"] = m_offsetX.load(std::memory_order_relaxed);
    section["offsetY"] = m_offsetY.load(std::memory_order_relaxed);
    section["showId"] = m_showId.load(std::memory_order_relaxed);
    section["showCategory"] = m_showCategory.load(std::memory_order_relaxed);
    section["showHealth"] = m_showHealth.load(std::memory_order_relaxed);
    section["mobPreview"] = m_showPreview.load(std::memory_order_relaxed);
    section["blockStates"] = m_showStates.load(std::memory_order_relaxed);
}

}
