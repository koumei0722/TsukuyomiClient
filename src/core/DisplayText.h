#pragma once

#include "core/TextKey.h"

namespace tsukuyomi::displaytext {

using Translate = std::string (*)(std::string_view, std::string_view, const std::vector<std::string>&);

struct Literal {
    const char* key = "";
    const char* english = "";
};

inline std::string show(Translate translate, std::string_view key, std::string_view pattern,
                        const std::vector<std::string>& params = {})
{
    if (translate) return translate(key, pattern, params);
    return params.empty() ? std::string(pattern) : textkey::substitute(pattern, params);
}

}
