#include "game/TerrainCacheStore.h"
#include "game/TerrainCacheCodec.h"
#include "game/Deflate.h"
#include "game/Inflate.h"
#include <algorithm>
#include <cstdio>
#include <string_view>
#include <bit>
#include <limits>

namespace tsukuyomi::terraincache {
namespace {
constexpr std::size_t maxColumn = 32 * 1024 * 1024;
void fixed(std::string& out, std::uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; ++i) out.push_back(static_cast<char>(v >> (8 * i)));
}
void string(std::string& out, std::string_view s) { fixed(out, s.size(), 4); out += s; }
struct Reader {
    std::string_view in;
    std::size_t at = 0;
    bool ok = true;
    std::uint64_t fixed(unsigned n) {
        if (n > in.size() - at) { ok = false; return 0; }
        std::uint64_t v = 0;
        for (unsigned i = 0; i < n; ++i) v |= static_cast<std::uint64_t>(static_cast<unsigned char>(in[at++])) << (8 * i);
        return v;
    }
    int integer() { return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(fixed(4))); }
    std::string string() {
        const auto n = fixed(4);
        if (!ok || n > in.size() - at) { ok = false; return {}; }
        auto s = std::string(in.substr(at, static_cast<std::size_t>(n))); at += static_cast<std::size_t>(n); return s;
    }
};
}
StoredColumn mergeColumn(const StoredColumn* previous, const CapturedColumn& c)
{
    StoredColumn out;
    out.minSectionY = c.minSectionY;
    out.sections.resize(c.sections.size());
    if (previous) out.actors = previous->actors;
    std::array<std::uint32_t, 4096> air; air.fill(c.airId);
    for (std::size_t i = 0; i < c.sections.size(); ++i) {
        const auto& s = c.sections[i];
        const int y = c.minSectionY + static_cast<int>(i);
        if (s.state == SectionState::Keep) {
            const int old = previous ? y - previous->minSectionY : -1;
            if (old >= 0 && static_cast<std::size_t>(old) < previous->sections.size()) out.sections[i] = previous->sections[old];
        } else out.sections[i] = encodeSection(y, s.state == SectionState::Air ? std::span<const std::uint32_t>(air) : s.base, s.extra);
    }
    out.biomes = c.biomes.empty() && previous ? previous->biomes : encodeBiomes(c.biomes);
    return out;
}
std::string serialize(const StoredColumn& c)
{
    std::string out(1, 1);
    fixed(out, static_cast<std::uint32_t>(c.minSectionY), 4); fixed(out, c.sections.size(), 4);
    for (const auto& s : c.sections) string(out, s);
    string(out, c.biomes); fixed(out, c.actors.size(), 4);
    for (const auto& [p, nbt] : c.actors) {
        fixed(out, static_cast<std::uint32_t>(p.x), 4); fixed(out, static_cast<std::uint32_t>(p.y), 4); fixed(out, static_cast<std::uint32_t>(p.z), 4);
        string(out, nbt);
    }
    return out;
}
std::optional<StoredColumn> deserialize(std::string_view bytes)
{
    if (bytes.size() > maxColumn) return std::nullopt;
    Reader r{bytes};
    if (r.fixed(1) != 1 || !r.ok) return std::nullopt;
    StoredColumn c; c.minSectionY = r.integer();
    const auto count = r.fixed(4);
    if (!r.ok || count > 256 || c.minSectionY < -128 || c.minSectionY > 127 || count > static_cast<std::uint64_t>(128 - c.minSectionY)) return std::nullopt;
    for (std::uint64_t i = 0; i < count && r.ok; ++i) c.sections.push_back(r.string());
    c.biomes = r.string();
    const auto actors = r.fixed(4);
    if (!r.ok || actors > (bytes.size() - r.at) / 16) return std::nullopt;
    for (std::uint64_t i = 0; i < actors && r.ok; ++i) {
        BlockPosKey p; p.x = r.integer(); p.y = r.integer(); p.z = r.integer();
        auto raw = r.string();
        if (raw.empty() || !c.actors.emplace(p, std::move(raw)).second) return std::nullopt;
    }
    if (!r.ok || r.at != bytes.size()) return std::nullopt;
    return c;
}
bool RegionFile::valid(const Entry& e) const { return e.length && e.length <= maxColumn && e.offset >= headerSize && e.offset <= size_ && e.length <= size_ - e.offset; }
bool RegionFile::open(const std::filesystem::path& path)
{
    file_.close(); file_.clear(); table_ = {}; path_ = path;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream create(path, std::ios::binary); std::string zeros(headerSize, 0); create.write(zeros.data(), zeros.size());
        if (!create) return false;
    }
    size_ = std::filesystem::file_size(path, ec);
    if (ec || size_ < headerSize) return false;
    file_.open(path, std::ios::binary | std::ios::in | std::ios::out);
    std::string header(headerSize, 0); file_.read(header.data(), header.size());
    if (!file_) return false;
    Reader r{header};
    for (auto& e : table_) { e.offset = r.fixed(8); e.length = static_cast<std::uint32_t>(r.fixed(4)); r.fixed(4); if (!valid(e)) e = {}; }
    return true;
}
void RegionFile::writeEntry(unsigned i, const Entry& e)
{
    std::string bytes; fixed(bytes, e.offset, 8); fixed(bytes, e.length, 4); fixed(bytes, 0, 4);
    file_.seekp(static_cast<std::streamoff>(i) * 16); file_.write(bytes.data(), bytes.size()); file_.flush();
}
bool RegionFile::contains(unsigned i) const { return i < table_.size() && valid(table_[i]); }
std::optional<std::string> RegionFile::load(unsigned i)
{
    if (!contains(i)) return std::nullopt;
    const auto e = table_[i]; std::string bytes(e.length, 0);
    file_.clear(); file_.seekg(static_cast<std::streamoff>(e.offset)); file_.read(bytes.data(), bytes.size());
    if (!file_) return std::nullopt;
    return bytes;
}
bool RegionFile::save(unsigned i, std::string_view bytes)
{
    if (i >= table_.size() || bytes.empty() || bytes.size() > maxColumn || !file_.is_open()) return false;
    file_.clear(); file_.seekp(0, std::ios::end);
    const auto position = file_.tellp(); if (position < 0) return false;
    const Entry e{static_cast<std::uint64_t>(position), static_cast<std::uint32_t>(bytes.size())};
    file_.write(bytes.data(), bytes.size()); file_.flush();
    if (!file_) return false;
    size_ = e.offset + e.length;
    writeEntry(i, e); if (!file_) return false;
    table_[i] = e;
    std::uint64_t live = 0; for (const auto& entry : table_) if (valid(entry)) live += entry.length;
    const auto body = size_ - headerSize, waste = body - live;
    if (waste > 1024 * 1024 && waste >= (body + 1) / 2) return compact();
    return true;
}
bool RegionFile::compact()
{
    auto temp = path_; temp += L".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    std::string zeros(headerSize, 0); out.write(zeros.data(), zeros.size());
    std::array<Entry, 1024> next{};
    std::uint64_t offset = headerSize;
    for (unsigned i = 0; i < table_.size(); ++i) if (contains(i)) {
        auto bytes = load(i); if (!bytes) return false;
        out.write(bytes->data(), bytes->size()); next[i] = {offset, static_cast<std::uint32_t>(bytes->size())}; offset += bytes->size();
    }
    out.seekp(0);
    for (const auto& e : next) { std::string b; fixed(b, e.offset, 8); fixed(b, e.length, 4); fixed(b, 0, 4); out.write(b.data(), b.size()); }
    out.flush(); if (!out) return false; out.close(); file_.close();
    std::error_code ec;
    std::filesystem::rename(temp, path_, ec);
    const auto path = path_;
    const bool reopened = open(path);
    return !ec && reopened;
}
bool TerrainStore::open(const std::filesystem::path& root)
{
    regions_.clear(); root_ = root;
    if (root.empty()) return false;
    std::error_code ec; std::filesystem::create_directories(root, ec); return !ec;
}
unsigned TerrainStore::index(int x, int z) { return (static_cast<unsigned>(x) & 31) | ((static_cast<unsigned>(z) & 31) << 5); }
RegionFile* TerrainStore::region(int dim, int x, int z, bool create)
{
    if (root_.empty()) return nullptr;
    const auto path = root_ / std::to_string(dim) / ("r." + std::to_string(x >> 5) + "." + std::to_string(z >> 5) + ".bin");
    for (auto it = regions_.begin(); it != regions_.end(); ++it) if (it->path == path) { regions_.splice(regions_.begin(), regions_, it); return &regions_.front().file; }
    std::error_code ec;
    if (!create && !std::filesystem::exists(path, ec)) return nullptr;
    regions_.emplace_front(); auto& r = regions_.front(); r.path = path;
    if (!r.file.open(path)) { regions_.pop_front(); return nullptr; }
    if (regions_.size() > 16) regions_.pop_back();
    return &r.file;
}
bool TerrainStore::save(int dim, int x, int z, const StoredColumn& c)
{
    auto* r = region(dim, x, z, true); if (!r) return false;
    const auto raw = serialize(c); if (raw.size() > maxColumn) return false;
    return r->save(index(x,z), deflate::compress(raw));
}
std::optional<StoredColumn> TerrainStore::load(int dim, int x, int z)
{
    auto* r = region(dim, x, z, false); if (!r) return std::nullopt;
    const auto bytes = r->load(index(x,z)); if (!bytes) return std::nullopt;
    std::vector<char> raw; std::size_t used = 0;
    if (inflate::inflateRaw(bytes->data(), bytes->size(), raw, maxColumn, &used) || used != bytes->size()) return std::nullopt;
    return deserialize({raw.data(), raw.size()});
}
std::vector<std::pair<int, int>> TerrainStore::list(int dim)
{
    std::vector<std::pair<int, int>> out;
    if (root_.empty()) return out;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(root_ / std::to_string(dim), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        int rx = 0, rz = 0; char tail[8] = {};
        if (std::sscanf(name.c_str(), "r.%d.%d.%7s", &rx, &rz, tail) != 3 || std::string_view(tail) != "bin") continue;
        RegionFile file;
        if (!file.open(it->path())) continue;
        for (unsigned i = 0; i < 1024; ++i)
            if (file.contains(i)) out.emplace_back(rx * 32 + static_cast<int>(i & 31), rz * 32 + static_cast<int>(i >> 5));
    }
    return out;
}
}
