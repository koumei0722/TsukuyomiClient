#include "replay/TerrainScheduler.h"
#include <algorithm>

namespace tsukuyomi::replay {
void TerrainScheduler::noteLevelChunk(int x, int z, int sections)
{
    entries_[{x, z}] = {std::vector<bool>(static_cast<std::size_t>(std::clamp(sections, 0, 128)), false)};
}
void TerrainScheduler::noteAnswered(int x, int z, int index, int result)
{
    auto it = entries_.find({x, z});
    if (it == entries_.end()) return;
    auto& e = it->second;
    if (index < 0 || index >= static_cast<int>(e.answered.size())) return;
    if (result == 2)
        e.missing = true;
    else if (result == 1 || result == 6 || result == 3 || result == 5)
        e.answered[index] = true;
}
std::vector<TerrainScheduler::Request> TerrainScheduler::take(std::uint64_t now, int budget)
{
    if (!windowSet_ || now - window_ >= 100) {
        window_ = now;
        used_ = 0;
        windowSet_ = true;
    }
    budget = std::min(budget, 256 - used_);
    std::vector<std::pair<int, int>> order;
    for (auto& [key, e] : entries_) {
        if (std::all_of(e.answered.begin(), e.answered.end(), [](bool b) { return b; })) continue;
        if (e.attempts && now - e.sent < (e.missing ? 1000u : 3000u)) continue;
        if (e.attempts >= 3) {
            missing_ += std::count(e.answered.begin(), e.answered.end(), false);
            std::fill(e.answered.begin(), e.answered.end(), true);
            continue;
        }
        order.push_back(key);
    }
    auto distance = [&](const auto& k) {
        const auto dx = std::int64_t(k.first) - cx_, dz = std::int64_t(k.second) - cz_;
        return dx * dx + dz * dz;
    };
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return distance(a) < distance(b); });
    std::vector<Request> out;
    for (auto key : order) {
        auto& e = entries_.at(key);
        const int n = static_cast<int>(e.answered.size());
        if (n > budget) continue;
        out.push_back({key.first, key.second, n});
        budget -= n;
        used_ += n;
        e.sent = now;
        ++e.attempts;
        e.missing = false;
    }
    return out;
}
void TerrainScheduler::reset()
{
    entries_.clear(); missing_ = 0;
    used_ = 0;
    window_ = 0;
    windowSet_ = false;
}
void TerrainScheduler::forgetOutside(int x, int z, int radius)
{
    std::erase_if(entries_, [&](const auto& p) {
        const auto dx = std::int64_t(p.first.first) - x, dz = std::int64_t(p.first.second) - z;
        return dx * dx + dz * dz > std::int64_t(radius) * radius;
    });
}
std::size_t TerrainScheduler::pending() const
{
    std::size_t n = 0;
    for (const auto& [key, e] : entries_) {
        (void)key;
        n += std::count(e.answered.begin(), e.answered.end(), false);
    }
    return n;
}
}
