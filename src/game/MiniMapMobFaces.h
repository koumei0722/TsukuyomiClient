#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tsukuyomi::minimap {

struct DecodedImage {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
};

bool archiveEntry(std::span<const std::uint8_t> archive, std::string_view name, std::span<const std::uint8_t>& out);

bool decodeImage(std::span<const std::uint8_t> bytes, DecodedImage& out);

struct MobFaceLayer {
    const char* archive = nullptr;
    const char* file = nullptr;
    bool opaque = false;
    const char* map = nullptr;
};

inline constexpr int kMaxMobFaceLayers = 3;

struct MobFaceEntry {
    const char* id;
    short width, height;
    MobFaceLayer layers[kMaxMobFaceLayers];
};

std::string overrideFileName(std::string_view id);

const MobFaceEntry* findMobFace(std::string_view id);

std::vector<std::uint8_t> composeMobFace(const MobFaceEntry& entry, std::span<const DecodedImage> images, int& side);

bool loadMobFace(const std::filesystem::path& resourcePacks, const MobFaceEntry& entry, std::vector<std::uint8_t>& rgba, int& side);

}
