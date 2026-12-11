#include "game/OreUiScript.h"
#include "hooks/HookManager.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "game/OreUiPatch.h"
#include "modules/ClickGui.h"
#include "modules/MiniMap.h"
#include "modules/StreamerMode.h"

#include <Windows.h>

#include "memory/Scanner.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>

namespace tsukuyomi::oreuiscript {
namespace {

constexpr char kExecuteScriptSig[] =
    "48 89 74 24 10 48 89 7C 24 20 55 48 8D 6C 24 A9 48 81 EC A0 00 00 00 48 8B F2 48 8B F9 "
    "48 8B 89 28 1E 00 00 BA FF FF 01 00 E8";

constexpr char kAdvanceSig[] =
    "48 8B C4 F2 0F 11 48 10 55 53 56 57 41 54 41 56 41 57 48 8D 68 A1 48 81 EC D0 00 00 00 33 F6 "
    "0F 29 70 B8 89 75 67 48 8B F9 48 8B 89 28 1E 00 00";

constexpr char kModuleName[] = "cohtml.WindowsDesktop.dll";

constexpr char kVanillaKeyGroup[] = "keyboardAndMouse.inputGroup.standard";

using ExecuteScriptFn = void(__fastcall*)(void*, const char*);
using AdvanceFn = std::uintptr_t(__fastcall*)(void*, double);

ExecuteScriptFn g_executeScript = nullptr;
AdvanceFn g_advance = nullptr;
std::atomic_bool g_keyGroupsReady{false};

constexpr int kMaxViews = 32;
struct Done {
    void* view;
    void* context;
};
Done g_done[kMaxViews]{};
int g_doneNext = 0;

std::byte* scanCohtml(const char* signature)
{
    const HMODULE module = GetModuleHandleA(kModuleName);
    if (module == nullptr) {
        return nullptr;
    }
    const ScanHit hit = scanRange(moduleSection(module, ".text"), signature);
    return hit.count == 1 ? hit.address : nullptr;
}

std::string buildScript()
{
    std::string ids;
    const int count = oreui::ownGroupIdCount();
    for (int i = 0; i < count; ++i) {
        const char* const id = oreui::ownGroupId(i);
        if (id == nullptr) {
            continue;
        }
        if (!ids.empty()) {
            ids += ',';
        }
        ids += '"';
        ids += id;
        ids += '"';
    }
    return std::string("(function(){var src=\"") + kVanillaKeyGroup + "\",ids=[" + ids
        + "];ids.forEach(function(id){if(Object.prototype.hasOwnProperty(id))return;"
          "Object.defineProperty(Object.prototype,id,{configurable:true,enumerable:false,"
          "get:function(){var v=this[src];return typeof v===\"function\"?v:undefined;},"
          "set:function(v){Object.defineProperty(this,id,{value:v,writable:true,configurable:true,enumerable:true});}"
          "});});})();";
}

const std::string& script()
{
    static const std::string text = buildScript();
    return text;
}

void* readContext(void* view) noexcept
{
    __try {
        return *reinterpret_cast<void* const*>(static_cast<const char*>(view) + 0x108);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool executeGuarded(void* view, const char* text) noexcept
{
    __try {
        g_executeScript(view, text);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void runOnce(void* view)
{
    void* const context = readContext(view);
    if (context == nullptr) {
        return;
    }
    for (const Done& one : g_done) {
        if (one.view == view && one.context == context) {
            return;
        }
    }
    g_done[g_doneNext] = Done{view, context};
    g_doneNext = (g_doneNext + 1) % kMaxViews;
    const bool ok = executeGuarded(view, script().c_str());
    static std::atomic<int> told{0};
    if (told.fetch_add(1) < 8) {
        if (ok) {
            log().info(L"OreUiScript: ran the key-group script on view {}", view);
        } else {
            log().error(L"OreUiScript: the key-group script raised an exception on view {}", view);
        }
    }
}

std::atomic<bool> g_captureOn{false};
std::array<std::atomic<bool>, 256> g_captureDown{};

struct CaptureView {
    void* view = nullptr;
    std::uint64_t at = 0;
    bool on = false;
};
CaptureView g_captureViews[16];
int g_captureNext = 0;

constexpr char kCaptureOn[] =
    "(function(){var K=window.__tkKc;if(!K){if(!window.engine)return;K=window.__tkKc={on:0};"
    "var f=function(d){return function(e){if(!K.on)return;try{engine.TriggerEvent('tk:kc:'+d+e.keyCode);}catch(x){}};};"
    "window.addEventListener('keydown',f('d'),true);window.addEventListener('keyup',f('u'),true);}K.on=1;})();";
constexpr char kCaptureOff[] = "if(window.__tkKc)window.__tkKc.on=0;";

void captureAdvance(void* view)
{
    const bool want = g_captureOn.load(std::memory_order_acquire);
    CaptureView* slot = nullptr;
    for (CaptureView& one : g_captureViews) {
        if (one.view == view) {
            slot = &one;
            break;
        }
    }
    if (!want) {
        if (slot != nullptr && slot->on) {
            executeGuarded(view, kCaptureOff);
            slot->on = false;
        }
        return;
    }
    if (slot == nullptr) {
        slot = &g_captureViews[g_captureNext];
        g_captureNext = (g_captureNext + 1) % 16;
        *slot = CaptureView{view, 0, false};
    }
    const std::uint64_t now = GetTickCount64();
    if (slot->on && now - slot->at < 300) {
        return;
    }
    slot->at = now;
    slot->on = executeGuarded(view, kCaptureOn);
}

void onCaptureEvent(const char* text)
{
    if (!g_captureOn.load(std::memory_order_acquire) || (text[0] != 'd' && text[0] != 'u')) {
        return;
    }
    const int code = std::atoi(text + 1);
    if (code > 0 && code < 256) {
        g_captureDown[static_cast<std::size_t>(code)].store(text[0] == 'd', std::memory_order_release);
    }
}

constexpr char kDispatchSig[] =
    "48 89 5C 24 18 48 89 74 24 20 55 41 54 41 55 41 56 41 57 48 8B EC 48 83 EC 70 49 83 CF FF 48 89 55 B8 49 8B C7 "
    "4D 8B E1 45 8B E8 4C 8B F1";
using DispatchFn = bool(__fastcall*)(void*, const char*, int, void*);
DispatchFn g_dispatch = nullptr;

bool __fastcall detourDispatch(void* self, const char* name, int argc, void* args)
{
    if (name != nullptr && name[0] == 't' && name[1] == 'k' && name[2] == ':') {
        if (std::strncmp(name + 3, "kc:", 3) == 0) {
            onCaptureEvent(name + 6);
        } else if (std::strncmp(name + 3, "mm:", 3) == 0) {
            MiniMap::instance().onScriptEvent(name + 6);
        } else if (std::strncmp(name + 3, "sm:", 3) == 0) {
            StreamerMode::instance().onScriptEvent(name + 6);
        } else {
            ClickGui::instance().onScriptEvent(name + 3);
        }
        return true;
    }
    return g_dispatch(self, name, argc, args);
}

constexpr char kRunScriptSig[] =
    "48 8B C4 48 89 58 10 48 89 68 20 56 57 41 56 48 83 EC 60 4C 8B F2 48 8B F9 48 8B 51 08 41 8B F1 "
    "48 8D 48 18 49 8B E8 FF 15";
using RunScriptFn = void(__fastcall*)(void*, void*, void*, int, int, void*);
RunScriptFn g_runScript = nullptr;

bool isGameBundle(void* url) noexcept
{
    __try {
        const char* const text = *static_cast<const char* const*>(url);
        return text != nullptr && std::strstr(text, "/hbui/index-") != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void __fastcall detourRunScript(void* context, void* source, void* url, int line, int column, void* cached)
{
    if (ClickGui::instance().holdsBundleOf(context) && isGameBundle(url)) {
        ClickGui::instance().onBundleHeld();
        return;
    }
    if (MiniMap::instance().holdsBundleOf(context) && isGameBundle(url)) {
        MiniMap::instance().onBundleHeld();
        return;
    }
    g_runScript(context, source, url, line, column, cached);
}

std::uintptr_t __fastcall detourAdvance(void* view, double now)
{
    if (view != nullptr && g_executeScript != nullptr) {
        runOnce(view);
        captureAdvance(view);
        ClickGui::instance().onViewAdvance(view);
        MiniMap::instance().onViewAdvance(view);
        StreamerMode::instance().onViewAdvance(view);
    }
    return g_advance(view, now);
}

}

bool keyGroupsReady() { return g_keyGroupsReady.load(std::memory_order_acquire); }

void installAdvanceHook(HookManager& hooks)
{
    std::byte* const execute = scanCohtml(kExecuteScriptSig);
    std::byte* const advance = scanCohtml(kAdvanceSig);
    if (execute == nullptr || advance == nullptr) {
        notice::failOnce("OreUiScript.scan",
                         std::format(L"OreUiScript: cohtml View::{} was not found in {}; the key rows in the Tsukuyomi "
                                     L"settings tabs and JS controls for ClickGUI, MiniMap and StreamerMode are stopped",
                                     execute == nullptr ? L"ExecuteScript" : L"Advance", L"cohtml.WindowsDesktop.dll"),
                         "Key rows and JS controls for ClickGUI, MiniMap and StreamerMode stopped: the Ore UI script hook is unavailable");
        return;
    }
    g_executeScript = reinterpret_cast<ExecuteScriptFn>(execute);
    g_keyGroupsReady.store(hooks.create(advance, reinterpret_cast<void*>(&detourAdvance),
        reinterpret_cast<void**>(&g_advance), L"OreUiViewAdvance"), std::memory_order_release);
}

void* dispatchAddress()
{
    void* const found = scanCohtml(kDispatchSig);
    if (!found) notice::failOnce("OreUiScript.dispatch", L"OreUiScript: JS to DLL dispatch unavailable; UI controls stopped", "JS UI controls stopped: their DLL dispatch hook is unavailable");
    return found;
}

void* dispatchDetour()
{
    return reinterpret_cast<void*>(&detourDispatch);
}

void** dispatchOriginal()
{
    return reinterpret_cast<void**>(&g_dispatch);
}

void* runScriptAddress()
{
    void* const found = scanCohtml(kRunScriptSig);
    if (!found) notice::failOnce("OreUiScript.runScript", L"OreUiScript: bundle evaluation hook unavailable; ClickGUI opens with slower bundle evaluation", "ClickGUI bundle evaluation cannot be skipped; opening may be slower");
    return found;
}

void* runScriptDetour()
{
    return reinterpret_cast<void*>(&detourRunScript);
}

void** runScriptOriginal()
{
    return reinterpret_cast<void**>(&g_runScript);
}

void* context(void* view)
{
    return view != nullptr ? readContext(view) : nullptr;
}

void setKeyCapture(bool on)
{
    for (auto& one : g_captureDown) {
        one.store(false, std::memory_order_relaxed);
    }
    g_captureOn.store(on, std::memory_order_release);
}

bool keyCaptureDown(int keyCode)
{
    return keyCode > 0 && keyCode < 256 && g_captureDown[static_cast<std::size_t>(keyCode)].load(std::memory_order_acquire);
}

void execute(void* view, const char* text)
{
    if (g_executeScript == nullptr || view == nullptr || !executeGuarded(view, text)) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) notice::failOnce("OreUiScript.execute", L"OreUiScript: a UI script could not be run; this UI operation stopped", "A JS UI operation stopped: its script could not be run");
    }
}

}
