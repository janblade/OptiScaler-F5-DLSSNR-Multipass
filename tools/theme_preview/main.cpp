// theme_preview: shows the Compact view's themes without a game, with made-up values.
//   theme_preview.exe [theme folder]                         a window; saving a file in the folder updates it
//   theme_preview.exe [theme folder] --shot out.png [scale]  one picture, no window, no graphics card needed
//   theme_preview.exe [theme folder] --state off|warn|long  with --shot: everything off, warning and error lines, or
//                                                            long numbers and names, to see how a theme copes
//   theme_preview.exe [theme folder] --full [--modern]       a sample of the full menu in the theme's colours (ThemeStyle),
//                                                            with --shot too; --modern: the rounder layout with cards
//   theme_preview.exe <theme folder> --check                 exit code 1 and the reason when the theme has a problem
//   theme_preview.exe <theme folder> --check-full            the same for the full menu: ERROR: / WARNING: lines (a part that
//                                                            would not load, a control that could not be stamped, a colour
//                                                            that does not read on the window, a card or a field)
//   theme_preview.exe <theme folder> --live prefix seconds   no window; runs for the time, writes a picture and prints
//                                                            the problem text each time it changes (for a script that
//                                                            edits the folder meanwhile)
#include "menu/font/Hack_Compressed.h"
#include "menu/font/Inter_Compressed.h"
#include "menu/rml/CompactRules.h"
#include "menu/ThemeStyle.h"
#include "menu/rml/CompactView.h"
#include "menu/rml/FullMenu.h"
#include "menu/rml/ThemedWidgets.h"
#include "menu/MenuPages.h"

#include <imgui/imgui_impl_dx11.h>

#include <d3d11.h>
#include <plutovg.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

static CompactView::State state;
static ThemeColours gColours; // the last full menu colours, for --check-full
static std::vector<std::string> gLog; // the lines CompactView logged, for --check-full
static std::string stateName; // --state: off, warn or long
static ThemeStyle::Palette gPalette;

static LRESULT CALLBACK WndProc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    // The menu's own Win32 code needs the rest of OptiScaler; a preview needs only this much of it
    const auto key = [w](bool down)
    {
        for (const auto& [from, to] : { std::pair { VK_UP, ImGuiKey_UpArrow },
                                        { VK_DOWN, ImGuiKey_DownArrow },
                                        { VK_LEFT, ImGuiKey_LeftArrow },
                                        { VK_RIGHT, ImGuiKey_RightArrow },
                                        { VK_RETURN, ImGuiKey_Enter },
                                        { VK_SPACE, ImGuiKey_Space },
                                        { VK_TAB, ImGuiKey_Tab },
                                        { VK_SHIFT, ImGuiMod_Shift } })
            if (static_cast<int>(w) == from)
                ImGui::GetIO().AddKeyEvent(to, down);
    };

    if (ImGui::GetCurrentContext() != nullptr)
    {
        ImGuiIO& io = ImGui::GetIO();

        switch (message)
        {
        case WM_MOUSEMOVE:
            io.AddMousePosEvent(static_cast<short>(LOWORD(l)), static_cast<short>(HIWORD(l)));
            break;
        case WM_LBUTTONDOWN:
            SetCapture(window);
            io.AddMouseButtonEvent(0, true);
            break;
        case WM_LBUTTONUP:
            ReleaseCapture();
            io.AddMouseButtonEvent(0, false);
            break;
        case WM_MOUSEWHEEL:
            io.AddMouseWheelEvent(0.0f, static_cast<float>(GET_WHEEL_DELTA_WPARAM(w)) / WHEEL_DELTA);
            break;
        case WM_KEYDOWN:
            key(true);
            break;
        case WM_KEYUP:
            key(false);
            break;
        }
    }

    if (message == WM_DESTROY)
        PostQuitMessage(0);

    return DefWindowProcW(window, message, w, l);
}

static float gScaleNow = 1.0f; // the scale of this frame

static CompactView::Actions MakeActions()
{
    CompactView::Actions a;
    a.setNr = [](bool on) { state.nrOn = on; };
    a.setRunAt = [](int v) { state.runAt = v; };
    a.setStyle = [](int v) { state.style = v; };
    a.setLuts = [](bool on) { state.lutsOn = on; };
    a.setLutStrength = [](float v) { state.lutStrength = v; };
    a.resetLutStrength = [] { state.lutStrength = 1.0f; };
    a.setPreset = [](int v) { state.preset = v; };
    a.setIntensity = [](float v) { state.intensity = v; };
    a.setResolution = [](float v) { state.resolution = v; };
    a.setFg = [](bool on) { state.fgOn = on; };
    a.setMultiplier = [](int v) { state.multiplier = v; };
    a.setFpsLimit = [](float v) { state.fpsLimit = v; };
    a.toggleMore = [](CompactView::More m) { state.more = state.more == m ? CompactView::More::None : m; };
    a.closeSide = [] { state.more = CompactView::More::None; };
    a.drawSide = []
    {
        // The menu does the same: its side page's controls are the theme's, at the menu's scale
        const FullMenu::SideHost host(gScaleNow);
        static bool box = true;
        static float value = 1.0f;
        static int pick = 1;
        static char text[32] = "Hello";

        for (int i = 0; i < 8; i++)
        {
            ImGui::PushID(i);
            ImGui::SeparatorText("Section");
            Ui::Checkbox("Auto skin mask", &box);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
            Ui::SliderFloat("Local structure", &value, 0.0f, 2.0f);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
            Ui::Combo("Style", &pick, "Standard\0Natural\0Cinematic\0");
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
            Ui::InputText("Name", text, sizeof(text));
            Ui::Button("Apply");
            ImGui::SameLine();
            Ui::Button("Natural", {}, pick == 1);
            ImGui::PopID();
        }
    };
    a.resetIntensity = [] { state.intensity = 1.0f; };
    a.resetResolution = [] { state.resolution = 100.0f; };
    a.resetFpsLimit = [] { state.fpsLimit = 0.0f; };
    a.fullMenu = a.save = [] {};
    a.close = [] { PostQuitMessage(0); };
    return a;
}

static void UpdateState()
{
    const std::string times = std::to_string(state.multiplier) + "X";
    state.realFps = "40";
    state.generating = state.fgOn;
    state.shownFps = std::to_string(40 * state.multiplier);
    state.nrTip = "Runs the model on the game's picture.";
    state.nrStatus = state.nrOn ? "Running - 7.20 ms elapsed" : "Off";
    state.nrTone = state.nrOn ? CompactView::Tone::Ok : CompactView::Tone::Plain;
    state.presets = { "Default", "Preset A", "Preset B" };
    state.fgCanSwitch = true;
    state.fgStatus = state.fgOn ? "F5Low: generating " + times : "Off";
    state.fgTone = state.fgOn ? CompactView::Tone::Ok : CompactView::Tone::Plain;
    state.multipliers = { 2, 3, 4, 5, 6 };
    state.sideTitle = "Passes & Colour";
    state.lutName = "ARRILogC4AWG4-to-Kodak 2383 D65";
    state.lutRest = "+ 1 more";

    if (stateName == "warn")
    {
        state.nrStatus = "Could not start: not enough video memory";
        state.nrTone = CompactView::Tone::Error;
        state.fgStatus = "No output: Optical F5Low needs the game's depth";
        state.fgTone = CompactView::Tone::Warn;
        state.lutName = "LUT file not found";
        state.lutRest.clear();
        state.lutTone = CompactView::Tone::Warn;
        state.notice = "Not enough video memory: the model runs smaller";
        state.capLine = "120 shown = 40 real at 3X";
    }
    else if (stateName == "long")
    {
        state.realFps = "1234";
        state.shownFps = "9999";
        state.nrStatus = "Running - 117.20 ms elapsed, 3 passes, model 3840 x 2160 at 200%";
        state.presets = { "A preset with a very long name that goes on and on", "Preset A", "Preset B" };
        state.resolutionLabel = "Model resolution (Auto, scaled by the game)";
        state.fgStatus = "Optical F5Low: generating 6X with XeFG Tensor at 3840 x 2160";
        state.multipliers = { 2, 3, 4, 5, 6, 7, 8 };
        state.lutName = "ARRILogC4AWG4-to-Kodak 2383 D65 with a long file name that cannot fit.cube";
        state.lutRest = "+ 12 more";
        state.capLine = "1000 shown = 125 real at 8X";
        state.sideTitle = "Passes & Colour for a very long page name";
        state.notice = "A long notice line that has to wrap over more than one line of the panel at scale one";
    }
}

