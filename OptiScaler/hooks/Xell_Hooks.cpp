#include "pch.h"
#include "Xell_Hooks.h"
#include <detours/detours.h>
#include <magic_enum.hpp>
#include <proxies/XeLL_Proxy.h>
#include <low_latency/input/input_common.h>
#include <low_latency/low_latency_tech/SleepRecord.h>
#include <misc/FrameLimit.h>
#include <native/NativeLowLatency.h>

#define HOOK(name)                                                                                                     \
    if (o_##name)                                                                                                      \
    DetourAttach(&(PVOID&) o_##name, hk##name)

bool XellHooks::Hook()
{
    if (!XeLLProxy::InitXeLL())
        return false;

    if (o_xellDestroyContext)
    {
        // spdlog::info("Already hooked");
        return true;
    }

    o_xellDestroyContext = XeLLProxy::DestroyContext();
    o_xellSetSleepMode = XeLLProxy::SetSleepMode();
    o_xellGetSleepMode = XeLLProxy::GetSleepMode();
    o_xellSleep = XeLLProxy::Sleep();
    o_xellAddMarkerData = XeLLProxy::AddMarkerData();
    o_xellGetVersion = XeLLProxy::GetVersion();
    o_xellSetLoggingCallback = XeLLProxy::SetLoggingCallback();
    o_xellD3D12CreateContext = XeLLProxy::D3D12CreateContext();

    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());

    HOOK(xellDestroyContext);
    HOOK(xellSetSleepMode);
    HOOK(xellGetSleepMode);
    HOOK(xellSleep);
    HOOK(xellAddMarkerData);
    HOOK(xellGetVersion);
    HOOK(xellSetLoggingCallback);
    HOOK(xellD3D12CreateContext);

    DetourTransactionCommit();

    return true;
}

void XellHooks::setOurContext(xell_context_handle_t context) { ourContext = context; }

void XellHooks::blockExternalContexts(bool state) { blockExternal = state; }

// Use context to determine blocking, otherwise just block calls from exe
bool XellHooks::shouldBlock(xell_context_handle_t context)
{
    if (context && ourContext != context && gamesContext != context)
        gamesContext = context;

    if (!blockExternal)
        return false;

    if (context)
        return ourContext != context;
    else
        return GetModuleHandle(nullptr) == Util::GetCallerModule(_ReturnAddress());
}

bool XellHooks::canLimit() { return gamesContextCanLimitFps; }

// only DX12
bool XellHooks::update()
{
    if (!o_xellGetSleepMode || !o_xellSetSleepMode || blockExternal || gamesContext == nullptr)
    {
        gamesContextLowersLatency.store(false, std::memory_order_relaxed);
        return false;
    }

    xell_sleep_params_t currentParams {};
    o_xellGetSleepMode(gamesContext, &currentParams);
    gamesContextLowersLatency.store(currentParams.bLowLatencyMode != 0, std::memory_order_relaxed);

    if (!currentParams.bLowLatencyMode)
        return false;

    gamesContextCanLimitFps = true;

    // The game's XeLL counts shown frames when Intel's XeFG reports its generated frames to it; an XeFG library that
    // does not (xefg_cuda) leaves it counting the game's own, so the cap goes in per rendered frame (XL23)
    // (f5low above XeLL's 3 generated frames tells it 3, XL26: it counts 4 per rendered frame then)
    const float fpsLimit =
        native::lowlatency::XellCapFps(FrameLimit::CapFps(), native::lowlatency::XefgShownPerRendered(),
                                       native::lowlatency::XellCountsShown(), native::lowlatency::XellCountShort());

    static float lastFpslimit = 0.0f;
    if (lastFpslimit == fpsLimit)
        return false;
    lastFpslimit = fpsLimit;
    if (lastFpslimit <= 0.0f)
        currentParams.minimumIntervalUs = 0u;
    else
        currentParams.minimumIntervalUs = static_cast<uint32_t>(std::round(1'000'000 / lastFpslimit));

    return o_xellSetSleepMode(gamesContext, &currentParams) == XELL_RESULT_SUCCESS;
}

xell_result_t XellHooks::hkxellDestroyContext(xell_context_handle_t context)
{
    if (gamesContext == context)
        gamesContext = nullptr;

    if (shouldBlock(context))
        return XELL_RESULT_SUCCESS;
    // spdlog::info("xellDestroyContext");
    return o_xellDestroyContext(context);
}
xell_result_t XellHooks::hkxellSetSleepMode(xell_context_handle_t context, const xell_sleep_params_t* param)
{
    if (shouldBlock(context))
        return XELL_RESULT_SUCCESS;
    // spdlog::info("xellSetSleepMode");
    return o_xellSetSleepMode(context, param);
}
xell_result_t XellHooks::hkxellGetSleepMode(xell_context_handle_t context, xell_sleep_params_t* param)
{
    if (shouldBlock(context))
        return XELL_RESULT_SUCCESS;
    // spdlog::info("xellGetSleepMode");
    return o_xellGetSleepMode(context, param);
}
xell_result_t XellHooks::hkxellSleep(xell_context_handle_t context, uint32_t frame_id)
{
    if (shouldBlock(context))
        return XELL_RESULT_SUCCESS;
    // spdlog::info("xellSleep: {}", frame_id);

    // The game's own sleep lowers latency as ours would: the "Low latency is off" notice must see it. Ours notes its
    // own (ll_xell.cpp).
    if (context != ourContext && gamesContextLowersLatency.load(std::memory_order_relaxed))
    {
        native::lowlatency::SleepRan ran;
        return o_xellSleep(context, frame_id);
    }

    return o_xellSleep(context, frame_id);
}
xell_result_t XellHooks::hkxellAddMarkerData(xell_context_handle_t context, uint32_t frame_id,
                                             xell_latency_marker_type_t marker)
{
    if (shouldBlock(context))
        return XELL_RESULT_SUCCESS;
    // spdlog::info("xellAddMarkerData {}: {}", magic_enum::enum_name(marker), frame_id);

    // XeFG marks each batch of generated and real frames in its XeLL context (out of band render submit start/end):
    // InputCommon follows them to report XeFG's presents to a Reflex or Anti-Lag 2 output next to it
    if ((uint32_t) marker == 80860000 || (uint32_t) marker == 80860001)
        InputCommon::xefg_marker(context, frame_id, (uint32_t) marker);

    return o_xellAddMarkerData(context, frame_id, marker);
}
xell_result_t XellHooks::hkxellGetVersion(xell_version_t* pVersion)
{
    if (shouldBlock(nullptr))
        return XELL_RESULT_SUCCESS;
    // spdlog::info("xellGetVersion");
    return o_xellGetVersion(pVersion);
}
xell_result_t XellHooks::hkxellSetLoggingCallback(xell_context_handle_t hContext, xell_logging_level_t loggingLevel,
                                                  xell_app_log_callback_t loggingCallback)
{
    if (shouldBlock(nullptr))
        return XELL_RESULT_SUCCESS;
    // spdlog::info("xellSetLoggingCallback");
    return o_xellSetLoggingCallback(hContext, loggingLevel, loggingCallback);
}
xell_result_t XellHooks::hkxellD3D12CreateContext(ID3D12Device* device, xell_context_handle_t* out_context)
{
    if (shouldBlock(nullptr))
        return XELL_RESULT_SUCCESS;
    // spdlog::info("xellD3D12CreateContext");
    return o_xellD3D12CreateContext(device, out_context);
}
