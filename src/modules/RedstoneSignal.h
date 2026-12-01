#pragma once

#include <atomic>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "modules/Module.h"

namespace tsukuyomi {

class RedstoneSignal : public Module {
public:
    static RedstoneSignal& instance();

    const wchar_t* name() const override { return L"RedstoneSignal"; }
    bool available() const override;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;
    void shutdown() override;

    void onPlayerViewUpdate();

protected:
    void onEnabledChanged(bool enabled) override;

private:
    RedstoneSignal() = default;

    struct Cell {
        int x = 0, y = 0, z = 0;
        int signal = 0;
        bool operator==(const Cell&) const = default;
    };

    static constexpr int kDefaultRange = 12;
    static constexpr int kMinRange = 4;
    static constexpr int kMaxRange = 32;
    static constexpr int kDefaultVertical = 6;
    static constexpr int kMinVertical = 2;
    static constexpr int kMaxVertical = 16;
    static constexpr std::uint64_t kScanIntervalMs = 100;

    void scan(int feetX, int feetY, int feetZ);
    void publish();
    void clear();
    int signalOf(const void* block);

    std::atomic<int> m_range{kDefaultRange};
    std::atomic<int> m_vertical{kDefaultVertical};

    std::vector<Cell> m_cells, m_scanCells;
    int m_nextColumn = 0;
    int m_centerX = 0, m_centerY = 0, m_centerZ = 0, m_scanRange = 0, m_scanVertical = 0;
    std::uint64_t m_lastScan = 0;
    std::uint64_t m_generation = ~0ULL;
    bool m_published = false;
    bool m_dirty = false;
    static constexpr int kMaxSummaryLogs = 5;
    static constexpr int kMaxUnreadLogs = 8;
    int m_summaryLogs = 0;
    bool m_summaryDone = false;
    int m_unreadLogs = 0;
    std::unordered_map<const void*, std::int8_t> m_signal;
};

}
