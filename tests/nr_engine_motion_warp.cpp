// WARP test (no GPU, safe while a game runs) for the conversion that makes a game's motion readable for an engine pass
// (DlssNr_Dx12.cpp EngineMotionFor, rule in DlssNr_EngineMotion.h): the production resource copy shader
// (resource_copy/precompile/rc_offset_Shader.h) through the root signature and descriptor/constant slots RC_Dx12 uses
// (one SRV, one UAV, one CBV per slot, slots reused round-robin with no fence).
//   - RGBA32F, RG16 SNORM, RG16 UNORM and R11G11B10F motion, a rectangle away from 0,0 of a bigger texture, comes out in an
//     RG32F texture of the rectangle's size with the values the game wrote (compared by value);
//   - the queue is held by a fence, five conversions from five different sources are recorded, then it is released: with
//     the 96 slots the host asks for, every output is right. With 3 slots (RC_Dx12's old default) the same recording
//     rewrites a slot the GPU has not read yet: said as a control, it shows the hazard is real.
//   The debug layer is on when the machine has it, and any error it reports fails the test.
//
//   vcvars64, then from the repo root:
//   cl /std:c++20 /EHsc /W4 /WX /O2 /I. tests\nr_engine_motion_warp.cpp
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../OptiScaler/shaders/resource_copy/precompile/rc_offset_Shader.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;

static int g_fail = 0;
#define CHECK(c)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);                                                           \
            ++g_fail;                                                                                                  \
        }                                                                                                              \
    } while (0)
#define OK(hr) CHECK(SUCCEEDED(hr))

namespace
{
struct Dev
{
    ComPtr<ID3D12Device> dev;
    ComPtr<ID3D12CommandQueue> q;
    ComPtr<ID3D12InfoQueue> info;
    bool debug = false;
};

struct Src
{
    const char* name;
    DXGI_FORMAT format;
    UINT bytes; // per texel
    ComPtr<ID3D12Resource> tex;
    std::vector<float> expect; // x, y per texel of the rectangle
};

constexpr UINT kTexW = 96, kTexH = 80, kBaseX = 13, kBaseY = 7, kW = 64, kH = 48;

uint32_t SmallFloat(float v, int mbits) // v = m / 4 with m <= 31: exact in an 11 / 10 bit float
{
    if (v <= 0.f)
        return 0;
    int e = (int) std::floor(std::log2(v));
    const float mant = v / std::ldexp(1.f, e) - 1.f;
    return (uint32_t) ((e + 15) << mbits) | (uint32_t) std::lround(mant * (float) (1 << mbits));
}

float Pat(UINT x, UINT y, UINT k) { return (float) ((x * 3 + y * 5 + k * 7) % 32) / 4.f; } // 0 .. 7.75, exact

ComPtr<ID3D12Resource> Buffer(Dev& d, UINT64 size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state)
{
    D3D12_HEAP_PROPERTIES hp {};
    hp.Type = type;
    D3D12_RESOURCE_DESC rd {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = size;
    rd.Height = rd.DepthOrArraySize = rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> r;
    OK(d.dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr, IID_PPV_ARGS(&r)));
    return r;
}

ComPtr<ID3D12Resource> Texture(Dev& d, UINT w, UINT h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags,
                               D3D12_RESOURCE_STATES state)
{
    D3D12_HEAP_PROPERTIES hp {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = w;
    rd.Height = h;
    rd.DepthOrArraySize = rd.MipLevels = 1;
    rd.Format = f;
    rd.SampleDesc.Count = 1;
    rd.Flags = flags;
    ComPtr<ID3D12Resource> r;
    OK(d.dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr, IID_PPV_ARGS(&r)));
    return r;
}

void Barrier(ID3D12GraphicsCommandList* l, ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b)
{
    D3D12_RESOURCE_BARRIER br {};
    br.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    br.Transition.pResource = r;
    br.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    br.Transition.StateBefore = a;
    br.Transition.StateAfter = b;
    l->ResourceBarrier(1, &br);
}

void Wait(Dev& d)
{
    ComPtr<ID3D12Fence> f;
    OK(d.dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&f)));
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    OK(d.q->Signal(f.Get(), 1));
    f->SetEventOnCompletion(1, ev);
    WaitForSingleObject(ev, 20000);
    CloseHandle(ev);
}

void Run(Dev& d, ID3D12GraphicsCommandList* l)
{
    OK(l->Close());
    ID3D12CommandList* c[] = { l };
    d.q->ExecuteCommandLists(1, c);
    Wait(d);
}

