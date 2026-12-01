#include "game/UiProbeInternal.h"

namespace tsukuyomi::uiprobe {

std::atomic<void*> g_settingsRegistry{nullptr};

std::string readStringView(const void* view)
{
    if (view == nullptr || !memory::isReadable(view, sizeof(void*) * 2)) {
        return {};
    }
    const char* text = nullptr;
    size_t length = 0;
    std::memcpy(&text, view, sizeof(text));
    std::memcpy(&length, static_cast<const char*>(view) + sizeof(void*), sizeof(length));
    if (text == nullptr || length == 0 || length > 200 || !memory::isReadable(text, length)) {
        return {};
    }
    std::string out(text, length);
    for (const char ch : out) {
        if (static_cast<unsigned char>(ch) < 0x20 || static_cast<unsigned char>(ch) > 0x7E) {
            return {};
        }
    }
    return out;
}

constexpr char kTabsGroupId[] = "settings-tabs-groups";

constexpr char kOwnGroupIdBytes[] = "tsukuyomi";

constexpr std::ptrdiff_t kCompId = 0x08;

constexpr std::ptrdiff_t kCompNameKey = 0x28;

constexpr std::ptrdiff_t kCompDescKey = 0x50;

constexpr std::ptrdiff_t kCompHasDesc = 0x70;

constexpr std::ptrdiff_t kCompPubCount = 0x158;

constexpr std::ptrdiff_t kCompPubPending = 0x1B0;

constexpr std::ptrdiff_t kCompNameMode = 0x1D9;

constexpr std::ptrdiff_t kCompBoolProvider = 0x1E0;

constexpr std::ptrdiff_t kCompActionLabel = 0x1E0;

constexpr std::ptrdiff_t kCompActionConfirm = 0x288;

constexpr std::ptrdiff_t kCompActionEnabledFn = 0x348;

constexpr std::ptrdiff_t kCompVisibleFnPtr = 0x130;

constexpr std::ptrdiff_t kCompVisibleFnEngaged = 0x138;

constexpr std::ptrdiff_t kCompActionEnabledFnPtr = 0x380;

constexpr std::ptrdiff_t kCompActionFnPtr = 0x3C0;

constexpr std::ptrdiff_t kCompType = 0x3C8;

std::atomic<void*> g_ownSectionComp{nullptr};

std::atomic<bool> g_ownCompsReady{false};

bool writeOwnString(void* slot, const char* text, size_t length)
{
    if (length <= kSsoCapacity) {
        writeSsoString(slot, text, length);
        return true;
    }
    auto* const p = static_cast<char*>(slot);
    void* const buf = hooks::callGameAllocate(length + 1);
    if (buf == nullptr) {
        writeSsoString(slot, "", 0);
        static std::atomic_bool told{false};
        if (!told.exchange(true)) notice::failOnce("UiProbe.stringAllocation", L"UiProbe: game string allocation failed; component construction stopped", "A settings row could not be built: string allocation failed");
        return false;
    }
    std::memcpy(buf, text, length);
    static_cast<char*>(buf)[length] = '\0';
    std::memset(p, 0, 0x20);
    const auto ptr = reinterpret_cast<std::uintptr_t>(buf);
    std::memcpy(p, &ptr, sizeof(ptr));
    const std::uintptr_t size = length;
    const std::uintptr_t room = length;
    std::memcpy(p + kStringSize, &size, sizeof(size));
    std::memcpy(p + kStringCapacity, &room, sizeof(room));
    return true;
}

void writeSsoString(void* slot, const char* text, size_t length)
{
    auto* const p = static_cast<char*>(slot);
    std::memset(p, 0, 0x20);
    if (length > kSsoCapacity) {
        length = kSsoCapacity;
    }
    std::memcpy(p, text, length);
    const std::uintptr_t size = length;
    const std::uintptr_t room = kSsoCapacity;
    std::memcpy(p + kStringSize, &size, sizeof(size));
    std::memcpy(p + kStringCapacity, &room, sizeof(room));
}

size_t neutralizeHeapStrings(unsigned char* dest, std::ptrdiff_t from, std::ptrdiff_t to,
                             std::ptrdiff_t skip)
{
    size_t hit = 0;
    for (std::ptrdiff_t off = from; off + 0x20 <= to; off += 8) {
        if (off == skip) {
            continue;
        }
        std::uintptr_t ptr = 0;
        std::uintptr_t size = 0;
        std::uintptr_t room = 0;
        std::memcpy(&ptr, dest + off, sizeof(ptr));
        std::memcpy(&size, dest + off + kStringSize, sizeof(size));
        std::memcpy(&room, dest + off + kStringCapacity, sizeof(room));
        if (room <= kSsoCapacity || room > 0x4000 || size > room || size == 0) {
            continue;
        }
        if (ptr == 0 || !memory::isReadable(reinterpret_cast<const void*>(ptr), size + 1)) {
            continue;
        }
        const auto* const text = reinterpret_cast<const char*>(ptr);
        bool printable = true;
        for (size_t i = 0; i < size && printable; ++i) {
            const auto ch = static_cast<unsigned char>(text[i]);
            printable = (ch >= 0x20 && ch <= 0x7E);
        }
        if (!printable) {
            continue;
        }
        writeSsoString(dest + off, "", 0);
        ++hit;
    }
    return hit;
}

void releaseOwnString(unsigned char* slot)
{
    std::uintptr_t room = 0;
    std::memcpy(&room, slot + kStringCapacity, sizeof(room));
    if (room > kSsoCapacity) {
        void* buffer = nullptr;
        std::memcpy(&buffer, slot, sizeof(buffer));
        hooks::callGameFree(buffer);
        writeSsoString(slot, "", 0);
    }
}

bool buildOwnComponent(unsigned char* dest, const void* donor, const char* id, size_t idLength,
                       const char* nameKey, size_t nameKeyLength,
                       unsigned char type = kCompTypeGroupInfo, void* boolProvider = nullptr,
                       std::uintptr_t originalBase = 0)
{
    if (donor == nullptr || !memory::isReadable(donor, kCompSize)) {
        return false;
    }
    std::memcpy(dest, donor, kCompSize);

    const auto donorBase =
        (originalBase != 0) ? originalBase : reinterpret_cast<std::uintptr_t>(donor);
    const auto ownBase = reinterpret_cast<std::uintptr_t>(dest);
    for (size_t off = 0; off + sizeof(std::uintptr_t) <= kCompSize; off += sizeof(std::uintptr_t)) {
        std::uintptr_t word = 0;
        std::memcpy(&word, dest + off, sizeof(word));
        if (word >= donorBase && word < donorBase + kCompSize) {
            const std::uintptr_t rebased = ownBase + (word - donorBase);
            std::memcpy(dest + off, &rebased, sizeof(rebased));
        }
    }

    if (type == 5) {
        std::memset(dest + 0x1D0, 0, 0x388 - 0x1D0);
    } else if (type == 2) {
        std::memset(dest + 0x1D0, 0, kCompType - 0x1D0);
        const float scale = 1.0f;
        std::memcpy(dest + 0x1E8, &scale, sizeof(scale));
    } else if (type == 4) {
        neutralizeHeapStrings(dest, 0x1D0, kCompType, kCompBoolProvider);
        std::memset(dest + kCompVisibleFn, 0, kCompVisibleFnEngaged - kCompVisibleFn);
        dest[kCompVisibleFnEngaged] = 0;
    }

    const std::uintptr_t head = ownBase + kCompPubList;
    std::memcpy(dest + kCompPubList, &head, sizeof(head));
    std::memcpy(dest + kCompPubList + 8, &head, sizeof(head));
    const std::uintptr_t zero = 0;
    std::memcpy(dest + kCompPubCount, &zero, sizeof(zero));
    std::memcpy(dest + kCompPubPending, &zero, sizeof(zero));

    if (!writeOwnString(dest + kCompId, id, idLength)) return false;
    if (!writeOwnString(dest + kCompNameKey, nameKey, nameKeyLength)) {
        releaseOwnString(dest + kCompId);
        return false;
    }
    writeSsoString(dest + kCompDescKey, "", 0);
    dest[kCompHasDesc] = 0;
    dest[kCompType] = type;
    dest[kCompNameMode] = 0;

    if (boolProvider != nullptr) {
        const auto value = reinterpret_cast<std::uintptr_t>(boolProvider);
        std::memcpy(dest + kCompBoolProvider, &value, sizeof(value));
    }

    if (type == 5) {
        writeSsoString(dest + kCompActionLabel, "", 0);
        const auto discard = [&] {
            releaseOwnString(dest + kCompId);
            releaseOwnString(dest + kCompNameKey);
            releaseOwnString(dest + kCompActionLabel);
            return false;
        };
        if (!prepareOwnActionVtable(dest + kCompActionFn)) {
            return discard();
        }
        std::memset(dest + kCompActionFn, 0, 0x40);
        const auto vtable = reinterpret_cast<std::uintptr_t>(&g_ownActionVtable[0]);
        std::memcpy(dest + kCompActionFn, &vtable, sizeof(vtable));
        const auto self = reinterpret_cast<std::uintptr_t>(dest) + kCompActionFn;
        std::memcpy(dest + kCompActionFnPtr, &self, sizeof(self));
        constexpr size_t kResetTail = sizeof(".reset") - 1;
        if (idLength > kResetTail && std::strcmp(id + idLength - kResetTail, ".reset") == 0) {
            constexpr char kResetLabel[] = "options.key.reset.buttonLabel";
            if (!writeOwnString(dest + kCompActionLabel, kResetLabel, sizeof(kResetLabel) - 1)) return discard();
        } else {
            char valueKey[kOwnItemIdMax]{};
            const size_t n = (std::min)(nameKeyLength, sizeof(valueKey) - 2);
            std::memcpy(valueKey, nameKey, n);
            valueKey[n] = kKeyValueSuffix;
            valueKey[n + 1] = '\0';
            writeSsoString(dest + kCompActionLabel, valueKey, n + 1);
        }
        {
            const auto* const donorEnabled = static_cast<const char*>(donor) + kCompActionEnabledFn;
            std::uintptr_t donorPtr = 0;
            std::memcpy(&donorPtr, donorEnabled + 0x38, sizeof(donorPtr));
            const void* const donorCallable =
                (donorPtr != 0) ? reinterpret_cast<const void*>(donorPtr) : donorEnabled;
            if (!prepareOwnEnabledVtable(donorCallable)) {
                notice::failOnce("UiProbe.enabledVtable", L"UiProbe: enabled vtable unavailable; component construction stopped", "A settings row could not be built: enabled state is unavailable");
                return discard();
            }
            {
                std::memset(dest + kCompActionEnabledFn, 0, 0x40);
                const auto vtable = reinterpret_cast<std::uintptr_t>(&g_ownEnabledVtable[0]);
                std::memcpy(dest + kCompActionEnabledFn, &vtable, sizeof(vtable));
                const auto self =
                    reinterpret_cast<std::uintptr_t>(dest) + kCompActionEnabledFn;
                std::memcpy(dest + kCompActionEnabledFnPtr, &self, sizeof(self));
            }
        }

        {
            const bool ready = prepareOwnVisibleVtable();
            if (!ready) {
                notice::failOnce("UiProbe.visibleVtable", L"UiProbe: visibility vtable unavailable; component construction stopped", "A settings row could not be built: visibility is unavailable");
                return discard();
            }
            if (ready) {
                std::memset(dest + kCompVisibleFn, 0, 0x40);
                const auto vtable = reinterpret_cast<std::uintptr_t>(&g_ownVisibleVtable[0]);
                std::memcpy(dest + kCompVisibleFn, &vtable, sizeof(vtable));
                const auto self = reinterpret_cast<std::uintptr_t>(dest) + kCompVisibleFn;
                std::memcpy(dest + kCompVisibleFnPtr, &self, sizeof(self));
            }
        }
        dest[kCompActionConfirm] = 0;
    }

    return true;
}

bool copyStdFunction(const void* source, void* dest)
{
    if (source == nullptr || dest == nullptr || !memory::isReadable(source, 0x40)) {
        return false;
    }
    std::memset(dest, 0, 0x40);
    std::uintptr_t impl = 0;
    std::memcpy(&impl, static_cast<const char*>(source) + 0x38, sizeof(impl));
    if (impl == 0 || !memory::isReadable(reinterpret_cast<const void*>(impl), sizeof(void*))) {
        return false;
    }
    std::uintptr_t vtable = 0;
    std::memcpy(&vtable, reinterpret_cast<const void*>(impl), sizeof(vtable));
    if (vtable == 0 || !memory::isReadable(reinterpret_cast<const void*>(vtable), 8 * 5)) {
        return false;
    }
    std::uintptr_t copyFn = 0;
    std::memcpy(&copyFn, reinterpret_cast<const void*>(vtable), sizeof(copyFn));
    if (copyFn == 0) {
        return false;
    }
    using CopyFn = void*(__fastcall*)(void*, void*);
    void* made = nullptr;
    __try {
        made = reinterpret_cast<CopyFn>(copyFn)(reinterpret_cast<void*>(impl), dest);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    if (made == nullptr) {
        return false;
    }
    std::memcpy(static_cast<char*>(dest) + 0x38, &made, sizeof(made));
    return true;
}

constexpr size_t kMaxOwnProviders = kMaxOwnItems + 1;

std::atomic<bool> g_ownItemsIncomplete{false};

alignas(16) unsigned char g_ownProviderPool[kMaxOwnProviders][0x40]{};

std::atomic<size_t> g_ownProviderCount{0};

std::atomic<bool> g_ownProvidersReady{false};

alignas(16) unsigned char g_vanillaBorrowedProvider[0x40]{};

std::atomic<bool> g_vanillaBorrowedReady{false};

bool callStdFunctionInto(void* fn, void* out)
{
    if (fn == nullptr || out == nullptr) {
        return false;
    }
    std::uintptr_t impl = 0;
    std::memcpy(&impl, static_cast<const char*>(fn) + 0x38, sizeof(impl));
    if (impl == 0 || !memory::isReadable(reinterpret_cast<const void*>(impl), sizeof(void*))) {
        return false;
    }
    std::uintptr_t vtable = 0;
    std::memcpy(&vtable, reinterpret_cast<const void*>(impl), sizeof(vtable));
    if (vtable == 0 || !memory::isReadable(reinterpret_cast<const void*>(vtable), 8 * 5)) {
        return false;
    }
    std::uintptr_t doCall = 0;
    std::memcpy(&doCall, reinterpret_cast<const void*>(vtable + 0x10), sizeof(doCall));
    if (doCall == 0) {
        return false;
    }
    using CallFn = void(__fastcall*)(void*, void*);
    __try {
        reinterpret_cast<CallFn>(doCall)(reinterpret_cast<void*>(impl), out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

void* findSettingsNode(void* registry, const std::wstring& id, std::size_t headOffset)
{
    if (registry == nullptr || !memory::isReadable(static_cast<const char*>(registry) + headOffset, 16)) return nullptr;
    std::uintptr_t head = 0;
    std::size_t count = 0;
    std::memcpy(&head, static_cast<const char*>(registry) + headOffset, sizeof(head));
    std::memcpy(&count, static_cast<const char*>(registry) + headOffset + 8, sizeof(count));
    if (!memory::isReadable(reinterpret_cast<const void*>(head), 16)) return nullptr;
    std::uintptr_t node = 0;
    std::memcpy(&node, reinterpret_cast<const void*>(head), sizeof(node));
    std::uintptr_t previous = head;
    for (std::size_t walked = 0; node != head; ++walked) {
        if (walked >= count || !memory::isReadable(reinterpret_cast<const void*>(node), 0x48)) return nullptr;
        std::uintptr_t back = 0;
        std::memcpy(&back, reinterpret_cast<const char*>(node) + 8, sizeof(back));
        if (back != previous) return nullptr;
        if (readString(reinterpret_cast<const char*>(node) + 0x10) == id) return reinterpret_cast<void*>(node);
        previous = node;
        std::memcpy(&node, reinterpret_cast<const void*>(node), sizeof(node));
    }
    return nullptr;
}

void* findRegistryNode(void* registry, const std::wstring& id)
{
    return findSettingsNode(registry, id, 0x10);
}

bool captureKeyGroupProvider(void* registry)
{
    if (g_vanillaBorrowedReady.load()) {
        return true;
    }
    constexpr char kSourceId[] = "keyboardAndMouse.inputGroup.standard";
    const std::wstring want(kSourceId, kSourceId + sizeof(kSourceId) - 1);
    void* const node = findRegistryNode(registry, want);
    if (node == nullptr) {
        return false;
    }
    const bool ok = copyStdFunction(static_cast<char*>(node) + 0x30, g_vanillaBorrowedProvider);
    g_vanillaBorrowedReady.store(ok);
    return ok;
}

void onSettingsGroupRegister(void* registry, const void* idView, void* provider)
{
    const std::string id = readStringView(idView);
    if (registry != nullptr) {
        g_settingsRegistry.store(registry);
    }
    if (id == kTabsGroupId) {
        buildOwnItems();
        size_t need = 1;
        const size_t items = g_ownItemCount.load();
        for (size_t i = 0; i < items; ++i) {
            if (g_ownItems[i].type == kCompTypeGroupInfo) {
                ++need;
            }
        }
        if (need > kMaxOwnProviders) {
            notice::failOnce("UiProbe.providerLimit", L"UiProbe: settings providers exceed storage; later tabs omitted", "Some Tsukuyomi settings tabs were omitted: the provider limit was reached");
            need = kMaxOwnProviders;
        }
        size_t made = 0;
        for (; made < need; ++made) {
            if (!copyStdFunction(provider, g_ownProviderPool[made])) {
                break;
            }
        }
        if (useOwnKeyGroups()) {
            captureKeyGroupProvider(registry);
        }
        g_ownProviderCount.store(made);
        g_ownProvidersReady.store(made == need && made > 0);
        if (made != need || made == 0) notice::failOnce("UiProbe.providers", L"UiProbe: settings providers could not be copied; Tsukuyomi section unavailable", "The Tsukuyomi settings section could not be built");
    }
}

std::uintptr_t g_ownViewPool[kMaxOwnProviders][2]{};

std::atomic<void*> g_donorByType[16]{};

struct DonorTemplate {
    unsigned char bytes[kCompSize];
    std::uintptr_t base;
    bool ready;
};

DonorTemplate g_donorTemplate[2]{};

void* findDonorByType(unsigned char type, const char* const* candidates, size_t count)
{
    void* const registry = g_settingsRegistry.load();
    if (registry == nullptr) {
        return (type < 16) ? g_donorByType[type].load() : nullptr;
    }
    for (size_t i = 0; i < count; ++i) {
        std::uintptr_t view[2] = {reinterpret_cast<std::uintptr_t>(candidates[i]),
                                  std::strlen(candidates[i])};
        void* const found = hooks::callSettingsFindComponent(registry, view);
        if (found != nullptr && memory::isReadable(found, kCompType + 1)
            && static_cast<const unsigned char*>(found)[kCompType] == type) {
            return found;
        }
    }
    void* const warm = (type < 16) ? g_donorByType[type].load() : nullptr;
    if (warm == nullptr) {
        return nullptr;
    }
    if (!memory::isReadable(warm, kCompType + 1)
        || static_cast<const unsigned char*>(warm)[kCompType] != type) {
        g_donorByType[type].store(nullptr);
        return nullptr;
    }
    return warm;
}

void* findBooleanDonor()
{
    static const char* const kCandidates[] = {
        "accessibility.tts_enabled",
        "accessibility.tts_enable_ui",
        "accessibility.open_chat_message",
        "accessibility.gameplay.subtitles.enable",
    };
    return findDonorByType(0, kCandidates, std::size(kCandidates));
}

void* findOptionDonor()
{
    static const char* const kCandidates[] = {
        "accessibility.chat_message_duration",
        "accessibility.toast_notification_duration",
        "accessibility.ui_scale_modifier",
    };
    return findDonorByType(3, kCandidates, std::size(kCandidates));
}

void* findNumberDonor()
{
    static const char* const kCandidates[] = {
        "accessibility.tts_volume",
        "accessibility.darkness_effect_strength",
        "accessibility.screen_distortion",
        "accessibility.glint_strength",
    };
    return findDonorByType(2, kCandidates, std::size(kCandidates));
}

std::string readCompId(const void* comp)
{
    if (comp == nullptr || !memory::isReadable(comp, kCompId + 0x20)) {
        return {};
    }
    const auto* const slot = static_cast<const char*>(comp) + kCompId;
    std::uintptr_t size = 0;
    std::uintptr_t room = 0;
    std::memcpy(&size, slot + kStringSize, sizeof(size));
    std::memcpy(&room, slot + kStringCapacity, sizeof(room));
    if (size == 0 || size > 200 || room < size) {
        return {};
    }
    const char* text = slot;
    if (room > kSsoCapacity) {
        std::uintptr_t ptr = 0;
        std::memcpy(&ptr, slot, sizeof(ptr));
        if (ptr == 0 || !memory::isReadable(reinterpret_cast<const void*>(ptr), size)) {
            return {};
        }
        text = reinterpret_cast<const char*>(ptr);
    }
    std::string out(text, size);
    for (const char ch : out) {
        if (static_cast<unsigned char>(ch) < 0x20 || static_cast<unsigned char>(ch) > 0x7E) {
            return {};
        }
    }
    return out;
}

void* findTextDonorPreferred()
{
    static const char* const kCandidates[] = {
        "game.general.worldName",
        "game.worldPreferences.worldSeed.string",
        "game.cheats.randomTickSpeed.string",
        "game.worldOptions.respawnRadius",
    };
    void* const registry = g_settingsRegistry.load();
    if (registry == nullptr) {
        return nullptr;
    }
    for (const char* const candidate : kCandidates) {
        std::uintptr_t view[2] = {reinterpret_cast<std::uintptr_t>(candidate),
                                  std::strlen(candidate)};
        void* const found = hooks::callSettingsFindComponent(registry, view);
        if (found != nullptr && memory::isReadable(found, kCompType + 1)
            && static_cast<const unsigned char*>(found)[kCompType] == 4) {
            return found;
        }
    }
    return nullptr;
}

void* findTextDonor()
{
    if (void* const good = findTextDonorPreferred(); good != nullptr) {
        return good;
    }
    static const char* const kCandidates[] = {
        "account.change_name",
    };
    return findDonorByType(4, kCandidates, std::size(kCandidates));
}

std::atomic<void*> g_ownGroupDonor{nullptr};

void* findActionDonor();

void* findTextDonorPreferred();

void* findRegistryNode(void* registry, const std::wstring& id);

bool callStdFunctionInto(void* fn, void* out);

bool ensureOwnItem(size_t index)
{
    if (index >= g_ownItemCount.load() || index >= kMaxOwnItems) {
        return false;
    }
    OwnItem& item = g_ownItems[index];
    if (item.optionFailed) return false;
    if (item.comp != nullptr) {
        if (item.type == 4 && item.weakBody && findTextDonorPreferred() != nullptr) {
            item.comp = nullptr;
            item.weakBody = false;
            log().info(L"UiProbe: rebuilding the text row {} with a better body",
                       toUtf16(item.id));
        } else {
            return true;
        }
    }
    const bool isGroup = (item.type == kCompTypeGroupInfo);
    void* donor = nullptr;
    void* providerDonor = nullptr;
    std::uintptr_t donorBase = 0;
    if (isGroup) {
        donor = g_ownGroupDonor.load();
    } else if (item.type == 2) {
        donor = findNumberDonor();
        providerDonor = donor;
    } else if (item.type == 5) {
        donor = findActionDonor();
        providerDonor = donor;
    } else if (item.type == 4) {
        donor = findTextDonorPreferred();
        item.weakBody = (donor == nullptr);
        if (donor == nullptr) {
            donor = findTextDonor();
        }
        providerDonor = nullptr;
        if (donor == nullptr) {
            static std::atomic<bool> told{false};
            if (!told.exchange(true)) {
                {
                    static std::atomic_bool nbTold{false};
                    if (!nbTold.exchange(true)) notice::failOnce("UiProbe.NoTextDonorForTheRowWillNot", std::format(L"UiProbe: no text donor for {} - the row will not appear",
                           toUtf16(item.id)), "Settings rows are incomplete: a text row has no template");
                }
            }
        }
    } else if (item.type == 3) {
        donor = findOptionDonor();
        providerDonor = donor;
    } else {
        donor = findBooleanDonor();
        providerDonor = donor;
    }
    if (donor == nullptr && item.type == 5 && g_donorTemplate[1].ready) {
        donor = g_donorTemplate[1].bytes;
        providerDonor = donor;
        donorBase = g_donorTemplate[1].base;
    }
    if (donor == nullptr && item.type == 4 && g_donorTemplate[0].ready) {
        donor = g_donorTemplate[0].bytes;
        donorBase = g_donorTemplate[0].base;
    }
    if (donor == nullptr) {
        g_ownItemsIncomplete.store(true);
        return false;
    }
    const size_t slot = g_providerLinkCount.load();
    if ((item.type == 0 || item.type == 2 || item.type == 3 || item.type == 4) && slot >= kMaxOwnItems) return false;
    void* provider = nullptr;
    if (item.type == 4) {
        if (!prepareOwnTextVtable()) {
            return false;
        }
        void* const own = hooks::callGameAllocate(kBoolProviderSize);
        if (own == nullptr) {
            return false;
        }
        std::memset(own, 0, kBoolProviderSize);
        const auto vtable = reinterpret_cast<std::uintptr_t>(&g_ownTextVtable[0]);
        std::memcpy(own, &vtable, sizeof(vtable));
        provider = own;
    } else if (item.type == 0 || item.type == 2 || item.type == 3) {
        std::uintptr_t donorProvider = 0;
        std::memcpy(&donorProvider, static_cast<const char*>(providerDonor) + kCompBoolProvider,
                    sizeof(donorProvider));
        const bool isNumber = (item.type == 2);
        const bool isOption = (item.type == 3);
        const size_t providerSize = kBoolProviderSize;
        if (donorProvider == 0
            || !memory::isReadable(reinterpret_cast<const void*>(donorProvider), providerSize)) {
            return false;
        }
        bool vtableOk = false;
        if (isOption) {
            vtableOk = prepareOwnOptionVtable(reinterpret_cast<const void*>(donorProvider));
        } else if (isNumber) {
            vtableOk = prepareOwnNumberVtable(reinterpret_cast<const void*>(donorProvider));
        } else {
            vtableOk = prepareOwnBoolVtable(reinterpret_cast<const void*>(donorProvider));
        }
        if (!vtableOk) {
            return false;
        }
        void* const own = hooks::callGameAllocate(providerSize);
        if (own == nullptr) {
            return false;
        }
        std::memcpy(own, reinterpret_cast<const void*>(donorProvider), providerSize);
        const auto vtable = reinterpret_cast<std::uintptr_t>(
            isOption ? &g_ownOptionVtable[0]
                     : (isNumber ? &g_ownNumberVtable[0] : &g_ownBoolVtable[0]));
        std::memcpy(own, &vtable, sizeof(vtable));
        if (isOption) {
            std::memset(static_cast<char*>(own) + kOptionProviderList, 0,
                        sizeof(std::uintptr_t) * 3);
        }
        provider = own;
    }
    auto* const comp = static_cast<unsigned char*>(hooks::callGameAllocate(kCompSize));
    if (!comp) {
        if (provider) hooks::callGameFree(provider);
        return false;
    }
    const size_t idLength = std::strlen(item.id);
    if (!buildOwnComponent(comp, donor, item.id, idLength, item.nameKey,
                           std::strlen(item.nameKey), item.type, provider, donorBase)) {
        hooks::callGameFree(comp);
        if (provider) hooks::callGameFree(provider);
        return false;
    }
    if (item.type == 2) {
        const float scale = ownItemNumberScale(static_cast<int>(index));
        std::memcpy(comp + 0x1E8, &scale, sizeof(scale));
    }
    if (item.type == 3) {
            const MenuItem* const source = ownMenuItem(static_cast<int>(index));
        if (source == nullptr || !buildOwnOptionSet(static_cast<int>(index), *source)) {
            item.optionFailed = true;
            releaseOwnString(comp + kCompId);
            releaseOwnString(comp + kCompNameKey);
            hooks::callGameFree(comp);
            hooks::callGameFree(provider);
            notice::failOnce("UiProbe.optionRow", L"UiProbe: option list could not be built; row omitted", "An option row could not be built");
            return false;
        }
    }
    if (provider) {
        g_providerLinks[slot] = {provider, static_cast<int>(index)};
        g_providerLinkCount.store(slot + 1);
    }
    item.comp = comp;
    return true;
}

void* findActionDonor()
{
    void* const registry = g_settingsRegistry.load();
    if (registry == nullptr) {
        return nullptr;
    }
    static const char* const kCandidates[] = {
        "accessibility.reset",
        "general.restartTutorial",
        "controller.reset",
    };
    for (const char* candidate : kCandidates) {
        std::uintptr_t view[2] = {reinterpret_cast<std::uintptr_t>(candidate),
                                  std::strlen(candidate)};
        void* const found = hooks::callSettingsFindComponent(registry, view);
        if (found != nullptr && memory::isReadable(found, kCompSize)
            && static_cast<const unsigned char*>(found)[kCompType] == 5) {
            return found;
        }
    }
    return nullptr;
}

void rebuildOwnComponents(void* groupDonor)
{
    buildOwnItems();
    g_ownCompsReady.store(false);
    g_ownSectionComp.store(nullptr);
    g_ownGroupDonor.store(groupDonor);
    for (auto& comp : g_guiScaleComponents) comp.store(nullptr);
    for (auto& comp : g_guiScaleInserted) comp.store(nullptr);
    g_guiScalePublish.store(false);
    g_providerLinkCount.store(0);
    g_ownOptionSetCount.store(0);
    for (size_t w = 0; w < kPublishWords; ++w) {
        g_publishMask[w].store(0);
    }
    for (auto& one : g_ownPending) {
        one.has.store(false);
    }
    {
        const std::lock_guard<std::mutex> lock(g_ownPendingTextMutex);
        for (auto& one : g_ownPendingText) {
            one.has = false;
        }
    }
    g_textSettle.index.store(-1);
    for (auto& slot : g_donorByType) {
        slot.store(nullptr);
    }

    auto* const section = static_cast<unsigned char*>(hooks::callGameAllocate(kCompSize));
    const bool sectionOk =
        (section != nullptr)
        && buildOwnComponent(section, groupDonor, kOwnGroupIdBytes, sizeof(kOwnGroupIdBytes) - 1,
                             kOwnSettingsNameKey, sizeof(kOwnSettingsNameKey) - 1);
    if (section && !sectionOk) hooks::callGameFree(section);
    g_ownSectionComp.store(sectionOk ? section : nullptr);

    const size_t items = g_ownItemCount.load();
    int madeTabs = 0;
    for (size_t i = 0; i < items; ++i) {
        g_ownItems[i].comp = nullptr;
        g_ownItems[i].weakBody = false;
        g_ownItems[i].optionFailed = false;
    }
    for (size_t i = 0; i < items; ++i) {
        if (g_ownItems[i].type == kCompTypeGroupInfo && ensureOwnItem(i)) {
            ++madeTabs;
        }
    }
    g_ownCompsReady.store(sectionOk && madeTabs > 0);
}

bool reservePointers(void* out, const std::uintptr_t (&vec)[3], size_t bytes, size_t kept, std::uintptr_t& begin)
{
    if (vec[2] < vec[1] || vec[1] < vec[0] || !memory::isWritable(out, sizeof(vec))) return false;
    const auto capacity = vec[2] - vec[0];
    if (capacity >= bytes) {
        begin = vec[0];
        return memory::isWritable(reinterpret_cast<void*>(begin), bytes);
    }
    void* old = reinterpret_cast<void*>(vec[0]);
    if (capacity >= 4096) {
        if (vec[0] < sizeof(void*) || !memory::copyGuarded(reinterpret_cast<void*>(vec[0] - sizeof(void*)), &old, sizeof(old))) return false;
        const auto distance = vec[0] - reinterpret_cast<std::uintptr_t>(old);
        if (!old || distance < sizeof(void*) || distance > 39) return false;
    }
    if (kept > vec[1] - vec[0] || (kept && !memory::isReadable(reinterpret_cast<void*>(vec[0]), kept))) return false;
    const bool aligned = bytes >= 4096;
    void* const raw = hooks::callGameAllocate(bytes + (aligned ? 39 : 0));
    if (!raw) return false;
    begin = reinterpret_cast<std::uintptr_t>(raw);
    if (aligned) {
        begin = (begin + 39) & ~std::uintptr_t{31};
        std::memcpy(reinterpret_cast<void*>(begin - sizeof(void*)), &raw, sizeof(raw));
    }
    if (kept) std::memcpy(reinterpret_cast<void*>(begin), reinterpret_cast<void*>(vec[0]), kept);
    if (old && !hooks::callGameFree(old)) {
        hooks::callGameFree(raw);
        return false;
    }
    const std::uintptr_t made[3]{begin, begin + kept, begin + bytes};
    std::memcpy(out, made, sizeof(made));
    return true;
}

void fillOwnItemsByPrefix(void* out, const std::uintptr_t (&vec)[3],
                          const std::wstring& prefix)
{
    void* picked[kMaxOwnItems]{};
    size_t picks = 0;
    const size_t items = g_ownItemCount.load();
    std::string want(prefix.begin(), prefix.end());
    for (size_t i = 0; i < items && picks < kMaxOwnItems; ++i) {
        const char* const id = g_ownItems[i].id;
        if (std::strncmp(id, want.c_str(), want.size()) != 0) {
            continue;
        }

        if (ensureOwnItem(i) && g_ownItems[i].comp != nullptr) {
            picked[picks++] = g_ownItems[i].comp;
        }
    }
    if (picks == 0) {
        std::memcpy(static_cast<char*>(out) + 0x08, &vec[0], sizeof(vec[0]));
        return;
    }
    std::uintptr_t begin = 0;
    if (!reservePointers(out, vec, picks * sizeof(void*), 0, begin)) {
        notice::failOnce("UiProbe.rowsGrow", L"UiProbe: cannot grow settings rows", "Settings rows could not be built");
        return;
    }
    for (size_t i = 0; i < picks; ++i) {
        const auto value = reinterpret_cast<std::uintptr_t>(picked[i]);
        std::memcpy(reinterpret_cast<void*>(begin + i * 8), &value, sizeof(value));
    }
    const std::uintptr_t end = begin + picks * 8;
    std::memcpy(static_cast<char*>(out) + 0x08, &end, sizeof(end));
}

void fillOwnGroup(void* out, const std::uintptr_t (&vec)[3], int owner)
{
    void* picked[kMaxOwnItems]{};
    size_t picks = 0;
    const size_t items = g_ownItemCount.load();
    if (owner < 0) {
        for (size_t i = 0; i < items && picks < kMaxOwnItems; ++i) {
            if (g_ownItems[i].type == kCompTypeGroupInfo && g_ownItems[i].child < 0
                && g_ownItems[i].comp != nullptr) {
                picked[picks++] = g_ownItems[i].comp;
            }
        }
        std::stable_partition(picked, picked + picks, [](void* comp) {
            const int index = findOwnItemByComp(comp);
            if (index < 0) {
                return false;
            }
            const int module = g_ownItems[static_cast<size_t>(index)].module;
            if (module < 0 || static_cast<size_t>(module) >= g_ownMenuTree.size()) {
                return false;
            }
            const MenuItem& tab = g_ownMenuTree[static_cast<size_t>(module)];
            return tab.isFavorite && tab.isFavorite();
        });
    } else {
        const int module = g_ownItems[static_cast<size_t>(owner)].module;
        for (size_t i = 0; i < items && picks < kMaxOwnItems; ++i) {
            const bool isTabItself = (g_ownItems[i].child < 0);
            const bool isOwnRow = std::strncmp(g_ownItems[i].id, "tk.m", 4) == 0;
            if (g_ownItems[i].module == module && !isTabItself && isOwnRow) {
                if (ensureOwnItem(i) && g_ownItems[i].comp != nullptr) {
                    picked[picks++] = g_ownItems[i].comp;
                }
            }
        }
        if (useOwnKeyGroups()) {
            for (size_t i = 0; i < items && picks < kMaxOwnItems; ++i) {
                if (g_ownItems[i].child == 9999 && g_ownItems[i].module == module
                    && ensureOwnItem(i) && g_ownItems[i].comp != nullptr) {
                    picked[picks++] = g_ownItems[i].comp;
                    break;
                }
            }
        }
    }
    if (picks == 0) {
        std::memcpy(static_cast<char*>(out) + 0x08, &vec[0], sizeof(vec[0]));
        return;
    }
    std::uintptr_t begin = 0;
    if (!reservePointers(out, vec, picks * sizeof(void*), 0, begin)) {
        notice::failOnce("UiProbe.rowsGrow", L"UiProbe: cannot grow settings rows", "Settings rows could not be built");
        return;
    }
    for (size_t i = 0; i < picks; ++i) {
        const auto value = reinterpret_cast<std::uintptr_t>(picked[i]);
        std::memcpy(reinterpret_cast<void*>(begin + i * 8), &value, sizeof(value));
    }
    const std::uintptr_t end = begin + picks * 8;
    std::memcpy(static_cast<char*>(out) + 0x08, &end, sizeof(end));
}

void beforeSettingsGroupResolve(void* registry, const void* idView)
{
    if (readStringView(idView) != kTabsGroupId || !writes::allowed("SettingsGroupRegister")
        || !writes::allowed("SettingsProviderCall") || !writes::allowed("SettingsFindComponent")) return;
    auto* const tabs = static_cast<char*>(findRegistryNode(registry, L"settings-tabs-groups"));
    if (tabs == nullptr || !memory::isReadable(tabs, 0x70)) return;
    void* impl = nullptr;
    std::memcpy(&impl, tabs + 0x68, sizeof(impl));
    if (impl != tabs + 0x30) return;
    if (findRegistryNode(registry, L"tsukuyomi") == nullptr) {
        onSettingsGroupRegister(registry, idView, tabs + 0x30);
        afterSettingsGroupRegister(registry, idView, tabs + 0x30);
    }
    if (findRegistryNode(registry, L"tsukuyomi") == nullptr) return;
    auto* const cached = static_cast<char*>(findSettingsNode(registry, L"settings-tabs-groups", 0x50));
    if (cached != nullptr && memory::isWritable(cached + 0x30, 0x18)) {
        std::uintptr_t vec[3]{};
        std::memcpy(vec, cached + 0x30, sizeof(vec));
        if (vec[1] < vec[0] || vec[2] < vec[1] || (vec[1] - vec[0]) % sizeof(void*) != 0) return;
        const std::size_t bytes = vec[1] - vec[0];
        if (bytes != 0 && !memory::isReadable(reinterpret_cast<const void*>(vec[0]), bytes)) return;
        for (std::uintptr_t at = vec[0]; at < vec[1]; at += sizeof(void*)) {
            const void* comp = nullptr;
            std::memcpy(&comp, reinterpret_cast<const void*>(at), sizeof(comp));
            if (readCompId(comp) == kOwnGroupIdBytes) return;
        }
        onSettingsProviderCall(impl, cached + 0x30);
    }
    static std::atomic<bool> told{false};
    if (!told.exchange(true)) log().info(L"UiProbe: registered our settings groups in an existing registry");
}

void afterSettingsGroupRegister(void* registry, const void* idView, void* provider)
{
    (void)provider;
    if (!g_ownProvidersReady.load()) {
        return;
    }
    const std::string id = readStringView(idView);
    if (id != kTabsGroupId) {
        return;
    }
    static const bool kContentsBlocked =
        !writes::allowed("SettingsProviderCall") || !writes::allowed("SettingsFindComponent");
    if (kContentsBlocked) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true)) {
            log().warn(L"UiProbe: our settings tab is not added (SettingsProviderCall or "
                       L"SettingsFindComponent is turned off in hooks.json)");
        }
        return;
    }
    buildOwnItems();

    size_t used = 0;
    int ok = 0;
    int failed = 0;
    const auto registerOne = [&](const char* groupId, size_t length) {
        if (used >= g_ownProviderCount.load() || used >= kMaxOwnProviders) {
            ++failed;
            return;
        }
        g_ownViewPool[used][0] = reinterpret_cast<std::uintptr_t>(groupId);
        g_ownViewPool[used][1] = length;
        if (hooks::callSettingsGroupRegister(registry, g_ownViewPool[used],
                                             g_ownProviderPool[used])) {
            ++ok;
        } else {
            ++failed;
        }
        ++used;
    };

    const size_t items = g_ownItemCount.load();
    registerOne(kOwnGroupIdBytes, sizeof(kOwnGroupIdBytes) - 1);
    for (size_t i = 0; i < items; ++i) {
        if (g_ownItems[i].type != kCompTypeGroupInfo || g_ownItems[i].child < 0) {
            continue;
        }
        registerOne(g_ownItems[i].id, std::strlen(g_ownItems[i].id));
    }
    for (size_t i = 0; i < items; ++i) {
        if (g_ownItems[i].type == kCompTypeGroupInfo && g_ownItems[i].child < 0) {
            registerOne(g_ownItems[i].id, std::strlen(g_ownItems[i].id));
        }
    }
    if (failed != 0) notice::failOnce("UiProbe.registerTabs", L"UiProbe: settings tab registration failed; some tabs omitted", "Some Tsukuyomi settings tabs could not be registered");
    g_ownProvidersReady.store(false);
}

void flushGuiScalePublishes()
{
    if (!g_guiScalePublish.exchange(false)) return;
    for (auto& slot : g_guiScaleComponents) {
        const auto* const comp = slot.load();
        if (customguiscale::isCustomComponentId(readCompId(comp))) publishOwnComponent(comp);
    }
    for (auto& slider : g_guiScaleSliders) publishOwnComponent(ownItemComponent(slider.load()));
}

void onGuiScaleGroupBuilt(void* out, int which)
{
    if (!customguiscale::active() || which < 0 || which > 1 || out == nullptr || !memory::isReadable(out, 0x18)) {
        return;
    }
    std::uintptr_t vec[3]{};
    std::memcpy(vec, out, sizeof(vec));
    if (vec[0] == 0 || vec[1] <= vec[0] || vec[2] < vec[1] || (vec[1] - vec[0]) % 8 != 0
        || !memory::isReadable(reinterpret_cast<const void*>(vec[0]), vec[1] - vec[0])
        || !memory::isWritable(out, sizeof(vec))) {
        return;
    }
    const size_t count = (vec[1] - vec[0]) / 8;
    size_t at = count;
    for (size_t i = 0; i < count; ++i) {
        void* comp = nullptr;
        std::memcpy(&comp, reinterpret_cast<const void*>(vec[0] + i * 8), sizeof(comp));
        if (comp == nullptr || !memory::isReadable(comp, kCompType + 1)) {
            continue;
        }
        if (static_cast<const unsigned char*>(comp)[kCompType] == 2) {
            g_donorByType[2].store(comp);
        }
        if (at == count && customguiscale::isCustomComponentId(readCompId(comp))) {
            at = i;
            g_guiScaleComponents[which].store(static_cast<const unsigned char*>(comp));
        }
    }
    if (at == count) {
        return;
    }
    buildOwnItems();
    const int slider = g_guiScaleSliders[which].load();
    if (slider < 0 || !ensureOwnItem(static_cast<size_t>(slider))) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) {
            {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) notice::failOnce("UiProbe.TheCustomScaleSliderCouldNotBeBuilt", L"CustomGuiScale: the Custom scale slider could not be built (no number component to copy)", "Settings rows are incomplete: the Custom scale slider could not be built");
            }
        }
        return;
    }
    void* const own = g_ownItems[static_cast<size_t>(slider)].comp;
    if (own == nullptr || g_guiScaleInserted[which].exchange(own) == own) {
        static std::atomic<bool> told{false};
        if (own != nullptr && !told.exchange(true)) {
            log().warn(L"CustomGuiScale: the settings group was built twice for one settings model; the slider is "
                       L"left out of the second list (it is owned by the first)");
        }
        return;
    }
    const size_t bytes = (count + 1) * sizeof(void*);
    std::uintptr_t begin = 0;
    if (!reservePointers(out, vec, bytes, count * sizeof(void*), begin)) {
        g_guiScaleInserted[which].store(nullptr);
        notice::failOnce("UiProbe.scaleGrow", L"UiProbe: cannot grow scale rows", "Scale row could not be added");
        return;
    }
    auto* const slots = reinterpret_cast<std::uintptr_t*>(begin);
    std::memmove(slots + at + 2, slots + at + 1, (count - at - 1) * sizeof(void*));
    slots[at + 1] = reinterpret_cast<std::uintptr_t>(own);
    const auto end = begin + bytes;
    std::memcpy(static_cast<char*>(out) + 8, &end, sizeof(end));
}

