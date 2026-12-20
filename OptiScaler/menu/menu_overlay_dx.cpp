#include "pch.h"
#include <atomic>
#include "menu_overlay_base.h"
#include "menu_overlay_dx.h"

#include <Util.h>
#include <Logger.h>
#include <Config.h>
#include <misc/DeferredRelease.h>
#include <resource_tracking/GenericDepth_Dx12.h>
#include <dlssnr/DlssNr_ExposureScan_Dx11.h>
#include <resource_tracking/GenericDepth_Dx11.h>
#include <native/NativeDriverDx12.h>
#include <native/NativeDriverDx11.h>
#include <hooks/FG_Hooks.h>
#include <output/SdrToHdr_Dx11Present.h>

#include <imgui/imgui_impl_dx11.h>
#include <imgui/imgui_impl_dx12.h>
#include <imgui/imgui_impl_win32.h>

#include <atomic>
#include <chrono>

// menu
// DXGI allows up to 16 buffers; XeFG with many generated frames (6X) has more than 8
static int const NUM_BACK_BUFFERS = 16;
static int const SRV_HEAP_SIZE = 128; // the Compact view may use 96 (RmlRender::kMaxAllTextures)
static bool _dx11Device = false;
static bool _dx12Device = false;

// for dx11
static ID3D11Device* g_pd3dDevice = nullptr;
static ID3D11Device* g_pd3dBackendDevice = nullptr;
static ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
static ID3D11RenderTargetView* g_pd3dRenderTarget = nullptr;

// for dx12
static ID3D12Device* g_pd3dDeviceParam = nullptr;
static ID3D12DescriptorHeap* g_pd3dRtvDescHeap = nullptr;
static ID3D12DescriptorHeap* g_pd3dSrvDescHeap = nullptr;
static DescriptorHeapAllocator g_pd3dSrvDescHeapAlloc;
static ID3D12CommandQueue* g_pd3dCommandQueue = nullptr;
static ID3D12GraphicsCommandList* g_pd3dCommandList = nullptr;
static ID3D12CommandAllocator* g_commandAllocators[NUM_BACK_BUFFERS] = {};
static ID3D12Resource* g_mainRenderTargetResource[NUM_BACK_BUFFERS] = {};
static D3D12_CPU_DESCRIPTOR_HANDLE g_mainRenderTargetDescriptor[NUM_BACK_BUFFERS] = {};

// current command queue for dx12 swapchain
static IUnknown* currentSCCommandQueue = nullptr;

// status
static bool _isInited = false;
static bool _d3d12Captured = false;

// for showing
static bool _showRenderImGuiDebugOnce = true;

// A game with two windows presents on two threads, but the menu and its ImGui context are one. The menu stays on one
// window while that window keeps presenting: a window inside it (video player, web view) never takes it, its parent
// always does, and another window takes it only after a second without a present from the owner. A window that does
// not own the menu returns before it touches ImGui or any render target. No lock: a second window racing in the same
// tick is the old behaviour, a lock held across Present could invert with the frame generation present path.
static std::atomic<HWND> _menuOwnerWindow { nullptr };
static std::atomic<int64_t> _menuOwnerLastPresentMs { 0 };

static int64_t NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

static bool MenuOnOtherWindow(HWND hWnd)
{
    const HWND owner = _menuOwnerWindow.load();

    if (hWnd == nullptr || owner == nullptr || owner == hWnd || !IsWindow(owner))
        return false;

    // While frame generation runs, the window it presents on always takes the menu, so a side window that presented
    // first cannot lock it out (without frame generation every window counts as "not another", so no rule from it)
    if (State::Instance().currentFGSwapchain != nullptr && !FGHooks::IsOtherWindowThanFG(hWnd) && !IsChild(owner, hWnd))
        return false;

    // Inside the owner: never takes the menu
    if (IsChild(owner, hWnd))
        return true;

    // The owner is inside this window: the parent always takes it
    if (IsChild(hWnd, owner))
        return false;

    return NowMs() - _menuOwnerLastPresentMs.load() < 1000;
}

static IID streamlineRiid {};
static bool CheckForRealObject(std::string functionName, IUnknown* pObject, IUnknown** ppRealObject)
{
    if (streamlineRiid.Data1 == 0)
    {
        auto iidResult = IIDFromString(L"{ADEC44E2-61F0-45C3-AD9F-1B37379284FF}", &streamlineRiid);

        if (iidResult != S_OK)
            return false;
    }

    auto qResult = pObject->QueryInterface(streamlineRiid, (void**) ppRealObject);

    if (qResult == S_OK && *ppRealObject != nullptr)
    {
        LOG_INFO("{} Streamline proxy found!", functionName);
        (*ppRealObject)->Release();
        return true;
    }

    return false;
}

