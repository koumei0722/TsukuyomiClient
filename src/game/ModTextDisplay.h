#pragma once

#include "core/DisplayText.h"
#include "game/ModText.h"

namespace tsukuyomi::modtext {

inline std::string display(std::string_view key, std::string_view pattern, const std::vector<std::string>& params = {})
{
    return params.empty() ? text(key, pattern) : format(key, pattern, params);
}

}