void onSettingsProviderCall(void* self, void* out)
{
    if (self == nullptr || out == nullptr || !memory::isReadable(out, 0x18)) {
        return;
    }
    std::uintptr_t vec[3]{};
    std::memcpy(vec, out, sizeof(vec));
    if (vec[0] == 0 || vec[1] <= vec[0]) {
        return;
    }
    const std::uintptr_t bytes = vec[1] - vec[0];

    const std::wstring group = readString(static_cast<const char*>(self) - 0x20);

    const size_t count = static_cast<size_t>(bytes / 8);

    if (group == L"settings-tabs-groups") {
        if (count >= 1) {
            std::uintptr_t donor = 0;
            std::memcpy(&donor, reinterpret_cast<const void*>(vec[0]), sizeof(donor));
            rebuildOwnComponents(reinterpret_cast<void*>(donor));
        }
        if (g_ownCompsReady.load()) {
            std::uintptr_t begin = 0;
            if (!reservePointers(out, vec, (count + 1) * 8, count * 8, begin)) {
                {
                    static std::atomic_bool nbTold{false};
                    if (!nbTold.exchange(true)) notice::failOnce("UiProbe.CouldNotGrowTheListAllocationFailed", L"UiProbe: could not grow the list (allocation failed)", "Settings rows are incomplete: the list could not grow");
                }
                return;
            }
            const auto own = reinterpret_cast<std::uintptr_t>(g_ownSectionComp.load());
            std::memcpy(reinterpret_cast<void*>(begin + count * 8), &own, sizeof(own));
            const auto end = begin + (count + 1) * 8;
            std::memcpy(static_cast<char*>(out) + 8, &end, sizeof(end));
        }
        return;
    }

    if (!g_ownCompsReady.load()) {
        return;
    }

    if (group == L"tsukuyomi") {
        fillOwnGroup(out, vec, -1);
        return;
    }

    if (group.size() > 4 && group.compare(0, 4, L"tk.g") == 0) {
        fillOwnItemsByPrefix(out, vec, group + L".");
        return;
    }
    if (useOwnKeyGroups() && group.size() > 4 && group.compare(0, 4, L"tk.k") == 0) {
        char idBytes[kOwnItemIdMax]{};
        size_t n = 0;
        for (; n + 1 < sizeof(idBytes) && n < group.size(); ++n) {
            idBytes[n] = static_cast<char>(group[n]);
        }
        idBytes[n] = '\0';
        const int which = ownKeyGroupIndex(idBytes);
        if (which >= 0) {
            if (g_vanillaBorrowedReady.load()) {
                const bool ok = callStdFunctionInto(g_vanillaBorrowedProvider, out);
                if (ok) {
                    std::uintptr_t made[3]{};
                    std::memcpy(made, out, sizeof(made));
                    const size_t n = (made[1] >= made[0]) ? (made[1] - made[0]) / 8 : 0;
                    size_t kept = 0;
                    for (size_t i = 0; i < n; ++i) {
                        std::uintptr_t comp = 0;
                        std::memcpy(&comp, reinterpret_cast<const void*>(made[0] + i * 8),
                                    sizeof(comp));
                        if (comp == 0
                            || !memory::isReadable(reinterpret_cast<const void*>(comp), 0x30)) {
                            continue;
                        }
                        std::string cid;
                        if (!readStdString(reinterpret_cast<const char*>(comp) + 0x08, cid)) {
                            continue;
                        }
                        const int row = ownKeyRowIndexFromCompId(cid.c_str());
                        if (row < 0 || g_ownKeyRows[row].module != which) {
                            continue;
                        }
                        std::memcpy(reinterpret_cast<void*>(made[0] + kept * 8), &comp,
                                    sizeof(comp));
                        ++kept;
                    }
                    const std::uintptr_t end = made[0] + kept * 8;
                    std::memcpy(static_cast<char*>(out) + 0x08, &end, sizeof(end));
                }
                if (ok) {
                    return;
                }
            }
            notice::failOnce("UiProbe.keyRowProvider",
                             std::format(L"UiProbe: the vanilla key row provider is {} for {}; the key rows of that tab "
                                         L"are not shown",
                                         g_vanillaBorrowedReady.load() ? L"failing" : L"not captured", group),
                             "Key rows are missing from the Tsukuyomi settings: the game's key row builder could not be used");
            return;
        }
    }
    if (group.size() > 4 && group.compare(0, 4, L"tk.m") == 0) {
        char idBytes[kOwnItemIdMax]{};
        size_t n = 0;
        for (; n + 1 < sizeof(idBytes) && n < group.size(); ++n) {
            idBytes[n] = static_cast<char>(group[n]);
        }
        idBytes[n] = '\0';
        const int owner = findOwnItem(idBytes);
        if (owner >= 0) {
            fillOwnGroup(out, vec, owner);
        }
        return;
    }
}

