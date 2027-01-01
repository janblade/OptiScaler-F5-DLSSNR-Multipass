#include "pch.h"
#include "SpatialPass_Dx11.h"
#include "GenericDepth_Dx11.h"
#include <Config.h>
#include <Util.h>
#include <d3d11_4.h>
#include <d3dx/d3dx12.h>
#include <detours/detours.h>
#include <dlssnr/DlssNrFeature_Dx12.h>
#include <format>
#include <hooks/ListHooks.h>
#include <inputs/FG/Upscaler_Inputs_Dx12.h>
#include <misc/IdentifyGpu.h>
#include <native/DepthCopyDx11.h>
#include <native/DepthFinderCore.h>
#include <native/Fsr1Signature.h>
#include <native/ScaledUpscaler.h>
#include <native/SharedFrame.h>
#include <string>
#include <string_view>
#include <upscalers/IFeature_Dx12.h>
#include <with_dx12/with_dx12.h>
#include <utility>

namespace SpatialPassDx11
{
namespace
{
using Microsoft::WRL::ComPtr;
using Context = ID3D11DeviceContext;
using Shader = ID3D11PixelShader;
using Texture = ID3D11Texture2D;
using List = ID3D12GraphicsCommandList;
constexpr auto fp16 = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr const char* pipelineBusy = "Pipeline busy: 32 frames pending";
constexpr const char* lostGuides = "FSR FG lost current scene guides";
constexpr GUID easuTag = { 0x848692ad, 0x909a, 0x423e, { 0xb7, 0xfa, 0x06, 0x32, 0xab, 0x7d, 0x23, 0x7b } };
struct Binding
{
    UINT srv, cb;
    bool rcas;
};

HRESULT(STDMETHODCALLTYPE* createPS)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, Shader**);
void(STDMETHODCALLTYPE* setPS)(Context*, Shader*, ID3D11ClassInstance* const*, UINT);
bool installed = false;
std::atomic<const char*> status { "Restart to install the D3D11 hooks" };
std::atomic<const void*> currentInput {};

// Creation can run on worker threads. A bit only invites a check; the shader itself owns its identity.
std::atomic_bool candidates[4096] {};
bool possible = false;
auto& Bucket(Shader* shader) { return candidates[(uintptr_t(shader) >> 5) % std::size(candidates)]; }

HRESULT STDMETHODCALLTYPE CreatePS(ID3D11Device* device, const void* code, SIZE_T length, ID3D11ClassLinkage* linkage,
                                   Shader** shader)
{
    const auto hr = createPS(device, code, length, linkage, shader);
    if (SUCCEEDED(hr) && shader && *shader && code && !linkage)
    {
        const auto info = native::fsr1::Classify(code, length);
        const bool rcas = info.pass == native::fsr1::Pass::Rcas &&
                          State::Instance().activeFgInput == FGInput::Upscaler &&
                          State::Instance().activeFgOutput == FGOutput::FSRFG;
        if ((info.pass == native::fsr1::Pass::Easu || rcas) && info.stage == native::fsr1::Stage::Pixel && !info.uber &&
            UINT(info.textureRegister) < D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT &&
            UINT(info.constantRegister) < D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT)
        {
            const Binding binding { UINT(info.textureRegister), UINT(info.constantRegister), rcas };
            if (SUCCEEDED((*shader)->SetPrivateData(easuTag, sizeof(binding), &binding)))
                Bucket(*shader) = true;
        }
    }
    return hr;
}

void STDMETHODCALLTYPE SetPS(Context* context, Shader* shader, ID3D11ClassInstance* const* classes, UINT count)
{
    setPS(context, shader, classes, count);
    if (GenericDepthDx11::Watched(context))
        possible = shader && Bucket(shader).load(std::memory_order_relaxed);
}

struct Size
{
    UINT w = 0, h = 0;
    bool operator==(const Size&) const = default;
};

bool Full(const D3D11_VIEWPORT& view, Size size)
{
    return !view.TopLeftX && !view.TopLeftY && view.Width == size.w && view.Height == size.h;
}

struct Refusal
{
    const char* reason = nullptr; // The menu keeps the literal, not the log details.
    std::string details;
};

Refusal Surface(const char* role, ID3D11View* view, ComPtr<Texture>& texture, Size& size)
{
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    if (!resource || FAILED(resource.As(&texture)))
        return { "EASU resource is not a 2D texture", std::format(" ({})", role) };
    D3D11_TEXTURE2D_DESC desc {};
    texture->GetDesc(&desc);
    size = { desc.Width, desc.Height };
    if (desc.MipLevels != 1)
        return { "EASU texture has multiple mips", std::format(" ({} mips={})", role, desc.MipLevels) };
    if (desc.ArraySize != 1)
        return { "EASU texture is an array", std::format(" ({} slices={})", role, desc.ArraySize) };
    if (desc.SampleDesc.Count != 1)
        return { "EASU texture is multisampled", std::format(" ({} samples={})", role, desc.SampleDesc.Count) };
    if (desc.Format != fp16)
        return { "EASU texture is not FP16", std::format(" ({} format={})", role, UINT(desc.Format)) };
    return {};
}

struct Pass
{
    ComPtr<Texture> color, target;
    Size input, output;
    ComPtr<ID3D11Buffer> constants;
    UINT first = 0, count = 0, bytes = 0;

