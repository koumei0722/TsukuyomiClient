#pragma once

#include <filesystem>
#include <string_view>

namespace tsukuyomi::paths {

const std::filesystem::path& dataDir();

std::filesystem::path configFile();
std::filesystem::path logFile();
std::filesystem::path hooksFile();
bool replaceFile(const std::filesystem::path& path, std::string_view contents);

std::filesystem::path schematicsDir();
std::filesystem::path replaysDir();
std::filesystem::path terrainDir();

}
