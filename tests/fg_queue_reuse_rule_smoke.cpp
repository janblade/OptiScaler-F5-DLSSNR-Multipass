// Host check of FgQueueReuseRule.h: when a created FG swapchain keeps the kept one's queues.
// cl /std:c++20 /EHsc tests/fg_queue_reuse_rule_smoke.cpp
#include "../OptiScaler/framegen/FgQueueReuseRule.h"

#include <cstdio>

using FgQueues::KeepsQueues;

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
    // Same address, nothing new noted: the kept swapchain came back
    CHECK(KeepsQueues(true, false, true));
    // Same address but the library noted a new present queue: a new chain at a reused address
    CHECK(!KeepsQueues(true, true, true));
    // A different address is a new chain
    CHECK(!KeepsQueues(false, false, true));
    CHECK(!KeepsQueues(false, true, true));
    // No held queue to keep
    CHECK(!KeepsQueues(true, false, false));

    static_assert(KeepsQueues(true, false, true));
    static_assert(!KeepsQueues(true, true, true));

    if (fails == 0)
        printf("fg_queue_reuse_rule_smoke: PASS\n");

    return fails == 0 ? 0 : 1;
}
