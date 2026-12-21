// Host check of UntimedTagRule.h: the depth / motion tag goes to the current slot only for the exact case.
// cl /std:c++20 /EHsc tests/untimed_tag_rule_smoke.cpp
#include "../OptiScaler/inputs/FG/UntimedTagRule.h"

#include <cstdio>
#include <initializer_list>

using namespace UntimedTagRule;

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

static Inputs exact()
{
    Inputs in;
    in.quirkOn = in.inputIsDlssg = in.outputIsDlssg = in.d3d12FgPresent = in.validNow = in.depthOrVelocity = true;
    in.allowedFrameAhead = 1;
    in.dispatchGap = 2;
    in.hasFrameId = false;
    return in;
}

int main()
{
    CHECK(UseCurrentSlot(exact()));

    for (long long gap : { -1LL, 0LL, 1LL, 3LL, 4LL })
    {
        Inputs in = exact();
        in.dispatchGap = gap;
        CHECK(!UseCurrentSlot(in));
    }

    for (int ahead : { 0, 2, 3 })
    {
        Inputs in = exact();
        in.allowedFrameAhead = ahead;
        CHECK(!UseCurrentSlot(in));
    }

    { Inputs in = exact(); in.depthOrVelocity = false; CHECK(!UseCurrentSlot(in)); } // hudless / UI
    { Inputs in = exact(); in.hasFrameId = true; CHECK(!UseCurrentSlot(in)); }
    { Inputs in = exact(); in.quirkOn = false; CHECK(!UseCurrentSlot(in)); }
    { Inputs in = exact(); in.inputIsDlssg = false; CHECK(!UseCurrentSlot(in)); }
    { Inputs in = exact(); in.outputIsDlssg = false; CHECK(!UseCurrentSlot(in)); }
    { Inputs in = exact(); in.d3d12FgPresent = false; CHECK(!UseCurrentSlot(in)); }
    { Inputs in = exact(); in.validNow = false; CHECK(!UseCurrentSlot(in)); }
    CHECK(!UseCurrentSlot(Inputs {}));

    if (fails == 0)
        printf("untimed_tag_rule_smoke: all checks passed\n");
    return fails ? 1 : 0;
}
