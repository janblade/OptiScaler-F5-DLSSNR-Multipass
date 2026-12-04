// Host check of low_latency/low_latency_tech/dejitter_runtime.h: the runtime hands an interval to the
// limiter only when it owns the cap and smoothing is on; Reflex/driver and a missing cap leave the caller's
// interval alone. A buffer that can run wins the arbitration; one that cannot must not silence DeJitter.
// No device or game is involved.
// cl /std:c++20 /EHsc /W4 /IOptiScaler tests\dejitter_runtime_smoke.cpp
#include "../OptiScaler/low_latency/low_latency_tech/dejitter_runtime.h"

#include <cstdint>
#include <cstdio>
#include <string>

static int g_fail = 0;
#define CHECK(c)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);                                                          \
            ++g_fail;                                                                                                  \
        }                                                                                                              \
    } while (0)

using smoothing::Mode;
using smoothing::Warning;

static DeJitterRuntime::FrameInputs Active(float capFps = 60.0f)
{
    DeJitterRuntime::FrameInputs in;
    in.enabled = true;
    in.strength = 1;
    in.maxDeltaUs = 500;
    in.capFps = capFps;
    in.capIsOurs = true;
    return in;
}

static uint32_t Feed(DeJitterRuntime& rt, uint64_t& t, const DeJitterRuntime::FrameInputs& in, int frames)
{
    uint32_t last = 0;
    for (int i = 0; i < frames; ++i)
    {
        t += 16667;
        last = rt.OnGameFrame(t, in);
    }
    return last;
}

int main()
{
    // Cap ours, DeJitter on: an interval is published near the cap.
    {
        DeJitterRuntime rt;
        uint64_t t = 1000000;
        const uint32_t interval = Feed(rt, t, Active(), 16);
        std::printf("active interval: %u us\n", interval);
        CHECK(rt.Active());
        CHECK(interval >= 16167 && interval <= 17167);
        CHECK(rt.IntervalUs() == interval);
    }

    // No cap, Reflex cap, VRR, buffer or disabled: no interval, no activity.
    {
        DeJitterRuntime rt;
        uint64_t t = 1000000;
        auto in = Active();
        in.capIsOurs = false;
        CHECK(Feed(rt, t, in, 8) == 0);
        CHECK(!rt.Active());
        CHECK(rt.Warning().find("Reflex controls the FPS cap") != std::string::npos);
    }
    {
        DeJitterRuntime rt;
        uint64_t t = 1000000;
        auto in = Active();
        in.capFps = 0.0f;
        CHECK(Feed(rt, t, in, 8) == 0);
        CHECK(!rt.Active());
    }
    {
        DeJitterRuntime rt;
        uint64_t t = 1000000;
        auto in = Active();
        in.postRenderBuffer = true;
        CHECK(Feed(rt, t, in, 8) == 0);
        CHECK(!rt.Active());
        // Buffer warnings belong to the buffer runtime, never to the DeJitter block or its log line.
        CHECK(rt.Warning().empty());
    }
    {
        // Buffer requested but unavailable on this API: DeJitter stays active, no buffer warning leaks.
        DeJitterRuntime rt;
        uint64_t t = 1000000;
        auto in = Active();
        in.postRenderBuffer = true;
        in.bufferAvailable = false;
        CHECK(Feed(rt, t, in, 16) != 0);
        CHECK(rt.Active());
        CHECK(rt.Warning().empty());
    }
    {
        // Same when frame generation is running: the buffer is off, DeJitter is not.
        DeJitterRuntime rt;
        uint64_t t = 1000000;
        auto in = Active();
        in.postRenderBuffer = true;
        in.frameGeneration = true;
        CHECK(Feed(rt, t, in, 16) != 0);
        CHECK(rt.Active());
        CHECK(rt.Warning().empty());
    }
    {
        DeJitterRuntime rt;
        uint64_t t = 1000000;
        auto in = Active();
        in.enabled = false;
        CHECK(Feed(rt, t, in, 8) == 0);
        CHECK(rt.IntervalUs() == 0);
    }

    // Low latency active while our cap keeps the wait: the pacing warning travels with the mode.
    {
        DeJitterRuntime rt;
        uint64_t t = 1000000;
        auto in = Active();
        in.lowLatencyActive = true;
        Feed(rt, t, in, 8);
        CHECK(rt.Active());
        CHECK(rt.Warning().find("changes the pacing Reflex expects") != std::string::npos);
    }

    // Changing the window or the cap restarts the policy; Reset() forgets the measured cadence.
    {
        DeJitterRuntime rt;
        uint64_t t = 1000000;
        Feed(rt, t, Active(), 16);
        CHECK(rt.IntervalUs() != 0);

        auto wider = Active();
        wider.strength = 3;
        Feed(rt, t, wider, 1);
        CHECK(rt.IntervalUs() == 0);

        Feed(rt, t, wider, 16);
        CHECK(rt.IntervalUs() != 0);

        rt.Reset();
        CHECK(rt.IntervalUs() == 0);
    }

    // The caller passes Util::GetTimestamp(), a wall clock in nanoseconds, divided by 1000. Mirror that:
    // a nanosecond clock must still yield the microsecond interval, not 0.
    {
        DeJitterRuntime rt;
        uint64_t nowNs = 1'000'000'000; // a nanosecond wall clock
        auto in = Active(80.0f);        // 80 fps -> 12500 us
        uint32_t interval = 0;
        for (int i = 0; i < 16; ++i)
        {
            nowNs += 12'500'000; // 12.5 ms between frames, in ns
            interval = rt.OnGameFrame(nowNs / 1000, in);
        }
        std::printf("ns clock / 1000: interval %u us\n", interval);
        CHECK(interval >= 12000 && interval <= 13000);
    }

    std::printf(g_fail ? "dejitter_runtime_smoke: FAIL\n" : "dejitter_runtime_smoke: PASS\n");
    return g_fail ? 1 : 0;
}