    Refusal Resolve(ID3D11DeviceContext4* context, Binding binding, Size display)
    {
        ComPtr<ID3D11ShaderResourceView> source;
        context->PSGetShaderResources(binding.srv, 1, &source);
        ComPtr<ID3D11RenderTargetView> views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
        ID3D11RenderTargetView* bound[std::size(views)] {};
        ComPtr<ID3D11DepthStencilView> depth;
        context->OMGetRenderTargets(UINT(std::size(bound)), bound, &depth);
        for (size_t i = 0; i < std::size(bound); ++i)
            views[i].Attach(bound[i]);
        if (!source)
            return { "EASU input SRV missing", std::format(" (t{})", binding.srv) };
        if (!views[0])
            return { "EASU RTV 0 missing" };
        if (depth)
            return { "EASU depth view bound" };
        if (std::any_of(views + 1, std::end(views), [](auto& v) { return v != nullptr; }))
            return { "EASU has additional render targets" };
        D3D11_SHADER_RESOURCE_VIEW_DESC srv {};
        D3D11_RENDER_TARGET_VIEW_DESC rtv {};
        source->GetDesc(&srv);
        views[0]->GetDesc(&rtv);
        if (srv.Format != fp16)
            return { "EASU SRV is not FP16", std::format(" (format={})", UINT(srv.Format)) };
        if (srv.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
            return { "EASU SRV is not 2D", std::format(" (dimension={})", UINT(srv.ViewDimension)) };
        if (srv.Texture2D.MostDetailedMip)
            return { "EASU SRV does not start at mip 0", std::format(" (mip={})", srv.Texture2D.MostDetailedMip) };
        if (rtv.Format != fp16)
            return { "EASU RTV is not FP16", std::format(" (format={})", UINT(rtv.Format)) };
        if (rtv.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D)
            return { "EASU RTV is not 2D", std::format(" (dimension={})", UINT(rtv.ViewDimension)) };
        if (rtv.Texture2D.MipSlice)
            return { "EASU RTV does not use mip 0", std::format(" (mip={})", rtv.Texture2D.MipSlice) };
        if (auto failure = Surface("input", source.Get(), color, input); failure.reason)
            return failure;
        if (auto failure = Surface("output", views[0].Get(), target, output); failure.reason)
            return failure;
        if (output != display)
            return { "EASU output does not match the display",
                     std::format(" ({}x{} vs {}x{})", output.w, output.h, display.w, display.h) };
        // Constants::Check verifies full coverage at admission; the game can round the two axes independently.
        if (binding.rcas && input != output)
            return { "RCAS changes the picture size" };
        if (!binding.rcas &&
            (input.w >= output.w || input.h >= output.h || output.w > 3 * input.w || output.h > 3 * input.h))
            return { "EASU scale outside (1x, 3x]",
                     std::format(" ({}x{} -> {}x{})", input.w, input.h, output.w, output.h) };

        UINT n = 1;
        D3D11_VIEWPORT viewport {};
        context->RSGetViewports(&n, &viewport);
        D3D11_PRIMITIVE_TOPOLOGY topology {};
        context->IAGetPrimitiveTopology(&topology);
        if (n != 1)
            return { "EASU requires one viewport", std::format(" (count={})", n) };
        if (!Full(viewport, output))
            return { "EASU viewport does not cover the full output",
                     std::format(" ({}x{} at {},{} for {}x{})", viewport.Width, viewport.Height, viewport.TopLeftX,
                                 viewport.TopLeftY, output.w, output.h) };
        if (topology != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST && topology != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)
            return { "EASU requires a triangle list or strip", std::format(" (topology={})", UINT(topology)) };
        ComPtr<ID3D11RasterizerState> raster;
        context->RSGetState(&raster);
        if (raster)
        {
            D3D11_RASTERIZER_DESC desc {};
            raster->GetDesc(&desc);
            if (desc.ScissorEnable)
            {
                D3D11_RECT rect {};
                context->RSGetScissorRects(&n, &rect);
                if (n != 1)
                    return { "EASU requires one scissor rectangle", std::format(" (count={})", n) };
                if (rect.left > 0 || rect.top > 0 || rect.right < LONG(output.w) || rect.bottom < LONG(output.h))
                    return { "EASU scissor clips the output",
                             std::format(" ({},{},{},{} for {}x{})", rect.left, rect.top, rect.right, rect.bottom,
                                         output.w, output.h) };
            }
        }
        ComPtr<ID3D11BlendState> blend;
        UINT mask = 0;
        context->OMGetBlendState(&blend, nullptr, &mask);
        if (!(mask & 1))
            return { "EASU sample 0 masked out", std::format(" (mask=0x{:X})", mask) };
        if (blend)
        {
            D3D11_BLEND_DESC desc {};
            blend->GetDesc(&desc);
            if (desc.RenderTarget[0].BlendEnable)
                return { "EASU blending enabled" };
            if (desc.RenderTarget[0].RenderTargetWriteMask != D3D11_COLOR_WRITE_ENABLE_ALL)
                return { "EASU color writes masked",
                         std::format(" (mask=0x{:X})", desc.RenderTarget[0].RenderTargetWriteMask) };
        }
        ComPtr<ID3D11Predicate> predicate;
        BOOL condition = FALSE;
        context->GetPredication(&predicate, &condition);
        if (predicate)
            return { "EASU draw is predicated" };

        if (binding.rcas)
            return {};
        context->PSGetConstantBuffers1(binding.cb, 1, &constants, &first, &count);
        if (!constants)
            return { "EASU constant buffer missing", std::format(" (b{})", binding.cb) };
        D3D11_BUFFER_DESC desc {};
        constants->GetDesc(&desc);
        bytes = desc.ByteWidth;
        if (count < 4 || first >= bytes / 16 || bytes / 16 - first < 4)
            return { "EASU constant range lacks four vectors",
                     std::format(" (b{} range={}:{} bytes={})", binding.cb, first, count, bytes) };
        return {};
    }
};

// One read at admission, never a synchronous read of the game's buffer. The DX11.1 window moves every frame.
struct Constants
{
    ComPtr<ID3D11Buffer> staging;
    UINT first = 0, count = 0;

    bool Copy(ID3D11Device* device, Context* context, const Pass& pass)
    {
        D3D11_BUFFER_DESC desc {};
        desc.ByteWidth = 16 * std::min({ pass.count, pass.bytes / 16 - pass.first, 16u });
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateBuffer(&desc, nullptr, &staging)))
            return false;
        first = pass.first;
        count = desc.ByteWidth / 16;
        const D3D11_BOX range { first * 16, 0, 0, first * 16 + desc.ByteWidth, 1, 1 };
        context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, pass.constants.Get(), 0, &range);
        return true;
    }

    HRESULT Check(Context* context, Size input, Size output)
    {
        D3D11_MAPPED_SUBRESOURCE map {};
        const auto hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map);
        if (FAILED(hr))
            return hr;
        native::fsr1::EasuConstants rect {};
        bool valid = false;
        for (UINT i = 0; i + 4 <= count; ++i)
        {
            if (!native::fsr1::DecodeEasu(static_cast<const uint32_t*>(map.pData) + i * 4, output.w, output.h, &rect))
                continue;
            valid = rect.inputWidth == input.w && rect.inputHeight == input.h && std::abs(rect.offsetX) < .01f &&
                    std::abs(rect.offsetY) < .01f && std::abs(rect.viewportWidth - input.w) < .01f &&
                    std::abs(rect.viewportHeight - input.h) < .01f;
            break;
        }
        context->Unmap(staging.Get(), 0);
        staging.Reset();
        LOG_INFO("FSR1 (D3D11): CB {}:{} input {}x{}, viewport {}x{} at {},{}", first, count, rect.inputWidth,
                 rect.inputHeight, rect.viewportWidth, rect.viewportHeight, rect.offsetX, rect.offsetY);
        return valid ? S_OK : E_INVALIDARG;
    }
};

