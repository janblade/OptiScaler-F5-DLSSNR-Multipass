// Host check of smoothing/PresentScheduler.h: a deadline is never later than the latency budget,
// an unknown cadence holds nothing back, and Reset() drops the measured cadence.
// cl /std:c++20 /EHsc /W4 tests\post_render_schedule_smoke.cpp
#include "../OptiScaler/smoothing/PresentScheduler.h"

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

using smoothing::HoldFreeClock;
using smoothing::PresentDeadline;
using smoothing::PresentScheduleParams;
using smoothing::PresentScheduler;

int main()
{
    // Steady 60 FPS with an 8 ms budget: wait until the budget, then present.
    {
        PresentScheduleParams p;
        p.maxLatencyMs = 8.0;
        PresentScheduler s(p);
        double t = 1000.0;
        s.Feed(t);
        for (int i = 0; i < 16; ++i)
        {
            t += 16.667;
            s.Feed(t);
        }
        const double cadence = s.CadenceMs();
        const double deadline = s.DeadlineMs(5000.0);
        std::printf("60 FPS cadence %.3f ms, deadline +%.3f ms\n", cadence, deadline - 5000.0);
        CHECK(cadence > 16.0 && cadence < 17.5);
        CHECK(deadline >= 5007.9 && deadline <= 5008.01);
        CHECK(s.Decide(5004.0, 5000.0) == PresentScheduler::Decision::Wait);
        CHECK(s.Decide(5008.0, 5000.0) == PresentScheduler::Decision::Present);
        CHECK(s.Expired(5009.0, 5000.0));
    }

    // Deadline scheduling waits toward the previous present plus one cadence, capped by the level budget,
    // and skips when the game is already late. A fixed hold would only add latency and cost FPS.
    {
        CHECK(PresentDeadline::WaitUs(1000, 0, 16.667, 50.0) == 0);
        const uint64_t wait = PresentDeadline::WaitUs(6000, 1000, 16.667, 50.0);
        std::printf("deadline wait %.3f ms, capped wait %.3f ms\n", wait / 1000.0,
                    PresentDeadline::WaitUs(6000, 1000, 16.667, 2.0) / 1000.0);
        CHECK(wait > 11600 && wait < 11700);
        CHECK(PresentDeadline::WaitUs(6000, 1000, 16.667, 2.0) == 2000);
        CHECK(PresentDeadline::WaitUs(20000, 1000, 16.667, 50.0) == 0);
        CHECK(PresentDeadline::WaitUs(6000, 1000, 0.0, 50.0) == 0);
    }

    // A one-frame hold must not feed back into the measured cadence. Present timestamps include our
    // hold, so only removing the cumulative hold keeps the game's 16.667 ms interval stable. Removing
    // just the last hold cancels out in the delta and inflates the cadence to 33 ms (the old bug).
    {
        HoldFreeClock clock;
        PresentScheduleParams p;
        p.maxLatencyMs = 50.0;
        PresentScheduler compensated(p);
        PresentScheduler raw(p);

        double t = 1000.0;
        double rawT = 1000.0;
        compensated.Feed(clock.GameTime(t));
        raw.Feed(rawT);

        constexpr double gameInterval = 16.667;
        constexpr double hold = gameInterval; // High at 60 FPS
        for (int i = 0; i < 16; ++i)
        {
            t += gameInterval + hold;
            rawT += gameInterval + hold;
            clock.AddHold(hold);
            compensated.Feed(clock.GameTime(t));
            raw.Feed(rawT);
        }

        std::printf("compensated cadence %.3f ms, raw cadence %.3f ms\n", compensated.CadenceMs(), raw.CadenceMs());
        CHECK(compensated.CadenceMs() > 16.0 && compensated.CadenceMs() < 17.5);
        CHECK(raw.CadenceMs() > 32.0 && raw.CadenceMs() < 35.0);
    }

    // A 50 ms game frame is not held for 50 ms: the budget wins and the frame goes out on time.
    {
        PresentScheduleParams p;
        p.maxLatencyMs = 8.0;
        PresentScheduler s(p);
        double t = 0.0;
        s.Feed(t);
        for (int i = 0; i < 10; ++i)
        {
            t += 50.0;
            s.Feed(t);
        }
        CHECK(s.CadenceMs() > 49.0 && s.CadenceMs() < 51.0);
        CHECK(s.DeadlineMs(100.0) <= 108.01);
        CHECK(s.Decide(107.0, 100.0) == PresentScheduler::Decision::Wait);
        CHECK(s.Decide(108.0, 100.0) == PresentScheduler::Decision::Present);
    }

    // No cadence yet (or a zero budget): present at once, no latency.
    {
        PresentScheduler s;
        CHECK(s.CadenceMs() == 0.0);
        CHECK(s.DeadlineMs(100.0) == 100.0);
        CHECK(s.Decide(101.0, 100.0) == PresentScheduler::Decision::Present);

        PresentScheduleParams p;
        p.maxLatencyMs = 0.0;
        PresentScheduler zero(p);
        CHECK(zero.DeadlineMs(100.0) == 100.0);
        CHECK(zero.Decide(100.0, 100.0) == PresentScheduler::Decision::Present);
    }

    // Out of order timestamps are ignored, Reset() forgets the cadence.
    {
        PresentScheduleParams p;
        p.maxLatencyMs = 8.0;
        PresentScheduler s(p);
        s.Feed(0.0);
        s.Feed(1000.0);
        s.Feed(999.0);
        s.Feed(1016.667);
        CHECK(s.CadenceMs() > 16.0);

        s.Reset();
        CHECK(s.CadenceMs() == 0.0);
        CHECK(s.DeadlineMs(100.0) == 100.0);
    }

    std::printf(g_fail ? "post_render_schedule_smoke: FAIL\n" : "post_render_schedule_smoke: PASS\n");
    return g_fail ? 1 : 0;
}
