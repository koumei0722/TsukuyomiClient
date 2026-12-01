#pragma once
#include "BotProtocol.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tsukuyomi::bot::chat {

struct OutputLine {
    std::string key;
    bool success = false;
    std::vector<std::string> params;
};
struct Output {
    std::int32_t type = 0;
    std::uint32_t successCount = 0;
    std::vector<OutputLine> lines;
    std::optional<std::string> dataset;
};
std::optional<Output> readCommandOutput(protocol::Bytes body);

struct Line { bool command = false; std::string text; };
std::optional<Line> classify(std::string_view input);

}
