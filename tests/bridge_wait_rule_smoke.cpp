// Bounded waits of the Vulkan / D3D11 bridges (upscalers/BridgeWaitRule.h).
// cl /std:c++20 /EHsc /W4 /O2 /IOptiScaler tests\bridge_wait_rule_smoke.cpp
#include <upscalers/BridgeWaitRule.h>
#include <upscalers/BridgeParked.h>
#include <upscalers/BridgeRelease.h>

#include <d3d12.h>
#include <dxgi1_4.h>
#include <cstdio>
#include <thread>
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

static ULONG References(IUnknown* object)
{
    object->AddRef();
    return object->Release();
}

// Objects of a bridge that did not drain. Takes a fence that stands at 3.
static void TestParked(ID3D12Fence* fence)
{
    BridgeWait::Parked parked;
    int freed = 0;
    const auto free = [&freed]() { freed++; };

    parked.Park(fence, 10, 0, free, 1000);
    Check(parked.Poll(1000).leaked == 0 && freed == 0, "parked: not freed before the fence");
    Check(parked.Poll(999 + BridgeWait::ParkCapMs).leaked == 0 && freed == 0, "parked: still there before the cap");

    fence->Signal(10);
    Check(parked.Poll(2000).leaked == 0 && freed == 1, "parked: freed once the fence passed");
    Check(parked.Poll(3000).leaked == 0 && freed == 1, "parked: freed once only");

    // The references the test itself holds
    const auto references = References(fence);

    freed = 0;
    parked.Park(fence, 20, 0, free, 1000);
    Check(parked.Poll(1000 + BridgeWait::ParkCapMs).leaked == 1 && freed == 0, "cap hit: given up, not freed");
    Check(References(fence) == references, "cap hit: the parked fence reference is given back");
    fence->Signal(20);
    Check(parked.Poll(2000 + BridgeWait::ParkCapMs).leaked == 0 && freed == 0, "cap hit: never freed afterwards");

    // The game destroys the VkDevice: what needs it goes now, the rest keeps waiting
    parked.Park(fence, 30, 7, free, 1000);
    parked.Park(fence, 30, 0, free, 1000);
    parked.ReleaseOwner(7);
    Check(freed == 1, "device destroyed: its objects go at once, others stay");

    parked.Park(fence, 20, 7, free, 1000);
    const auto refused = parked.Poll(1000);
    Check(refused.leaked == 0 && refused.freed == 0 && freed == 1, "parked for a destroyed device: never run");
    Check(refused.dropped == 1 && parked.Poll(1000).dropped == 0, "parked for a destroyed device: counted once");

    // A live device list that holds the destroyed handle does not make it parkable again: only the create hook knows
    // that a new device got the handle
    parked.DropOwnersExcept({ 7 });
    parked.Park(fence, 31, 7, free, 1000);
    Check(parked.Poll(1000).dropped == 1 && freed == 1, "destroyed handle kept by the live list: still refused");

    // The game creates a device that gets the destroyed one's handle: the create hook revives it
    parked.Revive(7);
    parked.Park(fence, 31, 7, free, 1000);
    Check(parked.Poll(1000).freed == 0 && freed == 1, "handle reused: parked again, waits for its fence");
    fence->Signal(31);
    const auto reused = parked.Poll(1000);
    Check(reused.freed == 2 && reused.dropped == 0 && freed == 3,
          "handle reused: freed once the fence passed, with the D3D12 entry still waiting from before");

    // A device destroyed unseen, its handle later reused: the old entry is gone and never runs
    freed = 0;
    parked.Park(fence, 32, 9, free, 1000);
    parked.Park(fence, 32, 0, free, 1000);
    parked.DropOwnersExcept({ 8 });
    fence->AddRef();
    Check(fence->Release() == references + 1, "unseen destroyed device: its fence reference is given back");
    parked.Revive(9);
    fence->Signal(32);
    const auto unseen = parked.Poll(1000);
    Check(unseen.freed == 1 && unseen.leaked == 0 && freed == 1,
          "unseen destroyed device: dropped and not run after a revive, the D3D12 entry still freed");
    fence->AddRef();
    Check(fence->Release() == references, "all parked fence references given back");
}