void* findRegistryComponent(const char* id)
{
    void* const registry = g_settingsRegistry.load();
    if (id == nullptr || registry == nullptr || !memory::isReadable(registry, 0x58)) {
        return nullptr;
    }
    std::uintptr_t head = 0;
    std::memcpy(&head, static_cast<const char*>(registry) + 0x50, sizeof(head));
    if (head == 0 || !memory::isReadable(reinterpret_cast<const void*>(head), 0x40)) {
        return nullptr;
    }
    std::uintptr_t node = 0;
    std::memcpy(&node, reinterpret_cast<const void*>(head), sizeof(node));
    size_t nodes = 0;
    while (node != 0 && node != head && nodes < 4096
           && memory::isReadable(reinterpret_cast<const void*>(node), 0x40)) {
        ++nodes;
        std::uintptr_t begin = 0;
        std::uintptr_t end = 0;
        std::memcpy(&begin, reinterpret_cast<const char*>(node) + 0x30, sizeof(begin));
        std::memcpy(&end, reinterpret_cast<const char*>(node) + 0x38, sizeof(end));
        for (std::uintptr_t at = begin; at + 8 <= end && at - begin < 0x8000; at += 8) {
            if (!memory::isReadable(reinterpret_cast<const void*>(at), 8)) {
                break;
            }
            std::uintptr_t comp = 0;
            std::memcpy(&comp, reinterpret_cast<const void*>(at), sizeof(comp));
            if (comp == 0 || !memory::isReadable(reinterpret_cast<const void*>(comp), kCompSize)) {
                continue;
            }
            if (readCompId(reinterpret_cast<const void*>(comp)) == id) {
                return reinterpret_cast<void*>(comp);
            }
        }
        std::memcpy(&node, reinterpret_cast<const void*>(node), sizeof(node));
    }
    return nullptr;
}