static int GetCorrectDXGIFormat(int eCurrentFormat)
{
    switch (eCurrentFormat)
    {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    }

    return eCurrentFormat;
}

static bool IsRendererBackend(const char* name)
{
    auto backend = ImGui::GetCurrentContext() != nullptr ? ImGui::GetIO().BackendRendererName : nullptr;
    return backend != nullptr && strcmp(backend, name) == 0;
}

static void CreateRenderTargetDx12(ID3D12Device* device, IDXGISwapChain* pSwapChain)
{
    LOG_FUNC();

    DXGI_SWAP_CHAIN_DESC sd;
    HRESULT hr = pSwapChain->GetDesc(&sd);

    if (hr != S_OK)
    {
        LOG_ERROR("pSwapChain->GetDesc: {0:X}", (unsigned long) hr);
        return;
    }

    LOG_INFO("Swapchain has {} buffers, the menu has {}", sd.BufferCount, (int) NUM_BACK_BUFFERS);

    for (UINT i = 0; i < sd.BufferCount; ++i)
    {
        // The descriptors are made with ImGui's D3D12 backend (RenderImGui_DX12); with another backend already holding
        // ImGui they stay empty, and a view created at address 0 crashes in the driver
        if (i >= NUM_BACK_BUFFERS || g_mainRenderTargetDescriptor[i].ptr == 0)
        {
            static bool warned = false;

            if (!warned)
            {
                warned = true;
                LOG_WARN("The menu's D3D12 render target descriptors are not set up (another ImGui backend is active): "
                         "no menu on this swapchain");
            }

            return;
        }

        ID3D12Resource* pBackBuffer = nullptr;
        auto result = pSwapChain->GetBuffer(i, IID_PPV_ARGS(&pBackBuffer));

        if (result != S_OK)
        {
            LOG_ERROR("pSwapChain->GetBuffer: {:X}", (unsigned long) result);
            return;
        }

        if (pBackBuffer != nullptr)
        {
            D3D12_RENDER_TARGET_VIEW_DESC desc = {};
            desc.Format = static_cast<DXGI_FORMAT>(GetCorrectDXGIFormat(sd.BufferDesc.Format));
            desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;

            device->CreateRenderTargetView(pBackBuffer, &desc, g_mainRenderTargetDescriptor[i]);
            g_mainRenderTargetResource[i] = pBackBuffer;
        }
    }

    LOG_INFO("done!");
}

// One timeline per overlay queue. The queue stays alive until a full cleanup,
// including retries after ExecuteCommandLists succeeded but Signal failed.
static ID3D12Fence* g_overlayFence = nullptr;
static UINT64 g_overlayFenceValue = 0;
static UINT g_menuSlot = 0;
static UINT64 g_allocatorFenceValues[NUM_BACK_BUFFERS] = {};
static bool g_overlaySignalPending = false;
static bool g_overlayCleanupPending = false;
static bool g_overlayFullCleanup = false;

enum class OverlayProgress
{
    Complete,
    Pending,
    Removed
};

static OverlayProgress OverlayStatus(UINT64 target)
{
    if (!g_overlayFence)
        return target == 0 && !g_overlaySignalPending ? OverlayProgress::Complete : OverlayProgress::Pending;

    const UINT64 done = g_overlayFence->GetCompletedValue();
    if (done == UINT64_MAX)
        return OverlayProgress::Removed;
    if (g_overlaySignalPending || done < target)
        return OverlayProgress::Pending;
    return OverlayProgress::Complete;
}

// Do not advance the allocator or the ImGui frame ring until a new marker
// has actually been queued. Never use a later Present's queue for the retry.
static OverlayProgress FinishOverlaySignal(bool retry = true)
{
    if (!g_overlaySignalPending)
        return OverlayProgress::Complete;
    if (retry && OverlayStatus(0) == OverlayProgress::Removed)
        return OverlayProgress::Removed;
    if (!g_overlayFence || !g_pd3dCommandQueue)
        return OverlayProgress::Pending;

    const UINT64 next = g_overlayFenceValue + 1;
    if (FAILED(g_pd3dCommandQueue->Signal(g_overlayFence, next)))
    {
        if (g_pd3dDeviceParam && FAILED(g_pd3dDeviceParam->GetDeviceRemovedReason()))
            return OverlayProgress::Removed;
        return OverlayStatus(next);
    }

    g_overlayFenceValue = next;
    g_allocatorFenceValues[g_menuSlot] = next;
    g_menuSlot = (g_menuSlot + 1) % NUM_BACK_BUFFERS;
    g_overlaySignalPending = false;
    return OverlayProgress::Complete;
}

