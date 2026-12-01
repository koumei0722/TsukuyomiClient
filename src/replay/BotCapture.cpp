#include "core/Notice.h"
#include "replay/BotCapture.h"
#include "replay/BedrockTerrain.h"
#include "replay/JeWorldTables.h"
#include "bot/Possess.h"
#include "core/Paths.h"
#include <algorithm>
#include <chrono>
#include <ctime>
#include <random>
#include <utility>

namespace tsukuyomi::replay {
BotCapture::BotCapture(std::string name, BotCaptureSender sender) : name_(std::move(name)), sender_(std::move(sender)) {}
void BotCapture::dimension(int dim)
{
    if (dim < 0 || dim > 2) {
        notices_.push_back(modtext::Text{"tsukuyomi.chat.botReplay.replayUnsupportedDimensionRecordingStopped",
            "Replay: %s: unsupported dimension; recording stopped", {std::string(name_)}});
        stop(true);
        return;
    }
    const auto value = static_cast<Dimension>(dim);
    if (dim_ == value) return;
    dim_ = value;
    scheduler_.reset();
    chunks_.clear();
    misses_.clear();
    hits_.clear();
    blobs_.clear();
    blobBytes_ = 0;
    initial_ = false;
    clockSet_ = false;
    if (started_) worker_.post(ReplayWorker::DimensionEvent{value});
}
void BotCapture::inventory()
{
    ReplayWorker::LocalSlots out;
    out.selected = selected_;
    for (int i = 0; i < 41; ++i) out.slots.push_back({i, slots_[i]});
    if (started_) worker_.post(std::move(out));
}
void BotCapture::wantBlob(std::uint64_t hash)
{
    if (blobs_.contains(hash))
        hits_.push_back(hash);
    else
        misses_.try_emplace(hash);
}
void BotCapture::onSharedBlobs(std::span<const std::uint8_t> body)
{
    if (!started_ || stopped_) return;
    auto data = readBlobs(body);
    if (!data) { worker_.issues()->record("unreadable terrain packet", "Blobs"); return; }
    std::erase_if(*data, [&](const TerrainBlob& blob) {
        if (!misses_.erase(blob.hash)) return true;
        blobs_.insert(blob.hash);
        hits_.push_back(blob.hash);
        blobBytes_ += blob.bytes.size();
        return false;
    });
    if (data->empty()) return;
    worker_.post(ReplayWorker::Terrain{std::move(*data)});
    constexpr std::uint64_t kMaxBlobBytes = 512ull * 1024 * 1024;
    if (blobBytes_ >= kMaxBlobBytes) {
        blobs_.clear();
        blobBytes_ = 0;
        worker_.post(ReplayWorker::Terrain{ReplayWorker::ForgetBlobs{}});
    }
}
void BotCapture::onPacket(std::uint16_t id, std::span<const std::uint8_t> body)
{
    if (stopped_) return;
    if (id == 0x0b && !started_) {
        auto head = bot::possess::readStartGameHead(body);
        if (!head || !head->dimension) {
            notices_.push_back(modtext::Text{"tsukuyomi.chat.botReplay.replayCouldNotReadStartgame",
                "Replay: %s: could not read StartGame dimension", {std::string(name_)}});
            stop(false);
            return;
        }
        dimension(*head->dimension);
        if (stopped_) return;
        runtime_ = head->runtimeId;
        world_.setLocal(head->runtimeId, head->uniqueId);
        world_.apply({false, bedrock::StartGameHead{head->uniqueId, head->runtimeId, head->gameMode}});
        Uuid uuid{};
        std::random_device random;
        for (auto& b : uuid) b = static_cast<std::uint8_t>(random());
        uuid[6] = (uuid[6] & 15) | 64;
        uuid[8] = (uuid[8] & 63) | 128;
        std::string safe;
        for (unsigned char c : name_) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')
                safe += static_cast<char>(c);
            else if (!safe.empty() && safe.back() != '_')
                safe += '_';
        }
        while (!safe.empty() && safe.back() == '_') safe.pop_back();
        if (safe.empty()) safe = "bot";
        const auto t = std::time(nullptr);
        std::tm tm{};
        localtime_s(&tm, &t);
        char stamp[32]{};
        std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
        const auto dir = paths::replaysDir();
        const std::string base = "Replay-" + safe + "-" + stamp;
        auto zip = dir / (base + ".zip");
        std::error_code ec;
        unsigned suffix = 0;
        while (std::filesystem::exists(zip, ec)) zip = dir / (base + "-" + std::to_string(++suffix) + ".zip");
        auto work = dir / (".recording-" + zip.stem().string() + "-" + std::to_string(random()));
        ReplayWorker::Start start{};
        start.dim = *dim_;
        start.uuid = uuid;
        const bool knownMode = head->gameMode == 6 || (head->gameMode >= 0 && head->gameMode <= 2);
        if (!knownMode)
            notice::failOnce("Replay.botGameModeAsSurvival", std::format(L"Replay: bot game mode {} has no Java equivalent; recorded as survival", head->gameMode),
                             "Bot replay: the game mode was recorded as survival (no Java equivalent)");
        start.gamemode = head->gameMode == 6 ? 3 : knownMode ? head->gameMode : 0;
        if (hasTime_) start.time = static_cast<std::uint64_t>(time_);
        start.playerPos = {head->position.x, head->position.y - 1.62, head->position.z, head->yaw, head->pitch, false};
        start.world = world_.snapshot();
        start.localRuntime = head->runtimeId;
        start.localUnique = head->uniqueId;
        start.localName = name_;
        start.lang = loadLang();
        start.terrainFromPackets = true;
        if (!worker_.launch(work, zip, std::move(start))) {
            notices_.push_back(modtext::Text{"tsukuyomi.chat.botReplay.replayCouldNotStartWorker",
                "Replay: %s: could not start worker", {std::string(name_)}});
            stop(false);
            return;
        }
        started_ = true;
        inventory();
        return;
    }
    if (id == 0x88) {
        onSharedBlobs(body);
        return;
    }
    if (started_) {
        if (id == 0x3a) {
            if (auto data = readLevelChunk(body)) {
                if (data->dim != static_cast<int>(*dim_)) return;
                scheduler_.noteLevelChunk(data->x, data->z, data->count ? 0 : std::clamp(data->limit.value_or(bedrockSectionCount(*dim_)), 0, bedrockSectionCount(*dim_)));
                chunks_.insert({data->x,data->z}); lastChunk_ = now_;
                for (auto hash : data->blobs) wantBlob(hash);
                worker_.post(ReplayWorker::Terrain{std::move(*data)});
            } else worker_.issues()->record("unreadable terrain packet", std::to_string(id));
        } else if (id == 0xae) {
            if (auto data = readSubChunk(body)) {
                if (data->dim != static_cast<int>(*dim_)) return;
                for (const auto& e : data->entries) {
                    scheduler_.noteAnswered(data->x + e.dx, data->z + e.dz, data->y + e.dy - dimensionInfo(*dim_).minSection, e.result);
                    if (e.blob) wantBlob(*e.blob);
                }
                worker_.post(ReplayWorker::Terrain{std::move(*data)});
            } else worker_.issues()->record("unreadable terrain packet", std::to_string(id));
        } else if (id == 0x79) {
            if (auto data = readPublisher(body)) {
                scheduler_.forgetOutside(data->x >> 4, data->z >> 4, static_cast<int>((data->radius + 15) / 16) + 2);
                worker_.post(ReplayWorker::Terrain{std::move(*data)});
            } else worker_.issues()->record("unreadable terrain packet", std::to_string(id));
        } else if (id == 0x15) {
            if (auto data = readUpdateBlock(body)) worker_.post(ReplayWorker::Terrain{std::move(*data)});
            else worker_.issues()->record("unreadable terrain packet", "UpdateBlock");
        } else if (id == 0xac) {
            if (auto data = readUpdateSubChunkBlocks(body)) worker_.post(ReplayWorker::Terrain{std::move(*data)});
            else worker_.issues()->record("unreadable terrain packet", "UpdateSubChunkBlocks");
        }
    }
    if (!bedrock::wanted(id, false)) return;
    bool nothing = false;
    auto packet = bedrock::parse(id, body, false, &nothing);
    if (nothing) return;
    if (!packet) { worker_.issues()->record("unreadable packet", std::to_string(id)); return; }
    if (auto* registry = std::get_if<bedrock::ItemRegistry>(&*packet)) {
        jeworld::setBedrockItemNames(registry->items);
    }
    if (auto* change = std::get_if<bedrock::ChangeDimension>(&*packet)) {
        dimension(change->dimension);
        if (stopped_) return;
    }
    if (auto* time = std::get_if<bedrock::SetTime>(&*packet)) {
        time_ = time->time;
        timeAt_ = now_;
        hasTime_ = true;
    }
    auto slotIndex = [](std::uint32_t window, std::uint32_t slot) -> int {
        if (window == 0 && slot < 36) return static_cast<int>(slot);
        if (window == 120 && slot < 4) return 36 + static_cast<int>(slot);
        if (window == 119 && slot == 0) return 40;
        return -1;
    };
    if (auto* content = std::get_if<bedrock::InventoryContent>(&*packet)) {
        for (std::size_t i = 0; i < content->items.size(); ++i) {
            int s = slotIndex(content->window, static_cast<std::uint32_t>(i));
            if (s >= 0) slots_[s] = content->items[i];
        }
        inventory();
    } else if (auto* slot = std::get_if<bedrock::InventorySlot>(&*packet)) {
        int s = slotIndex(slot->window, slot->slot);
        if (s >= 0) {
            slots_[s] = slot->item;
            inventory();
        }
    } else if (auto* bar = std::get_if<bedrock::PlayerHotBar>(&*packet); bar && bar->select && bar->window == 0 && bar->selected < 9) {
        selected_ = static_cast<int>(bar->selected);
        inventory();
    } else if (auto* equip = std::get_if<bedrock::MobEquipment>(&*packet); equip && runtime_ == equip->runtimeId && equip->window == 0 && equip->hotBarSlot < 9) {
        selected_ = equip->hotBarSlot;
        slots_[selected_] = equip->item;
        inventory();
    }
    world_.apply({false, *packet});
    if (started_) worker_.post(ReplayWorker::BedrockPackets{{{false, std::move(*packet)}}});
}
void BotCapture::tick(std::uint64_t now, const PlayerPosition& feet, std::int32_t cx, std::int32_t cz)
{
    now_ = now;
    if (!started_ || stopped_ || !worker_.accepting()) return;
    if (!clockSet_) {
        spawned_ = lastChunk_ = lastTick_ = lastView_ = lastTime_ = now;
        clockSet_ = true;
    }
    scheduler_.setCenter(cx, cz);
    for (const auto& r : scheduler_.take(now)) {
        std::vector<std::array<std::int8_t, 3>> offsets;
        for (int i = 0; i < r.sections; ++i) offsets.push_back({0, static_cast<std::int8_t>(i), 0});
        if (!sender_.subChunks || !sender_.subChunks(static_cast<int>(*dim_), r.x, dimensionInfo(*dim_).minSection, r.z, offsets))
            worker_.issues()->record("section request failed", std::to_string(r.x) + "," + std::to_string(r.z), r.sections);
    }
    worker_.issues()->record("missing section", "no server answer", scheduler_.takeMissing());
    if (sender_.blobStatus) {
        std::vector<std::uint64_t> misses;
        constexpr int kMaxBlobAsks = 5;
        std::erase_if(misses_, [&](const auto& m) {
            const bool expired = m.second.attempts >= kMaxBlobAsks && now - m.second.at >= 1000;
            if (expired) worker_.issues()->record("missing blob", std::to_string(m.first));
            return expired;
        });
        for (const auto& [hash, miss] : misses_)
            if (!miss.attempts || now - miss.at >= 1000) misses.push_back(hash);
        constexpr std::size_t batch = 2047;
        for (std::size_t at = 0; at < misses.size(); at += batch) {
            auto part = std::span(misses).subspan(at, std::min(batch, misses.size() - at));
            if (sender_.blobStatus(part, {}))
                for (auto h : part) {
                    auto& miss = misses_[h];
                    miss.at = now;
                    ++miss.attempts;
                }
        }
        std::size_t sent = 0;
        while (sent < hits_.size()) {
            const auto n = std::min(batch, hits_.size() - sent);
            if (!sender_.blobStatus({}, std::span(hits_).subspan(sent, n))) break;
            sent += n;
        }
        hits_.erase(hits_.begin(), hits_.begin() + sent);
    }
    if (!initial_ && ((now - lastChunk_ >= 2000 && scheduler_.pending() == 0) || now - spawned_ >= 15000)) {
        worker_.post(ReplayWorker::Player{feet});
        worker_.post(ReplayWorker::InitialDone{});
        initial_ = true;
        lastTick_ = now;
        notices_.push_back(modtext::Text{"tsukuyomi.chat.botReplay.replayReadChunksRecording",
            "Replay: %s: read %s chunks; recording", {std::string(name_), std::to_string(chunks_.size())}});
    }
    if (hasTime_ && now - lastTime_ >= 1000) {
        worker_.post(ReplayWorker::Time{static_cast<std::uint64_t>(static_cast<std::int64_t>(time_) + (now - timeAt_) / 50)});
        lastTime_ = now;
    }
    if (now - lastView_ >= 200) lastTick_ = now;
    lastView_ = now;
    if (initial_)
        for (unsigned sent = 0; now - lastTick_ >= 50 && sent < 20; ++sent) {
            worker_.post(ReplayWorker::Player{feet});
            worker_.post(ReplayWorker::Tick{});
            lastTick_ += 50;
        }
}
void BotCapture::stop(bool save)
{
    if (stopped_) return;
    stopped_ = true;
    worker_.post(ReplayWorker::Stop{save});
}
std::vector<modtext::Text> BotCapture::takeNotices()
{
    return std::exchange(notices_, {});
}
}