// Only scene-sized, single-sample views enter the existing selector. Counts belong to one immediate context.
struct Scene
{
    GenericDepthSelect::Selector selector;
    GenericDepthSelect::Pick pick;
    std::vector<GenericDepthSelect::Candidate> buffers;
    native::DepthCopyDx11 copy;
    D3D11_VIEWPORT view {};
    Size input;
    int bound = -1;
    uint64_t stretch = 0, best = 0;
    bool reversed = false, moved = false;
    float x = 0, y = 0;

    int Index(ID3D11DepthStencilView* dsv)
    {
        if (!dsv || !input.w)
            return -1;
        D3D11_DEPTH_STENCIL_VIEW_DESC viewDesc {};
        dsv->GetDesc(&viewDesc);
        if (viewDesc.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2D || viewDesc.Texture2D.MipSlice)
            return -1;
        ComPtr<ID3D11Resource> resource;
        dsv->GetResource(&resource);
        const auto id = reinterpret_cast<uint64_t>(resource.Get());
        for (int i = 0; i < int(buffers.size()); ++i)
            if (buffers[i].id == id)
                return i;
        ComPtr<Texture> texture;
        if (!resource || FAILED(resource.As(&texture)))
            return -1;
        D3D11_TEXTURE2D_DESC desc {};
        texture->GetDesc(&desc);
        if (desc.Width != input.w || desc.Height != input.h || desc.ArraySize != 1 || desc.SampleDesc.Count != 1)
            return -1;
        buffers.push_back({ id, desc.Width, desc.Height, UINT(desc.Format) });
        return int(buffers.size()) - 1;
    }

    bool SmallSceneDraw(Context* context, const DrawInfo& draw) const
    {
        if (draw.instances != 1 || draw.count < 3)
            return false;
        D3D11_PRIMITIVE_TOPOLOGY topology {};
        context->IAGetPrimitiveTopology(&topology);
        if (topology != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP &&
            (topology != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST || draw.count % 3))
            return false;

        ComPtr<ID3D11DepthStencilState> state;
        context->OMGetDepthStencilState(&state, nullptr);
        CD3D11_DEPTH_STENCIL_DESC depth(D3D11_DEFAULT); // A null state enables writes with LESS.
        if (state)
            state->GetDesc(&depth);
        if (!depth.DepthEnable || depth.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ALL)
            return false;
        const auto test = depth.DepthFunc;
        if (buffers[bound].reversed ? test != D3D11_COMPARISON_GREATER && test != D3D11_COMPARISON_GREATER_EQUAL
                                    : test != D3D11_COMPARISON_LESS && test != D3D11_COMPARISON_LESS_EQUAL)
            return false;

        // The game can rebind the same resource through a read-only view.
        ComPtr<ID3D11DepthStencilView> dsv;
        context->OMGetRenderTargets(0, nullptr, &dsv);
        if (!dsv)
            return false;
        D3D11_DEPTH_STENCIL_VIEW_DESC desc {};
        dsv->GetDesc(&desc);
        if ((desc.Flags & D3D11_DSV_READ_ONLY_DEPTH) || desc.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2D ||
            desc.Texture2D.MipSlice)
            return false;

        // A later pass may use this stencil mask with the game's original viewport.
        if (depth.StencilEnable && depth.StencilWriteMask != 0 && !(desc.Flags & D3D11_DSV_READ_ONLY_STENCIL))
        {
            const auto writesStencil = [](const D3D11_DEPTH_STENCILOP_DESC& face)
            {
                if (face.StencilFunc != D3D11_COMPARISON_ALWAYS && face.StencilFailOp != D3D11_STENCIL_OP_KEEP)
                    return true;
                return face.StencilFunc != D3D11_COMPARISON_NEVER &&
                       (face.StencilDepthFailOp != D3D11_STENCIL_OP_KEEP ||
                        face.StencilPassOp != D3D11_STENCIL_OP_KEEP);
            };
            if (writesStencil(depth.FrontFace) || writesStencil(depth.BackFace))
                return false;
        }

        ComPtr<ID3D11Resource> resource;
        dsv->GetResource(&resource);
        if (reinterpret_cast<uint64_t>(resource.Get()) != pick.id)
            return false;

        D3D11_VIEWPORT views[2];
        UINT n = UINT(std::size(views));
        context->RSGetViewports(&n, views);
        if (n != 1 || views[0] != view)
            return false;

        ComPtr<ID3D11InputLayout> layout;
        context->IAGetInputLayout(&layout);
        if (!layout)
            return false;
        ComPtr<ID3D11Buffer> vb;
        UINT stride = 0, offset = 0;
        context->IAGetVertexBuffers(0, 1, &vb, &stride, &offset);
        if (!vb || !stride)
            return false;
        D3D11_BUFFER_DESC buffer {};
        vb->GetDesc(&buffer);
        const UINT64 end = UINT64(draw.first) + draw.count;
        if (offset >= buffer.ByteWidth || (buffer.ByteWidth - offset) / stride < (draw.indexed ? 1 : end))
            return false;
        if (!draw.indexed)
            return true;

        ComPtr<ID3D11Buffer> ib;
        DXGI_FORMAT format {};
        context->IAGetIndexBuffer(&ib, &format, &offset);
        if (!ib || (format != DXGI_FORMAT_R16_UINT && format != DXGI_FORMAT_R32_UINT))
            return false;
        ib->GetDesc(&buffer);
        const UINT bytes = format == DXGI_FORMAT_R16_UINT ? 2 : 4;
        return offset % bytes == 0 && UINT64(offset) + end * bytes <= buffer.ByteWidth;
    }

    void Snapshot(Context* context)
    {
        const auto score = std::exchange(stretch, 0);
        if (!score || score < best || score < pick.score / 50 || bound < 0 || buffers[bound].id != pick.id ||
            !buffers[bound].clears)
            return;
        // Check the actual binding before the unbind/clear, not a pointer retained from a previous frame.
        ComPtr<ID3D11DepthStencilView> dsv;
        context->OMGetRenderTargets(0, nullptr, &dsv);
        if (Index(dsv.Get()) != bound)
            return;
        ComPtr<ID3D11Resource> resource;
        dsv->GetResource(&resource);
        reversed = buffers[bound].reversed;
        if (!copy.Take(context, resource.Get(), reversed))
            best = score;
    }

