// Host check of proxies/StreamlineStartGate.h with real threads: one start of our Streamline at a time, a call nested
// in the start refused at once, others refused or waiting (bounded), and a failed or thrown start can be run again.
// cl /std:c++20 /EHsc /W4 tests/streamline_start_gate_smoke.cpp
#include "../OptiScaler/proxies/StreamlineStartGate.h"

#include <windows.h>

#include <cstdio>
#include <future>
#include <stdexcept>

using namespace std::chrono_literals;
using Gate = StreamlineStartGate;
using Outcome = StreamlineStartGate::Outcome;

static int fails = 0;
#define CHECK(c)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                                \
            ++fails;                                                                                                   \
        }                                                                                                              \
    } while (0)

// A start on its own thread that stays in the middle until released
struct HeldStart
{
    std::promise<void> release;
    std::promise<void> inside;
    std::thread thread;

    HeldStart(Gate& gate, std::atomic_bool& ready, bool succeeds)
    {
        thread = std::thread(
            [this, &gate, &ready, succeeds]
            {
                gate.StartOnce(ready, Gate::kNoWait,
                               [this, succeeds]
                               {
                                   inside.set_value();
                                   release.get_future().wait();
                                   return succeeds;
                               });
            });
        inside.get_future().wait();
    }

    void Finish()
    {
        release.set_value();
        thread.join();
    }
};

static void TwoCallersOneStart()
{
    Gate gate;
    std::atomic_bool ready { false };
    std::atomic_int starts { 0 };
    std::atomic_int calls { 0 };

    // Stays in the start long enough for the other thread to get into one too, if nothing stops it
    const auto start = [&]
    {
        ++starts;
        const auto until = std::chrono::steady_clock::now() + 200ms;

        while (starts < 2 && std::chrono::steady_clock::now() < until)
            std::this_thread::yield();

        return true;
    };

    Outcome results[2] {};
    const auto caller = [&](int i)
    {
        ++calls;

        while (calls < 2)
            std::this_thread::yield();

        results[i] = gate.StartOnce(ready, Gate::kBoundedWait, start);
    };

    std::thread a(caller, 0);
    std::thread b(caller, 1);
    a.join();
    b.join();

    CHECK(starts == 1);
    CHECK(results[0] == Outcome::Ready);
    CHECK(results[1] == Outcome::Ready);
}

static void NestedCallReturnsAtOnce()
{
    Gate gate;
    std::atomic_bool ready { false };
    int starts = 0;
    Outcome nested {};
    bool nestedIdle = false;

    const auto outer = gate.StartOnce(ready, Gate::kNoWait,
                                      [&]
                                      {
                                          ++starts;
                                          // A minute of waiting allowed: it must not use any of it
                                          const auto before = std::chrono::steady_clock::now();
                                          nested = gate.StartOnce(ready, 60000ms,
                                                                  [&]
                                                                  {
                                                                      ++starts;
                                                                      return true;
                                                                  });
                                          nestedIdle = gate.WaitIdle(ready, 60000ms);
                                          CHECK(std::chrono::steady_clock::now() - before < 5s);
                                          // The refused call did not let go of the gate
                                          CHECK(gate.Enter().result() == Gate::Result::BusySameThread);
                                          return true;
                                      });

    CHECK(outer == Outcome::Ready);
    CHECK(nested == Outcome::BusySameThread);
    CHECK(nestedIdle);
    CHECK(starts == 1);
    CHECK(gate.Enter().result() == Gate::Result::Acquired);
}

static void NoWaitCallerReturns()
{
    Gate gate;
    std::atomic_bool ready { false };
    HeldStart held(gate, ready, true);

    bool ran = false;
    const auto before = std::chrono::steady_clock::now();
    const auto result = gate.StartOnce(ready, Gate::kNoWait,
                                       [&]
                                       {
                                           ran = true;
                                           return true;
                                       });

    // "At once": well under the bounded wait
    CHECK(std::chrono::steady_clock::now() - before < 2s);
    CHECK(result == Outcome::BusyOtherThread);
    CHECK(!ran);
    CHECK(!ready);
    held.Finish();
    CHECK(ready);
}

