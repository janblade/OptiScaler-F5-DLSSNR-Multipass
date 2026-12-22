// Host check of DlssNr_ExposureScanGate.h (when the D3D12 exposure scan runs): never on a finished picture, decided by
// the frame and not by the setting once NR has run, and the menu's "off with Finished Picture" only when it would run.
// No GPU and no game needed.
// cl /std:c++20 /EHsc /W4 tests/nr_exposure_scan_gate_smoke.cpp
#include "../OptiScaler/dlssnr/DlssNr_ExposureScanGate.h"

#include <cstdio>

using namespace DlssNrExposureScanGate;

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

int main()
{
    // Before NR's first frame the setting stands in
    CHECK(FinishedPictureNow(kNoFrameYet, true));
    CHECK(!FinishedPictureNow(kNoFrameYet, false));

    // Once NR has run, the frame decides: FinishedPicture set but NR at the upscaler (virtual upscaler backend) scans
    CHECK(!FinishedPictureNow(0, true));
    CHECK(FinishedPictureNow(1, false));
    CHECK(FinishedPictureNow(1, true));

    // Plain Auto (AutoExposureSearch off, nothing asked) never scans, finished picture or not (FF7 Rebirth, issue 480)
    CHECK(!Wanted(false, true, false, false));
    CHECK(!Wanted(false, true, false, true));
    CHECK(!Paused(false, true, false, true));
    CHECK(!AutoSearchLive(false, true, false));

    // Auto with the key on scans at the upscaler and stands aside on a finished picture
    CHECK(Wanted(false, true, true, false));
    CHECK(!Wanted(false, true, true, true));
    CHECK(Paused(false, true, true, true));
    CHECK(!Paused(false, true, true, false));
    CHECK(AutoSearchLive(false, true, true));

    // The key does nothing off Auto
    CHECK(!Wanted(false, false, true, false));
    CHECK(!AutoSearchLive(false, false, true));

    // The asked-for modes are unchanged, with the key either way: on at the upscaler, aside on a finished picture
    for (int key = 0; key < 2; ++key)
        for (int autoOn = 0; autoOn < 2; ++autoOn)
        {
            CHECK(Wanted(true, autoOn, key, false));
            CHECK(!Wanted(true, autoOn, key, true));
            CHECK(Paused(true, autoOn, key, true));
        }

    // An override steers Auto's lifecycle as before, key off
    CHECK(AutoSearchLive(true, true, false));

    // The search restarts only when it comes back on
    CHECK(RestartNeeded(false, true) && !RestartNeeded(true, true) && !RestartNeeded(true, false) &&
          !RestartNeeded(false, false));

    // Nothing asked, not Auto: never
    CHECK(!Wanted(false, false, false, false));
    CHECK(!Paused(false, false, false, true));

    // Never both
    for (int a = 0; a < 2; ++a)
        for (int b = 0; b < 2; ++b)
            for (int k = 0; k < 2; ++k)
                for (int f = 0; f < 2; ++f)
                    CHECK(!(Wanted(a, b, k, f) && Paused(a, b, k, f)));

    if (fails == 0)
        printf("nr_exposure_scan_gate_smoke: all passed\n");
    return fails == 0 ? 0 : 1;
}
