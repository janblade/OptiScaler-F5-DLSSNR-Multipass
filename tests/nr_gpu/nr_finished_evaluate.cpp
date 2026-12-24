#include "pch.h"
#include "../../OptiScaler/dlssnr/DlssNr_FinishedDx11Rules.h"
// Execute the production Finished Picture evaluate branch and Acquire early guards. Only
// the expensive model/copy operations are observers; a paused path must not reach any of them.
static bool paused = false;
static unsigned captures = 0, preSrModels = 0, privateDlss = 0, cancels = 0;
static void Expect(bool value, const char* reason) { if (!value) throw std::runtime_error(reason); }
enum class SwapchainInteropApi { None, Dx11wDx12, VkwDx12 };
enum class API { NotSelected, DX11, DX12, Vulkan };
struct State
{
    ::SwapchainInteropApi swapchainInteropApi = ::SwapchainInteropApi::None;
    ::API api = ::API::NotSelected;
    ::API swapchainApi = ::API::NotSelected;
    uint64_t frameCount = 100;
    static State& Instance() { static State value; return value; }
};
struct Config
{
    struct Setting { bool value_or_default() { return true; } } DlssNrEnabled;
} cfg;
namespace StreamlinePicture { bool PauseEvaluation() { return paused; } }
namespace Late
{
struct Slot {} testSlot;
void Cancel() { ++cancels; }
unsigned says = 0;
void Say(const char*) { ++says; }
D3D12_RESOURCE_STATES lastGuideState = D3D12_RESOURCE_STATE_COMMON;
void Capture(ID3D12GraphicsCommandList*, void*, bool, D3D12_RESOURCE_STATES guideState)
{
    ++captures;
    lastGuideState = guideState;
}
#include "FinishedAcquire.inl"
}
// The production function (dlssnr/DlssNr_FinishedDx11.cpp) with this file's State: the real rule decides
namespace FinishedDx11
{
bool CapturesForD3D12Present(bool withDx12, bool beforeSr)
{
    auto& state = State::Instance();
    return DlssNr::FinishedDx11Rules::CaptureForD3D12Present(state.api == API::DX11, withDx12,
                                                             state.swapchainInteropApi != SwapchainInteropApi::None,
                                                             state.swapchainApi == API::DX12, beforeSr);
}
} // namespace FinishedDx11
namespace Dx11WithDx12 { constexpr D3D12_RESOURCE_STATES SharedGuideRestingState = D3D12_RESOURCE_STATE_COMMON; }
static unsigned captureLogs = 0;
static void LogCaptureForD3D12PresentOnce(ID3D12GraphicsCommandList*, ID3D12CommandQueue*) { ++captureLogs; }
namespace DeferredSr
{
void Cancel() { ++cancels; }
void Before(ID3D12GraphicsCommandList*, void*, uint64_t, uint64_t, void*) { ++preSrModels; ++privateDlss; }
void After(ID3D12GraphicsCommandList*, void*, uint64_t) { ++privateDlss; }
}
struct Clock { uint64_t AtSeam(bool, bool, uint64_t submitted) { return submitted; } } g_nrSeamClock;
static unsigned finishedMode = 1;
static ID3D12CommandQueue* timingQueue = nullptr;
static bool rayReconstruction = false, beforeUpscale = true;
static auto* cmdList = reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(1));
static void* params = reinterpret_cast<void*>(uintptr_t(2));
#include "FinishedEvaluate.inl"
int main() try
{
    for (unsigned mode : {1u, 2u})
        for (bool before : {false, true})
        {
            finishedMode = mode; beforeUpscale = before; paused = true;
            const auto cancelBefore = cancels;
            Evaluate();
            Expect(!captures && !preSrModels && !privateDlss && cancels == cancelBefore + 2,
                   "Unregistered native FG executed capture/NR/private DLSS before Present discarded it");
        }
    Expect(!Late::Acquire(cmdList), "Capture Acquire bypassed unregistered native-FG pause");
    paused = false;
    Expect(Late::Acquire(cmdList) == &Late::testSlot, "Registered/FG-off capture remained paused");
    beforeUpscale = true; finishedMode = 1; Evaluate();
    Expect(captures == 1, "Registered/FG-off Finished Picture stopped capturing");
    Expect(Late::lastGuideState == D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE && !captureLogs,
           "A D3D12 game's guides are no longer captured from the shader-readable state");
    finishedMode = 2; Evaluate();
    Expect(preSrModels == 1 && privateDlss == 1, "Registered/FG-off deferred model path stopped running");
    beforeUpscale = false; Evaluate();
    Expect(privateDlss == 2, "Registered/FG-off deferred after seam stopped running");
    // A D3D11 game's w/Dx12 bridge (a timing queue, D3D11 API): nothing at this seam and no refusal, with and without
    // OptiScaler's frame generation (Dx11wDx12SC): its guides are taken at the D3D11 upscaler entry and NR runs at the
    // present (DLSS on 12 is on parity with native D3D12). A D3D11 game under the Vulkan bridge's value is still refused.
    timingQueue = reinterpret_cast<ID3D12CommandQueue*>(uintptr_t(3));
    State::Instance().api = API::DX11;
    for (unsigned mode : {1u, 2u})
    {
        finishedMode = mode; beforeUpscale = true;
        const auto c = captures, m = preSrModels, s = Late::says, x = cancels;
        Evaluate();
        Expect(captures == c && preSrModels == m && Late::says == s && cancels == x + 2,
               "D3D11 w/Dx12 seam ran NR or refused Finished Picture");
    }
    // The same game presenting through a D3D12 swap chain of its own (no bridge, the last present on D3D12): the w/Dx12
    // evaluate is captured for that present, from the shared textures' resting state; before SR stays as it was
    State::Instance().swapchainApi = API::DX12;
    {
        finishedMode = 1; beforeUpscale = true;
        const auto c = captures, s = Late::says;
        Evaluate();
        Expect(captures == c + 1 && Late::says == s && captureLogs == 1 &&
                   Late::lastGuideState == Dx11WithDx12::SharedGuideRestingState,
               "D3D11 w/Dx12 on the game's own D3D12 swap chain was not captured from the resting state");
        beforeUpscale = false;
        Evaluate();
        Expect(captures == c + 1 && Late::says == s, "D3D11 w/Dx12 on a D3D12 swap chain captured after the upscale");
        finishedMode = 2; beforeUpscale = true;
        const auto m = preSrModels, x = cancels;
        Evaluate();
        Expect(captures == c + 1 && preSrModels == m && Late::says == s && cancels == x + 2,
               "D3D11 w/Dx12 on a D3D12 swap chain ran the model before SR");
    }
    // Still D3D12 under OptiScaler's own bridge (its constructor writes it): the bridge keeps its own path
    State::Instance().swapchainInteropApi = SwapchainInteropApi::Dx11wDx12;
    {
        const auto c = captures, m = preSrModels, s = Late::says;
        Evaluate();
        Expect(captures == c && preSrModels == m && Late::says == s,
               "D3D11 with OptiScaler's frame generation ran NR at the seam or refused Finished Picture");
    }
    State::Instance().swapchainInteropApi = SwapchainInteropApi::VkwDx12;
    { const auto s = Late::says; Evaluate(); Expect(Late::says == s + 1, "D3D11 under another bridge not refused"); }
    // A Vulkan game on the frame generation bridge: its guides are kept before this call and NR runs at the present,
    // so nothing at this seam and no refusal, before and after SR
    State::Instance().api = API::Vulkan;
    for (bool before : {true, false})
    {
        finishedMode = 1; beforeUpscale = before;
        const auto c = captures, m = preSrModels, p = privateDlss, s = Late::says, x = cancels;
        Evaluate();
        Expect(captures == c && preSrModels == m && privateDlss == p && Late::says == s && cancels == x + 2,
               "Vulkan game on the frame generation bridge ran NR at the seam or refused Finished Picture");
    }
    beforeUpscale = true;
    // A Vulkan game's *_12 upscaler without the bridge: still refused (the feature may be on another D3D12 device)
    State::Instance().swapchainInteropApi = SwapchainInteropApi::None;
    { const auto s = Late::says; Evaluate(); Expect(Late::says == s + 1, "Vulkan w/Dx12 bridge not refused"); }
    timingQueue = nullptr;
    std::cout << "PASS: production evaluate and capture gate; unregistered FG has zero NR/private-DLSS/copy calls\n";
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