static OverlayProgress WaitOverlayFence(UINT64 target, DWORD timeout)
{
    auto status = OverlayStatus(target);
    if (status != OverlayProgress::Pending || !timeout || !g_overlayFence || g_overlaySignalPending)
        return status;

    // Keep the event alive across timeout. A late notification for an older
    // value is only a wake-up, never proof that the current target completed.
    static HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event || FAILED(g_overlayFence->SetEventOnCompletion(target, event)))
        return OverlayStatus(target);

    const auto deadline = GetTickCount64() + timeout;
    while ((status = OverlayStatus(target)) == OverlayProgress::Pending)
    {
        const auto now = GetTickCount64();
        if (now >= deadline || WaitForSingleObject(event, (DWORD) (deadline - now)) != WAIT_OBJECT_0)
            return OverlayStatus(target);
    }
    return status;
}

static bool PrepareOverlayDraw(ID3D12Device* device)
{
    if (!g_pd3dCommandQueue || g_overlayCleanupPending)
        return false;
    if (!g_overlayFence && FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_overlayFence))))
    {
        g_overlayFence = nullptr;
        return false;
    }
    if (FinishOverlaySignal() != OverlayProgress::Complete || g_overlayFenceValue >= UINT64_MAX - 1)
        return false;
    return WaitOverlayFence(g_allocatorFenceValues[g_menuSlot], 100) == OverlayProgress::Complete;
}

static OverlayProgress DrainOverlay(DWORD timeout)
{
    const auto marker = FinishOverlaySignal();
    return marker == OverlayProgress::Complete ? WaitOverlayFence(g_overlayFenceValue, timeout) : marker;
}

static bool CleanupRenderTargetDx12(bool clearQueue)
{
    if (!_isInited || !_dx12Device)
        return !g_overlayCleanupPending;
    if (State::Instance().isShuttingDown)
        return false;

    clearQueue = clearQueue || g_overlayFullCleanup;
    const auto progress = DrainOverlay(g_overlayCleanupPending ? 0 : 2000);
    if (progress == OverlayProgress::Pending)
    {
        if (!g_overlayCleanupPending)
            LOG_WARN("Overlay GPU work pending, deferring DX12 cleanup");
        g_overlayCleanupPending = true;
        g_overlayFullCleanup = clearQueue;
        return false;
    }
    // A removed device permits teardown only. Never reset its allocators for reuse.
    if (progress == OverlayProgress::Removed)
        clearQueue = true;
    g_overlayCleanupPending = false;
    g_overlayFullCleanup = false;

    for (UINT i = 0; i < NUM_BACK_BUFFERS; ++i)
    {
        SAFE_RELEASE(g_mainRenderTargetResource[i]);
    }

    LOG_TRACE("clearQueue: {}", clearQueue);

    if (clearQueue)
    {
        if (MenuOverlayBase::IsInited() && g_pd3dDeviceParam != nullptr && g_pd3dSrvDescHeap != nullptr &&
            IsRendererBackend("imgui_impl_dx12"))
        {
            // std::this_thread::sleep_for(std::chrono::milliseconds(500));
            ImGui_ImplDX12_Shutdown(false);
        }

        DeferredRelease::Release(g_pd3dRtvDescHeap);
        DeferredRelease::Release(g_pd3dSrvDescHeap);

        for (UINT i = 0; i < NUM_BACK_BUFFERS; ++i)
        {
            DeferredRelease::Release(g_commandAllocators[i]);
        }

        DeferredRelease::Release(g_pd3dCommandList);

        SAFE_RELEASE(g_pd3dCommandQueue);
        g_overlaySignalPending = false;
        g_pd3dDeviceParam = nullptr;

        g_pd3dSrvDescHeapAlloc.Destroy();

        // Made again on the device the overlay is set up on next
        SAFE_RELEASE(g_overlayFence);
        g_overlayFenceValue = 0;
        g_menuSlot = 0;
        memset(g_allocatorFenceValues, 0, sizeof(g_allocatorFenceValues));

        _dx12Device = false;
        _isInited = false;
    }
    return true;
}

static void CreateRenderTargetDx11(IDXGISwapChain* pSwapChain)
{
    ID3D11Texture2D* pBackBuffer = NULL;
    pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));

    if (pBackBuffer)
    {
        DXGI_SWAP_CHAIN_DESC sd;
        pSwapChain->GetDesc(&sd);

        D3D11_RENDER_TARGET_VIEW_DESC desc = {};
        desc.Format = static_cast<DXGI_FORMAT>(GetCorrectDXGIFormat(sd.BufferDesc.Format));
        desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;

        g_pd3dDevice->CreateRenderTargetView(pBackBuffer, &desc, &g_pd3dRenderTarget);
        pBackBuffer->Release();
    }
}

