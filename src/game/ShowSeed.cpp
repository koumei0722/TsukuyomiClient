#include "game/ShowSeed.h"

#include "config/Config.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "memory/Memory.h"
#include "memory/Patch.h"
#include "memory/Scanner.h"

#include <cstddef>
#include <cstring>

namespace tsukuyomi::showseed {

namespace {

constexpr char kSection[] = "ShowSeed";

constexpr std::size_t kTestOffset = 0x2F;
constexpr unsigned char kTestJe[] = {0x84, 0xC0, 0x74};
constexpr std::size_t kJeOffset = kTestOffset + 2;
constexpr unsigned char kPermissionHead[] = {0x48, 0x8B, 0x06, 0x48, 0x8B, 0x80};
constexpr std::size_t kPermissionArgOffset = kJeOffset + 2 + sizeof(kPermissionHead) + 4 + 3;
constexpr unsigned char kPermissionArg[] = {0xBA, 0x05, 0x00, 0x00, 0x00};
constexpr std::size_t kMultiplayerTestOffset = 0x66;
constexpr unsigned char kMultiplayerTestJe[] = {0x84, 0xC0, 0x74};
constexpr unsigned char kReturnDefault[] = {0x89, 0xF8};

Patch g_patch;

}

void start()
{
    tsukuyomi::Json& section = Config::instance().section(kSection);
    Config::keepOnly(section, {"enabled"});
    if (!Config::ensureBool(section, "enabled", true)) {
        log().info(L"ShowSeed: disabled in Tsukuyomi.json");
        return;
    }
    std::byte* const site = Scanner::instance().address(Target::SeedRowVisible);
    if (site == nullptr) {
        notice::failOnce("ShowSeed.signature", L"ShowSeed: the seed row's visibility check was not found",
                         "ShowSeed: unavailable because its required signature was not found.");
        return;
    }
    const auto* const bytes = reinterpret_cast<const unsigned char*>(site);
    constexpr std::size_t kRead = kMultiplayerTestOffset + sizeof(kMultiplayerTestJe) + 1;
    bool shape = memory::isReadable(site, kRead)
        && std::memcmp(bytes + kTestOffset, kTestJe, sizeof(kTestJe)) == 0
        && std::memcmp(bytes + kJeOffset + 2, kPermissionHead, sizeof(kPermissionHead)) == 0
        && std::memcmp(bytes + kPermissionArgOffset, kPermissionArg, sizeof(kPermissionArg)) == 0
        && std::memcmp(bytes + kMultiplayerTestOffset, kMultiplayerTestJe, sizeof(kMultiplayerTestJe)) == 0
        && bytes[kMultiplayerTestOffset + 3] < 0x80;
    const std::size_t returnDefault = shape ? kMultiplayerTestOffset + 4 + bytes[kMultiplayerTestOffset + 3] : 0;
    shape = shape && memory::isReadable(site + returnDefault, sizeof(kReturnDefault))
        && std::memcmp(bytes + returnDefault, kReturnDefault, sizeof(kReturnDefault)) == 0
        && returnDefault - (kJeOffset + 2) < 0x80;
    if (!shape) {
        notice::failOnce("ShowSeed.verify", L"ShowSeed: the seed row's visibility check did not match; not patched",
                         "ShowSeed is off: the seed row's visibility check was not as expected");
        return;
    }
    const auto jump = static_cast<std::byte>(returnDefault - (kJeOffset + 2));
    g_patch = makeAtomicPatch(site + kJeOffset, {std::byte{0xEB}, jump}, "ShowSeed.Visible");
    if (!g_patch.valid()) {
        log().info(L"ShowSeed: disabled in hooks.json");
        return;
    }
    if (g_patch.apply()) {
        log().info(L"ShowSeed: the seed row and Copy seed are shown without operator permission");
    } else {
        notice::failOnce("ShowSeed.apply", L"ShowSeed: could not patch the seed row's visibility check",
                         "ShowSeed: could not patch the seed row's visibility check");
    }
}

void shutdown()
{
    g_patch.restore();
}

}
