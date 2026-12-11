#include "Relog.h"
#include "Jwt.h"
#include <charconv>

namespace tsukuyomi::bot::relog {
namespace {
std::optional<std::uint32_t> int32Le(protocol::Bytes data, std::size_t at)
{
    if (data.size() < at + 4) return std::nullopt;
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= std::uint32_t{data[at + i]} << (i * 8);
    return value;
}
}
std::optional<ServerAddress> parseServerAddress(std::string_view text)
{
    if (const auto scheme = text.find("://"); scheme != std::string_view::npos) text.remove_prefix(scheme + 3);
    const auto colon = text.rfind(':');
    if (colon == std::string_view::npos || colon == 0) return std::nullopt;
    auto host = text.substr(0, colon);
    const auto readPort = [](std::string_view value) -> std::optional<std::uint16_t> {
        if (value.empty()) return std::nullopt;
        unsigned port = 0;
        const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), port);
        if (error != std::errc{} || end != value.data() + value.size() || port == 0 || port > 0xffff) return std::nullopt;
        return static_cast<std::uint16_t>(port);
    };
    const auto port = readPort(text.substr(colon + 1));
    if (!port) return std::nullopt;
    if (host.front() == '[') {
        const auto bracket = host.find(']');
        if (bracket == std::string_view::npos) return std::nullopt;
        const auto suffix = host.substr(bracket + 1);
        if (!suffix.empty() && (suffix.front() != ':' || !readPort(suffix.substr(1)))) return std::nullopt;
        host = host.substr(1, bracket - 1);
    } else if (const auto first = host.find(':'); first != std::string_view::npos
        && host.find(':', first + 1) == std::string_view::npos) {
        if (!readPort(host.substr(first + 1))) return std::nullopt;
        host = host.substr(0, first);
    }
    if (host.empty()) return std::nullopt;
    return ServerAddress{std::string(host), *port};
}
std::optional<LoginParts> splitRequest(std::string_view text)
{
    const auto request = protocol::Bytes(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    LoginParts parts;
    const auto loginLength = int32Le(request, 0);
    if (!loginLength || request.size() < 8 + std::size_t{*loginLength}) return std::nullopt;
    const auto dataAt = 4 + std::size_t{*loginLength};
    const auto dataLength = int32Le(request, dataAt);
    if (!dataLength || request.size() < dataAt + 4 + *dataLength) return std::nullopt;
    parts.request.assign(text);
    parts.loginJson.assign(text.data() + 4, *loginLength);
    parts.clientData.assign(text.data() + dataAt + 4, *dataLength);
    return parts;
}
std::string clientDataKey(const LoginParts& parts)
{
    const auto header = jwt::readHeader(parts.clientData);
    if (!header || !header->is_object()) return {};
    const auto found = header->find("x5u");
    return found != header->end() && found->is_string() ? found->get<std::string>() : std::string();
}
std::optional<std::string> replaceRequestToken(std::string_view request, const std::string& token)
{
    const auto parts = splitRequest(request);
    if (!parts) return std::nullopt;
    auto login = tsukuyomi::Json::parse(parts->loginJson, nullptr, false);
    if (!login.is_object() || !login.contains("Token") || !login["Token"].is_string()) return std::nullopt;
    login["Token"] = token;
    const auto json = login.dump();
    std::string out;
    for (const auto* text : {&json, &parts->clientData}) {
        const auto size = static_cast<std::uint32_t>(text->size());
        for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<char>(size >> shift));
        out += *text;
    }
    return out;
}
std::optional<std::string> readRequestServerAddressText(std::string_view request)
{
    const auto parts = splitRequest(request);
    if (!parts) return std::nullopt;
    const auto payload = jwt::readPayload(parts->clientData);
    if (!payload || !payload->is_object()) return std::nullopt;
    const auto found = payload->find("ServerAddress");
    if (found == payload->end() || !found->is_string()) return std::nullopt;
    return found->get<std::string>();
}
std::optional<ServerAddress> readRequestServerAddress(std::string_view request)
{
    const auto text = readRequestServerAddressText(request);
    return text ? parseServerAddress(*text) : std::nullopt;
}
}
