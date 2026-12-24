#include "pch.h"
// Exercise the production hook wrappers with two fake plugins and real DXGI queue metadata.
#include <windows.h>
#include <dxgi1_4.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <cstring>
#include <atomic>
#include <new>
#include <cstdio>
#include <stdexcept>
#include "../../OptiScaler/dlssnr/DlssNr_StreamlinePicture.h"
#include "../../OptiScaler/framegen/dlssg/DlssgTelemetry.h"
#include "../../OptiScaler/shaders/dlssnr/DlssNr_FinishedReady.h"
using Microsoft::WRL::ComPtr;
static void Check(HRESULT hr)
{
    if (FAILED(hr))
        throw std::runtime_error("D3D call failed");
}
static void Expect(bool ok, const char* why)
{
    if (!ok)
        throw std::runtime_error(why);
}
struct Setting
{
    bool value = true;
    bool value_or_default() const { return value; }
};
struct Config
{
    Setting DlssNrEnabled, DlssNrFinishedPicture;
    static Config* Instance()
    {
        static Config cfg;
        return &cfg;
    }
};
enum class GameQuirk
{
    Kcd2NrBeforeFg
};
enum class FGNvngxReplacement
{
    None,
    Other
};
struct Quirks
{
    bool enabled = false;
    bool operator[](GameQuirk) const { return enabled; }
};
namespace sl
{
enum class DLSSGMode
{
    eOff,
    eOn,
    eAuto,
    eDynamic
};
}
enum class FGInput { Other, DLSSG, NvngxFG };
enum class FGOutput { Other, DLSSG };
struct FakeFg { bool active = true, paused = false; bool IsActive() { return active; } bool IsPaused() { return paused; } };
struct State
{
    struct Version { unsigned major = 2; } streamlineVersion;
    FakeFg* currentFG = nullptr;
    FGInput activeFgInput = FGInput::Other;
    FGOutput activeFgOutput = FGOutput::Other;
    uint64_t frameCount = 100, dlssgLastEvaluateFrame = UINT64_MAX;
    sl::DLSSGMode dlssgLastSetMode = sl::DLSSGMode::eOff;
    bool isShuttingDown = false;
    Quirks gameQuirks;
    FGNvngxReplacement activeFgNvngx = FGNvngxReplacement::None;
    static State& Instance()
    {
        static State state;
        return state;
    }
};
namespace Util
{
bool CheckForRealObject(const char*, IUnknown*, IUnknown**) { return false; }
} // namespace Util
#define LOG_INFO(...) ((void) 0)
static ID3D12Resource* expectedPicture;
static ID3D12CommandQueue* expectedQueue;
static unsigned edits = 0, passthroughEdits = 0;
static bool expectPq = false;
// DlssNrFeature_Dx12.h's private-data key; avoid pulling NGX/application headers into the harness.
static constexpr GUID colorSpaceKey = {
    0x34a31e7b, 0x84c5, 0x44ef, { 0xa7, 0x4d, 0x6b, 0xd3, 0x60, 0x8c, 0xe5, 0x22 }
};
static unsigned appBoundaries = 0;
static std::string lastUnavailable;
namespace DlssNr
{
uint64_t BeginStreamlinePicture() { return 1; }
void EndStreamlinePicture(uint64_t snapshot, const char* unavailable)
{
    Expect(snapshot == 1, "App capture snapshot was not carried through the wrapper");
    ++appBoundaries;
    lastUnavailable = unavailable ? unavailable : "";
}
void ApplyToStreamlinePicture(IDXGISwapChain* swapchain, ID3D12Resource* picture, ID3D12CommandQueue* queue, uint64_t snapshot)
{
    Expect(snapshot == 1, "App composition did not receive the frozen capture boundary");
    Expect(picture == expectedPicture, "Mixed local and game plugin buffers");
    Expect(queue == expectedQueue, "Used the presentation queue instead of the render queue");
    if (expectPq)
    {
        DXGI_COLOR_SPACE_TYPE space {};
        UINT size = sizeof(space);
        Check(swapchain->GetPrivateData(colorSpaceKey, &size, &space));
        Expect(space == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020, "Lost PQ metadata at handoff");
        Expect(picture->GetDesc().Format == DXGI_FORMAT_R10G10B10A2_UNORM, "Lost 10-bit application buffer");
    }
    ++edits;
}
void ApplyToStreamlinePassthrough(IDXGISwapChain*, ID3D12CommandQueue* queue, uint64_t snapshot)
{
    Expect(snapshot == 1, "FG-off composition did not receive the frozen capture boundary");
    Expect(queue == expectedQueue, "Passthrough used the asynchronous presentation queue");
    ++edits;
    ++passthroughEdits;
}
} // namespace DlssNr
// The runner copies the production body unchanged, replacing only application includes with these seams.
#include "StreamlinePicture.cpp"
#include "FinishedPluginLookup.inl"

