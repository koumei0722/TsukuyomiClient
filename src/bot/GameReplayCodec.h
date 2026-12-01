#pragma once
#include "replay/BedrockTerrain.h"
#include <string_view>

namespace tsukuyomi::bot::gamereplay {
std::optional<replay::bedrock::Packet> parse(std::uint16_t id, std::span<const std::uint8_t> body, bool sent,
                                             bool* nothing = nullptr);
std::optional<replay::LevelChunkData> readLevelChunk(std::span<const std::uint8_t> body);
std::optional<replay::SubChunkData> readSubChunk(std::span<const std::uint8_t> body);
std::optional<std::vector<replay::TerrainBlob>> readBlobs(std::span<const std::uint8_t> body);
std::optional<replay::TerrainUpdate> readUpdateBlock(std::span<const std::uint8_t> body);
std::optional<std::vector<replay::TerrainUpdate>> readUpdateSubChunkBlocks(std::span<const std::uint8_t> body);
std::optional<replay::PublisherData> readPublisher(std::span<const std::uint8_t> body);
struct BlockActor {
    replay::bedrock::BlockPos position;
    replay::Bytes nbt;
};
std::optional<BlockActor> readBlockActorData(std::span<const std::uint8_t> body);
std::optional<replay::bedrock::BlockPos> readUpdateBlockSynced(std::span<const std::uint8_t> body);
std::optional<replay::bedrock::BlockEvent> readBlockEvent(std::span<const std::uint8_t> body);
struct StackKey {
    bool valid = false; std::uint8_t count = 0; std::uint16_t aux = 0; const void* item = nullptr; const void* tag = nullptr;
    bool operator==(const StackKey&) const = default;
};
StackKey stackKey(const void* stack);
std::optional<replay::bedrock::ItemInstance> itemFromStack(const void* stack);
std::string levelChunkToGame(int x, int z, int dimension, std::uint32_t count, std::string_view payload);
struct SubChunkSection { int y = 0; std::string payload; };
std::size_t subChunkToGame(std::span<const std::uint8_t> sample, int dimension, int x, int z, std::span<const SubChunkSection> sections, std::string& out);
}
