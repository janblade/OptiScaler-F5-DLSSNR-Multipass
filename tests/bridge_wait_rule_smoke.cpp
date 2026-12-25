// Bounded waits of the Vulkan / D3D11 bridges (upscalers/BridgeWaitRule.h).
// cl /std:c++20 /EHsc /W4 /O2 /IOptiScaler tests\bridge_wait_rule_smoke.cpp
#include <upscalers/BridgeWaitRule.h>

#include <d3d12.h>
#include <dxgi1_4.h>
#include <cstdio>
#include <vector>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

static int failures = 0;

static void Check(bool ok, const char* what)
{
    if (!ok)
    {
        std::printf("FAIL: %s\n", what);
        failures++;
    }
}

// Runs the late-upscale rule. finishesAfter = which wait succeeds (0 = never).
struct Run
{
    BridgeWait::Late late;
    std::vector<uint32_t> waits;
    int aborts = 0;
};

static Run LateRun(uint32_t& abortedWaits, int finishesAfter, size_t pendingSubmits)
{
    Run run;
    run.late = BridgeWait::WaitForLateUpscale(
        abortedWaits,
        [&](uint32_t ms)
        {
            run.waits.push_back(ms);
            return static_cast<int>(run.waits.size()) == finishesAfter;
        },
        [&]()
        {
            run.aborts++;
            return pendingSubmits;
        });
    return run;
}

static void TestRule()
{
    uint32_t counter = 0;

    auto run = LateRun(counter, 1, 1);
    Check(!run.late.stuck && !run.late.aborted && run.aborts == 0 && run.waits.size() == 1,
          "in time: continue, nothing aborted");
    Check(run.waits[0] == BridgeWait::LateMs, "in time: first wait is 1 s");

    run = LateRun(counter, 2, 1);
    Check(!run.late.stuck && run.late.aborted && counter == 1, "aborted, then finishes: continue");
    Check(run.waits.size() == 2 && run.waits[1] == BridgeWait::LateMs, "aborted: second wait is 1 s");

    run = LateRun(counter, 0, 1);
    Check(run.late.stuck && counter == 2, "aborted, never finishes: stuck");

    run = LateRun(counter, 2, 1);
    Check(run.late.stuck && counter == 3 && run.waits.size() == 1, "third abort in a row: stuck without a wait");

    counter = 0;
    run = LateRun(counter, 2, 0);
    Check(!run.late.stuck && !run.late.aborted && counter == 0, "slow GPU that finishes: continue");

    run = LateRun(counter, 0, 0);
    Check(run.late.stuck && !run.late.aborted, "nothing aborted, never finishes: stuck");
    Check(run.waits.size() == 2 && run.waits[1] != INFINITE && run.waits[1] == BridgeWait::StuckMs,
          "nothing aborted: the second wait is bounded");
}

// The wait itself, against a real fence (WARP)
static void TestReach()
{
    IDXGIFactory4* factory = nullptr;
    IDXGIAdapter* warp = nullptr;
    ID3D12Device* device = nullptr;
    ID3D12Fence* fence = nullptr;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    if (CreateDXGIFactory1(IID_PPV_ARGS(&factory)) != S_OK || factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)) != S_OK ||
        D3D12CreateDevice(warp, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)) != S_OK ||
        device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)) != S_OK || event == nullptr)
    {
        Check(false, "WARP device and fence");
        return;
    }

    Check(BridgeWait::Reach(fence, event, 0, 0), "already there");

    const auto start = GetTickCount64();
    Check(!BridgeWait::Reach(fence, event, 1, 50), "never signalled: times out");
    Check(GetTickCount64() - start >= 30, "never signalled: it did wait");

    fence->Signal(1);
    Check(BridgeWait::Reach(fence, event, 1, 50), "signalled: continue");

    // The registration for 1 above left the event set. A later value must not be taken as reached because of it.
    Check(!BridgeWait::Reach(fence, event, 2, 50), "an older signal of the event does not count");

    fence->Signal(2);
    Check(BridgeWait::Reach(fence, event, 2, 50), "the later value once signalled");

    CloseHandle(event);
    fence->Release();
    device->Release();
    warp->Release();
    factory->Release();
}

int main()
{
    TestRule();
    TestReach();

    if (failures == 0)
        std::printf("bridge_wait_rule_smoke: PASS\n");

    return failures == 0 ? 0 : 1;
}
