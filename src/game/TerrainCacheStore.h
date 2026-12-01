#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tsukuyomi::terraincache {
struct BlockPosKey {
    int x = 0, y = 0, z = 0;
    auto operator<=>(const BlockPosKey&) const = default;
};
struct StoredColumn {
    int minSectionY = 0;
    std::vector<std::string> sections;
    std::string biomes;
    std::map<BlockPosKey, std::string> actors;
    bool operator==(const StoredColumn&) const = default;
};
enum class SectionState { Keep, Air, Blocks };
struct CapturedSection {
    SectionState state = SectionState::Keep;
    std::array<std::uint32_t, 4096> base{};
    std::vector<std::uint32_t> extra;
};
struct CapturedColumn {
    int minSectionY = 0;
    std::uint32_t airId = 0;
    std::vector<CapturedSection> sections;
    std::vector<std::array<std::uint16_t, 64>> biomes;
};
StoredColumn mergeColumn(const StoredColumn* previous, const CapturedColumn& captured);
std::string serialize(const StoredColumn& column);
std::optional<StoredColumn> deserialize(std::string_view bytes);

class RegionFile {
public:
    bool open(const std::filesystem::path& path);
    bool save(unsigned index, std::string_view bytes);
    std::optional<std::string> load(unsigned index);
    bool contains(unsigned index) const;
    bool compact();
private:
    struct Entry { std::uint64_t offset = 0; std::uint32_t length = 0; };
    static constexpr std::uint64_t headerSize = 1024 * 16;
    std::filesystem::path path_;
    std::fstream file_;
    std::array<Entry, 1024> table_{};
    std::uint64_t size_ = 0;
    bool valid(const Entry& e) const;
    void writeEntry(unsigned index, const Entry& entry);
};
class TerrainStore {
public:
    bool open(const std::filesystem::path& root);
    bool save(int dim, int x, int z, const StoredColumn& column);
    std::optional<StoredColumn> load(int dim, int x, int z);
    std::vector<std::pair<int, int>> list(int dim);
private:
    struct OpenRegion { std::filesystem::path path; RegionFile file; };
    std::filesystem::path root_;
    std::list<OpenRegion> regions_;
    RegionFile* region(int dim, int x, int z, bool create);
    static unsigned index(int x, int z);
};
}
