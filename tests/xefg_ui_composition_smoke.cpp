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

int main()
{
    {
        P p;
        int changes = 0;
        for (int i = 0; i < 100; ++i)
            changes += p.Frame(true, false) != A::None;
        for (int i = 0; i < 100; ++i)
            changes += p.Frame(false, i % 2 == 0) != A::None;
        changes += p.Resume(true) != A::None;
        changes += p.Resume(false) != A::None;
        Check(changes == 0 && !p.Applied(), "no HUD-less, or not wanted: never changes, so no pause");
    }

    {
        // A game that tags its own HUD-less with HUDFix off (Phantom Blade Zero, DLSS-G inputs). The switch-on takes a
        // pause, and so do a multiplier change, V-Sync and the game's own toggle; no HUD-less is taken while paused.
        // Dropping it at the resume made frame generation cut out about once a second
        P p;
        int on = 0, off = 0;
        for (int pause = 0; pause < 10; ++pause)
        {
            for (int i = 0; i < 300; ++i)
            {
                const auto a = p.Frame(true, true);
                on += a == A::Enable;
                off += a == A::Disable;
            }
            off += p.Resume(true) != A::None;
        }
        Check(on == 1 && off == 0 && p.Applied(), "HUD-less every frame, ten pauses: on once, never off");
    }

    {
        P p;
        p.Frame(true, true);
        int changes = 0;
        for (int i = 0; i < 1000; ++i)
            changes += p.Frame(true, i % 12 == 0) != A::None;
        for (int i = 0; i < 1000; ++i)
            changes += p.Frame(true, false) != A::None;
        changes += p.Resume(true) != A::None;
        Check(changes == 0 && p.Applied(), "HUD-less now and then, then gone (HUDFix unticked): stays on, no pause");
    }

    {
        // Setting off, Disable HUDless, or Neural Rendering on the finished picture (XeFG_Dx12::UiCompositionWanted)
        P p;
        p.Frame(true, true);
        Check(p.Frame(false, true) == A::Disable && !p.Applied(), "not wanted any more: off at once");
        int changes = 0;
        for (int i = 0; i < 500; ++i)
            changes += p.Frame(false, true) != A::None;
        Check(changes == 0, "and stays off with a HUD-less every frame");
        Check(p.Frame(true, false) == A::None, "wanted again: waits for a HUD-less");
        Check(p.Frame(true, true) == A::Enable && p.Applied(), "and comes on with it");
    }

    {
        P p;
        p.Frame(true, true);
        Check(p.Resume(false) == A::Disable && !p.Applied(), "not wanted at a resume: off in the pause already running");
        Check(p.Frame(false, true) == A::None, "no second pause for it");
    }

    {
        P p;
        p.Frame(true, true);
        p.Reset();
        Check(!p.Applied() && p.Frame(true, false) == A::None, "new context: starts off");
        Check(p.Frame(true, true) == A::Enable, "and comes on again");
    }

    std::printf(failures ? "FAILED: %d\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
