#include "game/DebugScreenText.h"
#include "core/Strings.h"
#include "game/AppleSkinMath.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace tsukuyomi::dbgtext {

namespace {

template <typename T>
std::string number(const char* format, T value)
{
    char text[kLineBytes]{};
    std::snprintf(text, sizeof(text), format, value);
    return text;
}

std::string tr(displaytext::Translate translate, std::string_view id, std::string_view english,
               const std::vector<std::string>& params = {})
{
    return displaytext::show(translate, "tsukuyomi.hud.debugScreen." + std::string(id), english, params);
}

bool add(char out[][kLineBytes], int maxRows, int& rows, std::string_view text)
{
    if (out == nullptr || rows >= maxRows) return false;
    copyUtf8(out[rows++], kLineBytes, text);
    return true;
}

void append(char line[kLineBytes], std::string_view text)
{
    const std::size_t used = std::strlen(line);
    copyUtf8(line + used, kLineBytes - used, text);
}

int tags(const TextValue* values, int count, char out[][kLineBytes], int maxRows)
{
    int rows = 0;
    for (int i = 0; i < count; ++i)
        if (values[i].available) add(out, maxRows, rows, values[i].value);
    return rows;
}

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

void colorBoolean(char line[kLineBytes])
{
    const std::size_t len = std::strlen(line);
    constexpr const char* kTrueSuffix = ": true";
    constexpr const char* kFalseSuffix = ": false";
    constexpr std::size_t kTrueSuffixLen = 6;
    constexpr std::size_t kFalseSuffixLen = 7;
    const char* code = nullptr;
    std::size_t wordLen = 0;
    if (len >= kTrueSuffixLen && std::strcmp(line + len - kTrueSuffixLen, kTrueSuffix) == 0) {
        code = "§a";
        wordLen = 4;
    } else if (len >= kFalseSuffixLen && std::strcmp(line + len - kFalseSuffixLen, kFalseSuffix) == 0) {
        code = "§c";
        wordLen = 5;
    } else {
        return;
    }
    const std::size_t insertAt = len - wordLen;
    const std::size_t codeLen = std::strlen(code);
    if (len + codeLen >= kLineBytes) return;
    std::memmove(line + insertAt + codeLen, line + insertAt, wordLen + 1);
    std::memcpy(line + insertAt, code, codeLen);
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
    {{"tsukuyomi.hud.debugScreen.south", "south"}, {"tsukuyomi.hud.debugScreen.positiveZ", "positive Z"}},
    {{"tsukuyomi.hud.debugScreen.west", "west"}, {"tsukuyomi.hud.debugScreen.negativeX", "negative X"}},
    {{"tsukuyomi.hud.debugScreen.north", "north"}, {"tsukuyomi.hud.debugScreen.negativeZ", "negative Z"}},
    {{"tsukuyomi.hud.debugScreen.east", "east"}, {"tsukuyomi.hud.debugScreen.positiveX", "positive X"}},
};
}

