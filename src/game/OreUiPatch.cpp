#include "game/OreUiPatch.h"
#include <atomic>
#include <mutex>
#include "core/Notice.h"
#include "game/OreUiBundlePatch.h"
#include "config/WriteSwitches.h"

#include <Windows.h>
#include <TlHelp32.h>

#include <cstdint>
#include <cstring>
#include <cwctype>
#include <string>
#include <string_view>
#include <vector>

namespace tsukuyomi::oreui {
namespace {

struct UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
};

struct OBJECT_ATTRIBUTES {
    ULONG Length;
    HANDLE RootDirectory;
    UNICODE_STRING* ObjectName;
    ULONG Attributes;
    PVOID SecurityDescriptor;
    PVOID SecurityQualityOfService;
};

struct IO_STATUS_BLOCK {
    union {
        LONG Status;
        PVOID Pointer;
    };
    ULONG_PTR Information;
};

using NtCreateFileFn = LONG(NTAPI*)(PHANDLE, ACCESS_MASK, OBJECT_ATTRIBUTES*, IO_STATUS_BLOCK*,
                                    LARGE_INTEGER*, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
using NtOpenFileFn = LONG(NTAPI*)(PHANDLE, ACCESS_MASK, OBJECT_ATTRIBUTES*, IO_STATUS_BLOCK*,
                                  ULONG, ULONG);

NtCreateFileFn g_realCreate = nullptr;
NtOpenFileFn g_realOpen = nullptr;

constexpr wchar_t kUiArchiveTail[] = L"\\resource_packs\\vanilla\\__brarchive\\ui.brarchive";

std::wstring g_patchedNtPath;
std::wstring g_startScreenNtPath;
std::atomic_bool g_ready{false};
std::atomic_bool g_startReady{false};
const wchar_t* g_failure = nullptr;
std::atomic_bool g_done{false};

constexpr const char* kOwnIds[] = {
    "tk.k0", "tk.k1", "tk.k2", "tk.k3", "tk.k4", "tk.k5", "tk.k6", "tk.k7",
    "tk.k8", "tk.k9", "tk.k10", "tk.k11", "tk.k12", "tk.k13", "tk.k14", "tk.k15",
    "tk.k16", "tk.k17", "tk.k18", "tk.k19", "tk.k20", "tk.k21", "tk.k22", "tk.k23",
    "tk.k24", "tk.k25", "tk.k26", "tk.k27", "tk.k28", "tk.k29", "tk.k30", "tk.k31",
    "tk.k32", "tk.k33", "tk.k34", "tk.k35", "tk.k36", "tk.k37", "tk.k38", "tk.k39",
    "tk.k40", "tk.k41", "tk.k42", "tk.k43", "tk.k44", "tk.k45", "tk.k46", "tk.k47",
    "tk.k48", "tk.k49", "tk.k50", "tk.k51", "tk.k52", "tk.k53", "tk.k54", "tk.k55",
    "tk.k56", "tk.k57", "tk.k58", "tk.k59", "tk.k60", "tk.k61", "tk.k62", "tk.k63"};
constexpr int kOwnIdCount = static_cast<int>(sizeof(kOwnIds) / sizeof(kOwnIds[0]));

constexpr char kAnchorHead[] = "\"keyboardAndMouse.inputGroup.standard\":";

std::wstring versionDir();

void note(const wchar_t* text)
{
    const std::wstring root = versionDir();
    if (root.empty()) return;
    const std::wstring full = root + L"\\Tsukuyomi\\oreui-open.log";
    static std::once_flag init;
    std::call_once(init, [&] {
        CreateDirectoryW((root + L"\\Tsukuyomi").c_str(), nullptr);
        DeleteFileW(full.c_str());
    });
    char line[1024]{};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, line, sizeof(line) - 2, nullptr,
                                      nullptr);
    if (n <= 1) {
        return;
    }
    line[n - 1] = '\n';
    DWORD put = 0;
    HANDLE file = CreateFileW(full.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    WriteFile(file, line, static_cast<DWORD>(n), &put, nullptr);
    CloseHandle(file);
}

bool endsWithJs(const wchar_t* text, size_t chars)
{
    if (chars < 4) {
        return false;
    }
    const wchar_t a = text[chars - 3];
    const wchar_t b = text[chars - 2];
    const wchar_t c = text[chars - 1];
    return a == L'.' && (b == L'j' || b == L'J') && (c == L's' || c == L'S');
}

bool leafIsBundle(const wchar_t* text, size_t chars)
{
    size_t at = chars;
    while (at > 0 && text[at - 1] != L'\\' && text[at - 1] != L'/') {
        --at;
    }
    static const wchar_t kLeaf[] = L"index-";
    const size_t need = sizeof(kLeaf) / sizeof(kLeaf[0]) - 1;
    if (chars - at < need) {
        return false;
    }
    for (size_t i = 0; i < need; ++i) {
        const wchar_t c = text[at + i];
        const wchar_t want = kLeaf[i];
        if (c != want && c != (want - 32)) {
            return false;
        }
    }
    return true;
}

bool pathEndsWith(const wchar_t* text, size_t chars, const wchar_t* tail, size_t need)
{
    if (chars < need) {
        return false;
    }
    for (size_t i = 0; i < need; ++i) {
        wchar_t c = text[chars - need + i];
        wchar_t want = tail[i];
        if (c == L'/') {
            c = L'\\';
        }
        if (want == L'/') {
            want = L'\\';
        }
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c + 32);
        }
        if (want >= L'A' && want <= L'Z') {
            want = static_cast<wchar_t>(want + 32);
        }
        if (c != want) {
            return false;
        }
    }
    return true;
}

