#include "modules/ForceUnicodeFont.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "game/UiDrawContext.h"
#include "hooks/Detours.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <Windows.h>
#include <intrin.h>

namespace tsukuyomi {

namespace {

constexpr std::size_t kSiteBytes = 0x120;
constexpr ULONGLONG kSyncIntervalMs = 100;

bool readSnapshotGuarded(const void* repository, int beginField, int endField, const unifont::Fields* fields,
                         unifont::Snapshot* out)
{
    __try {
        const auto* const r = static_cast<const std::byte*>(repository);
        const auto begin = *reinterpret_cast<const std::uintptr_t*>(r + beginField);
        const auto end = *reinterpret_cast<const std::uintptr_t*>(r + endField);
        if (begin == 0 || end < begin || (end - begin) % 16 != 0) return false;
        out->table = begin;
        out->count = (end - begin) / 16;
        if (out->count == 0 || out->count > 256) return false;
        out->unicodeIndex = *reinterpret_cast<const std::uint64_t*>(r + fields->unicodeFont);
        out->defaultIndex = *reinterpret_cast<const std::uint64_t*>(r + fields->defaultFont);
        out->uiIndex = *reinterpret_cast<const std::uint64_t*>(r + fields->uiFont);
        unifont::Entry* const entries[3] = {&out->unicode, &out->defaultFont, &out->uiFont};
        const std::uint64_t indexes[3] = {out->unicodeIndex, out->defaultIndex, out->uiIndex};
        for (int i = 0; i < 3; ++i) {
            if (indexes[i] >= out->count) return false;
            const auto* const item = reinterpret_cast<const std::uintptr_t*>(begin + indexes[i] * 16);
            entries[i]->font = item[0];
            entries[i]->control = item[1];
            entries[i]->vtable = entries[i]->font != 0 ? *reinterpret_cast<const std::uintptr_t*>(entries[i]->font) : 0;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool exchangeGuarded(std::uintptr_t at, std::uintptr_t expected, std::uintptr_t desired)
{
    __try {
        return static_cast<std::uintptr_t>(InterlockedCompareExchange64(
                   reinterpret_cast<volatile LONG64*>(at), static_cast<LONG64>(desired), static_cast<LONG64>(expected)))
               == expected;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool addStrongGuarded(std::uintptr_t control)
{
    __try {
        _InterlockedIncrement(reinterpret_cast<volatile long*>(control + 8));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool dropStrongIfSharedGuarded(std::uintptr_t control)
{
    __try {
        auto* const uses = reinterpret_cast<volatile long*>(control + 8);
        for (;;) {
            const long value = *uses;
            if (value <= 1) return false;
            if (_InterlockedCompareExchange(uses, value - 1, value) == value) return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}

ForceUnicodeFont& ForceUnicodeFont::instance()
{
    static ForceUnicodeFont module;
    return module;
}

bool ForceUnicodeFont::available() const
{
    return m_ready.load(std::memory_order_acquire);
}

void ForceUnicodeFont::onScansReady()
{
    uidraw::resolve();
    const uidraw::FontTableLayout layout = uidraw::fontTableLayout();
    const uidraw::Api& api = uidraw::api();
    std::byte* const site = Scanner::instance().address(Target::FontRegisterNameSwitch);
    if (site != nullptr && memory::isReadable(site, kSiteBytes)) {
        m_fields = unifont::parseFields(reinterpret_cast<const std::uint8_t*>(site), kSiteBytes);
    }
    m_tableBegin = layout.begin;
    m_tableEnd = layout.end;
    const bool ready = m_fields.uiFont > 0 && m_tableBegin >= 0 && api.clientFontSlot >= 0 && api.fontHandleDtor != nullptr;
    log().info(L"ForceUnicodeFont: font fields UIFont {:#x} DefaultFont {:#x} UnicodeFont {:#x} / table +{:#x}..+{:#x} / handle {}",
               m_fields.uiFont, m_fields.defaultFont, m_fields.unicodeFont, m_tableBegin, m_tableEnd,
               api.clientFontSlot >= 0 && api.fontHandleDtor != nullptr);
    m_ready.store(ready, std::memory_order_release);
    if (!ready && enabled()) {
        notice::failOnce("ForceUnicodeFont.unavailable", L"ForceUnicodeFont: the font table of the game was not found; the font stays as it is",
                         "ForceUnicodeFont: the font table was not found; the font stays as it is");
    }
}

void ForceUnicodeFont::onFrame()
{
    if (!m_ready.load(std::memory_order_acquire) || m_stopping.load(std::memory_order_acquire)) return;
    std::unique_lock lock(m_lock, std::try_to_lock);
    if (!lock.owns_lock() || m_stopping.load(std::memory_order_acquire)) return;
    const bool want = enabled();
    if (!want && !m_applied.load(std::memory_order_acquire)) return;
    const ULONGLONG now = GetTickCount64();
    if (now - m_lastSync < kSyncIntervalMs) return;
    m_lastSync = now;
    sync(want);
}

void ForceUnicodeFont::shutdown()
{
    m_stopping.store(true, std::memory_order_release);
    std::lock_guard lock(m_lock);
    if (m_applied.load(std::memory_order_acquire)) sync(false);
}

bool ForceUnicodeFont::readSnapshot(unifont::Snapshot& out)
{
    void* repository = m_repository.load(std::memory_order_acquire);
    if (repository == nullptr) {
        void* const client = hooks::gameClientInstance();
        if (client == nullptr) return false;
        repository = uidraw::fontRepositoryGuarded(client);
        if (repository == nullptr) return false;
        m_repository.store(repository, std::memory_order_release);
    }
    if (!readSnapshotGuarded(repository, m_tableBegin, m_tableEnd, &m_fields, &out) || !unifont::snapshotOk(out)) {
        m_ready.store(false, std::memory_order_release);
        log().error(L"ForceUnicodeFont: the font table at {} does not look right (count {} / UnicodeFont {} DefaultFont {} UIFont {})",
                    repository, out.count, out.unicodeIndex, out.defaultIndex, out.uiIndex);
        notice::failOnce("ForceUnicodeFont.table", L"ForceUnicodeFont: the font table of the game does not look right; the font stays as it is",
                         "ForceUnicodeFont: the font table does not look right; the font stays as it is");
        return false;
    }
    return true;
}

void ForceUnicodeFont::sync(bool want)
{
    unifont::Snapshot snap;
    if (!readSnapshot(snap)) return;
    if (want) {
        unifont::Entry previous;
        if (m_held.font != snap.unicode.font) {
            if (!addStrongGuarded(snap.unicode.control)) return;
            previous = m_held;
            m_held = snap.unicode;
            m_applied.store(true, std::memory_order_release);
        }
        swapEntry(0, snap.uiIndex, snap.uiFont, snap, previous);
        swapEntry(1, snap.defaultIndex, snap.defaultFont, snap, previous);
        if (previous.font != 0 && !dropStrongIfSharedGuarded(previous.control)) {
            log().warn(L"ForceUnicodeFont: the replaced UnicodeFont {:#x} is kept alive (last reference)", previous.font);
        }
        return;
    }
    const bool uiRestored = restoreEntry(0, snap.uiIndex, snap.uiFont, snap);
    const bool defaultRestored = restoreEntry(1, snap.defaultIndex, snap.defaultFont, snap);
    if (m_held.font != 0 && uiRestored && defaultRestored) releaseHeld();
}

void ForceUnicodeFont::swapEntry(int which, std::uint64_t index, const unifont::Entry& entry, const unifont::Snapshot& snap,
                                 const unifont::Entry& previous)
{
    const std::uintptr_t at = snap.table + index * 16;
    if (entry.font == m_held.font) return;
    if (previous.font != 0 && entry.font == previous.font) {
        exchangeGuarded(at, previous.font, m_held.font);
        return;
    }
    if (!unifont::sameKind(entry, m_held)) {
        log().error(L"ForceUnicodeFont: font {} ({:#x}) is not the same kind as UnicodeFont; left as it is", index, entry.font);
        notice::failOnce("ForceUnicodeFont.kind", L"ForceUnicodeFont: a font of the game is not the same kind as the Unicode font; left as it is",
                         "ForceUnicodeFont: a font is not the same kind as the Unicode font; left as it is");
        return;
    }
    m_swaps[which] = Swap{entry.control, entry.font};
    if (exchangeGuarded(at, entry.font, m_held.font)) {
        log().info(L"ForceUnicodeFont: {} (index {}) now draws with UnicodeFont (index {})",
                   which == 0 ? L"UIFont" : L"DefaultFont", index, snap.unicodeIndex);
    }
}

bool ForceUnicodeFont::restoreEntry(int which, std::uint64_t index, const unifont::Entry& entry, const unifont::Snapshot& snap)
{
    if (m_held.font == 0 || entry.font != m_held.font) return true;
    const Swap swap = m_swaps[which];
    if (swap.original == 0 && entry.control == m_held.control) return true;
    if (swap.original == 0 || swap.control != entry.control) {
        notice::failOnce("ForceUnicodeFont.restoreOwner", L"ForceUnicodeFont: the font owner changed during restoration",
                         modtext::Text{"tsukuyomi.notice.ForceUnicodeFont.restoreOwner", "ForceUnicodeFont could not restore a font because its owner changed."});
        return false;
    }
    if (!exchangeGuarded(snap.table + index * 16, m_held.font, swap.original)) return false;
    m_swaps[which] = Swap{};
    log().info(L"ForceUnicodeFont: {} (index {}) is back to its own font", which == 0 ? L"UIFont" : L"DefaultFont", index);
    return true;
}

void ForceUnicodeFont::releaseHeld()
{
    if (!dropStrongIfSharedGuarded(m_held.control)) {
        log().warn(L"ForceUnicodeFont: UnicodeFont {:#x} is kept alive (last reference)", m_held.font);
    }
    m_held = unifont::Entry{};
    m_applied.store(false, std::memory_order_release);
}

}
