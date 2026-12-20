#pragma once
#include "DlssNr_SuperiorScaling.h"
#include "DlssNr_GuidedShaping.h"
#include "DlssNr_InterPassPolicy.h"
#include "PassProfiles.h"

namespace DlssNr::SuperiorScaling
{
// Which network's gains each pass gets. `mainOnly`: the model DLL has only the main network (310.8). `engineBPasses`:
// one bit per pass that an engine set runs as its Model B (the small network) whatever the DLL's version says, so those
// passes use the small network's table. A plain bool is the old meaning (no engine passes).
struct GainRuntime
{
    bool mainOnly = false;
    unsigned engineBPasses = 0;
    GainRuntime() = default;
    GainRuntime(bool main, unsigned engineB = 0) : mainOnly(main), engineBPasses(engineB) {}
};

// Same per-band correction and slider product as v59, using independent high/low scales.
// The table is selected per NR pass,
// independently of the private DLSS SR A/K preset.
inline InterPass::ScheduleGains PassGains(const Config& cfg, unsigned pass, FrequencyScales scales, GainRuntime runtime)
{
    const auto tuning = Profiles::PassTuning(cfg, pass);
    const auto style = GainStyleSelection(cfg, pass);
    const bool engineB = pass < 32u && ((runtime.engineBPasses >> pass) & 1u) != 0;
    const auto table = TableFor(GainPresetSelection(cfg, pass), runtime.mainOnly, engineB);
    return BandGains(style, table.preset, table.mainOnly, scales, tuning.structure, tuning.intensity);
}
inline InterPass::ScheduleGains BlockGains(const Config& cfg, unsigned first, unsigned completed,
                                           FrequencyScales scales, GainRuntime runtime)
{
    return { Profiles::ProductGuidedHigh(first, completed, true,
                                         [&](unsigned p) { return PassGains(cfg, p, scales, runtime).high; }),
             Profiles::MeanGuidedLow(first, completed,
                                     [&](unsigned p) { return PassGains(cfg, p, scales, runtime).low; }) };
}
inline InterPass::GainSchedule Schedule(const Config& cfg, unsigned passes, FrequencyScales scales, GainRuntime runtime)
{
    return InterPass::MakeGainSchedule(passes, InterPass::Eligible(8u, scales.low, passes, false), true, false,
                                       [&](unsigned p) { return PassGains(cfg, p, scales, runtime); });
}
} // namespace DlssNr::SuperiorScaling
