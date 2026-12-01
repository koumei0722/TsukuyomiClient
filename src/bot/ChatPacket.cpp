#include "ChatPacket.h"
#include "GameCodec.h"

namespace tsukuyomi::bot::chat {
std::optional<Output> readCommandOutput(protocol::Bytes body)
{
    return gamecodec::readCommandOutput(body);
}

std::optional<Line> classify(std::string_view input)
{
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!input.empty() && blank(input.front())) input.remove_prefix(1);
    while (!input.empty() && blank(input.back())) input.remove_suffix(1);
    if (input.empty()) return std::nullopt;
    const bool command = input.front() == '/';
    if (command && input.find_first_not_of('/') == std::string_view::npos) return std::nullopt;
    return Line{command, std::string(input)};
}

}
