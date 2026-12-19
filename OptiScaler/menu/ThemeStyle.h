#pragma once

#include "ThemeColours.h"

#include <imgui/imgui.h>

#include <cmath>
#include <initializer_list>

// A Compact view theme's colours as an ImGui colour table. One function for the full menu and for the Compact view's
// side page. Everything here is straight sRGB: the menu maps the result for HDR once, where it takes it over. No
// ImGui calls, so a host test can run it.
namespace ThemeStyle
{
// WCAG's smallest ratio for text, plus a little for the rounding of 8-bit colours and the HDR mapping
constexpr float kReadable = 4.55f;

inline ImVec4 ToVec(ImU32 c, float alpha = -1.0f)
{
    return ImVec4((c & 255) / 255.0f, (c >> 8 & 255) / 255.0f, (c >> 16 & 255) / 255.0f,
                  alpha >= 0.0f ? alpha : (c >> 24 & 255) / 255.0f);
}

inline ImVec4 Mix(const ImVec4& a, const ImVec4& b, float t, float alpha = 1.0f)
{
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, alpha);
}

inline float Luminance(const ImVec4& c)
{
    const auto linear = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * linear(c.x) + 0.7152f * linear(c.y) + 0.0722f * linear(c.z);
}

// How well `front` reads on `back`: 1 to 21
inline float Contrast(const ImVec4& front, const ImVec4& back)
{
    const float a = Luminance(front), b = Luminance(back);
    return (std::fmax(a, b) + 0.05f) / (std::fmin(a, b) + 0.05f);
}

// base moved `t` of the way to `toward`, but not further than the colours in `front` still read on it. A colour that
// does not read on the base itself is the theme's own business and is not held to it.
inline ImVec4 MixReadable(const ImVec4& base, const ImVec4& toward, float t, std::initializer_list<ImVec4> front,
                          float alpha = 1.0f)
{
    ImVec4 held[8];
    int count = 0;

    for (const ImVec4& colour : front)
        if (count < 8 && Contrast(colour, base) >= kReadable)
            held[count++] = colour;

    for (; t > 0.0f; t -= 0.02f)
    {
        const ImVec4 mixed = Mix(base, toward, t, alpha);
        bool reads = true;

        for (int i = 0; i < count && reads; i++)
            reads = Contrast(held[i], mixed) >= kReadable;

        if (reads)
            return mixed;
    }

    return ImVec4(base.x, base.y, base.z, alpha);
}

// The fill of ImGui's own fields (unchecked boxes, tracks, closed lists, text fields): `base` unchanged when it already
// stands out from both surfaces it sits on (at least about 1.5:1 in luminance), else moved toward `toward` as far as
// needed, but never so far that the colours in `front` stop reading on it.
inline ImVec4 StandOut(const ImVec4& base, const ImVec4& toward, const ImVec4& surfaceA, const ImVec4& surfaceB,
                       std::initializer_list<ImVec4> front, float alpha = 1.0f)
{
    constexpr float kStandOut = 1.55f;
    ImVec4 held[8];
    int count = 0;

    for (const ImVec4& colour : front)
        if (count < 8 && Contrast(colour, base) >= kReadable)
            held[count++] = colour;

    ImVec4 best = Mix(base, toward, 0.0f, alpha);

    for (float t = 0.0f; t <= 1.0f; t += 0.02f)
    {
        const ImVec4 mixed = Mix(base, toward, t, alpha);
        bool reads = true;

        for (int i = 0; i < count && reads; i++)
            reads = Contrast(held[i], mixed) >= kReadable;

        if (!reads)
            break;

        best = mixed;

        if (Contrast(mixed, surfaceA) >= kStandOut && Contrast(mixed, surfaceB) >= kStandOut)
            break;
    }

    return best;
}

struct Options
{
    float windowAlpha = 1.0f; // the player's background alpha
    float minAlpha = 1.0f;    // the same, but never under a half: what the panes and inputs sit at
    bool embedded = false;    // inside the Compact view's frame: the frame is the background
};

// The colours drawn outside the style table (cards and the page list in the modern look)
struct Palette
{
    ImVec4 card, cardHeader, cardHeaderHover, cardHeaderActive, navBar, navSelected, navHover, navActive;
};

