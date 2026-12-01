#include <condition_variable>
#include <unordered_set>
#include "game/UiProbeInternal.h"
#include "game/OreUiScript.h"
#include "core/TextKey.h"
#include "game/ModText.h"

namespace tsukuyomi::uiprobe {

namespace {

struct PressedControlWatch {
    std::wstring suffix;
    std::atomic<std::atomic<std::uintptr_t>*> slot{nullptr};
};
PressedControlWatch g_pressedControls[4];
std::mutex g_pressedControlsLock;

}

constexpr size_t kRowEntrySize = 0x40;

constexpr size_t kMaxRowEntries = 256;

OwnKeyRow g_ownKeyRows[kMaxOwnKeyRows];

size_t g_ownKeyRowCount = 0;

std::vector<MenuItem> sortedMenuItems()
{
    std::vector<MenuItem> tree = ModuleManager::instance().buildMenuItems();
    std::sort(tree.begin(), tree.end(), [](const MenuItem& a, const MenuItem& b) {
        const std::wstring left = a.labelText();
        const std::wstring right = b.labelText();
        return std::lexicographical_compare(
            left.begin(), left.end(), right.begin(), right.end(),
            [](wchar_t x, wchar_t y) { return towlower(x) < towlower(y); });
    });
    return tree;
}

size_t ensureOwnKeyRows()
{
    if (g_ownKeyRowCount != 0) {
        return g_ownKeyRowCount;
    }
    const std::vector<MenuItem> tree = sortedMenuItems();
    for (size_t i = 0; i < tree.size() && g_ownKeyRowCount < kMaxOwnKeyRows; ++i) {
        const MenuItem& tab = tree[i];
        for (size_t c = 0; c < tab.children.size() && g_ownKeyRowCount < kMaxOwnKeyRows; ++c) {
            const MenuItem& one = tab.children[c];
            if (one.kind != MenuItemKind::Keybind || !one.setKeys || !one.getKeys) {
                continue;
            }
            OwnKeyRow& row = g_ownKeyRows[g_ownKeyRowCount];
            std::snprintf(row.id, sizeof(row.id), "key.tk.%02zu", g_ownKeyRowCount);
            copyAscii(row.label, sizeof(row.label),
                      (tab.labelText() + L" " + one.labelText()).c_str());
            copyAscii(row.moduleName, sizeof(row.moduleName), tab.labelText().c_str());
            copyAscii(row.itemName, sizeof(row.itemName), one.labelText().c_str());
            row.module = static_cast<int>(i);
            row.child = static_cast<int>(c);
            row.hidden = tab.hidden || one.hidden;
            const std::vector<int> keys = one.getKeys();
            row.keyCode = keys.empty() ? 0 : keys.front();
            row.lastSeen = row.keyCode;
            row.defaultKey = one.defaultKeys.empty() ? 0 : one.defaultKeys.front();
            ++g_ownKeyRowCount;
        }
    }
    if (g_ownKeyRowCount >= kMaxOwnKeyRows) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) {
            {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) notice::failOnce("UiProbe.OwnKeyRowsHitTheLimitLaterModules", std::format(L"UiProbe: own key rows hit the limit ({}) - later modules lose their keys",
                       kMaxOwnKeyRows), "Settings rows are incomplete: the key row limit was reached");
            }
        }
    }
    return g_ownKeyRowCount;
}

int ownKeyRowIndexFromCompId(const char* id) noexcept
{
    if (id == nullptr) {
        return -1;
    }
    const char* const at = std::strstr(id, "key.tk.");
    if (at == nullptr) {
        return -1;
    }
    const char* p = at + 7;
    if (*p < '0' || *p > '9') {
        return -1;
    }
    size_t index = 0;
    while (*p >= '0' && *p <= '9') {
        index = index * 10 + static_cast<size_t>(*p - '0');
        ++p;
    }
    if (*p != 0) {
        return -1;
    }
    return (index < g_ownKeyRowCount) ? static_cast<int>(index) : -1;
}

const char* ownKeyRowLabel(const char* key) noexcept
{
    constexpr size_t kPrefix = 7;
    if (key == nullptr || std::strncmp(key, "key.tk.", kPrefix) != 0) {
        return nullptr;
    }
    const char* p = key + kPrefix;
    if (*p < '0' || *p > '9') {
        return nullptr;
    }
    size_t index = 0;
    while (*p >= '0' && *p <= '9') {
        index = index * 10 + static_cast<size_t>(*p - '0');
        ++p;
    }
    if (index >= g_ownKeyRowCount) {
        return nullptr;
    }
    if (*p != 0 && std::strcmp(p, ".name") != 0 && std::strcmp(p, ".description") != 0) {
        return nullptr;
    }
    const OwnKeyRow& row = g_ownKeyRows[index];
    thread_local std::string shown;
    shown = modtext::textOr(textkey::join("module", {row.moduleName}), {}, row.moduleName) + " "
            + modtext::textOr(textkey::join("menu", {row.moduleName, row.itemName}), textkey::join("label", {row.itemName}), row.itemName);
    return shown.c_str();
}

constexpr size_t kMaxRowSpans = 8;

alignas(16) unsigned char g_rowEntryBuffer[kMaxRowSpans][kMaxRowEntries * kRowEntrySize];

alignas(16) unsigned char g_rowDefaultBuffer[kMaxRowSpans][kMaxRowEntries * kRowEntrySize];

struct SavedRowSpan {
    void* container = nullptr;
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    std::uintptr_t defBegin = 0;
    std::uintptr_t defEnd = 0;
    int buffer = -1;
    std::uintptr_t installed[2]{};
    std::uintptr_t installedDefaults[2]{};
    DWORD thread{};
};

SavedRowSpan g_savedRowSpans[kMaxRowSpans];

size_t g_savedRowSpanCount = 0;

void restoreKeyRowsFor(void* container);

std::mutex rowMutex;
std::atomic_bool rowsClosed{false};
std::condition_variable rowsRestored;

