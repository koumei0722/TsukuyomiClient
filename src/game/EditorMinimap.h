#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace tsukuyomi {
class HookManager;
class Scanner;
}

namespace tsukuyomi::editorminimap {

bool prepare(Scanner& scanner, HookManager& hooks);
bool ready();

bool start(void* player, int blocks, int yLevel);
void stop();
bool running();
void* boundPlayer();
bool tick(const float* position, bool rebuild);
bool setSize(int blocks);
bool setYLevel(int yLevel);
std::size_t textureName(char* out, std::size_t capacity);

bool buildWindow(const float* center, int width, int height, const std::uint8_t* header = nullptr);

struct PositionInfo {
    float y = 0.0f;
    char block[64] = {};
    char biome[64] = {};
};
bool queryPosition(float x, float z, PositionInfo& out);

bool hasChunk(int chunkX, int chunkZ);
std::size_t keptChunks();
bool chunkKeys(std::vector<std::uint64_t>& out);
bool copyChunk(int chunkX, int chunkZ, float (*cells)[4]);
bool insertChunk(int chunkX, int chunkZ, const float (*cells)[4]);
void setKeepChunks(int chunks);
int defaultKeepChunks();
void requestTrim();

bool buildSavedColors(void* region, const float* position, void* level);
void clearSavedColors();
bool savedColorsReady();
const std::vector<std::uint32_t>& savedSkipIds();
bool savedColor(std::uint32_t block, std::uint16_t biome, int x, int y, int z, float* rgba);

}
