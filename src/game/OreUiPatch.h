#pragma once

namespace tsukuyomi::oreui {

bool installEarlyFileHook();
bool buildPatchedStartScreen();
bool removeEarlyFileHook();

void flushPatchNotes();
const wchar_t* patchFailure();
void pumpPatchFailure();

const char* ownGroupId(int index);
int ownGroupIdCount();

}