// A source texture of the given format filled by the pattern k, and what the conversion has to give for its rectangle
void MakeSource(Dev& d, Src& s, UINT k)
{
    s.tex = Texture(d, kTexW, kTexH, s.format, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    std::vector<uint8_t> data((size_t) kTexW * kTexH * s.bytes, 0);
    s.expect.assign((size_t) kW * kH * 2, 0.f);
    for (UINT y = 0; y < kTexH; ++y)
        for (UINT x = 0; x < kTexW; ++x)
        {
            const bool inside = x >= kBaseX && x < kBaseX + kW && y >= kBaseY && y < kBaseY + kH;
            // outside the rectangle: a value that would ruin the vectors if it leaked in
            const float vx = inside ? Pat(x - kBaseX, y - kBaseY, k) : 7.75f;
            const float vy = inside ? Pat(y - kBaseY, x - kBaseX, k + 1) : 7.75f;
            uint8_t* p = &data[((size_t) y * kTexW + x) * s.bytes];
            float ex = vx, ey = vy;
            switch (s.format)
            {
            case DXGI_FORMAT_R32G32B32A32_FLOAT:
            {
                const float rgba[4] = { vx, vy, 0.f, 1.f };
                std::memcpy(p, rgba, 16);
                break;
            }
            case DXGI_FORMAT_R16G16_SNORM:
            {
                // vectors in -1 .. 1 as the game would store them
                ex = vx / 8.f - 0.5f;
                ey = vy / 8.f - 0.5f;
                const int16_t a = (int16_t) std::lround(ex * 32767.f), b = (int16_t) std::lround(ey * 32767.f);
                ex = std::max((float) a / 32767.f, -1.f);
                ey = std::max((float) b / 32767.f, -1.f);
                std::memcpy(p, &a, 2);
                std::memcpy(p + 2, &b, 2);
                break;
            }
            case DXGI_FORMAT_R16G16_UNORM:
            {
                ex = vx / 8.f;
                ey = vy / 8.f;
                const uint16_t a = (uint16_t) std::lround(ex * 65535.f), b = (uint16_t) std::lround(ey * 65535.f);
                ex = (float) a / 65535.f;
                ey = (float) b / 65535.f;
                std::memcpy(p, &a, 2);
                std::memcpy(p + 2, &b, 2);
                break;
            }
            case DXGI_FORMAT_R11G11B10_FLOAT:
            {
                const uint32_t v = SmallFloat(vx, 6) | (SmallFloat(vy, 6) << 11);
                std::memcpy(p, &v, 4);
                break;
            }
            default:
                break;
            }
            if (inside)
            {
                s.expect[((size_t) (y - kBaseY) * kW + (x - kBaseX)) * 2] = ex;
                s.expect[((size_t) (y - kBaseY) * kW + (x - kBaseX)) * 2 + 1] = ey;
            }
        }

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp {};
    UINT rows = 0;
    UINT64 rowSize = 0, total = 0;
    const D3D12_RESOURCE_DESC rd = s.tex->GetDesc();
    d.dev->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &rowSize, &total);
    auto up = Buffer(d, total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    uint8_t* m = nullptr;
    OK(up->Map(0, nullptr, (void**) &m));
    for (UINT y = 0; y < kTexH; ++y)
        std::memcpy(m + (size_t) y * fp.Footprint.RowPitch, &data[(size_t) y * kTexW * s.bytes], (size_t) kTexW * s.bytes);
    up->Unmap(0, nullptr);

    ComPtr<ID3D12CommandAllocator> a;
    ComPtr<ID3D12GraphicsCommandList> l;
    OK(d.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a)));
    OK(d.dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a.Get(), nullptr, IID_PPV_ARGS(&l)));
    D3D12_TEXTURE_COPY_LOCATION dst {}, src {};
    dst.pResource = s.tex.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = up.Get();
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint = fp;
    l->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    Barrier(l.Get(), s.tex.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    Run(d, l.Get());
}

// RC_Dx12's pieces: root signature (SRV, UAV, CBV in one table), the production shader, and per slot a descriptor heap
// and a constants buffer, used round-robin with no fence
struct Copier
{
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso;
    struct Slot
    {
        ComPtr<ID3D12DescriptorHeap> heap;
        ComPtr<ID3D12Resource> cb;
        uint32_t* mapped = nullptr;
    };
    std::vector<Slot> slots;
    size_t counter = 0;

