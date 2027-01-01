#include "pch.h"
#include "ScaledUpscaler.h"
#include "ScaledCreation.h"
#include <Config.h>
#include <NVNGX_Parameter.h>
#include <d3dx/d3dx12.h>
#include <upscalers/FeatureProvider_Dx12.h>

namespace native
{
ScaledUpscaler::ScaledUpscaler() = default;
ScaledUpscaler::~ScaledUpscaler() = default;

bool ScaledUpscaler::Prepare(ID3D12GraphicsCommandList* list, const Key& key, NativeProducer& producer,
                             ID3D12Resource* sharedOutput)
try
{
    auto* device = key.device;
    if (_params || !device || !list || ThreadHasNoTls() || !key.width || !key.height || key.width > key.outputWidth ||
        key.height > key.outputHeight || Config::Instance()->OutputScalingEnabled.value_or_default())
        return false;

    switch (key.backend)
    {
    case Upscaler::FSR21:
    case Upscaler::FSR22:
    case Upscaler::FFX:
    case Upscaler::XeSS:
    case Upscaler::DLSS:
        break;
    default:
        return false;
    }

    _key = key;
    ScaledCreation scope(key.width, key.height);
    ScopedSkipHeapCapture skip {};
    _params = std::make_unique<NVNGX_Parameters>(API::DX12, false);
    _params->Set(NVSDK_NGX_Parameter_Width, key.width);
    _params->Set(NVSDK_NGX_Parameter_Height, key.height);
    _params->Set(NVSDK_NGX_Parameter_OutWidth, key.outputWidth);
    _params->Set(NVSDK_NGX_Parameter_OutHeight, key.outputHeight);
    _params->Set(NVSDK_NGX_Parameter_PerfQualityValue, static_cast<int>(NVSDK_NGX_PerfQuality_Value_MaxQuality));
    UINT flags = NVSDK_NGX_DLSS_Feature_Flags_AutoExposure | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
                 NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
    if (key.hdr)
        flags |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
    _params->Set(NVSDK_NGX_Parameter_DLSS_Feature_Create_Flags, flags);

    static constinit std::atomic<UINT> nextId { 0x46530000 };
    if (!FeatureProvider_Dx12::GetFeature(key.backend, nextId.fetch_add(1, std::memory_order_relaxed), _params.get(),
                                          &_feature) ||
        !_feature || !_feature->IsInitParameters() || !_feature->Init(device, list, _params.get()))
        return false;

    _minWidth = scope.minWidth;
    _minHeight = scope.minHeight;
    _descriptors = scope.descriptors;
    if (!Accepts(key.width, key.height) || key.width > scope.maxWidth || key.height > scope.maxHeight)
    {
        LOG_WARN("FSR1: {} input {}x{} outside {}x{}..{}x{}", _feature->Name(), key.width, key.height, _minWidth,
                 _minHeight, scope.maxWidth, scope.maxHeight);
        return false;
    }

    constexpr UINT trials = 3;
    if (_descriptors)
    {
        const auto type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        _stride = device->GetDescriptorHandleIncrementSize(type);
        if (!_stride || _descriptors > D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1 / trials)
            return false;
        D3D12_DESCRIPTOR_HEAP_DESC desc { type, trials * _descriptors, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE };
        if (FAILED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&_testDescriptors))))
            return false;
    }

    const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
    if (sharedOutput)
    {
        // Native D3D11 owns the UAV and runs the game's original RCAS immediately afterwards.
        if (_feature->GetUpscalerType() != Upscaler::FFX || _feature->Version().major != 4)
            return false;
        _feature->gameSharpens = true;
        _output = sharedOutput;
    }
    else
    {
        const auto output = CD3DX12_RESOURCE_DESC::Tex2D(key.outputFormat, key.outputWidth, key.outputHeight, 1, 1, 1,
                                                         0, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &output,
                                                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                   IID_PPV_ARGS(&_output))))
            return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2 };
    if (FAILED(device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&_rtvs))))
        return false;
    auto rtv = _rtvs->GetCPUDescriptorHandleForHeapStart();
    auto clear = [&](Texture& texture, DXGI_FORMAT format)
    {
        const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(format, key.width, key.height, 1, 1, 1, 0,
                                                       D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        const D3D12_CLEAR_VALUE zero { format, {} };
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                   D3D12_RESOURCE_STATE_RENDER_TARGET, &zero, IID_PPV_ARGS(&texture))))
            return false;
        device->CreateRenderTargetView(texture.Get(), nullptr, rtv);
        list->ClearRenderTargetView(rtv, zero.Color, 0, nullptr);
        rtv.ptr += device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        const auto read = CD3DX12_RESOURCE_BARRIER::Transition(texture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        list->ResourceBarrier(1, &read);
        return true;
    };
    if (!clear(_neutral, DXGI_FORMAT_R32_FLOAT) || !clear(_testColor, key.inputFormat))
        return false;

    FrameInput input;
    input.picture = _testColor.Get();
    input.pictureFormat = key.inputFormat;
    input.pictureState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    input.width = key.width;
    input.height = key.height;
    OpticalFlowDx12::Region region { 0, 0, key.width, key.height };
    UINT evaluated = 0;
    auto apply = [&](ID3D12GraphicsCommandList* cmd, NativeFrame frame)
    {
        frame.reset = evaluated == 0;
        if (!Evaluate(cmd, frame, region, { _testDescriptors.Get(), evaluated * _descriptors * _stride }))
            return false;
        ++evaluated;
        return true;
    };
    // The first luma sample seeds the flow. Do not lose the game's first frame to that warm-up.
    for (; region.slot <= trials && evaluated < trials; ++region.slot)
    {
        const auto result = producer.RecordInList(list, input, region, apply);
        if (!result.nativeRan && (region.slot || result.flowValid))
            return false;
    }
    return _rehearsed = evaluated == trials;
}
catch (...)
{
    LOG_ERROR("FSR1: exception preparing the upscaler");
    return false;
}

