#include "game/MiniMapLogic.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>

namespace tsukuyomi::minimap {
namespace {

constexpr double kPi = 3.14159265358979323846;

constexpr const char* kArrow[kIconSide] = {
    "................",
    ".......aa.......",
    ".......aa.......",
    ".....aabbaa.....",
    ".....aabbaa.....",
    "...aabbccbbaa...",
    "...aabbccbbaa...",
    "...aaccddccaa...",
    "...aaccddccaa...",
    "...aaccddccaa...",
    "...aaccddccaa...",
    "...aabbccbbaa...",
    "...aabbccbbaa...",
    ".....aaaaaa.....",
    ".....aaaaaa.....",
    "................",
};

constexpr const char* kDot[kIconSide] = {
    "................",
    "................",
    "................",
    "................",
    "......aaaa......",
    "......aaaa......",
    "....aabbbbaa....",
    "....aabbbbaa....",
    "....aabbccaa....",
    "....aabbccaa....",
    "......aaaa......",
    "......aaaa......",
    "................",
    "................",
    "................",
    "................",
};

struct Rgb {
    std::uint8_t r, g, b;
};

constexpr Rgb kPalette[kColors][3] = {
    {{188, 188, 188}, {224, 224, 224}, {255, 255, 255}},
    {{0, 188, 56}, {0, 224, 67}, {0, 255, 76}},
    {{188, 24, 18}, {224, 29, 22}, {255, 33, 25}},
    {{73, 98, 188}, {87, 117, 224}, {99, 133, 255}},
    {{188, 73, 159}, {224, 87, 191}, {255, 99, 217}},
    {{188, 115, 0}, {224, 137, 0}, {255, 156, 0}},
    {{188, 185, 18}, {224, 221, 22}, {255, 251, 25}},
    {{73, 188, 169}, {87, 224, 200}, {99, 255, 228}},
};

void writePixel(std::vector<std::uint8_t>& out, int x, int y, char code, int color)
{
    if (code == '.') {
        return;
    }
    std::uint8_t* const pixel = out.data() + static_cast<std::size_t>(y * kFrameSide + x) * 4;
    pixel[3] = 255;
    if (code == 'a') {
        pixel[0] = pixel[1] = pixel[2] = 0;
        return;
    }
    const Rgb& shade = kPalette[color][code - 'b'];
    pixel[0] = shade.r;
    pixel[1] = shade.g;
    pixel[2] = shade.b;
}

int clampColor(int color)
{
    return std::clamp(color, 0, kColors - 1);
}

}

int clampRangeIndex(int index)
{
    return std::clamp(index, 0, static_cast<int>(kRanges.size()) - 1);
}

const wchar_t* rangeLabel(int index)
{
    constexpr const wchar_t* kLabels[kRanges.size()] = {L"64 blocks", L"128 blocks", L"256 blocks", L"512 blocks"};
    return kLabels[clampRangeIndex(index)];
}

int directionIndex(float yawDegrees)
{
    if (!std::isfinite(yawDegrees)) {
        return 0;
    }
    const double clockwise = static_cast<double>(yawDegrees) + 180.0;
    const double step = 360.0 / kDirections;
    const auto index = static_cast<long long>(std::llround(clockwise / step));
    const long long wrapped = index % kDirections;
    return static_cast<int>(wrapped < 0 ? wrapped + kDirections : wrapped);
}

std::vector<std::uint8_t> arrowFrame(int color, int direction)
{
    color = clampColor(color);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(kFrameSide) * kFrameSide * 4, 0);
    const double angle = 2.0 * kPi * direction / kDirections;
    const double sine = std::sin(angle);
    const double cosine = std::cos(angle);
    const double scale = static_cast<double>(kIconSide) / kFrameSide;
    const double center = kFrameSide / 2.0;
    for (int y = 0; y < kFrameSide; ++y) {
        for (int x = 0; x < kFrameSide; ++x) {
            const double dx = x + 0.5 - center;
            const double dy = y + 0.5 - center;
            const double sourceX = (dx * cosine + dy * sine) * scale + kIconSide / 2.0;
            const double sourceY = (-dx * sine + dy * cosine) * scale + kIconSide / 2.0;
            const int ix = static_cast<int>(std::floor(sourceX));
            const int iy = static_cast<int>(std::floor(sourceY));
            if (ix >= 0 && ix < kIconSide && iy >= 0 && iy < kIconSide) {
                writePixel(out, x, y, kArrow[iy][ix], color);
            }
        }
    }
    return out;
}

