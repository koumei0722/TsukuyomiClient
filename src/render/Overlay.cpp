#include "render/Overlay.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "hooks/HookManager.h"

#include <Windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <atomic>
#include <string>

namespace tsukuyomi::render {
namespace {
using Microsoft::WRL::ComPtr;
constexpr size_t kPresentIndex = 8;

using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);

PresentFn g_present = nullptr;

std::atomic<bool> g_active{true};
std::atomic<int> g_drawing{0};

std::atomic<bool> g_loggedPresent{false};
std::atomic<bool> g_sawD3D12{false};
void* vtableEntry(void* object, size_t index)
{
    if (object == nullptr) {
        return nullptr;
    }
    void*** const objectAsVtable = reinterpret_cast<void***>(object);
    void** const vtable = *objectAsVtable;
    return vtable != nullptr ? vtable[index] : nullptr;
}

bool isGameSwapChain(IDXGISwapChain* swapChain, DXGI_SWAP_CHAIN_DESC& descOut)
{
    if (swapChain == nullptr || FAILED(swapChain->GetDesc(&descOut))) {
        return false;
    }
    if (descOut.OutputWindow == nullptr) {
        return false;
    }

    constexpr int kClassNameMax = 64;
    wchar_t className[kClassNameMax]{};
    if (GetClassNameW(descOut.OutputWindow, className, kClassNameMax) == 0) {
        return false;
    }

    return wcscmp(className, L"Bedrock") == 0;
}

void notePresent(IDXGISwapChain* swapChain)
{
    g_drawing.fetch_add(1, std::memory_order_acq_rel);
    if (g_active.load(std::memory_order_acquire)) {
        DXGI_SWAP_CHAIN_DESC desc{};
        static std::atomic<HWND> s_checkedWindow{nullptr};
        static std::atomic<bool> s_checkedIsGame{false};
        if (swapChain != nullptr && SUCCEEDED(swapChain->GetDesc(&desc)) && desc.OutputWindow != nullptr) {
            bool isGame = false;
            if (s_checkedWindow.load(std::memory_order_acquire) == desc.OutputWindow) {
                isGame = s_checkedIsGame.load(std::memory_order_acquire);
            } else {
                DXGI_SWAP_CHAIN_DESC checked{};
                isGame = isGameSwapChain(swapChain, checked);
                if (isGame) {
                    ID3D12Device* device = nullptr;
                    if (SUCCEEDED(swapChain->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&device)))) {
                        device->Release();
                        g_sawD3D12.store(true, std::memory_order_relaxed);
                    }
                }
                s_checkedIsGame.store(isGame, std::memory_order_release);
                s_checkedWindow.store(desc.OutputWindow, std::memory_order_release);
            }
        }
    }
    g_drawing.fetch_sub(1, std::memory_order_acq_rel);
}
void logSwapChain(IDXGISwapChain* swapChain)
{
    if (g_loggedPresent.exchange(true, std::memory_order_relaxed)) {
        return;
    }

    DXGI_SWAP_CHAIN_DESC desc{};
    if (swapChain == nullptr || FAILED(swapChain->GetDesc(&desc))) {
        log().warn(L"Overlay: Present reached but the description could not be read");
        return;
    }

    log().success(L"Overlay: Present reached ({}x{}, hwnd {:#x}, format {}, buffers {})",
                  desc.BufferDesc.Width,
                  desc.BufferDesc.Height, reinterpret_cast<uintptr_t>(desc.OutputWindow),
                  static_cast<int>(desc.BufferDesc.Format), desc.BufferCount);
}

HRESULT __stdcall detourPresent(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags)
{
    logSwapChain(swapChain);

    if ((flags & DXGI_PRESENT_TEST) == 0) {
        notePresent(swapChain);
    }

    if (g_present == nullptr) return DXGI_ERROR_INVALID_CALL;
    return g_present(swapChain, syncInterval, flags);
}

class ProbeWindow {
public:
    ProbeWindow() = default;
    ProbeWindow(const ProbeWindow&) = delete;
    ProbeWindow& operator=(const ProbeWindow&) = delete;

    ~ProbeWindow()
    {
        if (m_window != nullptr) {
            DestroyWindow(m_window);
        }
        if (m_registered) {
            UnregisterClassW(m_className.c_str(), m_instance);
        }
    }

    bool create()
    {
        m_instance = GetModuleHandleW(nullptr);

        m_className = L"TsukuyomiOverlayProbe_"
                      + std::to_wstring(reinterpret_cast<uintptr_t>(&g_present));

        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = DefWindowProcW;
        windowClass.hInstance = m_instance;
        windowClass.lpszClassName = m_className.c_str();
        if (RegisterClassExW(&windowClass) == 0) {
            return false;
        }
        m_registered = true;

        m_window = CreateWindowExW(0, m_className.c_str(), L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                                   nullptr, nullptr, m_instance, nullptr);
        return m_window != nullptr;
    }

