// Host check of smoothing/Arbitration.h: one cadence authority, the buffer wins over DeJitter, and
// every combination carries the exact warning the menu, overlay and log must show.
// cl /std:c++20 /EHsc /W4 tests\smoothing_arbitration_smoke.cpp
#include "../OptiScaler/smoothing/Arbitration.h"

#include <cstdio>
#include <string>

static int g_fail = 0;
#define CHECK(c)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);                                                          \
            ++g_fail;                                                                                                  \
        }                                                                                                              \
    } while (0)

using smoothing::Decision;
using smoothing::Decide;
using smoothing::Inputs;
using smoothing::Mode;
using smoothing::Warning;
using smoothing::WarningText;

int main()
{
    // Warning ownership: neither runtime prints the other option's text.
    CHECK(!smoothing::IsBufferWarning(Warning::DeJitterInactiveReflexCap));
    CHECK(!smoothing::IsBufferWarning(Warning::DeJitterChangesPacing));
    CHECK(!smoothing::IsDeJitterWarning(Warning::BufferAddsLatency));
    CHECK(!smoothing::IsDeJitterWarning(Warning::BufferCancelsLowLatency));
    CHECK(smoothing::IsBufferWarning(Warning::BufferDisabledWithFrameGen));
    CHECK(smoothing::IsDeJitterWarning(Warning::DeJitterChangesPacing));

    {
        const Decision d = Decide(Inputs{});
        CHECK(d.mode == Mode::None && d.warning == Warning::None && d.addedLatencyMs == 0.0);
        CHECK(WarningText(d).empty());
    }

    {
        Inputs in;
        in.postRenderBuffer = true;
        in.frameGeneration = true;
        const Decision d = Decide(in);
        CHECK(d.mode == Mode::None && d.warning == Warning::BufferDisabledWithFrameGen);
        CHECK(WarningText(d) == "Post-render buffer is disabled with frame generation.");
    }

    {
        // Buffer requested on an API where it cannot run: DeJitter stays available and no "Buffer active"
        // warning is published.
        Inputs in;
        in.postRenderBuffer = true;
        in.bufferAvailable = false;
        in.deJitter = true;
        in.capIsOurs = true;
        const Decision d = Decide(in);
        CHECK(d.mode == Mode::DeJitter && d.warning == Warning::None);
        CHECK(WarningText(d).empty());
    }

    {
        Inputs in;
        in.postRenderBuffer = true;
        in.lowLatencyActive = true;
        in.bufferLatencyMs = 8.0;
        const Decision d = Decide(in);
        CHECK(d.mode == Mode::PostRenderBuffer && d.warning == Warning::BufferCancelsLowLatency);
        CHECK(d.addedLatencyMs == 8.0);
        CHECK(WarningText(d).find("8.0 ms") != std::string::npos);
        CHECK(WarningText(d).find("cancels Reflex/XeLL/Anti-Lag latency reduction") != std::string::npos);
    }

    {
        Inputs in;
        in.postRenderBuffer = true;
        in.bufferLatencyMs = 100.0; // hand-edited value, clamped by Decide as well
        const Decision d = Decide(in);
        CHECK(d.mode == Mode::PostRenderBuffer && d.warning == Warning::BufferAddsLatency);
        CHECK(d.addedLatencyMs == 50.0);
        CHECK(WarningText(d).find("+50.0 ms") != std::string::npos);
    }

    {
        Inputs in;
        in.deJitter = true;
        in.capIsOurs = false;
        const Decision d = Decide(in);
        CHECK(d.mode == Mode::None && d.warning == Warning::DeJitterInactiveReflexCap);
        CHECK(WarningText(d) == "DeJitter is inactive while Reflex controls the FPS cap.");
    }

    {
        Inputs in;
        in.deJitter = true;
        in.capIsOurs = true;
        in.lowLatencyActive = true;
        const Decision d = Decide(in);
        CHECK(d.mode == Mode::DeJitter && d.warning == Warning::DeJitterChangesPacing);
        CHECK(WarningText(d).find("changes the pacing Reflex expects") != std::string::npos);
    }

    {
        Inputs in;
        in.deJitter = true;
        in.capIsOurs = true;
        const Decision d = Decide(in);
        CHECK(d.mode == Mode::DeJitter && d.warning == Warning::None && d.addedLatencyMs == 0.0);
        CHECK(WarningText(d).empty());
    }

    {
        // DeJitter is independent of VRR: ALLOW_TEARING is set by most D3D12 games and is not a reliable signal.
        Inputs in;
        in.deJitter = true;
        in.capIsOurs = true;
        const Decision d = Decide(in);
        CHECK(d.mode == Mode::DeJitter && d.warning == Warning::None);
        CHECK(WarningText(d).empty());
    }

    {
        Inputs in;
        in.deJitter = true;
        in.postRenderBuffer = true;
        in.capIsOurs = true;
        const Decision d = Decide(in);
        CHECK(d.mode == Mode::PostRenderBuffer);
    }

    std::printf(g_fail ? "smoothing_arbitration_smoke: FAIL\n" : "smoothing_arbitration_smoke: PASS\n");
    return g_fail ? 1 : 0;
}
