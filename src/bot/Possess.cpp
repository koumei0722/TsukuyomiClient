#include "Possess.h"
#include "GameCodec.h"
#include <algorithm>

namespace tsukuyomi::bot::possess {
std::optional<AuthInputHead> readAuthInputHead(protocol::Bytes body)
{
    return gamecodec::readAuthInputHead(body);
}
std::optional<StartGameHead> readStartGameHead(protocol::Bytes body)
{
    return gamecodec::readStartGameHead(body);
}
namespace {
std::optional<std::int64_t> firstUnique(protocol::Bytes body) { return gamecodec::readRemovedActor(body); }
std::string text(protocol::Bytes body) { return {reinterpret_cast<const char*>(body.data()), body.size()}; }
}
bool StateKeeper::wants(std::uint16_t id)
{
    switch (id) {
    case 0x0c: case 0x0d: case 0x0e: case 0x0f: case 0x16: case 0x3a: case 0x3f: case 0x79:
        return true;
    default:
        return false;
    }
}
void StateKeeper::reset()
{
    entities_.clear(); runtimeToUnique_.clear(); listed_.clear(); chunks_.clear();
}
void StateKeeper::observe(std::uint16_t id, protocol::Bytes body)
{
    switch (id) {
    case 0x0c: case 0x0d: case 0x0f: case 0x16: {
        const auto actor = gamecodec::readActorIdentity(id, body);
        if (!actor || actor->runtime == selfRuntime_) return;
        auto& entity = entities_[actor->unique];
        runtimeToUnique_.erase(entity.runtimeId);
        entity = Entity{};
        entity.runtimeId = actor->runtime; entity.spawnId = id; entity.spawn = text(body);
        entity.uuid = actor->uuid; entity.name = actor->name;
        runtimeToUnique_[actor->runtime] = actor->unique;
        return;
    }
    case 0x0e: {
        const auto unique = firstUnique(body);
        if (!unique) return;
        const auto found = entities_.find(*unique);
        if (found != entities_.end()) { runtimeToUnique_.erase(found->second.runtimeId); entities_.erase(found); }
        return;
    }
    case 0x3a: {
        const auto position = gamecodec::readChunkPosition(body);
        if (!position || !position->dimension) return;
        const auto key = std::tuple{*position->dimension, position->x, position->z};
        if (chunks_.size() >= 4096 && !chunks_.count(key)) return;
        chunks_[key] = text(body);
        return;
    }
    case 0x79: {
        const auto publisher = gamecodec::readPublisher(body);
        if (!publisher || publisher->radius < 16) return;
        dropChunksOutside(publisher->x >> 4, publisher->z >> 4,
            static_cast<std::int32_t>((std::min)(publisher->radius, 4096u) / 16) + kChunkMargin);
        return;
    }
    case 0x3f:
        if (const auto rows = gamecodec::readListedIdentities(body)) {
            for (const auto& row : *rows) {
                if (row.add) listed_[row.unique] = row.uuid;
                else std::erase_if(listed_, [&](const auto& entry) { return entry.second == row.uuid; });
            }
        }
        return;
    default:
        return;
    }
}
void StateKeeper::dropChunksOutside(std::int32_t chunkX, std::int32_t chunkZ, std::int32_t radius)
{
    const std::int64_t limit = std::int64_t{radius} * radius;
    std::erase_if(chunks_, [&](const auto& entry) {
        const std::int64_t dx = std::int64_t{std::get<1>(entry.first)} - chunkX, dz = std::int64_t{std::get<2>(entry.first)} - chunkZ;
        return dx * dx + dz * dz > limit;
    });
}
std::vector<std::string> StateKeeper::chunksNear(std::int32_t chunkX, std::int32_t chunkZ, std::int32_t dimension, std::int32_t radius) const
{
    std::vector<std::pair<std::int64_t, const std::string*>> near;
    for (const auto& [key, body] : chunks_) {
        const auto& [dim, x, z] = key;
        const std::int64_t dx = x - chunkX, dz = z - chunkZ;
        if (dim != dimension || dx * dx + dz * dz > static_cast<std::int64_t>(radius) * radius) continue;
        near.emplace_back(dx * dx + dz * dz, &body);
    }
    std::stable_sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::string> out;
    out.reserve(near.size());
    for (const auto& [distance, body] : near) out.push_back(*body);
    return out;
}
std::optional<Uuid> StateKeeper::listedUuid(std::int64_t uniqueId) const
{
    if (const auto it = listed_.find(uniqueId); it != listed_.end()) return it->second;
    return std::nullopt;
}
std::optional<Uuid> StateKeeper::playerUuid(std::uint64_t runtimeId) const
{
    const auto found = runtimeToUnique_.find(runtimeId);
    if (found == runtimeToUnique_.end()) return std::nullopt;
    const auto entity = entities_.find(found->second);
    if (entity == entities_.end() || entity->second.spawnId != 0x0c) return std::nullopt;
    return entity->second.uuid;
}
std::optional<std::string> StateKeeper::playerName(std::uint64_t runtimeId) const
{
    const auto found = runtimeToUnique_.find(runtimeId);
    if (found == runtimeToUnique_.end()) return std::nullopt;
    const auto entity = entities_.find(found->second);
    if (entity == entities_.end() || entity->second.spawnId != 0x0c) return std::nullopt;
    return entity->second.name;
}
}
