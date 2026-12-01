#include <bit>
#include "game/ModText.h"
#include "game/UiProbeInternal.h"

namespace tsukuyomi::uiprobe {

void* g_ownBoolVtable[kBoolVtableSlots]{};

std::atomic<bool> g_ownBoolVtableReady{false};

ProviderLink g_providerLinks[kMaxOwnItems]{};

std::atomic<size_t> g_providerLinkCount{0};

int indexOfProvider(const void* self)
{
    const size_t count = g_providerLinkCount.load();
    for (size_t i = 0; i < count && i < kMaxOwnItems; ++i) {
        if (g_providerLinks[i].provider == self) {
            return g_providerLinks[i].index;
        }
    }
    return -1;
}

std::atomic<int> g_ownToggleRequest{-1};

OwnPending g_ownPending[kMaxOwnItems];

void setOwnPending(int index, float value)
{
    if (index < 0 || index >= static_cast<int>(kMaxOwnItems)) {
        return;
    }
    g_ownPending[index].value.store(value);
    g_ownPending[index].has.store(true);
}

void clearOwnPending(int index)
{
    if (index >= 0 && index < static_cast<int>(kMaxOwnItems)) {
        g_ownPending[index].has.store(false);
    }
}

bool ownPending(int index, float& out)
{
    if (index < 0 || index >= static_cast<int>(kMaxOwnItems) || !g_ownPending[index].has.load()) {
        return false;
    }
    out = g_ownPending[index].value.load();
    return true;
}

unsigned char __fastcall ownBoolGet(void* self)
{
    flushOwnPublishes();
    const int index = indexOfProvider(self);
    float pending = 0.0f;
    const bool value = ownPending(index, pending) ? (pending != 0.0f) : ownItemValue(index);
    return value ? 1u : 0u;
}

void __fastcall ownBoolSet(void* self, unsigned value)
{
    const int index = indexOfProvider(self);
    if (index < 0) {
        return;
    }
    const bool want = (value & 1u) != 0;
    if (want != ownItemValue(index)) {
        setOwnPending(index, want ? 1.0f : 0.0f);
        ownItemRequestToggle(index);
        publishOwnComponent(ownItemComponent(index));
    }
}

void* __fastcall ownProviderNoop(void*, void*, void*, void*) { return nullptr; }

int indexOfProvider(const void* self);

unsigned char __fastcall ownProviderAvailable(void* self)
{
    markGameThread();
    flushOwnPublishes();
    const int index = indexOfProvider(self);
    return ownItemAvailable(index) ? 1u : 0u;
}

int indexOfProvider(const void* self);

float __fastcall ownNumberGet(void* self)
{
    flushOwnPublishes();
    const int index = indexOfProvider(self);
    if (index >= 0 && static_cast<size_t>(index) < kMaxOwnItems) {
        const auto request = g_ownNumberRequest[index].load();
        if (request) return std::bit_cast<float>(static_cast<std::uint32_t>(request));
    }
    return ownItemNumber(index);
}

float __fastcall ownNumberMin(void* self)
{
    float min = 0.0f;
    float max = 0.0f;
    return ownItemNumberRange(indexOfProvider(self), min, max) ? min : 0.0f;
}

float __fastcall ownNumberMax(void* self)
{
    float min = 0.0f;
    float max = 0.0f;
    return ownItemNumberRange(indexOfProvider(self), min, max) ? max : 1.0f;
}

void __fastcall ownNumberSet(void* self, float value)
{
    const int index = indexOfProvider(self);
    if (index < 0) {
        return;
    }
    ownItemSetNumber(index, value);
}

constexpr size_t kOptionStride = 0xA8;

constexpr std::ptrdiff_t kOptionLabelPtr = 0x40;

constexpr size_t kMaxChoices = 16;

constexpr size_t kMaxOptionSets = 64;

struct OwnOptionSet {
    alignas(16) unsigned char elements[kMaxChoices][kOptionStride];
    std::uintptr_t labelObject[kMaxChoices];
    size_t count;
    int item;
};

OwnOptionSet g_ownOptionSets[kMaxOptionSets]{};

std::atomic<size_t> g_ownOptionSetCount{0};

alignas(16) unsigned char g_guiScaleOptions[kMaxChoices + 1][kOptionStride]{};

alignas(16) unsigned char g_guiScaleCustomElement[kOptionStride]{};

std::atomic<std::uintptr_t> g_guiScaleLabelObject{0};

struct OptionSpan {
    std::uintptr_t count;
    const void* first;
};

const OwnOptionSet* ownOptionSetFor(int index);

void* g_ownOptionLabelVtable[24]{};

std::atomic<bool> g_ownOptionLabelVtableReady{false};

const wchar_t* ownOptionLabelTextFor(const void* self)
{
    const size_t count = g_ownOptionSetCount.load();
    for (size_t i = 0; i < count && i < kMaxOptionSets; ++i) {
        const OwnOptionSet& set = g_ownOptionSets[i];
        for (size_t n = 0; n < set.count && n < kMaxChoices; ++n) {
            const bool mine = set.labelObject[n] != 0
                              && reinterpret_cast<const void*>(set.labelObject[n]) == self;
            if (!mine) {
                continue;
            }
            const MenuItem* const item = ownMenuItem(set.item);
            if (item == nullptr || n >= item->choices.size()) {
                return nullptr;
            }
            return item->choices[n].c_str();
        }
    }
    return nullptr;
}

void* __fastcall ownOptionLabelText(void* self, void* out)
{
    if (out == nullptr) {
        return out;
    }
    std::memset(out, 0, 0x20);
    const bool custom = self != nullptr && reinterpret_cast<std::uintptr_t>(self) == g_guiScaleLabelObject.load();
    const wchar_t* const wide = custom ? nullptr : ownOptionLabelTextFor(self);
    const std::string text = custom ? modtext::text("tsukuyomi.page.settings.custom", "Custom") :
                             wide != nullptr ? toUtf8(wide) : std::string{};
    writeSsoString(static_cast<char*>(out), text.c_str(), utf8PrefixSize(text, kSsoCapacity));
    return out;
}

bool prepareOwnOptionLabelVtable(const void* label)
{
    if (g_ownOptionLabelVtableReady.load()) {
        return true;
    }
    if (label == nullptr || !memory::isReadable(label, sizeof(void*))) {
        return false;
    }
    std::uintptr_t vtable = 0;
    std::memcpy(&vtable, label, sizeof(vtable));
    if (vtable == 0
        || !memory::isReadable(reinterpret_cast<const void*>(vtable), sizeof(g_ownOptionLabelVtable))) {
        return false;
    }
    std::memcpy(g_ownOptionLabelVtable, reinterpret_cast<const void*>(vtable),
                sizeof(g_ownOptionLabelVtable));
    g_ownOptionLabelVtable[2] = reinterpret_cast<void*>(&ownOptionLabelText);
    g_ownOptionLabelVtableReady.store(true);
    return true;
}

OptionSpan* __fastcall ownOptionList(void* self, OptionSpan* out)
{
    flushOwnPublishes();
    if (out == nullptr) {
        return out;
    }
    out->count = 0;
    out->first = nullptr;
    const OwnOptionSet* const set = ownOptionSetFor(indexOfProvider(self));
    if (set != nullptr) {
        out->count = set->count;
        out->first = set->elements[0];
    }
    return out;
}

int __fastcall ownOptionGet(void* self)
{
    flushOwnPublishes();
    const int index = indexOfProvider(self);
    if (index >= 0 && static_cast<size_t>(index) < kMaxOwnItems) {
        const auto request = g_ownChoiceRequest[index].load();
        if (request) return static_cast<int>(static_cast<std::uint32_t>(request));
    }
    return ownItemChoice(index);
}

void __fastcall ownOptionSet(void* self, int at)
{
    const int index = indexOfProvider(self);
    if (index < 0) {
        return;
    }
    ownItemSetChoice(index, at);
    publishOwnComponent(ownItemComponent(index));
}

void* g_ownOptionVtable[kBoolVtableSlots]{};

std::atomic<bool> g_ownOptionVtableReady{false};

bool prepareOwnOptionVtable(const void* donorProvider)
{
    if (g_ownOptionVtableReady.load()) {
        return true;
    }
    if (donorProvider == nullptr || !memory::isReadable(donorProvider, sizeof(void*))) {
        return false;
    }
    std::uintptr_t donorVtable = 0;
    std::memcpy(&donorVtable, donorProvider, sizeof(donorVtable));
    if (donorVtable == 0
        || !memory::isReadable(reinterpret_cast<const void*>(donorVtable),
                               sizeof(void*) * kBoolVtableSlots)) {
        return false;
    }
    std::memcpy(g_ownOptionVtable, reinterpret_cast<const void*>(donorVtable),
                sizeof(g_ownOptionVtable));
    g_ownOptionVtable[0] = reinterpret_cast<void*>(&ownProviderNoop);
    g_ownOptionVtable[1] = reinterpret_cast<void*>(&ownProviderNoop);
    g_ownOptionVtable[2] = reinterpret_cast<void*>(&ownProviderAvailable);
    g_ownOptionVtable[3] = reinterpret_cast<void*>(&ownOptionList);
    g_ownOptionVtable[4] = reinterpret_cast<void*>(&ownOptionGet);
    g_ownOptionVtable[5] = reinterpret_cast<void*>(&ownOptionSet);
    g_ownOptionVtableReady.store(true);
    return true;
}

void* g_ownNumberVtable[kBoolVtableSlots]{};

std::atomic<bool> g_ownNumberVtableReady{false};

bool prepareOwnNumberVtable(const void* donorProvider)
{
    if (g_ownNumberVtableReady.load()) {
        return true;
    }
    if (donorProvider == nullptr || !memory::isReadable(donorProvider, sizeof(void*))) {
        return false;
    }
    std::uintptr_t donorVtable = 0;
    std::memcpy(&donorVtable, donorProvider, sizeof(donorVtable));
    if (donorVtable == 0
        || !memory::isReadable(reinterpret_cast<const void*>(donorVtable),
                               sizeof(void*) * kBoolVtableSlots)) {
        return false;
    }
    std::memcpy(g_ownNumberVtable, reinterpret_cast<const void*>(donorVtable),
                sizeof(g_ownNumberVtable));
    g_ownNumberVtable[0] = reinterpret_cast<void*>(&ownProviderNoop);
    g_ownNumberVtable[1] = reinterpret_cast<void*>(&ownProviderNoop);
    g_ownNumberVtable[2] = reinterpret_cast<void*>(&ownProviderAvailable);
    g_ownNumberVtable[3] = reinterpret_cast<void*>(&ownNumberGet);
    g_ownNumberVtable[4] = reinterpret_cast<void*>(&ownNumberSet);
    g_ownNumberVtable[5] = reinterpret_cast<void*>(&ownNumberMin);
    g_ownNumberVtable[6] = reinterpret_cast<void*>(&ownNumberMax);
    g_ownNumberVtableReady.store(true);
    return true;
}

OwnPendingText g_ownPendingText[kMaxOwnItems]{};

std::mutex g_ownPendingTextMutex;

void setOwnPendingText(int index, const char* text, size_t length)
{
    if (index < 0 || index >= static_cast<int>(kMaxOwnItems)) {
        return;
    }
    if (length > kOwnTextMax - 1) {
        length = kOwnTextMax - 1;
    }
    const std::lock_guard<std::mutex> lock(g_ownPendingTextMutex);
    OwnPendingText& slot = g_ownPendingText[index];
    std::memcpy(slot.text, text, length);
    slot.text[length] = '\0';
    slot.has = true;
}

void clearOwnPendingText(int index)
{
    if (index < 0 || index >= static_cast<int>(kMaxOwnItems)) {
        return;
    }
    const std::lock_guard<std::mutex> lock(g_ownPendingTextMutex);
    g_ownPendingText[index].has = false;
}

bool ownPendingText(int index, char* out, size_t cap)
{
    if (index < 0 || index >= static_cast<int>(kMaxOwnItems) || out == nullptr || cap == 0) {
        return false;
    }
    const std::lock_guard<std::mutex> lock(g_ownPendingTextMutex);
    const OwnPendingText& slot = g_ownPendingText[index];
    if (!slot.has) {
        return false;
    }
    std::snprintf(out, cap, "%s", slot.text);
    return true;
}

TextSettle g_textSettle;

void* __fastcall ownTextGet(void* self, void* out)
{
    flushOwnPublishes();
    if (out == nullptr) {
        return out;
    }
    const int index = indexOfProvider(self);
    char text[kOwnTextMax]{};
    const bool pending = ownPendingText(index, text, sizeof(text));
    if (!pending) {
        ownItemText(index, text, sizeof(text));
    }
    if (pending && index >= 0 && index == g_textSettle.index.load() && !g_textSettle.read.load()) {
        g_textSettle.readAt.stamp();
        g_textSettle.read.store(true);
    }
    if (!writeOwnString(out, text, std::strlen(text))) return out;
    return out;
}

void __fastcall ownTextSet(void* self, const std::uintptr_t* view)
{
    const int index = indexOfProvider(self);
    if (index < 0 || view == nullptr
        || !memory::isReadable(view, sizeof(std::uintptr_t) * 2)) {
        return;
    }
    const auto* const chars = reinterpret_cast<const char*>(view[0]);
    size_t length = view[1];
    if (length > kOwnTextMax - 1) {
        length = kOwnTextMax - 1;
    }
    char text[kOwnTextMax]{};
    if (length > 0) {
        if (chars == nullptr || !memory::isReadable(chars, length)) {
            return;
        }
        std::memcpy(text, chars, length);
    }
    text[length] = '\0';
    setOwnPendingText(index, text, length);
    ownItemSetText(index, text, length);
}

std::atomic<int> g_ownTextCommit{-1};

void __fastcall ownTextCommit(void* self)
{
    if (const int index = indexOfProvider(self); index >= 0) {
        g_ownTextCommit.store(index);
    }
    flushOwnPublishes();
}

unsigned int __fastcall ownTextZero(void*)
{
    return 0u;
}

unsigned int __fastcall ownTextAvailable(void* self)
{
    markGameThread();
    flushOwnPublishes();
    return ownItemAvailable(indexOfProvider(self)) ? 1u : 0u;
}

void* g_ownTextVtable[kBoolVtableSlots]{};

std::atomic<bool> g_ownTextVtableReady{false};

bool prepareOwnTextVtable()
{
    if (g_ownTextVtableReady.load()) {
        return true;
    }
    std::memset(g_ownTextVtable, 0, sizeof(g_ownTextVtable));
    g_ownTextVtable[0] = reinterpret_cast<void*>(&ownProviderNoop);
    g_ownTextVtable[1] = reinterpret_cast<void*>(&ownProviderNoop);
    g_ownTextVtable[2] = reinterpret_cast<void*>(&ownTextAvailable);
    g_ownTextVtable[3] = reinterpret_cast<void*>(&ownTextGet);
    g_ownTextVtable[4] = reinterpret_cast<void*>(&ownTextSet);
    g_ownTextVtable[5] = reinterpret_cast<void*>(&ownTextCommit);
    g_ownTextVtable[6] = reinterpret_cast<void*>(&ownTextZero);
    g_ownTextVtable[7] = reinterpret_cast<void*>(&ownProviderNoop);
    g_ownTextVtable[8] = reinterpret_cast<void*>(&ownProviderNoop);
    g_ownTextVtable[9] = reinterpret_cast<void*>(&ownProviderNoop);
    g_ownTextVtableReady.store(true);
    return true;
}

std::atomic<int> g_ownCaptureRequest{-1};

ActionCopyLink g_actionCopies[kMaxActionCopies]{};

std::atomic<size_t> g_actionCopyAt{0};

void rememberActionCopy(const void* callable, int index)
{
    if (callable == nullptr || index < 0) {
        return;
    }
    for (auto& one : g_actionCopies) {
        if (one.callable == callable) {
            one.index = index;
            return;
        }
    }
    const size_t at = g_actionCopyAt.fetch_add(1) % kMaxActionCopies;
    g_actionCopies[at].callable = callable;
    g_actionCopies[at].index = index;
}

void* __fastcall ownActionCopy(void* self, void* where)
{
    if (self == nullptr || where == nullptr) {
        return nullptr;
    }
    std::memcpy(where, self, 0x40);
    const auto ptr = reinterpret_cast<std::uintptr_t>(where);
    std::memcpy(static_cast<char*>(where) + 0x38, &ptr, sizeof(ptr));
    rememberActionCopy(where, indexOfActionCallable(self));
    return where;
}

void __fastcall ownActionCall(void* self)
{
    flushOwnPublishes();
    ownItemActivated(self);
}

void __fastcall ownActionDelete(void*, unsigned) {}

void* g_ownActionVtable[6]{};

std::atomic<bool> g_ownActionVtableReady{false};

unsigned int __fastcall ownEnabledCall(void* self)
{
    if (self == nullptr) {
        return 0u;
    }
    return 1u;
}

void* g_ownEnabledVtable[6]{};

std::atomic<bool> g_ownEnabledVtableReady{false};

unsigned int __fastcall ownVisibleCall(void* self)
{
    if (self == nullptr) {
        return 0u;
    }
    const auto* const comp = static_cast<const unsigned char*>(self) - kCompVisibleFn;
    const int index = findOwnItemByComp(comp);
    const unsigned int state = (index >= 0 && ownKeyRowIsDefault(index)) ? 2u : 0u;
    return state;
}

void* g_ownVisibleVtable[6]{};

std::atomic<bool> g_ownVisibleVtableReady{false};

bool prepareOwnEnabledVtable(const void* donorCallable)
{
    if (g_ownEnabledVtableReady.load()) {
        return true;
    }
    if (donorCallable == nullptr || !memory::isReadable(donorCallable, sizeof(void*))) {
        return false;
    }
    std::uintptr_t donorVtable = 0;
    std::memcpy(&donorVtable, donorCallable, sizeof(donorVtable));
    if (donorVtable == 0
        || !memory::isReadable(reinterpret_cast<const void*>(donorVtable), sizeof(void*) * 6)) {
        return false;
    }
    void* slots[6]{};
    std::memcpy(slots, reinterpret_cast<const void*>(donorVtable), sizeof(slots));
    g_ownEnabledVtable[0] = reinterpret_cast<void*>(&ownActionCopy);
    g_ownEnabledVtable[1] = reinterpret_cast<void*>(&ownActionCopy);
    g_ownEnabledVtable[2] = reinterpret_cast<void*>(&ownEnabledCall);
    g_ownEnabledVtable[3] = slots[3];
    g_ownEnabledVtable[4] = reinterpret_cast<void*>(&ownActionDelete);
    g_ownEnabledVtable[5] = slots[5];
    g_ownEnabledVtableReady.store(true);
    return true;
}

constexpr std::size_t kKeyResetVisibleVtableDisp = 3;

bool prepareOwnVisibleVtable()
{
    if (g_ownVisibleVtableReady.load()) {
        return true;
    }
    std::uintptr_t donorVtable = 0;
    if (std::byte* const ref = Scanner::instance().address(Target::KeyResetVisibleVtableRef);
        ref != nullptr) {
        const auto candidate = reinterpret_cast<std::uintptr_t>(
            memory::ripTarget(ref, kKeyResetVisibleVtableDisp));
        if (memory::isReadable(reinterpret_cast<const void*>(candidate), sizeof(void*) * 6)) {
            donorVtable = candidate;
        }
    }
    if (donorVtable == 0
        || !memory::isReadable(reinterpret_cast<const void*>(donorVtable), sizeof(void*) * 6)) {
        notice::failOnce("UiProbe.visibleVtable", L"UiProbe: visibility vtable could not be resolved; component construction stopped", "A settings row could not be built: visibility is unavailable");
        return false;
    }
    void* slots[6]{};
    std::memcpy(slots, reinterpret_cast<const void*>(donorVtable), sizeof(slots));
    g_ownVisibleVtable[0] = reinterpret_cast<void*>(&ownActionCopy);
    g_ownVisibleVtable[1] = reinterpret_cast<void*>(&ownActionCopy);
    g_ownVisibleVtable[2] = reinterpret_cast<void*>(&ownVisibleCall);
    g_ownVisibleVtable[3] = slots[3];
    g_ownVisibleVtable[4] = reinterpret_cast<void*>(&ownActionDelete);
    g_ownVisibleVtable[5] = slots[5];
    g_ownVisibleVtableReady.store(true);
    return true;
}

bool prepareOwnActionVtable(const void* donorCallable)
{
    if (g_ownActionVtableReady.load()) {
        return true;
    }
    if (donorCallable == nullptr || !memory::isReadable(donorCallable, sizeof(void*))) {
        return false;
    }
    std::uintptr_t donorVtable = 0;
    std::memcpy(&donorVtable, donorCallable, sizeof(donorVtable));
    if (donorVtable == 0
        || !memory::isReadable(reinterpret_cast<const void*>(donorVtable), sizeof(void*) * 6)) {
        return false;
    }
    void* slots[6]{};
    std::memcpy(slots, reinterpret_cast<const void*>(donorVtable), sizeof(slots));
    g_ownActionVtable[0] = reinterpret_cast<void*>(&ownActionCopy);
    g_ownActionVtable[1] = reinterpret_cast<void*>(&ownActionCopy);
    g_ownActionVtable[2] = reinterpret_cast<void*>(&ownActionCall);
    g_ownActionVtable[3] = slots[3];
    g_ownActionVtable[4] = reinterpret_cast<void*>(&ownActionDelete);
    g_ownActionVtable[5] = slots[5];
    g_ownActionVtableReady.store(true);
    return true;
}

bool prepareOwnBoolVtable(const void* donorProvider)
{
    if (g_ownBoolVtableReady.load()) {
        return true;
    }
    if (donorProvider == nullptr || !memory::isReadable(donorProvider, sizeof(void*))) {
        return false;
    }
    std::uintptr_t donorVtable = 0;
    std::memcpy(&donorVtable, donorProvider, sizeof(donorVtable));
    if (donorVtable == 0
        || !memory::isReadable(reinterpret_cast<const void*>(donorVtable),
                               sizeof(void*) * kBoolVtableSlots)) {
        return false;
    }
    std::memcpy(g_ownBoolVtable, reinterpret_cast<const void*>(donorVtable),
                sizeof(g_ownBoolVtable));
    g_ownBoolVtable[0] = reinterpret_cast<void*>(&ownProviderNoop);
    g_ownBoolVtable[1] = reinterpret_cast<void*>(&ownProviderNoop);
    g_ownBoolVtable[2] = reinterpret_cast<void*>(&ownProviderAvailable);
    g_ownBoolVtable[3] = reinterpret_cast<void*>(&ownBoolGet);
    g_ownBoolVtable[4] = reinterpret_cast<void*>(&ownBoolSet);
    g_ownBoolVtableReady.store(true);
    return true;
}

const OwnOptionSet* ownOptionSetFor(int index)
{
    const size_t count = g_ownOptionSetCount.load();
    for (size_t i = 0; i < count && i < kMaxOptionSets; ++i) {
        if (g_ownOptionSets[i].item == index) {
            return &g_ownOptionSets[i];
        }
    }
    return nullptr;
}

using MakeOptionElementFn = void(__fastcall*)(void* out, int value, const void* twoStrings,
                                              const void* oneString, const unsigned char* flag);

void writeArgString(unsigned char* dest, const char* text)
{
    std::memset(dest, 0, 0x20);
    size_t length = std::strlen(text);
    if (length > kSsoCapacity) {
        length = kSsoCapacity;
    }
    std::memcpy(dest, text, length);
    const std::uintptr_t size = length;
    const std::uintptr_t room = kSsoCapacity;
    std::memcpy(dest + 0x10, &size, sizeof(size));
    std::memcpy(dest + 0x18, &room, sizeof(room));
}

bool buildOwnOptionSetByGame(OwnOptionSet& set, const MenuItem& item)
{
    const auto make = Scanner::instance().addressAs<MakeOptionElementFn>(
        Target::MakeOptionElement);
    if (make == nullptr) {
        return false;
    }
    for (size_t n = 0; n < set.count; ++n) {
        char text[kOwnItemTextMax]{};
        copyAscii(text, sizeof(text), item.choices[n].c_str());
        alignas(16) unsigned char two[0x40]{};
        alignas(16) unsigned char one[0x20]{};
        writeArgString(two, text);
        writeArgString(two + 0x20, text);
        writeArgString(one, text);
        const unsigned char flag = 0;
        std::memset(set.elements[n], 0, kOptionStride);
        make(set.elements[n], static_cast<int>(n), two, one, &flag);

        std::uintptr_t label = 0;
        std::memcpy(&label, set.elements[n] + kOptionLabelPtr, sizeof(label));
        set.labelObject[n] = label;
        if (label == 0 || !memory::isWritable(reinterpret_cast<void*>(label), 0x48)
            || !prepareOwnOptionLabelVtable(reinterpret_cast<const void*>(label))) {
            notice::failOnce("UiProbe.optionLabel", L"UiProbe: option label vtable replacement failed; option row omitted", "An option row was omitted: its label could not be built");
            return false;
        }
        {
            const auto own = reinterpret_cast<std::uintptr_t>(&g_ownOptionLabelVtable[0]);
            std::memcpy(reinterpret_cast<void*>(label), &own, sizeof(own));
        }
    }
    return true;
}

bool buildOwnOptionSet(int index, const MenuItem& item)
{
    if (item.choices.empty()) {
        return false;
    }
    const size_t slot = g_ownOptionSetCount.load();
    if (slot >= kMaxOptionSets) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) {
            {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) notice::failOnce("UiProbe.NotEnoughOptionContainersLimitItemAndLater", std::format(L"UiProbe: not enough option containers (limit {}) - item {} \"{}\" and later choices are not shown",
                       kMaxOptionSets, index, item.labelText()), "Settings rows are incomplete: not enough option containers");
            }
        }
        return false;
    }
    OwnOptionSet& set = g_ownOptionSets[slot];
    set.item = index;
    set.count = (std::min)(item.choices.size(), kMaxChoices);
    if (item.choices.size() > kMaxChoices) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) {
            {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) notice::failOnce("UiProbe.HasOptionsButOnlyFitRaiseKmaxchoices", std::format(L"UiProbe: \"{}\" has {} options but only {} fit (raise kMaxChoices)",
                       item.labelText(), item.choices.size(), kMaxChoices), "Settings rows are incomplete: an option has too many choices");
            }
        }
    }

    if (buildOwnOptionSetByGame(set, item)) {
        g_ownOptionSetCount.store(slot + 1);
        return true;
    }
    notice::failOnce("UiProbe.optionSet", L"UiProbe: MakeOptionElement failed; option row omitted", "An option row was omitted: the game could not build its options");
    return false;
}

