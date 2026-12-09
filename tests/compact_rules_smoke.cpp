// The Compact view's rules (menu/rml/CompactRules.h). No GPU.
#include "menu/rml/CompactRules.h"

#include <cstdio>

static int failures = 0;

static void expect(bool ok, const char* what)
{
    if (!ok)
    {
        std::printf("FAIL: %s\n", what);
        failures++;
    }
}

int main()
{
    using namespace CompactRules;

    expect(CapLine(75.0f, 3) == "75 shown = 25 real at 3X", "the NBA case: 75 at 3X");
    expect(CapLine(116.4f, 2) == "116 shown = 58 real at 2X", "a VRR cap with decimals");
    expect(CapLine(0.0f, 3).empty() && CapLine(60.0f, 1).empty(), "no line without a limit or without generation");

    expect(Multipliers(3) == std::vector<int> { 2, 3, 4 }, "2X to 4X");
    expect(Multipliers(1).empty() && Multipliers(0).empty(), "no buttons without a choice");

    expect(!PlayerChanged(116.0f, 116.4f, 1.0f), "the slider rounds a cap to whole steps");
    expect(PlayerChanged(117.0f, 116.0f, 1.0f), "one step by the player");

    expect(PlayerChanged(74.0f, 73.3f, 1.0f) && !PlayerChanged(73.0f, 73.3f, 1.0f), "one step from a cap with decimals");
    expect(PlayerChanged(0.51f, 0.5f, 0.01f) && !PlayerChanged(0.5f, 0.5f, 0.01f), "one step of intensity");

    expect(FitScale(1.0f, 560, 1080) == 1.0f, "Menu Scale when it fits");
    expect(FitScale(2.0f, 560, 1080) * 560 <= 1080 * 0.95f, "Menu Scale 2 on 1080p fits");
    expect(FitScale(2.0f, 560, 720) * 560 <= 720 * 0.95f && FitScale(2.0f, 560, 720) > 1.1f, "... and on 720p");

    expect(ThemePath("/theme/img/a.png") == "img/a.png" && ThemePath("img/a.png") == "img/a.png", "a theme's own file");
    expect(ThemePath("/theme/@12/img/a.png") == "img/a.png" && ThemePath("theme/@7/a.png") == "a.png" &&
               ThemePath("@12/a.png") == "@12/a.png" && ThemePath("/theme/@x/a.png") == "@x/a.png",
           "the load number is not part of the file's name; a folder that only looks like one is");
    expect(WithLoadNumber("theme/images/x.png", 5) == "theme/@5/images/x.png" &&
               WithLoadNumber("theme/@5/images/x.png", 9) == "theme/@5/images/x.png" &&
               WithLoadNumber("builtin/arrow.svg", 5) == "builtin/arrow.svg" && WithLoadNumber("themes/x", 5) == "themes/x",
           "a load number goes into theme paths once");
    expect(!ThemePath("/theme/@5/../a.svg") && !ThemePath("theme/@5//a.svg"), "a load number does not hide a bad path");
    expect(!ThemePath("/theme///203.0.113.5/s/a.svg") && !ThemePath("theme/\\\\203.0.113.5\\s\\a.svg"), "no network");
    expect(!ThemePath("theme//a.svg") && !ThemePath("C:/a.svg") && !ThemePath("theme/../a.svg") && !ThemePath(""),
           "nothing outside the folder");

    expect(SideX(1400, 360, 460, 8, 1920) == 932, "left of the panel");
    expect(SideX(100, 360, 460, 8, 1920) == 468, "right when the left has no room");
    expect(SideX(500, 720, 920, 16, 1600) == 0, "no room: over the panel, still on screen");
    expect(SideX(100, 720, 920, 16, 1600) == 680, "no room: more of it on the right");

    expect(PanelX(1400, 360, 460, 8, 1920) == 1400, "stays where both fit");
    expect(PanelX(800, 720, 920, 16, 1920) == 936, "Menu Scale 2 on 1080p: moves right to make room");
    expect(PanelX(300, 720, 920, 16, 1920) == 264, "... or left, whichever is nearer");
    expect(PanelX(300, 720, 920, 16, 1600) == 300, "stays when there is no room anywhere");

    std::puts(failures == 0 ? "PASS" : "FAILED");
    return failures != 0;
}
