#include "pch.h"
#include "ll_antilag2.h"
#include "SleepRecord.h"
#include <nvapi/fakenvapi/log.h>
#include <hooks/Amdxc64_Hooks.h>
#include <low_latency/input/input_common.h>
#include <native/NativeLowLatency.h>
#include <native/SpatialSession.h>
#include <resource_tracking/SpatialPass_Dx11.h>

inline HRESULT AntiLag2::al2_sleep()
{
    const bool enabled = is_enabled();
    const auto interval = minimum_interval_us;
    const unsigned max_fps = interval ? static_cast<unsigned>(std::round(1000000.0f / interval)) : 0;

    HRESULT result = {};

    // Low latency off: the update only reports it, nothing waits
    std::optional<native::lowlatency::SleepRan> ran;

    if (enabled)
        ran.emplace();

    const bool dx12 = dx12_ctx.m_pAntiLagAPI != nullptr;
    if (dx12 || dx11_ctx.m_pAntiLagAPI)
    {
        const auto& state = State::Instance();
        const auto* config = Config::Instance();
        const bool session =
            dx12 ? native::fsr1::SessionActive() && state.swapchainInteropApi == SwapchainInteropApi::None &&
                       state.activeFgInput == FGInput::Upscaler && state.activeFgOutput == FGOutput::FSRFG
                 : SpatialPassDx11::FGPresenter() != nullptr;
        const bool spatial = enabled && session && InputCommon::optiscaler_output(this, dx12 ? API::DX12 : API::DX11) &&
                             config->ReplaceGameFsr1.value_or_default() && config->IsFGEnabled();
        // Use the settled interval per rendered frame, but drop the wait immediately when the user removes the cap.
        const auto software_us =
            spatial && native::lowlatency::OwnsFrameCap() && config->FramerateLimit.value_or_default() > 0.0f ? interval
                                                                                                              : 0u;
        if (!spatial)
            software_blocked = false;
        const unsigned sdk_fps = !spatial || (software_blocked && software_us) ? max_fps : 0u;
        const auto beforeDelay = [&](const HRESULT* change)
        {
            // The SDK caches requests even on failure. No state command is not an acknowledgement.
            if (change)
                sdk_cap_clear = sdk_fps ? E_PENDING : *change;
            if (sdk_cap_clear == S_OK)
                software_blocked = false;
            else if (spatial && !software_blocked)
            {
                software_blocked = true;
                LOG_WARN("FSR1: Anti-Lag 2 SDK cap state uncertain ({:X}); software cap disabled", UINT(sdk_cap_clear));
            }
            if (software_us && !software_blocked && !timer.next_frame_timestamp)
                LOG_INFO("FSR1: Anti-Lag 2 latency, starting software cap at {} us per rendered frame", software_us);
            timer.limit(software_blocked ? 0 : software_us, false); // SleepRan covers both waits.
        };
        result = dx12 ? AMD::AntiLag2DX12::UpdateInternal(&dx12_ctx, enabled, sdk_fps, beforeDelay)
                      : AMD::AntiLag2DX11::UpdateInternal(&dx11_ctx, enabled, sdk_fps, beforeDelay);
    }

    LOG_TRACE_LOWLATENCY("FSR Anti-Lag 2.0 Call Spot: {}",
                         current_call_spot == CallSpot::SimulationStart ? "SimulationStart" : "SleepCall");

    return result;
}

void AntiLag2::set_fg_type(bool interpolated, uint64_t frame_id)
{
    // The Flip Meter output can show several generated frames per game frame, AntiLag 2 only pairs one generated
    // frame with one real one. A present that follows a generated frame is reported as a generated and then a real
    // frame, so every extra frame still comes as a pair (a workaround to make AntiLag 2 work with multi frame
    // generation). FSR-FG's frame types go through unchanged.
    if (State::Instance().activeFgOutput != FGOutput::FlipMeter)
    {
        AMD::AntiLag2DX12::SetFrameGenFrameType(&dx12_ctx, interpolated);
        return;
    }

    const bool afterGenerated = std::exchange(previous_interpolated, interpolated);

    if (afterGenerated || interpolated)
        AMD::AntiLag2DX12::SetFrameGenFrameType(&dx12_ctx, true);

    if (afterGenerated || !interpolated)
        AMD::AntiLag2DX12::SetFrameGenFrameType(&dx12_ctx, false);
}

