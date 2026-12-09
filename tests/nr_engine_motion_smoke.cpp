// x64 MSVC: cl /std:c++20 /EHsc /W4 /WX /O2 tests/nr_engine_motion_smoke.cpp
// What an engine pass is handed as motion (OptiScaler/shaders/dlssnr/DlssNr_EngineMotion.h): used as it is, cropped,
// converted, or refused, for the sub-rectangle, the packed (Compress screen edges) and the format cases.
#include "../OptiScaler/shaders/dlssnr/DlssNr_EngineMotion.h"

#include <cstdio>
#include <initializer_list>

using namespace DlssNr::EngineMotion;

static int g_fail = 0;
#define CHECK(c)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);                                                           \
            ++g_fail;                                                                                                  \
        }                                                                                                              \
    } while (0)

int main()
{
    // Fits: nothing is copied, the format is the game's
    for (DXGI_FORMAT f : { DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT })
    {
        const Decision d = Decide(1920, 1080, f, 0, 0, 1920, 1080);
        CHECK(d.plan == Plan::AsIs);
        CHECK(d.format == f);
    }

    // A rectangle of a bigger texture: a plain copy, same format
    {
        const Decision d = Decide(3840, 2160, DXGI_FORMAT_R16G16_FLOAT, 96, 40, 1920, 1080);
        CHECK(d.plan == Plan::Crop && d.format == DXGI_FORMAT_R16G16_FLOAT);
    }

    // Packed motion (Compress screen edges): the texture is allocated for the biggest picture, a part from 0,0 is used
    {
        const Decision d = Decide(3840, 2160, DXGI_FORMAT_R32G32_FLOAT, 0, 0, 2560, 1440);
        CHECK(d.plan == Plan::Crop && d.format == DXGI_FORMAT_R32G32_FLOAT);
    }

    // Width right, height short (or the other way): still a crop
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_FLOAT, 0, 0, 1920, 1000).plan == Plan::Crop);
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_FLOAT, 0, 0, 1800, 1080).plan == Plan::Crop);

    // A format the engine does not read: a shader copy into RG32F, whole or a rectangle
    for (DXGI_FORMAT f : { DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R16G16_SNORM, DXGI_FORMAT_R16G16_UNORM,
                           DXGI_FORMAT_R16G16B16A16_SNORM, DXGI_FORMAT_R8G8_SNORM, DXGI_FORMAT_R11G11B10_FLOAT })
    {
        const Decision whole = Decide(1920, 1080, f, 0, 0, 1920, 1080);
        CHECK(whole.plan == Plan::Convert && whole.format == DXGI_FORMAT_R32G32_FLOAT);
        const Decision part = Decide(3840, 2160, f, 10, 20, 1920, 1080);
        CHECK(part.plan == Plan::Convert && part.format == DXGI_FORMAT_R32G32_FLOAT);
    }
    CHECK(EngineReads(kConvertedFormat));

    // Not readable as a vector of floats
    for (DXGI_FORMAT f : { DXGI_FORMAT_R16G16_TYPELESS, DXGI_FORMAT_R32G32_SINT, DXGI_FORMAT_R16G16_UINT,
                           DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_D32_FLOAT })
        CHECK(Decide(1920, 1080, f, 0, 0, 1920, 1080).plan == Plan::Refuse);

    // A rectangle that is empty or leaves the texture is never copied
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_FLOAT, 0, 0, 0, 1080).plan == Plan::Refuse);
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_FLOAT, 0, 0, 1920, 0).plan == Plan::Refuse);
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_FLOAT, 1, 0, 1920, 1080).plan == Plan::Refuse);
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_FLOAT, 0, 1, 1920, 1080).plan == Plan::Refuse);
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_FLOAT, 0, 0, 2000, 1080).plan == Plan::Refuse);
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_FLOAT, 4000000000u, 0, 100, 100).plan == Plan::Refuse);
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_FLOAT, 0, 0, 4000000000u, 100).plan == Plan::Refuse);
    CHECK(Decide(0, 0, DXGI_FORMAT_R16G16_FLOAT, 0, 0, 0, 0).plan == Plan::Refuse);
    CHECK(Decide(3840, 2160, DXGI_FORMAT_R32G32B32A32_FLOAT, 3000, 0, 1920, 1080).plan == Plan::Refuse);

    // An array or multisampled texture is not a plain motion texture
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_FLOAT, 0, 0, 1920, 1080, 2, 1).plan == Plan::Refuse);
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_FLOAT, 0, 0, 1920, 1080, 1, 4).plan == Plan::Refuse);
    CHECK(Decide(1920, 1080, DXGI_FORMAT_R16G16_SNORM, 0, 0, 1920, 1080, 6, 1).plan == Plan::Refuse);

    // Textures kept per size: reuse, a free slot, then the one used longest ago
    {
        const DXGI_FORMAT f = DXGI_FORMAT_R16G16_FLOAT;
        unsigned long long tick = 0;
        // what the host does with a choice
        auto use = [&](Slot (&slots)[kSlots], unsigned w, unsigned h, DXGI_FORMAT fmt)
        {
            const Choice c = Choose(slots, w, h, fmt);
            if (!c.hit)
            {
                slots[c.index] = {};
                slots[c.index].used = true;
                slots[c.index].width = w;
                slots[c.index].height = h;
                slots[c.index].format = fmt;
            }
            slots[c.index].lastUse = ++tick;
            return c;
        };
        Slot slots[kSlots];
        // four sizes fill four free slots, nothing evicted
        for (unsigned i = 0; i < 4; ++i)
        {
            const Choice c = use(slots, 1000 + i, 600, f);
            CHECK(!c.hit && !c.evict && c.index == (int) i);
        }
        // each of them is a hit afterwards, any number of times
        for (int round = 0; round < 3; ++round)
            for (unsigned i = 0; i < 4; ++i)
                CHECK(use(slots, 1000 + i, 600, f).hit);
        // the same size in another format is another texture, and takes the one used longest ago (1000)
        const Choice other = use(slots, 1000, 600, DXGI_FORMAT_R32G32_FLOAT);
        CHECK(!other.hit && other.evict && other.index == 0);
        // the evicted size is a miss now, and takes the next oldest (1001)
        const Choice back = use(slots, 1000, 600, f);
        CHECK(!back.hit && back.evict && back.index == 1);

        // least recently used is picked by use, not by position
        Slot lru[kSlots];
        for (int i = 0; i < kSlots; ++i)
        {
            lru[i].used = true;
            lru[i].width = 100 + i;
            lru[i].height = 50;
            lru[i].format = f;
            lru[i].lastUse = 10 + i;
        }
        lru[2].lastUse = 3;
        const Choice e = Choose(lru, 999, 50, f);
        CHECK(!e.hit && e.evict && e.index == 2);
        lru[2].lastUse = 99;
        lru[0].lastUse = 1;
        CHECK(Choose(lru, 999, 50, f).index == 0);

        // a game cycling through three resolutions never evicts
        Slot dyn[kSlots];
        int evictions = 0;
        for (int frame = 0; frame < 60; ++frame)
            if (use(dyn, 900 + 40 * (frame % 3), 500, f).evict)
                ++evictions;
        CHECK(evictions == 0);
    }

    if (g_fail == 0)
        std::printf("PASS\n");
    return g_fail == 0 ? 0 : 1;
}