template <typename Call>
LONG withSwap(OBJECT_ATTRIBUTES* attrs, Call call)
{
    if (!g_ready || g_done || attrs == nullptr || attrs->ObjectName == nullptr
        || attrs->ObjectName->Buffer == nullptr) {
        return call();
    }
    const wchar_t* const text = attrs->ObjectName->Buffer;
    const size_t chars = attrs->ObjectName->Length / sizeof(wchar_t);

    const std::wstring* swapTo = nullptr;
    if (endsWithJs(text, chars) && leafIsBundle(text, chars)) {
        swapTo = &g_patchedNtPath;
    } else if (pathEndsWith(text, chars, kUiArchiveTail,
                            sizeof(kUiArchiveTail) / sizeof(kUiArchiveTail[0]) - 1)
               && g_startReady.load(std::memory_order_acquire)) {
        swapTo = &g_startScreenNtPath;
    }
    if (swapTo == nullptr) {
        return call();
    }

    UNICODE_STRING mine{};
    mine.Buffer = const_cast<PWSTR>(swapTo->c_str());
    mine.Length = static_cast<USHORT>(swapTo->size() * sizeof(wchar_t));
    mine.MaximumLength = static_cast<USHORT>(mine.Length + sizeof(wchar_t));
    UNICODE_STRING* const saved = attrs->ObjectName;
    const HANDLE savedRoot = attrs->RootDirectory;
    attrs->ObjectName = &mine;
    attrs->RootDirectory = nullptr;
    const LONG result = call();
    attrs->ObjectName = saved;
    attrs->RootDirectory = savedRoot;
    if (result >= 0) {
        return result;
    }
    {
        wchar_t line[256]{};
        wsprintfW(line, L"[oreui] could not open our copy (%08X); retrying with the original name",
                  static_cast<unsigned>(result));
        note(line);
    }
    g_done = true;
    return call();
}

volatile LONG g_inside = 0;

struct InsideScope {
    InsideScope() { InterlockedIncrement(&g_inside); }
    ~InsideScope() { InterlockedDecrement(&g_inside); }
    InsideScope(const InsideScope&) = delete;
    InsideScope& operator=(const InsideScope&) = delete;
};

