// Host smoke test for XeFG's UI composition policy (XeFG_UiComposition.h): when it goes on and off.
// Build: cl /std:c++20 /EHsc /W4 tests\xefg_ui_composition_smoke.cpp
#include "../OptiScaler/framegen/xefg/XeFG_UiComposition.h"

#include <cstdio>

static int failures = 0;

static void Check(bool ok, const char* what)
{
    std::printf("  %s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++failures;
}

using P = xefg::UiCompositionPolicy;
using A = P::Action;

// One dispatched frame: `h` = this frame has a HUD-less, every slot is taken to follow it (the usual case)
static A Step(P& p, bool wanted, bool h, bool hudfix)
{
    return p.Frame(wanted, h, h, hudfix);
}

int main()
{
    {
        P p;
        int toggles = 0;
        for (int i = 0; i < 1000; ++i)
            toggles += Step(p, true, false, true) != A::None;
        Check(toggles == 0 && !p.Applied(), "never HUD-less: never toggles");
    }

    {
        P p;
        int toggles = 0;
        for (int i = 0; i < 1000; ++i)
            toggles += Step(p, false, false, false) != A::None;
        toggles += p.Resume(false, false, false) != A::None;
        Check(toggles == 0, "not wanted and never applied: nothing, so no pause for games without a HUD-less");
    }

    {
        P p;
        int on = 0, off = 0;
        for (int i = 0; i < 1000; ++i)
        {
            const auto a = Step(p, true, true, true);
            on += a == A::Enable;
            off += a == A::Disable;
        }
        Check(on == 1 && off == 0 && p.Applied(), "steady HUD-less: enabled once");
    }

    {
        P p;
        int toggles = 0;
        for (int i = 0; i < 2000; ++i)
        {
            // ~3.5 % misses, some two in a row
            const bool miss = (i % 29 == 0) || (i % 97 == 0) || (i % 97 == 1);
            toggles += Step(p, true, !miss, true) != A::None;
        }
        Check(toggles == 1 && p.Applied(), "single-frame misses: one enable, no toggle after");
    }

    {
        P p;
        Step(p, true, true, true);
        int off = 0, frames = 0;
        for (; frames < 500 && off == 0; ++frames)
            off += Step(p, true, false, true) == A::Disable;
        Check(off == 1 && frames == P::kMissLimit && !p.Applied(),
              "HUDFix on, HUD-less stops: disabled once after the miss limit");
        int more = 0;
        for (int i = 0; i < 500; ++i)
            more += Step(p, true, false, true) != A::None;
        Check(more == 0, "and stays off");
    }

    {
        P p;
        Step(p, true, true, true);
        int frames = 0, off = 0;
        for (; frames < 500 && off == 0; ++frames)
            off += Step(p, true, false, false) == A::Disable;
        Check(off == 1 && frames == P::kMissLimitNoHudfix, "HUDFix unticked: disabled after the short limit");

        // re-tick: the HUD-less returns, but only after the hold-off frames in a row
        int on = 0, frame = 0;
        for (; frame < 100 && on == 0; ++frame)
            on += Step(p, true, true, true) == A::Enable;
        Check(on == 1 && frame == P::kReenableFrames && p.Applied(), "re-tick: enabled after the hold-off, once");
    }

    {
        // HUDFix off, a HUD-less every 12th frame for 2000 frames: no flapping
        P p;
        int changes = 0;
        for (int i = 0; i < 2000; ++i)
            changes += Step(p, true, i % 12 == 0, false) != A::None;
        Check(changes <= 2, "HUDFix off, HUD-less every 12th frame: at most 2 state changes");
    }

    {
        // Not a miss while any slot still has one, even when the dispatched slot has none
        P p;
        p.Frame(true, true, true, false);
        int toggles = 0;
        for (int i = 0; i < 500; ++i)
            toggles += p.Frame(true, false, true, false) != A::None;
        Check(toggles == 0 && p.Applied(), "another slot has a HUD-less: no miss");
    }

    {
        // Hold-off: a HUD-less now and then does not bring it back, the miss limit grows each drop
        P p;
        Step(p, true, true, false);
        int frames = 0;
        for (; frames < 1000 && Step(p, true, false, false) != A::Disable; ++frames)
        {
        }
        Check(frames + 1 == P::kMissLimitNoHudfix, "first drop at the short limit");

        // back on after a clean run
        for (int i = 0; i < P::kReenableFrames; ++i)
            Step(p, true, true, false);
        Check(p.Applied(), "back on after a clean run");

        frames = 0;
        for (; frames < 1000 && Step(p, true, false, false) != A::Disable; ++frames)
        {
        }
        Check(frames + 1 == P::kMissLimitNoHudfix * 2, "second drop needs twice the misses");
    }

    {
        // HUDFix switches off mid-count: the short limit counts from there
        P p;
        Step(p, true, true, true);
        for (int i = 0; i < 50; ++i)
            Step(p, true, false, true);
        int frames = 0;
        for (; frames < 500 && Step(p, true, false, false) != A::Disable; ++frames)
        {
        }
        Check(frames + 1 <= P::kMissLimitNoHudfix, "HUDFix off mid-count: dropped within the short limit");
    }

    {
        // Untick: the resume after the pause that is already running drops it, no second pause later
        P p;
        Step(p, true, true, true);
        Check(p.Resume(true, false, false) == A::Disable && !p.Applied(), "untick: dropped when frame generation resumes");
        int more = 0;
        for (int i = 0; i < 500; ++i)
            more += Step(p, true, false, false) != A::None;
        Check(more == 0, "and nothing else after it");

        P q;
        Step(q, true, true, true);
        Check(q.Resume(true, true, true) == A::None && q.Applied(), "resume with HUDFix on and a HUD-less: kept");
        Check(q.Resume(true, false, true) == A::None && q.Applied(), "resume with HUDFix on, none seen: Frame decides");
        Check(q.Resume(false, true, true) == A::Disable, "resume with the setting off: dropped");
    }

    {
        P p;
        Step(p, true, true, true);
        Check(Step(p, false, true, true) == A::Disable && !p.Applied(), "config off (or HUD-less disabled): disabled at once");
        Check(Step(p, false, true, true) == A::None, "and once only");
        Check(Step(p, true, true, true) == A::Enable, "config back on: enabled");
    }

    {
        P p;
        Step(p, true, true, true);
        for (int i = 0; i < 5; ++i)
            Step(p, true, false, false);
        Step(p, true, true, false);
        int off = 0;
        for (int i = 0; i < P::kMissLimitNoHudfix - 1; ++i)
            off += Step(p, true, false, false) == A::Disable;
        Check(off == 0, "a HUD-less resets the miss count");
    }

    {
        P p;
        Step(p, true, true, true);
        for (int i = 0; i < 5; ++i)
            Step(p, true, false, false);
        p.Reset();
        int toggles = 0;
        for (int i = 0; i < 100; ++i)
            toggles += Step(p, true, false, false) != A::None;
        Check(!p.Applied() && toggles == 0, "reset mid-count: starts over, off");
        Check(Step(p, true, true, true) == A::Enable, "new context: enables again");
    }


    {

        // Neural Rendering on the finished picture makes it not wanted (XeFG_Dx12::UiCompositionWanted): off once, stays

        // off however many frames carry a HUD-less, back once when it clears and a HUD-less is tagged

        P p;

        Step(p, true, true, true);

        int on = 0, off = 0;

        for (int i = 0; i < 500; ++i)

        {

            const auto a = Step(p, false, true, true);

            on += a == A::Enable;

            off += a == A::Disable;

        }

        Check(off == 1 && on == 0 && !p.Applied() && p.LastReason() == P::Reason::Config,

              "NR on the finished picture: off once, stays off with a HUD-less every frame");

        int back = 0;

        for (int i = 0; i < 500; ++i)

            back += Step(p, true, true, true) == A::Enable;

        Check(back == 1 && p.Applied(), "NR off again with a HUD-less tagged: on once");

        P q;

        Check(q.Resume(false, true, true) == A::None, "never applied: a resume costs nothing");

        Step(q, true, true, true);

        Check(q.Resume(false, true, true) == A::Disable && !q.Applied(), "NR switched on during a pause: off with it");

        int again = 0;

        for (int i = 0; i < 100; ++i)

            again += Step(q, false, true, true) != A::None;

        Check(again == 0, "and nothing more while it holds");

    }


    std::printf(failures ? "FAILED: %d\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
