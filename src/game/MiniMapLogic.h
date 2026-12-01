#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace tsukuyomi::minimap {

inline constexpr int kIconSide = 16;
inline constexpr int kFrameSide = 32;
inline constexpr int kColors = 8;
inline constexpr int kDirections = 32;
inline constexpr std::array<int, 4> kRanges = {64, 128, 256, 512};
inline constexpr int kDefaultRangeIndex = 1;
inline constexpr int kDefaultAnchor = 2;
inline constexpr int kMaxMarkers = 64;

int clampRangeIndex(int index);
const wchar_t* rangeLabel(int index);

int directionIndex(float yawDegrees);

std::vector<std::uint8_t> arrowFrame(int color, int direction);
std::vector<std::uint8_t> dotFrame(int color);
std::string arrowFileName(int color, int direction);
std::string dotFileName(int color);

inline constexpr int kFaceFrameSide = 48;
std::vector<std::uint8_t> enlargeFace(const std::uint8_t* rgba, int side, int& outSide);

std::vector<std::uint8_t> smallFaceFrame(const std::uint8_t* rgba, int side, int& frameSide);

inline constexpr int kBigDefaultHeight = 256;
inline constexpr int kBigMinHeight = 16, kBigMaxHeight = 32768;

struct BigView {
    float centerX = 0.0f, centerZ = 0.0f;
    int width = 0, height = 0;
};
bool parseBigView(const char* text, BigView& out);
bool parseBigHover(const char* text, int& x, int& z);
int bigBuildSize(int blocks);

int colorForActor(std::int64_t actorId);

struct Marker {
    float x = 0.0f;
    float y = 0.0f;
    bool onMap = false;
};

Marker placeMarker(float dx, float dz, int rangeBlocks);

}
