#include <stdexcept>
#include "game/WorldEditLogic.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <limits>
#include <tuple>

namespace tsukuyomi::worldedit {
namespace {

struct Direction { int axis, sign; };

Direction components(Dir dir)
{
    switch (dir) {
    case Dir::Up: return {1, 1};
    case Dir::Down: return {1, -1};
    case Dir::North: return {2, -1};
    case Dir::South: return {2, 1};
    case Dir::West: return {0, -1};
    case Dir::East: return {0, 1};
    }
    return {2, 1};
}

std::int32_t coordinate(std::int64_t value)
{
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(value, INT32_MIN, INT32_MAX));
}

void tooManyCommands() { throw std::length_error("too many commands; make the selection smaller"); }

std::vector<Box> tiles(const Box& box, const Placement& step)
{
    std::size_t total = 1;
    for (int axis = 0; axis < 3; ++axis) {
        if (box.hi[axis] < box.lo[axis]) return {};
        const auto parts = static_cast<std::size_t>((std::int64_t(box.hi[axis]) - box.lo[axis]) / step[axis] + 1);
        if (parts > kCommandBudget / total) tooManyCommands();
        total *= parts;
    }
    std::vector<Box> result;
    result.reserve(total);
    for (std::int64_t y = box.lo[1]; y <= box.hi[1]; y += step[1]) {
        for (std::int64_t z = box.lo[2]; z <= box.hi[2]; z += step[2]) {
            for (std::int64_t x = box.lo[0]; x <= box.hi[0]; x += step[0]) {
                Box tile{{coordinate(x), coordinate(y), coordinate(z)}, {}};
                for (int a = 0; a < 3; ++a)
                    tile.hi[a] = coordinate(std::min<std::int64_t>(std::int64_t(tile.lo[a]) + step[a] - 1, box.hi[a]));
                result.push_back(tile);
            }
        }
    }
    return result;
}

bool nameChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
}

bool validName(std::string_view name)
{
    const auto separator = name.find(':');
    const auto part = [](std::string_view s) { return !s.empty() && std::ranges::all_of(s, nameChar); };
    return separator == name.npos ? part(name) : part(name.substr(0, separator)) && part(name.substr(separator + 1));
}

std::optional<std::string_view> stateToken(std::string_view& rest)
{
    const bool quoted = !rest.empty() && rest.front() == '"';
    if (quoted) {
        bool escaped = false;
        for (std::size_t i = 1; i < rest.size(); ++i) {
            const char c = rest[i];
            if (!escaped && c == '"') {
                const auto token = rest.substr(0, i + 1);
                rest.remove_prefix(i + 1);
                return token;
            }
            escaped = !escaped && c == '\\';
        }
        return std::nullopt;
    }
    const auto token = rest.substr(0, rest.find_first_of("=,[]\"\\"));
    if (token.empty()) return std::nullopt;
    rest.remove_prefix(token.size());
    return token;
}

std::string stateArgument(std::string_view token, bool value)
{
    if (token.front() == '"') return std::string(token);
    auto digits = token;
    if (digits.front() == '-' || digits.front() == '+') digits.remove_prefix(1);
    if (value && (token == "true" || token == "false"
        || (!digits.empty() && std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })))) {
        return std::string(token);
    }
    return std::format("\"{}\"", token);
}

std::string boxArgument(const Box& box)
{
    return std::format("{} {} {} {} {} {}", box.lo[0], box.lo[1], box.lo[2], box.hi[0], box.hi[1], box.hi[2]);
}

std::string blockArgument(const BlockSpec& block)
{
    return block.states.empty() ? block.name : std::format("{} {}", block.name, block.states);
}

}

Box normalize(const Point& p1, const Point& p2)
{
    Box box{};
    for (int a = 0; a < 3; ++a) {
        box.lo[a] = std::min(p1[a], p2[a]);
        box.hi[a] = std::max(p1[a], p2[a]);
    }
    return box;
}

Placement size(const Box& box)
{
    return {std::int64_t(box.hi[0]) - box.lo[0] + 1, std::int64_t(box.hi[1]) - box.lo[1] + 1,
            std::int64_t(box.hi[2]) - box.lo[2] + 1};
}

