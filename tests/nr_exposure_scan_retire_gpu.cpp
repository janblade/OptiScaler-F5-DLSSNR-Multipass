// GPU test (D3D12 WARP, debug layer on) of the exposure scan's copy pattern and its safeguards, no game:
//   - the scan's barrier sequence (UNORDERED_ACCESS -> COPY_SOURCE, copies into a readback ring slot, back again) on a
//     committed UAV buffer: the debug layer reports nothing, and the value read back is the one written
//   - the committed mark (DlssNr_ExposureScanCommitted.h) on real resources: a committed resource is marked, a placed one
//     in a heap is not, a resource made after another was freed has no mark
//   - a token (DlssNr_ExposureScanRetire.h) driven by a real fence: pending until the queue has run the list, finished
//     and ran afterwards; a reference held by a ledger is released only then
//   vcvars64, then from the repo root:
//   cl /std:c++20 /EHsc /W4 tests\nr_exposure_scan_retire_gpu.cpp d3d12.lib dxgi.lib dxguid.lib
//   nr_exposure_scan_retire_gpu.exe            (exit 1 on a miss)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include "../OptiScaler/dlssnr/DlssNr_ExposureScanCommitted.h"
#include "../OptiScaler/dlssnr/DlssNr_ExposureScanRetire.h"

#include <cstdio>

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

static ComPtr<ID3D12Resource> Buffer(ID3D12Device* d, D3D12_HEAP_TYPE heap, UINT64 size, D3D12_RESOURCE_FLAGS flags,
                                     D3D12_RESOURCE_STATES state)
{
    D3D12_HEAP_PROPERTIES hp {};
    hp.Type = heap;
    D3D12_RESOURCE_DESC rd {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = size;
    rd.Height = rd.DepthOrArraySize = rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    rd.Flags = flags;
    ComPtr<ID3D12Resource> r;
    d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr, IID_PPV_ARGS(&r));
    return r;
}

