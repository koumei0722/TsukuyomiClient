#pragma once

namespace tsukuyomi::oreui {

bool installEarlyFileHook();

bool buildPatchedBundle();

bool buildPatchedStartScreen();

bool removeEarlyFileHook();

bool patchReady();

const wchar_t* patchFailure();
void pumpPatchFailure();

const char* ownGroupId(int index);
int ownGroupIdCount();

}