static void CleanupRenderTargetDx11(bool shutDown)
{
    if (!_isInited || !_dx11Device || State::Instance().isShuttingDown)
        return;

    if (!shutDown)
        LOG_FUNC();

    SAFE_RELEASE(g_pd3dRenderTarget);

    // The Optical F5Low debug view's shared copies belong to this device.
    NativeMotionDx11::ReleaseDebugViews();

    if (g_pd3dDevice != nullptr)
        g_pd3dDevice = nullptr;

    _dx11Device = false;
    _isInited = false;
}

static void RenderImGui_DX11(IDXGISwapChain* pSwapChain)
{
    bool drawMenu = false;

    do
    {
        if (!MenuOverlayBase::IsInited())
            break;

        // Draw only when menu activated
        // if (!MenuOverlayBase::IsVisible())
        //    break;

        if (!_dx11Device || g_pd3dDevice == nullptr)
            break;

        drawMenu = true;

    } while (false);

    if (!drawMenu)
    {
        MenuOverlayBase::HideMenu();
        return;
    }

    LOG_FUNC();

    // The motion step reads the finished picture before the menu is drawn onto it (does nothing unless it is on).
    NativeMotionDx11::OnPresent(pSwapChain, g_pd3dDevice);

    // HDR output (Direct3D 11): the game's picture, with that step's result in it, becomes the real HDR buffer before the menu
    // is drawn on it
    SdrToHdr::RunPendingDx11Pass();

    ImGuiIO& io = ImGui::GetIO();
    (void) io;

    // The game can recreate its device on the same window
    if (IsRendererBackend("imgui_impl_dx11") && g_pd3dBackendDevice != g_pd3dDevice)
        ImGui_ImplDX11_Shutdown(false);

    if (io.BackendRendererUserData == nullptr)
    {
        if (pSwapChain->GetDevice(IID_PPV_ARGS(&g_pd3dDevice)) == S_OK)
        {
            g_pd3dDevice->Release();
            g_pd3dDevice->GetImmediateContext(&g_pd3dDeviceContext);
            g_pd3dDeviceContext->Release();

            if (ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext))
                g_pd3dBackendDevice = g_pd3dDevice;
        }
    }

    if (_isInited)
    {
        if (!g_pd3dRenderTarget)
            CreateRenderTargetDx11(pSwapChain);

        if (ImGui::GetCurrentContext() && g_pd3dRenderTarget)
        {
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();

            // The Optical F5Low debug view's copy for this menu frame is made while the menu is drawn, and its read
            // is fenced after the draw.
            NativeMotionDx11::BeginDebugFrame(g_pd3dDevice);

            if (MenuOverlayBase::RenderMenu())
            {
                ImGui::Render();

                ID3D11RenderTargetView* gameRtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
                ID3D11DepthStencilView* gameDsv = nullptr;
                g_pd3dDeviceContext->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, gameRtvs, &gameDsv);

                g_pd3dDeviceContext->OMSetRenderTargets(1, &g_pd3dRenderTarget, NULL);
                ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

                // Game can rely on its bindings, a bound back buffer also fails its ResizeBuffers.
                // Only the slots it used, UAVs share the output slots
                UINT gameRtvCount = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
                while (gameRtvCount > 1 && gameRtvs[gameRtvCount - 1] == nullptr)
                    gameRtvCount--;

                g_pd3dDeviceContext->OMSetRenderTargets(gameRtvCount, gameRtvs, gameDsv);

                for (auto rtv : gameRtvs)
                {
                    if (rtv != nullptr)
                        rtv->Release();
                }

                if (gameDsv != nullptr)
                    gameDsv->Release();
            }

            NativeMotionDx11::EndDebugFrame();
        }
    }
}