int main()
{
    ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
        debug->EnableDebugLayer();

    ComPtr<IDXGIFactory4> factory;
    CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    ComPtr<IDXGIAdapter> warp;
    factory->EnumWarpAdapter(IID_PPV_ARGS(&warp));
    ComPtr<ID3D12Device> device;
    if (FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
    {
        printf("no WARP device\n");
        return 1;
    }

    ComPtr<ID3D12InfoQueue> info;
    device.As(&info);

    D3D12_COMMAND_QUEUE_DESC qd {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;
    device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue));
    ComPtr<ID3D12CommandAllocator> alloc;
    device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    ComPtr<ID3D12GraphicsCommandList> list;
    device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list));
    ComPtr<ID3D12Fence> fence;
    device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));

    // The candidate: a committed UAV buffer holding 0.625f, left in UNORDERED_ACCESS like a game's
    auto upload = Buffer(device.Get(), D3D12_HEAP_TYPE_UPLOAD, 256, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    auto candidate = Buffer(device.Get(), D3D12_HEAP_TYPE_DEFAULT, 16, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                            D3D12_RESOURCE_STATE_COMMON);
    auto readback = Buffer(device.Get(), D3D12_HEAP_TYPE_READBACK, 512, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    CHECK(upload && candidate && readback);

    DlssNrExposureScanCommitted::Mark(candidate.Get());
    CHECK(DlssNrExposureScanCommitted::IsMarked(candidate.Get()));
    CHECK(!DlssNrExposureScanCommitted::IsMarked(readback.Get()));

    // A placed resource in a heap is never marked (the placed hook does not show it to the scan)
    {
        D3D12_HEAP_DESC hd {};
        hd.SizeInBytes = 64 * 1024;
        hd.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        hd.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
        ComPtr<ID3D12Heap> heap;
        CHECK(SUCCEEDED(device->CreateHeap(&hd, IID_PPV_ARGS(&heap))));
        D3D12_RESOURCE_DESC rd {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = 16;
        rd.Height = rd.DepthOrArraySize = rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> placed;
        CHECK(SUCCEEDED(device->CreatePlacedResource(heap.Get(), 0, &rd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                     IID_PPV_ARGS(&placed))));
        CHECK(!DlssNrExposureScanCommitted::IsMarked(placed.Get()));
    }

    // Freed and made again: the mark went with the resource, whatever the address
    {
        auto first = Buffer(device.Get(), D3D12_HEAP_TYPE_DEFAULT, 16, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                            D3D12_RESOURCE_STATE_COMMON);
        DlssNrExposureScanCommitted::Mark(first.Get());
        first.Reset();
        auto second = Buffer(device.Get(), D3D12_HEAP_TYPE_DEFAULT, 16, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                             D3D12_RESOURCE_STATE_COMMON);
        CHECK(!DlssNrExposureScanCommitted::IsMarked(second.Get()));
    }

    float* up = nullptr;
    upload->Map(0, nullptr, (void**) &up);
    up[0] = 0.625f;
    upload->Unmap(0, nullptr);

    // Setup list: value into the candidate, then to UNORDERED_ACCESS
    D3D12_RESOURCE_BARRIER b {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = candidate.Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    list->CopyBufferRegion(candidate.Get(), 0, upload.Get(), 0, 16);
    list->ResourceBarrier(1, &b);
    list->Close();
    ID3D12CommandList* lists[] = { list.Get() };
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(fence.Get(), 1);
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    fence->SetEventOnCompletion(1, ev);
    WaitForSingleObject(ev, 10000);

    // The scan's frame: the two barrier batches around the copy, exactly as Tick records them
    alloc->Reset();
    list->Reset(alloc.Get(), nullptr);
    D3D12_RESOURCE_BARRIER toCopy = b;
    toCopy.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    list->ResourceBarrier(1, &toCopy);
    list->CopyBufferRegion(readback.Get(), 0, candidate.Get(), 0, 4);
    std::swap(toCopy.Transition.StateBefore, toCopy.Transition.StateAfter);
    list->ResourceBarrier(1, &toCopy);
    list->Close();

    // The token the scan makes for it, completed by a real fence the way the lifetime tracker does
    auto state = std::make_shared<std::atomic<int>>(kPending);
    Token token = Recorded(1, state);
    Ledger<ID3D12Resource*> ledger;
    candidate->AddRef(); // the scan's reference
    ledger.Add(candidate.Get(), { token });
    int released = 0;
    const auto release = [&](ID3D12Resource* r)
    {
        r->Release();
        ++released;
    };

    CHECK(!token.Finished(1, 32) && ledger.Release(1, false, release) == 0 && released == 0);

    queue->ExecuteCommandLists(1, lists);
    queue->Signal(fence.Get(), 2);
    fence->SetEventOnCompletion(2, ev);
    WaitForSingleObject(ev, 10000);
    // what Collect does when the recording's fence has passed
    if (fence->GetCompletedValue() >= 2)
        state->store(kDone);

    CHECK(token.Finished(1, 32) && token.Ran());
    CHECK(ledger.Release(2, false, release) == 1 && released == 1);

    float* back = nullptr;
    D3D12_RANGE range { 0, 4 };
    readback->Map(0, &range, (void**) &back);
    CHECK(back != nullptr && back[0] == 0.625f);
    D3D12_RANGE none { 0, 0 };
    readback->Unmap(0, &none);

    // The debug layer saw nothing wrong with the barrier sequence or the lifetime
    const UINT64 messages = info ? info->GetNumStoredMessages() : 0;
    if (messages != 0)
    {
        for (UINT64 i = 0; i < messages; ++i)
        {
            SIZE_T len = 0;
            info->GetMessage(i, nullptr, &len);
            auto* m = (D3D12_MESSAGE*) malloc(len);
            info->GetMessage(i, m, &len);
            printf("debug layer: %s\n", m->pDescription);
            free(m);
        }
    }
    CHECK(messages == 0);
    CloseHandle(ev);

    if (fails == 0)
        printf("nr_exposure_scan_retire_gpu: all passed\n");
    return fails == 0 ? 0 : 1;
}