bool substituteKeyRows(void* container)
{
    std::lock_guard lock(rowMutex);
    if (rowsClosed) return false;
    if (container == nullptr || !memory::isReadable(container, 0x50)) {
        return false;
    }
    for (size_t i = 0; i < g_savedRowSpanCount; ++i) {
        if (g_savedRowSpans[i].container == container) {
            restoreKeyRowsFor(container);
            break;
        }
    }
    if (g_savedRowSpanCount >= kMaxRowSpans) {
        notice::failOnce("UiProbe.keyRowCapacity", L"UiProbe: all key row buffers are in use", "The key rows could not be extended");
        return false;
    }
    auto* const base = reinterpret_cast<char*>(container);
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    std::uintptr_t alias = 0;
    std::memcpy(&begin, base + 0x08, sizeof(begin));
    std::memcpy(&end, base + 0x10, sizeof(end));
    std::memcpy(&alias, base + 0x48, sizeof(alias));

    if (alias != reinterpret_cast<std::uintptr_t>(base) + 0x08) {
        return false;
    }
    if (begin == 0 || end <= begin || (end - begin) % kRowEntrySize != 0) {
        return false;
    }
    const auto count = static_cast<size_t>((end - begin) / kRowEntrySize);
    if (count == 0 || count + 1 > kMaxRowEntries) {
        return false;
    }
    if (!memory::isReadable(reinterpret_cast<const void*>(begin), count * kRowEntrySize)
        || !memory::isWritable(base + 0x08, 0x10)) {
        return false;
    }
    std::string first;
    if (!readStdString(reinterpret_cast<const char*>(begin), first)
        || first.rfind("key.", 0) != 0) {
        return false;
    }

    const size_t extras = ensureOwnKeyRows();
    size_t picked[kMaxOwnKeyRows]{};
    size_t pickCount = 0;
    for (size_t r = 0; r < extras && pickCount < kMaxOwnKeyRows; ++r) {
        if (g_ownKeyRows[r].hidden) {
            continue;
        }
        picked[pickCount++] = r;
    }
    const size_t keep = count;
    if (pickCount == 0 || keep + pickCount > kMaxRowEntries) {
        if (pickCount != 0) {
            static std::atomic<bool> told{false};
            if (!told.exchange(true)) {
                {
                    static std::atomic_bool nbTold{false};
                    if (!nbTold.exchange(true)) notice::failOnce("UiProbe.VanillaOwnKeyRowsExceedTheLimitNo", std::format(L"UiProbe: {} vanilla + {} own key rows exceed the limit ({}) - no own "
                           L"key rows are shown", keep, pickCount, kMaxRowEntries), "Settings rows are incomplete: too many key rows, Tsukuyomi key rows are not shown");
                }
            }
        }
        return false;
    }
    int usedBuffers[kMaxRowSpans]{};
    for (size_t i = 0; i < g_savedRowSpanCount; ++i) {
        usedBuffers[i] = g_savedRowSpans[i].buffer;
    }
    const int bufferIndex = keyrowbuffers::pickFree(usedBuffers, g_savedRowSpanCount, kMaxRowSpans);
    if (bufferIndex < 0) {
        return false;
    }
    unsigned char* const buffer = g_rowEntryBuffer[bufferIndex];
    std::memcpy(buffer, reinterpret_cast<const void*>(begin), keep * kRowEntrySize);
    for (size_t k = 0; k < pickCount; ++k) {
        const size_t r = picked[k];
        unsigned char* const extra = buffer + (keep + k) * kRowEntrySize;
        std::memset(extra, 0, kRowEntrySize);
        const size_t idLength = std::strlen(g_ownKeyRows[r].id);
        std::memcpy(extra, g_ownKeyRows[r].id, idLength);
        std::uintptr_t value = idLength;
        std::memcpy(extra + kStringSize, &value, sizeof(value));
        value = kSsoCapacity;
        std::memcpy(extra + kStringCapacity, &value, sizeof(value));
        const auto keysBegin = reinterpret_cast<std::uintptr_t>(&g_ownKeyRows[r].keyCode);
        const std::uintptr_t keysEnd = keysBegin + sizeof(int);
        std::memcpy(extra + 0x20, &keysBegin, sizeof(keysBegin));
        std::memcpy(extra + 0x28, &keysEnd, sizeof(keysEnd));
        std::memcpy(extra + 0x30, &keysEnd, sizeof(keysEnd));
        value = 1;
        std::memcpy(extra + 0x38, &value, sizeof(value));
    }

    const auto newBegin = reinterpret_cast<std::uintptr_t>(buffer);
    const std::uintptr_t newEnd = newBegin + (keep + pickCount) * kRowEntrySize;

    std::uintptr_t defBegin = 0;
    std::uintptr_t defEnd = 0;
    bool defDone = false;
    std::uintptr_t installedDefEnd = 0;
    if (memory::isReadable(base + 0x20, 0x10) && memory::isWritable(base + 0x20, 0x10)) {
        std::memcpy(&defBegin, base + 0x20, sizeof(defBegin));
        std::memcpy(&defEnd, base + 0x28, sizeof(defEnd));
        const size_t defCount =
            (defEnd > defBegin) ? static_cast<size_t>(defEnd - defBegin) / kRowEntrySize : 0;
        if (defCount > 0 && defCount + pickCount <= kMaxRowEntries
            && memory::isReadable(reinterpret_cast<const void*>(defBegin),
                                  defCount * kRowEntrySize)) {
            unsigned char* const defBuf = g_rowDefaultBuffer[bufferIndex];
            std::memcpy(defBuf, reinterpret_cast<const void*>(defBegin),
                        defCount * kRowEntrySize);
            for (size_t k = 0; k < pickCount; ++k) {
                const size_t r = picked[k];
                unsigned char* const extra = defBuf + (defCount + k) * kRowEntrySize;
                std::memset(extra, 0, kRowEntrySize);
                const size_t idLength = std::strlen(g_ownKeyRows[r].id);
                std::memcpy(extra, g_ownKeyRows[r].id, idLength);
                std::uintptr_t value = idLength;
                std::memcpy(extra + kStringSize, &value, sizeof(value));
                value = kSsoCapacity;
                std::memcpy(extra + kStringCapacity, &value, sizeof(value));
                const auto keysBegin =
                    reinterpret_cast<std::uintptr_t>(&g_ownKeyRows[r].defaultKey);
                const std::uintptr_t keysEnd = keysBegin + sizeof(int);
                std::memcpy(extra + 0x20, &keysBegin, sizeof(keysBegin));
                std::memcpy(extra + 0x28, &keysEnd, sizeof(keysEnd));
                std::memcpy(extra + 0x30, &keysEnd, sizeof(keysEnd));
                value = 1;
                std::memcpy(extra + 0x38, &value, sizeof(value));
            }
            const auto newDefBegin = reinterpret_cast<std::uintptr_t>(defBuf);
            const std::uintptr_t newDefEnd =
                newDefBegin + (defCount + pickCount) * kRowEntrySize;
            std::memcpy(base + 0x20, &newDefBegin, sizeof(newDefBegin));
            std::memcpy(base + 0x28, &newDefEnd, sizeof(newDefEnd));
            installedDefEnd = newDefEnd;
            defDone = true;
        }
    }

    std::memcpy(base + 0x08, &newBegin, sizeof(newBegin));
    std::memcpy(base + 0x10, &newEnd, sizeof(newEnd));
    g_savedRowSpans[g_savedRowSpanCount] =
        SavedRowSpan{container, begin, end, defDone ? defBegin : 0, defDone ? defEnd : 0, bufferIndex,
                     {newBegin, newEnd}, {reinterpret_cast<std::uintptr_t>(g_rowDefaultBuffer[bufferIndex]), installedDefEnd}, GetCurrentThreadId()};
    ++g_savedRowSpanCount;

    return true;
}

