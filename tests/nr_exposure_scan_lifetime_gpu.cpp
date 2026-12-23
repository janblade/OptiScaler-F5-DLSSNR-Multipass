// GPU test (D3D12 WARP) of the exposure scan's watcher on the real lifetime tracker (DlssNr_GpuLifetime.cpp), no game:
// the token the scan makes for a recorded list (DlssNr_ExposureScanRetire.h Watch) stays pending while the GPU holds the
// list, is done once it ran and the game reset the list, is discarded when the list is reset without being submitted,
// and a ledger releases its reference only then. A queue held back by a fence the CPU signals makes "still running"
// certain, not a race.
//   vcvars64, then from the repo root:
//   cl /std:c++20 /EHsc /O2 /I tests\shim\gpu_lifetime tests\nr_exposure_scan_lifetime_gpu.cpp ^
//     OptiScaler\dlssnr\DlssNr_GpuLifetime.cpp OptiScaler\dlssnr\DlssNr_AllocatorEpochs.cpp d3d12.lib dxgi.lib ole32.lib

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include "../OptiScaler/dlssnr/DlssNr_GpuLifetime.h"
#include "../OptiScaler/dlssnr/DlssNr_ExposureScanRetire.h"

#include <atomic>
#include <cstdio>
#include <memory>

using Microsoft::WRL::ComPtr;
using namespace DlssNrExposureScanRetire;

static int fails = 0;
#define CHECK(c)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                                \
            ++fails;                                                                                                   \
        }                                                                                                              \
    } while (0)

struct Gpu
{
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12Fence> gate; // the queue waits on it before every list: the CPU decides when the GPU may go on
    ComPtr<ID3D12Fence> idle;
    UINT64 gateValue = 0, idleValue = 0;

    bool Init()
    {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> warp;

        return SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
               SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) &&
               SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) &&
               SUCCEEDED(device->CreateCommandQueue(&kQueue, IID_PPV_ARGS(&queue))) &&
               SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
               SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate))) &&
               SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&idle)));
    }

    ComPtr<ID3D12GraphicsCommandList> NewList()
    {
        ComPtr<ID3D12GraphicsCommandList> list;
        device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list));
        return list;
    }

    // Closes and submits `list` behind the gate, and tells the tracker as the submit hook does.
    void Submit(DlssNr::GpuLifetime& tracker, ID3D12GraphicsCommandList* list)
    {
        list->Close();
        queue->Wait(gate.Get(), ++gateValue);
        ID3D12CommandList* lists[] = { list };
        queue->ExecuteCommandLists(1, lists);
        tracker.Submitted(queue.Get(), 1, lists);
    }

    // Lets the GPU run everything submitted so far and waits until it has.
    void Release()
    {
        gate->Signal(gateValue);
        queue->Signal(idle.Get(), ++idleValue);
        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        idle->SetEventOnCompletion(idleValue, event);
        WaitForSingleObject(event, 10000);
        CloseHandle(event);
    }

    static constexpr D3D12_COMMAND_QUEUE_DESC kQueue { D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE,
                                                       0 };
};

int main()
{
    Gpu gpu;

    if (!gpu.Init())
    {
        printf("no WARP device\n");
        return 1;
    }

    const auto fresh = [] { return std::make_shared<std::atomic<int>>(kPending); };
    int released = 0;
    const auto release = [&](int) { ++released; };

    // Submitted: pending while the GPU holds the list, still pending after it ran until the game resets the list (it
    // could submit it again), then done and ran; the reference goes only then
    {
        DlssNr::GpuLifetime tracker;
        auto list = gpu.NewList();
        tracker.Record(list.Get());

        auto state = fresh();
        CHECK(Watch(tracker, list.Get(), state));
        Token token = Recorded(1, state);
        Ledger<int> ledger;
        ledger.Add(1, { token });

        gpu.Submit(tracker, list.Get());
        tracker.Collect();
        CHECK(!token.Finished(1, 32) && ledger.Release(1, false, release) == 0 && released == 0);

        gpu.Release();
        tracker.Collect();
        CHECK(!token.Finished(1, 32)); // ran, but the list is still open

        tracker.ResetRecording(list.Get());
        tracker.Collect();
        CHECK(token.Finished(1, 32) && token.Ran() && state->load() == kDone);
        CHECK(ledger.Release(1, false, release) == 1 && released == 1);
    }

    // Reset without ever being submitted: discarded, so the slot was never written and holds nothing to read, and the
    // reference can go
    {
        DlssNr::GpuLifetime tracker;
        auto list = gpu.NewList();
        tracker.Record(list.Get());

        auto state = fresh();
        CHECK(Watch(tracker, list.Get(), state));
        Token token = Recorded(2, state);
        Ledger<int> ledger;
        ledger.Add(2, { token });

        tracker.Collect();
        CHECK(!token.Finished(2, 32));
        tracker.ResetRecording(list.Get());
        tracker.Collect();
        CHECK(token.Finished(2, 32) && !token.Ran() && state->load() == kDiscarded);
        CHECK(ledger.Release(2, false, release) == 1 && released == 2);
    }

    // Never completes (submitted, the GPU never runs it, the game never resets it): held up to the bound, then let go by
    // time without having run
    {
        DlssNr::GpuLifetime tracker;
        auto list = gpu.NewList();
        tracker.Record(list.Get());

        auto state = fresh();
        CHECK(Watch(tracker, list.Get(), state));
        Token token = Recorded(10, state);
        gpu.Submit(tracker, list.Get());
        tracker.Collect();
        CHECK(!token.Finished(10 + kWatchedMaxTicks - 1, 32));
        CHECK(token.Finished(10 + kWatchedMaxTicks, 32) && token.Expired(10 + kWatchedMaxTicks) && !token.Ran());
        gpu.Release(); // let the queue go before the objects are destroyed
    }

    // A list the tracker does not know cannot be watched: the scan falls back to the count
    {
        DlssNr::GpuLifetime tracker;
        auto list = gpu.NewList();
        auto state = fresh();
        CHECK(!Watch(tracker, list.Get(), state));
    }

    if (fails == 0)
        printf("nr_exposure_scan_lifetime_gpu: all passed\n");
    return fails == 0 ? 0 : 1;
}
