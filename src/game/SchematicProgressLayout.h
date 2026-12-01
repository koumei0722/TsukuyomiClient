#pragma once

#include <cstdint>
#include "core/DisplayText.h"
#include <string>

namespace tsukuyomi::schemprogress {

inline constexpr int kShownBoolSlot = 650;
inline constexpr int kLayerBoolSlot = 651;
inline constexpr int kTotalRatioSlot = 650;
inline constexpr int kLayerRatioSlot = 651;
inline constexpr int kTotalTextSlot = 450;
inline constexpr int kLayerTextSlot = 451;

inline constexpr int kBossSlots = 8;

inline constexpr const char* kBindShown = "#tk_sc_pb_on";
inline constexpr const char* kBindLayerShown = "#tk_sc_pb_layer_on";
inline constexpr const char* kBindTotalRatio = "#tk_sc_pb_total";
inline constexpr const char* kBindLayerRatio = "#tk_sc_pb_layer";
inline constexpr const char* kBindTotalText = "#tk_sc_pb_total_text";
inline constexpr const char* kBindLayerText = "#tk_sc_pb_layer_text";

std::string layoutJson();
float clipOf(std::uint64_t placed, std::uint64_t total);
std::string percentText(std::uint64_t placed, std::uint64_t total);

std::string totalTitle(std::uint64_t placed, std::uint64_t total, bool counting, displaytext::Translate translate = nullptr);

std::string layerTitle(int mode, int axis, int offsetLo, int offsetHi, int worldLo, int worldHi,
                       std::uint64_t placed, std::uint64_t total, bool counting, displaytext::Translate translate = nullptr);

}
