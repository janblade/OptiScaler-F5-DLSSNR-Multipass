// Host check of low_latency/low_latency_tech/dejitter_interval.h: a steady cadence passes through,
// alternating jitter is narrowed, one hitch resets the window, and a hand-edited cap cannot move the
// published interval outside its bounds.
// cl /std:c++20 /EHsc /W4 tests\dejitter_interval_smoke.cpp
#include "../OptiScaler/low_latency/low_latency_tech/dejitter_interval.h"

#include <cstdint>
#include <cstdio>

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

using lowlatency::DeJitterInterval;
using lowlatency::DeJitterParams;

int main()
{
    // Steady 16 ms frames: no drift and no added wait.
    {
        DeJitterInterval d;
        uint64_t t = 1000000;
        d.Feed(t);
        for (int i = 0; i < 16; ++i)
        {
            t += 16000;
            d.Feed(t);
        }
        std::printf("steady 16000 us: published %u\n", d.IntervalUs());
        CHECK(d.IntervalUs() == 16000);
    }

    // Alternating 14/20 ms: the median picks 20 ms, blending keeps the published value from jumping.
    {
        DeJitterInterval d;
        uint64_t t = 1000000;
        d.Feed(t);
        uint32_t low = 0xffffffff, high = 0;
        for (int i = 0; i < 200; ++i)
        {
            t += (i % 2 == 0) ? 14000u : 20000u;
            d.Feed(t);
            if (i > 20)
            {
                const uint32_t published = d.IntervalUs();
                if (published < low)
                    low = published;
                if (published > high)
                    high = published;
            }
        }
        std::printf("alternating 14000/20000 us: published %u..%u\n", low, high);
        CHECK(high - low <= 2000);
        CHECK(low >= 5000 && high <= 50000);
    }

    // One 120 ms hitch with a 60 FPS cap: it is thrown away, not taught to the cadence.
    {
        DeJitterParams p;
        p.nominalUs = 16667;
        p.maxDeltaUs = 500;
        p.stallFactor = 3;
        DeJitterInterval d(p);
        uint64_t t = 1000000;
        d.Feed(t);
        for (int i = 0; i < 16; ++i)
        {
            t += 16667;
            d.Feed(t);
        }
        CHECK(d.IntervalUs() >= 16167 && d.IntervalUs() <= 17167);

        t += 120000;
        d.Feed(t);
        std::printf("after hitch: published %u (0 = restart)\n", d.IntervalUs());
        CHECK(d.IntervalUs() == 0);

        t += 16667;
        d.Feed(t);
        CHECK(d.IntervalUs() >= 16167 && d.IntervalUs() <= 17167);
    }

    // A hand-edited interval outside the cap must still be clamped.
    {
        DeJitterParams p;
        p.nominalUs = 16667;
        p.maxDeltaUs = 500;
        DeJitterInterval d(p);
        uint64_t t = 1000000;
        d.Feed(t);
        for (int i = 0; i < 32; ++i)
        {
            t += (i % 2 == 0) ? 8000u : 30000u;
            d.Feed(t);
        }
        std::printf("8000/30000 us with 60 FPS cap: published %u\n", d.IntervalUs());
        CHECK(d.IntervalUs() >= 16167 && d.IntervalUs() <= 17167);
    }

    // Zero, duplicate and backwards timestamps are ignored; Reset() forgets the old window.
    {
        DeJitterInterval d;
        d.Feed(0);
        CHECK(d.IntervalUs() == 0);
        d.Feed(1000);
        d.Feed(500);
        d.Feed(17000);
        CHECK(d.IntervalUs() == 16000);

        d.Reset();
        CHECK(d.IntervalUs() == 0);
        d.Feed(30000);
        d.Feed(50000);
        CHECK(d.IntervalUs() == 20000);
    }

    std::printf(g_fail ? "dejitter_interval_smoke: FAIL\n" : "dejitter_interval_smoke: PASS\n");
    return g_fail ? 1 : 0;
}
