#pragma once
#include "Skin.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tsukuyomi::bot::skin {
inline constexpr int kPreviewWidth = 360, kPreviewHeight = 480;
std::optional<Image> renderPreview(const Skin&, std::string& error);
std::optional<std::vector<std::uint8_t>> encodePng(const Image&, std::string& error);
}
