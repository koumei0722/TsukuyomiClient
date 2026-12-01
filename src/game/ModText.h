#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tsukuyomi::modtext {

std::string text(std::string_view key, std::string_view english);

std::string textOr(std::string_view key, std::string_view shared, std::string_view english);

std::string format(std::string_view key, std::string_view pattern, const std::vector<std::string>& params);

struct Text {
    std::string key;
    std::string pattern;
    std::vector<std::string> params;

    std::string resolve() const;
    std::string english() const;
};

bool gameFormat(std::string_view key, const std::vector<std::string>& params, std::string& out);

void remember(std::string_view key, std::string_view english);

struct CatalogEntry {
    const char* key;
    const char* english;
};
std::size_t catalogSize();
const CatalogEntry* catalogData();

bool writeLangFile(const std::filesystem::path& path, const std::vector<std::pair<std::string, std::string>>& extra,
                   std::size_t& lines, bool& written);

}
