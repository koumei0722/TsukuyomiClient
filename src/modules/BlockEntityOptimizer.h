#pragma once

#include <atomic>
#include <cstdint>

#include "memory/Patch.h"
#include "modules/Module.h"

namespace tsukuyomi {

class HookManager;

class BlockEntityOptimizer : public Module {
public:
    static BlockEntityOptimizer& instance();

    const wchar_t* name() const override { return L"BlockEntityOptimizer"; }
    bool available() const override;

    void onScansReady() override;
    void installHooks(HookManager& hooks);
    void shutdown() override;

    void beginPass(void* renderer, bool shadow);
    void endPass();

    static void noteSubChunkWrite(const void* subChunk, unsigned int index);
    bool wantsBlockWriteHook() const;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;

protected:
    void onEnabledChanged(bool enabled) override;

private:
    BlockEntityOptimizer() = default;

    Patch m_assign;
    Patch m_insert;
    Patch m_dispatch;
    std::atomic_bool m_ready{false};
    bool m_counting = false;
    bool m_tickHooked = false;
    std::atomic<bool> m_animations{true};
    void applyFreeze();
};

}
