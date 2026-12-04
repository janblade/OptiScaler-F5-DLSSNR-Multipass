// Host check of smoothing/BufferLevel.h: each level maps to a depth and a budget in frames, the budget
// in milliseconds follows the cadence and never passes the hard cap, and the legacy keys map to a level.
// cl /std:c++20 /EHsc /W4 /IOptiScaler tests\buffer_level_smoke.cpp
#include "../OptiScaler/smoothing/BufferLevel.h"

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

using namespace smoothing;

int main()
{
    // Level -> depth and budget in frames.
    CHECK(LevelInfo(BufferLevel::Low).depth == 1);
    CHECK(LevelInfo(BufferLevel::Low).budgetFrames == 0.125);
    CHECK(LevelInfo(BufferLevel::Medium).budgetFrames == 0.5);
    CHECK(LevelInfo(BufferLevel::High).depth == 2);
    CHECK(LevelInfo(BufferLevel::High).budgetFrames == 1.0);
    CHECK(LevelInfo(BufferLevel::Ultra).depth == 3);
    CHECK(LevelInfo(BufferLevel::Ultra).budgetFrames == 2.0);

    // Budget in ms at 60 Hz (16.667 ms) and 144 Hz (6.944 ms).
    const double low60 = BudgetMs(BufferLevel::Low, 1000.0 / 60.0);
    const double high60 = BudgetMs(BufferLevel::High, 1000.0 / 60.0);
    const double ultra60 = BudgetMs(BufferLevel::Ultra, 1000.0 / 60.0);
    std::printf("60 Hz: Low %.2f ms, High %.2f ms, Ultra %.2f ms\n", low60, high60, ultra60);
    CHECK(low60 > 1.9 && low60 < 2.2);
    CHECK(high60 > 16.5 && high60 < 16.9);
    CHECK(ultra60 > 33.0 && ultra60 <= kHardCapMs);

    const double high144 = BudgetMs(BufferLevel::High, 1000.0 / 144.0);
    std::printf("144 Hz: High %.2f ms\n", high144);
    CHECK(high144 > 6.8 && high144 < 7.1);

    // The hard cap wins at a very low cadence.
    const double capped = BudgetMs(BufferLevel::Ultra, 100.0);
    std::printf("Ultra at 100 ms: %.2f ms (cap %.1f)\n", capped, kHardCapMs);
    CHECK(capped == kHardCapMs);

    // Legacy fallback.
    CHECK(LevelFromLegacy(1, 2.0f) == BufferLevel::Low);
    CHECK(LevelFromLegacy(1, 8.0f) == BufferLevel::Medium);
    CHECK(LevelFromLegacy(2, 8.0f) == BufferLevel::High);
    CHECK(LevelFromLegacy(1, 33.0f) == BufferLevel::Ultra);
    CHECK(LevelFromLegacy(3, 0.0f) == BufferLevel::Ultra);

    // Clamp.
    CHECK(ClampLevel(-1) == BufferLevel::Low);
    CHECK(ClampLevel(9) == BufferLevel::Ultra);
    CHECK(ClampLevel(2) == BufferLevel::High);

    std::printf(g_fail ? "buffer_level_smoke: FAIL\n" : "buffer_level_smoke: PASS\n");
    return g_fail ? 1 : 0;
}