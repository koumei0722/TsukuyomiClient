#include "modules/NoScreenDelay.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <cstring>

namespace tsukuyomi {

namespace {

constexpr std::size_t kSiteOffset = 49;
constexpr unsigned char kSiteHead[] = {0x3C, 0x03, 0x0F, 0x95, 0xC0};
constexpr std::size_t kImmediateOffset = 1;

}

NoScreenDelay& NoScreenDelay::instance()
{
    static NoScreenDelay module;
    return module;
}

void NoScreenDelay::onScansReady()
{
    std::byte* const function = Scanner::instance().address(Target::OreUiSceneCanPop);
    if (function == nullptr) {
        {
            static std::atomic_bool told{false};
            if (!told.exchange(true)) {
                notice::failOnce("NoScreenDelay.signature", L"NoScreenDelay: unavailable because its required signature was not found.", "NoScreenDelay: unavailable because its required signature was not found.");
            }
        }
        return;
    }
    std::byte* const site = function + kSiteOffset;
    if (!memory::isReadable(site, sizeof(kSiteHead)) || std::memcmp(site, kSiteHead, sizeof(kSiteHead)) != 0) {
        notice::failOnce("NoScreenDelay.verify",
                         L"NoScreenDelay: the Ore UI screen check did not match; NoScreenDelay is off",
                         "NoScreenDelay is off: the Ore UI screen check was not found");
        return;
    }
    m_patch = makeAtomicPatch(site + kImmediateOffset, {std::byte{0xFF}}, "NoScreenDelay.CanPop");
    if (!m_patch.valid()) {
        return;
    }
    if (enabled()) {
        m_patch.apply();
    }
    log().info(L"NoScreenDelay: the Ore UI screen check was found ({})", enabled() ? L"on" : L"off");
}

void NoScreenDelay::onEnabledChanged(bool enabled)
{
    if (m_patch.valid()) {
        m_patch.setEnabled(enabled);
    }
}

void NoScreenDelay::shutdown()
{
    m_patch.restore();
}

}
