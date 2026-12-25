// Host check of proxies/StreamlineStartGate.h with real threads: one start of our Streamline at a time, a call nested
// in the start refused at once, others refused or waiting (bounded), and a failed or thrown start can be run again.
// cl /std:c++20 /EHsc /W4 tests/streamline_start_gate_smoke.cpp
#include "../OptiScaler/proxies/StreamlineStartGate.h"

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
                                          nestedIdle = gate.WaitIdle(60000ms);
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
    const auto result = gate.StartOnce(ready, Gate::kNoWait,
                                       [&]
                                       {
                                           ran = true;
                                           return true;
                                       });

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
    CHECK(!gate.WaitIdle(50ms));
    held.Finish();
    CHECK(gate.WaitIdle(Gate::kNoWait));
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

    printf(fails ? "streamline_start_gate_smoke: %d FAILED\n" : "streamline_start_gate_smoke: PASS\n", fails);
    return fails ? 1 : 0;
}
