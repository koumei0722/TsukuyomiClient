#pragma once

#include <Windows.h>

namespace tsukuyomi::gamepointer {

void* detour();
void** original();

bool position(POINT& out);

}
