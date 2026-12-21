#pragma once

// One place for "what size is this swap chain, and which window does it belong to": GetDesc1 on IDXGISwapChain1,
// else GetDesc. Used by the ResizeBuffers zero-size fixes (hooks/FG_Hooks.cpp, with_dx12/dx11_with_dx12_sc.cpp).
// Calls into the swap chain, so keep it before any OptiScaler lock (AGENTS.md rule 4).
#include <Windows.h>
#include <dxgi1_2.h>

struct SwapChainSize
{
    bool haveDesc = false;
    UINT width = 0;
    UINT height = 0;
    HWND hwnd = nullptr; // only filled when wantHwnd was set
};

static inline SwapChainSize LookupSwapChainSize(IDXGISwapChain* swapChain, bool wantHwnd)
{
    SwapChainSize out {};
    if (swapChain == nullptr)
        return out;

    IDXGISwapChain1* sc1 = nullptr;
    if (SUCCEEDED(swapChain->QueryInterface(IID_PPV_ARGS(&sc1))) && sc1 != nullptr)
    {
        DXGI_SWAP_CHAIN_DESC1 desc1 {};
        if (SUCCEEDED(sc1->GetDesc1(&desc1)))
        {
            out.haveDesc = true;
            out.width = desc1.Width;
            out.height = desc1.Height;
        }

        HWND scHwnd = nullptr;
        if (wantHwnd && SUCCEEDED(sc1->GetHwnd(&scHwnd)) && scHwnd != nullptr)
            out.hwnd = scHwnd;

        sc1->Release();
    }

    if (!out.haveDesc || (wantHwnd && out.hwnd == nullptr))
    {
        DXGI_SWAP_CHAIN_DESC desc {};
        if (SUCCEEDED(swapChain->GetDesc(&desc)))
        {
            if (!out.haveDesc)
            {
                out.haveDesc = true;
                out.width = desc.BufferDesc.Width;
                out.height = desc.BufferDesc.Height;
            }
            if (wantHwnd && out.hwnd == nullptr && desc.OutputWindow != nullptr)
                out.hwnd = desc.OutputWindow;
        }
    }

    return out;
}