bool AntiLag2::init(IUnknown* pDevice)
{
    if (!dx12_ctx.m_pAntiLagAPI && !dx11_ctx.m_pAntiLagAPI && pDevice)
    {
        // Specifically for Linux where the amdxc64.dll may not be loaded yet
        {
            std::scoped_lock lock(amdxc64_load_mutex);
            LoadLibraryA("amdxc64.dll");
            amdxc64_load_times++;
        }

        // QueryInterface's reference: kept while the context lives (deinit), one leaked per init before
        HRESULT hr = pDevice->QueryInterface(__uuidof(ID3D12Device), reinterpret_cast<void**>(&dx12_device));
        if (hr == S_OK)
        {
            Amdxc64Hooks::giveGameAl2Proxy = false;
            ScopedSkipVulkanHooks skipVulkanHooks {};
            HRESULT init_return = AMD::AntiLag2DX12::Initialize(&dx12_ctx, dx12_device);
            Amdxc64Hooks::giveGameAl2Proxy = true;
            if (init_return == S_OK)
            {
                LOG_INFO("FSR Anti-Lag 2.0 DX12 initialized");
                return true;
            }
            else
            {
                LOG_INFO("FSR Anti-Lag 2.0 DX12 initialization failed");
                dx12_device->Release();
                dx12_device = nullptr;
            }
        }
        else
        {
            // dxvk + windows, antilag2 dx11 calls vkCreateDevice late and kills the overlay
            ScopedSkipVulkanHooks skipVulkanHooks {};
            HRESULT init_return = AMD::AntiLag2DX11::Initialize(&dx11_ctx);
            if (init_return == S_OK)
            {
                LOG_INFO("FSR Anti-Lag 2.0 DX11 initialized");
                return true;
            }
            else
            {
                LOG_INFO("FSR Anti-Lag 2.0 DX11 initialization failed");
            }
        }
    }
    else
    {
        LOG_WARN("Initialization of FSR Anti-Lag 2.0 was attempted while the context is not null");
    }

    return false;
}

void AntiLag2::deinit()
{
    if (dx12_ctx.m_pAntiLagAPI)
    {
        // WAR for AL2 not deiniting properly when it's enabled
        AMD::AntiLag2DX12::Update(&dx12_ctx, false, 0);

        if (!AMD::AntiLag2DX12::DeInitialize(&dx12_ctx))
            LOG_INFO("FSR Anti-Lag 2.0 DX12 deinitialized");
    }

    if (dx12_device != nullptr)
    {
        dx12_device->Release();
        dx12_device = nullptr;
    }

    if (dx11_ctx.m_pAntiLagAPI && !AMD::AntiLag2DX11::DeInitialize(&dx11_ctx))
        LOG_INFO("FSR Anti-Lag 2.0 DX11 deinitialized");

    // The calls above run in amdxc64: unloaded only after them
    {
        std::scoped_lock lock(amdxc64_load_mutex);

        const auto module = GetModuleHandleA("amdxc64.dll");
        for (uint64_t i = 0; i < amdxc64_load_times; i++)
            FreeLibrary(module);

        amdxc64_load_times = 0;
    }
}

void* AntiLag2::get_tech_context()
{
    if (dx12_ctx.m_pAntiLagAPI)
        return &dx12_ctx;
    else if (dx11_ctx.m_pAntiLagAPI)
        return &dx11_ctx;

    return nullptr;
}

void AntiLag2::get_sleep_status(SleepParams* sleep_params)
{
    sleep_params->low_latency_enabled = is_enabled();
    sleep_params->fullscreen_vrr = true;
    sleep_params->control_panel_vsync_override = false;
}

void AntiLag2::set_sleep_mode(SleepMode* sleep_mode)
{
    // UNUSED:
    // low_latency_boost
    // use_markers_to_optimize

    low_latency_enabled = sleep_mode->low_latency_enabled;
    minimum_interval_us =
        sleep_mode->minimum_interval_us; // don't convert to fps due to fg fps limit fallback using intervals
}

void AntiLag2::sleep(std::optional<uint32_t> frame_id)
{
    last_sleep_framecount = simulation_framecount;

    // Inputs that only sleep (OptiScaler's present markers) never send a simulation start to switch with
    if (simulation_framecount == 0)
        current_call_spot = CallSpot::SleepCall;

    if (current_call_spot == CallSpot::SleepCall)
        al2_sleep();
}

void AntiLag2::set_marker(IUnknown* pDevice, const MarkerParams& marker_params)
{
    switch (marker_params.marker_type)
    {
    case MarkerType::SIMULATION_START:
        simulation_framecount++;

        if (last_sleep_framecount + call_spot_switch_threshold < simulation_framecount)
            current_call_spot = CallSpot::SimulationStart;
        else
            current_call_spot = CallSpot::SleepCall;

        if (current_call_spot == CallSpot::SimulationStart)
            al2_sleep();
        break;

    case MarkerType::PRESENT_START:
        AMD::AntiLag2DX12::MarkEndOfFrameRendering(&dx12_ctx);
        break;
    }
}

void AntiLag2::set_async_marker(IUnknown* pCommandQueue, const MarkerParams& marker_params)
{
    if (marker_params.marker_type == MarkerType::OUT_OF_BAND_PRESENT_START)
    {
        // A present with the previous one's frame id is a generated frame (per output: a function static was shared
        // by every Anti-Lag 2 output made in the session)
        set_fg_type(marker_params.interpolated.value_or(previous_oob_frame_id == marker_params.frame_id),
                    marker_params.frame_id);
        previous_oob_frame_id = marker_params.frame_id;
    }
}
