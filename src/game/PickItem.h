#pragma once

#include <cstddef>
#include <cstdint>
#include "game/MaterialRules.h"

namespace tsukuyomi::pickitem {
struct Result {
    materialrules::Item item;
    std::int32_t iconIdAux = 0;
    bool hasIcon = false;
};
bool stopped();
Result ofBlock(const void* block);
inline constexpr std::size_t kInstanceBytes = 0x80;
int constructAt(const void* block, void* region, const std::int32_t pos[3], void* out);
bool destroy(void* out);
}