// The D3D11 bridge's release: a context change keeps the fence and its values, the final one takes them, an undrained
// one parks. Lists and allocators stay null, the fence is real.
static void TestReleaseShared(ID3D12Device* device)
{
    ID3D12Fence* created = nullptr;

    if (device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&created)) != S_OK)
    {
        Check(false, "release: fence");
        return;
    }

    const auto baseline = References(created);

    // The bridge's members
    ID3D12GraphicsCommandList* lists[3] {};
    ID3D12CommandAllocator* allocators[3] {};
    uint64_t values[3] { 5, 0, 0 };
    ID3D12Fence* fence = created;
    fence->AddRef();
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const HANDLE createdEvent = event;
    uint64_t fenceValue = 5;

    int retired = 0, features = 0, featuresTaken = 0;
    auto retire = [&retired](auto objects, HANDLE retiredEvent)
    {
        retired++;

        for (auto* object : objects)
            if (object != nullptr)
                object->Release();

        if (retiredEvent != nullptr)
            CloseHandle(retiredEvent);
    };
    auto takeFeature = [&]()
    {
        featuresTaken++;
        return std::function<void()>([&features]() { features++; });
    };

    BridgeWait::Parked parked;

    // Context change while the last upscale runs
    Check(!BridgeWait::ReleaseShared(lists, allocators, values, fence, event, fenceValue, false, 20, parked, 1000,
                                     retire, takeFeature),
          "release, context change: not drained");
    Check(fence == created && event == createdEvent && fenceValue == 5, "release, context change: keeps the fence");
    Check(values[0] == 5 && values[1] == 0 && values[2] == 0, "release, context change: keeps the allocator values");
    Check(retired == 0 && featuresTaken == 0, "release, context change: parked, the upscaler stays");

    // The bridge goes, newer work queued on the kept fence
    values[1] = 6;
    Check(!BridgeWait::ReleaseShared(lists, allocators, values, fence, event, fenceValue, true, 20, parked, 1000,
                                     retire, takeFeature),
          "release, final: not drained");
    Check(fence == nullptr && event == nullptr && fenceValue == 0, "release, final: takes the fence and event");
    Check(values[0] == 0 && values[1] == 0 && values[2] == 0, "release, final: clears the allocator values");
    Check(featuresTaken == 1, "release, final: the upscaler is parked too");
    Check(parked.Poll(1000).freed == 0 && retired == 0 && features == 0, "release: nothing freed before the fence");

    created->Signal(6);
    Check(parked.Poll(1000).freed == 3 && retired == 2 && features == 1,
          "release: both sets and the upscaler freed once the fence passed");
    Check(parked.Poll(1000).freed == 0 && retired == 2 && features == 1, "release: freed once only");
    Check(References(created) == baseline, "release: every fence reference given back");

    // Drained: freed at once, nothing parked
    values[0] = 6;
    fence = created;
    fence->AddRef();
    event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Check(BridgeWait::ReleaseShared(lists, allocators, values, fence, event, fenceValue, true, 20, parked, 1000,
                                    retire, takeFeature),
          "release, drained: drained");
    Check(retired == 3 && featuresTaken == 1 && parked.Poll(1000).freed == 0, "release, drained: freed, not parked");
    Check(References(created) == baseline, "release, drained: the fence reference given back");

    created->Release();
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

    // A registration still pending when a later waiter starts fires inside that waiter's wait
    ResetEvent(event);
    Check(!BridgeWait::Reach(fence, event, 3, 0), "3 is left pending");

    std::thread signal(
        [fence]()
        {
            Sleep(30);
            fence->Signal(3);
        });
    Check(!BridgeWait::Reach(fence, event, 4, 150), "a pending registration firing mid-wait does not count");
    signal.join();

    // The wait of the bridges' Init: a fence nobody signals gives the upscaler up
    bool stuck = false;
    Check(BridgeWait::InitWork(fence, event, 3, 50, stuck) && !stuck, "init work done: not stuck");
    Check(BridgeWait::Inited(stuck, true), "init work done: inited");
    Check(!BridgeWait::InitWork(fence, event, 4, 50, stuck) && stuck, "init work never finishes: stuck");
    Check(!BridgeWait::Inited(stuck, true), "init timed out: not inited, whatever the upscaler behind says");

    // Once stuck it stays so
    Check(BridgeWait::InitWork(fence, event, 3, 50, stuck) && stuck, "stays stuck");

    TestParked(fence);
    TestReleaseShared(device);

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