LONG NTAPI detourNtCreateFile(PHANDLE handle, ACCESS_MASK access, OBJECT_ATTRIBUTES* attrs,
                              IO_STATUS_BLOCK* io, LARGE_INTEGER* size, ULONG fileAttrs,
                              ULONG share, ULONG disposition, ULONG options, PVOID ea,
                              ULONG eaLength)
{
    const InsideScope inside;
    return withSwap(attrs, [&] {
        return g_realCreate(handle, access, attrs, io, size, fileAttrs, share, disposition,
                            options, ea, eaLength);
    });
}

LONG NTAPI detourNtOpenFile(PHANDLE handle, ACCESS_MASK access, OBJECT_ATTRIBUTES* attrs,
                            IO_STATUS_BLOCK* io, ULONG share, ULONG options)
{
    const InsideScope inside;
    return withSwap(attrs, [&] { return g_realOpen(handle, access, attrs, io, share, options); });
}

constexpr size_t kStolenMax = 24;

size_t stealLength(const unsigned char* at)
{
    if (at[0] == 0x4C && at[1] == 0x8B && at[2] == 0xD1 && at[3] == 0xB8) {
        if (at[8] == 0xF6 && at[9] == 0x04 && at[10] == 0x25) {
            return 16;
        }
    }
    return 0;
}

void* makeTrampoline(unsigned char* target, size_t stolen)
{
    auto* const pad = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (pad == nullptr) {
        return nullptr;
    }
    std::memcpy(pad, target, stolen);
    pad[stolen + 0] = 0xFF;
    pad[stolen + 1] = 0x25;
    pad[stolen + 2] = 0x00;
    pad[stolen + 3] = 0x00;
    pad[stolen + 4] = 0x00;
    pad[stolen + 5] = 0x00;
    const auto back = reinterpret_cast<std::uintptr_t>(target + stolen);
    std::memcpy(pad + stolen + 6, &back, sizeof(back));
    return pad;
}

struct IpMove {
    std::uintptr_t from = 0;
    std::uintptr_t to = 0;
    std::size_t length = 0;
};

constexpr std::size_t kMaxFrozen = 2048;
HANDLE g_frozen[kMaxFrozen]{};

bool writeWithThreadsFrozen(unsigned char* target, const unsigned char* bytes, std::size_t size,
                            const IpMove* moves, std::size_t moveCount)
{
    const DWORD self = GetCurrentThreadId();
    const DWORD pid = GetCurrentProcessId();
    std::size_t frozen = 0;
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te{};
        te.dwSize = sizeof(te);
        for (BOOL ok = Thread32First(snap, &te); ok && frozen < kMaxFrozen; ok = Thread32Next(snap, &te)) {
            if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) {
                continue;
            }
            const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT
                                                 | THREAD_QUERY_INFORMATION,
                                             FALSE, te.th32ThreadID);
            if (thread == nullptr) {
                continue;
            }
            if (SuspendThread(thread) == static_cast<DWORD>(-1)) {
                CloseHandle(thread);
                continue;
            }
            g_frozen[frozen++] = thread;
        }
        CloseHandle(snap);
    }
    for (std::size_t i = 0; i < frozen; ++i) {
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(g_frozen[i], &ctx) == 0) {
            continue;
        }
        for (std::size_t m = 0; m < moveCount; ++m) {
            if (ctx.Rip >= moves[m].from && ctx.Rip < moves[m].from + moves[m].length) {
                ctx.Rip = moves[m].to + (ctx.Rip - moves[m].from);
                SetThreadContext(g_frozen[i], &ctx);
                break;
            }
        }
    }
    bool written = false;
    DWORD old = 0;
    if (VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &old) != 0) {
        std::memcpy(target, bytes, size);
        VirtualProtect(target, size, old, &old);
        FlushInstructionCache(GetCurrentProcess(), target, size);
        written = true;
    }
    for (std::size_t i = 0; i < frozen; ++i) {
        ResumeThread(g_frozen[i]);
        CloseHandle(g_frozen[i]);
        g_frozen[i] = nullptr;
    }
    return written;
}

