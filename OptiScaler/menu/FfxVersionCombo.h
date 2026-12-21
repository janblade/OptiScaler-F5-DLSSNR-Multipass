#pragma once

#include <algorithm>
#include <climits>
#include <cstddef>
#include <vector>

// Which FFX version the menu's version combos show. Pure, host-tested in tests/ffx_version_combo_smoke.cpp;
// menu_common.cpp uses it for the FFX upscaler combo and both FSR FG combos.
namespace ffxcombo
{
// The SDK can expose no versions, or a different set after a provider switch. Returns how many entries the combo may
// list (0 = hide only the combo until names and ids describe the same entries). `selected` is the combo's pending
// pick: when it is out of range it falls back to what the code that runs the feature would use, which is the
// configured index when it is in range and 0 otherwise (FSRFG_Dx12, FSRFG_Vk, Nvngx_FFX, FSR31Feature_Dx11 reset an
// out-of-range index to 0), so the menu and the game show the same version.
inline int PrepareVersionCombo(const std::vector<const char*>& names, size_t idCount, int configured, int& selected)
{
    if (names.empty() || names.size() != idCount || idCount > INT_MAX ||
        std::find(names.begin(), names.end(), nullptr) != names.end())
        return 0;

    const int count = static_cast<int>(idCount);
    if (selected < 0 || selected >= count)
        selected = (configured >= 0 && configured < count) ? configured : 0;
    return count;
}
} // namespace ffxcombo
