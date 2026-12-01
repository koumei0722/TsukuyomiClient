#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace tsukuyomi::replywait {

class Clock {
public:
    static constexpr std::uint64_t kGapMs = 250;
    Clock() = default;
    Clock(const Clock& other) { *this = other; }
    Clock& operator=(const Clock& other)
    {
        m_lastMs.store(other.m_lastMs.load(std::memory_order_relaxed), std::memory_order_relaxed);
        m_aliveMs.store(other.m_aliveMs.load(std::memory_order_relaxed), std::memory_order_relaxed);
        return *this;
    }
    void notePacket(std::uint64_t nowMs)
    {
        std::uint64_t last = m_lastMs.load(std::memory_order_relaxed);
        do {
            if (nowMs < last) return;
        } while (!m_lastMs.compare_exchange_weak(last, nowMs, std::memory_order_relaxed));
        if (last != 0 && nowMs > last) m_aliveMs.fetch_add(std::min(nowMs - last, kGapMs), std::memory_order_relaxed);
    }
    std::uint64_t aliveMs() const { return m_aliveMs.load(std::memory_order_relaxed); }

private:
    std::atomic<std::uint64_t> m_lastMs{0};
    std::atomic<std::uint64_t> m_aliveMs{0};
};

struct Mark {
    std::uint64_t alive = 0;
    std::uint64_t ms = 0;
};

constexpr std::uint64_t capFor(std::uint64_t minMs) { return minMs * 5 > 10000 ? minMs * 5 : 10000; }

inline bool overdue(const Mark& from, std::uint64_t aliveNow, std::uint64_t nowMs, std::uint64_t minMs)
{
    if (from.ms == 0) return false;
    if (nowMs - from.ms > capFor(minMs)) return true;
    return aliveNow - from.alive > minMs;
}

}
