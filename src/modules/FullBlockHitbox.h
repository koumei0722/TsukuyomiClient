#pragma once
#include <mutex>

#include <atomic>
#include <cstdint>

#include "modules/Module.h"

namespace tsukuyomi {

class HookManager;

class FullBlockHitbox : public Module {
public:
    static FullBlockHitbox& instance();

    const wchar_t* name() const override { return L"FullBlockHitbox"; }
    bool available() const override { return m_hooked; }

    void installHooks(HookManager& hooks);

    bool wantsHook() const { return m_hooked && enabled(); }

    class PickScope {
    public:
        PickScope();
        ~PickScope();
        PickScope(const PickScope&) = delete;
        PickScope& operator=(const PickScope&) = delete;
    };

    void onPlayerViewUpdate();
    const void* outlineBlockAt(const void* pos) const;
    void noteOutlineBroken();

protected:
    void onEnabledChanged(bool enabled) override;

private:
    FullBlockHitbox() = default;

    void onPickDone();

    bool m_hooked = false;

    mutable std::mutex m_outlineMutex;
    std::uint64_t m_selectionGeneration = ~0ULL;
    std::atomic<bool> m_selected{false};
    std::atomic<std::int32_t> m_selX{0}, m_selY{0}, m_selZ{0};
    std::atomic<const void*> m_outlineBlock{nullptr};
    std::atomic<std::uint64_t> m_outlineGeneration{~0ULL};
    std::atomic<bool> m_loggedSelect{false};
};

}