bool appendCustomGuiScaleOption(std::uintptr_t& count, const void*& first)
{
    if (count == 0 || first == nullptr) return false;
    if (count > kMaxChoices) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("UiProbe.VanillaChoicesExceedTheCopyCapacity", std::format(L"CustomGuiScale: {} vanilla choices exceed the copy capacity {}", count, kMaxChoices), "Settings rows are incomplete: too many vanilla choices to copy");
        }
        return false;
    }
    if (!memory::isReadable(first, count * kOptionStride)) return false;
    if (g_guiScaleLabelObject.load() == 0) {
        const auto make = Scanner::instance().addressAs<MakeOptionElementFn>(Target::MakeOptionElement);
        if (make == nullptr) return false;
        alignas(16) unsigned char two[0x40]{};
        alignas(16) unsigned char one[0x20]{};
        writeArgString(two, "Custom");
        writeArgString(two + 0x20, "Custom");
        writeArgString(one, "Custom");
        const unsigned char flag = 0;
        std::memset(g_guiScaleCustomElement, 0, kOptionStride);
        make(g_guiScaleCustomElement, customguiscale::kCustomValue, two, one, &flag);
        std::uintptr_t label = 0;
        std::memcpy(&label, g_guiScaleCustomElement + kOptionLabelPtr, sizeof(label));
        if (label == 0 || !memory::isReadable(reinterpret_cast<const void*>(label), 0x48)
            || !prepareOwnOptionLabelVtable(reinterpret_cast<const void*>(label))) return false;
        const auto own = reinterpret_cast<std::uintptr_t>(&g_ownOptionLabelVtable[0]);
        std::memcpy(reinterpret_cast<void*>(label), &own, sizeof(own));
        g_guiScaleLabelObject.store(label);
    }
    std::memcpy(g_guiScaleOptions, first, count * kOptionStride);
    std::memcpy(g_guiScaleOptions[count], g_guiScaleCustomElement, kOptionStride);
    first = g_guiScaleOptions;
    ++count;
    return true;
}

}
