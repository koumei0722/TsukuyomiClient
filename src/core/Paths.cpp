#include "core/Paths.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <system_error>
#include <vector>

namespace tsukuyomi::paths {

std::filesystem::path replaysDir()
{
    auto dir = dataDir() / "replays";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

namespace {

std::filesystem::path executablePath()
{
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD written = GetModuleFileNameW(nullptr, buffer.data(),
                                                 static_cast<DWORD>(buffer.size()));
        if (written == 0) {
            return {};
        }
        if (written < buffer.size()) {
            return std::filesystem::path(buffer.data(), buffer.data() + written);
        }
        if (buffer.size() >= 32768) {
            return {};
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::filesystem::path computeDataDir()
{
    const std::filesystem::path exe = executablePath();
    if (exe.empty()) {
        return {};
    }

    std::filesystem::path dir = exe.parent_path() / L"Tsukuyomi";

    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::filesystem::path win32FilePath(std::filesystem::path path)
{
    if (path.native().size() < MAX_PATH || !path.is_absolute()) {
        return path;
    }
    const auto native = path.lexically_normal().make_preferred().native();
    if (native.starts_with(L"\\\\?\\") || native.starts_with(L"\\\\.\\")) {
        return native;
    }
    if (native.starts_with(L"\\\\")) {
        return L"\\\\?\\UNC\\" + native.substr(2);
    }
    return L"\\\\?\\" + native;
}

}

const std::filesystem::path& dataDir()
{
    static const std::filesystem::path dir = computeDataDir();
    return dir;
}

std::filesystem::path configFile()
{
    const auto& dir = dataDir();
    return dir.empty() ? std::filesystem::path{} : dir / L"Tsukuyomi.json";
}

std::filesystem::path logFile()
{
    const auto& dir = dataDir();
    return dir.empty() ? std::filesystem::path{} : dir / L"Tsukuyomi.log";
}

std::filesystem::path hooksFile()
{
    const auto& dir = dataDir();
    return dir.empty() ? std::filesystem::path{} : dir / L"hooks.json";
}

bool replaceFile(const std::filesystem::path& path, std::string_view contents)
{
    if (path.empty()) {
        return false;
    }
    static std::atomic<unsigned long long> sequence{0};
    const auto parent = path.parent_path();
    const auto destination = win32FilePath(path);
    const auto prefix = L".tku-" + std::to_wstring(GetCurrentProcessId()) + L"-";
    std::filesystem::path temporary;
    HANDLE file;
    for (;;) {
        temporary = win32FilePath(parent / (prefix + std::to_wstring(sequence.fetch_add(1, std::memory_order_relaxed)) + L".tmp"));
        file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            break;
        }
        if (GetLastError() != ERROR_FILE_EXISTS) {
            return false;
        }
    }

    bool written = true;
    while (!contents.empty()) {
        const DWORD size = static_cast<DWORD>(std::min<std::size_t>(contents.size(), MAXDWORD));
        DWORD count = 0;
        if (!WriteFile(file, contents.data(), size, &count, nullptr) || count == 0) {
            written = false;
            break;
        }
        contents.remove_prefix(count);
    }
    written = written && FlushFileBuffers(file);
    const bool closed = CloseHandle(file) != FALSE;
    if (written && closed && MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return true;
    }
    DeleteFileW(temporary.c_str());
    return false;
}

std::filesystem::path schematicsDir()
{
    const auto& dir = dataDir();
    if (dir.empty()) {
        return {};
    }
    std::filesystem::path out = dir / L"schematics";
    std::error_code ec;
    std::filesystem::create_directories(out, ec);
    return out;
}

std::filesystem::path terrainDir()
{
    const auto& dir = dataDir();
    return dir.empty() ? std::filesystem::path{} : dir / L"terrain";
}

}
