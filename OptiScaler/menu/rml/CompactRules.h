#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

// Rules of the Compact view with no ImGui or RmlUi in them (tests/compact_rules_smoke.cpp).
namespace CompactRules
{
// What a limit means: it counts generated frames, so 75 at 3X is only 25 real ones. Empty when that says nothing new.
inline std::string CapLine(float limit, int shownPerReal)
{
    if (limit < 1.0f || shownPerReal < 2)
        return {};

    const auto whole = [](float value) { return std::to_string(std::lround(value)); };
    return whole(limit) + " shown = " + whole(limit / static_cast<float>(shownPerReal)) + " real at " +
           std::to_string(shownPerReal) + "X";
}

// Multiplier buttons for an output that can make this many generated frames per real one; none when there is no choice
inline std::vector<int> Multipliers(int maxGenerated)
{
    std::vector<int> list;

    for (int i = 1; maxGenerated > 1 && i <= maxGenerated; i++)
        list.push_back(i + 1);

    return list;
}

// A value the player set, or only the slider's rounding of a value set elsewhere? Both at the slider's own steps: from
// 73.3 (shown as 73) one step to 74 counts.
inline bool PlayerChanged(float shown, float sent, float step)
{
    return std::lround(shown / step) != std::lround(sent / step);
}

// The scale to draw at: Menu Scale, or less when the panel (its height at scale 1) would not fit on the screen. In
// steps, so that text is not made again for every pixel of height.
inline float FitScale(float scale, float heightAtOne, float screenHeight)
{
    const float most = std::floor(screenHeight * 0.95f / std::max(heightAtOne, 1.0f) * 20.0f) / 20.0f;
    return std::min(scale, std::max(most, 0.5f));
}

// "@12/" at the start of a path: the number of the theme load that asked for the file (see WithLoadNumber)
inline size_t LoadNumberLength(const std::string& path)
{
    if (path.empty() || path[0] != '@')
        return 0;

    size_t i = 1;

    while (i < path.size() && path[i] >= '0' && path[i] <= '9')
        i++;

    return i > 1 && i < path.size() && path[i] == '/' ? i + 1 : 0;
}

// RmlUi remembers a picture that failed to load, by its path, for as long as it runs; every theme names its pictures
// "theme/images/x.png". Each theme load puts its own number in the path ("theme/@12/images/x.png"), so a picture that
// failed once, in this theme or another, is tried again by the next load. The number never reaches the file system.
inline std::string WithLoadNumber(std::string path, unsigned number)
{
    if (path.starts_with("theme/") && LoadNumberLength(path.substr(6)) == 0)
        path.insert(6, "@" + std::to_string(number) + "/");

    return path;
}

// A file named by a theme, relative to the theme's folder. Nothing when the name could lead anywhere else: it is
// checked before Windows sees it, because only looking at a network path already contacts the server.
inline std::optional<std::string> ThemePath(std::string path)
{
    path.erase(0, path.find_first_not_of("/\\"));

    // RmlUi joins an image to the folder of the style sheet that names it; an SVG comes as written
    if (path.starts_with("theme/"))
    {
        path.erase(0, 6);
        path.erase(0, LoadNumberLength(path));
    }

    if (path.empty() || path.front() == '/' || path.front() == '\\' || path.find(':') != std::string::npos ||
        path.find("..") != std::string::npos || path.find('\0') != std::string::npos)
        return std::nullopt;

    return path;
}

// Left edge of the panel with the side panel open: moved to the nearest place that leaves room for both, if there is
// one
inline float PanelX(float panelX, float panelWidth, float sideWidth, float gap, float screenWidth)
{
    const float roomLeft = sideWidth + gap; // the panel's smallest x with the side panel on its left
    const float roomRight = screenWidth - panelWidth - gap - sideWidth; // its largest with the side panel on its right

    if (roomRight < 0.0f || panelX >= roomLeft || panelX <= roomRight)
        return panelX;

    return panelX - roomRight < roomLeft - panelX ? roomRight : roomLeft;
}

// Left edge of the side panel: left of the panel when it fits, else right, else on the side with more room
inline float SideX(float panelX, float panelWidth, float sideWidth, float gap, float screenWidth)
{
    const float left = panelX - gap - sideWidth;
    const float right = panelX + panelWidth + gap;

    if (left >= 0.0f)
        return left;

    if (right + sideWidth <= screenWidth)
        return right;

    return panelX > screenWidth - panelX - panelWidth ? 0.0f : std::max(0.0f, screenWidth - sideWidth);
}
} // namespace CompactRules
