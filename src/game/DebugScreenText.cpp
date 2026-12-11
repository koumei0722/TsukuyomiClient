#include "game/DebugScreenText.h"
#include "game/DebugScreenLayout.h"
#include "game/AppleSkinMath.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <utility>

namespace tsukuyomi::dbgtext {

namespace {

template <typename T>
std::string number(const char* format, T value)
{
    char text[128]{};
    std::snprintf(text, sizeof(text), format, value);
    return text;
}

using displaytext::Translate;
using displaytext::Literal;

std::string tr(Translate translate, Literal text, const std::vector<std::string>& params = {})
{
    return displaytext::show(translate, text.key, text.english, params);
}

class FactValue {
public:
    FactValue& text(std::string_view text)
    {
        m_text += text;
        return *this;
    }

    FactValue& value(std::string_view value, char color = 'f')
    {
        m_text += "§";
        m_text += color;
        m_text += value;
        m_text += "§r";
        return *this;
    }

    std::string take() { return std::move(m_text); }

private:
    std::string m_text;
};

std::string white(std::string_view text)
{
    return FactValue{}.value(text).take();
}

struct Facts {
    Collector& out;
    Group group;
    Translate translate;

    void add(Literal name, std::string value) const
    {
        out.addFact(group, tr(translate, name), std::move(value));
    }

    template <typename T>
    void numberIf(Literal name, Value<T> value, const char* format) const
    {
        if (value.available) add(name, white(number(format, value.value)));
    }

