#include "replay/BedrockTerrain.h"
#include "bot/GameReplayCodec.h"
#include "replay/JeTables.h"
#include "replay/JeWorldTables.h"
#include <algorithm>
#include <bit>
#include <cstring>

namespace tsukuyomi::replay {
namespace {
struct Reader {
    std::span<const std::uint8_t> bytes;
    std::size_t at = 0;
    bool ok = true;
    std::size_t left() const { return bytes.size() - at; }
    auto take(std::size_t n)
    {
        if (n > left()) {
            ok = false;
            return bytes.first(0);
        }
        auto s = bytes.subspan(at, n);
        at += n;
        return s;
    }
    std::uint8_t u8()
    {
        auto s = take(1);
        return s.empty() ? 0 : s[0];
    }
    template <class T> T fixed()
    {
        T v{};
        auto s = take(sizeof(T));
        if (!s.empty()) std::memcpy(&v, s.data(), sizeof(T));
        return v;
    }
    std::uint64_t vu(unsigned bits = 32)
    {
        std::uint64_t v = 0;
        for (unsigned s = 0; s < bits; s += 7) {
            auto b = u8();
            if (!ok || (s + 7 > bits && (b & 127u) >= (1u << (bits - s)))) {
                ok = false;
                return 0;
            }
            v |= std::uint64_t(b & 127u) << s;
            if (!(b & 128)) return v;
        }
        ok = false;
        return 0;
    }
    int vi()
    {
        auto n = static_cast<std::uint32_t>(vu());
        return std::bit_cast<std::int32_t>((n >> 1) ^ (0u - (n & 1)));
    }

};
bool storage(Reader& r, std::array<std::uint32_t, 4096>& out, bool biome = false, const std::array<std::uint32_t, 4096>* previous = nullptr)
{
    const auto head = r.u8();
    if (head == 255) {
        if (!biome || !previous) return false;
        out = *previous;
        return r.ok;
    }
    const unsigned bits = head >> 1;
    if (bits > 16) return false;
    if (!bits) {
        out.fill(static_cast<std::uint32_t>(r.vi()));
        return r.ok;
    }
    const unsigned per = 32 / bits, count = (4096 + per - 1) / per;
    std::vector<std::uint32_t> words;
    words.reserve(count);
    for (unsigned i = 0; i < count; ++i) words.push_back(r.fixed<std::uint32_t>());
    const int n = r.vi();
    if (!r.ok || n <= 0 || n > (1 << bits) || static_cast<std::size_t>(n) > r.left()) return false;
    std::vector<std::uint32_t> palette;
    palette.reserve(n);
    for (int i = 0; i < n; ++i) palette.push_back(static_cast<std::uint32_t>(r.vi()));
    if (!r.ok) return false;
    for (unsigned i = 0; i < 4096; ++i) {
        const unsigned index = (words[i / per] >> ((i % per) * bits)) & ((1u << bits) - 1);
        if (index >= palette.size()) return false;
        out[i] = palette[index];
    }
    return true;
}
std::optional<DecodedSection> decode(Reader& r, bool actors)
{
    DecodedSection out;
    const auto version = r.u8(), layers = r.u8();
    if (version != 8 && version != 9 && version != 10) return std::nullopt;
    if (version == 9) r.u8();
    if (layers > 2 || (version == 10 && layers != 0)) return std::nullopt;
    out.hasBase = layers != 0;
    if (out.hasBase && !storage(r, out.base)) return std::nullopt;
    if (layers > 1) {
        out.extra.emplace();
        if (!storage(r, *out.extra)) return std::nullopt;
    }
    if (actors) {
        auto data = readBlockActors(r.bytes.subspan(r.at));
        if (!data) return std::nullopt;
        out.actors = std::move(*data);
        r.at = r.bytes.size();
    }
    if (!r.ok) return std::nullopt;
    return out;
}
}
int bedrockSectionCount(Dimension dim)
{
    return dim == Dimension::Nether ? 128 / 16 : dimensionInfo(dim).sections;
}
std::optional<LevelChunkData> readLevelChunk(std::span<const std::uint8_t> body)
{
    return bot::gamereplay::readLevelChunk(body);
}
std::optional<SubChunkData> readSubChunk(std::span<const std::uint8_t> body)
{
    return bot::gamereplay::readSubChunk(body);
}
std::optional<std::vector<TerrainBlob>> readBlobs(std::span<const std::uint8_t> body)
{
    return bot::gamereplay::readBlobs(body);
}
std::optional<TerrainUpdate> readUpdateBlock(std::span<const std::uint8_t> body)
{
    return bot::gamereplay::readUpdateBlock(body);
}
std::optional<std::vector<TerrainUpdate>> readUpdateSubChunkBlocks(std::span<const std::uint8_t> body)
{
    return bot::gamereplay::readUpdateSubChunkBlocks(body);
}
std::optional<PublisherData> readPublisher(std::span<const std::uint8_t> body)
{
    return bot::gamereplay::readPublisher(body);
}
std::optional<std::vector<bedrock::BlockActorData>> readBlockActors(std::span<const std::uint8_t> payload)
{
    std::vector<bedrock::BlockActorData> out;
    while (!payload.empty()) {
        std::size_t used = 0;
        auto nbt = bedrock::readNetworkNbt(payload, used);
        if (!nbt || !used) return std::nullopt;
        const auto *x = nbt->find("x"), *y = nbt->find("y"), *z = nbt->find("z");
        if (x && y && z) out.push_back({{static_cast<int>(x->integer), static_cast<int>(y->integer), static_cast<int>(z->integer)}, std::move(*nbt)});
        payload = payload.subspan(used);
    }
    return out;
}
std::optional<DecodedSection> decodeSection(std::span<const std::uint8_t> payload, std::size_t* consumed)
{
    Reader r{payload};
    auto out = decode(r, consumed == nullptr);
    if (consumed) *consumed = r.at;
    return out;
}
void TerrainStore::reset(Dimension dim)
{
    dim_ = dim;
    columns_.clear();
    blobs_.clear();
    changes_.clear();
    actors_.clear();
}
void TerrainStore::forgetBlobs()
{
    blobs_.clear();
}
TerrainStore::Stored& TerrainStore::ensure(int x, int z)
{
    auto [it, inserted] = columns_.try_emplace({x, z});
    auto& c = it->second;
    if (inserted) {
        c.column = {dim_, x, z, {}};
        c.column.sections.resize(dimensionInfo(dim_).sections);
        for (auto& s : c.column.sections) s.biomes.fill(static_cast<std::uint16_t>(dimensionInfo(dim_).biome));
    }
    return c;
}
std::uint16_t TerrainStore::intern(std::uint32_t hash)
{
    const auto it = dictionary_.find(hash);
    if (it != dictionary_.end()) return it->second;
    const int state = jeworld::blockStateOfHash(hash);
    if (state < 0) {
        ++unknown_;
        if (issues_) issues_->record("unknown block hash", std::to_string(hash));
    }
    const auto index = static_cast<std::uint16_t>(states_.size());
    states_.push_back(static_cast<std::uint16_t>(state < 0 ? 1 : state));
    dictionary_[hash] = index;
    return index;
}
std::uint16_t TerrainStore::compose(std::uint16_t base, std::uint16_t extra) const
{
    auto state = states_[base];
    const auto water = states_[extra];
    if (jetables::stateFlags(water) & 2) {
        if (jetables::stateFlags(state) & 1) return water;
        const int wet = jetables::waterlogged(state);
        if (wet >= 0) state = static_cast<std::uint16_t>(wet);
    }
    return state;
}
void TerrainStore::section(Stored& c, int y, const DecodedSection& d)
{
    const int index = y - dimensionInfo(dim_).minSection;
    if (index < 0 || index >= static_cast<int>(c.column.sections.size())) return;
    auto& l = c.layers[y];
    auto& blocks = c.column.sections[index].blocks;
    blocks.resize(4096);
    for (int x = 0; x < 16; ++x)
        for (int z = 0; z < 16; ++z)
            for (int by = 0; by < 16; ++by) {
                const int be = (x << 8) | (z << 4) | by, je = (by << 8) | (z << 4) | x;
                l.base[je] = d.hasBase ? intern(d.base[be]) : 0;
                l.extra[je] = d.extra ? intern((*d.extra)[be]) : 0;
                blocks[je] = compose(l.base[je], l.extra[je]);
            }
    actors_.insert(actors_.end(), d.actors.begin(), d.actors.end());
    c.waiting.erase(y);
    c.changed = true;
}
bool TerrainStore::biomes(Stored& c, std::span<const std::uint8_t> bytes, std::size_t& consumed)
{
    Reader r{bytes};
    std::array<std::uint32_t, 4096> prev{};
    bool hasPrev = false;
    auto sections = c.column.sections;
    for (int sectionIndex = 0; sectionIndex < bedrockSectionCount(dim_); ++sectionIndex) {
        auto& s = sections[sectionIndex];
        std::array<std::uint32_t, 4096> values{};
        if (!storage(r, values, true, hasPrev ? &prev : nullptr)) return false;
        for (int y = 0; y < 4; ++y)
            for (int z = 0; z < 4; ++z)
                for (int x = 0; x < 4; ++x) {
                    const int biome = jetables::biomeOfNumeric(static_cast<int>(values[(x * 4 << 8) | (z * 4 << 4) | (y * 4)]));
                    if (biome < 0 && issues_) issues_->record("unknown biome", std::to_string(values[(x * 4 << 8) | (z * 4 << 4) | (y * 4)]));
                    s.biomes[(y << 4) | (z << 2) | x] = static_cast<std::uint16_t>(biome < 0 ? dimensionInfo(dim_).biome : biome);
                }
        prev = values;
        hasPrev = true;
    }
    if (!r.ok) return false;
    c.column.sections = std::move(sections);
    consumed = r.at;
    c.changed = true;
    return true;
}
bool TerrainStore::applyLevelChunk(const LevelChunkData& d, std::uint64_t now)
{
    if (d.dim != static_cast<int>(dim_) || d.count > static_cast<unsigned>(bedrockSectionCount(dim_))) return false;
    auto& c = ensure(d.x, d.z);
    c.listed = true;
    c.expired = false;
    c.since = now;
    c.waiting.clear();
    c.sectionBlobs.clear();
    c.biomeBlob.reset();
    c.notFound.clear();
    const int count = d.count ? static_cast<int>(d.count) : std::clamp(d.limit.value_or(bedrockSectionCount(dim_)), 0, bedrockSectionCount(dim_));
    for (int i = 0; i < count; ++i) c.waiting.insert(dimensionInfo(dim_).minSection + i);
    for (int i = count; i < dimensionInfo(dim_).sections; ++i) {
        c.column.sections[i].blocks.clear();
        c.layers.erase(dimensionInfo(dim_).minSection + i);
    }
    Reader r{d.payload};
    if (d.cache) {
        const std::size_t needed = (d.count ? d.count : 0) + 1;
        if (d.blobs.size() != needed) return false;
        for (std::uint32_t i = 0; i < d.count; ++i) c.sectionBlobs[dimensionInfo(dim_).minSection + static_cast<int>(i)] = d.blobs[i];
        c.biomeBlob = d.blobs.back();
        resolve(c);
    } else {
        for (std::uint32_t i = 0; i < d.count; ++i) {
            auto s = decode(r, false);
            if (!s) return false;
            section(c, dimensionInfo(dim_).minSection + static_cast<int>(i), *s);
        }
        std::size_t used = 0;
        if (!biomes(c, r.bytes.subspan(r.at), used)) return false;
        r.at += used;
    }
    const auto borders = r.u8();
    if (borders) return false;
    auto actors = readBlockActors(r.bytes.subspan(r.at));
    if (!r.ok || !actors) return false;
    actors_.insert(actors_.end(), actors->begin(), actors->end());
    c.changed = true;
    return true;
}
bool TerrainStore::applySubChunk(const SubChunkData& d)
{
    if (d.dim != static_cast<int>(dim_)) return false;
    bool ok = true;
    for (const auto& e : d.entries) {
        auto& c = ensure(d.x + e.dx, d.z + e.dz);
        const int y = d.y + e.dy;
        if (e.result == 6 || e.result == 3 || e.result == 5 || (e.result == 2 && ++c.notFound[y] >= 3)) {
            const int index = y - dimensionInfo(dim_).minSection;
            if (index >= 0 && index < static_cast<int>(c.column.sections.size())) {
                c.column.sections[index].blocks.clear();
                c.layers.erase(y);
                c.changed = true;
            }
            if (e.result != 6 && issues_) issues_->record("missing section", std::to_string(c.column.cx) + "," + std::to_string(y) + "," + std::to_string(c.column.cz));
            c.waiting.erase(y);
            c.sectionBlobs.erase(y);
            continue;
        }
        if (e.result != 1) continue;
        if (d.cache && e.blob) {
            c.sectionBlobs[y] = *e.blob;
            if (!e.payload.empty()) {
                auto actors = decodeSection(e.payload);
                if (actors)
                    actors_.insert(actors_.end(), actors->actors.begin(), actors->actors.end());
                else
                    ok = false;
            }
            resolve(c);
        } else {
            auto s = decodeSection(e.payload);
            if (s)
                section(c, y, *s);
            else
                ok = false;
        }
    }
    return ok;
}
void TerrainStore::resolve(Stored& c)
{
    if (c.biomeBlob) {
        auto it = blobs_.find(*c.biomeBlob);
        if (it != blobs_.end()) {
            std::size_t used = 0;
            if (biomes(c, it->second, used) && used == it->second.size()) c.biomeBlob.reset();
        }
    }
    for (auto it = c.sectionBlobs.begin(); it != c.sectionBlobs.end();) {
        const auto b = blobs_.find(it->second);
        if (b == blobs_.end()) {
            ++it;
            continue;
        }
        auto decoded = decodeSection(b->second);
        if (decoded) {
            section(c, it->first, *decoded);
            it = c.sectionBlobs.erase(it);
        } else
            ++it;
    }
}
void TerrainStore::applyBlobs(std::span<const TerrainBlob> blobs)
{
    for (const auto& b : blobs) blobs_[b.hash] = Bytes(b.bytes.begin(), b.bytes.end());
    for (auto& [key, c] : columns_) {
        (void)key;
        resolve(c);
    }
}
void TerrainStore::applyUpdateBlock(const TerrainUpdate& d)
{
    const int index = (d.y >> 4) - dimensionInfo(dim_).minSection;
    if (index < 0 || index >= dimensionInfo(dim_).sections || d.layer > 1) return;
    auto& c = ensure(d.x >> 4, d.z >> 4);
    auto& l = c.layers[d.y >> 4];
    const int je = ((d.y & 15) << 8) | ((d.z & 15) << 4) | (d.x & 15);
    (d.layer ? l.extra : l.base)[je] = intern(d.runtime);
    auto& b = c.column.sections[index].blocks;
    if (b.empty()) b.resize(4096);
    b[je] = compose(l.base[je], l.extra[je]);
    if (!ready(d.x >> 4, d.z >> 4)) c.changed = true;
    changes_.push_back({d.x, d.y, d.z, b[je]});
}
void TerrainStore::forgetOutside(int x, int z, int radius)
{
    std::erase_if(columns_, [&](const auto& p) {
        const auto dx = std::int64_t(p.first.first) - x, dz = std::int64_t(p.first.second) - z;
        return dx * dx + dz * dz > std::int64_t(radius) * radius;
    });
}
const Column* TerrainStore::column(int x, int z) const
{
    auto it = columns_.find({x, z});
    return it == columns_.end() ? nullptr : &it->second.column;
}
bool TerrainStore::ready(int x, int z) const
{
    auto it = columns_.find({x, z});
    return it != columns_.end() && it->second.listed && (it->second.expired || (it->second.waiting.empty() && !it->second.biomeBlob));
}
std::vector<Column> TerrainStore::takeColumns(std::uint64_t now, bool expire)
{
    std::vector<Column> out;
    for (auto& [key, c] : columns_) {
        if (expire && c.listed && !c.expired && now >= c.since && now - c.since >= 5000) {
            c.expired = true;
            if (issues_) issues_->record("missing terrain", std::to_string(key.first) + "," + std::to_string(key.second), c.waiting.size() + (c.biomeBlob ? 1 : 0));
        }
        if (c.changed && ready(key.first, key.second)) {
            out.push_back(c.column);
            c.changed = false;
        }
    }
    return out;
}
std::vector<BlockChange> TerrainStore::takeChanges()
{
    auto out = std::move(changes_);
    changes_.clear();
    return out;
}
std::vector<bedrock::BlockActorData> TerrainStore::takeActors()
{
    auto out = std::move(actors_);
    actors_.clear();
    return out;
}
}