// The full menu's style for the theme: the colours come from ThemeStyle, as in the menu. The sizes are the two layouts
// the menu has (menu_common.cpp ApplyThemeStyle), written out again here.
static void ApplyFullStyle(const ThemeColours& colours, bool modern, float scale)
{
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle();

    if (modern)
    {
        style.WindowRounding = 8.0f;
        style.ChildRounding = 6.0f;
        style.FrameRounding = 5.0f;
        style.PopupRounding = 6.0f;
        style.ScrollbarRounding = 6.0f;
        style.GrabRounding = 4.0f;
        style.TabRounding = 5.0f;
        style.WindowPadding = ImVec2(12.0f, 10.0f);
        style.FramePadding = ImVec2(8.0f, 5.0f);
        style.ItemSpacing = ImVec2(8.0f, 6.0f);
        style.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
        style.ChildBorderSize = 0.0f;
        style.FrameBorderSize = 0.0f;
        style.ScrollbarSize = 8.0f;
    }
    else
    {
        style.WindowRounding = 2.0f;
        style.ChildRounding = 1.0f;
        style.FrameRounding = 2.0f;
        style.PopupRounding = 2.0f;
        style.ScrollbarRounding = 2.0f;
        style.GrabRounding = 2.0f;
        style.TabRounding = 2.0f;
        style.WindowPadding = ImVec2(8.0f, 8.0f);
        style.FramePadding = ImVec2(4.0f, 3.0f);
        style.ItemSpacing = ImVec2(8.0f, 4.0f);
        style.ItemInnerSpacing = ImVec2(4.0f, 4.0f);
        style.ChildBorderSize = 1.0f;
        style.ScrollbarSize = 10.0f;
    }

    style.WindowBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.GrabMinSize = 10.0f;
    style.ScaleAllSizes(scale);

    ThemeStyle::Options options;
    options.windowAlpha = 0.99f; // the menu's default
    options.minAlpha = 0.99f;
    ThemeStyle::Table table;
    ThemeStyle::Palette palette;
    ThemeStyle::Fill(colours, options, table, palette);

    for (int slot = 0; slot < ImGuiCol_COUNT; slot++)
        if (table.used[slot])
            style.Colors[slot] = table.colour[slot];

    gPalette = palette;
}

// Settings of the full sample from the command line
struct FullOptions
{
    bool both = false;     // --both: the Compact panel is drawn as well
    bool plain = false;    // --plain: the colours only, no frame and no stamps
    bool stamps = true;    // --parts off: the frame without stamps (what the stamps cost)
    bool modern = false;
    bool popup = false;    // --popup: an open list and a tooltip beside the window
    bool heavy = false;    // --heavy: the gate's page, 60 checkboxes, 40 sliders, 30 buttons, 15 lists, 10 text fields
    bool heavyOld = false; // --heavy-old: the same without the lists and text fields
    int hover = -1;        // --hover check|slider|button: the pointer rests on that control
    ImVec2 size { 960.0f, 680.0f }; // the window, dp
};

static FullOptions gFull;

// Where the sample's things were drawn this frame, for the scripted input check
struct FullSeen
{
    ImVec2 pos {}, size {};
    CompactView::Rect title {}, nav {}, page {}, foot {};
    CompactView::Rect row[4] {}; // the first rows of the page list
    int pageNow = 0;
    bool framed = false;
};

static FullSeen gSeen;
static const char* kNavPages[] = { "Upscaler", "Frame Generation", "Framerate" };
static const char* kNrPages[] = { "Optical F5Low", "Status & Presets", "NR Options", "NR Input", "NR Output", "Passes & Colour", "Kernels", "Compare & Debug" };
static const char* kLastPages[] = { "F5LUT", "Image", "Overlay & Look", "Input", "Misc", "Plugins", "Notifications", "Status" };

// A card as the menu makes it (menu_common.h ScopedCollapsingHeader), with the header through FullMenu
struct SampleCard
{
    static inline int depth = 0;
    bool open = false;

    SampleCard(const char* label, bool modern, float scale, ImGuiTreeNodeFlags flags = 0)
    {
        ImGui::PushID(label);
        const bool card = depth == 0;
        ImGuiChildFlags childFlags = ImGuiChildFlags_AutoResizeY;

        if (card)
        {
            childFlags |= ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders;
            ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
        }

        if (modern)
            ImGui::PushStyleColor(ImGuiCol_ChildBg, card ? gPalette.card : ImVec4(0, 0, 0, 0));

        ImGui::BeginChild("##card", { 0, 0 }, childFlags, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        if (modern)
            ImGui::PopStyleColor();

        if (card)
            ImGui::PopStyleVar();

        const bool cardColours = card && modern;

        if (cardColours)
        {
            ImGui::PushStyleColor(ImGuiCol_Header, gPalette.cardHeader);
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, gPalette.cardHeaderHover);
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, gPalette.cardHeaderActive);
        }

        open = FullMenu::Header(label, flags, FullMenu::Framed() && gFull.stamps, scale);

        if (cardColours)
            ImGui::PopStyleColor(3);

        depth++;
    }

    ~SampleCard()
    {
        depth--;
        ImGui::EndChild();
        ImGui::PopID();
    }
};

// The page list as the menu makes it: tree rows, the Neural Rendering group open
static void SampleNav(float scale, bool modern, int& page, bool& nrOpen)
{
    const bool stamped = FullMenu::Framed() && gFull.stamps;
    int index = 0, seen = 0;

    const auto row = [&](const char* label, bool indent)
    {
        const int mine = index++;
        const FullMenu::Hidden hidden(stamped);

        if (stamped)
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, FullMenu::PaddingFor(FullRules::kNavRowDp, scale));

        ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                                     ImGuiTreeNodeFlags_SpanAvailWidth | (stamped ? ImGuiTreeNodeFlags_FramePadding : 0) |
                                     (page == mine ? ImGuiTreeNodeFlags_Selected : 0));

        if (stamped)
            ImGui::PopStyleVar();

        if (ImGui::IsItemActivated())
            page = mine;

        if (seen < 4)
            gSeen.row[seen++] = { ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };

        CompactView::States states;
        states.on = page == mine;
        states.indent = indent;
        hidden.Stamp(CompactView::Part::NavRow, label, states);

        if (!stamped && modern && page == mine)
        {
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddRectFilled(min, { min.x + 3.0f * scale, max.y },
                                                      ImGui::ColorConvertFloat4ToU32(gPalette.navBar), 1.5f * scale);
        }
    };

    if (stamped)
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { ImGui::GetStyle().ItemSpacing.x, 0.0f });

    if (modern && !stamped)
    {
        ImGui::PushStyleColor(ImGuiCol_Header, gPalette.navSelected);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, gPalette.navHover);
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, gPalette.navActive);
    }

    for (const char* label : kNavPages)
        row(label, false);

    // The group: the arrow toggles it (the label picks its first page)
    ImGui::SetNextItemOpen(nrOpen);
    {
        const FullMenu::Hidden hidden(stamped);

        if (stamped)
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, FullMenu::PaddingFor(FullRules::kNavRowDp, scale));

        const bool open = ImGui::TreeNodeEx("Neural Rendering", ImGuiTreeNodeFlags_OpenOnArrow |
                                                                    ImGuiTreeNodeFlags_SpanAvailWidth |
                                                                    (stamped ? ImGuiTreeNodeFlags_FramePadding : 0));

        if (stamped)
            ImGui::PopStyleVar();

        if (ImGui::IsItemToggledOpen())
            nrOpen = open;

        CompactView::States states;
        states.fold = open ? 2 : 1;
        hidden.Stamp(CompactView::Part::NavRow, "Neural Rendering", states);
        index++;

        if (open)
        {
            for (const char* label : kNrPages)
                row(label, true);

            ImGui::TreePop();
        }
        else
            index += 8;
    }

    for (const char* label : kLastPages)
        row(label, false);

    if (modern && !stamped)
        ImGui::PopStyleColor(3);

    if (stamped)
        ImGui::PopStyleVar();
}

// --check-full: the colours of the full menu against the surfaces they sit on. A colour the theme itself cannot read on
// its own window is the theme's business (the ordinary check says so); the rest are warnings with the ratio.
static int CheckFullColours(const ThemeColours& colours)
{
    ThemeStyle::Options options;
    ThemeStyle::Table table;
    ThemeStyle::Palette palette;
    ThemeStyle::Fill(colours, options, table, palette);
    const ImVec4 bg = ThemeStyle::ToVec(colours.bg, 1.0f);
    const auto over = [&](ImVec4 top) { return ThemeStyle::Mix(bg, top, top.w); };
    struct Surface
    {
        const char* name;
        ImVec4 colour;
        bool all; // the status colours and dim text too, not only text
    };
    const Surface surfaces[] = { { "the window", bg, true }, { "a card", over(palette.card), true },
                                 { "a field", over(table[ImGuiCol_FrameBg]), false } };
    const struct
    {
        const char* name;
        ImU32 colour;
    } texts[] = { { "text", colours.text }, { "dim", colours.dim }, { "ok", colours.ok }, { "warn", colours.warn },
                  { "error", colours.error } };
    int warnings = 0;

    for (const Surface& surface : surfaces)
        for (int i = 0; i < 5; i++)
        {
            if (i > 0 && !surface.all)
                break;

            const ImVec4 front = ThemeStyle::ToVec(texts[i].colour, 1.0f);
            const float ratio = ThemeStyle::Contrast(front, surface.colour);

            // Only what reads on the plain window is held to the other surfaces
            if (ratio < 4.5f && ThemeStyle::Contrast(front, bg) >= 4.5f)
            {
                std::printf("WARNING: %s on %s is %.1f:1, it needs 4.5\n", texts[i].name, surface.name, ratio);
                warnings++;
            }
        }

    return warnings;
}

// The full menu's window as the menu draws it: the frame (when there is one), the page list, a page of cards with one of
// every kind of control, the plots and the bottom bar
// The controls of the sample page: where they were drawn and their values, for the pictures and the scripted check
enum CtlName
{
    kCheckOff, kCheckOn, kCheckGrey, kSlider, kSliderTyped, kSliderKey, kSliderGrey, kButton, kButtonGrey, kSmall,
    kHoverCheck, kHoverSlider, kHoverButton, kCombo, kText, kChoiceA, kChoiceB, kSliderInt, kPick, kCtlCount
};
static const char* kCtlNames[kCtlCount] = { "check_off", "check_on", "check_grey", "slider", "slider_typed", "slider_key",
                                            "slider_grey", "button", "button_grey", "small", "hover_check", "hover_slider",
                                            "hover_button", "combo", "text", "choice_a", "choice_b", "slider_int", "pick" };

