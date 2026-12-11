#pragma once

namespace tsukuyomi { class HookManager; }

namespace tsukuyomi::oreuiscript {

bool keyGroupsReady();
void installAdvanceHook(HookManager& hooks);

void* dispatchAddress();
void* dispatchDetour();
void** dispatchOriginal();

void* runScriptAddress();
void* runScriptDetour();
void** runScriptOriginal();

void* context(void* view);

void execute(void* view, const char* text);

void setKeyCapture(bool on);
bool keyCaptureDown(int keyCode);

}
