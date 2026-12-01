#include "config/WriteSwitches.h"
#include "core/Client.h"
#include "game/OreUiPatch.h"

#include <Windows.h>

namespace {

#pragma warning(push)
#pragma warning(disable : 4702)
DWORD WINAPI bootstrap(LPVOID parameter)
{
    HMODULE self = static_cast<HMODULE>(parameter);
    const bool detached = tsukuyomi::Client::instance().run();

    const bool fileHookRemoved = tsukuyomi::oreui::removeEarlyFileHook();

    if (!detached || !fileHookRemoved) return 1;
    FreeLibraryAndExitThread(self, 0);
    return 0;
}
#pragma warning(pop)

}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);

        const HANDLE thread = CreateThread(nullptr, 0, &bootstrap, module, 0, nullptr);
        if (!thread) return FALSE;
        CloseHandle(thread);
        tsukuyomi::writes::load();

        if (tsukuyomi::oreui::installEarlyFileHook()) {
            tsukuyomi::oreui::buildPatchedBundle();
            tsukuyomi::oreui::buildPatchedStartScreen();
        }

    }
    return TRUE;
}