    void Next()
    {
        if (input.w)
            pick = selector.Update(buffers, input.w, input.h);
        buffers.clear();
        bound = -1;
        best = stretch = 0;
        copy.Forget();
        moved = false;
        x = y = 0;
    }
};

// The helper's lists and upscaler calls are not the game's, even if D3D12 hooks were already installed.
struct Recording
{
    native::SyntheticUpscalerCallScope own;
    bool previous = std::exchange(ListHooks::forwarding, true);
    ~Recording() { ListHooks::forwarding = previous; }
};

struct Bridge
{
    struct Bank
    {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<List> list;
        UINT64 done = 0;
    };
    Bank banks[native::NativeProducer::kBanks];
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    native::SharedFence fence;
    native::SharedTexture color, depth, output;
    native::NativeProducer producer;
    std::shared_ptr<native::ScaledUpscaler> scaler = std::make_shared<native::ScaledUpscaler>();
    UINT64 prepared = 0;
    UINT slot = 0;
    bool ready = false;

    HWND window = nullptr;
    IUnknown* gameQueue = nullptr;
    IFGFeature_Dx12* consumer = nullptr;
    const char* fgError = nullptr;
    ComPtr<Texture> easuOutput;
    UINT64 fgFrame = 0, uiDone = 0;
    ComPtr<ID3D12Fence> uiFence;
    UINT delivered = 0;

    ~Bridge()
    {
        Unpublish();
        output.Reset();
        depth.Reset();
        color.Reset();
        fence.Reset();
    }

    bool Finished() const
    {
        return (!fence.Ready() || fence.Fence12()->GetCompletedValue() >= fence.Value()) &&
               (!uiFence || uiFence->GetCompletedValue() >= uiDone);
    }

    void Unpublish()
    {
        if (!consumer)
            return;
        auto& current = State::Instance().currentFeature;
        if (current == scaler->Feature())
            current = nullptr;
        currentInput = nullptr;
        consumer = nullptr;
        fgFrame = delivered = 0;
        easuOutput.Reset();
    }

    void RejectFG(const char* reason)
    {
        fgError = reason;
        status = reason;
        LOG_WARN("FSR1 (D3D11): FSR 4 continues without FG: {}", reason);
    }

    void PauseFG(const char* reason = nullptr)
    {
        if (consumer && consumer == State::Instance().currentFG && !State::Instance().isShuttingDown)
            consumer->EndSpatialInput(device.Get(), Config::Instance()->IsFGEnabled());
        if (delivered)
            LOG_INFO("FSR1 (D3D11): FSR FG input ended after {} guide and post-RCAS pairs", delivered);
        Unpublish();
        if (reason)
            RejectFG(reason);
    }

    void Feed(List* list, const native::NativeFrame& guides, Texture* target)
    {
        auto& state = State::Instance();
        const auto& cfg = *Config::Instance();
        if (!window || fgError || !cfg.IsFGEnabled() || state.isShuttingDown)
            return;
        auto* fg = state.currentFG;
        if (!BridgeRoute() || !fg || !fg->SwapchainContext() || fg->Hwnd() != window ||
            fg->GameCommandQueue() != gameQueue)
            return RejectFG("FSR FG requires the game's bridge and queue");
        if (cfg.FGDisableHudless.value_or_default())
            return RejectFG("FSR FG requires HUD-less capture");
        if (!guides.depth || !guides.motion)
        {
            if (delivered)
                RejectFG(lostGuides);
            else
                status = "FSR 4 (D3D11), waiting for scene guides";
            return;
        }

        consumer = fg;
        currentInput = static_cast<IFeature*>(scaler->Feature());
        state.currentFeature = scaler->Feature();
        UpscalerInputsDx12::Init(device.Get());
        constexpr auto source = UpscalerInputsDx12::Source::Spatial;
        const bool hadContext = fg->FrameGenerationContext() != nullptr;
        const bool paused = fg->IsPaused();
        UpscalerInputsDx12::UpscaleStart(list, scaler->Parameters(), scaler->Feature(), source);
        UpscalerInputsDx12::UpscaleEnd(list, scaler->Parameters(), scaler->Feature(), source);
        if (!hadContext && !fg->FrameGenerationContext())
            return RejectFG("FSR FG could not create its context");
        if (fg->IsPaused() || (paused && !fg->IsActive()) || !fg->FrameGenerationContext())
        {
            status = "FSR 4 (D3D11), preparing FSR FG";
            return;
        }
        if (!fg->IsGenerating() || !fg->IsResourceReady(FG_ResourceType::Depth) ||
            !fg->IsResourceReady(FG_ResourceType::Velocity) || fg->GetIndex() != fg->GetIndexWillBeDispatched())
            return RejectFG("FSR FG did not accept the current guides");

        // The guides are copied on this bank's list. Pin the feature (including its shared output) for the FG slot.
        fg->PinInput(scaler);
        fgFrame = fg->FrameCount();
        easuOutput = target;
    }

    void FinishFG(ID3D12CommandQueue* copyQueue, bool transition)
    {
        if (!window)
            return;
        const bool enabled = Config::Instance()->IsFGEnabled();
        // Even a rejected pair can have a guide copy in Run's list. Retire only after that list has been submitted.
        if (!enabled || transition || fgError)
        {
            if (!enabled && !transition && (consumer || fgError))
                status = "FSR 4 (D3D11)";
            PauseFG();
            if (!enabled)
                fgError = nullptr;
            return;
        }
        if (!fgFrame)
            return;
        auto* fg = State::Instance().currentFG;
        if (!fg || fg != consumer || fg->FrameCount() != fgFrame || !fg->IsGenerating() || copyQueue != queue.Get() ||
            fg->GameCommandQueue() != gameQueue)
            return PauseFG("FSR FG lost the bridge frame or queue");
        if (easuOutput)
            return PauseFG("FSR FG requires game RCAS after EASU");

        // Present has queued the D3D11 fence wait. Convert directly from the shared image on that same queue.
        // Submit now: the next FSR 4 evaluation must follow this read even if the SDK skips its Present.
        Dx12Resource image {};
        image.type = FG_ResourceType::HudlessColor;
        image.resource = output.Res12();
        image.width = output.Width();
        image.height = output.Height();
        image.validity = FG_ResourceValidity::UntilPresent;
        image.frameIndex = fg->GetIndex();
        const bool accepted = fg->SetResource(&image);
        const bool submitted = fg->SubmitHudless(image.frameIndex, uiFence, uiDone);
        bool converted = false;
        if (accepted && submitted && fg->IsResourceReady(image.type, image.frameIndex))
        {
            auto view = fg->GetResource(image.type, image.frameIndex);
            converted = view && view->copy && view->copy != image.resource;
        }
        if (!converted)
            return PauseFG("FSR FG could not convert the RCAS picture");
        fgFrame = 0;
        status = "FSR 4 (D3D11), FSR FG inputs ready";
        if (++delivered == 1 || delivered % 600 == 0)
            LOG_INFO("FSR1 (D3D11): {} guide and post-RCAS pairs delivered to FSR FG, frame {}", delivered,
                     fg->FrameCount());
    }

