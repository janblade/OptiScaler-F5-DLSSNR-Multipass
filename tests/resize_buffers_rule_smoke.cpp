// Host check of ResizeBuffersRule.h: resolving 0x0 / partial-zero ResizeBuffers dimensions before Streamline
// sees them, without collapsing to 0x0 or 1x1 on a hidden/minimised window. No GPU and no game needed.
// cl /std:c++20 /EHsc tests/resize_buffers_rule_smoke.cpp
#include "../OptiScaler/hooks/ResizeBuffersRule.h"

#include <cstdio>

using namespace ResizeBuffersRule;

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
    // Non-zero dimensions are untouched even if client/desc differ
    {
        const auto r = ResolveZeroDimensions(1920, 1080, true, 1600, 900, true, 1280, 720);
        CHECK(r.width == 1920 && r.height == 1080 && !r.changed);
    }

    // 0x0 with a real window client rect uses the client rect (DXGI semantics)
    {
        const auto r = ResolveZeroDimensions(0, 0, true, 1600, 900, true, 1920, 1080);
        CHECK(r.width == 1600 && r.height == 900 && r.changed);
    }

    // 0x0 while window is minimised (0x0) or hidden/tiny (1x1) falls back to swapchain desc
    {
        const auto r0 = ResolveZeroDimensions(0, 0, true, 0, 0, true, 1920, 1080);
        CHECK(r0.width == 1920 && r0.height == 1080 && r0.changed);

        const auto r1 = ResolveZeroDimensions(0, 0, true, 1, 1, true, 2560, 1440);
        CHECK(r1.width == 2560 && r1.height == 1440 && r1.changed);

        const auto rEdge = ResolveZeroDimensions(0, 0, true, kMinWindowExtent - 1, 1080, true, 1920, 1080);
        CHECK(rEdge.width == 1920 && rEdge.height == 1080 && rEdge.changed);

        const auto rExact = ResolveZeroDimensions(0, 0, true, kMinWindowExtent, kMinWindowExtent, true, 1920, 1080);
        CHECK(rExact.width == kMinWindowExtent && rExact.height == kMinWindowExtent && rExact.changed);
    }

    // 0x0 when HWND/GetClientRect is unavailable still falls back to swapchain desc
    {
        const auto r = ResolveZeroDimensions(0, 0, false, 0, 0, true, 1920, 1080);
        CHECK(r.width == 1920 && r.height == 1080 && r.changed);
    }

    // Partial zero: preserve the non-zero axis and resolve only the zero axis
    {
        const auto rw = ResolveZeroDimensions(0, 1080, true, 1600, 900, true, 1920, 1080);
        CHECK(rw.width == 1600 && rw.height == 1080 && rw.changed);

        const auto rh = ResolveZeroDimensions(1280, 0, true, 1600, 900, true, 1920, 1080);
        CHECK(rh.width == 1280 && rh.height == 900 && rh.changed);

        const auto rhDesc = ResolveZeroDimensions(1280, 0, false, 0, 0, true, 1920, 1080);
        CHECK(rhDesc.width == 1280 && rhDesc.height == 1080 && rhDesc.changed);
    }

    // Neither client nor desc available: leave untouched and report changed = false
    {
        const auto r = ResolveZeroDimensions(0, 0, false, 0, 0, false, 0, 0);
        CHECK(r.width == 0 && r.height == 0 && !r.changed);
    }

    // Desc itself is 0x0: nothing resolved
    {
        const auto r = ResolveZeroDimensions(0, 0, true, 0, 0, true, 0, 0);
        CHECK(r.width == 0 && r.height == 0 && !r.changed);
    }

    printf(fails == 0 ? "resize_buffers_rule_smoke: OK\n" : "resize_buffers_rule_smoke: %d FAILED\n", fails);
    return fails == 0 ? 0 : 1;
}
