#include "replay/RecordingIssues.h"
#include "core/Notice.h"
#include "core/Strings.h"
#include <algorithm>
#include <atomic>
#include <vector>

namespace tsukuyomi::replay {
namespace { std::atomic<std::uint64_t> g_serial{0}; }
RecordingIssues::RecordingIssues() : serial_(++g_serial) {}
void RecordingIssues::record(const std::string& kind, const std::string& name, std::uint64_t count)
{
    if (!count) return;
    bool first = false;
    {
        const std::lock_guard lock(mutex_);
        counts_[kind + ":" + name] += count;
        first = told_.insert(kind).second;
    }
    if (first) {
        const auto text = "Replay " + kind + ": " + std::to_string(count) + " (" + name + "); totals at recording end";
        notice::failOnce("Replay.issue." + std::to_string(serial_) + "." + kind, toUtf16(text),
                         modtext::Text{"tsukuyomi.notice.replayIssue", "Replay %s: %s (%s); totals at recording end", {kind, std::to_string(count), name}});
    }
}
std::string RecordingIssues::summary() const
{
    const std::lock_guard lock(mutex_);
    if (counts_.empty()) return {};
    std::vector<std::pair<std::string, std::uint64_t>> rows(counts_.begin(), counts_.end());
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    std::uint64_t total = 0;
    for (const auto& row : rows) total += row.second;
    std::string out = "Replay substitutions/losses: " + std::to_string(total) + " in " + std::to_string(rows.size()) + " kinds";
    for (std::size_t i = 0; i < rows.size() && i < 8; ++i) out += "; " + rows[i].first + "=" + std::to_string(rows[i].second);
    return out;
}
void RecordingIssues::finish()
{
    std::uint64_t total = 0;
    std::size_t kinds = 0;
    {
        const std::lock_guard lock(mutex_);
        kinds = counts_.size();
        for (const auto& row : counts_) total += row.second;
    }
    const auto text = summary();
    if (!text.empty())
        notice::failOnce("Replay.issue." + std::to_string(serial_) + ".end", toUtf16(text),
                         modtext::Text{"tsukuyomi.notice.replayIssueSummary", "Replay substitutions/losses: %s in %s kinds", {std::to_string(total), std::to_string(kinds)}});
}
}