struct CtlSeen
{
    ImRect rect[kCtlCount] {};
    ImRect track[kCtlCount] {}, grab[kCtlCount] {}; // sliders only, from Ui::seen
    float fillEnd[kCtlCount] {};                     // sliders only: where the filled part ends
    ImRect listItem[3] {};                           // the open list's items
    bool hovered[kCtlCount] {}, edited[kCtlCount] {}; // what ImGui said of the item right after the control (edited: ever)
    bool rectSame[kCtlCount] {};                      // GetItemRect was the control's own rectangle
};

struct CtlValues
{
    bool off = false, on = true, hover = false, grey = false, greyOn = true;
    float intensity = 0.62f, typed = 0.3f, key = 1.0f, greySlider = 0.8f, hoverSlider = 0.4f, narrow = 40.0f;
    int zoom = 6, clicks = 0, greyClicks = 0, smallClicks = 0;
    int list = 0, choice = 0, pick = 1, pickChanges = 0;
    char text[32] = "Hello";
};

static CtlSeen gCtl;
static CtlValues gVal;
static float gLiveScale = 0.0f; // the script changes the scale while the window runs (0 = as asked)

static void SampleControls(float scale)
{
    const auto note = [](int k, bool slider = false)
    {
        gCtl.rect[k] = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        gCtl.hovered[k] = ImGui::IsItemHovered();
        gCtl.edited[k] |= ImGui::IsItemDeactivatedAfterEdit();

        if (slider)
        {
            gCtl.track[k] = Ui::seen.track;
            gCtl.grab[k] = Ui::seen.grab;
            gCtl.fillEnd[k] = Ui::seen.fillEnd;
        }
    };
    const auto slider = [&](const char* label, float* value, float lo, float hi, const char* format, int k, float width = 260.0f)
    {
        Ui::seen = {};
        ImGui::SetNextItemWidth(width * scale);
        Ui::SliderFloat(label, value, lo, hi, format);
        note(k, true);
    };

    Ui::Checkbox("Off", &gVal.off);
    note(kCheckOff);
    ImGui::SameLine();
    Ui::Checkbox("On", &gVal.on);
    note(kCheckOn);
    ImGui::SameLine();
    Ui::Checkbox("Hover", &gVal.hover);
    note(kHoverCheck);
    ImGui::SameLine();
    ImGui::BeginDisabled();
    Ui::Checkbox("Greyed", &gVal.grey);
    note(kCheckGrey);
    ImGui::SameLine();
    Ui::Checkbox("Greyed on", &gVal.greyOn);
    ImGui::EndDisabled();

    slider("Intensity", &gVal.intensity, 0.0f, 2.0f, "%.2f", kSlider);
    slider("Typed", &gVal.typed, 0.0f, 2.0f, "%.2f", kSliderTyped);
    slider("Keyboard", &gVal.key, 0.0f, 2.0f, "%.2f", kSliderKey);
    slider("Hover##slider", &gVal.hoverSlider, 0.0f, 1.0f, "%.2f", kHoverSlider);
    ImGui::BeginDisabled();
    slider("Greyed##slider", &gVal.greySlider, 0.0f, 1.0f, "%.2f", kSliderGrey);
    ImGui::EndDisabled();

    ImGui::SetNextItemWidth(100.0f * scale);
    Ui::SliderFloat("Narrow", &gVal.narrow, 0.0f, 100.0f, "%.0f%%");
    Ui::seen = {};
    ImGui::SetNextItemWidth(260.0f * scale);
    Ui::SliderInt("Zoom", &gVal.zoom, 2, 20, "%dx");
    note(kSliderInt, true);

    // A list, a text field and a row of choices
    {
        static const char* const items[] = { "First", "Second", "Third" };
        ImGui::SetNextItemWidth(260.0f * scale);
        gCtl.rect[kCombo] = ImRect(ImGui::GetCursorScreenPos(), ImGui::GetCursorScreenPos() + ImVec2(260.0f * scale, ImGui::GetFrameHeight()));

        const bool listOpen = Ui::BeginCombo("List", items[gVal.list]);
        gCtl.hovered[kCombo] = ImGui::IsItemHovered();

        if (listOpen)
        {
            for (int i = 0; i < 3; i++)
            {
                if (ImGui::Selectable(items[i], i == gVal.list))
                    gVal.list = i;

                gCtl.listItem[i] = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            }

            ImGui::EndCombo();
        }

        // Ui::Combo returns true only when another item was picked
        ImGui::SetNextItemWidth(260.0f * scale);
        gCtl.rect[kPick] = ImRect(ImGui::GetCursorScreenPos(), ImGui::GetCursorScreenPos() + ImVec2(260.0f * scale, ImGui::GetFrameHeight()));

        if (Ui::Combo("Pick", &gVal.pick, items, 3))
            gVal.pickChanges++;

        ImGui::SetNextItemWidth(260.0f * scale);
        Ui::InputText("Text", gVal.text, sizeof(gVal.text));
        note(kText);

        if (Ui::Button("Standard", {}, gVal.choice == 0))
            gVal.choice = 0;

        note(kChoiceA);
        ImGui::SameLine();

        if (Ui::Button("Natural", {}, gVal.choice == 1))
            gVal.choice = 1;

        note(kChoiceB);
    }

    // Fields that stay ImGui's own: they have to show inside a card in every theme
    static int radio = 0, stepped = 4;
    static float drag = 0.5f, colour[3] = { 0.9f, 0.5f, 0.1f };
    ImGui::RadioButton("Radio A", &radio, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Radio B", &radio, 1);
    ImGui::SetNextItemWidth(260.0f * scale);
    ImGui::DragFloat("Drag", &drag, 0.01f, 0.0f, 1.0f, "%.2f");
    ImGui::SetNextItemWidth(260.0f * scale);
    ImGui::InputInt("Input +/-", &stepped);
    ImGui::SetNextItemWidth(260.0f * scale);
    ImGui::ColorEdit3("Colour", colour);

    if (Ui::Button("Save Settings"))
        gVal.clicks++;

    note(kButton);
    ImGui::SameLine();

    if (Ui::SmallButton("Small"))
        gVal.smallClicks++;

    note(kSmall);
    ImGui::SameLine();
    Ui::Button("Hover##button");
    note(kHoverButton);
    ImGui::SameLine();
    ImGui::BeginDisabled();

    if (Ui::Button("Greyed##button"))
        gVal.greyClicks++;

    note(kButtonGrey);
    ImGui::EndDisabled();
}

// The gate's page: 60 checkboxes, 40 sliders of four widths and 30 buttons, all on the screen at once
static void HeavyPage(float scale)
{
    static bool boxes[60];
    static float sliders[40];
    static int clicks = 0;
    char label[48];

    for (int i = 0; i < 60; i++)
    {
        std::snprintf(label, sizeof(label), "Option %d", i + 1);
        Ui::Checkbox(label, &boxes[i]);

        if (i % 6 != 5)
            ImGui::SameLine(0.0f, 14.0f * scale);
    }

    const float widths[4] = { 100.0f, 160.0f, 240.0f, 320.0f };

    for (int i = 0; i < 40; i++)
    {
        std::snprintf(label, sizeof(label), "S%d", i + 1);
        ImGui::SetNextItemWidth(widths[i % 4] * scale);
        Ui::SliderFloat(label, &sliders[i], 0.0f, 2.0f, "%.2f");

        if (i % 4 != 3)
            ImGui::SameLine(0.0f, 14.0f * scale);
    }

    for (int i = 0; i < 30; i++)
    {
        std::snprintf(label, sizeof(label), "%s %d", i % 3 == 0 ? "Apply" : i % 3 == 1 ? "Reset all" : "Go", i + 1);

        if (Ui::Button(label))
            clicks++;

        if (i % 10 != 9)
            ImGui::SameLine(0.0f, 10.0f * scale);
    }

    // --heavy-old is the earlier mix (no lists, no text fields), to compare numbers with it
    if (gFull.heavyOld)
        return;

    static int picks[15];
    static char texts[10][32] = {};
    static const char* const items[] = { "First", "Second", "Third", "Fourth" };

    for (int i = 0; i < 15; i++)
    {
        std::snprintf(label, sizeof(label), "List %d", i + 1);
        ImGui::SetNextItemWidth(160.0f * scale);
        Ui::Combo(label, &picks[i], items, 4);

        if (i % 3 != 2)
            ImGui::SameLine(0.0f, 14.0f * scale);
    }

    for (int i = 0; i < 10; i++)
    {
        std::snprintf(label, sizeof(label), "Text %d", i + 1);
        ImGui::SetNextItemWidth(160.0f * scale);
        Ui::InputText(label, texts[i], sizeof(texts[i]));

        if (i % 3 != 2)
            ImGui::SameLine(0.0f, 14.0f * scale);
    }
}

static void DrawFullWindow(const ThemeColours& colours, const CompactView::Look& look, float scale, ImVec2 screen)
{
    static bool on = true, off = false, radio = true, nrOpen = true;
    static float value = 0.62f, value2 = 1.0f;
    static int pick = 1, page = 9;
    static char text[64] = "Local structure";
    static float plot[120];
    const ImVec4 ok = ThemeStyle::ToVec(colours.ok), warn = ThemeStyle::ToVec(colours.warn),
                 error = ThemeStyle::ToVec(colours.error), accent = ThemeStyle::ToVec(colours.accent);
    const bool modern = gFull.modern;

    for (int i = 0; i < 120; i++)
        plot[i] = 16.0f + 3.0f * std::sin(static_cast<float>(i) * 0.3f);

    const ImVec2 wanted { gFull.size.x * scale, gFull.size.y * scale };
    static ImVec2 lastSize {};

    if (lastSize.x <= 0.0f)
        lastSize = wanted;

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                             ImGuiWindowFlags_NoScrollWithMouse;
    const bool framed = FullMenu::Before(!gFull.plain, look, lastSize, "F5", "v0.1.42 - game.exe - A Game With Any <Name> & More",
                                         flags);
    ImGui::SetNextWindowSizeConstraints({ 640.0f * scale, 420.0f * scale }, { screen.x * 0.95f, screen.y * 0.95f });
    ImGui::SetNextWindowSize(wanted, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos({ 24.0f * scale, 24.0f * scale }, ImGuiCond_FirstUseEver);
    const bool open = ImGui::Begin("F5 v0.1.42 - game.exe - A Game", nullptr, flags);
    FullMenu::Opened(open);
    gSeen.framed = framed;

    if (open)
    {
        lastSize = ImGui::GetWindowSize();
        gSeen.pos = ImGui::GetWindowPos();
        gSeen.size = lastSize;

        // The header messages
        const float noticeTop = ImGui::GetCursorScreenPos().y;
        ImGui::TextColored(warn, "Not used here: the game's picture is already tone mapped.");
        FullMenu::NoteNotice(noticeTop, ImGui::GetCursorScreenPos().y);

        static float footMeasured = 0.0f; // as the menu does: what the footer took last frame
        const float footerHeight = footMeasured > 0.0f ? footMeasured : 126.0f * scale;
        const float body = std::max(ImGui::GetContentRegionAvail().y - footerHeight - ImGui::GetStyle().ItemSpacing.y - 2.0f,
                                    120.0f * scale);
        const ImGuiChildFlags paneFlags = ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened |
                                          (modern ? ImGuiChildFlags_AlwaysUseWindowPadding : 0);

        if (framed)
            FullMenu::PushPaneColours();

        const bool navOpen = ImGui::BeginChild("nav", { 190.0f * scale, body }, paneFlags);

        if (framed)
            FullMenu::PopPaneColours();

        if (navOpen)
            SampleNav(scale, modern, page, nrOpen);

        ImGui::EndChild();
        const ImVec2 navMin = ImGui::GetItemRectMin(), navMax = ImGui::GetItemRectMax();
        ImGui::SameLine();

        if (framed)
            FullMenu::PushPaneColours();

        const bool pageOpen = ImGui::BeginChild("page", { 0.0f, body }, paneFlags);

        if (framed)
            FullMenu::PopPaneColours();

        if (pageOpen && gFull.heavy)
            HeavyPage(scale);
        else if (pageOpen)
        {
            {
                SampleCard card("Controls", modern, scale, ImGuiTreeNodeFlags_DefaultOpen);

                if (card.open)
                    SampleControls(scale);
            }

            {
                SampleCard card("Passes & Colour", modern, scale, ImGuiTreeNodeFlags_DefaultOpen);

                if (card.open)
                {
                    Ui::Checkbox("Enable Neural Rendering", &on);
                    ImGui::SameLine();
                    Ui::Checkbox("Off##page", &off);
                    ImGui::SameLine();
                    ImGui::RadioButton("Radio", radio);
                    ImGui::SetNextItemWidth(260.0f * scale);
                    Ui::SliderFloat("Intensity##page", &value, 0.0f, 2.0f);
                    ImGui::SetNextItemWidth(260.0f * scale);
                    Ui::SliderFloat("Model resolution", &value2, 0.25f, 2.0f, "%.0f%%");
                    ImGui::SetNextItemWidth(260.0f * scale);
                    ImGui::InputText("Name", text, sizeof(text));
                    ImGui::SetNextItemWidth(260.0f * scale);
                    ImGui::Combo("Preset", &pick, "Default\0Preset A\0Preset B\0");
                    Ui::Button("Save Settings##page");
                    ImGui::SameLine();
                    Ui::SmallButton("Small##page");
                    ImGui::TextColored(ok, "Running - 7.20 ms elapsed");
                    ImGui::TextColored(error, "Could not start: not enough video memory");
                    ImGui::TextDisabled("Dim: a note under a control");
                    ImGui::TextColored(accent, "Accent: a link or a mark");

                    SampleCard nested("Advanced", modern, scale);

                    if (nested.open)
                    {
                        ImGui::BeginDisabled();
                        Ui::Checkbox("Disabled box", &on);
                        ImGui::EndDisabled();
                        ImGui::ProgressBar(0.6f, { 260.0f * scale, 0 }, "Loading 60%");
                    }
                }
            }

            {
                SampleCard card("Another section (closed)", modern, scale);
            }

            {
                SampleCard card("Frame generation", modern, scale, ImGuiTreeNodeFlags_DefaultOpen);

                if (card.open)
                {
                    ImGui::TextWrapped("Wrapped text in the plain colour, long enough to need a second line so the line height and "
                                       "the colour can be judged next to the lines above.");

                    if (ImGui::BeginTable("table", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders))
                    {
                        ImGui::TableSetupColumn("Time");
                        ImGui::TableSetupColumn("Type");
                        ImGui::TableSetupColumn("Message");
                        ImGui::TableHeadersRow();

                        for (int row = 0; row < 3; row++)
                        {
                            ImGui::TableNextRow();
                            ImGui::TableNextColumn();
                            ImGui::Text("12:0%d", row);
                            ImGui::TableNextColumn();
                            ImGui::TextColored(row == 1 ? warn : row == 2 ? error : ok,
                                               row == 1 ? "Warning" : row == 2 ? "Error" : "Success");
                            ImGui::TableNextColumn();
                            ImGui::TextUnformatted("A line of the history");
                        }

                        ImGui::EndTable();
                    }
                }
            }

            {
                SampleCard card("Input", modern, scale);
            }
        }

        ImGui::EndChild();
        const ImVec2 pageMin = ImGui::GetItemRectMin(), pageMax = ImGui::GetItemRectMax();

        gSeen.nav = { navMin, navMax };
        gSeen.page = { pageMin, pageMax };
        gSeen.pageNow = page;

        if (framed)
            FullMenu::NotePanes(navMin, navMax, pageMin, pageMax);

        // The footer: plots, then the bottom bar
        const float footTop = ImGui::GetCursorScreenPos().y;
        gSeen.foot = { { gSeen.pos.x, footTop }, { gSeen.pos.x + gSeen.size.x, gSeen.pos.y + gSeen.size.y } };
        FullMenu::FootBegin();

        if (!framed)
        {
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
        }

        if (ImGui::BeginTable("plots", 2, ImGuiTableFlags_SizingStretchSame))
        {
            ImGui::TableNextColumn();
            ImGui::Text("FrameTime");
            ImGui::PlotLines("  16.50 ms /   60.6 fps", plot, 120);
            ImGui::TableNextColumn();
            ImGui::Text("Upscaler");
            ImGui::PlotLines("   3.10 ms", plot, 120);
            ImGui::EndTable();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::Text("1280x720 -> 2560x1440 (2.0) 4102");
        ImGui::SameLine(0.0f, 20.0f * scale);
        ImGui::Button("Compact");
        ImGui::SameLine();
        ImGui::Button("Save Settings");
        ImGui::SameLine();
        ImGui::Button("Close");
        FullMenu::FootEnd();
        footMeasured = ImGui::GetCursorScreenPos().y - footTop;

        gSeen.title = { { gSeen.pos.x, gSeen.pos.y }, { gSeen.pos.x + gSeen.size.x, gSeen.pos.y + 36.0f * scale } };

        FullMenu::Closing(footTop);
        ImGui::End();
    }

    if (!gFull.popup)
        return;

    // An open list and a tooltip, at fixed places so a picture shows them
    const ImVec2 where = { screen.x - 250.0f * scale, 90.0f * scale };
    ImGui::SetNextWindowPos(where);
    ImGui::SetNextWindowSize({ 220.0f * scale, 0.0f });
    ImGui::Begin("##list", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs);
    ImGui::Selectable("Default", false);
    ImGui::Selectable("Preset A", true);
    ImGui::Selectable("Preset B", false);
    ImGui::End();
}

// Scripted mouse and keyboard for --test-input: drags from empty spots of the title, the page list, the page and the
// footer, a resize by the corner, a click on a page list row, and the keyboard through the rows. Prints one line each
// and counts what failed.
struct InputScript
{
    int step = 0, wait = 0, failures = 0;
    ImVec2 from {}, start {}, startSize {};
    int candidate = 0;
    bool pressed = false;
    int moves = 0;
    float scale = 1.0f;

    void Move(ImVec2 to) { ImGui::GetIO().AddMousePosEvent(to.x, to.y); }

    void Fail(const char* what)
    {
        std::printf("FAIL: %s\n", what);
        failures++;
    }

    // Spots to try for a region, empty ones are found by asking ImGui whether an item is hovered there
    std::vector<ImVec2> Spots(int region) const
    {
        const float s = scale;
        const ImVec2 p = gSeen.pos, z = gSeen.size;

        switch (region)
        {
        case 0: // title
            return { { p.x + z.x * 0.5f, p.y + 12.0f * s }, { p.x + z.x * 0.4f, p.y + 18.0f * s }, { p.x + z.x * 0.7f, p.y + 16.0f * s } };
        case 1: // page list
            return { { gSeen.nav.min.x + 30.0f * s, gSeen.nav.max.y - 6.0f * s },
                     { gSeen.nav.max.x - 4.0f * s, gSeen.nav.min.y + 120.0f * s },
                     { gSeen.nav.min.x + 4.0f * s, gSeen.nav.max.y - 14.0f * s } };
        case 2: // page
            return { { gSeen.page.max.x - 40.0f * s, gSeen.page.min.y + 60.0f * s },
                     { gSeen.page.max.x - 40.0f * s, gSeen.page.min.y + 140.0f * s },
                     { gSeen.page.max.x - 14.0f * s, gSeen.page.max.y - 14.0f * s },
                     { gSeen.page.max.x - 100.0f * s, gSeen.page.max.y - 30.0f * s } };
        default: // footer
            return { { p.x + z.x - 40.0f * s, gSeen.foot.min.y + 14.0f * s }, { p.x + z.x * 0.5f, p.y + z.y - 30.0f * s },
                     { p.x + z.x - 60.0f * s, p.y + z.y - 40.0f * s }, { p.x + z.x * 0.6f, gSeen.foot.min.y + 40.0f * s } };
        }
    }

    // Called after the sample is drawn in a frame; true when the script is over
    bool Run(int frame)
    {
        static const char* names[] = { "title", "page list", "page", "footer" };
        static int frameStart = -1;

        if (wait > 0)
        {
            wait--;
            return false;
        }

        if (frameStart < 0)
            frameStart = frame;

        if (step < 4 * 6)
        {
            const int region = step / 6, phase = step % 6;
            const auto spots = Spots(region);

            switch (phase)
            {
            case 0: // go to the next spot that has no item under it
                if (candidate >= static_cast<int>(spots.size()))
                {
                    std::printf("FAIL: no empty spot found in the %s\n", names[region]);
                    failures++;
                    candidate = 0;
                    step += 6 - phase;
                    break;
                }

                Move(spots[candidate]);
                wait = 2;
                step++;
                break;
            case 1:
                if (ImGui::IsAnyItemHovered() || !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow))
                {
                    candidate++;
                    step--;
                    break;
                }

                start = gSeen.pos;
                from = spots[candidate];
                ImGui::GetIO().AddMouseButtonEvent(0, true);
                wait = 2;
                moves = 0;
                step++;
                break;
            case 2:
                Move({ from.x + 12.0f * (moves + 1), from.y + 7.0f * (moves + 1) });
                wait = 1;

                if (++moves == 3)
                    step++;

                break;
            case 3:
                ImGui::GetIO().AddMouseButtonEvent(0, false);
                wait = 3;
                step++;
                break;
            case 4:
            {
                const float dx = gSeen.pos.x - start.x, dy = gSeen.pos.y - start.y;
                const bool moved = std::fabs(dx - 36.0f) < 2.0f && std::fabs(dy - 21.0f) < 2.0f;
                std::printf("%s: drag from the %s, the window moved by %.0f, %.0f (%s)\n", moved ? "ok" : "FAIL",
                            names[region], dx, dy, moved ? "as asked" : "not as asked");
                failures += moved ? 0 : 1;
                candidate = 0;
                step++;
                break;
            }
            default:
                step++;
                break;
            }

            return false;
        }

        // The corner: resize
        if (step == 24)
        {
            startSize = gSeen.size;
            from = { gSeen.pos.x + gSeen.size.x - 3.0f * scale, gSeen.pos.y + gSeen.size.y - 3.0f * scale };
            Move(from);
            wait = 2;
            step++;
            return false;
        }

        if (step == 25)
        {
            ImGui::GetIO().AddMouseButtonEvent(0, true);
            wait = 2;
            moves = 0;
            step++;
            return false;
        }

        if (step == 26)
        {
            Move({ from.x + 20.0f * (moves + 1), from.y + 14.0f * (moves + 1) });
            wait = 1;

            if (++moves == 3)
                step++;

            return false;
        }

        if (step == 27)
        {
            ImGui::GetIO().AddMouseButtonEvent(0, false);
            wait = 3;
            step++;
            return false;
        }

        if (step == 28)
        {
            const bool grew = gSeen.size.x - startSize.x > 40.0f && gSeen.size.y - startSize.y > 25.0f;
            std::printf("%s: resize by the corner, the window is now %.0f x %.0f (was %.0f x %.0f)\n", grew ? "ok" : "FAIL",
                        gSeen.size.x, gSeen.size.y, startSize.x, startSize.y);
            failures += grew ? 0 : 1;
            step++;
            return false;
        }

        // A click on the second row of the page list
        if (step == 29)
        {
            const CompactView::Rect r = gSeen.row[1];
            Move({ (r.min.x + r.max.x) * 0.5f, (r.min.y + r.max.y) * 0.5f });
            wait = 2;
            step++;
            return false;
        }

        if (step == 30)
        {
            ImGui::GetIO().AddMouseButtonEvent(0, true);
            wait = 2;
            step++;
            return false;
        }

        if (step == 31)
        {
            ImGui::GetIO().AddMouseButtonEvent(0, false);
            wait = 3;
            step++;
            return false;
        }

        if (step == 32)
        {
            const bool picked = gSeen.pageNow == 1;
            std::printf("%s: click on a page list row picks it (page %d)\n", picked ? "ok" : "FAIL", gSeen.pageNow);
            failures += picked ? 0 : 1;
            step++;
            return false;
        }

        // The keyboard: down, space picks the row after the one that was clicked
        if (step >= 33 && step <= 38)
        {
            if (std::getenv("PV_TRACE"))
                std::printf("key step %d page %d navid %x vis %d active %x\n", step, gSeen.pageNow, ImGui::GetCurrentContext()->NavId, ImGui::GetCurrentContext()->NavCursorVisible, ImGui::GetCurrentContext()->ActiveId);

            if (step == 33 || step == 35)
            {
                const ImGuiKey key = step == 35 ? ImGuiKey_Space : ImGuiKey_DownArrow;
                ImGui::GetIO().AddKeyEvent(key, true);
                wait = 2;
            }
            else
            {
                ImGui::GetIO().AddKeyEvent(ImGuiKey_DownArrow, false);
                ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
                wait = 2;
            }

            step++;
            return false;
        }

        if (step == 39)
        {
            const bool picked = gSeen.pageNow == 2;
            std::printf("%s: keyboard through the page list (page %d)\n", picked ? "ok" : "FAIL", gSeen.pageNow);
            failures += picked ? 0 : 1;
            step++;
            wait = 4;
            return false;
        }

        return true;
    }
};

// Scripted input for the controls of the sample page (--test-input, after the window's own checks): a click on a
// checkbox, a drag over a slider with the handle under the mouse at both ends and in the middle, Ctrl+click and typing,
// the keyboard on a slider, a click on a button, and greyed controls that do nothing.
struct ControlScript
{
    struct Step
    {
        int wait;
        std::function<void()> act;
    };

    std::vector<Step> steps;
    size_t at = 0;
    int wait = 0, failures = 0;
    bool themed = true;
    int stampsRest = 0, stampsDrag[3] {}, texturesRest = 0, texturesDrag = 0;

    static ImVec2 Centre(const ImRect& r) { return { (r.Min.x + r.Max.x) * 0.5f, (r.Min.y + r.Max.y) * 0.5f }; }
    static void Move(ImVec2 to) { ImGui::GetIO().AddMousePosEvent(to.x, to.y); }
    static void Down() { ImGui::GetIO().AddMouseButtonEvent(0, true); }
    static void Up() { ImGui::GetIO().AddMouseButtonEvent(0, false); }
    static int Stamps() { return CompactView::StampCount() + CompactView::ControlStampCount(); }

    void Check(bool ok, const char* what, float a = 0.0f, float b = 0.0f)
    {
        std::printf("%s: %s", ok ? "ok" : "FAIL", what);

        if (a != 0.0f || b != 0.0f)
            std::printf(" (%.2f, %.2f)", a, b);

        std::printf("\n");
        failures += ok ? 0 : 1;
    }

    void Add(int frames, std::function<void()> act) { steps.push_back({ frames, std::move(act) }); }

    // A click on the centre of a control, then `after` looks at what it did
    void Click(CtlName name, std::function<void()> before, std::function<void()> after)
    {
        Add(2, [=] { before(); Move(Centre(gCtl.rect[name])); });
        Add(2, [] { Down(); });
        Add(3, [] { Up(); });
        Add(1, after);
    }

    // The x that the mouse has to be at for the handle to be at fraction t of its way, and what the value then is
    void Build()
    {
        static bool boolBefore;
        static int intBefore;
        static float floatBefore;

        Click(kCheckOff, [] { boolBefore = gVal.off; }, [this] { Check(gVal.off != boolBefore, "a click on a checkbox flips it"); });
        Click(kCheckGrey, [] { boolBefore = gVal.grey; }, [this] { Check(gVal.grey == boolBefore, "a click on a greyed checkbox does nothing"); });
        Click(kButton, [] { intBefore = gVal.clicks; }, [this] { Check(gVal.clicks == intBefore + 1, "a click on a button presses it"); });
        Click(kSmall, [] { intBefore = gVal.smallClicks; }, [this] { Check(gVal.smallClicks == intBefore + 1, "a click on a small button presses it"); });
        Click(kButtonGrey, [] { intBefore = gVal.greyClicks; }, [this] { Check(gVal.greyClicks == intBefore, "a click on a greyed button does nothing"); });

        if (!themed)
        {
            Add(1, [this] { std::printf("skipped: the slider checks need the theme's sliders (--controls plain)\n"); });
            return;
        }

        // A drag over the first slider: left end, right end, the middle
        const auto expectAt = [this](float mouseX, const char* where, bool end)
        {
            const ImRect track = gCtl.track[kSlider], grab = gCtl.grab[kSlider];
            const float grabWidth = grab.Max.x - grab.Min.x, trackWidth = track.Max.x - track.Min.x;
            float t = (mouseX - (track.Min.x + grabWidth * 0.5f)) / std::max(trackWidth - grabWidth, 1.0f);
            t = std::clamp(t, 0.0f, 1.0f);
            const float wantValue = 2.0f * t;
            const float centre = (grab.Min.x + grab.Max.x) * 0.5f;
            const float clampedMouse = std::clamp(mouseX, track.Min.x + grabWidth * 0.5f, track.Max.x - grabWidth * 0.5f);
            char what[96];
            std::snprintf(what, sizeof(what), "slider %s: the handle is under the mouse", where);
            Check(std::fabs(centre - clampedMouse) <= 1.5f, what, centre, clampedMouse);
            std::snprintf(what, sizeof(what), "slider %s: the value is right", where);
            Check(std::fabs(gVal.intensity - wantValue) <= 0.03f, what, gVal.intensity, wantValue);

            if (end)
            {
                std::snprintf(what, sizeof(what), "slider %s: the handle reaches the end of the track", where);
                const float edge = t <= 0.0f ? grab.Min.x - track.Min.x : track.Max.x - grab.Max.x;
                Check(std::fabs(edge) <= 1.5f, what, edge);
            }
        };

        Add(2, [this] { Move(Centre(gCtl.track[kSlider])); stampsRest = Stamps(); texturesRest = CompactView::TexturesInUse(); });
        Add(2, [] { Down(); });
        Add(2, [] { Move({ gCtl.track[kSlider].Min.x - 40.0f, Centre(gCtl.track[kSlider]).y }); });
        Add(2, [=] { expectAt(gCtl.track[kSlider].Min.x - 40.0f, "left end", true); });
        Add(2, [] { Move({ gCtl.track[kSlider].Max.x + 40.0f, Centre(gCtl.track[kSlider]).y }); });
        Add(2, [=] { expectAt(gCtl.track[kSlider].Max.x + 40.0f, "right end", true); });
        Add(2, [] { Move({ gCtl.track[kSlider].Min.x + (gCtl.track[kSlider].Max.x - gCtl.track[kSlider].Min.x) * 0.5f, Centre(gCtl.track[kSlider]).y }); });
        Add(2, [=] { expectAt(gCtl.track[kSlider].Min.x + (gCtl.track[kSlider].Max.x - gCtl.track[kSlider].Min.x) * 0.5f, "middle", false); stampsDrag[0] = Stamps(); });
        Add(2, [] { Move({ gCtl.track[kSlider].Min.x + (gCtl.track[kSlider].Max.x - gCtl.track[kSlider].Min.x) * 0.25f, Centre(gCtl.track[kSlider]).y }); });
        Add(2, [=] { expectAt(gCtl.track[kSlider].Min.x + (gCtl.track[kSlider].Max.x - gCtl.track[kSlider].Min.x) * 0.25f, "quarter", false); stampsDrag[1] = Stamps(); });
        Add(2, [] { Move({ gCtl.track[kSlider].Min.x + (gCtl.track[kSlider].Max.x - gCtl.track[kSlider].Min.x) * 0.75f, Centre(gCtl.track[kSlider]).y }); });
        Add(2, [this] { stampsDrag[2] = Stamps(); texturesDrag = CompactView::TexturesInUse(); });
        Add(3, [] { Up(); });
        Add(1, [this]
            {
                std::printf("stamps: %d at rest, %d / %d / %d while dragging, %d after; textures %d -> %d\n", stampsRest, stampsDrag[0],
                            stampsDrag[1], stampsDrag[2], Stamps(), texturesRest, texturesDrag);
                Check(stampsDrag[0] == stampsDrag[1] && stampsDrag[1] == stampsDrag[2], "the stamp count is steady while a slider is dragged");
                Check(texturesDrag <= texturesRest, "no textures were added by the drag");
            });

        // A plain click on the number, right of the track, changes nothing (it used to set the maximum)
        Add(2, [] { floatBefore = gVal.intensity; Move({ gCtl.track[kSlider].Max.x + FullRules::kGrabPadding + 12.0f, Centre(gCtl.track[kSlider]).y }); });
        Add(2, [] { Down(); });
        Add(3, [] { Up(); });
        Add(2, [this] { Check(gVal.intensity == floatBefore, "a click on the number does nothing", gVal.intensity, floatBefore); });

        // A slider of whole numbers: the fill is empty at the smallest and full at the largest, the handle follows
        Add(2, [] { Move(Centre(gCtl.track[kSliderInt])); });
        Add(2, [] { Down(); });
        Add(2, [] { Move({ gCtl.track[kSliderInt].Min.x - 40.0f, Centre(gCtl.track[kSliderInt]).y }); });
        Add(3, [this] { Check(gVal.zoom == 2 && std::fabs(gCtl.fillEnd[kSliderInt] - gCtl.track[kSliderInt].Min.x) <= 1.0f, "whole numbers: the fill is empty at the smallest", gCtl.fillEnd[kSliderInt], gCtl.track[kSliderInt].Min.x); });
        Add(2, [] { Move({ gCtl.track[kSliderInt].Max.x + 40.0f, Centre(gCtl.track[kSliderInt]).y }); });
        Add(3, [this] { Check(gVal.zoom == 20 && std::fabs(gCtl.fillEnd[kSliderInt] - gCtl.track[kSliderInt].Max.x) <= 1.0f, "whole numbers: the fill is full at the largest", gCtl.fillEnd[kSliderInt], gCtl.track[kSliderInt].Max.x); });
        Add(3, [] { Up(); });

        // Ctrl+click and type
        Add(2, [] { ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true); Move(Centre(gCtl.track[kSliderTyped])); });
        Add(2, [] { Down(); });
        Add(3, [] { Up(); ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false); });
        Add(3, [] { ImGui::GetIO().AddInputCharactersUTF8("1.5"); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); });
        Add(2, [this] { Check(std::fabs(gVal.typed - 1.5f) < 0.001f, "Ctrl+click and typing sets the value", gVal.typed, 1.5f); });

        // The keyboard: a click puts the focus on the slider, Space takes hold of it, the arrows change the value
        Add(2, [] { Move(Centre(gCtl.track[kSliderKey])); });
        Add(2, [] { Down(); });
        Add(3, [] { Up(); });
        Add(2, [] { ImGui::GetCurrentContext()->NavCursorVisible = true; ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false); });
        Add(2, [] { floatBefore = gVal.key; ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow, false); });
        Add(3, [this] { Check(gVal.key > floatBefore, "the right arrow raises a slider", floatBefore, gVal.key); floatBefore = gVal.key; ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow, false); });
        Add(3, [this] { Check(gVal.key < floatBefore, "the left arrow lowers a slider", floatBefore, gVal.key); ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false); });

        // The list: open it with the mouse, pick an item with the mouse; then with the keyboard
        Click(kCombo, [] {}, [this] { Check(ImGui::IsPopupOpen(static_cast<ImGuiID>(0), ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel), "a click opens the list"); });
        Add(3, [] { Move(ControlScript::Centre(gCtl.listItem[2])); });
        Add(2, [] { Down(); });
        Add(3, [] { Up(); });
        Add(3, [this] { Check(gVal.list == 2, "a click on an item picks it", static_cast<float>(gVal.list), 2.0f); });
        Click(kCombo, [] {}, [] {});
        Add(2, [] { ImGui::GetCurrentContext()->NavCursorVisible = true; ImGui::GetIO().AddKeyEvent(ImGuiKey_UpArrow, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_UpArrow, false); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_UpArrow, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_UpArrow, false); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); });
        Add(4, [this] { Check(gVal.list == 1, "the keyboard picks an item", static_cast<float>(gVal.list), 1.0f); });

        // Picking the item that is already chosen is not a change; another one is
        Click(kPick, [] { intBefore = gVal.pickChanges; }, [] {});
        Add(3, [] { ImGui::GetCurrentContext()->NavCursorVisible = true; ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); });
        Add(4, [this] { Check(gVal.pickChanges == intBefore && gVal.pick == 1, "picking the chosen item again returns false", static_cast<float>(gVal.pickChanges), static_cast<float>(intBefore)); });
        Click(kPick, [] {}, [] {});
        Add(3, [] { ImGui::GetCurrentContext()->NavCursorVisible = true; ImGui::GetIO().AddKeyEvent(ImGuiKey_UpArrow, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_UpArrow, false); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); });
        Add(4, [this] { Check(gVal.pickChanges == intBefore + 1 && gVal.pick == 0, "picking another item returns true", static_cast<float>(gVal.pickChanges), static_cast<float>(intBefore + 1)); });

        // A chosen button: a click moves the choice
        Click(kChoiceB, [] {}, [this] { Check(gVal.choice == 1, "a click on a choice picks it"); });

        // The text field: typing then Esc leaves the text as it was, typing then Enter keeps it
        Click(kText, [] {}, [] {});
        Add(3, [] { ImGui::GetIO().AddInputCharactersUTF8("X"); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false); });
        Add(3, [this] { Check(std::strcmp(gVal.text, "Hello") == 0, "Esc puts the text back"); });
        Click(kText, [] {}, [] {});
        Add(3, [] { ImGui::GetIO().AddInputCharactersUTF8("X"); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); });
        Add(3, [] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); });
        Add(3, [this] { Check(std::strstr(gVal.text, "X") != nullptr, "Enter keeps the typed text"); });

        // The item queries right after a control see that control, as with ImGui's own
        for (CtlName k : { kCheckOn, kButton, kSmall, kSlider, kCombo, kText, kChoiceA })
        {
            Add(2, [k] { Move(Centre(gCtl.rect[k])); });
            Add(3, [=, this] { Check(gCtl.hovered[k], (std::string("IsItemHovered right after ") + kCtlNames[k]).c_str()); });
        }

        Add(2, [this] { Check(gCtl.edited[kCheckOff], "IsItemDeactivatedAfterEdit after a checkbox click"); Check(gCtl.edited[kSlider], "IsItemDeactivatedAfterEdit after a slider drag"); Check(gCtl.edited[kText], "IsItemDeactivatedAfterEdit after typing"); });

        // The scale changes while the window runs: the box (a stamp, not ImGui's square) follows it
        static float boxBefore;
        const auto boxHeight = [] { CompactView::ControlShape shape; return CompactView::ControlShapeOf(FullRules::Control::Box, { 0.0f, 0.0f }, shape) ? shape.size.y : 0.0f; };
        Add(2, [=] { boxBefore = boxHeight(); gLiveScale = gScaleNow; });
        Add(2, [] { gLiveScale = gLiveScale * 1.5f; });
        Add(4, [=, this] { Check(std::fabs(boxHeight() - boxBefore * 1.5f) <= 1.5f, "the box follows a live scale change", boxHeight(), boxBefore * 1.5f); gLiveScale = gLiveScale / 1.5f; });
        Add(4, [=, this] { Check(std::fabs(boxHeight() - boxBefore) <= 1.0f, "...and back", boxHeight(), boxBefore); });

        // A greyed slider does not move
        Add(2, [] { floatBefore = gVal.greySlider; Move(Centre(gCtl.track[kSliderGrey])); });
        Add(2, [] { Down(); });
        Add(2, [] { Move({ gCtl.track[kSliderGrey].Max.x, Centre(gCtl.track[kSliderGrey]).y }); });
        Add(3, [] { Up(); });
        Add(1, [this] { Check(gVal.greySlider == floatBefore, "a drag on a greyed slider does nothing"); });
    }

    bool Run()
    {
        if (steps.empty())
            Build();

        if (wait > 0)
        {
            wait--;
            return false;
        }

        if (at >= steps.size())
            return true;

        const Step& step = steps[at++];
        step.act();
        wait = step.wait;
        return false;
    }
};

