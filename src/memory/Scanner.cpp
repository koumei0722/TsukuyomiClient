#include "core/Notice.h"
#include "core/Strings.h"
#include "memory/Scanner.h"

#include "core/Logger.h"
#include "core/Paths.h"
#include "game/GameVersion.h"
#include "memory/ScanCache.h"

#include "memory/Pattern.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace tsukuyomi {

std::span<std::byte> moduleSection(const void* module, std::string_view name)
{
    if (module == nullptr) {
        return {};
    }
    auto* const base = static_cast<std::byte*>(const_cast<void*>(module));
    const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        const auto* const raw = reinterpret_cast<const char*>(section->Name);
        const std::string_view sectionName(raw, strnlen_s(raw, IMAGE_SIZEOF_SHORT_NAME));
        if (sectionName == name) {
            return {base + section->VirtualAddress, static_cast<std::size_t>(section->Misc.VirtualSize)};
        }
    }
    return {};
}

ScanHit scanRange(std::span<std::byte> range, std::string_view signature)
{
    ScanHit hit;
    if (range.empty()) {
        return hit;
    }

    const auto parsed = pattern::parse(signature);
    if (!parsed.has_value()) {
        return hit;
    }

    std::byte* const begin = range.data();
    std::byte* const end = begin + range.size();

    const std::byte* const first = pattern::find(begin, end, *parsed);
    if (first == nullptr) {
        return hit;
    }

    hit.address = const_cast<std::byte*>(first);
    hit.count = 1;

    if (pattern::find(first + 1, end, *parsed) != nullptr) {
        hit.count = 2;
    }

    return hit;
}

namespace {

struct CacheState {
    std::mutex lock;
    bool loaded = false;
    bool dirty = false;
    std::string identity;
    scancache::Entries entries;
};

CacheState& cacheState()
{
    static CacheState state;
    return state;
}

std::filesystem::path cachePath()
{
    return paths::dataDir() / L"scan-cache.txt";
}

std::string moduleIdentity(std::span<std::byte> text)
{
    const auto* const base = reinterpret_cast<const std::byte*>(GetModuleHandleW(nullptr));
    const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    return std::format("{:x} {:x} {:x} {:x}", nt->FileHeader.TimeDateStamp, nt->OptionalHeader.CheckSum,
                       nt->OptionalHeader.SizeOfImage, text.size());
}

void loadCache(CacheState& state, std::span<std::byte> text)
{
    if (state.loaded) {
        return;
    }
    state.loaded = true;
    state.identity = moduleIdentity(text);
    std::ifstream file(cachePath(), std::ios::binary);
    if (file) {
        std::ostringstream contents;
        contents << file.rdbuf();
        state.entries = scancache::parse(contents.str(), state.identity);
    }
}

bool lookup(const CacheState& state, std::span<std::byte> text, std::string_view signature, std::byte*& out)
{
    const auto entry = state.entries.find(signature);
    if (entry == state.entries.end()) {
        return false;
    }
    const auto parsed = pattern::parse(signature);
    if (!parsed.has_value()) {
        return false;
    }
    auto* const at = reinterpret_cast<std::byte*>(GetModuleHandleW(nullptr)) + entry->second;
    if (at < text.data() || at + parsed->size() > text.data() + text.size() || !pattern::matchesAt(at, *parsed)) {
        return false;
    }
    out = at;
    return true;
}

void scanInParallel(std::span<std::byte> text, std::span<ScanRequest> requests, const std::vector<std::size_t>& misses)
{
    std::atomic<std::size_t> next{0};
    const auto work = [&] {
        for (;;) {
            const std::size_t at = next.fetch_add(1, std::memory_order_relaxed);
            if (at >= misses.size()) {
                return;
            }
            ScanRequest& request = requests[misses[at]];
            request.hit = scanRange(text, request.signature);
        }
    };
    const unsigned cores = std::thread::hardware_concurrency();
    const unsigned wanted = std::clamp(std::max(cores / 2, std::min(cores > 0 ? cores - 1 : 0u, 4u)), 1u, 16u);
    const std::size_t helpers = std::min<std::size_t>(wanted, misses.size()) - 1;
    std::vector<std::thread> threads;
    try {
        for (std::size_t i = 0; i < helpers; ++i) {
            threads.emplace_back([&work] {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                work();
            });
        }
    } catch (const std::system_error&) {
    }
    work();
    for (std::thread& thread : threads) {
        thread.join();
    }
}

}