std::vector<std::uint8_t> dotFrame(int color)
{
    color = clampColor(color);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(kFrameSide) * kFrameSide * 4, 0);
    const int factor = kFrameSide / kIconSide;
    for (int y = 0; y < kFrameSide; ++y) {
        for (int x = 0; x < kFrameSide; ++x) {
            writePixel(out, x, y, kDot[y / factor][x / factor], color);
        }
    }
    return out;
}

std::string arrowFileName(int color, int direction)
{
    return "c" + std::to_string(clampColor(color)) + "_r" + std::to_string(direction) + ".png";
}

std::string dotFileName(int color)
{
    return "c" + std::to_string(clampColor(color)) + "_dot.png";
}

std::vector<std::uint8_t> enlargeFace(const std::uint8_t* rgba, int side, int& outSide)
{
    const int factor = std::max(1, kFaceFrameSide / side);
    outSide = side * factor;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(outSide) * outSide * 4);
    for (int y = 0; y < outSide; ++y) {
        for (int x = 0; x < outSide; ++x) {
            std::copy_n(rgba + (static_cast<std::size_t>(y / factor) * side + x / factor) * 4, 4,
                        out.data() + (static_cast<std::size_t>(y) * outSide + x) * 4);
        }
    }
    return out;
}

std::vector<std::uint8_t> smallFaceFrame(const std::uint8_t* rgba, int side, int& frameSide)
{
    frameSide = side + side / 2;
    const int margin = (frameSide - side) / 2;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(frameSide) * frameSide * 4, 0);
    for (int y = 0; y < side; ++y) {
        std::copy_n(rgba + static_cast<std::size_t>(y) * side * 4, static_cast<std::size_t>(side) * 4,
                    out.data() + (static_cast<std::size_t>(y + margin) * frameSide + margin) * 4);
    }
    return out;
}

int colorForActor(std::int64_t actorId)
{
    auto value = static_cast<std::uint64_t>(actorId);
    value ^= value >> 33;
    value *= 0xff51afd7ed558ccdull;
    value ^= value >> 33;
    return 1 + static_cast<int>(value % (kColors - 1));
}

Marker placeMarker(float dx, float dz, int rangeBlocks)
{
    Marker marker;
    if (rangeBlocks <= 0 || !std::isfinite(dx) || !std::isfinite(dz)) {
        return marker;
    }
    marker.x = dx / static_cast<float>(rangeBlocks);
    marker.y = dz / static_cast<float>(rangeBlocks);
    const float largest = std::max(std::abs(marker.x), std::abs(marker.y));
    marker.onMap = largest <= 0.5f;
    if (!marker.onMap) {
        const float shrink = 0.5f / largest;
        marker.x *= shrink;
        marker.y *= shrink;
    }
    return marker;
}

bool parseBigView(const char* text, BigView& out)
{
    float x = 0.0f;
    float z = 0.0f;
    int width = 0;
    int height = 0;
    if (text == nullptr || std::sscanf(text, "%f,%f,%d,%d", &x, &z, &width, &height) != 4
        || !std::isfinite(x) || !std::isfinite(z) || width <= 0 || height <= 0) {
        return false;
    }
    out = {x, z, width, height};
    return true;
}

bool parseBigHover(const char* text, int& x, int& z)
{
    return text != nullptr && std::sscanf(text, "%d,%d", &x, &z) == 2;
}

int bigBuildSize(int blocks)
{
    constexpr int kMaxBuild = 4096;
    return std::clamp(blocks + blocks / 10 + 2, 2, kMaxBuild);
}

}
