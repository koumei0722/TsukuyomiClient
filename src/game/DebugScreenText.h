#pragma once

#include "core/DisplayText.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace tsukuyomi::dbgtext {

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
    Value<int> renderedSections, totalSections, viewDistance, pendingBuild, freeBuffers;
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
    Value<int> blockX, blockY, blockZ;
    TextValue blockName, blockStates[5], blockTags[kVariableRows];
    TextValue entityName, entityTags[kVariableRows];
    Value<double> entityX, entityY, entityZ;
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
std::string formatSection(int blockX, int blockY, int blockZ);

double peaksAndValleys(double weirdness);
const char* biomeBuilderPeaksAndValleys(double pv);
const char* biomeBuilderContinentalness(double c);
int biomeBuilderErosion(double e);
int biomeBuilderTemperature(double t);
int biomeBuilderHumidity(double h);

bool validServerVersion(const char* value, std::size_t length);

bool regionalRaw(int difficulty, float clamped, float xmm2, float& raw);

enum class Group : std::uint8_t {
    Priority, Misc, Position, Light, LookingAtBlock, LookingAtFluid, LookingAtEntity,
    Memory, ChunkRendering, PerformanceImpactors, SystemSpecs, ChunkGeneration, AppleSkin, Count
};
enum class Side : std::uint8_t { None, Left, Right };
struct GroupInfo {
    const char* titleKey;
    const char* titleEnglish;
    int accent;
    Side preferred;
};
const GroupInfo& groupInfo(Group group);

struct Fact {
    std::string name;
    std::string value;
};

struct GroupContents {
    std::vector<Fact> facts;
    std::vector<std::string> lines;

    bool empty() const { return facts.empty() && lines.empty(); }
};

class Collector {
public:
    void clear();
    void addPriorityLine(std::string text);
    void addLine(Group group, std::string text);
    void addFact(Group group, std::string name, std::string value);

    const std::vector<std::string>& priorityLines() const { return m_priorityLines; }
    const std::vector<Group>& groupOrder() const { return m_order; }
    const GroupContents& contents(Group group) const { return m_groups[static_cast<std::size_t>(group)]; }

private:
    GroupContents& getOrAdd(Group group);
    std::vector<std::string> m_priorityLines;
    std::vector<Group> m_order;
    std::array<GroupContents, static_cast<std::size_t>(Group::Count)> m_groups;
};

void describeElement(const char* id, const Sample&, Collector&, displaytext::Translate translate = nullptr);

}
