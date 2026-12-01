#include "game/MiniMapPyramid.h"

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tsukuyomi::minimap {
namespace {

constexpr int kChunkSide = 16;
constexpr int kCellsPerChunk = kChunkSide * kChunkSide;
constexpr int kNativeMaxHeight = 2048;
constexpr int kScaledMaxHeight = 1024;

using Color = float[4];
constexpr Color kUnknownColor = {0.0f, 0.0f, 0.0f, 1.0f};

struct GameNode {
    GameNode* next;
    GameNode* prev;
    std::uint64_t key;
    Color cells[kCellsPerChunk];
};

struct Bucket {
    GameNode* lo;
    GameNode* hi;
};

struct GameHeader {
    float maxLoad = 1.0f;
    std::uint32_t padding = 0;
    GameNode* head = nullptr;
    std::size_t nodeCount = 0;
    Bucket* begin = nullptr;
    Bucket* end = nullptr;
    Bucket* capacityEnd = nullptr;
    std::size_t mask = 0;
    std::size_t bucketCount = 0;
};

static_assert(sizeof(GameHeader) == 0x40);
static_assert(offsetof(GameHeader, maxLoad) == 0x00 && offsetof(GameHeader, padding) == 0x04);
static_assert(offsetof(GameHeader, head) == 0x08 && offsetof(GameHeader, nodeCount) == 0x10);
static_assert(offsetof(GameHeader, begin) == 0x18 && offsetof(GameHeader, end) == 0x20);
static_assert(offsetof(GameHeader, capacityEnd) == 0x28 && offsetof(GameHeader, mask) == 0x30);
static_assert(offsetof(GameHeader, bucketCount) == 0x38);
static_assert(sizeof(Bucket) == 0x10 && offsetof(Bucket, lo) == 0x00 && offsetof(Bucket, hi) == 0x08);
static_assert(sizeof(GameNode) == 0x1018);
static_assert(offsetof(GameNode, next) == 0x00 && offsetof(GameNode, prev) == 0x08);
static_assert(offsetof(GameNode, key) == 0x10 && offsetof(GameNode, cells) == 0x18);

struct StoredNode {
    explicit StoredNode(std::uint64_t key)
    {
        image.key = key;
        for (auto& color : image.cells) {
            std::copy_n(kUnknownColor, 4, color);
        }
    }

    GameNode image{};
    std::bitset<kCellsPerChunk> known;
};

std::uint64_t chunkKey(int x, int z)
{
    return static_cast<std::uint32_t>(x) | (std::uint64_t{static_cast<std::uint32_t>(z)} << 32);
}

std::uint64_t hashWord(std::uint32_t word)
{
    std::uint64_t hash = 0xCBF29CE484222325ull;
    for (int i = 0; i < 4; ++i) {
        hash = (hash ^ ((word >> (i * 8)) & 0xFF)) * 0x100000001B3ull;
    }
    return hash + 0x9E3779B9ull;
}

struct Level {
    void rebuild()
    {
        const auto bucketCount = std::bit_ceil(std::max(std::size_t{8}, nodes.size()));
        buckets.assign(bucketCount, Bucket{&head, &head});
        head.next = head.prev = &head;
        const auto mask = bucketCount - 1;
        for (auto& [key, node] : nodes) {
            const auto x = static_cast<std::int32_t>(key & 0xFFFFFFFFull);
            const auto z = static_cast<std::int32_t>(key >> 32);
            auto& bucket = buckets[pyramidChunkHash(x, z) & mask];

            auto* const next = bucket.hi == &head ? &head : bucket.hi->next;
            auto* const prev = next->prev;
            node.image.next = next;
            node.image.prev = prev;
            prev->next = &node.image;
            next->prev = &node.image;
            if (bucket.lo == &head) {
                bucket.lo = &node.image;
            }
            bucket.hi = &node.image;
        }
        auto* const begin = buckets.data();
        header = {1.0f, 0, &head, nodes.size(), begin, begin + bucketCount,
                  begin + buckets.capacity(), mask, bucketCount};
    }

    std::unordered_map<std::uint64_t, StoredNode> nodes;
    GameNode head{};
    std::vector<Bucket> buckets;
    GameHeader header;
};

int floorDivide(int value, int divisor)
{
    return value / divisor - (value % divisor < 0);
}

struct Region {
    std::uint64_t key;
    int x;
    int z;
    int side;
};

Region regionFor(int cx, int cz, int scale)
{
    const int vx = floorDivide(cx, scale);
    const int vz = floorDivide(cz, scale);
    return {chunkKey(vx, vz), (cx - vx * scale) * kChunkSide / scale,
            (cz - vz * scale) * kChunkSide / scale, std::max(1, kChunkSide / scale)};
}

std::size_t cellIndex(int x, int z)
{
    return static_cast<std::size_t>((z << 4) | x);
}

void addColor(Color& sum, const Color& color)
{
    for (int channel = 0; channel < 4; ++channel) {
        sum[channel] += color[channel];
    }
}

void storeAverage(StoredNode& node, std::size_t index, const Color& sum, int count)
{
    auto& color = node.image.cells[index];
    node.known[index] = count != 0;
    if (count == 0) {
        std::copy_n(kUnknownColor, 4, color);
        return;
    }
    for (int channel = 0; channel < 4; ++channel) {
        color[channel] = sum[channel] / static_cast<float>(count);
    }
}

void writeBase(StoredNode& node, const Region& region, const Color* cells)
{
    for (int z = 0; z < region.side; ++z) {
        for (int x = 0; x < region.side; ++x) {
            Color sum{};
            for (int dz = 0; dz < kBaseScale; ++dz) {
                for (int dx = 0; dx < kBaseScale; ++dx) {
                    addColor(sum, cells[cellIndex(x * kBaseScale + dx, z * kBaseScale + dz)]);
                }
            }
            storeAverage(node, cellIndex(region.x + x, region.z + z), sum, kBaseScale * kBaseScale);
        }
    }
}

void writeParent(StoredNode& node, const Region& region, const StoredNode& child)
{
    const int childX = region.x * 2 % kChunkSide;
    const int childZ = region.z * 2 % kChunkSide;
    for (int z = 0; z < region.side; ++z) {
        for (int x = 0; x < region.side; ++x) {
            Color sum{};
            int count = 0;
            for (int dz = 0; dz < 2; ++dz) {
                for (int dx = 0; dx < 2; ++dx) {
                    const auto index = cellIndex(childX + x * 2 + dx, childZ + z * 2 + dz);
                    if (child.known[index]) {
                        addColor(sum, child.image.cells[index]);
                        ++count;
                    }
                }
            }
            storeAverage(node, cellIndex(region.x + x, region.z + z), sum, count);
        }
    }
}

}

struct MapPyramid::Impl {
    explicit Impl(std::size_t limit) : maxChunks(std::min(limit, kMaxChunks)) {}

    std::size_t maxChunks;
    std::unordered_set<std::uint64_t> chunks;
    std::array<Level, kLevels> levels;
};

MapPyramid::MapPyramid(std::size_t maxChunks) : impl_(std::make_unique<Impl>(maxChunks)) {}
MapPyramid::~MapPyramid() = default;

bool MapPyramid::putChunk(int cx, int cz, const float (*cells)[4])
{
    const auto key = chunkKey(cx, cz);
    const bool isNew = !impl_->chunks.contains(key);
    if (!cells || (isNew && impl_->chunks.size() == impl_->maxChunks)) {
        return false;
    }

    std::array<Region, kLevels> regions{};
    std::array<StoredNode*, kLevels> nodes{};
    std::array<bool, kLevels> created{};
    try {
        for (std::size_t level = 0; level < impl_->levels.size(); ++level) {
            auto& region = regions[level];
            region = regionFor(cx, cz, pyramidScale(static_cast<int>(level)));
            auto [it, inserted] = impl_->levels[level].nodes.try_emplace(region.key, region.key);
            nodes[level] = &it->second;
            created[level] = inserted;
        }
        if (isNew) {
            impl_->chunks.insert(key);
        }
    } catch (...) {
        for (std::size_t level = 0; level < created.size(); ++level) {
            if (created[level]) {
                impl_->levels[level].nodes.erase(regions[level].key);
            }
        }
        throw;
    }

    writeBase(*nodes[0], regions[0], cells);
    for (std::size_t level = 1; level < nodes.size(); ++level) {
        writeParent(*nodes[level], regions[level], *nodes[level - 1]);
    }
    return true;
}

bool MapPyramid::hasChunk(int cx, int cz) const
{
    return impl_->chunks.contains(chunkKey(cx, cz));
}

std::size_t MapPyramid::chunkCount() const
{
    return impl_->chunks.size();
}

void MapPyramid::clear()
{
    impl_->chunks.clear();
    for (auto& level : impl_->levels) {
        level.nodes.clear();
        level.buckets.clear();
        level.header = {};
    }
}

const std::uint8_t* MapPyramid::gameHeader(int level)
{
    if (level < 0 || level >= kLevels) {
        return nullptr;
    }
    auto& table = impl_->levels[static_cast<std::size_t>(level)];
    if (table.buckets.empty() || table.nodes.size() != table.header.nodeCount) {
        table.rebuild();
    }
    return reinterpret_cast<const std::uint8_t*>(&table.header);
}

int pyramidLevelFor(int heightBlocks)
{
    if (heightBlocks <= kNativeMaxHeight) {
        return -1;
    }
    for (int level = 0; level < kLevels - 1; ++level) {
        if (heightBlocks <= kScaledMaxHeight * pyramidScale(level)) {
            return level;
        }
    }
    return kLevels - 1;
}

int pyramidScale(int level)
{
    return level >= 0 && level < kLevels ? kBaseScale << level : 0;
}

std::uint64_t pyramidChunkHash(int vx, int vz)
{
    const auto first = hashWord(static_cast<std::uint32_t>(vx));
    return first ^ (hashWord(static_cast<std::uint32_t>(vz)) + (first << 6) + (first >> 2));
}

}
