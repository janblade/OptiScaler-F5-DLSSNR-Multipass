#pragma once

#include <cmath>
#include <optional>

namespace xefg
{
// [XeFG] SceneChangeThreshold: how readily XeFG treats a frame as a scene change and shows copies of the real frame
// instead of interpolating. Intel's range is 0 to 1 and its own default 0.7 (higher = more sensitive). "auto" makes no
// call at all, so Intel's default stays.
constexpr float kSceneThresholdMin = 0.0f;
constexpr float kSceneThresholdMax = 1.0f;

// What to hand XeFG for the ini value: clamped to Intel's range; nothing for auto and for a value that is not a number
inline std::optional<float> SceneThresholdToApply(std::optional<float> configured)
{
    if (!configured.has_value() || std::isnan(*configured))
        return std::nullopt;

    if (*configured < kSceneThresholdMin)
        return kSceneThresholdMin;

    if (*configured > kSceneThresholdMax)
        return kSceneThresholdMax;

    return configured;
}

enum class SceneThresholdOutcome
{
    NotSet,   // auto: no call
    NoExport, // this libxess_fg does not have the call: no call
    Applied,
    Failed // the call was made and refused: logged by the caller, frame generation goes on
};

// The one place that decides the call, once per context (the caller runs it right after a context was created).
// `call(threshold)` returns true when XeFG accepted it; `applied` gets the value that was passed.
template <typename Call>
SceneThresholdOutcome ApplySceneThreshold(std::optional<float> configured, bool hasExport, Call&& call, float& applied)
{
    const auto value = SceneThresholdToApply(configured);

    if (!value.has_value())
        return SceneThresholdOutcome::NotSet;

    if (!hasExport)
        return SceneThresholdOutcome::NoExport;

    applied = *value;
    return call(*value) ? SceneThresholdOutcome::Applied : SceneThresholdOutcome::Failed;
}
} // namespace xefg
