#include <pch.h>
#include "DLSSFeature_Dx12.h"
#include <dxgi1_4.h>
#include <Config.h>
#include <imgui/ImGuiNotify.hpp>
#include <upscalers/dlss/DlssInitParamsGuard.h>
#include <native/ScaledCreation.h>

PFN_D3D12_CreateFeature DLSSFeatureDx12::CreateFeature() const
{
    if (_custom != nullptr)
        return _custom->dx12Inited ? _custom->module.D3D12_CreateFeature : nullptr;

    return NVNGXProxy::D3D12_CreateFeature();
}

PFN_D3D12_EvaluateFeature DLSSFeatureDx12::EvaluateFeature() const
{
    if (_custom != nullptr)
        return _custom->dx12Inited ? _custom->module.D3D12_EvaluateFeature : nullptr;

    return NVNGXProxy::D3D12_EvaluateFeature();
}

PFN_D3D12_ReleaseFeature DLSSFeatureDx12::ReleaseFeature() const
{
    if (_custom != nullptr)
        return _custom->dx12Inited ? _custom->module.D3D12_ReleaseFeature : nullptr;

    return NVNGXProxy::D3D12_ReleaseFeature();
}

bool DLSSFeatureDx12::InitInternal(ID3D12GraphicsCommandList* InCommandList, NVSDK_NGX_Parameter* InParameters)
{
    if (IsInited())
        return true;

    return InitDLSS(InCommandList, InParameters);
}

