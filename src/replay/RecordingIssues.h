#pragma once
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>

namespace tsukuyomi::replay {
class RecordingIssues {
public:
    RecordingIssues();
    void record(const std::string& kind, const std::string& name, std::uint64_t count = 1);
    std::string summary() const;
    void finish();
private:
    const std::uint64_t serial_;
    mutable std::mutex mutex_;
    std::map<std::string, std::uint64_t> counts_;
    std::set<std::string> told_;
};
}