template <unsigned Runtime> struct Plugin
{
    inline static ComPtr<IDXGISwapChain1> chain;
    inline static ComPtr<ID3D12Resource> picture;
    inline static unsigned calls = 0, expectedEdits = 0;
    inline static bool handled = true, bufferHandled = true;
    static UINT Index(IDXGISwapChain*, bool& skip)
    {
        skip = handled;
        return Runtime;
    }
    static HRESULT Buffer(IDXGISwapChain*, UINT index, REFIID iid, void** output, bool& skip)
    {
        Expect(index == Runtime, "Called another plugin's index hook");
        skip = handled && bufferHandled;
        return picture->QueryInterface(iid, output);
    }
    static HRESULT Present(IDXGISwapChain*, UINT, UINT, bool&)
    {
        Expect(edits == expectedEdits, "NR did not run before FG consumed the picture");
        ++calls;
        return S_OK;
    }
    static HRESULT Present1(IDXGISwapChain* sc, UINT interval, UINT flags, const DXGI_PRESENT_PARAMETERS*, bool& skip)
    {
        return Present(sc, interval, flags, skip);
    }
    static HRESULT Create(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain** out, bool& skip)
    {
        skip = handled;
        return chain.CopyTo(out);
    }
    static HRESULT CreateHwnd(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                              const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1** out, bool& skip)
    {
        skip = handled;
        return chain.CopyTo(out);
    }
    static void* Get(const char* name)
    {
        if (!strcmp(name, "slHookPresent"))
            return &Present;
        if (!strcmp(name, "slHookPresent1"))
            return &Present1;
        if (!strcmp(name, "slHookCreateSwapChain"))
            return &Create;
        if (!strcmp(name, "slHookCreateSwapChainForHwnd"))
            return &CreateHwnd;
        if (!strcmp(name, "slHookGetCurrentBackBufferIndex"))
            return &Index;
        if (!strcmp(name, "slHookGetBuffer"))
            return &Buffer;
        return nullptr;
    }
};
static void* MissingBuffer(const char* name)
{
    return std::strcmp(name, "slHookGetBuffer") == 0 ? nullptr : Plugin<0>::Get(name);
}
static void* MissingPresent1(const char* name)
{
    return std::strcmp(name, "slHookPresent1") == 0 ? nullptr : Plugin<0>::Get(name);
}

