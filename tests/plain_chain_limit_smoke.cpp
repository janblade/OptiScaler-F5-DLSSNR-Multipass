// Which plain swapchain's present runs the frame limiter (framegen/PlainChainLimitRule.h).
#include "../OptiScaler/framegen/PlainChainLimitRule.h"

#include <cstdio>

static int failures = 0;

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            std::printf("FAIL line %d: %s\n", __LINE__, #expr);                                                        \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

int main()
{
    // No frame generation chosen: limited, as before
    CHECK(LimitsPlainPresent(true, false, false));
    CHECK(LimitsPlainPresent(true, true, false));
    // An output chosen, a chain nobody refused (a second window, a library's chain): not limited, as before
    CHECK(!LimitsPlainPresent(false, false, false));
    CHECK(!LimitsPlainPresent(false, false, true));
    // Refused: limited once
    CHECK(LimitsPlainPresent(false, true, false));
    CHECK(!LimitsPlainPresent(false, true, true));

    if (failures == 0)
        std::printf("plain_chain_limit_smoke: PASS\n");
    else
        std::printf("plain_chain_limit_smoke: %d FAILED\n", failures);

    return failures == 0 ? 0 : 1;
}
