#pragma once

#include <imgui/imgui.h>

// The colours of a Compact view theme: its --bg, --text, ... values (docs/THEMES.md) as straight sRGB, before any HDR
// mapping. Plain data, read once when a theme is loaded or the accent changes (CompactView::LoadColours), so that the
// Compact view's side page and the full menu dress themselves from the same numbers. The defaults are Tech's: every
// theme sits on Tech's colours and only changes what it names.
struct ThemeColours
{
    ImU32 bg = IM_COL32(0x0b, 0x0e, 0x10, 255);
    ImU32 text = IM_COL32(0xdf, 0xe6, 0xe8, 255);
    ImU32 dim = IM_COL32(0x8b, 0x97, 0x9c, 255);
    ImU32 accent = IM_COL32(0xff, 0xe3, 0x00, 255);
    ImU32 accentText = IM_COL32(0x0b, 0x0e, 0x10, 255); // text on a surface that is the accent
    ImU32 track = IM_COL32(0x1a, 0x20, 0x23, 255);
    ImU32 line = IM_COL32(0x2c, 0x34, 0x38, 255);
    ImU32 edge = IM_COL32(0x3b, 0x43, 0x47, 255);
    ImU32 ok = IM_COL32(0x66, 0xe6, 0x80, 255);
    ImU32 warn = IM_COL32(0xff, 0xb3, 0x47, 255);
    ImU32 error = IM_COL32(0xff, 0x6b, 0x5e, 255);

    bool operator==(const ThemeColours&) const = default;
};
