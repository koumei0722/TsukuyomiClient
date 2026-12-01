#pragma once

#include <filesystem>

namespace tsukuyomi::paths {

const std::filesystem::path& dataDir();

std::filesystem::path configFile();
std::filesystem::path logFile();
std::filesystem::path hooksFile();

std::filesystem::path schematicsDir();
std::filesystem::path replaysDir();
std::filesystem::path terrainDir();

}
