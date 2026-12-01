#pragma once
#include "game/ModText.h"
#include "replay/ReplayWorker.h"
#include "replay/BedrockWorld.h"
#include "replay/TerrainScheduler.h"
#include <functional>
#include <set>

namespace tsukuyomi::replay {
struct BotCaptureSender {
    std::function<bool(std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::span<const std::array<std::int8_t, 3>>)> subChunks;
    std::function<bool(std::span<const std::uint64_t>, std::span<const std::uint64_t>)> blobStatus;
};
class BotCapture {
public:
    BotCapture(std::string botName, BotCaptureSender sender);
    void onPacket(std::uint16_t id, std::span<const std::uint8_t> body);
    void onSharedBlobs(std::span<const std::uint8_t> body);
    void tick(std::uint64_t nowMs, const PlayerPosition& feet, std::int32_t cx, std::int32_t cz);
    void stop(bool save);
    const std::string& name() const { return name_; }
    bool stopped() const { return stopped_; }
    bool finished() const { return worker_.finished(); }
    bool takeResult(ReplayWorker::Result& out) { return worker_.takeResult(out); }
    std::vector<modtext::Text> takeNotices();

private:
    std::string name_;
    BotCaptureSender sender_;
    ReplayWorker worker_;
    BedrockWorld world_;
    TerrainScheduler scheduler_;
    std::optional<Dimension> dim_;
    std::optional<std::uint64_t> runtime_;
    std::array<bedrock::ItemInstance, 41> slots_{};
    int selected_ = 0;
    bool started_ = false, stopped_ = false, initial_ = false, clockSet_ = false, hasTime_ = false;
    std::uint64_t now_ = 0, spawned_ = 0, lastChunk_ = 0, lastTick_ = 0, lastView_ = 0, lastTime_ = 0, timeAt_ = 0;
    std::int32_t time_ = 6000;
    std::set<std::pair<int, int>> chunks_;
    std::set<std::uint64_t> blobs_;
    struct Miss {
        std::uint64_t at = 0;
        int attempts = 0;
    };
    std::map<std::uint64_t, Miss> misses_;
    std::uint64_t blobBytes_ = 0;
    std::vector<std::uint64_t> hits_;
    std::vector<modtext::Text> notices_;
    void wantBlob(std::uint64_t hash);
    void inventory();
    void dimension(int dim);
};
}