static void RenderImGui_DX12(IDXGISwapChain* pSwapChainPlain)
{
    bool drawMenu = false;
    IDXGISwapChain3* pSwapChain = nullptr;

    do
    {
        if (pSwapChainPlain->QueryInterface(IID_PPV_ARGS(&pSwapChain)) != S_OK || pSwapChain == nullptr)
            return;

        if (!MenuOverlayBase::IsInited())
            break;

        // Draw only when menu activated
        // if (!MenuOverlayBase::IsVisible())
        //    break;

        if (!_dx12Device || currentSCCommandQueue == nullptr || g_pd3dDeviceParam == nullptr)
            break;

        drawMenu = true;

    } while (false);

    if (!drawMenu)
    {
        MenuOverlayBase::HideMenu();
        auto releaseResult = pSwapChain->Release();
        return;
    }

    LOG_FUNC();

    // Get device from swapchain
    ID3D12Device* device = g_pd3dDeviceParam;

    ImGuiIO& io = ImGui::GetIO();
    (void) io;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    // Generate ImGui resources
    if (!io.BackendRendererUserData && currentSCCommandQueue != nullptr)
    {
        LOG_DEBUG("ImGui::GetIO().BackendRendererUserData == nullptr");

        HRESULT result;

        {
            D3D12_DESCRIPTOR_HEAP_DESC desc = {};
            desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            desc.NumDescriptors = NUM_BACK_BUFFERS;
            desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
            desc.NodeMask = 1;

            {
                ScopedSkipHeapCapture skipHeapCapture {};
                result = device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&g_pd3dRtvDescHeap));
            }

            if (result != S_OK)
            {
                LOG_ERROR("CreateDescriptorHeap(g_pd3dRtvDescHeap): {0:X}", (unsigned long) result);
                MenuOverlayBase::HideMenu();
                CleanupRenderTargetDx12(true);
                pSwapChain->Release();
                return;
            }

            SIZE_T rtvDescriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
            D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = g_pd3dRtvDescHeap->GetCPUDescriptorHandleForHeapStart();

            for (UINT i = 0; i < NUM_BACK_BUFFERS; ++i)
            {
                g_mainRenderTargetDescriptor[i] = rtvHandle;
                rtvHandle.ptr += rtvDescriptorSize;
            }
        }

        {
            D3D12_DESCRIPTOR_HEAP_DESC desc = {};
            desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            desc.NumDescriptors = SRV_HEAP_SIZE;
            desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

            {
                ScopedSkipHeapCapture skipHeapCapture {};
                result = device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&g_pd3dSrvDescHeap));
            }

            if (result != S_OK)
            {
                LOG_ERROR("CreateDescriptorHeap(g_pd3dSrvDescHeap): {0:X}", (unsigned long) result);
                MenuOverlayBase::HideMenu();
                CleanupRenderTargetDx12(true);
                pSwapChain->Release();
                return;
            }

            g_pd3dSrvDescHeapAlloc.Create(device, g_pd3dSrvDescHeap);
        }

        for (UINT i = 0; i < NUM_BACK_BUFFERS; ++i)
        {
            result =
                device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_commandAllocators[i]));

            if (result != S_OK)
            {
                LOG_ERROR("CreateCommandAllocator[{0}]: {1:X}", i, (unsigned long) result);
                MenuOverlayBase::HideMenu();
                CleanupRenderTargetDx12(true);
                pSwapChain->Release();
                return;
            }
        }

        result = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_commandAllocators[0], NULL,
                                           IID_PPV_ARGS(&g_pd3dCommandList));
        if (result != S_OK)
        {
            LOG_ERROR("CreateCommandList: {0:X}", (unsigned long) result);
            MenuOverlayBase::HideMenu();
            CleanupRenderTargetDx12(true);
            pSwapChain->Release();
            return;
        }

        g_pd3dCommandList->SetName(L"Menu overlay");

        result = g_pd3dCommandList->Close();
        if (result != S_OK)
        {
            LOG_ERROR("g_pd3dCommandList->Close: {0:X}", (unsigned long) result);
            MenuOverlayBase::HideMenu();
            CleanupRenderTargetDx12(false);
            pSwapChain->Release();
            return;
        }

        DXGI_SWAP_CHAIN_DESC scDesc;
        pSwapChain->GetDesc(&scDesc);

        ImGui_ImplDX12_InitInfo initInfo {};
        initInfo.Device = device;
        initInfo.CommandQueue = g_pd3dCommandQueue;
        initInfo.NumFramesInFlight = NUM_BACK_BUFFERS;
        // Same format as the render target views
        initInfo.RTVFormat = static_cast<DXGI_FORMAT>(GetCorrectDXGIFormat(scDesc.BufferDesc.Format));
        initInfo.DSVFormat = DXGI_FORMAT_UNKNOWN;
        initInfo.SrvDescriptorHeap = g_pd3dSrvDescHeap;
        initInfo.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE* out_cpu_handle,
                                           D3D12_GPU_DESCRIPTOR_HANDLE* out_gpu_handle)
        { return g_pd3dSrvDescHeapAlloc.Alloc(out_cpu_handle, out_gpu_handle); };
        initInfo.SrvDescriptorFreeFn =
            [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE cpu_handle, D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle)
        { return g_pd3dSrvDescHeapAlloc.Free(cpu_handle, gpu_handle); };

        ImGui_ImplDX12_Init(&initInfo);

        pSwapChain->Release();
        return;
    }

    if (_isInited && currentSCCommandQueue != nullptr)
    {
        // Generate render targets
        if (!g_mainRenderTargetResource[0])
        {
            CreateRenderTargetDx12(device, pSwapChain);
            pSwapChain->Release();
            return;
        }

        // If everything is ready render the frame
        if (ImGui::GetCurrentContext() && g_mainRenderTargetResource[0])
        {
            _showRenderImGuiDebugOnce = true;

            if (!PrepareOverlayDraw(device))
            {
                pSwapChain->Release();
                return;
            }
            ImGui_ImplDX12_NewFrame();

            if (MenuOverlayBase::RenderMenu())
            {
                ImGui::Render();

                UINT backBufferIdx = pSwapChain->GetCurrentBackBufferIndex();

                // Past the arrays (or a buffer that has no view) reads whatever lies next to them as an allocator
                if (backBufferIdx >= NUM_BACK_BUFFERS || g_mainRenderTargetResource[backBufferIdx] == nullptr)
                {
                    static bool said = false;

                    if (!said)
                    {
                        said = true;
                        DXGI_SWAP_CHAIN_DESC scDescIdx {};
                        pSwapChain->GetDesc(&scDescIdx);
                        LOG_WARN("The menu has no render target for back buffer {} (swapchain has {} buffers, the menu "
                                 "{}): no menu this frame",
                                 backBufferIdx, scDescIdx.BufferCount, (int) NUM_BACK_BUFFERS);
                    }

                    pSwapChain->Release();
                    return;
                }

                ID3D12CommandAllocator* commandAllocator = g_commandAllocators[g_menuSlot];

                auto result = commandAllocator->Reset();
                if (result != S_OK)
                {
                    LOG_ERROR("commandAllocator->Reset: {0:X}", (unsigned long) result);
                    CleanupRenderTargetDx12(false);
                    pSwapChain->Release();
                    return;
                }

                D3D12_RESOURCE_BARRIER barrier = {};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
                barrier.Transition.pResource = g_mainRenderTargetResource[backBufferIdx];
                barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
                barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;

                result = g_pd3dCommandList->Reset(commandAllocator, nullptr);
                if (result != S_OK)
                {
                    LOG_ERROR("g_pd3dCommandList->Reset: {0:X}", (unsigned long) result);
                    pSwapChain->Release();
                    return;
                }

                // The depth finder's preview reads back its copy on this list.
                GenericDepthDx12::RecordPreviewCopy(g_pd3dCommandList);

                g_pd3dCommandList->ResourceBarrier(1, &barrier);
                g_pd3dCommandList->OMSetRenderTargets(1, &g_mainRenderTargetDescriptor[backBufferIdx], FALSE, NULL);
                g_pd3dCommandList->SetDescriptorHeaps(1, &g_pd3dSrvDescHeap);

                ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), g_pd3dCommandList);

                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
                barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
                g_pd3dCommandList->ResourceBarrier(1, &barrier);

                result = g_pd3dCommandList->Close();
                if (result != S_OK)
                {
                    LOG_ERROR("g_pd3dCommandList->Close: {0:X}", (unsigned long) result);
                    CleanupRenderTargetDx12(true);
                    pSwapChain->Release();
                    return;
                }

                ID3D12CommandList* ppCommandLists[] = { g_pd3dCommandList };
                g_overlaySignalPending = true;
                g_pd3dCommandQueue->ExecuteCommandLists(1, ppCommandLists);
                if (FinishOverlaySignal(false) != OverlayProgress::Complete)
                    LOG_WARN("Overlay fence signal failed, blocking draws until the original queue is tracked");
            }
        }
        else
        {
            if (_showRenderImGuiDebugOnce)
                LOG_INFO("!(ImGui::GetCurrentContext() && currentSCCommandQueue && g_mainRenderTargetResource[0])");

            MenuOverlayBase::HideMenu();
            _showRenderImGuiDebugOnce = false;
        }
    }

    pSwapChain->Release();
}

