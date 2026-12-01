#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace tsukuyomi::minimap {

inline constexpr int kLevels = 4;
inline constexpr int kBaseScale = 4;
inline constexpr std::size_t kMaxChunks = 1'000'000;

int pyramidLevelFor(int heightBlocks);
int pyramidScale(int level);
std::uint64_t pyramidChunkHash(int vx, int vz);

class MapPyramid {
public:
    explicit MapPyramid(std::size_t maxChunks = kMaxChunks);
    ~MapPyramid();

    MapPyramid(const MapPyramid&) = delete;
    MapPyramid& operator=(const MapPyramid&) = delete;

    bool putChunk(int cx, int cz, const float (*cells)[4]);
    bool hasChunk(int cx, int cz) const;
    std::size_t chunkCount() const;
    void clear();

    const std::uint8_t* gameHeader(int level);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