    bool SameAdapter(ID3D11Device* game)
    {
        ScopedSkipSpoofingThread scope {};
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC desc {};
        ComPtr<ID3D12Device> owner;
        return SUCCEEDED(game->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
               SUCCEEDED(adapter->GetDesc(&desc)) && IsEqualLUID(desc.AdapterLuid, device->GetAdapterLuid()) &&
               queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT &&
               SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&owner))) &&
               Util::RealObjectIdentity(owner.Get()) == Util::RealObjectIdentity(device.Get());
    }

    void OutputBarrier(List* list, bool enter)
    {
        const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
            output.Res12(), enter ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            enter ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_COMMON);
        list->ResourceBarrier(1, &barrier);
    }

    const char* Prepare(ID3D11Device* game, Size input, Size display)
    {
        if (ThreadHasNoTls())
            return "No thread state for preparation";
        Recording own;
        if (!WithDx12::PrepareD3D12ForD3D11(game))
            return "Cannot create the D3D12 device";
        device = WithDx12::GetD3D12Device();
        queue = WithDx12::GetD3D12CommandQueue();
        if (!device || !queue || !SameAdapter(game))
            return "No matching D3D12 device and direct queue";
        if (window)
            gameQueue = Util::RealObjectIdentity(queue.Get());
        if (!fence.Create(device.Get(), game))
            return "Cannot share a fence";
        if (!color.Create(game, input.w, input.h, fp16, D3D11_BIND_SHADER_RESOURCE) ||
            !depth.Create(game, input.w, input.h, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE) ||
            !output.Create(game, display.w, display.h, fp16,
                           D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE) ||
            !color.Open(device.Get()) || !depth.Open(device.Get()) || !output.Open(device.Get()) ||
            !(output.Res12()->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))
            return "Cannot share the FP16 scene, depth or output UAV";
        for (auto& bank : banks)
        {
            if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&bank.allocator))) ||
                FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, bank.allocator.Get(), nullptr,
                                                 IID_PPV_ARGS(&bank.list))) ||
                (&bank != banks && FAILED(bank.list->Close())))
                return "Cannot allocate command lists";
        }

        if (!producer.PrepareInList(device.Get(), input.w, input.h, 1, 2, native::NativeProducer::InListMode::Compact))
            return "Cannot prepare optical flow";
        const native::ScaledUpscaler::Key key { device.Get(), Upscaler::FFX, input.w, input.h, display.w,
                                                display.h,    fp16,          fp16,    false };
        auto* list = banks[0].list.Get();
        OutputBarrier(list, true);
        if (!scaler->Prepare(list, key, producer, output.Res12()))
            return scaler->Feature() && scaler->Feature()->Version().major != 4 ? "FFX did not select FSR 4"
                                                                                : "FSR 4 preparation failed";
        OutputBarrier(list, false);
        if (FAILED(list->Close()))
            return "Cannot close preparation list";
        ID3D12CommandList* batch[] = { list };
        queue->ExecuteCommandLists(1, batch);
        prepared = fence.Next();
        if (FAILED(queue->Signal(fence.Fence12(), prepared)))
            return "Cannot signal preparation";
        return nullptr;
    }

    const char* Publish()
    {
        const auto done = fence.Fence12()->GetCompletedValue();
        if (done == UINT64_MAX)
            return "D3D12 device removed during preparation";
        if (done < prepared)
            return nullptr;
        for (UINT i = 0; i < std::size(banks); ++i)
            producer.FinishCut(i, false);
        scaler->FinishPreparation();
        ready = true;
        return nullptr;
    }

    // A null pass seeds flow from the saved scene at Present, with no upscaler or game output.
    const char* Run(ID3D11DeviceContext4* context, const Pass* pass, Scene& scene, bool reset, bool& copied)
    {
        if (ThreadHasNoTls())
            return "No thread state for FSR 4";
        auto& bank = banks[slot];
        const auto done = fence.Fence12()->GetCompletedValue();
        if (done == UINT64_MAX)
            return "D3D12 device removed";
        if (done < bank.done)
            return pipelineBusy;
        for (UINT i = 0; i < std::size(banks); ++i)
            if (banks[i].done && done >= banks[i].done)
            {
                producer.FinishCut(i, pass != nullptr);
                banks[i].done = 0;
            }

        Recording own;
        auto* list = bank.list.Get();
        if (FAILED(bank.allocator->Reset()) || FAILED(list->Reset(bank.allocator.Get(), nullptr)))
            return "Cannot reset command list";
        native::FrameInput frame;
        frame.api = native::Api::D3D11;
        frame.width = scene.input.w;
        frame.height = scene.input.h;
        frame.picture = color.Res12();
        frame.pictureFormat = fp16;
        frame.cutHint = reset;
        if (scene.copy.Taken())
        {
            frame.depth[0] = depth.Res12();
            frame.depthCount = 1;
            frame.depthState = D3D12_RESOURCE_STATE_COMMON;
            frame.depthView = DXGI_FORMAT_R32_FLOAT;
            frame.depthWidth = frame.width;
            frame.depthHeight = frame.height;
            frame.depthReversed = scene.reversed;
        }
        const OpticalFlowDx12::Region region {
            0, 0, frame.width, frame.height, slot, scene.moved ? scene.x : 0.f, scene.moved ? scene.y : 0.f
        };
        if (pass)
        {
            OutputBarrier(list, true);
            const auto result = producer.RecordInList(list, frame, region,
                                                      [&](List* cmd, const native::NativeFrame& guides)
                                                      {
                                                          if (!scaler->Record(cmd, guides, region, {}))
                                                              return false;
                                                          Feed(cmd, guides, pass->target.Get());
                                                          return true;
                                                      });
            if (!result.nativeRan)
                return result.stoppedAt ? result.stoppedAt : "FSR 4 dispatch failed";
            OutputBarrier(list, false);
        }
        else
        {
            producer.Reset();
            // A successful first dispatch advances the luma pyramid, but has no flow or consumer yet.
            const auto* previous = producer.Flow()->LumaOfLastFrame();
            const auto result = producer.RecordInList(list, frame, region, {});
            if (result.flowValid || previous == producer.Flow()->LumaOfLastFrame())
                return "Cannot seed flow after scene loss";
        }
        if (FAILED(list->Close()))
            return "Cannot close FSR 4 list";

        // Record everything first. Each GPU wait follows a submitted signal. The previous DX11 wait also orders
        // the next input copies, and the next DX12 wait protects the single output until its DX11 copy is done.
        if (pass)
            context->CopyResource(color.Tex11(), pass->color.Get());
        if (frame.depthCount)
            context->CopyResource(depth.Tex11(), scene.copy.Copy());
        const auto inputReady = fence.Next();
        if (FAILED(context->Signal(fence.Fence11(), inputReady)))
            return "Cannot signal D3D11 inputs";
        context->Flush();
        if (FAILED(queue->Wait(fence.Fence12(), inputReady)))
            return "Cannot wait for D3D11 inputs";
        ID3D12CommandList* batch[] = { list };
        queue->ExecuteCommandLists(1, batch);
        const auto outputReady = fence.Next();
        if (FAILED(queue->Signal(fence.Fence12(), outputReady)) || FAILED(context->Wait(fence.Fence11(), outputReady)))
            return "Cannot return FSR 4 output to D3D11";
        if (pass)
        {
            context->CopyResource(pass->target.Get(), output.Tex11());
            copied = true;
        }
        bank.done = fence.Next();
        if (FAILED(context->Signal(fence.Fence11(), bank.done)))
            return "Cannot signal the D3D11 output copy";
        slot = (slot + 1) % native::NativeProducer::kBanks;
        return nullptr;
    }
};