bool hookOne(const char* name, void* detour, void** original,
             unsigned char (&saved)[kStolenMax], size_t& stolenOut)
{
    HMODULE const ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll == nullptr) {
        return false;
    }
    auto* const target = reinterpret_cast<unsigned char*>(GetProcAddress(ntdll, name));
    if (target == nullptr) {
        return false;
    }
    const size_t stolen = stealLength(target);
    if (stolen == 0 || stolen > kStolenMax) {
        return false;
    }
    stolenOut = stolen;
    std::memcpy(saved, target, stolen);
    void* const pad = makeTrampoline(target, stolen);
    if (pad == nullptr) {
        return false;
    }
    *original = pad;

    unsigned char jump[kStolenMax]{};
    std::memcpy(jump, target, stolen);
    jump[0] = 0xFF;
    jump[1] = 0x25;
    jump[2] = 0x00;
    jump[3] = 0x00;
    jump[4] = 0x00;
    jump[5] = 0x00;
    const auto to = reinterpret_cast<std::uintptr_t>(detour);
    std::memcpy(jump + 6, &to, sizeof(to));
    const IpMove move{reinterpret_cast<std::uintptr_t>(target), reinterpret_cast<std::uintptr_t>(pad), stolen};
    return writeWithThreadsFrozen(target, jump, stolen, &move, 1);
}

unsigned char g_savedCreate[kStolenMax]{};
unsigned char g_savedOpen[kStolenMax]{};
size_t g_stolenCreate = 0;
size_t g_stolenOpen = 0;
bool g_hooked = false;

bool unhookOne(const char* name, const unsigned char* saved, size_t stolen, void* pad)
{
    HMODULE const ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!stolen) return true;
    if (!ntdll) return false;
    auto* const target = reinterpret_cast<unsigned char*>(GetProcAddress(ntdll, name));
    if (target == nullptr) {
        return false;
    }
    const auto p = reinterpret_cast<std::uintptr_t>(pad);
    const auto t = reinterpret_cast<std::uintptr_t>(target);
    const IpMove moves[2] = {{p, t, stolen}, {p + stolen, t + stolen, 1}};
    return writeWithThreadsFrozen(target, saved, stolen, pad != nullptr ? moves : nullptr, pad != nullptr ? 2 : 0);
}

std::wstring versionDir()
{
    wchar_t path[MAX_PATH]{};
    const DWORD chars = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (chars == 0 || chars >= MAX_PATH) {
        return {};
    }
    std::wstring full(path, chars);
    const size_t cut = full.find_last_of(L"\\/");
    if (cut == std::wstring::npos) {
        return {};
    }
    return full.substr(0, cut);
}

bool sameAsExistingCopy(const std::wstring& path, const std::vector<char>& made)
{
    WIN32_FILE_ATTRIBUTE_DATA have{};
    if (made.empty() || GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &have) == 0
        || have.nFileSizeHigh != 0 || have.nFileSizeLow != made.size()) {
        return false;
    }
    HANDLE const in = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (in == INVALID_HANDLE_VALUE) {
        return false;
    }
    std::vector<char> existing(made.size());
    DWORD got = 0;
    const BOOL read =
        ReadFile(in, existing.data(), static_cast<DWORD>(existing.size()), &got, nullptr);
    CloseHandle(in);
    return read != 0 && got == made.size()
           && std::memcmp(existing.data(), made.data(), made.size()) == 0;
}

}

bool patchReady() { return g_ready && g_hooked && !g_done.load(); }

const wchar_t* patchFailure() { return g_done.load() ? L"our patched bundle could not be opened" : g_failure; }

