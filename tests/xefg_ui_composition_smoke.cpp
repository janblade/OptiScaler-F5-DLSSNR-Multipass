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

using A = xefg::UiCompositionPolicy::Action;

int main()
{
    {
        xefg::UiCompositionPolicy p;
        int toggles = 0;
        for (int i = 0; i < 1000; ++i)
            toggles += p.Frame(true, false, true) != A::None;
        Check(toggles == 0 && !p.Applied(), "never HUD-less: never toggles");
    }

    {
        xefg::UiCompositionPolicy p;
        int on = 0, off = 0;
        for (int i = 0; i < 1000; ++i)
        {
            const auto a = p.Frame(true, true, true);
            on += a == A::Enable;
            off += a == A::Disable;
        }
        Check(on == 1 && off == 0 && p.Applied(), "steady HUD-less: enabled once");
    }

    {
        xefg::UiCompositionPolicy p;
        int toggles = 0;
        for (int i = 0; i < 2000; ++i)
        {
            // ~3.5 % misses, some two in a row
            const bool miss = (i % 29 == 0) || (i % 97 == 0) || (i % 97 == 1);
            toggles += p.Frame(true, !miss, true) != A::None;
        }
        Check(toggles == 1 && p.Applied(), "single-frame misses: one enable, no toggle after");
    }

    {
        xefg::UiCompositionPolicy p;
        p.Frame(true, true, true);
        int off = 0, frames = 0;
        for (; frames < 500 && off == 0; ++frames)
            off += p.Frame(true, false, true) == A::Disable;
        Check(off == 1 && frames == xefg::UiCompositionPolicy::kMissLimit && !p.Applied(),
              "HUDFix on, HUD-less stops: disabled once after the miss limit");
        int more = 0;
        for (int i = 0; i < 500; ++i)
            more += p.Frame(true, false, true) != A::None;
        Check(more == 0, "and stays off");
    }

    {
        xefg::UiCompositionPolicy p;
        p.Frame(true, true, true);
        int frames = 0, off = 0;
        for (; frames < 500 && off == 0; ++frames)
            off += p.Frame(true, false, false) == A::Disable;
        Check(off == 1 && frames == xefg::UiCompositionPolicy::kMissLimitNoHudfix, "HUDFix unticked: disabled after the short limit");

        // re-tick: HUD-less returns
        int on = 0;
        for (int i = 0; i < 100; ++i)
            on += p.Frame(true, true, true) == A::Enable;
        Check(on == 1 && p.Applied(), "re-tick: enabled once");
    }

    {
        xefg::UiCompositionPolicy p;
        p.Frame(true, true, true);
        Check(p.Frame(false, true, true) == A::Disable && !p.Applied(), "config off (or HUD-less disabled): disabled at once");
        Check(p.Frame(false, true, true) == A::None, "and once only");
        Check(p.Frame(true, true, true) == A::Enable, "config back on: enabled");
    }

    {
        xefg::UiCompositionPolicy p;
        p.Frame(true, true, true);
        for (int i = 0; i < 5; ++i)
            p.Frame(true, false, false);
        p.Frame(true, true, false);
        int off = 0;
        for (int i = 0; i < xefg::UiCompositionPolicy::kMissLimitNoHudfix - 1; ++i)
            off += p.Frame(true, false, false) == A::Disable;
        Check(off == 0, "a HUD-less resets the miss count");
    }

    {
        xefg::UiCompositionPolicy p;
        p.Frame(true, true, true);
        p.Reset();
        Check(!p.Applied() && p.Frame(true, true, true) == A::Enable, "new context: starts off, enables again");
    }

    std::printf(failures ? "FAILED: %d\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
