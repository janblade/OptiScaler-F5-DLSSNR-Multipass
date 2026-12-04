#pragma once

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>

// One cadence authority per frame. Both options have their own ini key, but the post-render buffer wins
// over DeJitter so they cannot add latency twice; frame generation switches the buffer off, and on APIs
// where it cannot run DeJitter stays available. The warning travels with the decision so the menu,
// overlay and log cannot disagree.
namespace smoothing
{
enum class Mode : uint8_t
{
    None,
    DeJitter,
    PostRenderBuffer
};

enum class Warning : uint8_t
{
    None,
    BufferDisabledWithFrameGen,
    BufferCancelsLowLatency,
    BufferAddsLatency,
    DeJitterInactiveReflexCap,
    DeJitterChangesPacing
};

// Each runtime publishes only its own warnings: the buffer must not print "DeJitter is inactive" and
// DeJitter must not print "Buffer active", whatever mode the shared decision returned.
constexpr bool IsDeJitterWarning(Warning warning)
{
    return warning == Warning::DeJitterInactiveReflexCap || warning == Warning::DeJitterChangesPacing;
}

constexpr bool IsBufferWarning(Warning warning)
{
    return warning == Warning::BufferDisabledWithFrameGen || warning == Warning::BufferCancelsLowLatency ||
           warning == Warning::BufferAddsLatency;
}

struct Inputs
{
    bool deJitter = false;
    bool postRenderBuffer = false;
    bool bufferAvailable = true; // D3D12 swapchain without interop
    bool frameGeneration = false;
    bool capIsOurs = false;
    bool lowLatencyActive = false; // Reflex, XeLL, Anti-Lag 2 or LatencyFlex
    double bufferLatencyMs = 8.0;
};

struct Decision
{
    Mode mode = Mode::None;
    Warning warning = Warning::None;
    double addedLatencyMs = 0.0;
};

constexpr Decision Decide(const Inputs& in)
{
    const double budget = in.bufferLatencyMs != in.bufferLatencyMs ? 8.0 : std::clamp(in.bufferLatencyMs, 0.0, 50.0);

    if (in.postRenderBuffer && in.bufferAvailable)
    {
        if (in.frameGeneration)
            return { Mode::None, Warning::BufferDisabledWithFrameGen, 0.0 };

        return { Mode::PostRenderBuffer,
                 in.lowLatencyActive ? Warning::BufferCancelsLowLatency : Warning::BufferAddsLatency, budget };
    }

    // A buffer that cannot run must not silence DeJitter; no "Buffer active" line is published for it.
    if (in.deJitter)
    {
        if (!in.capIsOurs)
            return { Mode::None, Warning::DeJitterInactiveReflexCap, 0.0 };

        return { Mode::DeJitter, in.lowLatencyActive ? Warning::DeJitterChangesPacing : Warning::None, 0.0 };
    }

    return { Mode::None, Warning::None, 0.0 };
}

// Plain English for the menu, the overlay and the one-shot log line.
inline std::string WarningText(const Decision& decision)
{
    switch (decision.warning)
    {
    case Warning::BufferDisabledWithFrameGen:
        return "Post-render buffer is disabled with frame generation.";
    case Warning::BufferCancelsLowLatency:
        return std::format("Post-render buffer adds up to {:.1f} ms and cancels Reflex/XeLL/Anti-Lag latency "
                           "reduction. Turn it off for competitive play.",
                           decision.addedLatencyMs);
    case Warning::BufferAddsLatency:
        return std::format("Buffer active: +{:.1f} ms of added latency.", decision.addedLatencyMs);
    case Warning::DeJitterInactiveReflexCap:
        return "DeJitter is inactive while Reflex controls the FPS cap.";
    case Warning::DeJitterChangesPacing:
        return "DeJitter changes the pacing Reflex expects. Turn it off for competitive play if input feel changes.";
    case Warning::None:
    default:
        return {};
    }
}
} // namespace smoothing