ID3D12GraphicsCommandList* MenuOverlayDx::MenuCommandList() { return g_pd3dCommandList; }

ID3D12DescriptorHeap* MenuOverlayDx::SrvHeap() { return g_pd3dSrvDescHeap; }

bool MenuOverlayDx::AllocSrv(D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu)
{
    if (g_pd3dSrvDescHeap == nullptr || g_pd3dSrvDescHeapAlloc.FreeIndices.Size <= 0)
        return false;

    g_pd3dSrvDescHeapAlloc.Alloc(cpu, gpu);
    return true;
}

void MenuOverlayDx::FreeSrv(D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE gpu)
{
    if (g_pd3dSrvDescHeap != nullptr)
        g_pd3dSrvDescHeapAlloc.Free(cpu, gpu);
}

// Present never waits for another CPU owner. Resize may briefly wait for the
// last Present to leave, including the window after its final cleanup check.
static std::atomic<DWORD> g_overlayOwner { 0 };
static std::atomic<unsigned> g_cleanupRequests { 0 };
static std::atomic<unsigned> g_cleanupWaiters { 0 };
struct OverlayAccess
{
    bool acquired = false;

    explicit OverlayAccess(DWORD waitMs = 0)
    {
        if (!waitMs && g_cleanupWaiters.load(std::memory_order_acquire))
            return;

        const DWORD self = GetCurrentThreadId();
        DWORD expected = 0;
        acquired = g_overlayOwner.compare_exchange_strong(expected, self, std::memory_order_acquire);
        if (acquired || !waitMs || expected == self)
            return;

        const auto deadline = GetTickCount64() + waitMs;
        g_cleanupWaiters.fetch_add(1, std::memory_order_acq_rel);
        do
        {
            Sleep(1);
            expected = 0;
            acquired = g_overlayOwner.compare_exchange_strong(expected, self, std::memory_order_acquire);
        } while (!acquired && GetTickCount64() < deadline);
        g_cleanupWaiters.fetch_sub(1, std::memory_order_release);
    }