static bool WritePicture(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* target,
                         const std::filesystem::path& file)
{
    D3D11_TEXTURE2D_DESC desc {};
    target->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    D3D11_MAPPED_SUBRESOURCE map {};

    if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging)))
        return false;

    context->CopyResource(staging.Get(), target);

    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)))
        return false;

    plutovg_surface_t* surface = plutovg_surface_create(static_cast<int>(desc.Width), static_cast<int>(desc.Height));

    for (UINT y = 0; y < desc.Height; y++)
    {
        const auto* from = static_cast<const unsigned char*>(map.pData) + static_cast<size_t>(y) * map.RowPitch;
        auto* to = plutovg_surface_get_data(surface) + static_cast<size_t>(y) * plutovg_surface_get_stride(surface);

        for (UINT x = 0; x < desc.Width; x++, from += 4, to += 4)
        {
            to[0] = from[2];
            to[1] = from[1];
            to[2] = from[0];
            to[3] = 255;
        }
    }

    const bool written = plutovg_surface_write_to_png(surface, file.string().c_str());
    plutovg_surface_destroy(surface);
    return written;
}

int wmain(int argc, wchar_t** argv)
{
    std::filesystem::path theme, shot, live;
    double liveSeconds = 0.0;
    bool check = false, full = false, checkFull = false;
    bool inputTest = false;
    int failAt = 0; // --fail start | frame
    bool sizeGiven = false;
    float scale = 1.0f;

    for (int i = 1; i < argc; i++)
    {
        const std::wstring argument = argv[i];

        if (argument == L"--shot" && i + 1 < argc)
        {
            shot = argv[++i];

            if (i + 1 < argc)
                scale = std::clamp(static_cast<float>(_wtof(argv[++i])), 0.5f, 4.0f);
        }
        else if (argument == L"--check")
            check = true;
        else if (argument == L"--check-full")
            check = full = checkFull = true;
        else if (argument == L"--full")
            full = true;
        else if (argument == L"--modern")
            gFull.modern = true;
        else if (argument == L"--both")
            gFull.both = true;
        else if (argument == L"--plain")
            gFull.plain = true;
        else if (argument == L"--popup")
            gFull.popup = true;
        else if (argument == L"--heavy")
            gFull.heavy = true;
        else if (argument == L"--heavy-old")
            gFull.heavy = gFull.heavyOld = true;
        else if (argument == L"--controls" && i + 1 < argc)
            Ui::themed = std::wstring(argv[++i]) != L"plain";
        else if (argument == L"--hover" && i + 1 < argc)
        {
            const std::wstring what = argv[++i];
            gFull.hover = what == L"check" ? kHoverCheck : what == L"slider" ? kHoverSlider : what == L"button" ? kHoverButton : -1;
        }
        else if (argument == L"--test-input")
            inputTest = true;
        else if (argument == L"--parts" && i + 1 < argc)
            gFull.stamps = std::wstring(argv[++i]) != L"off";
        else if (argument == L"--fail" && i + 1 < argc)
            failAt = std::wstring(argv[++i]) == L"start" ? 1 : 2;
        else if (argument == L"--size" && i + 1 < argc)
        {
            float w = 0.0f, h = 0.0f;

            if (swscanf_s(argv[++i], L"%fx%f", &w, &h) == 2)
            {
                gFull.size = { std::clamp(w, 320.0f, 4000.0f), std::clamp(h, 240.0f, 4000.0f) };
                sizeGiven = true;
            }
        }
        else if (argument == L"--state" && i + 1 < argc)
            stateName = std::string(argv[i + 1], argv[i + 1] + wcslen(argv[i + 1])), i++;
        else if (argument == L"--live" && i + 2 < argc)
        {
            live = argv[++i];
            liveSeconds = _wtof(argv[++i]);
        }
        else if (argument.starts_with(L"--"))
        {
            std::printf("ERROR: unknown or incomplete option %ls\n", argument.c_str());
            return 2;
        }
        else
            theme = argument;
    }

    if (gFull.heavy && !sizeGiven)
        gFull.size = { 1300.0f, 1100.0f };

    const bool window = shot.empty() && !check && live.empty() && !inputTest;
    // The scripted check needs room to grow the window: the menu keeps its window inside 95 % of the screen
    const float room = inputTest ? 300.0f : 0.0f;
    const int width = window ? (full ? 1000 : 900)
                             : static_cast<int>(full ? (gFull.size.x + 48.0f + room) * scale : 860 * scale);
    const int height = window ? (full ? 760 : 640)
                              : static_cast<int>(full ? (gFull.size.y + 48.0f + room) * scale : 600 * scale);

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSEXW type { sizeof(type), CS_CLASSDC, WndProc, 0, 0, GetModuleHandleW(nullptr) };
    type.lpszClassName = L"OptiScalerThemePreview";
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&type);
    RECT rect { 0, 0, width, height };
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    const HWND handle = CreateWindowW(type.lpszClassName, L"OptiScaler theme preview", WS_OVERLAPPEDWINDOW,
                                      CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
                                      nullptr, nullptr, type.hInstance, nullptr);

    DXGI_SWAP_CHAIN_DESC desc {};
    desc.BufferCount = 1;
    desc.BufferDesc.Width = width;
    desc.BufferDesc.Height = height;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = handle;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    ComPtr<IDXGISwapChain> chain;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;

    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, window ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr,
                                             0, nullptr, 0, D3D11_SDK_VERSION, &desc, &chain, &device, nullptr,
                                             &context)))
    {
        std::puts("No Direct3D 11 device");
        return 2;
    }

    const auto startImGui = [&]
    {
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        ImGui::GetIO().Fonts->AddFontFromMemoryCompressedBase85TTF(inter_compressed_compressed_data_base85,
                                                                   14.0f * scale);
        ImGui::GetStyle().ScaleAllSizes(scale);
        ImGui_ImplDX11_Init(device.Get(), context.Get());
    };

    startImGui();

    if (failAt == 1)
        CompactView::ForceFailure(CompactView::Failure::Start);

    const bool started = CompactView::Start({ inter_compressed_compressed_data_base85, hack_compressed_compressed_data_base85 },
                                            [](const std::string& line)
                                            {
                                                std::puts(line.c_str());
                                                gLog.push_back(line);
                                            });

    // A start that was made to fail: the full menu goes on without the theme, as in the game
    if (!started && !(full && failAt == 1))
        return 2;

    state.nrOn = state.fgOn = true;
    state.preset = 2;
    state.resolution = 80.0f;
    state.multiplier = 3;
    state.fpsLimit = 120.0f;

    if (stateName == "off")
        state.nrOn = state.fgOn = state.lutsOn = false;
    else if (stateName == "long")
    {
        state.resolution = 200.0f;
        state.fpsLimit = 999.0f;
        state.intensity = 1.99f;
        state.lutStrength = 1.0f;
    }

    if (window)
        ShowWindow(handle, SW_SHOWDEFAULT);
    else
        state.more = CompactView::More::NeuralRendering;

    const CompactView::Actions actions = MakeActions();
    const auto began = std::chrono::steady_clock::now();
    std::string lastProblem = "?";
    int pictures = 0;
    double busy = 0.0;
    std::vector<double> times;
    InputScript script;
    script.scale = scale;
    ControlScript controls;
    controls.themed = Ui::themed;
    bool windowChecksDone = false;
    int scriptDone = 0;

    for (int frame = 1;; frame++)
    {
        MSG message;
        bool quit = false;

        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
            quit |= message.message == WM_QUIT;
        }

        if (quit)
            break;

        RECT client {};
        GetClientRect(handle, &client);
        chain->GetDesc(&desc);

        if (window && client.right > 0 && client.bottom > 0 &&
            (client.right != static_cast<LONG>(desc.BufferDesc.Width) ||
             client.bottom != static_cast<LONG>(desc.BufferDesc.Height)))
        {
            context->ClearState();
            chain->ResizeBuffers(0, client.right, client.bottom, DXGI_FORMAT_UNKNOWN, 0);
        }

        ComPtr<ID3D11Texture2D> target;
        ComPtr<ID3D11RenderTargetView> view;

        if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&target))) ||
            FAILED(device->CreateRenderTargetView(target.Get(), nullptr, &view)))
            return 2;

        // What a game does to the menu: a new swapchain drops the ImGui context, an HDR switch changes the colours
        if (!window && frame == 5)
        {
            ImGui_ImplDX11_Shutdown();
            CompactView::OnImGuiContextLost();
            ImGui::DestroyContext();
            startImGui();
        }

        ImGui_ImplDX11_NewFrame();
        ImGui::GetIO().DisplaySize = { static_cast<float>(window ? client.right : width),
                                       static_cast<float>(window ? client.bottom : height) };
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;

        ImGui::NewFrame();
        UpdateState();

        if (gLiveScale > 0.0f)
            scale = gLiveScale;

        gScaleNow = scale;

        CompactView::Look look;
        look.theme = theme;
        look.scale = scale;
        look.accent = true; // Tech's own colour: a theme that follows the accent looks as it does in its picture
        look.accentColour = IM_COL32(0xff, 0xe3, 0x00, 0xff);

        if (!window && frame >= 7 && frame < 9)
        {
            look.colourMode = 1;
            look.mapColour = [](ImU32 colour) { return colour & 0xff0000ffu; };
        }

        const auto start = std::chrono::steady_clock::now();

        if (full)
        {
            ThemeColours colours;

            if (!started || !CompactView::LoadColours({ inter_compressed_compressed_data_base85, hack_compressed_compressed_data_base85 },
                                                      [](const std::string& line) { std::puts(line.c_str()); }, look,
                                                      colours))
            {
                if (failAt == 0)
                {
                    std::puts(CompactView::ColoursFailure().c_str());
                    return 2;
                }

                colours = ThemeColours {};
                gFull.plain = true;
            }

            if (failAt == 2 && frame == 20)
                CompactView::ForceFailure(CompactView::Failure::Frame);

            if (checkFull)
                gColours = colours;

            ApplyFullStyle(colours, gFull.modern, scale);
            DrawFullWindow(colours, look, scale, ImGui::GetIO().DisplaySize);

            // The Compact panel next to the full menu, for the texture count of both at once
            if (gFull.both && !CompactView::Draw(state, actions, look))
                return 2;

            // The pointer rests on the control a picture of its hover state is for
            if (gFull.hover >= 0 && frame >= 50 && gCtl.rect[gFull.hover].GetWidth() > 0.0f)
                ImGui::GetCurrentContext()->NavCursorVisible = false; // a picture of the hover look has no keyboard cursor

            if (gFull.hover >= 0 && frame >= 50 && gCtl.rect[gFull.hover].GetWidth() > 0.0f)
                ImGui::GetIO().AddMousePosEvent(ControlScript::Centre(gCtl.rect[gFull.hover]).x,
                                                ControlScript::Centre(gCtl.rect[gFull.hover]).y);

            if (inputTest && frame > 40 && !scriptDone)
            {
                if (!windowChecksDone)
                    windowChecksDone = gFull.heavy || script.Run(frame);
                else if (controls.Run())
                    scriptDone = frame;
            }
        }
        else if (!CompactView::Draw(state, actions, look))
            return 2;

        if (frame > 10)
            busy += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

        if (full && getenv("PV_TRACE") != nullptr && (frame % 20 == 0 || frame < 12))
            std::printf("frame %d: textures in use %d, all %d, stamps %d\n", frame, CompactView::TexturesInUse(),
                        CompactView::TexturesTotal(), CompactView::StampCount());

        if (full && frame > 30)
            times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());

        if (window && !CompactView::ThemeProblem().empty())
        {
            ImGui::SetNextWindowPos({ 8, 8 });
            ImGui::Begin("Problem", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration);
            ImGui::TextUnformatted(CompactView::ThemeProblem().c_str());
            ImGui::End();
        }

        ImGui::Render();
        constexpr float back[4] = { 0.145f, 0.18f, 0.208f, 1.0f };
        context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
        context->ClearRenderTargetView(view.Get(), back);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        if (!live.empty())
        {
            // A change of the problem text is what a script waits for; the picture shows which look was kept
            const bool changed = CompactView::ThemeProblem() != lastProblem;
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();

            if (changed)
            {
                lastProblem = CompactView::ThemeProblem();
                const auto file = live.wstring() + L"-" + std::to_wstring(++pictures) + L".png";
                std::printf("%.2f s: [%s]\n", seconds, lastProblem.c_str());
                std::fflush(stdout);
                WritePicture(device.Get(), context.Get(), target.Get(), file);
            }

            if (seconds > liveSeconds)
                break;

            Sleep(40);
        }

        if (checkFull && frame == 120)
        {
            int errors = 0;

            if (!CompactView::FullReason().empty())
            {
                std::printf("ERROR: the full menu cannot be drawn in this theme: %s\n", CompactView::FullReason().c_str());
                errors++;
            }

            if (!CompactView::ThemeProblem().empty())
            {
                std::printf("ERROR: %s\n", CompactView::ThemeProblem().c_str());
                errors++;
            }

            for (const std::string& line : gLog)
                if (line.find("could not be made") != std::string::npos)
                    std::printf("WARNING: %s\n", line.c_str());

            // Every control the full menu stamps has to have been made (checkbox, slider in three parts, button,
            // chosen button, list, field) or the page is ImGui's own there
            const int stamps = CompactView::ControlStampCount();
            std::printf("control stamps %d\n", stamps);

            if (errors == 0 && stamps < 8)
                std::printf("WARNING: only %d control shapes could be made, the page shows ImGui's own for the rest\n", stamps);

            CheckFullColours(gColours);
            return errors != 0 ? 1 : 0;
        }

        if (!window && live.empty() && (full ? (inputTest ? scriptDone > 0 && frame > scriptDone + 6 : frame == 330) : frame == 110))
        {
            if (full)
            {
                std::sort(times.begin(), times.end());
                std::printf("median %.3f ms per frame on the CPU (%s), frame %s, textures in use %d (all %d), stamps %d, control stamps %d\n",
                            times.empty() ? 0.0 : times[times.size() / 2], gFull.stamps ? "with the theme's parts" : "without parts",
                            gSeen.framed ? "on" : "off", CompactView::TexturesInUse(), CompactView::TexturesTotal(),
                            CompactView::StampCount(), CompactView::ControlStampCount());

                if (!CompactView::FullReason().empty())
                    std::printf("no frame: %s\n", CompactView::FullReason().c_str());

                if (inputTest)
                    std::printf("%d input checks failed\n", script.failures + controls.failures);

                for (int k = 0; k < kCtlCount; k++)
                    if (gCtl.rect[k].GetWidth() > 0.0f)
                        std::printf("RECT %s %.1f %.1f %.1f %.1f\n", kCtlNames[k], gCtl.rect[k].Min.x, gCtl.rect[k].Min.y,
                                    gCtl.rect[k].Max.x, gCtl.rect[k].Max.y);
            }
            else
                std::printf("%.3f ms per frame on the CPU, panel %.0f x %.0f\n", busy / 100.0, CompactView::Size().x,
                            CompactView::Size().y);

            if (!shot.empty() && !WritePicture(device.Get(), context.Get(), target.Get(), shot))
                return 2;

            break;
        }

        chain->Present(window ? 1 : 0, 0);
    }

    if (!CompactView::ThemeProblem().empty() && live.empty())
        std::printf("%s\n", CompactView::ThemeProblem().c_str());

    return live.empty() && !CompactView::ThemeProblem().empty() ? 1 : 0;
}