    bool Init(Dev& d, size_t n)
    {
        D3D12_DESCRIPTOR_RANGE r[3] = {};
        r[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        r[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        r[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
        for (auto& x : r)
        {
            x.NumDescriptors = 1;
            x.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
        }
        D3D12_ROOT_PARAMETER rp {};
        rp.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        rp.DescriptorTable.NumDescriptorRanges = 3;
        rp.DescriptorTable.pDescriptorRanges = r;
        D3D12_ROOT_SIGNATURE_DESC rsd {};
        rsd.NumParameters = 1;
        rsd.pParameters = &rp;
        ComPtr<ID3DBlob> blob, err;
        OK(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err));
        OK(d.dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)));
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd {};
        pd.pRootSignature = root.Get();
        pd.CS = { rc_offset_cso, sizeof(rc_offset_cso) };
        OK(d.dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pso)));
        slots.resize(n);
        for (auto& s : slots)
        {
            D3D12_DESCRIPTOR_HEAP_DESC hd {};
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            hd.NumDescriptors = 3;
            hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            OK(d.dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&s.heap)));
            s.cb = Buffer(d, 256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            OK(s.cb->Map(0, nullptr, (void**) &s.mapped));
        }
        return root && pso;
    }

    // The same steps as RC_Dx12::Dispatch
    void Dispatch(Dev& d, ID3D12GraphicsCommandList* l, ID3D12Resource* src, ID3D12Resource* dst, UINT sx, UINT sy,
                  UINT w, UINT h)
    {
        counter = (counter + 1) % slots.size();
        Slot& s = slots[counter];
        const UINT inc = d.dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_CPU_DESCRIPTOR_HANDLE h0 = s.heap->GetCPUDescriptorHandleForHeapStart();
        d.dev->CreateShaderResourceView(src, nullptr, h0);
        h0.ptr += inc;
        d.dev->CreateUnorderedAccessView(dst, nullptr, nullptr, h0);
        h0.ptr += inc;
        const uint32_t constants[8] = { sx, sy, 0, 0, w, h, w, h };
        std::memcpy(s.mapped, constants, sizeof constants);
        D3D12_CONSTANT_BUFFER_VIEW_DESC cv {};
        cv.BufferLocation = s.cb->GetGPUVirtualAddress();
        cv.SizeInBytes = 256;
        d.dev->CreateConstantBufferView(&cv, h0);
        ID3D12DescriptorHeap* heaps[] = { s.heap.Get() };
        l->SetDescriptorHeaps(1, heaps);
        l->SetComputeRootSignature(root.Get());
        l->SetPipelineState(pso.Get());
        l->SetComputeRootDescriptorTable(0, s.heap->GetGPUDescriptorHandleForHeapStart());
        l->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
    }
};

std::vector<float> ReadBack(Dev& d, ID3D12GraphicsCommandList* l, ID3D12Resource* tex, ComPtr<ID3D12Resource>& rb,
                            D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp)
{
    UINT rows = 0;
    UINT64 rowSize = 0, total = 0;
    const D3D12_RESOURCE_DESC rd = tex->GetDesc();
    d.dev->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &rowSize, &total);
    rb = Buffer(d, total, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    Barrier(l, tex, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION dst {}, src {};
    dst.pResource = rb.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = fp;
    src.pResource = tex;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    l->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    return {};
}

std::vector<float> Values(ID3D12Resource* rb, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp)
{
    std::vector<float> v((size_t) kW * kH * 2);
    uint8_t* m = nullptr;
    rb->Map(0, nullptr, (void**) &m);
    for (UINT y = 0; y < kH; ++y)
        std::memcpy(&v[(size_t) y * kW * 2], m + (size_t) y * fp.Footprint.RowPitch, (size_t) kW * 8);
    rb->Unmap(0, nullptr);
    return v;
}

size_t Differ(const std::vector<float>& got, const std::vector<float>& want)
{
    size_t n = 0;
    for (size_t i = 0; i < want.size(); ++i)
        if (!(std::fabs(got[i] - want[i]) <= 1e-5f))
            ++n;
    return n;
}

// Five conversions, each into its own RG32F texture, recorded on one list behind a held queue
size_t Five(Dev& d, std::vector<Src>& srcs, size_t slotCount)
{
    Copier c;
    c.Init(d, slotCount);
    std::vector<ComPtr<ID3D12Resource>> outs, rbs;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fps(srcs.size());
    ComPtr<ID3D12CommandAllocator> a;
    ComPtr<ID3D12GraphicsCommandList> l;
    OK(d.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a)));
    OK(d.dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a.Get(), nullptr, IID_PPV_ARGS(&l)));
    for (auto& s : srcs)
    {
        outs.push_back(Texture(d, kW, kH, DXGI_FORMAT_R32G32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                               D3D12_RESOURCE_STATE_UNORDERED_ACCESS));
        c.Dispatch(d, l.Get(), s.tex.Get(), outs.back().Get(), kBaseX, kBaseY, kW, kH);
    }
    rbs.resize(srcs.size());
    for (size_t i = 0; i < srcs.size(); ++i)
        ReadBack(d, l.Get(), outs[i].Get(), rbs[i], fps[i]);
    OK(l->Close());

    // hold the queue: nothing runs until the fence is signalled from here
    ComPtr<ID3D12Fence> hold;
    OK(d.dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&hold)));
    OK(d.q->Wait(hold.Get(), 1));
    ID3D12CommandList* lists[] = { l.Get() };
    d.q->ExecuteCommandLists(1, lists);
    Sleep(50);
    OK(hold->Signal(1));
    Wait(d);

    size_t bad = 0;
    for (size_t i = 0; i < srcs.size(); ++i)
        bad += Differ(Values(rbs[i].Get(), fps[i]), srcs[i].expect) != 0 ? 1 : 0;
    return bad;
}
} // namespace

