#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "game/SkinFaceLogic.h"

namespace tsukuyomi::playerlist::mem {
inline constexpr int kMaxPlayerEntries = 4096, kMaxScoreEntries = 65536;
bool decodeLevelFetch(std::span<const std::uint8_t> code);
bool levelFetchLooksRight(const void* function);
struct RawPlayer { std::int64_t actorId; char name[97]; std::uint32_t nameLength; const void* skin; std::int32_t platform; std::uint8_t uuid[16]; bool hasUuid; };
bool playerMapSize(const void* map, std::size_t& count);
int readPlayerMap(const void* map, RawPlayer* out, int cap);
bool findListObjective(const void* scoreboard, const void** outObjective);
bool readScores(const void* scoreboard, const void* objective, const std::int64_t* ids, int count,
                bool* has, int* score);

inline constexpr int kMaxFaceSide = 32;
bool readFace(const void* skin, std::uint8_t* out, int maxSide, int& side);
bool faceLayoutSupported(std::uint32_t width, std::uint32_t height, std::uint64_t size);
struct SkinShape {
    bool empty = true;
    std::uint32_t format = 0, width = 0, height = 0;
    std::uint64_t size = 0;
    bool pixels = false;
    bool supported = false;
    std::string geometry;
};
SkinShape skinShape(const void* skin);
bool readPersonaQuads(const void* skin, std::vector<std::vector<skinface::Quad>>& perGeometry);
bool readAttribute(const std::uint8_t* attributes, std::uint32_t id, float& current, float& maximum);
}