struct Session
{
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D11Device> game;
    ComPtr<Shader> verified;
    Size display;
    Scene scene;
    Constants constants;
    Bridge bridge;
    UINT consecutive = 0, phase = 0, replaced = 0, originals = 0, noPass = 0, noDepth = 0, noJitter = 0, busy = 0;
    UINT seen = 0, recoveryPasses = 0, ambiguous = 0;
    bool recovering = false, resizing = false, reset = true, stopped = false;

    void Stop(const char* reason, std::string_view details = {})
    {
        if (bridge.consumer)
            bridge.PauseFG();
        if (!stopped)
            LOG_WARN("FSR1 (D3D11): stopped: {}{}. Replaced {}, original in steady state {}, pipeline busy {}", reason,
                     details, replaced, originals, busy);
        status = reason;
        stopped = true;
    }

    bool Sharpen(Binding binding, Context* ctx, DrawTriangle draw)
    {
        if (!bridge.easuOutput)
            return false;
        Pass pass;
        if (pass.Resolve(context.Get(), binding, display).reason || pass.color.Get() != bridge.easuOutput.Get())
            return false;

        draw(ctx, 3, 0);
        // The game has already read its EASU target. The D3D11 context first copied the shared UAV into it.
        ctx->CopyResource(bridge.output.Tex11(), pass.target.Get());
        bridge.easuOutput.Reset();
        if (FAILED(context->Signal(bridge.fence.Fence11(), bridge.fence.Next())))
            bridge.RejectFG("FSR FG could not fence the RCAS picture");
        return true;
    }

    bool Draw(Shader* shader, Binding binding)
    {
        Pass pass;
        if (auto failure = pass.Resolve(context.Get(), binding, display); failure.reason)
        {
            if (bridge.ready)
            {
                ++originals;
                Stop(failure.reason, failure.details);
            }
            else
                status = failure.reason;
            return false;
        }
        const bool duplicate = seen && !recovering;
        const bool changed = verified && scene.input != pass.input;
        if (duplicate || (verified && !changed && verified.Get() != shader))
        {
            originals += bridge.ready;
            Stop(duplicate ? "More than one EASU per frame" : "EASU shader changed");
            return false;
        }
        ++seen;
        if (changed && seen == 1)
        {
            if (bridge.prepared)
            {
                // A provisional recovery copy may follow the last output fence. Never signal past an unfinished
                // D3D12 preparation: only a published bridge can have such a D3D11 copy.
                if (recovering && FAILED(context->Signal(bridge.fence.Fence11(), bridge.fence.Next())))
                {
                    Stop("Cannot signal D3D11 scale transition");
                    return false;
                }
                resizing = true;
                scene.x = scene.y = 0;
                status = "Waiting for a stable render scale";
                LOG_INFO("FSR1 (D3D11): input {}x{} -> {}x{}, retiring bridge, replaced {}, original {}, no pass {}, "
                         "pipeline busy {}, no current depth {}, no jitter {}",
                         scene.input.w, scene.input.h, pass.input.w, pass.input.h, replaced, originals, noPass, busy,
                         noDepth, noJitter);
                return false;
            }

            // Still moving the slider during admission. None of the previous size's evidence applies.
            scene.input = {};
            scene.Next();
            scene.selector.Reset();
            scene.pick = {};
            constants.staging.Reset();
            consecutive = 0;
        }
        if (recovering)
        {
            // Keep the seed paired with its own constant range until the non-blocking read completes.
            if (seen == 1 && scene.copy.Taken() && !constants.staging)
            {
                if (!constants.Copy(game.Get(), context.Get(), pass))
                    Stop("Cannot read the EASU constant range");
                else
                    context->CopyResource(bridge.color.Tex11(), pass.color.Get());
            }
            return false;
        }
        if (!scene.input.w)
        {
            verified = shader;
            scene.input = pass.input;
            if (!constants.Copy(game.Get(), context.Get(), pass))
                Stop("Cannot read the EASU constant range");
            else
                status = "Checking the EASU rectangle";
        }
        if (!bridge.ready)
            return false;

        bool copied = false;
        const char* failure = bridge.Run(context.Get(), &pass, scene, reset, copied);
        if (copied)
        {
            ++replaced;
            noDepth += !scene.copy.Taken();
            noJitter += !scene.moved;
            reset = false;
        }
        if (failure)
        {
            originals += !copied;
            busy += failure == pipelineBusy;
            Stop(failure);
        }
        return copied;
    }