std::uint64_t volume(const Box& box)
{
    std::uint64_t count = 1;
    constexpr auto max = std::numeric_limits<std::uint64_t>::max();
    for (auto length : size(box)) {
        if (length <= 0) return 0;
        const auto n = static_cast<std::uint64_t>(length);
        if (count > max / n) return max;
        count *= n;
    }
    return count;
}

Dir dirFromView(float yaw, float pitch)
{
    if (pitch > 60.0F) return Dir::Down;
    if (pitch < -60.0F) return Dir::Up;
    if (!std::isfinite(yaw)) return Dir::South;
    constexpr Dir directions[]{Dir::South, Dir::West, Dir::North, Dir::East};
    const float turn = std::fmod(yaw, 360.0F);
    return directions[(static_cast<int>(std::floor((turn + 45.0F) / 90.0F)) + 4) % 4];
}

Box expand(Box box, int amount, Dir direction)
{
    const auto [axis, sign] = components(direction);
    auto& edge = sign > 0 ? box.hi[axis] : box.lo[axis];
    edge = coordinate(std::int64_t(edge) + sign * std::int64_t(std::max(0, amount)));
    return box;
}

Box contract(Box box, int amount, Dir direction)
{
    const auto [axis, sign] = components(direction);
    auto& edge = sign > 0 ? box.hi[axis] : box.lo[axis];
    edge = static_cast<std::int32_t>(std::clamp(std::int64_t(edge) - sign * std::int64_t(std::max(0, amount)),
                                               std::int64_t(box.lo[axis]), std::int64_t(box.hi[axis])));
    return box;
}

Box shift(Box box, int amount, Dir direction)
{
    const auto [axis, sign] = components(direction);
    const auto delta = std::clamp(sign * std::int64_t(std::max(0, amount)),
                                  std::int64_t(INT32_MIN) - box.lo[axis], std::int64_t(INT32_MAX) - box.hi[axis]);
    box.lo[axis] = coordinate(box.lo[axis] + delta);
    box.hi[axis] = coordinate(box.hi[axis] + delta);
    return box;
}

std::vector<Box> splitFill(const Box& box, int limit)
{
    const auto dimensions = size(box);
    if (limit <= 0 || std::ranges::any_of(dimensions, [](auto n) { return n <= 0; })) return {};
    const auto tx = std::min<std::int64_t>(dimensions[0], limit);
    const auto tz = std::min(dimensions[2], limit / tx);
    const auto ty = std::min(dimensions[1], limit / (tx * tz));
    return tiles(box, {tx, ty, tz});
}

std::vector<Box> walls(const Box& box)
{
    const auto dimensions = size(box);
    std::vector<Box> result;
    auto lowX = box;
    lowX.hi[0] = box.lo[0];
    result.push_back(lowX);
    if (dimensions[0] > 1) {
        auto highX = box;
        highX.lo[0] = box.hi[0];
        result.push_back(highX);
    }
    if (dimensions[0] > 2) {
        auto lowZ = box;
        ++lowZ.lo[0];
        --lowZ.hi[0];
        lowZ.hi[2] = box.lo[2];
        result.push_back(lowZ);
        if (dimensions[2] > 1) {
            auto highZ = lowZ;
            highZ.lo[2] = highZ.hi[2] = box.hi[2];
            result.push_back(highZ);
        }
    }
    return result;
}

std::vector<Box> faces(const Box& box)
{
    auto result = walls(box);
    const auto dimensions = size(box);
    if (dimensions[0] > 2 && dimensions[2] > 2) {
        auto bottom = box;
        ++bottom.lo[0];
        --bottom.hi[0];
        ++bottom.lo[2];
        --bottom.hi[2];
        bottom.hi[1] = box.lo[1];
        result.push_back(bottom);
        if (dimensions[1] > 1) {
            auto top = bottom;
            top.lo[1] = top.hi[1] = box.hi[1];
            result.push_back(top);
        }
    }
    return result;
}