    HWND handle() const { return m_window; }

private:
    HMODULE m_instance = nullptr;
    std::wstring m_className;
    bool m_registered = false;
    HWND m_window = nullptr;
};

void* presentFromProbe(IDXGIFactory2* factory, IUnknown* device)
{
    ProbeWindow window;
    if (!window.create()) {
        log().error(L"Overlay: could not create the probe window");
        return nullptr;
    }
    DXGI_SWAP_CHAIN_DESC1 swapDesc{};
    swapDesc.Width = 64;
    swapDesc.Height = 64;
    swapDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapDesc.BufferCount = 2;
    swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    swapDesc.SampleDesc.Count = 1;
    ComPtr<IDXGISwapChain1> swapChain;
    if (FAILED(factory->CreateSwapChainForHwnd(device, window.handle(), &swapDesc, nullptr, nullptr, &swapChain))) {
        return nullptr;
    }
    return vtableEntry(swapChain.Get(), kPresentIndex);
}

void* presentFromD3D12(IDXGIFactory2* factory)
{
    const HMODULE d3d12Module = GetModuleHandleW(L"d3d12.dll");
    if (d3d12Module == nullptr) {
        return nullptr;
    }
    const auto createDevice = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(d3d12Module, "D3D12CreateDevice"));
    ComPtr<ID3D12Device> device;
    if (createDevice == nullptr || FAILED(createDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
        return nullptr;
    }
    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;
    if (FAILED(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)))) {
        return nullptr;
    }
    return presentFromProbe(factory, queue.Get());
}

void* presentFromD3D11(IDXGIFactory2* factory)
{
    HMODULE d3d11Module = GetModuleHandleW(L"d3d11.dll");
    if (d3d11Module == nullptr) {
        d3d11Module = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    if (d3d11Module == nullptr) {
        return nullptr;
    }
    const auto createDevice = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(d3d11Module, "D3D11CreateDevice"));
    ComPtr<ID3D11Device> device;
    for (const D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        if (createDevice != nullptr
            && SUCCEEDED(createDevice(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr))) {
            return presentFromProbe(factory, device.Get());
        }
    }
    return nullptr;
}

bool captureTargets(void*& present)
{
    const HMODULE dxgiModule = GetModuleHandleW(L"dxgi.dll");
    if (dxgiModule == nullptr) {
        log().warn(L"Overlay: dxgi.dll is not loaded yet");
        return false;
    }
    const auto createFactory = reinterpret_cast<HRESULT(__stdcall*)(REFIID, void**)>(
        GetProcAddress(dxgiModule, "CreateDXGIFactory1"));
    ComPtr<IDXGIFactory2> factory;
    if (createFactory == nullptr || FAILED(createFactory(IID_PPV_ARGS(&factory)))) {
        log().error(L"Overlay: could not create a DXGI factory");
        return false;
    }
    present = presentFromD3D12(factory.Get());
    const wchar_t* probe = L"D3D12";
    if (present == nullptr) {
        present = presentFromD3D11(factory.Get());
        probe = L"D3D11";
    }
    if (present == nullptr) {
        log().error(L"Overlay: could not create a probe swap chain (D3D12 nor D3D11)");
        return false;
    }
    log().info(L"Overlay: Present taken from a {} probe swap chain", probe);
    return true;
}

}

bool graphicsModulesLoaded()
{
    return GetModuleHandleW(L"dxgi.dll") != nullptr;
}

bool installOverlayHooks()
{
    void* present = nullptr;
    if (!captureTargets(present)) {
        notice::failOnce("Overlay.presentTargets", L"Overlay: Present targets are unavailable; the F3 graphics API line is not shown", "Present hooks are unavailable; the F3 graphics API line is not shown");
        return false;
    }

    HookManager& hooks = HookManager::instance();

    const bool installed = hooks.create(present, &detourPresent, reinterpret_cast<void**>(&g_present), L"Present");
    if (!installed) notice::failOnce("Overlay.presentInstall", L"Overlay: Present hook could not be installed; the F3 graphics API line is not shown", "Present hook could not be installed; the F3 graphics API line is not shown");
    return installed;
}

bool sawD3D12()
{
    return g_sawD3D12.load(std::memory_order_relaxed);
}

void shutdownOverlay()
{
    g_active.store(false, std::memory_order_release);
    for (int waited = 0; waited < 400 && g_drawing.load(std::memory_order_acquire) != 0; ++waited) {
        Sleep(1);
    }
}

}