size_t scanMainModuleBatch(std::span<ScanRequest> requests)
{
    const auto text = moduleSection(GetModuleHandleW(nullptr), ".text");
    if (text.empty()) {
        return 0;
    }
    CacheState& state = cacheState();
    std::vector<std::size_t> misses;
    {
        const std::lock_guard guard(state.lock);
        loadCache(state, text);
        for (std::size_t i = 0; i < requests.size(); ++i) {
            std::byte* at = nullptr;
            if (lookup(state, text, requests[i].signature, at)) {
                requests[i].hit = ScanHit{at, 1};
            } else {
                misses.push_back(i);
            }
        }
    }
    const std::size_t cached = requests.size() - misses.size();
    if (misses.empty()) {
        return cached;
    }

    scanInParallel(text, requests, misses);

    const auto* const base = reinterpret_cast<const std::byte*>(GetModuleHandleW(nullptr));
    const std::lock_guard guard(state.lock);
    for (const std::size_t i : misses) {
        const ScanRequest& request = requests[i];
        if (request.hit.count == 1) {
            state.entries.insert_or_assign(std::string(request.signature),
                                           static_cast<std::uint32_t>(request.hit.address - base));
            state.dirty = true;
        } else if (const auto stale = state.entries.find(request.signature); stale != state.entries.end()) {
            state.entries.erase(stale);
            state.dirty = true;
        }
    }
    return cached;
}

void saveScanCache()
{
    CacheState& state = cacheState();
    std::string contents;
    {
        const std::lock_guard guard(state.lock);
        if (!state.dirty) {
            return;
        }
        state.dirty = false;
        contents = scancache::format(state.identity, state.entries);
    }
    const std::filesystem::path path = cachePath();
    std::filesystem::path temporary = path;
    temporary += std::format(L".{}.tmp", GetCurrentProcessId());
    bool written = false;
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        file.flush();
        written = file.good();
    }
    if (!written || MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) == 0) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        log().warn(L"Could not write {} (the next injection scans again)", path.wstring());
    }
}

ScanHit scanMainModule(std::string_view signature, std::string_view section)
{
    if (section == ".text") {
        ScanRequest request{signature, {}};
        scanMainModuleBatch(std::span(&request, std::size_t{1}));
        return request.hit;
    }
    return scanRange(moduleSection(GetModuleHandleW(nullptr), section), signature);
}

Scanner& Scanner::instance()
{
    static Scanner scanner;
    return scanner;
}

size_t Scanner::scanAll()
{
    gameVersion::logOnce();
    const auto text = moduleSection(GetModuleHandleW(nullptr), ".text");
    if (text.empty()) {
        notice::failOnce("Scanner.text", L"Could not locate the game .text section; all features disabled", "Game code could not be located; all features are disabled");
        return 0;
    }

    const auto* const base = reinterpret_cast<const std::byte*>(GetModuleHandleW(nullptr));
    size_t found = 0;
    std::wstring missingNames;
    std::size_t missingCount = 0;

    const auto started = std::chrono::steady_clock::now();
    std::vector<ScanRequest> requests;
    requests.reserve(std::size(kTargets));
    for (const TargetInfo& info : kTargets) {
        requests.push_back(ScanRequest{info.signature, {}});
    }
    const size_t cached = scanMainModuleBatch(requests);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);

    for (size_t at = 0; at < std::size(kTargets); ++at) {
        const TargetInfo& info = kTargets[at];
        const ScanHit& hit = requests[at].hit;
        const size_t index = static_cast<size_t>(info.target);

        if (hit.count != 1) {
            ++missingCount;
            if (!missingNames.empty()) missingNames += L", ";
            missingNames += info.name;
        }
        switch (hit.count) {
        case 1: {
            m_addresses[index] = hit.address;
            ++found;
            const auto rva = static_cast<uintptr_t>(hit.address - base);
            log().success(L"{} found (RVA {:#x})", info.name, rva);
            break;
        }
        case 0:
            log().warn(L"{} not found - {} is unavailable", info.name, info.purpose);
            break;
        default:
            log().warn(L"{} matched more than once - ignoring to avoid a false positive", info.name);
            break;
        }
    }

    log().info(L"Scanned {} signatures, {} found ({} from {}, {} ms)", std::size(kTargets), found, cached,
               cachePath().filename().wstring(), elapsed.count());
    if (missingCount != 0) {
        notice::failOnce("Scanner.missing", L"Scanner: " + std::to_wstring(missingCount) + L" unresolved signatures: " + missingNames,
                         "Unresolved signatures (" + std::to_string(missingCount) + "): " + toUtf8(missingNames));
    }
    return found;
}

std::byte* Scanner::address(Target target) const
{
    const auto index = static_cast<size_t>(target);
    return index < m_addresses.size() ? m_addresses[index] : nullptr;
}

bool Scanner::found(Target target) const
{
    return address(target) != nullptr;
}

}