std::optional<BlockSpec> parseBlock(std::span<const std::string> words)
{
    if (words.empty() || words.size() > 2) return std::nullopt;
    for (const auto& word : words) {
        if (word.empty() || std::ranges::any_of(word, [](unsigned char c) {
            return (std::iscntrl(c) && c != '\t') || c == ';' || c == '/';
        })) return std::nullopt;
    }
    if (words.size() == 2 && words[1].size() >= 2 && words[1].front() == '[' && words[1].back() == ']') {
        const std::string_view name = words[0];
        if (!validName(name)) return std::nullopt;
        BlockSpec spec{std::string(name), words[1]};
        if (name.find(':') == name.npos) spec.name.insert(0, "minecraft:");
        return spec;
    }
    std::vector<std::string> unquoted;
    for (const auto& word : words) {
        const bool quoted = word.size() >= 2 && word.front() == '"' && word.back() == '"';
        unquoted.push_back(quoted ? word.substr(1, word.size() - 2) : word);
    }
    words = unquoted;
    for (const auto& word : words) {
        if (word.empty() || std::ranges::any_of(word, [](unsigned char c) { return std::isspace(c) != 0; })) return std::nullopt;
    }
    const std::string_view first = words.front();
    const auto bracket = first.find('[');
    const auto name = first.substr(0, bracket);
    if (!validName(name) || (bracket != first.npos && words.size() == 2)) return std::nullopt;
    BlockSpec spec{std::string(name), {}};
    if (name.find(':') == name.npos) spec.name.insert(0, "minecraft:");
    if (bracket == first.npos && words.size() == 1) return spec;

    auto states = words.size() == 2 ? std::string_view(words[1]) : first.substr(bracket);
    if (states.size() < 2 || states.front() != '[' || states.back() != ']') return std::nullopt;
    states.remove_prefix(1);
    states.remove_suffix(1);
    spec.states = "[";
    if (!states.empty()) {
        for (;;) {
            const auto key = stateToken(states);
            if (!key || states.empty() || states.front() != '=') return std::nullopt;
            states.remove_prefix(1);
            const auto value = stateToken(states);
            if (!value) return std::nullopt;
            spec.states += stateArgument(*key, false) + "=" + stateArgument(*value, true);
            if (states.empty()) break;
            if (states.front() != ',') return std::nullopt;
            states.remove_prefix(1);
            spec.states += ',';
        }
    }
    spec.states += ']';
    return spec;
}

std::string fillCommand(const Box& box, const BlockSpec& block)
{
    return std::format("/fill {} {}", boxArgument(box), blockArgument(block));
}

std::string replaceCommand(const Box& box, const BlockSpec& to, const BlockSpec& from)
{
    return std::format("{} replace {}", fillCommand(box, to), blockArgument(from));
}

std::vector<Box> structureTiles(const Box& box) { return tiles(box, {64, 384, 64}); }

std::array<std::int64_t, 2> apply(Transform t, std::int64_t x, std::int64_t z)
{
    if (t.mirror & 1) z = -z;
    if (t.mirror & 2) x = -x;
    switch (t.rotation) {
    case 90: return {-z, x};
    case 180: return {-x, -z};
    case 270: return {z, -x};
    default: return {x, z};
    }
}

void rotate(Transform& t, int degrees)
{
    t.rotation = (t.rotation + degrees % 360 + 360) % 360;
}

void flip(Transform& t, Axis axis)
{
    t.rotation = (360 - t.rotation) % 360;
    t.mirror ^= axis == Axis::X ? 2 : 1;
}

std::string_view rotationName(Transform t)
{
    constexpr std::string_view names[]{"0_degrees", "90_degrees", "180_degrees", "270_degrees"};
    return names[t.rotation / 90];
}

std::string_view mirrorName(Transform t)
{
    constexpr std::string_view names[]{"none", "x", "z", "xz"};
    return names[t.mirror];
}

Placement pastePlacement(const Box& tile, const Point& copyOrigin, const Point& feet, Transform t)
{
    const auto a = apply(t, std::int64_t(tile.lo[0]) - copyOrigin[0], std::int64_t(tile.lo[2]) - copyOrigin[2]);
    const auto b = apply(t, std::int64_t(tile.hi[0]) - copyOrigin[0], std::int64_t(tile.hi[2]) - copyOrigin[2]);
    return {feet[0] + std::min(a[0], b[0]), std::int64_t(feet[1]) + tile.lo[1] - copyOrigin[1],
            feet[2] + std::min(a[1], b[1])};
}

std::string loadCommand(std::string_view name, const Placement& at, Transform t, bool entities)
{
    return std::format("/structure load {} {} {} {} {} {} {} true", name, at[0], at[1], at[2],
                       rotationName(t), mirrorName(t), entities);
}

