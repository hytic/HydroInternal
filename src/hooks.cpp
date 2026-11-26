#include "hooks.h"
#include "globals.h"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <MinHook.h>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace
{
    using Present_t = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
    using Resize_t  = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

    Present_t oPresent = nullptr;  void* pPresent = nullptr;
    Resize_t  oResize  = nullptr;  void* pResize  = nullptr;

    ID3D11Device*           dev = nullptr;
    ID3D11DeviceContext*    ctx = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    HWND    gameWnd  = nullptr;
    WNDPROC oWndProc = nullptr;
    bool    imguiReady = false;

    // Create a throwaway swapchain to read the DXGI vtable addresses.
    bool GetSwapChainFns(void*& present, void*& resize)
    {
        WNDCLASSEXW wc{ sizeof(wc), CS_CLASSDC, DefWindowProcW, 0, 0, GetModuleHandleW(nullptr),
                        nullptr, nullptr, nullptr, nullptr, L"HI_Dummy", nullptr };
        RegisterClassExW(&wc);
        HWND wnd = CreateWindowW(L"HI_Dummy", L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);

        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount       = 1;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferUsage       = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow      = wnd;
        sd.SampleDesc.Count  = 1;
        sd.Windowed          = TRUE;
        sd.SwapEffect        = DXGI_SWAP_EFFECT_DISCARD;

        IDXGISwapChain* sc = nullptr; ID3D11Device* d = nullptr; ID3D11DeviceContext* c = nullptr;
        D3D_FEATURE_LEVEL fl;
        HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                                   D3D11_SDK_VERSION, &sd, &sc, &d, &fl, &c);
        bool ok = SUCCEEDED(hr);
        if (ok)
        {
            void** vt = *reinterpret_cast<void***>(sc);
            present = vt[8];    // IDXGISwapChain::Present
            resize  = vt[13];   // IDXGISwapChain::ResizeBuffers
        }
        if (sc) sc->Release();
        if (c)  c->Release();
        if (d)  d->Release();
        DestroyWindow(wnd);
        UnregisterClassW(L"HI_Dummy", wc.hInstance);
        return ok;
    }

    void CreateRTV(IDXGISwapChain* sc)
    {
        ID3D11Texture2D* bb = nullptr;
        if (SUCCEEDED(sc->GetBuffer(0, IID_PPV_ARGS(&bb))))
        {
            dev->CreateRenderTargetView(bb, nullptr, &rtv);
            bb->Release();
        }
    }

    LRESULT CALLBACK hkWndProc(HWND h, UINT msg, WPARAM w, LPARAM l)
    {
        if (msg == WM_KEYDOWN && w == VK_INSERT && !(l & (1 << 30)))
        {
            g_S.menuOpen = !g_S.menuOpen;
            return 0;
        }

        if (g_S.menuOpen && imguiReady)
        {
            ImGui_ImplWin32_WndProcHandler(h, msg, w, l);

            // Swallow input so the game doesn't look around / walk while using the menu.
            // Key/button UPs are passed through so nothing gets stuck held down.
            switch (msg)
            {
            case WM_INPUT:
                return DefWindowProcW(h, msg, w, l);
            case WM_MOUSEMOVE: case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
            case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
            case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK:
            case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK:
            case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK:
            case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_CHAR:
                return 0;
            }
        }
        return CallWindowProcW(oWndProc, h, msg, w, l);
    }

    HRESULT __stdcall hkPresent(IDXGISwapChain* sc, UINT sync, UINT flags)
    {
        g_Frame++;

        if (!imguiReady && !g_Unload)
        {
            if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&dev))))
            {
                dev->GetImmediateContext(&ctx);
                DXGI_SWAP_CHAIN_DESC desc{};
                sc->GetDesc(&desc);
                gameWnd = desc.OutputWindow;
                CreateRTV(sc);

                ImGui::CreateContext();
                ImGui::GetIO().IniFilename = nullptr;
                ImGui::StyleColorsDark();
                ImGui_ImplWin32_Init(gameWnd);
                ImGui_ImplDX11_Init(dev, ctx);
                oWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(gameWnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hkWndProc)));
                imguiReady = true;
            }
        }

        if (imguiReady && !g_Unload)
        {
            if (!rtv) CreateRTV(sc);

            ImGui::GetIO().MouseDrawCursor = g_S.menuOpen;
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            if (g_S.menuOpen) menu::Draw();
            ImGui::Render();

            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        }

        return oPresent(sc, sync, flags);
    }

    HRESULT __stdcall hkResize(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags)
    {
        if (rtv) { rtv->Release(); rtv = nullptr; }   // recreated lazily in Present
        return oResize(sc, count, w, h, fmt, flags);
    }
}

namespace hooks
{
    bool Init()
    {
        if (!GetSwapChainFns(pPresent, pResize)) return false;
        if (MH_CreateHook(pPresent, &hkPresent, reinterpret_cast<void**>(&oPresent)) != MH_OK) return false;
        if (MH_CreateHook(pResize,  &hkResize,  reinterpret_cast<void**>(&oResize))  != MH_OK) return false;
        return MH_EnableHook(pPresent) == MH_OK && MH_EnableHook(pResize) == MH_OK;
    }

    void Shutdown()
    {
        if (pPresent) MH_DisableHook(pPresent);
        if (pResize)  MH_DisableHook(pResize);
        if (oWndProc && gameWnd) SetWindowLongPtrW(gameWnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(oWndProc));
        Sleep(200);   // let any in-flight Present finish

        if (imguiReady)
        {
            ImGui_ImplDX11_Shutdown();
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
            imguiReady = false;
        }
        if (rtv) { rtv->Release(); rtv = nullptr; }
        if (ctx) { ctx->Release(); ctx = nullptr; }
        if (dev) { dev->Release(); dev = nullptr; }
    }
}
