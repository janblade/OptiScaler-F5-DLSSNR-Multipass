#pragma once

#include <cstddef>
#include <cstdint>

// RmlUi hands out premultiplied colours, ImGui's blend state wants straight ones. Bytes are R, G, B, A in memory order.
// No ImGui, no RmlUi: unit tested on the host (tests/rml_colour_smoke.cpp).
namespace RmlColour
{
inline uint32_t Pack(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | g << 8 | b << 16 | a << 24; }

inline uint32_t Straight(uint32_t rgba)
{
    const uint32_t a = rgba >> 24;

    if (a == 0 || a == 255)
        return a == 0 ? 0 : rgba;

    const auto channel = [a](uint32_t v)
    {
        const uint32_t straight = (v * 255 + a / 2) / a;
        return straight > 255 ? 255u : straight;
    };

    return Pack(channel(rgba & 255), channel(rgba >> 8 & 255), channel(rgba >> 16 & 255), a);
}

// plutovg and lunasvg pixels: premultiplied, B, G, R, A in memory order
inline uint32_t SwapRedBlue(uint32_t v) { return (v & 0xff00ff00u) | (v & 255) << 16 | (v >> 16 & 255); }

// Straight pixels with no colour of their own (RmlUi's font glyphs): the vertex colour is the only one that counts.
// Empty pixels are made white too, so filtering does not darken a glyph's edge.
inline bool WhitenGlyphs(uint32_t* pixels, int count)
{
    for (int i = 0; i < count; i++)
    {
        if (pixels[i] >> 24 > 8 && (pixels[i] & 0x00f0f0f0u) != 0x00f0f0f0u)
            return false;
    }

    for (int i = 0; i < count; i++)
        pixels[i] |= 0x00ffffffu;

    return true;
}

// Width and height of a PNG from its first 24 bytes; false when it is not a PNG
inline bool PngSize(const unsigned char* data, size_t size, uint32_t& width, uint32_t& height)
{
    constexpr unsigned char kStart[16] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R' };

    if (size < 24)
        return false;

    for (int i = 0; i < 16; i++)
    {
        if (data[i] != kStart[i])
            return false;
    }

    const auto number = [data](int at)
    {
        return uint32_t { data[at] } << 24 | uint32_t { data[at + 1] } << 16 | uint32_t { data[at + 2] } << 8 |
               data[at + 3];
    };

    width = number(16);
    height = number(20);
    return width > 0 && height > 0;
}
} // namespace RmlColour
