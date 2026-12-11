#pragma once

#include <cstddef>
#include <cstdint>

namespace tsukuyomi::itemicon {

constexpr std::int32_t blockItemIdFromLegacyId(std::uint16_t raw)
{
    return raw <= 255 ? static_cast<std::int32_t>(raw) : 255 - static_cast<std::int32_t>(raw);
}

constexpr std::int32_t packIdAux(std::int32_t id, std::int32_t aux)
{
    const std::uint32_t high = static_cast<std::uint32_t>(id) << 16;
    const std::uint32_t low = static_cast<std::uint32_t>(aux) & 0x7FFFu;
    return static_cast<std::int32_t>(high | low);
}

}
