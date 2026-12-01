#pragma once
#include <deque>
#include <mutex>

#include <atomic>
#include <cstddef>

#include "modules/Module.h"

namespace tsukuyomi {

class FastInventory : public Module {
public:
    static FastInventory& instance();

    const wchar_t* name() const override { return L"FastInventory"; }
    bool available() const override;

    void onScansReady() override;

    void onInventoryOpenSent(void* client, int which);

    bool awaitingServerOpen();
    void onServerOpen(void* packet, const void* result, const std::byte* shell);

protected:

private:
    FastInventory() = default;
    static constexpr unsigned long long kAwaitServerOpenMs = 30000;
    std::atomic<int> m_notReadyCount{0};
    std::atomic<bool> m_broken{false};
    std::atomic<bool> m_logged{false};

    std::mutex m_waitMutex;
    std::deque<unsigned long long> m_deadlines;
    std::uint64_t m_waitWorld = 0;
    void expireWaits(unsigned long long now);
};

}