bool DLSSFeatureDx12::InitDLSS(ID3D12GraphicsCommandList* InCommandList, NVSDK_NGX_Parameter* InParameters)
{
    if (_custom == nullptr && NVNGXProxy::NVNGXModule() == nullptr)
    {
        LOG_ERROR("nvngx.dll not loaded!");
        return false;
    }

    // A custom NGX runtime (custom\<name>\dlss) keeps its own init state in its module; NVIDIA's uses the shared one
    if (_custom != nullptr && !_custom->dx12Inited)
    {
        // LoadCustomDx12 already checked its functions
        if (!NVNGXProxy::InitCustomDx12(*_custom, Device))
            return false;

        // delay between init and create feature
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    else if (_custom == nullptr && !_dlssInitedDx12)
    {
        _dlssInitedDx12 = NVNGXProxy::InitDx12(Device);

        if (!_dlssInitedDx12)
            return false;

        {
            _moduleLoaded =
                (NVNGXProxy::D3D12_Init_ProjectID() != nullptr || NVNGXProxy::D3D12_Init_Ext() != nullptr) &&
                (NVNGXProxy::D3D12_Shutdown() != nullptr || NVNGXProxy::D3D12_Shutdown1() != nullptr) &&
                (NVNGXProxy::D3D12_GetParameters() != nullptr || NVNGXProxy::D3D12_AllocateParameters() != nullptr) &&
                NVNGXProxy::D3D12_DestroyParameters() != nullptr && NVNGXProxy::D3D12_CreateFeature() != nullptr &&
                NVNGXProxy::D3D12_ReleaseFeature() != nullptr && NVNGXProxy::D3D12_EvaluateFeature() != nullptr;
        }

        // delay between init and create feature
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    LOG_INFO("Creating DLSS feature");

    if (CreateFeature() != nullptr)
    {
        // Our changes to the create block do not outlive this create (it can be the game's, shared)
        DlssInitParamsGuard initParamsGuard(InParameters);
        ProcessInitParams(InParameters);

        _p_dlssHandle = &_dlssHandle;

        NVSDK_NGX_Result nvResult;
        {
            ScopedSkipHeapCapture skipHeapCapture {};

            nvResult = CreateFeature()(InCommandList, NVSDK_NGX_Feature_SuperSampling, InParameters, &_p_dlssHandle);
        }

        if (nvResult != NVSDK_NGX_Result_Success)
        {
            LOG_ERROR("_CreateFeature result: {0:X}", (unsigned int) nvResult);
            _p_dlssHandle = nullptr; // NGX never issued it
            return false;
        }
        else
        {
            LOG_INFO("_CreateFeature result: NVSDK_NGX_Result_Success");
        }
    }
    else
    {
        LOG_ERROR("_CreateFeature is nullptr");
        return false;
    }

    ReadVersion(_custom != nullptr ? _custom->module.filePath : L"");

    if (auto* creation = native::ScaledCreation::Current())
    {
        const auto get =
            _custom ? _custom->module.D3D12_GetCapabilityParameters : NVNGXProxy::D3D12_GetCapabilityParameters();
        const auto destroy = _custom ? _custom->module.D3D12_DestroyParameters : NVNGXProxy::D3D12_DestroyParameters();
        NVSDK_NGX_Parameter* caps = nullptr;
        // An older runtime may not expose dynamic limits. Never assume a different input size will work.
        creation->minWidth = RenderWidth();
        creation->minHeight = RenderHeight();
        if (get && destroy && get(&caps) == NVSDK_NGX_Result_Success && caps)
        {
            std::unique_ptr<NVSDK_NGX_Parameter, PFN_D3D12_DestroyParameters> owned(caps, destroy);
            caps->Set(NVSDK_NGX_Parameter_Width, DisplayWidth());
            caps->Set(NVSDK_NGX_Parameter_Height, DisplayHeight());
            caps->Set(NVSDK_NGX_Parameter_PerfQualityValue, static_cast<int>(PerfQualityValue()));
            using Optimal = NVSDK_NGX_Result(NVSDK_CONV*)(NVSDK_NGX_Parameter*);
            void* callback = nullptr;
            UINT minW = 0, minH = 0, maxW = 0, maxH = 0;
            if (caps->Get(NVSDK_NGX_Parameter_DLSSOptimalSettingsCallback, &callback) == NVSDK_NGX_Result_Success &&
                callback && reinterpret_cast<Optimal>(callback)(caps) == NVSDK_NGX_Result_Success &&
                caps->Get(NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Min_Render_Width, &minW) == NVSDK_NGX_Result_Success &&
                caps->Get(NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Min_Render_Height, &minH) == NVSDK_NGX_Result_Success &&
                caps->Get(NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Max_Render_Width, &maxW) == NVSDK_NGX_Result_Success &&
                caps->Get(NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Max_Render_Height, &maxH) == NVSDK_NGX_Result_Success &&
                minW && minH && maxW && maxH)
            {
                creation->minWidth = minW;
                creation->minHeight = minH;
                creation->maxWidth = maxW;
                creation->maxHeight = maxH;
            }
        }
    }

    SetInit(true);
    return true;
}

bool DLSSFeatureDx12::EvaluateInternal(ID3D12GraphicsCommandList* InCommandList, NVSDK_NGX_Parameter* InParameters)
{
    if (!_moduleLoaded)
    {
        LOG_ERROR("nvngx.dll or _nvngx.dll is not loaded!");
        return false;
    }

    NVSDK_NGX_Result nvResult;

    if (EvaluateFeature() != nullptr)
    {
        ProcessEvaluateParams(InParameters);

        nvResult = EvaluateFeature()(InCommandList, _p_dlssHandle, InParameters, NULL);

        if (nvResult != NVSDK_NGX_Result_Success)
        {
            LOG_ERROR("_EvaluateFeature result: {0:X}", (unsigned int) nvResult);
            return false;
        }
    }
    else
    {
        LOG_ERROR("_EvaluateFeature is nullptr");
        return false;
    }

    _frameCount++;

    return true;
}

void DLSSFeatureDx12::Shutdown(ID3D12Device* InDevice)
{
    // Custom NGX runtimes that were inited (custom\<name>\dlss)
    NVNGXProxy::ShutdownAllCustomDx12(InDevice);

    // Inputs share the same NGX instance, it is shut down once. Skipped on exit like the inputs do
    if (_dlssInitedDx12 && NVNGXProxy::IsDx12Inited() && !State::Instance().isShuttingDown)
    {
        // Same choice as the inputs' shutdown (inputs/NVNGX_DLSS_Dx12.cpp): the device entry point when a device was
        // given and the runtime has it
        unsigned int remaining = 0;

        if (InDevice != nullptr && NVNGXProxy::D3D12_Shutdown1() != nullptr)
            NVNGXProxy::D3D12_Shutdown1()(InDevice, &remaining);
        else if (NVNGXProxy::D3D12_Shutdown() != nullptr)
            NVNGXProxy::D3D12_Shutdown()();
        else if (NVNGXProxy::D3D12_Shutdown1() != nullptr)
            NVNGXProxy::D3D12_Shutdown1()(InDevice, &remaining);

        NVNGXProxy::SetDx12Inited(false);
    }

    DLSSFeature::Shutdown();
}

DLSSFeatureDx12::DLSSFeatureDx12(unsigned int InHandleId, NVSDK_NGX_Parameter* InParameters,
                                 const std::string& customUpscaler)
    : IFeature(InHandleId, InParameters), IFeature_Dx12(InHandleId, InParameters), DLSSFeature(InHandleId, InParameters)
{
    if (!customUpscaler.empty())
    {
        _custom = NVNGXProxy::LoadCustom(customUpscaler, API::DX12);
        _moduleLoaded = _custom != nullptr;

        if (!_moduleLoaded)
            ImGui::InsertNotification(
                { ImGuiToastType::Error, 10000, "Can't load custom upscaler %s", customUpscaler.c_str() });

        return;
    }

    if (NVNGXProxy::NVNGXModule() == nullptr)
    {
        LOG_INFO("nvngx.dll not loaded, now loading");
        NVNGXProxy::InitNVNGX();
    }

    LOG_INFO("binding complete!");
}

DLSSFeatureDx12::~DLSSFeatureDx12()
{
    if (State::Instance().isShuttingDown)
        return;

    if (ReleaseFeature() != nullptr && _p_dlssHandle != nullptr)
        ReleaseFeature()(_p_dlssHandle);
}
