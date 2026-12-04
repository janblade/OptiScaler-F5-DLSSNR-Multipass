#pragma once

#include <algorithm>
#include <cstdint>

// Bounds shared by the ini reads, the menu and the pure smoothing policies. Every place that reads one
// of these values clamps it again: a hand-edited ini must not reach a policy with an out-of-range value.
namespace smoothing::config
{
inline constexpr int kStrengthMin = 1;
inline constexpr int kStrengthMax = 3;
inline constexpr int kDefaultStrength = 1;

inline constexpr uint32_t kMaxDeltaMin = 0;
inline constexpr uint32_t kMaxDeltaMax = 5000;
inline constexpr uint32_t kDefaultMaxDeltaUs = 500;

inline constexpr int kBufferDepthMin = 1;
inline constexpr int kBufferDepthMax = 3;
inline constexpr int kDefaultBufferDepth = 1;

inline constexpr float kBufferLatencyMin = 0.0f;
inline constexpr float kBufferLatencyMax = 33.3f;
inline constexpr float kDefaultBufferLatencyMs = 8.0f;

inline constexpr int kCadenceSourceMin = 1;
inline constexpr int kCadenceSourceMax = 2;
inline constexpr int kDefaultCadenceSource = 1;

template <typename T> constexpr T Clamp(T value, T low, T high)
{
    return value < low ? low : (value > high ? high : value);
}

constexpr int Strength(int value) { return Clamp(value, kStrengthMin, kStrengthMax); }
constexpr uint32_t MaxDeltaUs(uint32_t value) { return Clamp(value, kMaxDeltaMin, kMaxDeltaMax); }
constexpr int BufferDepth(int value) { return Clamp(value, kBufferDepthMin, kBufferDepthMax); }
constexpr int CadenceSource(int value) { return Clamp(value, kCadenceSourceMin, kCadenceSourceMax); }

inline float BufferLatencyMs(float value)
{
    if (value != value) // NaN from a hand-edited ini
        return kDefaultBufferLatencyMs;

    return Clamp(value, kBufferLatencyMin, kBufferLatencyMax);
}
} // namespace smoothing::config