void ScaledUpscaler::FinishPreparation()
{
    _testColor.Reset();
    _rtvs.Reset();
    _testDescriptors.Reset();
    _ready = _rehearsed;
}

bool ScaledUpscaler::Accepts(UINT width, UINT height) const
{
    return width && height && width >= _minWidth && height >= _minHeight && width <= _key.width &&
           height <= _key.height;
}

bool ScaledUpscaler::Record(ID3D12GraphicsCommandList* list, const NativeFrame& frame,
                            const OpticalFlowDx12::Region& region, Descriptors descriptors)
try
{
    if (!_ready || ThreadHasNoTls() || !list || !frame.color || !frame.motion ||
        frame.colorFormat != _key.inputFormat || !Accepts(region.width, region.height) ||
        (frame.pictureState & D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE) == 0)
        return false;
    if ((region.x || region.y) && _key.backend != Upscaler::XeSS && _key.backend != Upscaler::DLSS)
        return false;
    const auto input = frame.color->GetDesc();
    if (UINT64(region.x) + region.width > input.Width || UINT64(region.y) + region.height > input.Height)
        return false;
    if (_descriptors)
    {
        if (!descriptors.heap || descriptors.offset % _stride)
            return false;
        const auto heap = descriptors.heap->GetDesc();
        if (heap.Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ||
            !(heap.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) ||
            UINT64(descriptors.offset / _stride) + _descriptors > heap.NumDescriptors)
            return false;
    }
    return Evaluate(list, frame, region, descriptors);
}
catch (...)
{
    LOG_ERROR("FSR1: exception recording the upscaler");
    return false;
}

bool ScaledUpscaler::Evaluate(ID3D12GraphicsCommandList* list, const NativeFrame& frame,
                              const OpticalFlowDx12::Region& region, Descriptors descriptors)
{
    auto& p = *_params;
    p.Set(NVSDK_NGX_Parameter_Color, frame.color);
    p.Set(NVSDK_NGX_Parameter_Depth, frame.depth ? frame.depth : _neutral.Get());
    p.Set(NVSDK_NGX_Parameter_MotionVectors, frame.motion);
    p.Set(NVSDK_NGX_Parameter_Output, _output.Get());
    p.Set(NVSDK_NGX_Parameter_Jitter_Offset_X, region.jitterX);
    p.Set(NVSDK_NGX_Parameter_Jitter_Offset_Y, region.jitterY);
    p.Set(NVSDK_NGX_Parameter_MV_Scale_X, 1.0f);
    p.Set(NVSDK_NGX_Parameter_MV_Scale_Y, 1.0f);
    p.Set(NVSDK_NGX_Parameter_Reset, frame.reset ? 1u : 0u);
    p.Set(NVSDK_NGX_Parameter_Sharpness, 0.0f);
    p.Set(NVSDK_NGX_Parameter_DLSS_Pre_Exposure, 1.0f);
    p.Set(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width, region.width);
    p.Set(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height, region.height);
    p.Set(NVSDK_NGX_Parameter_DLSS_Input_Color_Subrect_Base_X, region.x);
    p.Set(NVSDK_NGX_Parameter_DLSS_Input_Color_Subrect_Base_Y, region.y);
    // The producer puts both guides at (0, 0), even for a cropped colour input.
    p.Set(NVSDK_NGX_Parameter_DLSS_Input_Depth_Subrect_Base_X, 0u);
    p.Set(NVSDK_NGX_Parameter_DLSS_Input_Depth_Subrect_Base_Y, 0u);
    p.Set(NVSDK_NGX_Parameter_DLSS_Input_MV_SubrectBase_X, 0u);
    p.Set(NVSDK_NGX_Parameter_DLSS_Input_MV_SubrectBase_Y, 0u);
    _feature->recordingHeap = descriptors.heap;
    _feature->recordingOffset = descriptors.offset;
    const auto before = _feature->FrameCount();
    return _feature->Evaluate(list, &p) && _feature->FrameCount() != before;
}
} // namespace native
