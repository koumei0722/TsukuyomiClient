#pragma once

#include <Windows.h>

namespace tsukuyomi::render {

bool graphicsModulesLoaded();
bool installOverlayHooks();

void shutdownOverlay();

bool sawD3D12();

}