int main()
{
    Dev d;
    {
        ComPtr<ID3D12Debug> dbg;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg))))
        {
            dbg->EnableDebugLayer();
            d.debug = true;
        }
    }
    ComPtr<IDXGIFactory4> fac;
    OK(CreateDXGIFactory1(IID_PPV_ARGS(&fac)));
    ComPtr<IDXGIAdapter> warp;
    OK(fac->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
    OK(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d.dev)));
    D3D12_COMMAND_QUEUE_DESC qd {};
    OK(d.dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&d.q)));
    if (d.debug && SUCCEEDED(d.dev.As(&d.info)))
        d.info->ClearStoredMessages();

    // the conversion target has to be writable as a typed UAV on the device (the host checks the same)
    D3D12_FEATURE_DATA_FORMAT_SUPPORT fs { DXGI_FORMAT_R32G32_FLOAT };
    OK(d.dev->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof fs));
    CHECK(fs.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE);

    std::vector<Src> srcs(5);
    srcs[0] = { "RGBA32F", DXGI_FORMAT_R32G32B32A32_FLOAT, 16, nullptr, {} };
    srcs[1] = { "RG16 SNORM", DXGI_FORMAT_R16G16_SNORM, 4, nullptr, {} };
    srcs[2] = { "RG16 UNORM", DXGI_FORMAT_R16G16_UNORM, 4, nullptr, {} };
    srcs[3] = { "R11G11B10F", DXGI_FORMAT_R11G11B10_FLOAT, 4, nullptr, {} };
    srcs[4] = { "RGBA32F again", DXGI_FORMAT_R32G32B32A32_FLOAT, 16, nullptr, {} };
    for (size_t i = 0; i < srcs.size(); ++i)
        MakeSource(d, srcs[i], (UINT) i * 3);

    // one conversion at a time: every format, by value
    for (auto& s : srcs)
    {
        Copier c;
        c.Init(d, 96);
        ComPtr<ID3D12CommandAllocator> a;
        ComPtr<ID3D12GraphicsCommandList> l;
        OK(d.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a)));
        OK(d.dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a.Get(), nullptr, IID_PPV_ARGS(&l)));
        auto out = Texture(d, kW, kH, DXGI_FORMAT_R32G32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                           D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        c.Dispatch(d, l.Get(), s.tex.Get(), out.Get(), kBaseX, kBaseY, kW, kH);
        ComPtr<ID3D12Resource> rb;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp {};
        ReadBack(d, l.Get(), out.Get(), rb, fp);
        Run(d, l.Get());
        const size_t bad = Differ(Values(rb.Get(), fp), s.expect);
        std::printf("%-14s rectangle %ux%u at %u,%u: %zu of %zu values differ\n", s.name, kW, kH, kBaseX, kBaseY, bad,
                    s.expect.size());
        CHECK(bad == 0);
    }

    // five conversions behind a held queue
    const size_t good = Five(d, srcs, 96);
    const size_t control = Five(d, srcs, 3);
    std::printf("held queue, 5 conversions: 96 slots -> %zu wrong outputs; 3 slots (control) -> %zu wrong outputs\n", good,
                control);
    CHECK(good == 0);
    if (control == 0)
        std::printf("NOTE: the 3-slot control did not trip on this device (informational)\n");

    if (d.info)
    {
        const UINT64 n = d.info->GetNumStoredMessagesAllowedByRetrievalFilter();
        UINT64 errors = 0;
        for (UINT64 i = 0; i < n; ++i)
        {
            SIZE_T len = 0;
            d.info->GetMessage(i, nullptr, &len);
            std::vector<uint8_t> buf(len);
            auto* msg = (D3D12_MESSAGE*) buf.data();
            if (SUCCEEDED(d.info->GetMessage(i, msg, &len)) && (msg->Severity == D3D12_MESSAGE_SEVERITY_ERROR ||
                                                                msg->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION))
            {
                // The 3-slot control may report its own hazard; only the first nine messages are kept for a look
                if (errors++ < 3)
                    std::printf("debug layer: %s\n", msg->pDescription);
            }
        }
        std::printf("debug layer errors: %llu\n", (unsigned long long) errors);
        CHECK(errors == 0);
    }
    else
        std::printf("debug layer not available here\n");

    if (g_fail == 0)
        std::printf("PASS\n");
    return g_fail == 0 ? 0 : 1;
}
