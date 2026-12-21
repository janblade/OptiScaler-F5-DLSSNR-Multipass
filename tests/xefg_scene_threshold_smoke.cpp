// Host test for [XeFG] SceneChangeThreshold rules (framegen/xefg/XeFG_SceneThreshold.h).
// Build: cl /std:c++20 /EHsc /W4 tests\xefg_scene_threshold_smoke.cpp
#include "../OptiScaler/framegen/xefg/XeFG_SceneThreshold.h"

#include <cmath>
#include <cstdio>
#include <limits>

static int failures = 0;

static void Check(bool ok, const char* what)
{
    std::printf("  %s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++failures;
}

int main()
{
    using namespace xefg;

    Check(!SceneThresholdToApply(std::nullopt).has_value(), "auto gives nothing");
    Check(!SceneThresholdToApply(std::numeric_limits<float>::quiet_NaN()).has_value(), "NaN gives nothing");
    Check(SceneThresholdToApply(0.4f) == 0.4f, "in range passes unchanged");
    Check(SceneThresholdToApply(0.0f) == 0.0f, "0 is allowed");
    Check(SceneThresholdToApply(1.0f) == 1.0f, "1 is allowed");
    Check(SceneThresholdToApply(-3.0f) == 0.0f, "below 0 clamps to 0");
    Check(SceneThresholdToApply(7.5f) == 1.0f, "above 1 clamps to 1");
    Check(SceneThresholdToApply(-std::numeric_limits<float>::infinity()) == 0.0f, "-inf clamps to 0");
    Check(SceneThresholdToApply(std::numeric_limits<float>::infinity()) == 1.0f, "+inf clamps to 1");

    // auto: the call is never made, with or without the export
    {
        int calls = 0;
        float applied = -1.0f;
        auto call = [&](float) { ++calls; return true; };
        Check(ApplySceneThreshold(std::nullopt, true, call, applied) == SceneThresholdOutcome::NotSet && calls == 0,
              "auto with export: no call");
        Check(ApplySceneThreshold(std::nullopt, false, call, applied) == SceneThresholdOutcome::NotSet && calls == 0,
              "auto without export: no call");
    }

    // set: one call per context with the clamped value
    {
        int calls = 0;
        float seen = -1.0f;
        float applied = -1.0f;
        auto call = [&](float v) { ++calls; seen = v; return true; };
        Check(ApplySceneThreshold(2.0f, true, call, applied) == SceneThresholdOutcome::Applied, "set: applied");
        Check(calls == 1 && seen == 1.0f && applied == 1.0f, "set: one call with the clamped value");
    }

    // missing export: no call
    {
        int calls = 0;
        float applied = -1.0f;
        auto call = [&](float) { ++calls; return true; };
        Check(ApplySceneThreshold(0.5f, false, call, applied) == SceneThresholdOutcome::NoExport && calls == 0,
              "missing export: no call");
    }

    // refused: reported, no throw
    {
        float applied = -1.0f;
        auto call = [&](float) { return false; };
        Check(ApplySceneThreshold(0.5f, true, call, applied) == SceneThresholdOutcome::Failed, "refused: Failed");
    }

    std::printf("%s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
