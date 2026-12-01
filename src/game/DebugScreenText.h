#pragma once

#include <cstdint>
#include "core/DisplayText.h"
#include <cstddef>

namespace tsukuyomi::dbgtext {

inline constexpr int kLineBytes = 128;
inline constexpr int kVariableRows = 7;

template <typename T> struct Value {
    bool available;
    T value;
};

struct TextValue {
    bool available;
    char value[96];
};

struct Sample {
    TextValue biome;
    Value<int> renderedSections, totalSections, spectator, viewDistance, pendingBuild, freeBuffers;
    Value<int> clientWanted, clientLive, clientEntities, clientEntitySections, tickingChunks;
    Value<int> serverChunks, serverWanted, serverEntities, serverVisible, serverSections;
    Value<int> serverTicking, serverLoad, serverUnload;
    Value<std::int64_t> dayTime;
    Value<float> localDifficulty;
    Value<float> localDifficultyRaw;
    Value<double> noiseT, noiseV, noiseC, noiseE, noiseD, noiseW;
    Value<double> noiseN, noisePS;
    Value<int> renderedEntities, totalEntities, simulationDistance;
    Value<int> fps, fpsLimit;
    Value<int> foodHunger;
    Value<float> foodSaturation, foodExhaustion;
    Value<double> refreshRate;
    TextValue gameVersion, launchedVersion, modName;
    Value<int> gpuPercent;
    Value<int> skyLight, blockLight;
    Value<int> difficultyId;
    Value<int> blockX, blockY, blockZ;
    TextValue blockName, blockStates[5], blockTags[kVariableRows];
    TextValue entityName, entityTags[kVariableRows];
    Value<int> fluidX, fluidY, fluidZ;
    TextValue fluidName, fluidStates[5], fluidTags[kVariableRows];
    Value<int> memoryPercent, privateMegabytes, totalMegabytes;
    Value<int> allocatedPercent, workingSetMegabytes;
    Value<int> particleTotal;
    Value<double> x, y, z, yaw, pitch;
    Value<int> dimensionId, forcedChunks;
    TextValue subChunkKey, subChunkFile;
    Value<double> speed;
    TextValue filtering;
    Value<int> staticSounds, staticSoundCap, streamingSounds;
    Value<int> soundCacheBuffers, soundCacheMebibytes;
    TextValue cpu, display, window, graphicsCard, graphicsApi;
    TextValue terrainRendering;
    TextValue serverBrand;
    Value<bool> localServer;
    Value<double> millisecondsPerTick;
    Value<int> packetsUpPerTick, packetsDownPerTick;
};

enum class Facing { South, West, North, East };
Facing facingOf(double yaw);
void formatSection(int blockX, int blockY, int blockZ, char out[kLineBytes], displaytext::Translate translate = nullptr);

double peaksAndValleys(double weirdness);
const char* biomeBuilderPeaksAndValleys(double pv);
const char* biomeBuilderContinentalness(double c);
int biomeBuilderErosion(double e);
int biomeBuilderTemperature(double t);
int biomeBuilderHumidity(double h);

bool validServerVersion(const char* value, std::size_t length);

bool regionalRaw(int difficulty, float clamped, float xmm3, float& raw);

int formatBiome(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatChunkGenerationStats(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatChunkRenderStats(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatChunkSourceStats(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatDayCount(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatEntityRenderStats(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatFps(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatFoodStats(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatGameVersion(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatGpuUtilization(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatLightLevels(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatLocalDifficulty(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatLookingAtBlockState(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatLookingAtBlockTags(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatLookingAtEntity(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatLookingAtEntityTags(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatLookingAtFluidState(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatLookingAtFluidTags(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatMemory(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatParticleRenderStats(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatPlayerPosition(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatPlayerSectionPosition(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatPlayerSpeed(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatSimplePerformanceImpactors(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatSoundCache(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatSoundMood(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatSystemSpecs(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatTps(const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);
int formatElement(const char* id, const Sample&, char out[][kLineBytes], int maxRows, displaytext::Translate translate = nullptr);

}