    void EndFrame()
    {
        const bool depth = scene.copy.Taken();
        const auto previousPick = scene.pick.id;
        const auto depthCandidates = scene.buffers.size();
        scene.Next();

        const bool single = seen == 1 && depth && scene.pick.valid && scene.pick.id == previousPick;
        if (recovering && !single)
            constants.staging.Reset();
        if (constants.staging)
        {
            const auto hr = constants.Check(context.Get(), scene.input, display);
            if (hr != DXGI_ERROR_WAS_STILL_DRAWING && FAILED(hr))
                return Stop("EASU constants do not confirm a full input rectangle");
        }
        if (!bridge.ready)
        {
            consecutive = single ? consecutive + 1 : 0;
            if (seen && !constants.staging && !bridge.prepared)
            {
                status = "Waiting for scene depth";
                if (consecutive >= 3)
                {
                    status = "Preparing FSR 4";
                    if (const auto* failure = bridge.Prepare(game.Get(), scene.input, display))
                        return Stop(failure);
                }
            }
            if (bridge.prepared && consecutive >= 3)
            {
                if (const auto* failure = bridge.Publish())
                    return Stop(failure);
                if (bridge.ready)
                {
                    const auto version = bridge.scaler->Feature()->Version();
                    status = "FSR 4 (D3D11)";
                    LOG_INFO("FSR1 (D3D11): FSR {}.{}.{} ready, FP16 {}x{} -> {}x{}, SDR, reversed depth {}, "
                             "nonlinear {}, sRGB {}, game RCAS",
                             version.major, version.minor, version.patch, scene.input.w, scene.input.h, display.w,
                             display.h, scene.reversed, Config::Instance()->FsrNonLinearColorSpace.value_or_default(),
                             Config::Instance()->FsrNonLinearSRGB.value_or_default());
                }
            }
        }
        else if (recovering)
        {
            recoveryPasses += seen;
            ambiguous += seen > 1;
            // Retire cuts from the old scene only after their banks finish. Never wait on the CPU.
            if (single && !constants.staging && bridge.Finished())
            {
                bool copied = false;
                if (const auto* failure = bridge.Run(context.Get(), nullptr, scene, true, copied))
                    return Stop(failure);
                LOG_INFO("FSR1 (D3D11): scene resumed, pick {:X}, {} original passes during recovery, "
                         "{} ambiguous presents, flow seeded, reusing FSR 4",
                         scene.pick.id, recoveryPasses, ambiguous);
                recovering = false;
                reset = true;
                phase = replaced = originals = noPass = noDepth = noJitter = busy = 0;
                if (bridge.fgError == lostGuides)
                    bridge.fgError = nullptr;
                status = bridge.fgError ? bridge.fgError : "FSR 4 (D3D11)";
            }
        }
        else
        {
            noPass += !seen;
            const UINT frames = replaced + noPass;
            // The selector already holds its pick over short gaps. Missing one depth copy is not scene loss.
            if (!seen && !scene.pick.valid)
            {
                recovering = true;
                recoveryPasses = ambiguous = 0;
                status = "Waiting for a single scene after loading";
                LOG_INFO("FSR1 (D3D11): scene lost, previous pick {:X}, {} depth candidates, {} presents, "
                         "replaced {}, original {}, no pass {}, pipeline busy {}, no current depth {}, no jitter {}",
                         previousPick, depthCandidates, frames, replaced, originals, noPass, busy, noDepth, noJitter);
            }
            else if (frames == 1 || frames % 600 == 0)
                LOG_INFO("FSR1 (D3D11): {} presents, replaced {}, original {}, no pass {}, pipeline busy {}, "
                         "no current depth {}, no jitter {}, pick {:X}, {} depth candidates",
                         frames, replaced, originals, noPass, busy, noDepth, noJitter, scene.pick.id, depthCandidates);
        }
        if (bridge.ready && !recovering && seen)
        {
            const double ratio = double(display.w) / scene.input.w;
            const auto step = phase++ % UINT(8 * ratio * ratio) + 1;
            auto halton = [&](UINT base)
            {
                float fraction = 1.f, value = -.5f;
                for (auto i = step; i; i /= base)
                {
                    fraction /= float(base);
                    value += fraction * float(i % base);
                }
                return value;
            };
            scene.x = halton(2);
            scene.y = halton(3);
        }
        reset |= !seen;
        seen = 0;
    }
};

// Never release a live GPU submission during DLL teardown. A stopped session drains on ordinary presents.
Session* session = nullptr;
bool blocked = false;
// Present and Present1 share the wrapper, not necessarily the real COM interface pointer. Never retain it.
std::atomic<IDXGISwapChain*> presenter { nullptr };
std::atomic_bool detached { false };
} // namespace

const char* Status() { return detached ? "Waiting for native D3D11" : status.load(); }
bool OwnsContext() { return !detached && session && !session->stopped; }
bool Owns(const void* feature) { return feature && currentInput.load() == feature; }

bool Attach(void* create, void* set)
{
    createPS = reinterpret_cast<decltype(createPS)>(create);
    setPS = reinterpret_cast<decltype(setPS)>(set);
    return DetourAttach(&(PVOID&) createPS, CreatePS) == NO_ERROR && DetourAttach(&(PVOID&) setPS, SetPS) == NO_ERROR;
}

void Installed()
{
    installed = true;
    status = "Waiting for native D3D11";
}

void ForgetPresenter(IDXGISwapChain* wrapper)
{
    // Final Release can run off the render thread. Leave the session and its fence to the next presenter.
    if (presenter == wrapper)
    {
        detached = true;
        presenter = nullptr;
    }
}

bool BridgeRoute()
{
    const auto& state = State::Instance();
    return state.swapchainInteropApi == SwapchainInteropApi::Dx11wDx12 && state.activeFgInput == FGInput::Upscaler &&
           state.activeFgOutput == FGOutput::FSRFG;
}

// Identity only. Feed publishes the input; PauseFG withdraws it even if the upscaler stays ready.
IDXGISwapChain* FGPresenter() { return currentInput.load() && !detached && BridgeRoute() ? presenter.load() : nullptr; }

