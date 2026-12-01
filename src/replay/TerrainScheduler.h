#pragma once
#include <cstdint>
#include <map>
#include <vector>

namespace tsukuyomi::replay {
class TerrainScheduler {
public:
    struct Request {
        int x, z, sections;
    };
    void noteLevelChunk(int cx, int cz, int sections);
    void noteAnswered(int cx, int cz, int sectionIndex, int result);
    std::vector<Request> take(std::uint64_t now, int budget = 256);
    void setCenter(int cx, int cz)
    {
        cx_ = cx;
        cz_ = cz;
    }
    void reset();
    void forgetOutside(int cx, int cz, int radius);
    std::size_t pending() const;
    std::uint64_t takeMissing() { const auto count = missing_; missing_ = 0; return count; }

private:
    struct Entry {
        std::vector<bool> answered;
        int attempts = 0;
        std::uint64_t sent = 0;
        bool missing = false;
    };
    std::map<std::pair<int, int>, Entry> entries_;
    int cx_ = 0, cz_ = 0, used_ = 0;
    std::uint64_t window_ = 0;
    std::uint64_t missing_ = 0;
    bool windowSet_ = false;
};
}
