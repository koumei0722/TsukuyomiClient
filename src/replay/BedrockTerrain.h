#pragma once
#include "replay/RecordingIssues.h"
#include <memory>
#include "replay/BedrockPackets.h"
#include <map>
#include <set>

namespace tsukuyomi::replay {
int bedrockSectionCount(Dimension dim);
struct LevelChunkData {
    int x = 0, z = 0, dim = 0;
    std::uint32_t count = 0;
    std::optional<int> limit;
    bool cache = false, biomeUpdate = false;
    std::vector<std::uint64_t> blobs;
    Bytes payload;
};
struct SubChunkEntry {
    int dx = 0, dy = 0, dz = 0;
    std::uint8_t result = 0;
    Bytes payload;
    std::optional<std::uint64_t> blob;
    bool hasPayload = false;
};
struct SubChunkData {
    bool cache = false;
    int dim = 0, x = 0, y = 0, z = 0;
    std::vector<SubChunkEntry> entries;
};
struct TerrainBlob {
    std::uint64_t hash;
    Bytes bytes;
};
struct TerrainUpdate {
    int x = 0, y = 0, z = 0;
    std::uint32_t runtime = 0, layer = 0;
};
struct PublisherData {
    int x = 0, z = 0;
    std::uint32_t radius = 0;
};
std::optional<LevelChunkData> readLevelChunk(std::span<const std::uint8_t> body);
std::optional<SubChunkData> readSubChunk(std::span<const std::uint8_t> body);
std::optional<std::vector<TerrainBlob>> readBlobs(std::span<const std::uint8_t> body);
std::optional<TerrainUpdate> readUpdateBlock(std::span<const std::uint8_t> body);
std::optional<std::vector<TerrainUpdate>> readUpdateSubChunkBlocks(std::span<const std::uint8_t> body);
std::optional<PublisherData> readPublisher(std::span<const std::uint8_t> body);
struct DecodedSection {
    std::array<std::uint32_t, 4096> base{};
    std::optional<std::array<std::uint32_t, 4096>> extra;
    std::vector<bedrock::BlockActorData> actors;
    bool hasBase = false;
};
std::optional<DecodedSection> decodeSection(std::span<const std::uint8_t> payload, std::size_t* consumed = nullptr);
std::optional<std::vector<bedrock::BlockActorData>> readBlockActors(std::span<const std::uint8_t> payload);
class TerrainStore {
public:
    explicit TerrainStore(Dimension dim = Dimension::Overworld) : dim_(dim) {}
    void setIssues(std::shared_ptr<RecordingIssues> issues) { issues_ = std::move(issues); }
    void reset(Dimension dim);
    bool applyLevelChunk(const LevelChunkData& data, std::uint64_t now = 0);
    bool applySubChunk(const SubChunkData& data);
    void applyUpdateBlock(const TerrainUpdate& data);
    void applyBlobs(std::span<const TerrainBlob> blobs);
    void forgetBlobs();
    void forgetOutside(int cx, int cz, int radius);
    const Column* column(int cx, int cz) const;
    bool ready(int cx, int cz) const;
    std::vector<Column> takeColumns(std::uint64_t now, bool expire = false);
    std::vector<BlockChange> takeChanges();
    std::vector<bedrock::BlockActorData> takeActors();
    std::uint64_t unknownBlocks() const { return unknown_; }

private:
    std::shared_ptr<RecordingIssues> issues_;
    struct Layers {
        std::array<std::uint16_t, 4096> base{}, extra{};
    };
    struct Stored {
        Column column;
        std::map<int, Layers> layers;
        std::set<int> waiting;
        std::optional<std::uint64_t> biomeBlob;
        std::map<int, std::uint64_t> sectionBlobs;
        std::map<int, unsigned> notFound;
        std::uint64_t since = 0;
        bool changed = false, listed = false, expired = false;
    };
    Dimension dim_;
    std::map<std::pair<int, int>, Stored> columns_;
    std::map<std::uint64_t, Bytes> blobs_;
    std::map<std::uint32_t, std::uint16_t> dictionary_;
    std::vector<std::uint16_t> states_{0};
    std::uint64_t unknown_ = 0;
    std::vector<BlockChange> changes_;
    std::vector<bedrock::BlockActorData> actors_;
    Stored& ensure(int x, int z);
    std::uint16_t intern(std::uint32_t hash);
    std::uint16_t compose(std::uint16_t base, std::uint16_t extra) const;
    void section(Stored& col, int y, const DecodedSection& data);
    bool biomes(Stored& col, std::span<const std::uint8_t> bytes, std::size_t& consumed);
    void resolve(Stored& col);
};
}
