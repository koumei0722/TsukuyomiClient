#pragma once

#include "render/DebugLine.h"

#include <cstdint>
#include <vector>
#include <string>

namespace tsukuyomi::worldmesh {

struct WorldTag {
    double pos[3]{};
    std::string text;
    float textRgba[4]{};
    float backRgba[4]{};
    int minHalfWidth = 0;
    float size = 1.0F;
    float lift = 0.0F;
    bool appendDistance = false;
    bool fixedSize = false;
    bool depthTested = false;
    enum class Marker : std::uint8_t { None, Diamond, Hollow };
    Marker marker = Marker::None;
};
enum class TagSource : int { Waypoints = 0, RedstoneSignal = 1, Count };
void setWorldTags(std::vector<WorldTag> tags, TagSource source = TagSource::Waypoints);
bool worldTagsAvailable();

enum class LineSource : int { DebugKeys = 0, Schematica = 1, AreaSelection = 2, FlexiblePlacement = 3, LightOverlay = 4, LiquidView = 5, WorldEdit, BlockHighlight, Count };
void setDebugLines(LineSource source, std::vector<DebugLine> lines);
void setDebugFills(LineSource source, std::vector<DebugFill> fills);

bool installHooks();

void report();

void shutdown();

}
