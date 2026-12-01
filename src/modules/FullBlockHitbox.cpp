#include "modules/FullBlockHitbox.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "game/FullBlockHitboxLogic.h"
#include "hooks/Detours.h"
#include "hooks/HookManager.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <cstdint>
#include <cstring>

namespace tsukuyomi {

namespace {

using AabbClipFn = void*(__fastcall*)(void* out, const std::int32_t* pos, const float* start, const float* end,
                                      const float* box);
AabbClipFn g_aabbClip = nullptr;

thread_local int t_pickDepth = 0;

struct WidenedCells {
    static constexpr int kMax = 32;
    int count = 0;
    bool overflow = false;
    std::int32_t cells[kMax][3]{};

    void add(const std::int32_t* pos)
    {
        if (has(pos)) return;
        if (count >= kMax) {
            overflow = true;
            return;
        }
        std::memcpy(cells[count++], pos, sizeof(cells[0]));
    }
    bool has(const std::int32_t* pos) const
    {
        for (int i = 0; i < count; ++i) {
            if (cells[i][0] == pos[0] && cells[i][1] == pos[1] && cells[i][2] == pos[2]) return true;
        }
        return false;
    }
};
thread_local WidenedCells t_widened;

constexpr std::size_t kHitKind = 0x18;
constexpr std::size_t kHitPos = 0x20;

void* __fastcall detourAabbClip(void* out, const std::int32_t* pos, const float* start, const float* end,
                                const float* box)
{
    if (t_pickDepth > 0 && pos != nullptr && start != nullptr && box != nullptr
        && FullBlockHitbox::instance().enabled()) {
        float wide[6];
        if (fullhitbox::widenToCell(pos, start, box, wide)) {
            t_widened.add(pos);
            return g_aabbClip(out, pos, start, end, wide);
        }
    }
    return g_aabbClip(out, pos, start, end, box);
}

}

FullBlockHitbox& FullBlockHitbox::instance()
{
    static FullBlockHitbox module;
    return module;
}

FullBlockHitbox::PickScope::PickScope()
{
    if (t_pickDepth++ == 0) t_widened = WidenedCells{};
}

FullBlockHitbox::PickScope::~PickScope()
{
    if (--t_pickDepth == 0) FullBlockHitbox::instance().onPickDone();
}

void FullBlockHitbox::onPickDone()
{
    const auto generation = blockwrite::worldGeneration();
    bool selected = false;
    std::int32_t at[3]{};
    if (enabled() && t_widened.count > 0 && !t_widened.overflow) {
        unsigned char raw[hooks::kHitResultBytes]{};
        std::int32_t kind = -1;
        if (hooks::readHitResult(raw)) {
            std::memcpy(&kind, raw + kHitKind, sizeof(kind));
            std::memcpy(at, raw + kHitPos, sizeof(at));
            selected = kind == 0 && t_widened.has(at);
        }
    }
    std::lock_guard lock(m_outlineMutex);
    m_selectionGeneration = generation;
    if (selected) {
        m_selX.store(at[0], std::memory_order_relaxed);
        m_selY.store(at[1], std::memory_order_relaxed);
        m_selZ.store(at[2], std::memory_order_relaxed);
        if (!m_loggedSelect.exchange(true)) {
            log().info(L"FullBlockHitbox: the outline of ({}, {}, {}) is drawn as the whole cell", at[0], at[1], at[2]);
        }
    }
    m_selected.store(selected && m_outlineGeneration.load(std::memory_order_acquire) == blockwrite::worldGeneration(),
                     std::memory_order_release);
}

void FullBlockHitbox::onEnabledChanged(bool enabled)
{
    if (!enabled) m_selected.store(false, std::memory_order_release);
}

void FullBlockHitbox::onPlayerViewUpdate()
{
    if (!enabled() || !m_hooked) return;
    const std::uint64_t generation = blockwrite::worldGeneration();
    if (generation == m_outlineGeneration.load(std::memory_order_relaxed)
        && m_outlineBlock.load(std::memory_order_relaxed) != nullptr) {
        return;
    }
    blocks::Table table;
    const void* stone = nullptr;
    if (blocks::resolve({"minecraft:stone"}, table)) {
        const auto found = table.find("minecraft:stone");
        stone = found != table.end() ? found->second : nullptr;
    }
    std::lock_guard lock(m_outlineMutex);
    m_outlineBlock.store(stone, std::memory_order_release);
    m_outlineGeneration.store(generation, std::memory_order_release);
    if (stone == nullptr) noteOutlineBroken();
}

const void* FullBlockHitbox::outlineBlockAt(const void* pos) const
{
    std::lock_guard lock(m_outlineMutex);
    if (m_selectionGeneration != blockwrite::worldGeneration() || m_selectionGeneration != m_outlineGeneration.load()) return nullptr;
    if (pos == nullptr || !m_selected.load(std::memory_order_acquire) || !enabled()) return nullptr;
    const void* const block = m_outlineBlock.load(std::memory_order_acquire);
    std::int32_t at[3]{};
    if (block == nullptr || !memory::copyGuarded(pos, at, sizeof(at))) return nullptr;
    if (at[0] != m_selX.load(std::memory_order_relaxed) || at[1] != m_selY.load(std::memory_order_relaxed)
        || at[2] != m_selZ.load(std::memory_order_relaxed)) {
        return nullptr;
    }
    return block;
}

void FullBlockHitbox::noteOutlineBroken()
{
    notice::failOnce("FullBlockHitbox.outline", L"FullBlockHitbox: the whole-cell outline could not be drawn",
                     "FullBlockHitbox: the whole-cell outline could not be drawn");
}

void FullBlockHitbox::installHooks(HookManager& hooks)
{
    const auto& scanner = Scanner::instance();
    std::byte* const clip = scanner.address(Target::BlockAabbClip);
    if (clip == nullptr || !scanner.found(Target::HitResultPick)) {
        notice::failOnce("FullBlockHitbox.signature",
                         L"FullBlockHitbox: unavailable because its required signature was not found.",
                         "FullBlockHitbox: unavailable because its required signature was not found.");
        return;
    }
    m_hooked = hooks.create(clip, reinterpret_cast<void*>(&detourAabbClip), reinterpret_cast<void**>(&g_aabbClip),
                            L"BlockAabbClip", HookGroup::Hitbox);
}

}
