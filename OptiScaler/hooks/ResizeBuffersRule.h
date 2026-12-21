#pragma once

// DXGI ResizeBuffers / ResizeBuffers1 allow Width == 0 or Height == 0 to mean "match the target window's client
// area". Streamline's sl.dlss_g forwards those zeros straight to cloneFakeBuffers(), which tries to create 0x0
// textures, fails CreateCommittedResource, and can interrupt frame generation.
// Resolve any zero dimension before calling into Streamline: prefer the window's client size when it is a real
// window (>= kMinWindowExtent, avoiding 0x0 or 1x1 while hidden/minimised), otherwise fall back to the swapchain's
// current description (GetDesc1 / GetDesc). Pure rule, host-tested in tests/resize_buffers_rule_smoke.cpp.
#include <cstdint>

namespace ResizeBuffersRule
{
inline constexpr uint32_t kMinWindowExtent = 16;

struct ResolvedSize
{
    uint32_t width = 0;
    uint32_t height = 0;
    bool changed = false;
};

constexpr ResolvedSize ResolveZeroDimensions(uint32_t width, uint32_t height, bool haveClient, uint32_t clientWidth,
                                             uint32_t clientHeight, bool haveDesc, uint32_t descWidth,
                                             uint32_t descHeight)
{
    if (width != 0 && height != 0)
        return { width, height, false };

    const bool useClient = haveClient && clientWidth >= kMinWindowExtent && clientHeight >= kMinWindowExtent;
    const uint32_t fallbackW = useClient ? clientWidth : (haveDesc ? descWidth : 0u);
    const uint32_t fallbackH = useClient ? clientHeight : (haveDesc ? descHeight : 0u);

    const uint32_t outW = width != 0 ? width : fallbackW;
    const uint32_t outH = height != 0 ? height : fallbackH;
    return { outW, outH, outW != width || outH != height };
}
} // namespace ResizeBuffersRule