void pumpControlsKeybind()
{
    if (g_ownKeyRowCount == 0) {
        return;
    }
    std::vector<MenuItem> tree;
    for (size_t r = 0; r < g_ownKeyRowCount; ++r) {
        OwnKeyRow& row = g_ownKeyRows[r];
        const int current = row.keyCode;
        if (current == row.lastSeen) {
            continue;
        }
        row.lastSeen = current;
        if (tree.empty()) {
            tree = sortedMenuItems();
        }
        if (row.module < 0 || static_cast<size_t>(row.module) >= tree.size()) {
            continue;
        }
        const MenuItem& tab = tree[static_cast<size_t>(row.module)];
        if (row.child < 0 || static_cast<size_t>(row.child) >= tab.children.size()) {
            continue;
        }
        const MenuItem& child = tab.children[static_cast<size_t>(row.child)];
        if (child.kind != MenuItemKind::Keybind || !child.setKeys) {
            continue;
        }
        if (current > 0) {
            child.setKeys({current});
        } else {
            child.setKeys({});
        }
        markSettingsDirty();
    }
}

void syncOwnKeyRows()
{
    if (g_ownKeyRowCount == 0) return;
    const auto tree = sortedMenuItems();
    for (size_t r = 0; r < g_ownKeyRowCount; ++r) {
        OwnKeyRow& row = g_ownKeyRows[r];
        if (row.module < 0 || static_cast<size_t>(row.module) >= tree.size()) continue;
        const auto& tab = tree[static_cast<size_t>(row.module)];
        if (row.child < 0 || static_cast<size_t>(row.child) >= tab.children.size()) continue;
        const auto& child = tab.children[static_cast<size_t>(row.child)];
        if (child.kind != MenuItemKind::Keybind || !child.getKeys) continue;
        const auto keys = child.getKeys();
        row.keyCode = keys.empty() ? 0 : keys.front();
        row.lastSeen = row.keyCode;
    }
}

void restoreKeyRowsFor(void* container)
{
    for (size_t i = 0; i < g_savedRowSpanCount; ++i) {
        SavedRowSpan& span = g_savedRowSpans[i];
        if (span.container != container) {
            continue;
        }
        auto* const base = reinterpret_cast<char*>(span.container);
        if (memory::isWritable(base + 0x08, 0x10) && std::memcmp(base + 0x08, span.installed, 0x10) == 0) {
            std::memcpy(base + 0x08, &span.begin, sizeof(span.begin));
            std::memcpy(base + 0x10, &span.end, sizeof(span.end));
        }
        if (span.defBegin != 0 && memory::isWritable(base + 0x20, 0x10) && std::memcmp(base + 0x20, span.installedDefaults, 0x10) == 0) {
            std::memcpy(base + 0x20, &span.defBegin, sizeof(span.defBegin));
            std::memcpy(base + 0x28, &span.defEnd, sizeof(span.defEnd));
        }
        for (size_t k = i + 1; k < g_savedRowSpanCount; ++k) {
            g_savedRowSpans[k - 1] = g_savedRowSpans[k];
        }
        --g_savedRowSpanCount;
        g_savedRowSpans[g_savedRowSpanCount] = SavedRowSpan{};
        return;
    }
}

void restoreRowsOnOwnerThread()
{
    if (!rowsClosed.load(std::memory_order_acquire)) return;
    const auto thread = GetCurrentThreadId();
    std::lock_guard lock(rowMutex);
    for (size_t i = g_savedRowSpanCount; i > 0; --i) {
        const auto& span = g_savedRowSpans[i - 1];
        if (span.thread == thread) restoreKeyRowsFor(span.container);
    }
    if (!g_savedRowSpanCount) rowsRestored.notify_all();
}

void restoreKeyRows()
{
    std::unique_lock lock(rowMutex);
    rowsClosed = true;
    if (!rowsRestored.wait_for(lock, std::chrono::seconds(1), [] { return g_savedRowSpanCount == 0; })) {
        lock.unlock();
        notice::failOnce("UiProbe.keyRowsUnload", L"UiProbe: waiting for the settings thread", "Unload is waiting for settings rows to be restored");
        lock.lock();
        rowsRestored.wait(lock, [] { return g_savedRowSpanCount == 0; });
    }
}

constexpr char kOwnSettingsNameText[] = "Tsukuyomi";

