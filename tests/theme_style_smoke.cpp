// A Compact view theme's colours as the full menu's and the side page's ImGui colours (menu/ThemeStyle.h), for every
// theme in themes/. No GPU. Run from the repo root (tools/run_host_tests.ps1 does).
#include "menu/ThemeStyle.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

static int failures = 0;

static void expect(bool ok, const std::string& what)
{
    if (!ok)
    {
        std::printf("FAIL: %s\n", what.c_str());
        failures++;
    }
}

static std::string slurp(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// --name: #rrggbb or #rrggbbaa; everything else in a theme.rcss is none of the colours' business
static void ReadVariables(const std::string& rcss, std::map<std::string, ImU32>& into)
{
    for (size_t at = 0; (at = rcss.find("--", at)) != std::string::npos; at += 2)
    {
        const size_t colon = rcss.find(':', at), end = rcss.find(';', at);

        if (colon == std::string::npos || end == std::string::npos || colon > end)
            continue;

        std::string name = rcss.substr(at + 2, colon - at - 2), value = rcss.substr(colon + 1, end - colon - 1);
        value.erase(0, value.find_first_not_of(' '));

        if (value.size() != 7 && value.size() != 9)
            continue;

        if (value[0] != '#' || value.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
            continue;

        const unsigned long v = std::stoul(value.substr(1), nullptr, 16);
        into[name] = value.size() == 7 ? IM_COL32(v >> 16 & 255, v >> 8 & 255, v & 255, 255)
                                       : IM_COL32(v >> 24 & 255, v >> 16 & 255, v >> 8 & 255, v & 255);
    }
}

// Every theme sits on Tech's colours and only changes what it names
static ThemeColours ColoursOf(const std::string& tech, const std::string& theme)
{
    std::map<std::string, ImU32> v;
    ReadVariables(tech, v);
    ReadVariables(theme, v);
    ThemeColours c;
    c.bg = v["bg"];
    c.text = v["text"];
    c.dim = v["dim"];
    c.accent = v["accent"];
    c.accentText = v["accent-text"];
    c.track = v["track"];
    c.line = v["line"];
    c.edge = v["edge"];
    c.ok = v["ok"];
    c.warn = v["warn"];
    c.error = v["error"];
    return c;
}

static ImVec4 Over(const ImVec4& top, const ImVec4& under)
{
    return ThemeStyle::Mix(under, top, top.w);
}

static bool SameRgb(const ImVec4& a, ImU32 b)
{
    const ImVec4 v = ThemeStyle::ToVec(b, 1.0f);
    return std::fabs(a.x - v.x) < 0.002f && std::fabs(a.y - v.y) < 0.002f && std::fabs(a.z - v.z) < 0.002f;
}

struct Surface
{
    const char* name;
    ImVec4 colour;
    bool resting; // dim text and the status colours sit on it too, not only text
    bool onTrack; // made from the theme's track colour, not from its window
};

static void CheckTheme(const std::string& name, const ThemeColours& theme, bool embedded)
{
    using namespace ThemeStyle;
    Options options;
    options.embedded = embedded;
    Table table;
    Palette palette;
    Fill(theme, options, table, palette);

    const std::string where = name + (embedded ? " (side page)" : "");

    // The theme's own colours come out
    expect(SameRgb(table[ImGuiCol_WindowBg], theme.bg), where + ": window is the theme's bg");
    expect(SameRgb(table[ImGuiCol_Text], theme.text), where + ": text is the theme's text");
    expect(SameRgb(table[ImGuiCol_TextDisabled], theme.dim), where + ": disabled text is the theme's dim");
    expect(SameRgb(table[ImGuiCol_CheckMark], theme.accent), where + ": the check mark is the accent");
    // ImGui's own fields stand out from the window and from a card (about 1.5:1), unless the theme's own text could no
    // longer read on them
    const ImVec4 cardColour = Over(palette.card, ToVec(theme.bg, 1.0f));
    const float fieldVsWindow = Contrast(table[ImGuiCol_FrameBg], ToVec(theme.bg, 1.0f));
    const float fieldVsCard = Contrast(table[ImGuiCol_FrameBg], cardColour);
    expect(fieldVsWindow >= 1.5f && fieldVsCard >= 1.5f,
           where + ": a field stands out from the window (" + std::to_string(fieldVsWindow) + ") and the card (" +
               std::to_string(fieldVsCard) + ")");
    expect(SameRgb(table[ImGuiCol_Button], theme.track), where + ": buttons are the track colour");
    expect(SameRgb(table[ImGuiCol_Separator], theme.line), where + ": separators are the line colour");
    expect(SameRgb(table[ImGuiCol_Border], embedded ? theme.line : theme.edge), where + ": the border");
    expect(SameRgb(palette.navBar, theme.accent), where + ": the page list's bar is the accent");

    // No surface that carries text is the accent: ImGui has one text colour for all of them
    const ImVec4 bg = ToVec(theme.bg, 1.0f), text = ToVec(theme.text, 1.0f), dim = ToVec(theme.dim, 1.0f);
    const ImVec4 colours[] = { text, dim, ToVec(theme.ok, 1.0f), ToVec(theme.warn, 1.0f), ToVec(theme.error, 1.0f) };
    const char* colourNames[] = { "text", "dim", "ok", "warn", "error" };

    const ImVec4 popup = Over(table[ImGuiCol_PopupBg], bg);
    const ImVec4 child = embedded ? bg : Over(table[ImGuiCol_ChildBg], bg);
    const Surface surfaces[] = {
        { "window", bg, true, false },
        { "pane", child, true, false },
        { "card", Over(palette.card, bg), true, false },
        { "popup", popup, true, false },
        { "frame", table[ImGuiCol_FrameBg], false, true }, // text only: it is held to the field standing out
        { "table header", table[ImGuiCol_TableHeaderBg], true, false },
        { "frame hovered", table[ImGuiCol_FrameBgHovered], false, true },
        { "frame active", table[ImGuiCol_FrameBgActive], false, true },
        { "button hovered", table[ImGuiCol_ButtonHovered], false, true },
        { "button pressed", table[ImGuiCol_ButtonActive], false, true },
        { "header", table[ImGuiCol_Header], false, false },
        { "header hovered", table[ImGuiCol_HeaderHovered], false, false },
        { "header pressed", table[ImGuiCol_HeaderActive], false, false },
        { "slider handle", table[ImGuiCol_SliderGrab], false, true },
        { "slider handle pressed", table[ImGuiCol_SliderGrabActive], false, true },
        { "tab hovered", table[ImGuiCol_TabHovered], false, true },
        { "tab selected", table[ImGuiCol_TabSelected], false, true },
        { "title bar", table[ImGuiCol_TitleBgActive], false, true },
        { "card header hovered", palette.cardHeaderHover, false, false },
        { "card header pressed", palette.cardHeaderActive, false, false },
        { "selected page", palette.navSelected, false, false },
        { "page hovered", palette.navHover, false, false },
        { "page pressed", palette.navActive, false, false },
        { "alternate row", Over(table[ImGuiCol_TableRowBgAlt], Over(palette.card, bg)), true, false },
    };

    for (const Surface& surface : surfaces)
    {
        expect(!SameRgb(surface.colour, theme.accent) || SameRgb(bg, theme.accent),
               where + ": " + surface.name + " is the accent colour, which text cannot sit on");

        for (int i = 0; i < 5; i++)
        {
            if (i > 0 && !surface.resting)
                break;

            // A colour that does not read on what the surface is made from is the theme's own fault, not the mixer's
            const float ratio = Contrast(colours[i], surface.colour);
            const bool themeFault =
                Contrast(colours[i], surface.onTrack ? ToVec(theme.track, 1.0f) : bg) < 4.5f;

            if (ratio < 4.5f && !themeFault)
                expect(false, where + ": " + colourNames[i] + " on " + surface.name + " is only " +
                                  std::to_string(ratio) + ":1");
            else if (ratio < 4.5f && !embedded)
                std::printf("NOTE: %s: the theme's own %s on %s is %.2f:1\n", name.c_str(), colourNames[i],
                            surface.name, ratio);
        }
    }

    // The player's background alpha stays the player's
    options.windowAlpha = 0.6f;
    options.minAlpha = 0.6f;
    Table see;
    Palette seePalette;
    Fill(theme, options, see, seePalette);
    expect(std::fabs(see[ImGuiCol_WindowBg].w - 0.6f) < 1e-4f, where + ": background alpha");

    if (!embedded)
        expect(std::fabs(see[ImGuiCol_ChildBg].w - 0.7f) < 1e-4f, where + ": pane alpha follows it");
}

int main(int argc, char** argv)
{
    namespace fs = std::filesystem;
    const std::string tech = slurp("themes/tech/theme.rcss");
    expect(!tech.empty(), "themes/tech/theme.rcss is there (run from the repo root)");

    int themes = 0;

    // An argument names another folder of themes to look at, e.g. personal ones
    for (const auto& entry : fs::directory_iterator(argc > 1 ? argv[1] : "themes"))
    {
        if (!entry.is_directory() || !fs::exists(entry.path() / "theme.rcss"))
            continue;

        const std::string name = entry.path().filename().string();
        const ThemeColours colours = ColoursOf(tech, slurp(entry.path() / "theme.rcss"));
        themes++;

        // The text colour of a theme must read on its own window, or nothing can
        expect(ThemeStyle::Contrast(ThemeStyle::ToVec(colours.text, 1.0f), ThemeStyle::ToVec(colours.bg, 1.0f)) >= 4.5f,
               name + ": text on bg");
        expect(ThemeStyle::Contrast(ThemeStyle::ToVec(colours.accentText, 1.0f),
                                    ThemeStyle::ToVec(colours.accent, 1.0f)) >= 4.5f,
               name + ": accent-text on accent");

        CheckTheme(name, colours, false);
        CheckTheme(name, colours, true);
    }

    expect(themes >= 5, "all the public themes were found");

    // A theme that leaves colours out has Tech's
    const ThemeColours bare = ColoursOf(tech, "body { --accent: #123456; }");
    const ThemeColours techOwn = ColoursOf(tech, "");
    expect(bare.accent == IM_COL32(0x12, 0x34, 0x56, 255) && bare.bg == techOwn.bg && bare.ok == techOwn.ok,
           "a theme that names only its accent keeps Tech's other colours");
    expect(techOwn == ThemeColours(), "the defaults of ThemeColours are Tech's");
    CheckTheme("accent only", bare, false);

    // An accent as bright as the text, and the mixes still read
    const ThemeColours bright = ColoursOf(tech, "body { --accent: #ffffff; }");
    CheckTheme("white accent", bright, false);

    std::puts(failures == 0 ? "PASS" : "FAILED");
    return failures != 0;
}