void pumpPatchFailure()
{
    if (g_done.load()) {
        static std::atomic_bool told{false};
        if (!told.exchange(true)) notice::failOnce("OreUiPatch.copyOpenFailed", L"OreUiPatch: patched copy could not be opened; bundle patch disabled", "The Ore UI patch stopped: its copy could not be opened");
    }
}

const char* ownGroupId(int index)
{
    return (index >= 0 && index < kOwnIdCount) ? kOwnIds[index] : nullptr;
}

int ownGroupIdCount() { return kOwnIdCount; }

bool installEarlyFileHook()
{
    if (g_hooked) {
        return true;
    }
    const bool allowCreate = writes::allowed(std::string_view("NtCreateFile"));
    const bool allowOpen = writes::allowed(std::string_view("NtOpenFile"));
    if (!allowCreate || !allowOpen) {
        note(L"[oreui] the file-open hook is turned off in hooks.json");
        g_failure = L"the file-open hook is turned off in hooks.json";
        return false;
    }
    note(L"[oreui] installing the file-open hook");
    const bool a = hookOne("NtCreateFile", reinterpret_cast<void*>(&detourNtCreateFile),
                           reinterpret_cast<void**>(&g_realCreate), g_savedCreate,
                           g_stolenCreate);
    const bool b = hookOne("NtOpenFile", reinterpret_cast<void*>(&detourNtOpenFile),
                           reinterpret_cast<void**>(&g_realOpen), g_savedOpen, g_stolenOpen);
    g_hooked = a && b;
    if (!g_hooked) {
        g_failure = L"the file-open hook could not be installed";
    }
    return g_hooked;
}

bool removeEarlyFileHook()
{
    if (g_stolenCreate == 0 && g_stolenOpen == 0) {
        return true;
    }
    g_ready = false;
    if (unhookOne("NtCreateFile", g_savedCreate, g_stolenCreate, reinterpret_cast<void*>(g_realCreate))) g_stolenCreate = 0;
    if (unhookOne("NtOpenFile", g_savedOpen, g_stolenOpen, reinterpret_cast<void*>(g_realOpen))) g_stolenOpen = 0;
    if (g_stolenCreate || g_stolenOpen) return false;
    Sleep(20);
    if (InterlockedCompareExchange(&g_inside, 0, 0) != 0) {
        note(L"[oreui] waiting for a file open that is still inside the hook");
        while (InterlockedCompareExchange(&g_inside, 0, 0) != 0) {
            Sleep(5);
        }
    }
    Sleep(5);
    g_hooked = false;
    return true;
}

constexpr std::uint8_t kArchiveMagic[8] = {0x7D, 0x27, 0x25, 0xB1, 0xA0, 0x52, 0x70, 0x26};
constexpr std::size_t kArchiveRecord = 256;
constexpr std::size_t kArchiveOffsetAt = 0xF8;

std::uint32_t readU32(const std::vector<char>& blob, std::size_t at)
{
    std::uint32_t value = 0;
    std::memcpy(&value, blob.data() + at, sizeof(value));
    return value;
}

void writeU32(std::vector<char>& blob, std::size_t at, std::uint32_t value)
{
    std::memcpy(blob.data() + at, &value, sizeof(value));
}