bool overrideTranslation(const void* key, void* out) noexcept
{
    if (key == nullptr || out == nullptr) {
        return false;
    }
    char buf[80]{};
    if (!copyStdStringFast(key, buf, sizeof(buf))) {
        return false;
    }
    flushOwnPublishes();
    pumpControlsKeybind();
    const char* text = nullptr;
    std::string hudHint;
    if (const int tabRow = pageTabRowFromKey(buf); tabRow >= 0) {
        text = pageTabLabel(static_cast<std::size_t>(tabRow));
    } else if (const int leftRow = pageLeftRowFromKey(buf); leftRow >= 0) {
        text = pageLeftLabel(static_cast<size_t>(leftRow));
    } else if (std::strcmp(buf, "tk.hudEditor.hint") == 0) {
        hudHint = modtext::text("tsukuyomi.hud.hudEditor.hint", "Drag the highlighted parts to move them. Esc to finish.");
        text = hudHint.c_str();
    } else if (std::strcmp(buf, kOwnSettingsNameKey) == 0) {
        text = kOwnSettingsNameText;
    } else if (const char* const own = ownSettingsText(buf); own != nullptr) {
        text = own;
    } else if (const char* const rowLabel = ownKeyRowLabel(buf); rowLabel != nullptr) {
        text = rowLabel;
    } else {
        if (buf[0] == 't' && buf[1] == 'k' && buf[2] == '.') {
            static std::atomic<int> missed{0};
            if (missed.fetch_add(1) < 30) {
                log().warn(L"UiProbe: could not answer for key \"{}\"",
                           std::wstring(buf, buf + std::strlen(buf)));
            }
        }
        return false;
    }
    const size_t len = std::strlen(text);

    auto* const head = static_cast<char*>(out);
    if (!memory::isWritable(head, 0x20)) {
        return false;
    }
    std::uintptr_t room = 0;
    std::memcpy(&room, head + kStringCapacity, sizeof(room));
    if (room > 0x400) {
        return false;
    }
    char* dest = head;
    if (room < len) {
        void* const buf = hooks::callGameAllocate(len + 1);
        if (buf == nullptr) {
            return false;
        }
        if (room > kSsoCapacity) {
            void* old = nullptr;
            std::memcpy(&old, head, sizeof(old));
            if (!old || !memory::isReadable(old, room + 1) || !hooks::callGameFree(old)) {
                hooks::callGameFree(buf);
                return false;
            }
        }
        dest = static_cast<char*>(buf);
        const auto ptr = reinterpret_cast<std::uintptr_t>(buf);
        std::memcpy(head, &ptr, sizeof(ptr));
        const std::uintptr_t newRoom = len;
        std::memcpy(head + kStringCapacity, &newRoom, sizeof(newRoom));
    } else if (room > kSsoCapacity) {
        std::memcpy(&dest, head, sizeof(dest));
        if (dest == nullptr || !memory::isWritable(dest, len + 1)) {
            return false;
        }
    }
    std::memcpy(dest, text, len + 1);
    const std::uintptr_t size = len;
    std::memcpy(head + kStringSize, &size, sizeof(size));

    return true;
}