std::string saveCommand(std::string_view name, const Box& tile, bool entities)
{
    return std::format("/structure save {} {} {} memory true", name, boxArgument(tile), entities);
}

Point unit(Dir direction)
{
    const auto [axis, sign] = components(direction);
    Point p{};
    p[static_cast<std::size_t>(axis)] = sign;
    return p;
}

Box outset(Box box, int amount)
{
    for (const auto dir : {Dir::Up, Dir::Down, Dir::North, Dir::South, Dir::West, Dir::East})
        box = expand(box, amount, dir);
    return box;
}

Box inset(Box box, int amount)
{
    const auto n = std::int64_t(std::max(0, amount));
    for (int a = 0; a < 3; ++a) {
        const std::int64_t lo = box.lo[a], hi = box.hi[a];
        const auto cut = std::min(n, (hi - lo) / 2);
        box.lo[a] = coordinate(lo + cut);
        box.hi[a] = coordinate(hi - cut);
    }
    return box;
}

Box verticalSpan(Box box, int minY, int maxY)
{
    box.lo[1] = std::min(minY, maxY);
    box.hi[1] = std::max(minY, maxY);
    return box;
}

Box chunkBox(std::int32_t x, std::int32_t z, int minY, int maxY)
{
    const auto cx = static_cast<std::int32_t>(std::floor(x / 16.0)) * 16;
    const auto cz = static_cast<std::int32_t>(std::floor(z / 16.0)) * 16;
    return verticalSpan({{cx, 0, cz}, {cx + 15, 0, cz + 15}}, minY, maxY);
}

std::optional<Box> interior(const Box& box, int thickness)
{
    const auto t = std::int64_t(std::max(1, thickness));
    Box inner{};
    for (int a = 0; a < 3; ++a) {
        const auto lo = box.lo[a] + t, hi = box.hi[a] - t;
        if (lo > hi) return std::nullopt;
        inner.lo[a] = coordinate(lo);
        inner.hi[a] = coordinate(hi);
    }
    return inner;
}

Box centerBox(const Box& box)
{
    Box center{};
    for (int a = 0; a < 3; ++a) {
        const auto sum = std::int64_t(box.lo[a]) + box.hi[a];
        const auto low = sum >= 0 ? sum / 2 : -((-sum + 1) / 2);
        center.lo[a] = coordinate(low);
        center.hi[a] = coordinate(sum - low);
    }
    return center;
}

Placement stackOffset(const Box& box, Dir direction, int k)
{
    const auto [axis, sign] = components(direction);
    const auto a = static_cast<std::size_t>(axis);
    Placement offset{};
    offset[a] = std::int64_t(sign) * k * size(box)[a];
    return offset;
}

namespace {

std::vector<Box> mergeRuns(std::vector<Box> runs)
{
    std::ranges::sort(runs, [](const Box& a, const Box& b) {
        return std::tie(a.lo[1], a.lo[0], a.hi[0], a.lo[2]) < std::tie(b.lo[1], b.lo[0], b.hi[0], b.lo[2]);
    });
    std::vector<Box> plates;
    for (const auto& run : runs) {
        if (!plates.empty()) {
            auto& last = plates.back();
            if (last.lo[1] == run.lo[1] && last.lo[0] == run.lo[0] && last.hi[0] == run.hi[0]
                && std::int64_t(last.hi[2]) + 1 == run.lo[2]) {
                last.hi[2] = run.hi[2];
                continue;
            }
        }
        plates.push_back(run);
    }
    std::ranges::sort(plates, [](const Box& a, const Box& b) {
        return std::tie(a.lo[0], a.hi[0], a.lo[2], a.hi[2], a.lo[1])
             < std::tie(b.lo[0], b.hi[0], b.lo[2], b.hi[2], b.lo[1]);
    });
    std::vector<Box> boxes;
    for (const auto& plate : plates) {
        if (!boxes.empty()) {
            auto& last = boxes.back();
            if (last.lo[0] == plate.lo[0] && last.hi[0] == plate.hi[0] && last.lo[2] == plate.lo[2]
                && last.hi[2] == plate.hi[2] && std::int64_t(last.hi[1]) + 1 == plate.lo[1]) {
                last.hi[1] = plate.hi[1];
                continue;
            }
        }
        boxes.push_back(plate);
    }
    std::vector<Box> result;
    for (const auto& box : boxes)
        for (const auto& tile : splitFill(box)) result.push_back(tile);
    return result;
}

void addPoint(std::vector<Box>& runs, std::int32_t x, std::int32_t y, std::int32_t z)
{
    if (!runs.empty()) {
        auto& last = runs.back();
        if (last.lo[1] == y && last.lo[2] == z && std::int64_t(last.hi[0]) + 1 == x) {
            last.hi[0] = x;
            return;
        }
    }
    runs.push_back({{x, y, z}, {x, y, z}});
}

}