bool buildPatchedStartScreen()
{
    if (g_startReady.load(std::memory_order_acquire)) return true;

    const std::wstring root = versionDir();
    if (root.empty()) {
        return false;
    }
    const std::wstring source =
        root + L"\\data\\resource_packs\\vanilla\\__brarchive\\ui.brarchive";
    HANDLE const in = CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (in == INVALID_HANDLE_VALUE) {
        note(L"[oreui] ui.brarchive is missing");
        return false;
    }
    LARGE_INTEGER size{};
    GetFileSizeEx(in, &size);
    std::vector<char> blob(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    const BOOL read = ReadFile(in, blob.data(), static_cast<DWORD>(blob.size()), &got, nullptr);
    CloseHandle(in);
    if (read == 0 || got != blob.size() || blob.size() < 0x10) {
        note(L"[oreui] cannot read ui.brarchive");
        return false;
    }
    if (std::memcmp(blob.data(), kArchiveMagic, sizeof(kArchiveMagic)) != 0) {
        note(L"[oreui] ui.brarchive has an unexpected header");
        return false;
    }

    const std::uint32_t count = readU32(blob, 8);
    const std::size_t base = 0x10 + static_cast<std::size_t>(count) * kArchiveRecord;
    if (count == 0 || count > 4096 || base > blob.size()) {
        note(L"[oreui] ui.brarchive has an unexpected table");
        return false;
    }

    std::uint32_t target = count;
    for (std::uint32_t k = 0; k < count; ++k) {
        const std::size_t at = 0x10 + static_cast<std::size_t>(k) * kArchiveRecord;
        const auto nameLen = static_cast<unsigned char>(blob[at]);
        if (nameLen == 0 || nameLen > kArchiveOffsetAt - 1) {
            continue;
        }
        if (std::string_view(blob.data() + at + 1, nameLen) == "start_screen.json") {
            target = k;
            break;
        }
    }
    if (target == count) {
        note(L"[oreui] start_screen.json is not in ui.brarchive");
        return false;
    }

    const std::size_t rec = 0x10 + static_cast<std::size_t>(target) * kArchiveRecord;
    const std::uint32_t oldOffset = readU32(blob, rec + kArchiveOffsetAt);
    const std::uint32_t oldSize = readU32(blob, rec + kArchiveOffsetAt + 4);
    if (base + oldOffset + oldSize > blob.size()) {
        note(L"[oreui] the start_screen entry points outside the archive");
        return false;
    }
    std::string json(blob.data() + base + oldOffset, oldSize);

    static const char kAdded[] =
        "{\"tsukuyomi_version\":{\"type\":\"label\","
        "\"color\":\"$main_header_text_color\",\"layer\":2,"
        "\"text\":\"Tsukuyomi v" TSUKUYOMI_VERSION "\","
        "\"size\":[\"default\",10],\"max_size\":[\"100%\",\"100%\"],"
        "\"anchor_from\":\"top_right\",\"anchor_to\":\"top_right\","
        "\"offset\":[0,-12]}},"
        "{\"tsukuyomi_version_background\":{\"type\":\"image\","
        "\"texture\":\"textures/ui/Black\","
        "\"anchor_from\":\"top_right\",\"anchor_to\":\"top_right\","
        "\"offset\":[1,-13],\"alpha\":0.6,"
        "\"size\":[\"100%sm + 2px\",\"100%sm + 2px\"],\"layer\":1}},";
    const std::size_t panel = json.find("\"version\":{");
    if (panel == std::string::npos) {
        note(L"[oreui] could not find the version panel (different game version?)");
        return false;
    }
    const std::size_t controls = json.find("\"controls\":[", panel);
    if (controls == std::string::npos) {
        note(L"[oreui] the version panel has no controls (different game version?)");
        return false;
    }

    static const char kLabelWrapped[] =
        "{\"tsukuyomi_mc_line\":{\"type\":\"stack_panel\","
        "\"orientation\":\"horizontal\",\"size\":[\"100%c\",10],"
        "\"anchor_from\":\"top_right\",\"anchor_to\":\"top_right\","
        "\"controls\":["
        "{\"tsukuyomi_mc_name\":{\"type\":\"label\","
        "\"color\":\"$main_header_text_color\",\"layer\":2,"
        "\"text\":\"Minecraft \"}},"
        "{\"label\":{\"type\":\"label\","
        "\"color\":\"$main_header_text_color\",\"layer\":2,"
        "\"text\":\"#version\","
        "\"bindings\":[{\"binding_name\":\"#version\"}]}}"
        "]}}";
    if (json.find("tsukuyomi_mc_line") == std::string::npos) {
        const std::size_t label = json.find("{\"label\":{", controls);
        if (label == std::string::npos) {
            note(L"[oreui] could not find the game version label (different game version?)");
            return false;
        }
        std::size_t at = label;
        int depth = 0;
        bool inText = false;
        for (; at < json.size(); ++at) {
            const char c = json[at];
            if (inText) {
                if (c == '\\') {
                    ++at;
                } else if (c == '"') {
                    inText = false;
                }
                continue;
            }
            if (c == '"') {
                inText = true;
            } else if (c == '{') {
                ++depth;
            } else if (c == '}') {
                --depth;
                if (depth == 0) {
                    ++at;
                    break;
                }
            }
        }
        if (depth != 0) {
            note(L"[oreui] the version label is not a closed object");
            return false;
        }
        json.replace(label, at - label, kLabelWrapped);
    }

    if (json.find("tsukuyomi_version") == std::string::npos) {
        json.insert(json.find("\"controls\":[", json.find("\"version\":{"))
                        + sizeof("\"controls\":[") - 1,
                    kAdded);
    }

    std::vector<char> made;
    made.reserve(blob.size() + json.size());
    made.insert(made.end(), blob.begin(), blob.begin() + static_cast<std::ptrdiff_t>(base));
    std::uint32_t cursor = 0;
    for (std::uint32_t k = 0; k < count; ++k) {
        const std::size_t at = 0x10 + static_cast<std::size_t>(k) * kArchiveRecord;
        const std::uint32_t off = readU32(blob, at + kArchiveOffsetAt);
        const std::uint32_t len = readU32(blob, at + kArchiveOffsetAt + 4);
        if (base + off + len > blob.size()) {
            note(L"[oreui] an entry points outside the archive");
            return false;
        }
        writeU32(made, at + kArchiveOffsetAt, cursor);
        if (k == target) {
            writeU32(made, at + kArchiveOffsetAt + 4, static_cast<std::uint32_t>(json.size()));
            made.insert(made.end(), json.begin(), json.end());
            cursor += static_cast<std::uint32_t>(json.size());
        } else {
            made.insert(made.end(), blob.begin() + static_cast<std::ptrdiff_t>(base + off),
                        blob.begin() + static_cast<std::ptrdiff_t>(base + off + len));
            cursor += len;
        }
    }

    const std::wstring outDir = root + L"\\Tsukuyomi\\ui";
    CreateDirectoryW((root + L"\\Tsukuyomi").c_str(), nullptr);
    CreateDirectoryW(outDir.c_str(), nullptr);
    const std::wstring outPath = outDir + L"\\ui.brarchive";
    if (sameAsExistingCopy(outPath, made)) {
        g_startScreenNtPath = L"\\??\\" + outPath;
        g_startReady.store(true, std::memory_order_release);
        note(L"[oreui] the title archive copy is already up to date");
        return true;
    }
    HANDLE const out = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        note(L"[oreui] cannot create the ui.brarchive copy");
        return false;
    }
    DWORD wrote = 0;
    const BOOL ok = WriteFile(out, made.data(), static_cast<DWORD>(made.size()), &wrote, nullptr);
    CloseHandle(out);
    if (ok == 0 || wrote != made.size()) {
        note(L"[oreui] cannot write the ui.brarchive copy");
        return false;
    }
    g_startScreenNtPath = L"\\??\\" + outPath;
    g_startReady.store(true, std::memory_order_release);
    note(L"[oreui] added the Tsukuyomi version to the title screen");
    return true;
}