bool copyStdStringFast(const void* at, char* out, size_t cap) noexcept
{
    __try {
        const auto* p = static_cast<const char*>(at);
        const size_t size = *reinterpret_cast<const size_t*>(p + 0x10);
        const size_t capacity = *reinterpret_cast<const size_t*>(p + 0x18);
        if (size == 0 || size > 250 || capacity < size) {
            return false;
        }
        const char* body = (capacity <= 15) ? p : *reinterpret_cast<const char* const*>(p);
        if (body == nullptr) {
            return false;
        }
        const size_t n = (size < cap - 1) ? size : cap - 1;
        for (size_t i = 0; i < n; ++i) {
            out[i] = body[i];
        }
        out[n] = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

constexpr unsigned kMouseEventType = 0xb447f8e7u;

constexpr unsigned kKeyEventType = 0xf9fbc001u;

void watchPressedControl(const wchar_t* suffix, std::atomic<std::uintptr_t>* slot)
{
    if (suffix == nullptr || *suffix == 0 || slot == nullptr) {
        return;
    }
    const std::lock_guard<std::mutex> lock(g_pressedControlsLock);
    for (auto& watch : g_pressedControls) {
        if (watch.slot.load(std::memory_order_acquire) == slot) {
            return;
        }
        if (watch.slot.load(std::memory_order_acquire) == nullptr) {
            watch.suffix = suffix;
            watch.slot.store(slot, std::memory_order_release);
            return;
        }
    }
}

bool controlNameEndsWith(std::uintptr_t control, const wchar_t* suffix)
{
    return control != 0 && suffix != nullptr
           && readString(reinterpret_cast<const char*>(control) + kControlName).ends_with(suffix);
}

void onUiEvent(void*, const void* event)
{
    unsigned char head[0x40];
    if (!memory::copyGuarded(event, head, sizeof(head))) {
        return;
    }

    unsigned kind = 0;
    std::memcpy(&kind, head, sizeof(kind));
    if (kind == 1) {
        unsigned char act = 0;
        std::memcpy(&act, head + 0x10, sizeof(act));
        if (act != 2) {
            return;
        }
        float x = 0.0f;
        float y = 0.0f;
        std::memcpy(&x, head + 0x20, sizeof(x));
        std::memcpy(&y, head + 0x24, sizeof(y));

        std::uintptr_t p38 = 0;
        std::memcpy(&p38, head + 0x38, sizeof(p38));

        unsigned evType = 0;
        std::memcpy(&evType, head + 0x0C, sizeof(evType));
        if (evType != kMouseEventType) {
            if (evType == kKeyEventType) {
                noteScreenClosed();
            }
            return;
        }

        const std::wstring hitName =
            (p38 != 0) ? readString(reinterpret_cast<const char*>(p38) + kControlName) : std::wstring();
        for (const auto& watch : g_pressedControls) {
            if (auto* slot = watch.slot.load(std::memory_order_acquire); slot != nullptr && hitName.ends_with(watch.suffix)) {
                slot->store(p38, std::memory_order_release);
            }
        }

        constexpr unsigned long long kSameClickMs = 120;
        static std::atomic<unsigned long long> g_lastPressAt{0};
        static std::atomic<int> g_lastPressKey{-1};
        const unsigned long long now = GetTickCount64();
        const int posKey = static_cast<int>(y * 4.0f) * 4096 + static_cast<int>(x * 4.0f);
        const bool duplicate =
            (now - g_lastPressAt.load() < kSameClickMs) && (g_lastPressKey.load() == posKey);
        g_lastPressAt.store(now);
        g_lastPressKey.store(posKey);
        const bool isPageRow = (hitName.find(L"tk_pg") != std::wstring::npos)
                               || (hitName.find(L"tk_pt") != std::wstring::npos);
        if (duplicate && !isPageRow) {
            return;
        }

        const size_t tabAt = hitName.rfind(L"tk_pt");
        if (tabAt != std::wstring::npos && tabAt + 5 < hitName.size()
            && hitName[tabAt + 5] >= L'0' && hitName[tabAt + 5] <= L'9') {
            int tab = 0;
            for (size_t d = tabAt + 5;
                 d < hitName.size() && hitName[d] >= L'0' && hitName[d] <= L'9'; ++d) {
                tab = tab * 10 + (hitName[d] - L'0');
            }
            if (static_cast<size_t>(tab) < kMaxLeftRows) {
                const bool inside = controlHitBy(p38, x, y);
                notePageHit(inside, duplicate);
                if (!inside) return;
                static unsigned long long lastTabAt[kMaxLeftRows]{};
                if (now - lastTabAt[tab] < 300) {
                    return;
                }
                lastTabAt[tab] = now;
                g_ptPressed.store(tab);
            }
            return;
        }

        const size_t at = hitName.rfind(L"tk_pg");
        if (at != std::wstring::npos && at + 5 < hitName.size() && hitName[at + 5] >= L'0'
            && hitName[at + 5] <= L'9') {
            int row = 0;
            for (size_t d = at + 5;
                 d < hitName.size() && hitName[d] >= L'0' && hitName[d] <= L'9'; ++d) {
                row = row * 10 + (hitName[d] - L'0');
                if (row >= static_cast<int>(kMaxPageRows)) {
                    break;
                }
            }
            if (static_cast<size_t>(row) >= kMaxPageRows) {
                return;
            }
            const bool inside = controlHitBy(p38, x, y);
            notePageHit(inside, duplicate);
            g_pgCtl[row].store(p38);
            const bool isEditRow = g_pgIsEdit[row];
            if (!isEditRow && inside) {
                static unsigned long long lastAt[kMaxPageRows]{};
                if (now - lastAt[row] < 300) {
                    return;
                }
                lastAt[row] = now;
                g_pgPressed.store(row);
            }
            return;
        }
    }
}

constexpr std::ptrdiff_t kSubCallback = 0x50;

std::atomic<bool> g_inPublish{false};

void publishOwnComponent(const unsigned char* comp)
{
    if (comp == nullptr || !memory::isReadable(comp, kCompSize)) {
        return;
    }
    const auto head = reinterpret_cast<std::uintptr_t>(comp) + kCompPubList;
    std::uintptr_t node = 0;
    std::memcpy(&node, comp + kCompPubList, sizeof(node));

    std::vector<std::uintptr_t> subs;
    std::unordered_set<std::uintptr_t> seen;
    while (node != 0 && node != head && seen.insert(node).second) {
        if (!memory::isReadable(reinterpret_cast<const void*>(node), 0x20)) {
            break;
        }
        std::uintptr_t sub = 0;
        std::memcpy(&sub, reinterpret_cast<const char*>(node) + 0x18, sizeof(sub));
        subs.push_back(sub);
        std::memcpy(&node, reinterpret_cast<const void*>(node), sizeof(node));
    }

    const bool wasPublishing = g_inPublish.exchange(true);
    for (const auto sub : subs) {
        if (sub == 0 || !memory::isReadable(reinterpret_cast<const void*>(sub), 0x90)) {
            continue;
        }
        const auto callable = sub + static_cast<std::uintptr_t>(kSubCallback);
        std::uintptr_t vtable = 0;
        std::memcpy(&vtable, reinterpret_cast<const void*>(callable), sizeof(vtable));
        if (vtable == 0 || !memory::isReadable(reinterpret_cast<const void*>(vtable), 8 * 3)) {
            continue;
        }
        std::uintptr_t doCall = 0;
        std::memcpy(&doCall, reinterpret_cast<const char*>(vtable) + 0x10, sizeof(doCall));
        if (doCall == 0) {
            continue;
        }
        using DoCall = void(__fastcall*)(void*);
        reinterpret_cast<DoCall>(doCall)(reinterpret_cast<void*>(callable));
    }
    g_inPublish.store(wasPublishing);
}

std::atomic<unsigned long long> g_publishMask[kPublishWords]{};

std::atomic<bool> g_guiScalePublish{false};

std::atomic<const unsigned char*> g_guiScaleComponents[2]{};

std::atomic<int> g_guiScaleSliders[2]{-1, -1};

std::atomic<void*> g_guiScaleInserted[2]{};

bool anyPublishPending()
{
    if (g_guiScalePublish.load(std::memory_order_relaxed)) return true;
    for (size_t w = 0; w < kPublishWords; ++w) {
        if (g_publishMask[w].load(std::memory_order_relaxed) != 0) {
            return true;
        }
    }
    return false;
}

std::atomic<bool> g_publishing{false};

void requestOwnPublish(int index)
{
    if (index >= 0 && static_cast<size_t>(index) < kMaxOwnItems) {
        g_publishMask[static_cast<size_t>(index) / 64].fetch_or(
            1ull << (static_cast<size_t>(index) % 64));
    }
}

void requestOwnPublishWithTab(int index)
{
    requestOwnPublish(index);
    requestOwnPublish(ownTabOf(index));
    requestOwnPublishSiblings(index);
}

std::atomic<unsigned long> g_gameThreadId{0};

void markGameThread()
{
    g_gameThreadId.store(GetCurrentThreadId(), std::memory_order_relaxed);
}

void flushOwnPublishes()
{
    if (!anyPublishPending()) {
        return;
    }
    bool expected = false;
    if (!g_publishing.compare_exchange_strong(expected, true)) {
        return;
    }
    for (size_t w = 0; w < kPublishWords; ++w) {
        unsigned long long mask = g_publishMask[w].exchange(0);
        while (mask != 0) {
            unsigned long bit = 0;
            _BitScanForward64(&bit, mask);
            mask &= mask - 1;
            publishOwnComponent(ownItemComponent(static_cast<int>(w * 64 + bit)));
        }
    }
    flushGuiScalePublishes();
    g_publishing.store(false);
}

using PeekMessageFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);

PeekMessageFn g_peekMessageW = nullptr;

BOOL WINAPI detourPeekMessageW(LPMSG msg, HWND hwnd, UINT filterMin, UINT filterMax, UINT remove)
{
    const BOOL result = g_peekMessageW(msg, hwnd, filterMin, filterMax, remove);
    restoreRowsOnOwnerThread();
    if (!anyPublishPending()) {
        return result;
    }
    const unsigned long here = GetCurrentThreadId();
    const unsigned long want = g_gameThreadId.load(std::memory_order_relaxed);
    if (here == want) {
        flushOwnPublishes();
    }
    return result;
}

constexpr size_t kResolveMarks = 24;

std::atomic<std::uint64_t> g_resolveMarks[kResolveMarks]{};

std::atomic<size_t> g_resolveMarkAt{0};

constexpr std::uint64_t kResolveTickMask = (1ULL << 48) - 1;

void markItemResolved(int item)
{
    const size_t at = g_resolveMarkAt.fetch_add(1) % kResolveMarks;
    const std::uint64_t packed = (static_cast<std::uint64_t>(static_cast<std::uint16_t>(item + 1)) << 48)
                                 | (GetTickCount64() & kResolveTickMask);
    g_resolveMarks[at].store(packed, std::memory_order_release);
}

std::atomic<int> g_maybePressed{-1};

std::atomic<unsigned long long> g_maybePressedAt{0};
std::atomic<std::uint64_t> g_maybePressedFrame{0};

int indexOfActionCallable(const void* callable)
{
    if (callable == nullptr) {
        return -1;
    }
    const size_t count = g_ownItemCount.load();
    for (size_t i = 0; i < count && i < kMaxOwnItems; ++i) {
        if (g_ownItems[i].comp == nullptr) {
            continue;
        }
        if (static_cast<const char*>(g_ownItems[i].comp) + kCompActionFn == callable) {
            return static_cast<int>(i);
        }
    }
    for (const auto& one : g_actionCopies) {
        if (one.callable == callable) {
            return one.index;
        }
    }
    return -1;
}

void ownItemActivated(const void* callable)
{
    if (g_inPublish.load()) {
        return;
    }
    const int index = indexOfActionCallable(callable);
    if (index < 0) {
        static std::atomic<int> said{0};
        if (said.fetch_add(1) < 6) {
            log().warn(L"UiProbe: could not tell what was pressed ({:#x})",
                       reinterpret_cast<std::uintptr_t>(callable));
        }
        return;
    }
    g_maybePressedFrame.store(GameData::instance().now().frame);
    g_maybePressedAt.store(GetTickCount64());
    g_maybePressed.store(index);
}

std::atomic<bool> g_settingsDirty{false};

void resolveMaybePressed()
{
    const int index = g_maybePressed.load();
    if (index < 0) {
        return;
    }
    constexpr unsigned long long kDecideAfterMs = 60;
    constexpr unsigned long long kAroundMs = 200;
    const unsigned long long at = g_maybePressedAt.load();
    if (!uiPassedFrom(at, g_maybePressedFrame.load(), kDecideAfterMs)) {
        return;
    }
    if (g_maybePressed.exchange(-1) != index) {
        return;
    }
    int others = 0;
    for (const auto& slot : g_resolveMarks) {
        const std::uint64_t packed = slot.load(std::memory_order_acquire);
        const unsigned long long markTick = packed & kResolveTickMask;
        const int markItem = static_cast<int>(packed >> 48) - 1;
        if (markTick == 0 || markItem == index) {
            continue;
        }
        const unsigned long long diff = (markTick > at) ? (markTick - at) : (at - markTick);
        if (diff <= kAroundMs) {
            ++others;
        }
    }
    if (others > 0) {
        return;
    }
    g_ownCaptureRequest.store(index);
}

void pumpSettingsKeybind()
{
    static int capturing = -1;
    static bool waitingRelease = false;
    static gamebuttonlogic::CaptureKeys capturedKeys;
    resolveMaybePressed();
    const int requested = g_ownCaptureRequest.exchange(-1);
    if (requested >= 0) {
        MenuItem* const source = ownMenuItem(requested);
        const char* const pressedId =
            (requested >= 0 && static_cast<size_t>(requested) < kMaxOwnItems)
                ? g_ownItems[static_cast<size_t>(requested)].id
                : "";
        const size_t pressedLen = std::strlen(pressedId);
        const bool isResetButton =
            (pressedLen > 6 && std::strcmp(pressedId + pressedLen - 6, ".reset") == 0);
        if (isResetButton && source != nullptr && source->setKeys) {
            source->setKeys(source->defaultKeys);
            g_settingsDirty.store(true);
            requestOwnPublishWithTab(requested);
        } else if (source != nullptr && source->opensPage) {
            g_ownPageOpenRequestAt.stamp();
        } else if (source != nullptr && source->kind == MenuItemKind::Cycle) {
            if (source->activate) {
                source->activate();
            }
        } else if (source != nullptr && source->kind == MenuItemKind::Action) {
            if (source->isAvailable() && source->activate) {
                source->activate();
                g_settingsDirty.store(true);
                requestOwnPublishWithTab(requested);
            }
        } else {
            capturing = requested;
            waitingRelease = true;
            capturedKeys.reset();
            oreuiscript::setKeyCapture(true);
            static std::atomic<int> saidWait{0};
            if (saidWait.fetch_add(1) < 8) log().info(L"UiProbe: waiting for a key for settings item {}", requested);
            g_captureItem.store(requested);
            requestOwnPublish(ownCaptureStateOf(requested));
        }
    }
    if (capturing < 0) {
        return;
    }
    std::vector<int> pressed;
    for (int vk = 0x08; vk <= 0xDF; ++vk) {
        if (vk >= 0x15 && vk <= 0x1A) {
            continue;
        }
        if (oreuiscript::keyCaptureDown(vk)) {
            pressed.push_back(keys::normalize(vk));
        }
    }
    if (waitingRelease) {
        if (pressed.empty()) {
            waitingRelease = false;
        }
        return;
    }
    if (std::find(pressed.begin(), pressed.end(), VK_ESCAPE) != pressed.end()) {
        requestOwnPublish(ownCaptureStateOf(capturing));
        capturing = -1;
        capturedKeys.reset();
        oreuiscript::setKeyCapture(false);
        g_captureItem.store(-1);
        return;
    }
    std::vector<int> captured;
    if (!capturedKeys.update(pressed, captured)) return;
    const int target = capturing;
    capturing = -1;
    oreuiscript::setKeyCapture(false);
    g_captureItem.store(-1);
    static std::atomic<int> saidGot{0};
    if (saidGot.fetch_add(1) < 8) log().info(L"UiProbe: settings item {} got the key {}", target, keys::comboName(captured));
    requestOwnPublish(ownCaptureStateOf(target));
    MenuItem* const source = ownMenuItem(target);
    if (source == nullptr || !source->setKeys) {
        return;
    }
    source->setKeys(captured);
    g_settingsDirty.store(true);
    requestOwnPublishWithTab(target);
}

void pumpSettingsNumber()
{
    for (int index = 0; index < static_cast<int>(g_ownItemCount.load()); ++index) {
        auto& request = g_ownNumberRequest[index];
        auto packed = request.load();
        if (!packed) continue;
        const auto bits = static_cast<std::uint32_t>(packed);
        float value = 0.0f;
        std::memcpy(&value, &bits, sizeof(value));
        MenuItem* const source = ownMenuItem(index);
        if (source == nullptr || !source->setNumber) {
            request.compare_exchange_strong(packed, 0);
            continue;
        }
        source->setNumber(value);
        g_settingsDirty.store(true);
        request.compare_exchange_strong(packed, 0);
        requestOwnPublishWithTab(index);
    }
}

void pumpSettingsChoice()
{
    for (int index = 0; index < static_cast<int>(g_ownItemCount.load()); ++index) {
        auto& request = g_ownChoiceRequest[index];
        auto packed = request.load();
        if (!packed) continue;
        MenuItem* const source = ownMenuItem(index);
        if (source == nullptr || !source->setChoice) {
            request.compare_exchange_strong(packed, 0);
            continue;
        }
        const int at = static_cast<int>(static_cast<std::uint32_t>(packed));
        if (at < 0 || static_cast<size_t>(at) >= source->choices.size()) {
            request.compare_exchange_strong(packed, 0);
            continue;
        }
        source->setChoice(at);
        g_settingsDirty.store(true);
        request.compare_exchange_strong(packed, 0);
        requestOwnPublishWithTab(index);
    }
}

void pumpSettingsText()
{
    const int committed = g_ownTextCommit.exchange(-1);
    int index = -1;
    char text[kOwnTextMax]{};
    {
        const std::lock_guard<std::mutex> lock(g_ownTextValueMutex);
        index = g_ownTextRequest.exchange(-1);
        if (index >= 0) {
            std::snprintf(text, sizeof(text), "%s", g_ownTextValue);
        }
    }
    if (index >= 0) {
        MenuItem* const source = ownMenuItem(index);
        if (source != nullptr && source->setText && !source->textOnCommit) {
            source->setText(toUtf16(text));
            g_settingsDirty.store(true);
        }
    }
    if (const int settling = g_textSettle.index.load(); settling >= 0) {
        const bool readEnough = g_textSettle.read.load() && g_textSettle.readAt.passed(kTextSettleGapMs);
        if (readEnough || g_textSettle.startedAt.passed(kTextSettleGiveUpMs)) {
            g_textSettle.index.store(-1);
            clearOwnPendingText(settling);
            requestOwnPublishWithTab(settling);
        }
    }
    if (committed >= 0) {
        char typed[kOwnTextMax]{};
        const bool hadTyped = ownPendingText(committed, typed, sizeof(typed));
        const bool alreadySettling = hadTyped && g_textSettle.index.load() == committed
                                     && std::strcmp(typed, g_textSettle.typed) == 0;
        MenuItem* const source = ownMenuItem(committed);
        if (hadTyped && !alreadySettling && source != nullptr && source->setText
            && source->textOnCommit) {
            source->setText(toUtf16(typed));
            g_settingsDirty.store(true);
        }
        char held[kOwnTextMax]{};
        ownItemText(committed, held, sizeof(held));
        if (alreadySettling) {
        } else if (hadTyped && std::strcmp(typed, held) != 0) {
            if (const int prev = g_textSettle.index.exchange(-1); prev >= 0 && prev != committed) {
                clearOwnPendingText(prev);
                requestOwnPublishWithTab(prev);
            }
            std::snprintf(g_textSettle.typed, sizeof(g_textSettle.typed), "%s", typed);
            g_textSettle.read.store(false);
            g_textSettle.startedAt.stamp();
            g_textSettle.index.store(committed);
        } else {
            clearOwnPendingText(committed);
        }
        requestOwnPublishWithTab(committed);
    }
}

std::atomic<void*> g_crashWatchHandle{nullptr};

struct CrashRecord {
    std::atomic_bool ready{false};
    DWORD code{}, thread{};
    std::atomic<std::uintptr_t> address{0};
    std::uintptr_t ip{}, sp{};
};
CrashRecord crashes[32];

LONG CALLBACK crashWatch(EXCEPTION_POINTERS* info)
{
    if (info == nullptr || info->ExceptionRecord == nullptr) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION
        && code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_INT_DIVIDE_BY_ZERO
        && code != 0xC0000374 ) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (code == EXCEPTION_ACCESS_VIOLATION && memory::faultsExpected()) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const auto at = reinterpret_cast<std::uintptr_t>(info->ExceptionRecord->ExceptionAddress);
    if (!at) return EXCEPTION_CONTINUE_SEARCH;
    for (auto& r : crashes) {
        std::uintptr_t empty = 0;
        if (!r.address.compare_exchange_strong(empty, at, std::memory_order_relaxed)) {
            if (empty == at) break;
            continue;
        }
        r.code = code;
        r.thread = GetCurrentThreadId();
        if (info->ContextRecord) {
            r.ip = info->ContextRecord->Rip;
            r.sp = info->ContextRecord->Rsp;
        }
        r.ready.store(true, std::memory_order_release);
        break;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

bool installPublishPump()
{
    static std::atomic<bool> watched{false};
    if (!watched.exchange(true)) {
        g_crashWatchHandle.store(AddVectoredExceptionHandler(1, &crashWatch));
    }
    HMODULE const user32 = GetModuleHandleW(L"user32.dll");
    if (user32 == nullptr) {
        log().warn(L"UiProbe: user32 is not loaded (cannot install the publish pump)");
        return false;
    }
    void* const target = reinterpret_cast<void*>(GetProcAddress(user32, "PeekMessageW"));
    if (target == nullptr) {
        log().warn(L"UiProbe: PeekMessageW not found (cannot install the publish pump)");
        return false;
    }
    return HookManager::instance().create(target, reinterpret_cast<void*>(&detourPeekMessageW),
                                          reinterpret_cast<void**>(&g_peekMessageW),
                                          L"PeekMessageW");
}

void removeCrashWatch()
{
    if (void* const handle = g_crashWatchHandle.exchange(nullptr)) {
        RemoveVectoredExceptionHandler(handle);
    }
}

bool takeSettingsDirty() { return g_settingsDirty.exchange(false); }

void requestGuiScalePublish() { g_guiScalePublish.store(true); }

void markSettingsDirty() { g_settingsDirty.store(true); }

void pumpSettingsToggle()
{
    for (auto& r : crashes) {
        if (r.ready.exchange(false, std::memory_order_acquire))
            log().warn(L"UiProbe: exception {:#x} at {:#x}, thread {}, RIP {:#x}, RSP {:#x}", r.code, r.address.load(), r.thread, r.ip, r.sp);
    }
    pumpSettingsKeybind();
    pumpSettingsNumber();
    pumpSettingsChoice();
    pumpSettingsText();
    const int index = g_ownToggleRequest.exchange(-1);
    if (index < 0) {
        return;
    }
    MenuItem* const source = ownMenuItem(index);
    if (source == nullptr || !source->isAvailable()) {
        return;
    }
    switch (source->kind) {
    case MenuItemKind::Keybind:
        g_ownCaptureRequest.store(index);
        return;
    case MenuItemKind::Cycle:
        if (source->activate) {
            source->activate();
            g_settingsDirty.store(true);
        }
        return;
    default:
        break;
    }
    if (source->activate) {
        source->activate();
        g_settingsDirty.store(true);
        clearOwnPending(index);
        requestOwnPublishWithTab(index);
    }
}

void pumpMenuSelection()
{
    {
        static const int escapeButton = GameButtons::instance().watchButton(gamebuttonlogic::button::menuCancel);
        static std::uint64_t seenEscape = 0;
        const std::uint64_t now = GameButtons::instance().buttonPressSeq(escapeButton);
        if (now != seenEscape) {
            if (!selfEscapeInFlight()) {
                cancelPageReopen();
                g_pgVerifierAwait.store(false);
                g_pgPasteAwait.store(false);
                g_selectionPageActive.store(false);
                g_pgMaterialAwait.store(false);
            }
            g_pgBag.store(nullptr);
            forgetPageEditBoxes();
        }
        seenEscape = now;
    }
    if (g_ownPageOpenRequestAt.takeFresh(1000)) {
        openOwnPage(true);
    }
    pumpPagePress();
    if (g_pgPasteAwait.load() && g_pgScreen.load()==kScreenBlueprint && !g_pgReopenAt.set() && !g_pgCloseDeadline.set()
        && GetTickCount64()-g_pgPasteUpdated>=1000
        && (g_pgPasteRevision.load()!=Schematica::instance().pasteRevision()
            || (g_pgPasteArmed.load() && !Schematica::instance().pasteArmed(Schematica::instance().selectedPlacement())))) {
        g_pgPasteUpdated=GetTickCount64(); requestPageRebuild(true);
    }
    if (g_selectionPageActive.load() && g_pgScreen.load()==kScreenSelection && !g_pgReopenAt.set() && !g_pgCloseDeadline.set()
        && GetTickCount64()-g_selectionPageTypedAt.load()>=1500
        && GetTickCount64()-g_selectionPageUpdated>=1000
        && g_selectionPageRevision!=Schematica::instance().selectionRevision()) {
        requestPageRebuild(true);
    }
    if (g_pgVerifierAwait.load() && g_pgScreen.load() == kScreenVerifier
        && !g_pgReopenAt.set() && !g_pgCloseDeadline.set()) {
        const auto report = Schematica::instance().verifierReport();
        if (report && report->complete && report->serial != g_pgVerifierSerial.load()) {
            g_pgVerifierAwait.store(false); requestPageRebuild(true);
        }
    }
    if (g_pgMaterialAwait.load() && g_pgScreen.load() == kScreenMaterials && !g_pgReopenAt.set() && !g_pgCloseDeadline.set()
        && g_pgMaterialRevision.load() != Schematica::instance().materialRevision()) {
        if (g_pgMaterialEditAt == 0 || GetTickCount64() - g_pgMaterialEditAt >= 700) {
            g_pgMaterialAwait.store(false); requestPageRebuild(true);
        }
    }
    pumpToggleState();
    pumpPageReopen();
    pumpPageEntry();
}

}