static void WaitingCallerGetsTheResult()
{
    Gate gate;
    std::atomic_bool ready { false };
    HeldStart held(gate, ready, true);

    std::atomic_bool ran { false };
    auto waiter = std::async(std::launch::async,
                             [&]
                             {
                                 return gate.StartOnce(ready, Gate::kBoundedWait,
                                                       [&]
                                                       {
                                                           ran = true;
                                                           return true;
                                                       });
                             });

    CHECK(waiter.wait_for(50ms) == std::future_status::timeout);
    held.Finish();
    CHECK(waiter.get() == Outcome::Ready);
    CHECK(!ran);
}

static void WaitTimesOut()
{
    Gate gate;
    std::atomic_bool ready { false };
    HeldStart held(gate, ready, true);

    const auto before = std::chrono::steady_clock::now();
    CHECK(gate.StartOnce(ready, 50ms, [] { return true; }) == Outcome::BusyOtherThread);
    CHECK(std::chrono::steady_clock::now() - before >= 45ms);
    CHECK(!gate.WaitIdle(ready, 50ms));
    held.Finish();
    std::atomic_bool other { false };
    CHECK(gate.WaitIdle(other, Gate::kNoWait));
}

static void FailureThenRetry()
{
    Gate gate;
    std::atomic_bool ready { false };
    int starts = 0;

    CHECK(gate.StartOnce(ready, Gate::kNoWait,
                         [&]
                         {
                             ++starts;
                             return false;
                         }) == Outcome::Failed);
    CHECK(!ready);
    CHECK(gate.StartOnce(ready, Gate::kNoWait,
                         [&]
                         {
                             ++starts;
                             return true;
                         }) == Outcome::Ready);
    CHECK(ready);
    CHECK(starts == 2);

    // A waiter behind a start that fails runs its own
    ready = false;
    HeldStart held(gate, ready, false);
    auto waiter = std::async(std::launch::async,
                             [&] { return gate.StartOnce(ready, Gate::kBoundedWait, [] { return true; }); });
    CHECK(waiter.wait_for(50ms) == std::future_status::timeout);
    held.Finish();
    CHECK(waiter.get() == Outcome::Ready);
}

static void ReleasedAfterException()
{
    Gate gate;
    std::atomic_bool ready { false };
    bool thrown = false;

    try
    {
        gate.StartOnce(ready, Gate::kNoWait, []() -> bool { throw std::runtime_error("start"); });
    }
    catch (const std::runtime_error&)
    {
        thrown = true;
    }

    CHECK(thrown);
    CHECK(!ready);
    auto other = std::async(std::launch::async,
                            [&] { return gate.StartOnce(ready, Gate::kNoWait, [] { return true; }); });
    CHECK(other.get() == Outcome::Ready);
}

// slInit waits for its own threads, and one of them can come back through our hooks. With a lock held across the
// start this would never end (the runner's timeout catches it).
static void StartWaitsForAHelperThatCallsIn()
{
    Gate gate;
    std::atomic_bool ready { false };
    Outcome fromHelper {};

    const auto outer = gate.StartOnce(ready, Gate::kNoWait,
                                      [&]
                                      {
                                          std::thread helper(
                                              [&]
                                              {
                                                  fromHelper =
                                                      gate.StartOnce(ready, Gate::kNoWait, [] { return true; });
                                              });
                                          helper.join();
                                          return true;
                                      });

    CHECK(outer == Outcome::Ready);
    CHECK(fromHelper == Outcome::BusyOtherThread);
}