    OverlayAccess(const OverlayAccess&) = delete;
    OverlayAccess& operator=(const OverlayAccess&) = delete;

    ~OverlayAccess()
    {
        if (acquired)
            g_overlayOwner.store(0, std::memory_order_release);
    }
};

static bool ProcessOverlayCleanup()
{
    const unsigned requests = g_cleanupRequests.exchange(0, std::memory_order_acquire);
    if (!requests && !g_overlayCleanupPending)
        return true;
    if (_dx11Device)
    {
        CleanupRenderTargetDx11(false);
        return true;
    }
    return CleanupRenderTargetDx12((requests & 2u) != 0);
}

void MenuOverlayDx::CleanupRenderTarget(bool clearQueue, HWND hWnd)
{
    LOG_FUNC();

    auto fg = State::Instance().currentFG;
    if (fg != nullptr && fg->FrameGenerationContext() != nullptr && fg->IsActive())
    {
        State::Instance().fgChanged = true;
        fg->UpdateTarget();
        fg->Deactivate();
    }

    g_cleanupRequests.fetch_or(clearQueue ? 2u : 1u, std::memory_order_release);
    OverlayAccess access(80);
    if (access.acquired)
        ProcessOverlayCleanup();
}

void MenuOverlayDx::Present(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags,
                            const DXGI_PRESENT_PARAMETERS* pPresentParameters, IUnknown* pDevice, HWND hWnd, bool isUWP)
{
    // D3D12's finder closes its frame with the native input step (NativeMotionDx12::OnPresent / OnFGPresent). Under
    // Dx11wDx12SC the D3D11 finder's frame is closed by NativeMotionDx11::OnFGPresent instead: frame generation's present
    // still reaches here, and a second close in the same frame sees no draws and resets every candidate's warm-up.
    if (State::Instance().swapchainInteropApi == SwapchainInteropApi::None)
    {
        GenericDepthDx11::OnPresent(pSwapChain);
        DlssNr::ExposureScanDx11::OnPresent(pSwapChain);
    }

    OverlayAccess access;
    if (!access.acquired)
        return;
    if (g_cleanupRequests.load(std::memory_order_acquire) || g_overlayCleanupPending)
    {
        // Do not rebuild the back buffers in the same Present that retires them.
        ProcessOverlayCleanup();
        return;
    }

    if (!Config::Instance()->OverlayMenu.value_or_default())
    {
        // Normally this step runs inside RenderImGui_DX11, as part of the overlay's own device capture; with the
        // overlay off that capture never happens, so grab the device just for this call -- it does nothing unless
        // native input (no frame generation) is actually on.
        ID3D11Device* device = nullptr;
        if (pDevice->QueryInterface(IID_PPV_ARGS(&device)) == S_OK)
        {
            NativeMotionDx11::OnPresent(pSwapChain, device);
            device->Release();
            SdrToHdr::RunPendingDx11Pass();
        }

        MenuOverlayBase::Present();
        return;
    }

    LOG_DEBUG("");

    if (MenuOnOtherWindow(hWnd))
    {
        LOG_TRACE("Menu is on window {:X}, skipping the swapchain of {:X}", (size_t) _menuOwnerWindow.load(),
                  (size_t) hWnd);

        // Only the menu is skipped: the motion step and the HDR pass belong to this swapchain's picture
        ID3D11Device* otherDevice = nullptr;
        if (pDevice->QueryInterface(IID_PPV_ARGS(&otherDevice)) == S_OK)
        {
            NativeMotionDx11::OnPresent(pSwapChain, otherDevice);
            otherDevice->Release();
            SdrToHdr::RunPendingDx11Pass();
        }

        return;
    }

    _menuOwnerWindow.store(hWnd);
    _menuOwnerLastPresentMs.store(NowMs());

    ID3D12CommandQueue* cq = nullptr;
    ID3D11Device* device = nullptr;
    ID3D12Device* device12 = nullptr;

    auto releaseInterfaces = [&]()
    {
        if (cq)
            cq->Release();
        if (device)
            device->Release();
        if (device12)
            device12->Release();
    };

    // try to obtain directx objects and find the path
    if (pDevice->QueryInterface(IID_PPV_ARGS(&device)) == S_OK)
    {
        if (_dx12Device && !CleanupRenderTargetDx12(true))
        {
            releaseInterfaces();
            return;
        }
        if (!_dx11Device)
            LOG_DEBUG("D3D11Device captured");

        _dx11Device = true;
    }
    else if (pDevice->QueryInterface(IID_PPV_ARGS(&cq)) == S_OK)
    {
        if (!_dx12Device)
            LOG_DEBUG("D3D12CommandQueue captured");

        // pDevice isn't always the queue interface (seen on Optimus), only the queried pointer is
        if (!CheckForRealObject(__FUNCTION__, cq, &currentSCCommandQueue))
            currentSCCommandQueue = cq;

        auto* queue = static_cast<ID3D12CommandQueue*>(currentSCCommandQueue);
        if (!queue || FAILED(queue->GetDevice(IID_PPV_ARGS(&device12))) || !device12)
        {
            releaseInterfaces();
            return;
        }
        // Never let a faster queue advance the timeline of a previous queue.
        if (g_pd3dCommandQueue && g_pd3dCommandQueue != queue && !CleanupRenderTargetDx12(true))
        {
            releaseInterfaces();
            return;
        }
        if (!_dx12Device)
            LOG_DEBUG("D3D12Device captured");

        _dx12Device = true;
    }

    // Process window handle changed, update base
    if (MenuOverlayBase::Handle() != hWnd)
    {
        LOG_DEBUG("Handle changed {:X} -> {:X}", (size_t) MenuOverlayBase::Handle(), (size_t) hWnd);

        if (MenuOverlayBase::IsInited())
        {
            // Renderer backends belong to the old window's context
            if (IsRendererBackend("imgui_impl_dx11"))
                ImGui_ImplDX11_Shutdown(false);

            // Both cleanups need _isInited and clear it
            auto wasInited = _isInited;
            if (!CleanupRenderTargetDx12(true))
            {
                releaseInterfaces();
                return;
            }
            _isInited = wasInited;
            CleanupRenderTargetDx11(false);

            MenuOverlayBase::Shutdown();
        }

        MenuOverlayBase::Init(hWnd, isUWP);

        _isInited = false;
    }

    // Init
    if (!_isInited)
    {
        if (_dx11Device)
        {
            CleanupRenderTargetDx11(false);

            g_pd3dDevice = device;

            CreateRenderTargetDx11(pSwapChain);
            MenuOverlayBase::Dx11Ready();
            _isInited = true;
        }
        else if (device12 && currentSCCommandQueue)
        {
            _dx12Device = true;
            g_pd3dCommandQueue = static_cast<ID3D12CommandQueue*>(currentSCCommandQueue);
            g_pd3dCommandQueue->AddRef();
            g_pd3dDeviceParam = device12;

            MenuOverlayBase::Dx12Ready();
            _isInited = true;
        }
    }

    {
        ScopedSkipHeapCapture skipHeapCapture {};

        // Render menu
        if (_dx11Device)
            RenderImGui_DX11(pSwapChain);
        else if (_dx12Device)
            RenderImGui_DX12(pSwapChain);
    }

    releaseInterfaces();
    if (g_cleanupRequests.load(std::memory_order_acquire))
        ProcessOverlayCleanup();
}

void MenuOverlayDx::ApplyThemeStyle() { MenuOverlayBase::ApplyThemeStyle(); }