void onSettingsFindComponent(void* , void* out, const void* idView)
{
    if (g_ownCompsReady.load() && out != nullptr && memory::isWritable(out, 16)) {
        const std::string want = readStringView(idView);
        void* own = nullptr;
        if (want == kOwnGroupIdBytes) {
            own = g_ownSectionComp.load();
        } else if (useOwnKeyGroups() && ownKeyGroupIndex(want.c_str()) >= 0) {
            const int index = findOwnItem(want.c_str());
            if (index >= 0 && ensureOwnItem(static_cast<size_t>(index))) {
                own = g_ownItems[static_cast<size_t>(index)].comp;
            }
        } else if (want.size() > 3 && want.compare(0, 3, "tk.") == 0) {
            const int index = findOwnItem(want.c_str());
            if (index >= 0 && ensureOwnItem(static_cast<size_t>(index))) {
                own = g_ownItems[static_cast<size_t>(index)].comp;
            }
        }
        if (own != nullptr) {
            const auto value = reinterpret_cast<std::uintptr_t>(own);
            std::memcpy(out, &value, sizeof(value));
            *(static_cast<unsigned char*>(out) + 8) = 1;
            return;
        }
    }

    if (out != nullptr && memory::isReadable(out, 16)
        && *(static_cast<const unsigned char*>(out) + 8) == 1) {
        std::uintptr_t comp = 0;
        std::memcpy(&comp, out, sizeof(comp));
        if (comp != 0 && memory::isReadable(reinterpret_cast<const void*>(comp), kCompType + 1)) {
            const auto kind = reinterpret_cast<const unsigned char*>(comp)[kCompType];
            if (kind < 16) {
                g_donorByType[kind].store(reinterpret_cast<void*>(comp));
                if ((kind == 4 || kind == 5) && !g_donorTemplate[kind - 4].ready
                    && memory::isReadable(reinterpret_cast<const void*>(comp), kCompSize)) {
                    std::memcpy(g_donorTemplate[kind - 4].bytes, reinterpret_cast<const void*>(comp),
                                kCompSize);
                    g_donorTemplate[kind - 4].base = comp;
                    g_donorTemplate[kind - 4].ready = true;
                }
                if (g_ownItemsIncomplete.exchange(false)) {
                    requestOwnPublishAllTabs();
                }
            }
        }
    }
}

}