struct Table
{
    ImVec4 colour[ImGuiCol_COUNT] {};
    bool used[ImGuiCol_COUNT] {};

    ImVec4& operator[](ImGuiCol slot)
    {
        used[slot] = true;
        return colour[slot];
    }
};

inline void Fill(const ThemeColours& theme, const Options& options, Table& c, Palette& palette)
{
    const ImVec4 bg = ToVec(theme.bg, 1.0f), text = ToVec(theme.text, 1.0f), dim = ToVec(theme.dim, 1.0f),
                 accent = ToVec(theme.accent, 1.0f), track = ToVec(theme.track, 1.0f), line = ToVec(theme.line, 1.0f),
                 edge = ToVec(theme.edge, 1.0f), ok = ToVec(theme.ok, 1.0f), warn = ToVec(theme.warn, 1.0f),
                 error = ToVec(theme.error, 1.0f);
    const ImVec4 clear(0.0f, 0.0f, 0.0f, 0.0f), black(0.0f, 0.0f, 0.0f, 1.0f);

    // Every foreground colour a surface has to carry, and the ones a state of a control has to carry
    const auto resting = [&](const ImVec4& base, float t, float alpha = 1.0f)
    { return MixReadable(base, text, t, { text, dim, ok, warn, error }, alpha); };
    const auto lit = [&](const ImVec4& base, float t, float alpha = 1.0f)
    { return MixReadable(base, accent, t, { text }, alpha); };

    // Window < page panes < cards; inputs and buttons sit on the theme's track colour
    const ImVec4 pane = resting(bg, 0.03f);
    const ImVec4 card = resting(bg, 0.07f);
    const ImVec4 popup = resting(bg, 0.08f);
    const float paneAlpha = std::fmin(options.minAlpha + 0.1f, 1.0f);
    const float inputAlpha = std::fmin(options.minAlpha + 0.15f, 1.0f);

    c[ImGuiCol_Text] = text;
    c[ImGuiCol_TextDisabled] = dim;
    c[ImGuiCol_TextLink] = accent;

    c[ImGuiCol_WindowBg] = ImVec4(bg.x, bg.y, bg.z, options.windowAlpha);
    c[ImGuiCol_ChildBg] = options.embedded ? clear : ImVec4(pane.x, pane.y, pane.z, paneAlpha);
    c[ImGuiCol_PopupBg] = options.embedded ? bg : ImVec4(popup.x, popup.y, popup.z, 0.97f);
    c[ImGuiCol_MenuBarBg] = card;
    c[ImGuiCol_DockingEmptyBg] = bg;

    c[ImGuiCol_Border] = options.embedded ? line : edge;
    c[ImGuiCol_BorderShadow] = clear;

    // Fields ImGui draws itself must show on the window and on a card: the theme's track colour, moved off them if
    // needed
    const bool darkTheme = Luminance(bg) < 0.18f;
    const ImVec4 field = StandOut(track, darkTheme ? text : black, bg, card, { text });
    c[ImGuiCol_FrameBg] = ImVec4(field.x, field.y, field.z, options.embedded ? 1.0f : inputAlpha);
    c[ImGuiCol_FrameBgHovered] = lit(field, 0.30f);
    c[ImGuiCol_FrameBgActive] = lit(field, 0.45f);

    c[ImGuiCol_TitleBg] = track;
    c[ImGuiCol_TitleBgActive] = lit(track, 0.30f);
    c[ImGuiCol_TitleBgCollapsed] = ImVec4(track.x, track.y, track.z, 0.75f);

    c[ImGuiCol_ScrollbarBg] = options.embedded ? clear : ImVec4(pane.x, pane.y, pane.z, paneAlpha);
    c[ImGuiCol_ScrollbarGrab] = line;
    c[ImGuiCol_ScrollbarGrabHovered] = dim;
    c[ImGuiCol_ScrollbarGrabActive] = accent;

    // The number a slider shows sits on its handle: the handle only takes as much accent as the number can bear
    c[ImGuiCol_CheckMark] = accent;
    c[ImGuiCol_SliderGrab] = lit(track, 0.50f);
    c[ImGuiCol_SliderGrabActive] = lit(track, 0.70f);
    c[ImGuiCol_InputTextCursor] = text;

    c[ImGuiCol_Button] = track;
    c[ImGuiCol_ButtonHovered] = lit(track, 0.30f);
    c[ImGuiCol_ButtonActive] = lit(track, 0.45f);

    c[ImGuiCol_Header] = lit(card, 0.16f);
    c[ImGuiCol_HeaderHovered] = lit(card, 0.26f);
    c[ImGuiCol_HeaderActive] = lit(card, 0.38f);

    c[ImGuiCol_Separator] = line;
    c[ImGuiCol_SeparatorHovered] = Mix(line, accent, 0.5f);
    c[ImGuiCol_SeparatorActive] = accent;

    c[ImGuiCol_ResizeGrip] = ImVec4(accent.x, accent.y, accent.z, 0.30f);
    c[ImGuiCol_ResizeGripHovered] = ImVec4(accent.x, accent.y, accent.z, 0.70f);
    c[ImGuiCol_ResizeGripActive] = ImVec4(accent.x, accent.y, accent.z, 0.95f);

    c[ImGuiCol_Tab] = track;
    c[ImGuiCol_TabHovered] = lit(track, 0.30f);
    c[ImGuiCol_TabSelected] = lit(track, 0.22f);
    c[ImGuiCol_TabSelectedOverline] = accent;
    c[ImGuiCol_TabDimmed] = card;
    c[ImGuiCol_TabDimmedSelected] = lit(card, 0.16f);
    c[ImGuiCol_TabDimmedSelectedOverline] = edge;

    c[ImGuiCol_DockingPreview] = ImVec4(accent.x, accent.y, accent.z, 0.70f);

    c[ImGuiCol_PlotLines] = accent;
    c[ImGuiCol_PlotLinesHovered] = text;
    c[ImGuiCol_PlotHistogram] = ImVec4(accent.x, accent.y, accent.z, 0.85f);
    c[ImGuiCol_PlotHistogramHovered] = text;

    c[ImGuiCol_TableHeaderBg] = resting(bg, 0.10f);
    c[ImGuiCol_TableBorderStrong] = edge;
    c[ImGuiCol_TableBorderLight] = line;
    c[ImGuiCol_TableRowBg] = clear;

    // The shade of every other table row lets through as much as the colours on a card and on the window still read
    float shade = 0.04f;

    for (; shade > 0.0f; shade -= 0.004f)
    {
        const ImVec4 onCard = Mix(card, text, shade), onWindow = Mix(bg, text, shade);
        bool reads = true;

        for (const ImVec4& colour : { text, dim, ok, warn, error })
            if (Contrast(colour, card) >= kReadable && Contrast(colour, bg) >= kReadable)
                reads = reads && Contrast(colour, onCard) >= kReadable && Contrast(colour, onWindow) >= kReadable;

        if (reads)
            break;
    }

    c[ImGuiCol_TableRowBgAlt] = ImVec4(text.x, text.y, text.z, std::fmax(shade, 0.0f));

    c[ImGuiCol_TreeLines] = line;
    c[ImGuiCol_TextSelectedBg] = ImVec4(accent.x, accent.y, accent.z, 0.38f);
    c[ImGuiCol_DragDropTarget] = ImVec4(accent.x, accent.y, accent.z, 0.90f);
    c[ImGuiCol_NavCursor] = accent;
    c[ImGuiCol_NavWindowingHighlight] = ImVec4(accent.x, accent.y, accent.z, 0.70f);
    c[ImGuiCol_NavWindowingDimBg] = ImVec4(bg.x, bg.y, bg.z, 0.20f);
    c[ImGuiCol_ModalWindowDimBg] = Mix(bg, black, 0.7f, 0.55f);

    palette.card = ImVec4(card.x, card.y, card.z, paneAlpha);
    palette.cardHeader = ImVec4(card.x, card.y, card.z, 0.0f);
    palette.cardHeaderHover = lit(card, 0.16f);
    palette.cardHeaderActive = lit(card, 0.28f);
    palette.navBar = accent;
    palette.navSelected = lit(pane, 0.20f);
    palette.navHover = lit(pane, 0.28f);
    palette.navActive = lit(pane, 0.36f);
}
} // namespace ThemeStyle