int main()
try
{
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D12Device> device;
    Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    Check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
    Check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC q {};
    Check(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)));
    expectedQueue = queue.Get();
    DXGI_SWAP_CHAIN_DESC1 desc {};
    desc.Width = desc.Height = 8;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferCount = 2;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    Check(factory->CreateSwapChainForComposition(queue.Get(), &desc, nullptr, &Plugin<0>::chain));
    desc.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
    Check(factory->CreateSwapChainForComposition(queue.Get(), &desc, nullptr, &Plugin<1>::chain));
    Check(Plugin<0>::chain->GetBuffer(0, IID_PPV_ARGS(&Plugin<0>::picture)));
    Check(Plugin<1>::chain->GetBuffer(1, IID_PPV_ARGS(&Plugin<1>::picture)));

    using namespace DlssNr::StreamlinePicture;
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOn;
    Expect(PauseEvaluation(), "Unregistered native FG did not pause expensive evaluate");
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOff;
    Expect(!Wrap(nullptr, Plugin<0>::Get) && !Wrap("slHookPresent", nullptr), "Accepted incomplete hook lookup");
    Expect(!Wrap("slHookPresent", MissingBuffer) && !Wrap("slHookPresent", MissingPresent1),
           "Wrapped an incompatible plugin missing required exports");
    Expect(!Wrap("slUnrelatedFunction", Plugin<0>::Get), "Wrapped an unrelated plugin function");
    for (unsigned major : { 0u, 1u, 3u })
    {
        State::Instance().streamlineVersion.major = major;
        Expect(!Wrap("slHookPresent", Plugin<0>::Get), "Assumed an unknown before-hook ABI");
        Expect(FinishedPicturePluginFunction("slHookPresent", Plugin<0>::Get, false) == &Plugin<0>::Present,
               "Streamline_Hooks fallback lost the original export for an unsupported ABI");
    }
    State::Instance().streamlineVersion.major = 2;
    State::Instance().activeFgNvngx = FGNvngxReplacement::Other;
    Expect(FinishedPicturePluginFunction("slHookPresent", Plugin<0>::Get, false) == &Plugin<0>::Present,
           "Native handoff remained enabled for replacement FG");
    // FG Input NvngxFG: only the model is replaced, the game's plugin still owns the chain.
    State::Instance().activeFgInput = FGInput::NvngxFG;
    Expect(FinishedPicturePluginFunction("slHookPresent", Plugin<0>::Get, false) != &Plugin<0>::Present,
           "The game's plugin lost the handoff because its model is replaced");
    State::Instance().streamlineVersion.major = 1;
    Expect(!Wrap("slHookPresent", Plugin<0>::Get), "Assumed an unknown before-hook ABI with a replaced model");
    State::Instance().streamlineVersion.major = 2;
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOn;
    // The game's own frame generation is on and nothing is registered (SL1, missing exports, a chain made some other
    // way): the conservative pause, same as without a replacement.
    Expect(NativeFgRunning() && PauseEvaluation(), "A replaced model without a handoff kept the display buffers in use");
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOff;
    Expect(!NativeFgRunning() && !PauseEvaluation(), "A replaced model with game FG off left the ordinary route");
    State::Instance().activeFgInput = FGInput::Other;
    State::Instance().activeFgNvngx = FGNvngxReplacement::None;
    Expect(FinishedPicturePluginFunction("slHookPresent", MissingBuffer, false) == &Plugin<0>::Present,
           "Missing required buffer export did not fall back at the production lookup");
    Expect(!FinishedPicturePluginFunction("slHookPresent", nullptr, false), "Called a null original lookup");
    Expect(!Wrap("slHookPresent", Plugin<1>::Get, true), "Local wrapping enabled without KCD2 quirk");
    State::Instance().gameQuirks.enabled = true;
    State::Instance().activeFgNvngx = FGNvngxReplacement::Other;
    Expect(!Wrap("slHookPresent", Plugin<1>::Get, true), "Local wrapping enabled for replacement FG");
    State::Instance().activeFgNvngx = FGNvngxReplacement::None;
    Expect(!Wrap("slHookCreateSwapChain", Plugin<0>::Get), "Native legacy path changed outside KCD2");
    auto nativePresent = reinterpret_cast<decltype(&Plugin<0>::Present)>(
        FinishedPicturePluginFunction("slHookPresent", Plugin<0>::Get, false));
    auto localPresent = reinterpret_cast<decltype(&Plugin<1>::Present1)>(Wrap("slHookPresent1", Plugin<1>::Get, true));
    auto localPresentLegacy =
        reinterpret_cast<decltype(&Plugin<1>::Present)>(Wrap("slHookPresent", Plugin<1>::Get, true));
    auto nativeCreate =
        reinterpret_cast<decltype(&Plugin<0>::CreateHwnd)>(Wrap("slHookCreateSwapChainForHwnd", Plugin<0>::Get));
    auto localCreate =
        reinterpret_cast<decltype(&Plugin<1>::Create)>(Wrap("slHookCreateSwapChain", Plugin<1>::Get, true));
    Expect(nativePresent && localPresent && localPresentLegacy && nativeCreate && localCreate,
           "Missing presentation/creation wrapper");
    bool skip = false;
    ComPtr<IDXGISwapChain1> declinedChain;
    Plugin<0>::handled = false;
    Check(nativeCreate(nullptr, queue.Get(), nullptr, nullptr, nullptr, nullptr, &declinedChain, skip));
    Expect(!RenderQueue(declinedChain.Get()), "Registered a creation hook the plugin declined");
    declinedChain.Reset();
    Plugin<0>::handled = true;
    skip = false;
    ComPtr<IDXGISwapChain1> nativeChain;
    Check(nativeCreate(nullptr, queue.Get(), nullptr, nullptr, nullptr, nullptr, &nativeChain, skip));
    ComPtr<IDXGISwapChain> localChain;
    skip = false;
    Check(localCreate(nullptr, queue.Get(), nullptr, &localChain, skip));
    Expect(RenderQueue(nativeChain.Get()).Get() == queue.Get(), "Hwnd create lost the render queue");
    Expect(RenderQueue(localChain.Get(), true).Get() == queue.Get(), "Legacy create lost the render queue");
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOn;
    Expect(!PauseEvaluation(), "Registered app handoff remained paused at evaluate");
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOff;
    Expect(!RenderQueue(localChain.Get()) && !RenderQueue(nativeChain.Get(), true),
           "Native/local queue registration mixed runtime ownership");
    State::Instance().streamlineVersion.major = 1;
    Expect(!Owns(nativeChain.Get()) && Owns(localChain.Get()), "Runtime ABI change reused the wrong registration");
    State::Instance().streamlineVersion.major = 2;
    const auto pq = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    Check(localChain->SetPrivateData(colorSpaceKey, sizeof(pq), &pq));
    // Finished Picture uses the app-frame handoff by default, including when FG starts off.
    skip = false;
    expectedPicture = Plugin<0>::picture.Get();
    Plugin<0>::expectedEdits = edits + 1;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    Expect(edits == 1, "Default Finished Picture did not use the pre-FG handoff");
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOn;
    State::Instance().dlssgLastEvaluateFrame = State::Instance().frameCount;
    for (unsigned frame = 0; frame < 6; ++frame)
    {
        expectPq = false;
        skip = false;
        expectedPicture = Plugin<0>::picture.Get();
        Plugin<0>::expectedEdits = edits + 1;
        Check(nativePresent(nativeChain.Get(), 0, 0, skip));
        expectPq = true;
        skip = false;
        expectedPicture = Plugin<1>::picture.Get();
        Plugin<1>::expectedEdits = edits + 1;
        if (frame % 2)
            Check(localPresent(localChain.Get(), 0, 0, nullptr, skip));
        else
            Check(localPresentLegacy(localChain.Get(), 0, 0, skip));
    }
    Plugin<1>::expectedEdits = edits;
    skip = false;
    Check(localPresent(localChain.Get(), 0, DXGI_PRESENT_TEST, nullptr, skip));
    skip = true;
    Check(localPresent(localChain.Get(), 0, 0, nullptr, skip));
    skip = false;
    Config::Instance()->DlssNrEnabled.value = false;
    Check(localPresent(localChain.Get(), 0, 0, nullptr, skip));
    Config::Instance()->DlssNrEnabled.value = true;
    Config::Instance()->DlssNrFinishedPicture.value = false;
    Check(localPresent(localChain.Get(), 0, 0, nullptr, skip));
    Config::Instance()->DlssNrFinishedPicture.value = true;
    Plugin<1>::handled = false;
    Check(localPresent(localChain.Get(), 0, 0, nullptr, skip));
    Plugin<1>::handled = true;
    State::Instance().isShuttingDown = true;
    Check(localPresent(localChain.Get(), 0, 0, nullptr, skip));
    State::Instance().isShuttingDown = false;
    Config::Instance()->DlssNrEnabled.value = false;
    Plugin<0>::expectedEdits = edits;
    skip = false;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    Expect(Plugin<0>::calls == 8 && Plugin<1>::calls == 12, "Lost or duplicated an original present");
    // A registered chain must recover when FG stops and the plugin declines its app buffers.
    // The successful Off setting takes precedence over a recent evaluate from the last FG frame.
    Config::Instance()->DlssNrEnabled.value = true;
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOff;
    DlssgTelemetry::RecordSetOptions(1, 1, false, 0);
    Plugin<0>::handled = false;
    Plugin<0>::expectedEdits = edits + 1;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    Expect(passthroughEdits == 1, "FG Off left NR blocked by stale registration");
    Expect(RenderQueue(nativeChain.Get()).Get() == queue.Get(), "FG Off discarded render-queue registration");
    // Auto/Dynamic may not hand over a buffer. Report that skip instead of stale success.
    for (auto mode : { sl::DLSSGMode::eAuto, sl::DLSSGMode::eDynamic })
    {
        State::Instance().dlssgLastSetMode = mode;
        Plugin<0>::expectedEdits = edits;
        const auto before = appBoundaries;
        Check(nativePresent(nativeChain.Get(), 0, 0, skip));
        Expect(appBoundaries == before + 1 && lastUnavailable.find("Waiting for Streamline") != std::string::npos,
               "Declined Auto/Dynamic app frame did not expire guides/report a skip");
    }
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOff;
    // Start without any FG options/evaluates, as some games load the plugin but leave FG unused.
    DlssgTelemetry::g_counts.optionsSeen.store(false);
    State::Instance().dlssgLastEvaluateFrame = UINT64_MAX;
    Plugin<0>::expectedEdits = edits + 1;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    Expect(passthroughEdits == 2, "NR did not run when FG had never been enabled");
    // Off/On cycles, native and local runtimes. A missing buffer while FG is On must not touch a
    // generated display buffer. Successful app handoff must never also invoke passthrough.
    constexpr unsigned toggleCycles = 64;
    for (unsigned cycle = 0; cycle < toggleCycles; ++cycle)
    {
        State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOn;
        DlssgTelemetry::RecordSetOptions(1, 1, true, 0);
        Plugin<0>::expectedEdits = edits;
        Check(nativePresent(nativeChain.Get(), 0, 0, skip));
        Plugin<0>::handled = true;
        expectPq = false;
        expectedPicture = Plugin<0>::picture.Get();
        Plugin<0>::expectedEdits = edits + 1;
        Check(nativePresent(nativeChain.Get(), 0, 0, skip));
        Expect(passthroughEdits == 2 + cycle, "App handoff or running FG also invoked passthrough");
        Config::Instance()->DlssNrEnabled.value = false;
        Plugin<0>::expectedEdits = edits;
        Check(nativePresent(nativeChain.Get(), 0, 0, skip));
        Config::Instance()->DlssNrEnabled.value = true;
        Plugin<0>::expectedEdits = edits + 1;
        Check(nativePresent(nativeChain.Get(), 0, 0, skip));
        State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOff;
        DlssgTelemetry::RecordSetOptions(1, 1, false, 0);
        Plugin<1>::handled = false;
        Plugin<1>::expectedEdits = edits + 1;
        Check(localPresent(localChain.Get(), 0, 0, nullptr, skip));
        Expect(passthroughEdits == 3 + cycle, "Local FG Off did not recover NR");
        Plugin<1>::handled = true;
        expectPq = true;
        expectedPicture = Plugin<1>::picture.Get();
        Plugin<1>::expectedEdits = edits + 1;
        Check(localPresent(localChain.Get(), 0, 0, nullptr, skip));
        Expect(passthroughEdits == 3 + cycle, "FG Off with a valid app buffer ran NR twice");
        Plugin<0>::handled = false;
    }
    // Do not infer Off from a failed options call or a still-recent evaluate without options.
    DlssgTelemetry::RecordSetOptions(1, 1, false, 1);
    Plugin<0>::expectedEdits = edits;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    DlssgTelemetry::g_counts.optionsSeen.store(false);
    State::Instance().dlssgLastEvaluateFrame = State::Instance().frameCount;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    DlssgTelemetry::RecordSetOptions(1, 1, false, 0);
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOn;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOff;
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOn;
    Expect(NativeFgRunning(), "Running native FG was not detected");
    FakeFg replacement;
    State::Instance().currentFG = &replacement;
    Expect(!NativeFgRunning(), "Paused OptiScaler's own FG");
    State::Instance().currentFG = nullptr;
    State::Instance().activeFgInput = FGInput::DLSSG;
    Expect(!NativeFgRunning(), "Paused managed DLSS-G input");
    State::Instance().activeFgInput = FGInput::Other;
    State::Instance().activeFgOutput = FGOutput::DLSSG;
    Expect(!NativeFgRunning(), "Paused managed DLSS-G output");
    State::Instance().activeFgOutput = FGOutput::Other;
    State::Instance().activeFgNvngx = FGNvngxReplacement::Other;
    Expect(!NativeFgRunning(), "Misidentified nvngx replacement as native DLSS-G");
    Expect(!Owns(nativeChain.Get()), "Replacement FG with another FG Input took over the game's chain");
    // The same registered chain with only the model replaced: owned, its display buffers are left alone, NR goes on.
    State::Instance().activeFgInput = FGInput::NvngxFG;
    Expect(Owns(nativeChain.Get()) && !Owns(localChain.Get()), "Replaced model lost the game's chain or took the local one");
    Expect(NativeFgRunning() && !PauseEvaluation(), "Replaced model: display buffers stayed in use or NR paused");
    Plugin<0>::handled = Plugin<0>::bufferHandled = true;
    expectPq = false;
    expectedPicture = Plugin<0>::picture.Get();
    Plugin<0>::expectedEdits = edits + 1;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    Expect(passthroughEdits == 2 + toggleCycles, "Replaced model used the display buffer instead of the app picture");
    State::Instance().activeFgInput = FGInput::Other;
    State::Instance().activeFgNvngx = FGNvngxReplacement::None;
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOff;
    // Some plugins handle the index but decline GetBuffer after FG is disabled.
    Plugin<0>::handled = true;
    Plugin<0>::bufferHandled = false;
    Plugin<0>::expectedEdits = edits + 1;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    Expect(passthroughEdits == 3 + toggleCycles, "Declined GetBuffer did not recover NR");
    // A missing queue must leave the ordinary lower route alone, never compose before Present.
    Check(nativeChain->SetPrivateDataInterface(renderQueueKey, nullptr));
    Plugin<0>::expectedEdits = edits;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    Expect(passthroughEdits == 3 + toggleCycles, "Passthrough ran without a registered render queue");
    Check(nativeChain->SetPrivateDataInterface(renderQueueKey, queue.Get()));
    Plugin<0>::handled = false;
    // Test/skip/disabled/shutdown guards apply to passthrough too.
    Check(nativePresent(nativeChain.Get(), 0, DXGI_PRESENT_TEST, skip));
    skip = true;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    skip = false;
    Config::Instance()->DlssNrEnabled.value = false;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    Config::Instance()->DlssNrEnabled.value = true;
    Config::Instance()->DlssNrFinishedPicture.value = false;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    Config::Instance()->DlssNrFinishedPicture.value = true;
    State::Instance().isShuttingDown = true;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    State::Instance().isShuttingDown = false;
    Config::Instance()->DlssNrEnabled.value = false;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    Expect(passthroughEdits == 3 + toggleCycles, "A passthrough guard allowed an extra edit");
    // Real DXGI resize/reacquire with registration retained. No app-buffer pointer may be cached.
    Config::Instance()->DlssNrEnabled.value = true;
    Plugin<0>::handled = Plugin<0>::bufferHandled = true;
    Plugin<1>::handled = Plugin<1>::bufferHandled = true;
    Plugin<0>::picture.Reset();
    Plugin<1>::picture.Reset();
    Check(nativeChain->ResizeBuffers(2, 16, 12, DXGI_FORMAT_UNKNOWN, 0));
    Check(localChain->ResizeBuffers(2, 16, 12, DXGI_FORMAT_UNKNOWN, 0));
    Check(nativeChain->GetBuffer(0, IID_PPV_ARGS(&Plugin<0>::picture)));
    Check(localChain->GetBuffer(1, IID_PPV_ARGS(&Plugin<1>::picture)));
    Expect(RenderQueue(nativeChain.Get()).Get() == queue.Get() && RenderQueue(localChain.Get(), true).Get() == queue.Get(),
           "Resize lost application render-queue registration");
    expectPq = false;
    expectedPicture = Plugin<0>::picture.Get();
    Plugin<0>::expectedEdits = edits + 1;
    Check(nativePresent(nativeChain.Get(), 0, 0, skip));
    expectPq = true;
    expectedPicture = Plugin<1>::picture.Get();
    Plugin<1>::expectedEdits = edits + 1;
    Check(localPresent(localChain.Get(), 0, 0, nullptr, skip));
    Expect(Plugin<0>::picture->GetDesc().Width == 16 && Plugin<1>::picture->GetDesc().Height == 12,
           "Resize used stale app buffers");
    Expect(passthroughEdits == 3 + toggleCycles, "Resize duplicated composition via passthrough");
    // Registration is lifetime-bound to the chain, not a forever-set global flag.
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOn;
    State::Instance().streamlineVersion.major = 1;
    State::Instance().gameQuirks.enabled = false;
    Expect(PauseEvaluation(), "Unsupported runtime kept evaluate available via stale registrations");
    State::Instance().streamlineVersion.major = 2;
    // Re-registering the same chain replaces its token without leaking a count.
    skip = false;
    ComPtr<IDXGISwapChain1> sameNative;
    Check(nativeCreate(nullptr, queue.Get(), nullptr, nullptr, nullptr, nullptr, &sameNative, skip));
    sameNative.Reset();
    Expect(registrations[0].load() == 1, "Re-registration leaked an availability count");
    Plugin<0>::picture.Reset();
    Plugin<0>::chain.Reset();
    nativeChain.Reset();
    Expect(PauseEvaluation() && registrations[0].load() == 0, "Destroyed swapchain left evaluate enabled");
    State::Instance().gameQuirks.enabled = true;
    Expect(!PauseEvaluation(), "Independent live local registration was lost");
    Plugin<1>::picture.Reset(); Plugin<1>::chain.Reset(); localChain.Reset();
    Expect(PauseEvaluation() && registrations[1].load() == 0, "Destroyed local chain leaked availability");
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOff;
    DlssgTelemetry::RecordSetOptions(1, 1, false, 0);
    Expect(!PauseEvaluation(), "FG Off did not resume evaluate without registration");
    // Replaced model behind the game's DLSS-G (FG Input NvngxFG): registration through the create hook while the
    // replacement is already active, release of that chain, and FG Off pass-through.
    State::Instance().activeFgNvngx = FGNvngxReplacement::Other;
    State::Instance().activeFgInput = FGInput::NvngxFG;
    auto replacedCreate = reinterpret_cast<decltype(&Plugin<0>::CreateHwnd)>(
        Wrap("slHookCreateSwapChainForHwnd", Plugin<0>::Get));
    auto replacedPresent = reinterpret_cast<decltype(&Plugin<0>::Present)>(Wrap("slHookPresent", Plugin<0>::Get));
    Expect(replacedCreate && replacedPresent, "No wrappers for a replaced model");
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOn;
    Expect(PauseEvaluation(), "Replaced model, game FG on, nothing registered did not pause");
    Check(factory->CreateSwapChainForComposition(queue.Get(), &desc, nullptr, &Plugin<0>::chain));
    Plugin<0>::handled = true;
    skip = false;
    ComPtr<IDXGISwapChain1> replacedChain;
    Check(replacedCreate(nullptr, queue.Get(), nullptr, nullptr, nullptr, nullptr, &replacedChain, skip));
    Expect(registrations[0].load() == 1 && Owns(replacedChain.Get()), "Create hook did not register a replaced model's chain");
    Expect(NativeFgRunning() && !PauseEvaluation(), "Registered replaced model still paused or used display buffers");
    // Hudless is dropped only while NR and Finished Picture both run on the registered application picture.
    Expect(NrOnGameApplicationPicture(), "Hudless kept for NR on a registered application picture");
    Config::Instance()->DlssNrEnabled.value = false;
    Expect(!NrOnGameApplicationPicture(), "Hudless dropped with NR off");
    Config::Instance()->DlssNrEnabled.value = true;
    Config::Instance()->DlssNrFinishedPicture.value = false;
    Expect(!NrOnGameApplicationPicture(), "Hudless dropped with Finished Picture off");
    Config::Instance()->DlssNrFinishedPicture.value = true;
    State::Instance().activeFgInput = FGInput::Other;
    Expect(!NrOnGameApplicationPicture(), "Hudless dropped for a replacement that serves OptiScaler's own FG");
    State::Instance().activeFgInput = FGInput::NvngxFG;
    replacedChain.Reset();
    Plugin<0>::chain.Reset();
    Expect(registrations[0].load() == 0 && PauseEvaluation(), "Released replaced-model chain kept evaluate enabled");
    Expect(!NrOnGameApplicationPicture(), "Hudless dropped without a registered chain");
    // Game FG off on a registered replaced-model chain: NR goes on through the pass-through edit, no pause.
    Check(factory->CreateSwapChainForComposition(queue.Get(), &desc, nullptr, &Plugin<0>::chain));
    skip = false;
    Check(replacedCreate(nullptr, queue.Get(), nullptr, nullptr, nullptr, nullptr, &replacedChain, skip));
    Check(replacedChain->GetBuffer(0, IID_PPV_ARGS(&Plugin<0>::picture)));
    State::Instance().dlssgLastSetMode = sl::DLSSGMode::eOff;
    Expect(registrations[0].load() == 1 && !NativeFgRunning() && !PauseEvaluation(),
           "FG Off on a replaced model left the ordinary route");
    const auto passBefore = passthroughEdits;
    Plugin<0>::handled = true;
    Plugin<0>::bufferHandled = false;
    expectedQueue = queue.Get();
    Plugin<0>::expectedEdits = edits + 1;
    skip = false;
    Check(replacedPresent(replacedChain.Get(), 0, 0, skip));
    Expect(passthroughEdits == passBefore + 1, "FG Off on a replaced model did not pass NR through");
    replacedChain.Reset();
    Plugin<0>::picture.Reset();
    Plugin<0>::chain.Reset();
    State::Instance().activeFgInput = FGInput::Other;
    State::Instance().activeFgNvngx = FGNvngxReplacement::None;
    puts("PASS: replaced model on FG Input NvngxFG: registration, release and FG Off pass-through");
    puts("PASS: actual DXGI resize/reacquire, queue registration retained, no stale app buffers");
    puts("PASS: FG Off recovery, no-FG startup, 64 FG and NR Off/On cycles, native/local separation, no duplicate "
         "edits");
    puts("PASS: KCD2-only real FG gate; local legacy + native Hwnd registration; separate plugin buffers; "
         "PQ/10-bit metadata; edit before FG; default routing; skip/disabled/shutdown guards");
    return 0;
}
catch (const std::exception& error)
{
    puts(error.what());
    return 1;
}