// The load and the init share the gate: whoever set "loaded" may hold the gate again before the waiter wakes
static void WaiterNotCaughtByTheNextStart()
{
    Gate gate;
    std::atomic_bool loaded { false };
    std::atomic_bool inited { false };
    HeldStart load(gate, loaded, true);

    auto waiter = std::async(std::launch::async,
                             [&] { return gate.StartOnce(loaded, 2000ms, [] { return true; }); });
    auto idle = std::async(std::launch::async, [&] { return gate.WaitIdle(loaded, 2000ms); });
    CHECK(waiter.wait_for(50ms) == std::future_status::timeout);

    // The flag as a start sets it in its middle, then the thread stays in: what a waiter for the load meets when the
    // same thread takes the gate for slInit before it wakes
    gate.Publish(loaded);
    CHECK(waiter.wait_for(1s) == std::future_status::ready);
    CHECK(idle.wait_for(1s) == std::future_status::ready);
    CHECK(waiter.get() == Outcome::Ready);
    CHECK(idle.get());
    load.Finish();

    HeldStart init(gate, inited, true);
    CHECK(gate.StartOnce(loaded, Gate::kNoWait, [] { return true; }) == Outcome::Ready);
    CHECK(gate.WaitIdle(loaded, Gate::kNoWait));
    init.Finish();
}

// Loaded inside a running start of "inited": asking for it is Ready, from that thread and from another
static void FlagSetInsideARunningStart()
{
    Gate gate;
    std::atomic_bool loaded { false };
    std::atomic_bool inited { false };
    Outcome same {};
    Outcome other {};

    gate.StartOnce(inited, Gate::kNoWait,
                   [&]
                   {
                       gate.Publish(loaded);
                       same = gate.StartOnce(loaded, Gate::kNoWait, [] { return true; });
                       std::thread helper(
                           [&] { other = gate.StartOnce(loaded, Gate::kNoWait, [] { return true; }); });
                       helper.join();
                       return true;
                   });

    CHECK(same == Outcome::Ready);
    CHECK(other == Outcome::Ready);
}

// slInit succeeded and the device step failed: the retry must not run slInit again
static void InitRunsOnce()
{
    Gate gate;
    std::atomic_bool ready { false };
    int inits = 0;
    int devices = 0;
    bool deviceWorks = false;

    const auto start = [&]
    {
        if (!gate.InitOnce(Gate::Api::D3D12,
                           [&]
                           {
                               ++inits;
                               return true;
                           }))
            return false;

        ++devices;
        return deviceWorks;
    };

    CHECK(gate.StartOnce(ready, Gate::kNoWait, start) == Outcome::Failed);
    deviceWorks = true;
    CHECK(gate.StartOnce(ready, Gate::kNoWait, start) == Outcome::Ready);
    CHECK(inits == 1);
    CHECK(devices == 2);

    // Another API is refused without an init of its own
    CHECK(!gate.InitOnce(Gate::Api::Vulkan,
                         [&]
                         {
                             ++inits;
                             return true;
                         }));
    CHECK(inits == 1);

    // A failed init is not remembered
    Gate fresh;
    CHECK(!fresh.InitOnce(Gate::Api::D3D12, [] { return false; }));
    CHECK(fresh.InitedFor() == Gate::Api::None);
    CHECK(fresh.InitOnce(Gate::Api::Vulkan, [] { return true; }));
}

// No objects to unwind in here, for __try
static bool StartThatFaults(Gate& gate, std::atomic_bool& ready)
{
    __try
    {
        gate.StartOnce(ready, Gate::kNoWait,
                       []() -> bool
                       {
                           RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
                           return true;
                       });
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return true;
    }

    return false;
}

