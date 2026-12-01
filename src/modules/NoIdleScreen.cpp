#include "modules/NoIdleScreen.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <cstring>

namespace tsukuyomi {

namespace {

constexpr unsigned char kSiteHead[] = {0x41, 0x80, 0x7F, 0x58, 0x01, 0x75};
constexpr std::size_t kJneOffset = 5;

}

NoIdleScreen& NoIdleScreen::instance()
{
    static NoIdleScreen module;
    return module;
}

void NoIdleScreen::onScansReady()
{
    std::byte* const site = Scanner::instance().address(Target::IdleTimerRouteLoop);
    if (site == nullptr) {
        {
            static std::atomic_bool told{false};
            if (!told.exchange(true)) {
                notice::failOnce("NoIdleScreen.signature", L"NoIdleScreen: unavailable because its required signature was not found.", "NoIdleScreen: unavailable because its required signature was not found.");
            }
        }
        return;
    }
    if (!memory::isReadable(site, sizeof(kSiteHead)) || std::memcmp(site, kSiteHead, sizeof(kSiteHead)) != 0) {
        notice::failOnce("NoIdleScreen.verify",
                         L"NoIdleScreen: the idle timer loop did not match; NoIdleScreen is off",
                         "NoIdleScreen is off: the idle timer loop was not found");
        return;
    }
    m_patch = makeAtomicPatch(site + kJneOffset, {std::byte{0xEB}}, "NoIdleScreen.Loop");
    if (!m_patch.valid()) {
        return;
    }
    if (enabled()) {
        m_patch.apply();
    }
    log().info(L"NoIdleScreen: idle timer loop found ({})", enabled() ? L"on" : L"off");
}

void NoIdleScreen::onEnabledChanged(bool enabled)
{
    if (m_patch.valid()) {
        m_patch.setEnabled(enabled);
    }
}

void NoIdleScreen::shutdown()
{
    m_patch.restore();
}

}