std::vector<Box> lineBoxes(const Point& from, const Point& to)
{
    std::array<std::int64_t, 3> p{from[0], from[1], from[2]}, d{}, s{};
    for (std::size_t a = 0; a < 3; ++a) {
        d[a] = std::abs(std::int64_t(to[a]) - from[a]);
        s[a] = to[a] >= from[a] ? 1 : -1;
    }
    const auto major = static_cast<std::size_t>(std::ranges::max_element(d) - d.begin());
    std::array<std::int64_t, 3> err{};
    for (std::size_t a = 0; a < 3; ++a) err[a] = 2 * d[a] - d[major];
    std::vector<Box> result;
    for (std::int64_t left = d[major] + 1; left > 0;) {
        auto length = left;
        for (std::size_t a = 0; a < 3; ++a) {
            if (a != major && d[a] != 0)
                length = std::min(length, err[a] > 0 ? std::int64_t{1} : 2 + (-err[a]) / (2 * d[a]));
        }
        Point first{coordinate(p[0]), coordinate(p[1]), coordinate(p[2])};
        Point last = first;
        last[major] = coordinate(p[major] + s[major] * (length - 1));
        auto parts = splitFill(normalize(first, last));
        if (parts.size() > kCommandBudget - result.size()) tooManyCommands();
        result.insert(result.end(), parts.begin(), parts.end());
        left -= length;
        if (!left) break;
        for (std::size_t a = 0; a < 3; ++a) {
            if (a == major) continue;
            err[a] += (length - 1) * (2 * d[a]);
            if (err[a] > 0) {
                p[a] += s[a];
                err[a] -= 2 * d[major];
            }
            err[a] += 2 * d[a];
        }
        p[major] += length * s[major];
    }
    return result;
}

std::vector<Box> shapeBoxes(Shape shape, const Point& center, int radius, int height, bool hollow)
{
    const std::int64_t r = std::max(0, radius), h = std::max(1, height);
    const auto inside = [&](std::int64_t dx, std::int64_t dy, std::int64_t dz) {
        switch (shape) {
        case Shape::Sphere: return 4 * (dx * dx + dy * dy + dz * dz) <= (2 * r + 1) * (2 * r + 1);
        case Shape::Cylinder: return dy >= 0 && dy < h && 4 * (dx * dx + dz * dz) <= (2 * r + 1) * (2 * r + 1);
        case Shape::Pyramid: {
            if (dy < 0 || dy >= h) return false;
            const auto w = h - 1 - dy;
            return std::abs(dx) <= w && std::abs(dz) <= w;
        }
        }
        return false;
    };
    const bool vertical = shape != Shape::Cylinder;
    const auto shell = [&](std::int64_t dx, std::int64_t dy, std::int64_t dz) {
        if (!inside(dx, dy, dz)) return false;
        if (!hollow) return true;
        return !inside(dx + 1, dy, dz) || !inside(dx - 1, dy, dz) || !inside(dx, dy, dz + 1) || !inside(dx, dy, dz - 1)
               || (vertical && (!inside(dx, dy + 1, dz) || !inside(dx, dy - 1, dz)));
    };
    const auto half = shape == Shape::Pyramid ? h - 1 : r;
    const auto yLo = shape == Shape::Sphere ? -r : 0, yHi = shape == Shape::Sphere ? r : h - 1;
    std::vector<Box> runs;
    for (auto dy = yLo; dy <= yHi; ++dy)
        for (auto dz = -half; dz <= half; ++dz)
            for (auto dx = -half; dx <= half; ++dx)
                if (shell(dx, dy, dz))
                    addPoint(runs, coordinate(center[0] + dx), coordinate(center[1] + dy), coordinate(center[2] + dz));
    return mergeRuns(std::move(runs));
}

}
