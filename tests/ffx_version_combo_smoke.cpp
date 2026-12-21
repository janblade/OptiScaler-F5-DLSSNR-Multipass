// Host check of FfxVersionCombo.h: the FFX version combos hide on a broken list and fall back like the game does.
// cl /std:c++20 /EHsc /W4 tests/ffx_version_combo_smoke.cpp
#include "../OptiScaler/menu/FfxVersionCombo.h"

#include <cstdio>

using namespace ffxcombo;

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
    const std::vector<const char*> three { "3.1.0", "3.1.4", "4.0.2" };

    // empty list: nothing to show, the pick is left alone
    {
        int sel = 5;
        CHECK(PrepareVersionCombo({}, 0, 0, sel) == 0);
        CHECK(sel == 5);
    }

    // names and ids differ in length (list changed under the menu)
    {
        int sel = 1;
        CHECK(PrepareVersionCombo(three, 2, 0, sel) == 0);
        CHECK(PrepareVersionCombo(three, 4, 0, sel) == 0);
        CHECK(sel == 1);
    }

    // a null name would be formatted by the combo
    {
        const std::vector<const char*> holes { "3.1.0", nullptr, "4.0.2" };
        int sel = 0;
        CHECK(PrepareVersionCombo(holes, 3, 0, sel) == 0);
    }

    // not picked yet (-1): the configured index when it is in range
    {
        int sel = -1;
        CHECK(PrepareVersionCombo(three, 3, 2, sel) == 3);
        CHECK(sel == 2);
    }

    // not picked yet, configured index out of range: 0, as the game resets it
    {
        int sel = -1;
        CHECK(PrepareVersionCombo(three, 3, 7, sel) == 3);
        CHECK(sel == 0);
        sel = -1;
        CHECK(PrepareVersionCombo(three, 3, -4, sel) == 3);
        CHECK(sel == 0);
    }

    // the list shrank under an old pick
    {
        int sel = 5;
        CHECK(PrepareVersionCombo(three, 3, 1, sel) == 3);
        CHECK(sel == 1);
        sel = 3;
        CHECK(PrepareVersionCombo(three, 3, 9, sel) == 3);
        CHECK(sel == 0);
    }

    // a valid pick is left alone, even when it differs from the configured one
    {
        int sel = 1;
        CHECK(PrepareVersionCombo(three, 3, 2, sel) == 3);
        CHECK(sel == 1);
    }

    if (fails)
        return 1;
    printf("ffx_version_combo_smoke OK\n");
    return 0;
}
