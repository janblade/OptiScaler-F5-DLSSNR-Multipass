// Host check of smoothing/SmoothingConfig.h: every ini value is clamped at the point it is read,
// including a NaN from a hand-edited file.
// cl /std:c++20 /EHsc /W4 tests\smoothing_config_clamp_smoke.cpp
#include "../OptiScaler/smoothing/SmoothingConfig.h"

#include <cmath>
#include <cstdio>
#include <limits>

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

int main()
{
    using namespace smoothing::config;

    CHECK(Strength(0) == kStrengthMin);
    CHECK(Strength(4) == kStrengthMax);
    CHECK(Strength(2) == 2);

    CHECK(MaxDeltaUs(0) == kMaxDeltaMin);
    CHECK(MaxDeltaUs(6000) == kMaxDeltaMax);
    CHECK(MaxDeltaUs(500) == kDefaultMaxDeltaUs);

    CHECK(BufferDepth(0) == kBufferDepthMin);
    CHECK(BufferDepth(9) == kBufferDepthMax);
    CHECK(BufferDepth(2) == 2);

    CHECK(CadenceSource(0) == kCadenceSourceMin);
    CHECK(CadenceSource(9) == kCadenceSourceMax);

    CHECK(BufferLatencyMs(-1.0f) == kBufferLatencyMin);
    CHECK(BufferLatencyMs(100.0f) == kBufferLatencyMax);
    CHECK(BufferLatencyMs(8.0f) == kDefaultBufferLatencyMs);
    CHECK(BufferLatencyMs(std::numeric_limits<float>::quiet_NaN()) == kDefaultBufferLatencyMs);

    std::printf(g_fail ? "smoothing_config_clamp_smoke: FAIL\n" : "smoothing_config_clamp_smoke: PASS\n");
    return g_fail ? 1 : 0;
}