static void SwallowedFaultEndsTheGate()
{
    Gate gate;
    std::atomic_bool ready { false };
    std::atomic_bool other { false };
    CHECK(StartThatFaults(gate, ready));
    CHECK(gate.IsDead());

    bool ran = false;
    const auto start = [&]
    {
        ran = true;
        return true;
    };

    const auto before = std::chrono::steady_clock::now();
    CHECK(gate.StartOnce(ready, 60000ms, start) == Outcome::Dead);
    CHECK(gate.Enter(60000ms).result() == Gate::Result::Dead);
    CHECK(gate.WaitIdle(ready, 60000ms));
    auto elsewhere = std::async(std::launch::async, [&] { return gate.StartOnce(other, 60000ms, start); });
    CHECK(elsewhere.get() == Outcome::Dead);
    CHECK(std::chrono::steady_clock::now() - before < 2s);
    CHECK(!ran);
}

// No objects to unwind in here, for __try: somebody further out continues the fault and the start goes on
static void StartWithContinuedFault(Gate& gate, std::atomic_bool& ready, Outcome& result)
{
    __try
    {
        result = gate.StartOnce(ready, Gate::kNoWait,
                                []() -> bool
                                {
                                    RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
                                    return true;
                                });
    }
    __except (EXCEPTION_CONTINUE_EXECUTION)
    {
    }
}

static void ContinuedFaultKeepsTheGate()
{
    Gate gate;
    std::atomic_bool ready { false };
    std::atomic_bool other { false };
    Outcome result {};
    StartWithContinuedFault(gate, ready, result);

    CHECK(result == Outcome::Ready);
    CHECK(!gate.IsDead());
    CHECK(gate.StartOnce(other, Gate::kNoWait, [] { return true; }) == Outcome::Ready);
}

// No objects to unwind in here, for __try
static void StartThatFaultsOnRelease(Gate& gate, std::atomic_bool& ready, HANDLE inside, HANDLE release)
{
    __try
    {
        gate.StartOnce(ready, Gate::kNoWait,
                       [inside, release]() -> bool
                       {
                           SetEvent(inside);
                           WaitForSingleObject(release, INFINITE);
                           RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
                           return true;
                       });
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static void FaultWakesAWaiter()
{
    Gate gate;
    std::atomic_bool ready { false };
    const HANDLE inside = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    std::thread faulting([&] { StartThatFaultsOnRelease(gate, ready, inside, release); });
    WaitForSingleObject(inside, INFINITE);

    auto waiter = std::async(std::launch::async, [&] { return gate.StartOnce(ready, 20000ms, [] { return true; }); });
    CHECK(waiter.wait_for(100ms) == std::future_status::timeout);

    SetEvent(release);
    CHECK(waiter.wait_for(5s) == std::future_status::ready);
    CHECK(waiter.get() == Outcome::Dead);

    faulting.join();
    CloseHandle(inside);
    CloseHandle(release);
}

// A start that says itself the gate is done for: returning does not lift that
static void MarkedDeadStaysDead()
{
    Gate gate;
    std::atomic_bool ready { false };
    int runs = 0;

    CHECK(gate.StartOnce(ready, Gate::kNoWait,
                         [&]
                         {
                             ++runs;
                             gate.MarkDead();
                             return false;
                         }) == Outcome::Failed);
    CHECK(gate.IsDead());
    CHECK(gate.StartOnce(ready, Gate::kNoWait,
                         [&]
                         {
                             ++runs;
                             return true;
                         }) == Outcome::Dead);
    CHECK(runs == 1);
}

int main()
{
    TwoCallersOneStart();
    NestedCallReturnsAtOnce();
    NoWaitCallerReturns();
    WaitingCallerGetsTheResult();
    WaitTimesOut();
    FailureThenRetry();
    ReleasedAfterException();
    StartWaitsForAHelperThatCallsIn();
    WaiterNotCaughtByTheNextStart();
    FlagSetInsideARunningStart();
    InitRunsOnce();
    SwallowedFaultEndsTheGate();
    ContinuedFaultKeepsTheGate();
    FaultWakesAWaiter();
    MarkedDeadStaysDead();

    printf(fails ? "streamline_start_gate_smoke: %d FAILED\n" : "streamline_start_gate_smoke: PASS\n", fails);
    return fails ? 1 : 0;
}