    void textIf(Literal name, const TextValue& value) const
    {
        if (value.available) add(name, white(value.value));
    }
};

int floorInt(double number)
{
    const double floored = std::floor(number);
    if (floored < static_cast<double>(std::numeric_limits<int>::min())) return std::numeric_limits<int>::min();
    if (floored > static_cast<double>(std::numeric_limits<int>::max())) return std::numeric_limits<int>::max();
    return static_cast<int>(floored);
}

int floorDiv16(int number)
{
    const std::int64_t n = number;
    return static_cast<int>(n >= 0 ? n / 16 : -((-n + 15) / 16));
}

const char* dimensionName(int id)
{
    switch (id) {
    case 0: return "minecraft:overworld";
    case 1: return "minecraft:the_nether";
    case 2: return "minecraft:the_end";
    default: return nullptr;
    }
}

}

Facing facingOf(double yaw)
{
    if (!std::isfinite(yaw)) return Facing::South;
    const double turns = std::floor(yaw / 90.0 + 0.5);
    double quarter = std::fmod(turns, 4.0);
    if (quarter < 0.0) quarter += 4.0;
    return static_cast<Facing>(static_cast<int>(quarter) & 3);
}

namespace {
constexpr struct {
    displaytext::Literal name;
    displaytext::Literal axis;
} kDirections[] = {
    {{"tsukuyomi.hud.debugScreen.south", "south"}, {"tsukuyomi.hud.debugScreen.towardsPositiveZ", "Towards positive Z"}},
    {{"tsukuyomi.hud.debugScreen.west", "west"}, {"tsukuyomi.hud.debugScreen.towardsNegativeX", "Towards negative X"}},
    {{"tsukuyomi.hud.debugScreen.north", "north"}, {"tsukuyomi.hud.debugScreen.towardsNegativeZ", "Towards negative Z"}},
    {{"tsukuyomi.hud.debugScreen.east", "east"}, {"tsukuyomi.hud.debugScreen.towardsPositiveX", "Towards positive X"}},
};
}

std::string formatSection(int blockX, int blockY, int blockZ)
{
    char text[9]{};
    std::snprintf(text, sizeof(text), "%02d %02d %02d", blockX & 15, blockY & 15, blockZ & 15);
    return text;
}

double peaksAndValleys(double weirdness)
{
    return -3.0 * (std::fabs(std::fabs(weirdness) - 2.0 / 3.0) - 1.0 / 3.0);
}

const char* biomeBuilderPeaksAndValleys(double pv)
{
    if (pv < -0.85) return "Valley";
    if (pv < -0.2) return "Low";
    if (pv < 0.2) return "Mid";
    if (pv < 0.7) return "High";
    return "Peak";
}

const char* biomeBuilderContinentalness(double c)
{
    if (c < -1.05) return "Mushroom fields";
    if (c < -0.455) return "Deep ocean";
    if (c < -0.19) return "Ocean";
    if (c < -0.11) return "Coast";
    if (c < 0.03) return "Near inland";
    if (c < 0.3) return "Mid inland";
    return "Far inland";
}

namespace {
int bandOf(double v, const double* upper, int count)
{
    for (int i = 0; i < count; ++i)
        if (v < upper[i]) return i;
    return count;
}
}

int biomeBuilderErosion(double e)
{
    static constexpr double kUpper[] = {-0.78, -0.375, -0.2225, 0.05, 0.45, 0.55};
    return bandOf(e, kUpper, 6);
}

int biomeBuilderTemperature(double t)
{
    static constexpr double kUpper[] = {-0.45, -0.15, 0.2, 0.55};
    return bandOf(t, kUpper, 4);
}

int biomeBuilderHumidity(double h)
{
    static constexpr double kUpper[] = {-0.35, -0.1, 0.1, 0.3};
    return bandOf(h, kUpper, 4);
}

bool validServerVersion(const char* value, std::size_t length)
{
    if (value == nullptr || length < 1 || length > 31) return false;
    for (std::size_t i = 0; i < length; ++i) {
        if ((value[i] < '0' || value[i] > '9') && value[i] != '.') return false;
    }
    return true;
}

bool regionalRaw(int difficulty, float clamped, float xmm2, float& raw)
{
    if (difficulty < 0) return false;
    if (difficulty == 0) raw = 0.0f;
    else if (std::bit_cast<std::uint32_t>(xmm2) == std::bit_cast<std::uint32_t>(clamped)) {
        raw = clamped * 2.0f + 2.0f;
    } else raw = xmm2;
    return std::isfinite(raw) && raw >= 0.0f && raw <= 10.0f;
}

const GroupInfo& groupInfo(Group group)
{
    static constexpr GroupInfo groups[] = {
        {nullptr, nullptr, -1, Side::None},
        {nullptr, nullptr, -1, Side::None},
        {"tsukuyomi.hud.debugScreen.groupPosition", "Position", 0, Side::Left},
        {"tsukuyomi.hud.debugScreen.groupLight", "Light", 1, Side::None},
        {"tsukuyomi.hud.debugScreen.groupLookingAtBlock", "Looking At Block", 2, Side::None},
        {"tsukuyomi.hud.debugScreen.groupLookingAtFluid", "Looking At Fluid", 3, Side::None},
        {"tsukuyomi.hud.debugScreen.groupLookingAtEntity", "Looking At Entity", 4, Side::None},
        {"tsukuyomi.hud.debugScreen.groupMemory", "Memory", 5, Side::Right},
        {"tsukuyomi.hud.debugScreen.groupChunkRendering", "Chunk Rendering", 6, Side::None},
        {"tsukuyomi.hud.debugScreen.groupPerformanceImpactors", "Performance Impactors", 7, Side::Right},
        {"tsukuyomi.hud.debugScreen.groupSystemSpecs", "System Specs", 8, Side::Right},
        {"tsukuyomi.hud.debugScreen.groupChunkGeneration", "Chunk Generation", 9, Side::None},
        {nullptr, nullptr, -1, Side::None},
    };
    static_assert(std::size(groups) == static_cast<std::size_t>(Group::Count));
    return groups[static_cast<std::size_t>(group)];
}

void Collector::clear()
{
    m_priorityLines.clear();
    for (const Group group : m_order) {
        auto& contents = m_groups[static_cast<std::size_t>(group)];
        contents.facts.clear();
        contents.lines.clear();
    }
    m_order.clear();
}

GroupContents& Collector::getOrAdd(Group group)
{
    auto& contents = m_groups[static_cast<std::size_t>(group)];
    if (contents.empty()) m_order.push_back(group);
    return contents;
}

void Collector::addPriorityLine(std::string text)
{
    m_priorityLines.push_back(std::move(text));
}

void Collector::addLine(Group group, std::string text)
{
    getOrAdd(group).lines.push_back(std::move(text));
}

void Collector::addFact(Group group, std::string name, std::string value)
{
    getOrAdd(group).facts.push_back({std::move(name), std::move(value)});
}

namespace {

void describeBiome(const Sample& s, Collector& out, Translate translate)
{
    Facts{out, Group::Position, translate}.textIf({"tsukuyomi.hud.debugScreen.factBiome", "Biome"}, s.biome);
}

std::string biomeBand(displaytext::Translate translate, std::string_view english)
{
    constexpr displaytext::Literal labels[] = {
        {"tsukuyomi.hud.debugScreen.valley", "Valley"}, {"tsukuyomi.hud.debugScreen.low", "Low"}, {"tsukuyomi.hud.debugScreen.mid", "Mid"}, {"tsukuyomi.hud.debugScreen.high", "High"}, {"tsukuyomi.hud.debugScreen.peak", "Peak"},
        {"tsukuyomi.hud.debugScreen.mushroomFields", "Mushroom fields"}, {"tsukuyomi.hud.debugScreen.deepOcean", "Deep ocean"}, {"tsukuyomi.hud.debugScreen.ocean", "Ocean"},
        {"tsukuyomi.hud.debugScreen.coast", "Coast"}, {"tsukuyomi.hud.debugScreen.nearInland", "Near inland"}, {"tsukuyomi.hud.debugScreen.midInland", "Mid inland"}, {"tsukuyomi.hud.debugScreen.farInland", "Far inland"}
    };
    for (const auto& [key, label] : labels) if (english == label) return displaytext::show(translate, key, label);
    return std::string(english);
}

void describeChunkGenerationStats(const Sample& s, Collector& out, Translate translate)
{
    if (!s.localServer.available || !s.localServer.value) return;
    const Facts facts{out, Group::ChunkGeneration, translate};
    facts.numberIf({"tsukuyomi.hud.debugScreen.factFinalDensity", "Final Density"}, s.noiseN, "%.3f");
    facts.numberIf({"tsukuyomi.hud.debugScreen.factTemperature", "Temperature"}, s.noiseT, "%.3f");
    facts.numberIf({"tsukuyomi.hud.debugScreen.factVegetation", "Vegetation"}, s.noiseV, "%.3f");
    facts.numberIf({"tsukuyomi.hud.debugScreen.factContinents", "Continents"}, s.noiseC, "%.3f");
    facts.numberIf({"tsukuyomi.hud.debugScreen.factErosion", "Erosion"}, s.noiseE, "%.3f");
    facts.numberIf({"tsukuyomi.hud.debugScreen.factDepth", "Depth"}, s.noiseD, "%.3f");
    facts.numberIf({"tsukuyomi.hud.debugScreen.factRidges", "Ridges"}, s.noiseW, "%.3f");
    const double pv = s.noiseW.available ? peaksAndValleys(s.noiseW.value) : 0.0;
    facts.numberIf({"tsukuyomi.hud.debugScreen.factPeaksValleys", "Peaks/Valleys"}, Value<double>{s.noiseW.available, pv}, "%.3f");
    facts.numberIf({"tsukuyomi.hud.debugScreen.factPrelimSurface", "Prelim Surface"}, s.noisePS, "%.3f");
    if (s.noiseW.available)
        facts.add({"tsukuyomi.hud.debugScreen.factBbPeaksValleys", "(BB) Peaks/Valleys"}, white(biomeBand(translate, biomeBuilderPeaksAndValleys(pv))));
    if (s.noiseC.available)
        facts.add({"tsukuyomi.hud.debugScreen.factBbContinents", "(BB) Continents"}, white(biomeBand(translate, biomeBuilderContinentalness(s.noiseC.value))));
    if (s.noiseE.available)
        facts.add({"tsukuyomi.hud.debugScreen.factBbErosion", "(BB) Erosion"}, white(number("%d", biomeBuilderErosion(s.noiseE.value))));
    if (s.noiseT.available)
        facts.add({"tsukuyomi.hud.debugScreen.factBbTemperature", "(BB) Temperature"}, white(number("%d", biomeBuilderTemperature(s.noiseT.value))));
    if (s.noiseV.available)
        facts.add({"tsukuyomi.hud.debugScreen.factBbHumidity", "(BB) Humidity"}, white(number("%d", biomeBuilderHumidity(s.noiseV.value))));
}

std::string countPair(int first, Value<int> total)
{
    FactValue value;
    value.value(number("%d", first));
    if (total.available) value.text(" / ").value(number("%d", total.value));
    return value.take();
}

void describeChunkRenderStats(const Sample& s, Collector& out, Translate translate)
{
    const Facts facts{out, Group::ChunkRendering, translate};
    if (s.renderedSections.available)
        facts.add({"tsukuyomi.hud.debugScreen.factChunkSections", "Chunk Sections"}, countPair(s.renderedSections.value, s.totalSections));
    facts.numberIf({"tsukuyomi.hud.debugScreen.factViewDistance", "View Distance"}, s.viewDistance, "%d");
    facts.numberIf({"tsukuyomi.hud.debugScreen.factQueued", "Queued"}, s.pendingBuild, "%d");
    facts.numberIf({"tsukuyomi.hud.debugScreen.factAvailBuffers", "Avail Buffers"}, s.freeBuffers, "%d");
}

void describeChunkSourceStats(const Sample& s, Collector& out, Translate translate)
{
    const Facts facts{out, Group::PerformanceImpactors, translate};
    if (s.clientLive.available) {
        const auto live = white(number("%d", s.clientLive.value));
        const Literal name{"tsukuyomi.hud.debugScreen.factClientChunks", "Client Chunks"};
        facts.add(name, s.clientWanted.available
            ? tr(translate, {"tsukuyomi.hud.debugScreen.clientChunksMax", "%s loaded (%s max)"}, {live, white(number("%d", s.clientWanted.value))})
            : tr(translate, {"tsukuyomi.hud.debugScreen.clientChunksLoaded", "%s loaded"}, {live}));
    }
    if (s.clientEntities.available && s.clientEntitySections.available) {
        const auto entities = white(number("%d", s.clientEntities.value));
        const auto sections = white(number("%d", s.clientEntitySections.value));
        const Literal name{"tsukuyomi.hud.debugScreen.factClientEntities", "Client Entities"};
        facts.add(name, s.tickingChunks.available
            ? tr(translate, {"tsukuyomi.hud.debugScreen.clientEntitiesTicking", "%s in %s sections (%s ticking chunks)"},
                 {entities, sections, white(number("%d", s.tickingChunks.value))})
            : tr(translate, {"tsukuyomi.hud.debugScreen.clientEntitiesSections", "%s in %s sections"}, {entities, sections}));
    }
    if (s.serverChunks.available)
        facts.add({"tsukuyomi.hud.debugScreen.factServerChunks", "Server Chunks"},
                  white(number("%d", s.serverChunks.value)) + white(tr(translate, {"tsukuyomi.hud.debugScreen.loadedSuffix", " loaded"})));
    if (s.serverEntities.available && s.serverVisible.available && s.serverSections.available &&
        s.serverWanted.available && s.serverTicking.available) {
        std::string entities = number("%d", s.serverEntities.value);
        for (int value : {s.serverVisible.value, s.serverSections.value, s.serverWanted.value, s.serverTicking.value}) {
            entities += "," + number("%d", value);
        }
        if (s.serverLoad.available) {
            entities += "," + number("%d", s.serverLoad.value);
            if (s.serverUnload.available) entities += "," + number("%d", s.serverUnload.value);
        }
        facts.add({"tsukuyomi.hud.debugScreen.factServerEntities", "Server Entities"}, white(entities));
    }
}

void describeDayCount(const Sample& s, Collector& out, Translate translate)
{
    if (s.dayTime.available)
        Facts{out, Group::Misc, translate}.add({"tsukuyomi.hud.debugScreen.factDay", "Day"}, white(number("%lld", static_cast<long long>(s.dayTime.value / 24000))));
}

void describeEntityRenderStats(const Sample& s, Collector& out, Translate translate)
{
    const Facts facts{out, Group::Misc, translate};
    if (s.renderedEntities.available)
        facts.add({"tsukuyomi.hud.debugScreen.factEntities", "Entities"}, countPair(s.renderedEntities.value, s.totalEntities));
    facts.numberIf({"tsukuyomi.hud.debugScreen.factSimulationDistance", "Simulation Distance"}, s.simulationDistance, "%d");
}

void describeFps(const Sample& s, Collector& out, Translate translate)
{
    if (!s.fps.available) return;
    auto line = tr(translate, {"tsukuyomi.hud.debugScreen.fps", "%s fps"}, {number("%d", s.fps.value)});
    if (s.fpsLimit.available) {
        if (s.fpsLimit.value == 0) line += tr(translate, {"tsukuyomi.hud.debugScreen.fpsUnlimited", " T: inf"});
        else line += tr(translate, {"tsukuyomi.hud.debugScreen.fpsLimit", " T: %s"}, {number("%d", s.fpsLimit.value)});
    }
    if (s.refreshRate.available) {
        if (std::rint(s.refreshRate.value) == s.refreshRate.value)
            line += tr(translate, {"tsukuyomi.hud.debugScreen.refreshRate", " @%sHz"}, {number("%d", static_cast<int>(std::rint(s.refreshRate.value)))});
        else
            line += tr(translate, {"tsukuyomi.hud.debugScreen.refreshRateFraction", " @%sHz"}, {number("%.2f", s.refreshRate.value)});
    }
    out.addPriorityLine(std::move(line));
}

void describeGameVersion(const Sample& s, Collector& out, Translate translate)
{
    if (!s.gameVersion.available || !s.modName.available) return;
    if (s.launchedVersion.available)
        out.addPriorityLine(tr(translate, {"tsukuyomi.hud.debugScreen.gameVersionFull", "Minecraft %s (%s/%s)"}, {s.gameVersion.value, s.launchedVersion.value, s.modName.value}));
    else
        out.addPriorityLine(tr(translate, {"tsukuyomi.hud.debugScreen.gameVersionShort", "Minecraft %s (%s)"}, {s.gameVersion.value, s.modName.value}));
}

void describeGpuUtilization(const Sample& s, Collector& out, Translate translate)
{
    if (!s.gpuPercent.available) return;
    const Facts facts{out, Group::Misc, translate};
    const Literal name{"tsukuyomi.hud.debugScreen.factGpuUtilization", "GPU Utilization"};
    if (s.gpuPercent.value > 100)
        facts.add(name, FactValue{}.value(tr(translate, {"tsukuyomi.hud.debugScreen.gpuFactCapped", "100%"}), 'c').take());
    else
        facts.add(name, tr(translate, {"tsukuyomi.hud.debugScreen.gpuFactValue", "%s%%"}, {white(number("%d", s.gpuPercent.value))}));
}

void describeLightLevels(const Sample& s, Collector& out, Translate translate)
{
    if (!s.skyLight.available || !s.blockLight.available) return;
    Facts{out, Group::Misc, translate}.add({"tsukuyomi.hud.debugScreen.factLight", "Light"},
        tr(translate, {"tsukuyomi.hud.debugScreen.lightFactValue", "%s (%s sky, %s block)"},
           {white(number("%d", std::max(s.skyLight.value, s.blockLight.value))),
            white(number("%d", s.skyLight.value)), white(number("%d", s.blockLight.value))}));
}

std::string difficultyValue(float value)
{
    return white(number("%.2f", std::round(static_cast<double>(value) * 100.0) / 100.0));
}

void describeLocalDifficulty(const Sample& s, Collector& out, Translate translate)
{
    if (!s.localDifficulty.available) return;
    auto value = difficultyValue(s.localDifficulty.value);
    if (s.localDifficultyRaw.available) value = difficultyValue(s.localDifficultyRaw.value) + " // " + value;
    Facts{out, Group::Misc, translate}.add({"tsukuyomi.hud.debugScreen.factLocalDifficulty", "Local Difficulty"}, std::move(value));
}

std::string triplet(std::string_view x, std::string_view y, std::string_view z, std::string_view separator)
{
    return FactValue{}.value(x).text(separator).value(y).text(separator).value(z).take();
}

template <typename T>
bool haveCoordinates(Value<T> x, Value<T> y, Value<T> z)
{
    return x.available && y.available && z.available;
}

constexpr Literal kCoordinates{"tsukuyomi.hud.debugScreen.factCoordinates", "Coordinates"};
constexpr Literal kType{"tsukuyomi.hud.debugScreen.factType", "Type"};

void describeTargetState(const Facts& facts, Value<int> x, Value<int> y, Value<int> z,
                         const TextValue& type, const TextValue (&states)[5])
{
    if (haveCoordinates(x, y, z))
        facts.add(kCoordinates, triplet(number("%d", x.value), number("%d", y.value), number("%d", z.value), ", "));
    facts.textIf(kType, type);

    for (const auto& state : states) {
        if (!state.available) continue;
        const std::string_view line = state.value;
        const auto colon = line.find(": ");
        if (colon == std::string_view::npos || colon == 0 || colon + 2 == line.size()) continue;
        const auto value = line.substr(colon + 2);
        const char color = value == "true" ? 'a' : value == "false" ? 'c' : 'f';
        facts.out.addFact(facts.group, std::string(line.substr(0, colon)), FactValue{}.value(value, color).take());
    }
}

void describeLookingAtBlockState(const Sample& s, Collector& out, Translate translate)
{
    describeTargetState({out, Group::LookingAtBlock, translate}, s.blockX, s.blockY, s.blockZ, s.blockName, s.blockStates);
}

void describeLookingAtFluidState(const Sample& s, Collector& out, Translate translate)
{
    describeTargetState({out, Group::LookingAtFluid, translate}, s.fluidX, s.fluidY, s.fluidZ, s.fluidName, s.fluidStates);
}

void describeLookingAtEntity(const Sample& s, Collector& out, Translate translate)
{
    const Facts facts{out, Group::LookingAtEntity, translate};
    if (haveCoordinates(s.entityX, s.entityY, s.entityZ))
        facts.add(kCoordinates, triplet(number("%.2f", s.entityX.value), number("%.2f", s.entityY.value), number("%.2f", s.entityZ.value), ", "));
    facts.textIf(kType, s.entityName);
}

void addTags(Collector& out, Group group, const TextValue (&tags)[kVariableRows])
{
    for (const auto& tag : tags) {
        if (tag.available) out.addLine(group, tag.value);
    }
}

void describeLookingAtBlockTags(const Sample& s, Collector& out, Translate)
{
    addTags(out, Group::LookingAtBlock, s.blockTags);
}

void describeLookingAtFluidTags(const Sample& s, Collector& out, Translate)
{
    addTags(out, Group::LookingAtFluid, s.fluidTags);
}

void describeLookingAtEntityTags(const Sample& s, Collector& out, Translate)
{
    addTags(out, Group::LookingAtEntity, s.entityTags);
}

void describeMemory(const Sample& s, Collector& out, Translate translate)
{
    const Facts facts{out, Group::Memory, translate};
    if (s.memoryPercent.available && s.privateMegabytes.available && s.totalMegabytes.available)
        facts.add({"tsukuyomi.hud.debugScreen.factUsed", "Used"},
                  tr(translate, {"tsukuyomi.hud.debugScreen.memoryUsedValue", "%s%% %s/%sMiB"},
                     {white(number("%2d", s.memoryPercent.value)), white(number("%03d", s.privateMegabytes.value)),
                      white(number("%03d", s.totalMegabytes.value))}));
    if (s.allocatedPercent.available && s.workingSetMegabytes.available)
        facts.add({"tsukuyomi.hud.debugScreen.factAllocated", "Allocated"},
                  tr(translate, {"tsukuyomi.hud.debugScreen.memoryAllocatedValue", "%s%% %sMiB"},
                     {white(number("%2d", s.allocatedPercent.value)), white(number("%03d", s.workingSetMegabytes.value))}));
}

void describeParticleRenderStats(const Sample& s, Collector& out, Translate translate)
{
    Facts{out, Group::PerformanceImpactors, translate}.numberIf({"tsukuyomi.hud.debugScreen.factParticles", "Particles"}, s.particleTotal, "%d");
}

void describePlayerPosition(const Sample& s, Collector& out, Translate translate)
{
    const Facts facts{out, Group::Position, translate};
    if (haveCoordinates(s.x, s.y, s.z)) {
        facts.add({"tsukuyomi.hud.debugScreen.factXyz", "XYZ"}, triplet(number("%.3f", s.x.value), number("%.5f", s.y.value), number("%.3f", s.z.value), " / "));
        const int bx = floorInt(s.x.value), by = floorInt(s.y.value), bz = floorInt(s.z.value);
        facts.add({"tsukuyomi.hud.debugScreen.factBlock", "Block"}, triplet(number("%d", bx), number("%d", by), number("%d", bz), " "));
        auto chunk = triplet(number("%d", floorDiv16(bx)), number("%d", floorDiv16(by)), number("%d", floorDiv16(bz)), " ");
        if (s.subChunkKey.available) {
            const auto key = white(s.subChunkKey.value);
            if (s.subChunkFile.available)
                chunk += tr(translate, {"tsukuyomi.hud.debugScreen.chunkFile", " [%s in %s]"}, {key, white(s.subChunkFile.value)});
            else
                chunk += " [" + key + "]";
        }
        facts.add({"tsukuyomi.hud.debugScreen.factChunk", "Chunk"}, std::move(chunk));
    }
    if (s.yaw.available && s.pitch.available) {
        const auto& direction = kDirections[static_cast<int>(facingOf(s.yaw.value))];
        facts.add({"tsukuyomi.hud.debugScreen.factFacing", "Facing"},
                  tr(translate, {"tsukuyomi.hud.debugScreen.facingFactValue", "%s (%s) (%s / %s)"},
                     {white(tr(translate, direction.name)), white(tr(translate, direction.axis)),
                      white(number("%.1f", s.yaw.value)), white(number("%.1f", s.pitch.value))}));
    }
    if (s.dimensionId.available) {
        if (const char* dimension = dimensionName(s.dimensionId.value))
            facts.add({"tsukuyomi.hud.debugScreen.factDimension", "Dimension"}, white(dimension));
    }
    if (s.forcedChunks.available && s.forcedChunks.value > 0)
        facts.add({"tsukuyomi.hud.debugScreen.factForcedChunks", "Forced Chunks"}, white(number("%d", s.forcedChunks.value)));
}

void describePlayerSectionPosition(const Sample& s, Collector& out, Translate translate)
{
    if (haveCoordinates(s.x, s.y, s.z))
        Facts{out, Group::Position, translate}.add({"tsukuyomi.hud.debugScreen.factSectionRelative", "Section-Relative"},
            white(formatSection(floorInt(s.x.value), floorInt(s.y.value), floorInt(s.z.value))));
}

void describePlayerSpeed(const Sample& s, Collector& out, Translate translate)
{
    if (s.speed.available)
        Facts{out, Group::Position, translate}.add({"tsukuyomi.hud.debugScreen.factSpeed", "Speed"},
            tr(translate, {"tsukuyomi.hud.debugScreen.speedFactValue", "%s blocks/tick"}, {white(number("%.3f", s.speed.value))}));
}

void describeSimplePerformanceImpactors(const Sample& s, Collector& out, Translate translate)
{
    const Facts facts{out, Group::PerformanceImpactors, translate};
    if (s.filtering.available) {
        const std::string_view value(s.filtering.value);
        const auto filtering = value == "None" ? tr(translate, {"tsukuyomi.hud.debugScreen.filteringNone", "None"}) :
                               value == "Texel AA" ? tr(translate, {"tsukuyomi.hud.debugScreen.texelAa", "Texel AA"}) : std::string(value);
        facts.add({"tsukuyomi.hud.debugScreen.factFiltering", "Filtering"}, white(filtering));
    }
    if (s.terrainRendering.available) {
        constexpr Literal modes[] = {
            {"tsukuyomi.hud.debugScreen.graphicsSimple", "Simple"},
            {"tsukuyomi.hud.debugScreen.graphicsFancy", "Fancy"},
            {"tsukuyomi.hud.debugScreen.graphicsVibrant", "Vibrant Visuals"},
            {"tsukuyomi.hud.debugScreen.graphicsRayTraced", "Ray Traced"},
        };
        std::string mode = s.terrainRendering.value;
        for (const auto& literal : modes) {
            if (mode == literal.english) {
                mode = tr(translate, literal);
                break;
            }
        }
        facts.add({"tsukuyomi.hud.debugScreen.factTerrainRendering", "Terrain Rendering"}, white(mode));
    }
}

void describeSoundCache(const Sample& s, Collector& out, Translate translate)
{
    if (s.soundCacheBuffers.available && s.soundCacheMebibytes.available)
        Facts{out, Group::Misc, translate}.add({"tsukuyomi.hud.debugScreen.factSoundCache", "Sound Cache"},
            tr(translate, {"tsukuyomi.hud.debugScreen.soundCacheFactValue", "%s buffers, %s MiB"},
               {white(number("%d", s.soundCacheBuffers.value)), white(number("%d", s.soundCacheMebibytes.value))}));
}

void describeSoundMood(const Sample& s, Collector& out, Translate translate)
{
    if (!s.staticSounds.available || !s.staticSoundCap.available) return;
    const auto count = white(number("%d", s.staticSounds.value));
    const auto cap = white(number("%d", s.staticSoundCap.value));
    auto value = s.streamingSounds.available
        ? tr(translate, {"tsukuyomi.hud.debugScreen.soundsWithStreaming", "%s/%s static + %s streaming"},
             {count, cap, white(number("%d", s.streamingSounds.value))})
        : tr(translate, {"tsukuyomi.hud.debugScreen.soundsStatic", "%s/%s static"}, {count, cap});
    Facts{out, Group::Misc, translate}.add({"tsukuyomi.hud.debugScreen.factSounds", "Sounds"}, std::move(value));
}

bool digits(std::string_view text)
{
    return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

std::string displayValue(std::string_view text, bool window, Translate translate)
{
    const auto times = text.find('x');
    const auto open = text.find(" (");
    if (times == std::string_view::npos || open == std::string_view::npos || times >= open || !text.ends_with(')'))
        return white(text);
    const auto width = text.substr(0, times);
    const auto height = text.substr(times + 1, open - times - 1);
    auto detail = text.substr(open + 2, text.size() - open - 3);
    if (!digits(width) || !digits(height) || detail.empty()) return white(text);

    constexpr std::string_view suffix = "x pixel density";
    if (window) {
        if (!detail.ends_with(suffix)) return white(text);
        detail.remove_suffix(suffix.size());
        const auto dot = detail.find('.');
        if (!(dot == std::string_view::npos ? digits(detail) : digits(detail.substr(0, dot)) && digits(detail.substr(dot + 1))))
            return white(text);
    }

    const auto format = window ? Literal{"tsukuyomi.hud.debugScreen.windowFactValue", "%sx%s (%sx pixel density)"}
                               : Literal{"tsukuyomi.hud.debugScreen.displayFactValue", "%sx%s (%s)"};
    return tr(translate, format, {white(width), white(height), white(detail)});
}

void describeSystemSpecs(const Sample& s, Collector& out, Translate translate)
{
    const Facts facts{out, Group::SystemSpecs, translate};
    facts.textIf({"tsukuyomi.hud.debugScreen.factCpu", "CPU"}, s.cpu);
    if (s.display.available)
        facts.add({"tsukuyomi.hud.debugScreen.factDisplay", "Display"}, displayValue(s.display.value, false, translate));
    if (s.window.available)
        facts.add({"tsukuyomi.hud.debugScreen.factWindow", "Window"}, displayValue(s.window.value, true, translate));
    if (s.graphicsCard.available) out.addLine(Group::SystemSpecs, s.graphicsCard.value);
    if (s.graphicsApi.available) out.addLine(Group::SystemSpecs, s.graphicsApi.value);
}

void describeTps(const Sample& s, Collector& out, Translate translate)
{
    const Facts facts{out, Group::Misc, translate};
    const Literal name{"tsukuyomi.hud.debugScreen.factServer", "Server"};
    if (s.localServer.available && s.localServer.value) {
        auto value = white(tr(translate, {"tsukuyomi.hud.debugScreen.serverIntegrated", "Integrated"}));
        if (s.millisecondsPerTick.available)
            value = tr(translate, {"tsukuyomi.hud.debugScreen.serverTiming", "%s @ %s/%s ms"},
                       {value, white(number("%.1f", s.millisecondsPerTick.value)), white("50.0")});
        facts.add(name, std::move(value));
    } else if (s.serverBrand.available) {
        facts.add(name, FactValue{}.text("\"").value(s.serverBrand.value).text("\"").take());
    }
    if (s.packetsUpPerTick.available && s.packetsDownPerTick.available)
        facts.add({"tsukuyomi.hud.debugScreen.factPackets", "Packets"},
                  tr(translate, {"tsukuyomi.hud.debugScreen.packetsFactValue", "%s tx, %s rx"},
                     {white(number("%d", s.packetsUpPerTick.value)), white(number("%d", s.packetsDownPerTick.value))}));
}

void describeFoodStats(const Sample& s, Collector& out, Translate translate)
{
    if (!s.foodHunger.available || !s.foodSaturation.available || !s.foodExhaustion.available
        || !std::isfinite(s.foodSaturation.value) || !std::isfinite(s.foodExhaustion.value)) return;
    auto sat = number("%.2f", static_cast<double>(s.foodSaturation.value));
    while (sat.back() == '0') sat.pop_back();
    if (sat.back() == '.') sat.pop_back();
    out.addLine(Group::AppleSkin,
                tr(translate, {"tsukuyomi.hud.debugScreen.food", "hunger: %s, sat: %s, exh: %s/%s"},
                   {number("%d", s.foodHunger.value), sat, number("%.2f", static_cast<double>(s.foodExhaustion.value)),
                    number("%g", static_cast<double>(appleskin::kExhaustionThreshold))}));
}

}

void describeElement(const char* id, const Sample& s, Collector& out, Translate translate)
{
    struct Entry {
        const char* id;
        void (*describe)(const Sample&, Collector&, Translate);
    };
    static constexpr Entry entries[] = {
        {"biome", describeBiome},
        {"chunk_generation_stats", describeChunkGenerationStats},
        {"chunk_render_stats", describeChunkRenderStats},
        {"chunk_source_stats", describeChunkSourceStats},
        {"day_count", describeDayCount},
        {"entity_render_stats", describeEntityRenderStats},
        {"food_stats", describeFoodStats},
        {"fps", describeFps},
        {"game_version", describeGameVersion},
        {"gpu_utilization", describeGpuUtilization},
        {"light_levels", describeLightLevels},
        {"local_difficulty", describeLocalDifficulty},
        {"looking_at_block_state", describeLookingAtBlockState},
        {"looking_at_block_tags", describeLookingAtBlockTags},
        {"looking_at_entity", describeLookingAtEntity},
        {"looking_at_entity_tags", describeLookingAtEntityTags},
        {"looking_at_fluid_state", describeLookingAtFluidState},
        {"looking_at_fluid_tags", describeLookingAtFluidTags},
        {"memory", describeMemory},
        {"particle_render_stats", describeParticleRenderStats},
        {"player_position", describePlayerPosition},
        {"player_section_position", describePlayerSectionPosition},
        {"player_speed", describePlayerSpeed},
        {"simple_performance_impactors", describeSimplePerformanceImpactors},
        {"sound_cache", describeSoundCache},
        {"sound_mood", describeSoundMood},
        {"system_specs", describeSystemSpecs},
        {"tps", describeTps},
    };
    static_assert(std::size(entries) == dbgscreen::kElementCount);
    static_assert([] {
        for (int i = 0; i < dbgscreen::kElementCount; ++i)
            if (dbgscreen::indexOfElement(entries[i].id) != i) return false;
        return true;
    }());
    const int index = dbgscreen::indexOfElement(id);
    if (index >= 0) entries[index].describe(s, out, translate);
}

}
