#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tsukuyomi::worldedit {

inline constexpr std::size_t kCommandBudget = 20000;
using Point = std::array<std::int32_t, 3>;
using Placement = std::array<std::int64_t, 3>;
struct Box { std::int32_t lo[3], hi[3]; };
enum class Dir { Up, Down, North, South, West, East };
enum class Axis { X, Z };

Box normalize(const Point& p1, const Point& p2);
Placement size(const Box& box);
std::uint64_t volume(const Box& box);
Dir dirFromView(float yaw, float pitch);
Box expand(Box box, int amount, Dir direction);
Box contract(Box box, int amount, Dir direction);
Box shift(Box box, int amount, Dir direction);
std::vector<Box> splitFill(const Box& box, int limit = 32768);
std::vector<Box> walls(const Box& box);
std::vector<Box> faces(const Box& box);

struct BlockSpec { std::string name, states; };
std::optional<BlockSpec> parseBlock(std::span<const std::string> words);
std::string fillCommand(const Box& box, const BlockSpec& block);
std::string replaceCommand(const Box& box, const BlockSpec& to, const BlockSpec& from);

struct Transform { int rotation = 0, mirror = 0; };
std::vector<Box> structureTiles(const Box& box);
std::array<std::int64_t, 2> apply(Transform t, std::int64_t x, std::int64_t z);
void rotate(Transform& t, int degrees);
void flip(Transform& t, Axis axis);
std::string_view rotationName(Transform t);
std::string_view mirrorName(Transform t);
Placement pastePlacement(const Box& tile, const Point& copyOrigin, const Point& feet, Transform t);
std::string loadCommand(std::string_view name, const Placement& at, Transform t, bool entities = false);
std::string saveCommand(std::string_view name, const Box& tile, bool entities = false);

Point unit(Dir direction);
Box outset(Box box, int amount);
Box inset(Box box, int amount);
Box verticalSpan(Box box, int minY, int maxY);
Box chunkBox(std::int32_t x, std::int32_t z, int minY, int maxY);
std::optional<Box> interior(const Box& box, int thickness);
Box centerBox(const Box& box);
Placement stackOffset(const Box& box, Dir direction, int k);

std::vector<Box> lineBoxes(const Point& from, const Point& to);
enum class Shape { Sphere, Cylinder, Pyramid };
std::vector<Box> shapeBoxes(Shape shape, const Point& center, int radius, int height, bool hollow);

}