bool buildPatchedBundle()
{
    if (g_ready.load(std::memory_order_acquire)) return true;
    const std::wstring root = versionDir();
    if (root.empty()) {
        g_failure = L"the game folder was not found";
        return false;
    }
    const std::wstring dir = root + L"\\data\\gui\\dist\\hbui";

    WIN32_FIND_DATAW found{};
    const std::wstring pattern = dir + L"\\index-*.js";
    HANDLE const search = FindFirstFileW(pattern.c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) {
        note(L"[oreui] the bundle was not found");
        g_failure = L"the bundle was not found";
        return false;
    }
    const std::wstring name = found.cFileName;
    FindClose(search);

    const std::wstring source = dir + L"\\" + name;
    HANDLE const in = CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (in == INVALID_HANDLE_VALUE) {
        note(L"[oreui] cannot open the bundle");
        g_failure = L"cannot open the bundle";
        return false;
    }
    LARGE_INTEGER size{};
    GetFileSizeEx(in, &size);
    std::vector<char> blob(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    const BOOL read = ReadFile(in, blob.data(), static_cast<DWORD>(blob.size()), &got, nullptr);
    CloseHandle(in);
    if (read == 0 || got != blob.size()) {
        note(L"[oreui] cannot read the bundle");
        g_failure = L"cannot read the bundle";
        return false;
    }

    const std::string_view haystack(blob.data(), blob.size());
    const size_t at = haystack.find(kAnchorHead);
    if (at == std::string_view::npos) {
        note(L"[oreui] could not find where to insert (different game version?)");
        g_failure = L"could not find where to insert (different game version?)";
        return false;
    }
    const size_t valueAt = at + sizeof(kAnchorHead) - 1;
    const size_t comma = haystack.find(',', valueAt);
    if (comma == std::string_view::npos || comma <= valueAt || comma - valueAt > 24) {
        note(L"[oreui] the key group entry has an unexpected shape");
        g_failure = L"the key group entry has an unexpected shape";
        return false;
    }
    const std::string groupName(haystack.substr(valueAt, comma - valueAt));
    std::string body;
    for (const char* id : kOwnIds) {
        body += '"';
        body += id;
        body += "\":";
        body += groupName;
        body += ",";
    }
    std::vector<char> made;
    made.reserve(blob.size() + body.size());
    made.insert(made.end(), blob.begin(), blob.begin() + static_cast<std::ptrdiff_t>(at));
    made.insert(made.end(), body.begin(), body.end());
    made.insert(made.end(), blob.begin() + static_cast<std::ptrdiff_t>(at), blob.end());
    blob.swap(made);

    std::string settingsBundle(blob.begin(), blob.end());
    if (!patchSettingsTabs(settingsBundle)) {
        note(L"[oreui] the settings tabs mapper has an unexpected shape");
        g_failure = L"the settings tabs mapper has an unexpected shape";
        return false;
    }
    blob.assign(settingsBundle.begin(), settingsBundle.end());

    const std::wstring outDir = root + L"\\Tsukuyomi\\hbui";
    CreateDirectoryW((root + L"\\Tsukuyomi").c_str(), nullptr);
    CreateDirectoryW(outDir.c_str(), nullptr);
    const std::wstring outPath = outDir + L"\\" + name;
    if (sameAsExistingCopy(outPath, blob)) {
        g_patchedNtPath = L"\\??\\" + outPath;
        g_ready = true;
        note((L"[oreui] the copy is already up to date " + g_patchedNtPath).c_str());
        return true;
    }
    HANDLE const out = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        note(L"[oreui] cannot create the copy");
        g_failure = L"cannot create the copy";
        return false;
    }
    DWORD put = 0;
    const BOOL wrote = WriteFile(out, blob.data(), static_cast<DWORD>(blob.size()), &put, nullptr);
    CloseHandle(out);
    if (wrote == 0 || put != blob.size()) {
        note(L"[oreui] cannot write the copy");
        g_failure = L"cannot write the copy";
        return false;
    }

    g_patchedNtPath = L"\\??\\" + outPath;
    g_ready = true;
    note((L"[oreui] created the copy " + g_patchedNtPath).c_str());
    return true;
}

}