void Present(IDXGISwapChain* chain, IDXGISwapChain* wrapper, bool tracked, HWND bridgeWindow,
             ID3D12CommandQueue* copyQueue)
{
    if (!installed)
        return;
    const auto& state = State::Instance();
    const bool native = !bridgeWindow && state.swapchainInteropApi == SwapchainInteropApi::None;
    const bool bridge = bridgeWindow && BridgeRoute();
    auto* owner = presenter.load();
    if (owner != wrapper)
    {
        // Creation alone can divert the DXGI globals. Only consult them to admit a new presenter.
        if (owner || !tracked || (!bridge && (!native || state.currentFGSwapchain)) ||
            !presenter.compare_exchange_strong(owner, wrapper))
            return;
        LOG_INFO("FSR1 (D3D11): presenting swap chain {:X}", (size_t) chain);
    }
    if (detached)
    {
        if (session && !session->bridge.Finished())
            return;
        delete std::exchange(session, nullptr);
        detached = false;
    }
    const auto& cfg = *Config::Instance();
    const bool enabled = cfg.ReplaceGameFsr1.value_or_default();
    if (session)
        session->bridge.FinishFG(copyQueue,
                                 !enabled || session->stopped || session->resizing || !session->seen || !bridge);
    if (!enabled)
        blocked = false;
    if (session && (!enabled || session->stopped))
    {
        blocked = enabled;
        if (!enabled)
            session->Stop("Disabled");
        if (session->bridge.Finished())
            delete std::exchange(session, nullptr);
        return;
    }
    if (!enabled || blocked)
        return;
    if (!session)
    {
        if (!native && !bridge)
            return;
        Context* immediate = nullptr;
        const char* error = GenericDepthDx11::WatchSpatialContext(chain, immediate);
        session = new Session;
        session->bridge.window = bridgeWindow;
        if (error)
            return session->Stop(error);
        immediate->GetDevice(&session->game);
        if (FAILED(immediate->QueryInterface(IID_PPV_ARGS(&session->context))) || !session->game ||
            IdentifyGpu::getPrimaryGpu().usesDxvk)
            return session->Stop("Requires native D3D11.4");
        // The game can bind an already tagged shader before we know which device presents.
        ComPtr<Shader> bound;
        immediate->PSGetShader(&bound, nullptr, nullptr);
        possible = bound && Bucket(bound.Get()).load(std::memory_order_relaxed);
        status = "Waiting for EASU";
    }
    if (!bridge && (!native || state.activeFgInput != FGInput::NoFG || state.activeFgOutput != FGOutput::NoFG))
        return session->Stop("Restart with no FG or Upscaler input and FSR FG");
    if (state.hdrOutputActive || cfg.OutputScalingEnabled.value_or_default() || cfg.FsrDebugView.value_or_default() ||
        cfg.FsrNonLinearPQ.value_or_default() || GenericDepthDx11::GameCallsUpscaler())
        return session->Stop("Requires native SDR, no other upscaler or output scaling");
    DXGI_SWAP_CHAIN_DESC desc {};
    if (FAILED(chain->GetDesc(&desc)) ||
        DlssNr::NativeInputColourSpace(chain, desc.BufferDesc.Format) != DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709)
        return session->Stop("Requires an SDR swap chain");
    const Size size { desc.BufferDesc.Width, desc.BufferDesc.Height };
    if (session->scene.input.w && session->display != size)
        return session->Stop("Output size changed");
    if (session->resizing)
    {
        if (!session->bridge.Finished())
            return;
        if (session->bridge.fence.Fence12()->GetCompletedValue() == UINT64_MAX)
            return session->Stop("D3D12 device removed during scale transition");
        delete std::exchange(session, nullptr);
        return;
    }
    session->display = size;
    session->EndFrame();
}

void Bind(Context* context, ID3D11DepthStencilView* depth)
{
    if (!OwnsContext() || session->seen)
        return;
    auto& scene = session->scene;
    const int next = scene.Index(depth);
    if (next != scene.bound)
    {
        scene.Snapshot(context);
        scene.bound = next;
    }
}

void Clear(Context* context, ID3D11DepthStencilView* depth, float value)
{
    if (!OwnsContext() || session->seen)
        return;
    auto& scene = session->scene;
    const int index = scene.Index(depth);
    if (index < 0)
        return;
    if (index == scene.bound)
        scene.Snapshot(context);
    auto& buffer = scene.buffers[index];
    ++buffer.clears;
    buffer.reversed = value != 1.f;
}

void Viewport(UINT count, const D3D11_VIEWPORT* views)
{
    if (OwnsContext())
        session->scene.view = count == 1 && views ? views[0] : D3D11_VIEWPORT {};
}

bool Geometry(Context* context, const DrawInfo& draw, D3D11_VIEWPORT& original, D3D11_VIEWPORT& moved)
{
    if (!OwnsContext() || session->seen)
        return false;
    auto& scene = session->scene;
    if (scene.bound < 0 || scene.view.TopLeftX || scene.view.TopLeftY ||
        std::abs(scene.view.Width - scene.input.w) > 1 || std::abs(scene.view.Height - scene.input.h) > 1)
        return false;
    auto& buffer = scene.buffers[scene.bound];
    // Small draws can follow the scene's jitter without voting for its depth buffer.
    const bool smallDraw = draw.count && draw.count <= 6 && draw.instances <= 1;
    if (!smallDraw)
    {
        ++buffer.drawcalls;
        buffer.drawcallsIndirect += draw.count == 0;
        buffer.vertices += UINT64(draw.count) * draw.instances;
        scene.stretch += draw.count ? UINT64(draw.count) * draw.instances : 1;
    }
    if (scene.pick.id != buffer.id || !buffer.clears || (!scene.x && !scene.y))
        return false;
    if (smallDraw && !scene.SmallSceneDraw(context, draw))
        return false;
    moved = original = scene.view;
    moved.TopLeftX += scene.x;
    moved.TopLeftY += scene.y;
    scene.moved = true;
    return true;
}

bool Replace(Context* context, DrawTriangle draw)
{
    if (!possible || !OwnsContext() || session->resizing)
        return false;
    ComPtr<Shader> shader;
    context->PSGetShader(&shader, nullptr, nullptr);
    Binding binding {};
    UINT bytes = sizeof(binding);
    if (!shader || shader->GetPrivateData(easuTag, &bytes, &binding) != S_OK || bytes != sizeof(binding))
        return false;
    if (binding.rcas)
        return session->Sharpen(binding, context, draw);
    return session->Draw(shader.Get(), binding);
}
} // namespace SpatialPassDx11
