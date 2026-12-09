// Host test of the colour and image header rules of the RmlUi renderer (menu/rml/RmlColour.h).
// cl /std:c++20 /EHsc /W4 /O2 /I. /IOptiScaler tests\rml_colour_smoke.cpp
#include "menu/rml/RmlColour.h"

#include <cstdio>
#include <cstring>

using namespace RmlColour;

static int failures = 0;

static void Check(bool ok, const char* what)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", what);
        failures++;
    }
}

int main()
{
    Check(Straight(Pack(10, 20, 30, 255)) == Pack(10, 20, 30, 255), "solid colours stay");
    Check(Straight(Pack(64, 32, 0, 128)) == Pack(128, 64, 0, 128), "half alpha doubles the colour");
    Check(Straight(Pack(9, 9, 9, 0)) == 0, "empty is empty");
    Check(Straight(Pack(200, 200, 200, 100)) == Pack(255, 255, 255, 100), "never over 255");
    Check(SwapRedBlue(Pack(1, 2, 3, 4)) == Pack(3, 2, 1, 4), "red and blue swap");

    uint32_t glyph[3] = { 0, Pack(255, 255, 255, 120), Pack(254, 255, 255, 255) };
    Check(WhitenGlyphs(glyph, 3) && glyph[0] == Pack(255, 255, 255, 0), "glyphs: empty pixels turn white");

    uint32_t image[2] = { Pack(200, 10, 10, 255), 0 };
    Check(!WhitenGlyphs(image, 2) && image[1] == 0, "a coloured image is left alone");

    unsigned char png[24] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13,
                              'I',  'H', 'D', 'R', 0,  0,  1,  2,  0, 0, 0, 3 };
    uint32_t w = 0, h = 0;
    Check(PngSize(png, 24, w, h) && w == 258 && h == 3, "PNG size");
    Check(!PngSize(png, 23, w, h), "cut off file");
    png[1] = 'J';
    Check(!PngSize(png, 24, w, h), "not a PNG");

    std::printf(failures == 0 ? "OK\n" : "%d failed\n", failures);
    return failures;
}