void formatSection(int blockX, int blockY, int blockZ, char out[kLineBytes], displaytext::Translate translate)
{
    if (out != nullptr) copyUtf8(out, kLineBytes, tr(translate, "section", "Section-relative: %s %s %s", {number("%02d", blockX & 15), number("%02d", blockY & 15), number("%02d", blockZ & 15)}));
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

int formatBiome(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    int n = 0;
    if (s.biome.available) add(out, maxRows, n, tr(translate, "biome", "Biome: %s", {s.biome.value}));
    return n;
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

int formatChunkGenerationStats(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{

    if (!(s.noiseT.available && s.noiseV.available && s.noiseC.available && s.noiseE.available && s.noiseD.available
          && s.noiseW.available))
        return 0;
    const double pv = peaksAndValleys(s.noiseW.value);
    char line[kLineBytes]{};
    copyUtf8(line, sizeof(line), tr(translate, "density", "Density"));
    if (s.noiseN.available) append(line, tr(translate, "densityLabel", " %s: %s", {"N", number("%.3f", s.noiseN.value)}));
    append(line, tr(translate, "densityLabel", " %s: %s", {"T", number("%.3f", s.noiseT.value)}));
    append(line, tr(translate, "densityLabel", " %s: %s", {"V", number("%.3f", s.noiseV.value)}));
    append(line, tr(translate, "densityLabel", " %s: %s", {"C", number("%.3f", s.noiseC.value)}));
    append(line, tr(translate, "densityLabel", " %s: %s", {"E", number("%.3f", s.noiseE.value)}));
    append(line, tr(translate, "densityLabel", " %s: %s", {"D", number("%.3f", s.noiseD.value)}));
    append(line, tr(translate, "densityLabel", " %s: %s", {"W", number("%.3f", s.noiseW.value)}));
    append(line, tr(translate, "densityLabel", " %s: %s", {"PV", number("%.3f", pv)}));
    if (s.noisePS.available) append(line, tr(translate, "densityLabel", " %s: %s", {"PS", number("%.3f", s.noisePS.value)}));
    int n = 0;
    add(out, maxRows, n, line);
    add(out, maxRows, n, tr(translate, "biomeBuilder", "Biome builder PV: %s C: %s E: %s T: %s H: %s", {biomeBand(translate, biomeBuilderPeaksAndValleys(pv)), biomeBand(translate, biomeBuilderContinentalness(s.noiseC.value)), number("%d", biomeBuilderErosion(s.noiseE.value)), number("%d", biomeBuilderTemperature(s.noiseT.value)), number("%d", biomeBuilderHumidity(s.noiseV.value))}));
    return n;
}

int formatChunkRenderStats(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (!s.renderedSections.available) return 0;
    int n = 0;
    if (s.totalSections.available) {
        if (!add(out, maxRows, n, tr(translate, "chunkRender", "C: %s/%s", {number("%d", s.renderedSections.value), number("%d", s.totalSections.value)}))) return 0;
    } else if (!add(out, maxRows, n, tr(translate, "chunkRenderPartial", "C: %s", {number("%d", s.renderedSections.value)}))) return 0;
    char* line = out[0];

    if (s.viewDistance.available) {
        const std::string spectator = (s.spectator.available && s.spectator.value != 0) ? tr(translate, "spectator", "(s) ") : "";
        append(line, tr(translate, "viewDistance", " %sD: %s", {spectator, number("%d", s.viewDistance.value)}));
    }
    if (s.pendingBuild.available) append(line, tr(translate, "pendingBuild", ", pC: %s", {number("%03d", s.pendingBuild.value)}));
    if (s.freeBuffers.available) append(line, tr(translate, "freeBuffers", ", aB: %s", {number("%02d", s.freeBuffers.value)}));
    return n;
}

int formatChunkSourceStats(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    int n = 0;
    if (s.clientWanted.available && s.clientLive.available &&
        s.clientEntities.available && s.clientEntitySections.available &&
        add(out, maxRows, n, tr(translate, "chunkSource", "Chunks[C] W: %s, %s E: %s,%s", {number("%d", s.clientWanted.value), number("%d", s.clientLive.value), number("%d", s.clientEntities.value), number("%d", s.clientEntitySections.value)}))) {
        if (s.tickingChunks.available) append(out[n - 1], "," + number("%d", s.tickingChunks.value));
    }

    if (s.serverChunks.available && add(out, maxRows, n, tr(translate, "serverSource", "Chunks[S] W: %s", {number("%d", s.serverChunks.value)}))) {
        char* line = out[n - 1];
        if (s.serverEntities.available && s.serverVisible.available && s.serverSections.available &&
            s.serverWanted.available && s.serverTicking.available) {
            append(line, tr(translate, "serverEntities", " E: %s,%s,%s,%s,%s", {number("%d", s.serverEntities.value), number("%d", s.serverVisible.value), number("%d", s.serverSections.value), number("%d", s.serverWanted.value), number("%d", s.serverTicking.value)}));
            if (s.serverLoad.available) {
                append(line, "," + number("%d", s.serverLoad.value));
                if (s.serverUnload.available) append(line, "," + number("%d", s.serverUnload.value));
            }
        }
    }
    return n;
}

int formatDayCount(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    int n = 0;
    if (s.dayTime.available) add(out, maxRows, n, tr(translate, "day", "Day #%s", {number("%lld", static_cast<long long>(s.dayTime.value / 24000))}));
    return n;
}

int formatEntityRenderStats(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (!s.renderedEntities.available) return 0;
    int n = 0;
    if (s.totalEntities.available) add(out, maxRows, n, tr(translate, "entity", "E: %s/%s", {number("%d", s.renderedEntities.value), number("%d", s.totalEntities.value)}));
    else add(out, maxRows, n, tr(translate, "entityPartial", "E: %s", {number("%d", s.renderedEntities.value)}));
    if (n && s.simulationDistance.available) append(out[0], tr(translate, "simulationDistance", ", SD: %s", {number("%d", s.simulationDistance.value)}));
    return n;
}

int formatFps(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (!s.fps.available) return 0;

    int n = 0;
    if (!add(out, maxRows, n, tr(translate, "fps", "%s fps", {number("%d", s.fps.value)}))) return n;
    if (s.fpsLimit.available) {
        if (s.fpsLimit.value == 0) append(out[0], tr(translate, "fpsUnlimited", " T: inf"));
        else append(out[0], tr(translate, "fpsLimit", " T: %s", {number("%d", s.fpsLimit.value)}));
    }
    if (s.refreshRate.available) {
        if (std::rint(s.refreshRate.value) == s.refreshRate.value)
            append(out[0], tr(translate, "refreshRate", " @%sHz", {number("%d", static_cast<int>(std::rint(s.refreshRate.value)))}));
        else append(out[0], tr(translate, "refreshRateFraction", " @%sHz", {number("%.2f", s.refreshRate.value)}));
    }
    return n;
}

int formatGameVersion(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate)
{

    if (!s.gameVersion.available || !s.modName.available) return 0;
    int n = 0;
    if (s.launchedVersion.available) add(out, maxRows, n, "Minecraft " + std::string(s.gameVersion.value) + " (" + std::string(s.launchedVersion.value) + "/" + std::string(s.modName.value) + ")");
    else add(out, maxRows, n, "Minecraft " + std::string(s.gameVersion.value) + " (" + std::string(s.modName.value) + ")");
    return n;
}

int formatGpuUtilization(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    int n = 0;
    if (s.gpuPercent.available) {
        if (s.gpuPercent.value > 100) add(out, maxRows, n, tr(translate, "gpuCapped", "GPU: §c100%"));
        else add(out, maxRows, n, tr(translate, "gpu", "GPU: %s%%", {number("%d", s.gpuPercent.value)}));
    }
    return n;
}

int formatLightLevels(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (!s.skyLight.available || !s.blockLight.available) return 0;
    int n = 0;
    add(out, maxRows, n, tr(translate, "light", "Client Light: %s (%s sky, %s block)", {number("%d", std::max(s.skyLight.value, s.blockLight.value)), number("%d", s.skyLight.value), number("%d", s.blockLight.value)}));
    return n;
}

bool regionalRaw(int difficulty, float clamped, float xmm3, float& raw)
{
    if (difficulty < 0) return false;

    if (difficulty == 0) raw = 0.0f;
    else if (std::bit_cast<std::uint32_t>(xmm3) == std::bit_cast<std::uint32_t>(clamped)) {

        raw = clamped * 2.0f + 2.0f;
    } else raw = xmm3;
    return std::isfinite(raw) && raw >= 0.0f && raw <= 10.0f;
}

int formatLocalDifficulty(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (!s.localDifficulty.available) return 0;
    int n = 0;

    const double rounded = std::round(static_cast<double>(s.localDifficulty.value) * 100.0) / 100.0;
    if (s.localDifficultyRaw.available) {
        const double roundedRaw = std::round(static_cast<double>(s.localDifficultyRaw.value) * 100.0) / 100.0;
        add(out, maxRows, n, tr(translate, "localDifficultyRaw", "Local Difficulty: %s // %s", {number("%.2f", roundedRaw), number("%.2f", rounded)}));
    } else add(out, maxRows, n, tr(translate, "localDifficulty", "Local Difficulty: %s", {number("%.2f", rounded)}));
    return n;
}

int formatLookingAtBlockState(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (!s.blockX.available || !s.blockY.available || !s.blockZ.available) return 0;
    int n = 0;
    add(out, maxRows, n, tr(translate, "targetedBlock", "Targeted Block: %s, %s, %s", {number("%d", s.blockX.value), number("%d", s.blockY.value), number("%d", s.blockZ.value)}));
    if (s.blockName.available) add(out, maxRows, n, s.blockName.value);
    for (const TextValue& state : s.blockStates) {
        if (state.available && add(out, maxRows, n, state.value)) colorBoolean(out[n - 1]);
    }
    return n;
}

int formatLookingAtBlockTags(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate)
{
    return tags(s.blockTags, kVariableRows, out, maxRows);
}

int formatLookingAtEntity(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (!s.entityName.available) return 0;
    int n = 0;
    add(out, maxRows, n, tr(translate, "targetedEntity", "Targeted Entity"));
    add(out, maxRows, n, s.entityName.value);
    return n;
}

int formatLookingAtEntityTags(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate)
{
    return tags(s.entityTags, kVariableRows, out, maxRows);
}

int formatLookingAtFluidState(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (!s.fluidX.available || !s.fluidY.available || !s.fluidZ.available) return 0;
    int n = 0;
    add(out, maxRows, n, tr(translate, "targetedFluid", "Targeted Fluid: %s, %s, %s", {number("%d", s.fluidX.value), number("%d", s.fluidY.value), number("%d", s.fluidZ.value)}));
    if (s.fluidName.available) add(out, maxRows, n, s.fluidName.value);
    for (const TextValue& state : s.fluidStates) {
        if (state.available && add(out, maxRows, n, state.value)) colorBoolean(out[n - 1]);
    }

    return n;
}

int formatLookingAtFluidTags(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate)
{
    return tags(s.fluidTags, kVariableRows, out, maxRows);
}

int formatMemory(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    int n = 0;
    if (s.memoryPercent.available && s.privateMegabytes.available && s.totalMegabytes.available)
        add(out, maxRows, n, tr(translate, "mem", "Mem: %s%% %s/%sMiB", {number("%2d", s.memoryPercent.value), number("%03d", s.privateMegabytes.value), number("%03d", s.totalMegabytes.value)}));
    if (s.allocatedPercent.available && s.workingSetMegabytes.available)
        add(out, maxRows, n, tr(translate, "allocated", "Allocated: %s%% %sMiB", {number("%2d", s.allocatedPercent.value), number("%03d", s.workingSetMegabytes.value)}));
    return n;
}

int formatParticleRenderStats(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    int n = 0;
    if (s.particleTotal.available) add(out, maxRows, n, tr(translate, "particle", "P: T %s", {number("%d", s.particleTotal.value)}));

    return n;
}

int formatPlayerPosition(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    int n = 0;
    if (s.x.available && s.y.available && s.z.available) {
        add(out, maxRows, n, tr(translate, "xyz", "XYZ: %s / %s / %s", {number("%.3f", s.x.value), number("%.5f", s.y.value), number("%.3f", s.z.value)}));
        const int bx = floorInt(s.x.value), by = floorInt(s.y.value), bz = floorInt(s.z.value);
        add(out, maxRows, n, tr(translate, "block", "Block: %s %s %s", {number("%d", bx), number("%d", by), number("%d", bz)}));
        const int cx = floorDiv16(bx), cy = floorDiv16(by), cz = floorDiv16(bz);
        const bool chunkAdded = add(out, maxRows, n, tr(translate, "chunk", "Chunk: %s %s %s", {number("%d", cx), number("%d", cy), number("%d", cz)}));
        if (chunkAdded && s.dimensionId.available && s.subChunkKey.available) {
            if (s.subChunkFile.available)
                append(out[n - 1], tr(translate, "chunkFile", " [%s in %s]", {s.subChunkKey.value, s.subChunkFile.value}));
            else
                append(out[n - 1], " [" + std::string(s.subChunkKey.value) + "]");
        }
    }
    if (s.yaw.available && s.pitch.available) {
        const Facing facing = facingOf(s.yaw.value);
        const auto& direction = kDirections[static_cast<int>(facing)];
        add(out, maxRows, n, tr(translate, "facing", "Facing: %s (Towards %s) (%s / %s)", {
            displaytext::show(translate, direction.name.key, direction.name.english),
            displaytext::show(translate, direction.axis.key, direction.axis.english),
            number("%.1f", s.yaw.value), number("%.1f", s.pitch.value)}));
    }
    if (s.dimensionId.available) {
        const char* dimension = dimensionName(s.dimensionId.value);
        if (dimension != nullptr) {

            if (add(out, maxRows, n, dimension) && s.forcedChunks.available)
                append(out[n - 1], tr(translate, "forcedChunks", " FC: %s", {number("%d", s.forcedChunks.value)}));
        }
    }
    return n;
}

int formatPlayerSectionPosition(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (!s.x.available || !s.y.available || !s.z.available) return 0;
    int n = 0;
    if (out != nullptr && maxRows > 0) {
        formatSection(floorInt(s.x.value), floorInt(s.y.value), floorInt(s.z.value), out[0], translate);
        n = 1;
    }
    return n;
}

int formatPlayerSpeed(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    int n = 0;
    if (s.speed.available) add(out, maxRows, n, tr(translate, "speed", "Speed: %s blocks/tick", {number("%.3f", s.speed.value)}));
    return n;
}

int formatSimplePerformanceImpactors(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    int n = 0;
    if (s.filtering.available) {
        const std::string_view value(s.filtering.value);
        const auto filtering = value == "None" ? tr(translate, "filteringNone", "None") :
                               value == "Texel AA" ? tr(translate, "texelAa", "Texel AA") : std::string(value);
        add(out, maxRows, n, tr(translate, "filtering", "Filtering: %s", {filtering}));
    }

    if (s.terrainRendering.available) {
        constexpr displaytext::Literal modes[] = {
            {"tsukuyomi.hud.debugScreen.graphicsSimple", "Simple"}, {"tsukuyomi.hud.debugScreen.graphicsFancy", "Fancy"},
            {"tsukuyomi.hud.debugScreen.graphicsVibrant", "Vibrant Visuals"}, {"tsukuyomi.hud.debugScreen.graphicsRayTraced", "Ray Traced"}
        };
        std::string mode = s.terrainRendering.value;
        for (const auto& [key, english] : modes) {
            if (mode == english) { mode = displaytext::show(translate, key, english); break; }
        }
        add(out, maxRows, n, tr(translate, "terrainRendering", "Terrain Rendering: %s", {mode}));
    }
    return n;
}

int formatSoundCache(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{

    if (!s.soundCacheBuffers.available || !s.soundCacheMebibytes.available) return 0;
    int n = 0;
    add(out, maxRows, n, tr(translate, "soundCache", "Sound cache: %s buffers, %s MiB", {number("%d", s.soundCacheBuffers.value), number("%d", s.soundCacheMebibytes.value)}));
    return n;
}

int formatSoundMood(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (!s.staticSounds.available || !s.staticSoundCap.available) return 0;
    int n = 0;
    add(out, maxRows, n, tr(translate, "sounds", "Sounds: %s/%s", {number("%d", s.staticSounds.value), number("%d", s.staticSoundCap.value)}));
    if (!n) return 0;
    if (s.streamingSounds.available) append(out[0], " + " + number("%d", s.streamingSounds.value));

    return n;
}

int formatSystemSpecs(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    int n = 0;
    if (s.cpu.available) add(out, maxRows, n, tr(translate, "cpu", "CPU: %s", {s.cpu.value}));
    if (s.display.available) add(out, maxRows, n, tr(translate, "display", "Display: %s", {s.display.value}));
    if (s.window.available) add(out, maxRows, n, tr(translate, "window", "Window: %s", {s.window.value}));
    if (s.graphicsCard.available) add(out, maxRows, n, s.graphicsCard.value);
    if (s.graphicsApi.available) add(out, maxRows, n, s.graphicsApi.value);
    return n;
}

int formatTps(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{

    int n = 0;
    if (s.localServer.available && s.localServer.value) {
        if (!add(out, maxRows, n, tr(translate, "integratedServer", "Integrated server"))) return n;
        if (s.millisecondsPerTick.available) append(out[0], tr(translate, "tickTime", " @ %s/50.0 ms", {number("%.1f", s.millisecondsPerTick.value)}));
    } else {
        if (!s.serverBrand.available || !add(out, maxRows, n, tr(translate, "externalServer", "\"%s\" server", {s.serverBrand.value}))) return 0;
    }
    if (s.packetsUpPerTick.available) append(out[0], tr(translate, "packetsSent", ", %s tx", {number("%d", s.packetsUpPerTick.value)}));
    if (s.packetsDownPerTick.available) append(out[0], tr(translate, "packetsReceived", ", %s rx", {number("%d", s.packetsDownPerTick.value)}));
    return n;
}

int formatFoodStats(const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (!s.foodHunger.available || !s.foodSaturation.available || !s.foodExhaustion.available
        || !std::isfinite(s.foodSaturation.value) || !std::isfinite(s.foodExhaustion.value)) return 0;
    char sat[32]{};
    std::snprintf(sat, sizeof sat, "%.2f", static_cast<double>(s.foodSaturation.value));

    std::size_t length = std::strlen(sat);
    while (length > 0 && sat[length - 1] == '0') sat[--length] = '\0';
    if (length > 0 && sat[length - 1] == '.') sat[--length] = '\0';
    int n = 0;
    add(out, maxRows, n, tr(translate, "food", "hunger: %s, sat: %s, exh: %s/%s", {number("%d", s.foodHunger.value), sat, number("%.2f", static_cast<double>(s.foodExhaustion.value)), number("%g", static_cast<double>(appleskin::kExhaustionThreshold))}));
    return n;
}

int formatElement(const char* id, const Sample& s, char out[][kLineBytes], int maxRows, displaytext::Translate translate)
{
    if (id == nullptr) {
        return 0;
    }
    struct Entry {
        const char* id;
        int (*fn)(const Sample&, char[][kLineBytes], int, displaytext::Translate);
    };
    static constexpr Entry kTable[] = {
        {"biome", formatBiome},
        {"chunk_generation_stats", formatChunkGenerationStats},
        {"chunk_render_stats", formatChunkRenderStats},
        {"chunk_source_stats", formatChunkSourceStats},
        {"day_count", formatDayCount},
        {"entity_render_stats", formatEntityRenderStats},
        {"food_stats", formatFoodStats},
        {"fps", formatFps},
        {"game_version", formatGameVersion},
        {"gpu_utilization", formatGpuUtilization},
        {"light_levels", formatLightLevels},
        {"local_difficulty", formatLocalDifficulty},
        {"looking_at_block_state", formatLookingAtBlockState},
        {"looking_at_block_tags", formatLookingAtBlockTags},
        {"looking_at_entity", formatLookingAtEntity},
        {"looking_at_entity_tags", formatLookingAtEntityTags},
        {"looking_at_fluid_state", formatLookingAtFluidState},
        {"looking_at_fluid_tags", formatLookingAtFluidTags},
        {"memory", formatMemory},
        {"particle_render_stats", formatParticleRenderStats},
        {"player_position", formatPlayerPosition},
        {"player_section_position", formatPlayerSectionPosition},
        {"player_speed", formatPlayerSpeed},
        {"simple_performance_impactors", formatSimplePerformanceImpactors},
        {"sound_cache", formatSoundCache},
        {"sound_mood", formatSoundMood},
        {"system_specs", formatSystemSpecs},
        {"tps", formatTps},
    };
    static_assert(sizeof kTable / sizeof kTable[0] == 28);
    for (const Entry& entry : kTable) {
        if (std::strcmp(entry.id, id) == 0) {
            return entry.fn(s, out, maxRows, translate);
        }
    }
    return 0;
}

}
