#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>

#include "modules/ForceUnicodeFontLogic.h"
#include "modules/Module.h"

namespace tsukuyomi {

class ForceUnicodeFont : public Module {
public:
    static ForceUnicodeFont& instance();

    const wchar_t* name() const override { return L"ForceUnicodeFont"; }
    bool available() const override;
    void onScansReady() override;
    void shutdown() override;

    void onFrame();

private:
    ForceUnicodeFont() = default;

    struct Swap {
        std::uintptr_t control = 0;
        std::uintptr_t original = 0;
    };

    void sync(bool want);
    bool readSnapshot(unifont::Snapshot& out);
    void swapEntry(int which, std::uint64_t index, const unifont::Entry& entry, const unifont::Snapshot& snap,
                   const unifont::Entry& previous);
    bool restoreEntry(int which, std::uint64_t index, const unifont::Entry& entry, const unifont::Snapshot& snap);
    void releaseHeld();

    unifont::Fields m_fields;
    std::atomic<bool> m_ready{false};
    std::atomic<bool> m_stopping{false};
    std::atomic<void*> m_repository{nullptr};
    int m_tableBegin = -1, m_tableEnd = -1;

    std::mutex m_lock;
    Swap m_swaps[2];
    unifont::Entry m_held;
    std::uint64_t m_lastSync = 0;
    std::atomic<bool> m_applied{false};
};

}
