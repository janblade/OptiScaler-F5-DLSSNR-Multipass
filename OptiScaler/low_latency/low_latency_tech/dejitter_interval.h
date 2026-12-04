#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

// Pure cadence policy for the FPS limiter: no device, no game, no config reads. The caller feeds one
// timestamp per game frame and reads back the interval to wait. A median keeps one hitch from becoming
// the new cadence; blending and hysteresis keep the interval from jumping between frames.
namespace lowlatency
{
struct DeJitterParams
{
    uint32_t window = 8;       // samples in the median
    uint32_t maxDeltaUs = 500; // max deviation from the requested cap (0 = no cap-based clamp)
    uint32_t nominalUs = 0;    // 1000000 / FramerateLimit, 0 = no cap
    double alpha = 0.25;       // blend with the previous target
    uint32_t stallFactor = 3;  // an interval over this multiple of the cap is a hitch, not a cadence
    uint32_t minUs = 5000;
    uint32_t maxUs = 50000;
    uint32_t hysteresisUs = 50;
};

class DeJitterInterval
{
  public:
    explicit DeJitterInterval(DeJitterParams params = {}) : _p(params)
    {
        _p.window = std::clamp(_p.window, 1u, 64u);
        _p.alpha = std::clamp(_p.alpha, 0.0, 1.0);
        _p.stallFactor = std::clamp(_p.stallFactor, 2u, 100u);
        _samples.reserve(_p.window);
        Reset();
    }

    void Reset()
    {
        _samples.clear();
        _lastFeedUs = 0;
        _targetUs = 0;
        _publishedUs = 0;
    }

    void Feed(uint64_t nowUs)
    {
        if (nowUs == 0 || (_lastFeedUs != 0 && nowUs <= _lastFeedUs))
            return; // first call, duplicate or out of order: never a cadence sample

        const uint64_t raw = _lastFeedUs == 0 ? 0 : nowUs - _lastFeedUs;
        _lastFeedUs = nowUs;

        // A long stall is a hitch. Do not teach the median to wait that long: drop the window and let
        // the next normal frame start a fresh one.
        if (raw != 0 && _p.nominalUs != 0 && raw > static_cast<uint64_t>(_p.nominalUs) * _p.stallFactor)
        {
            _samples.clear();
            _targetUs = 0;
            _publishedUs = 0;
            return;
        }

        if (raw == 0 || raw > UINT32_MAX)
            return;

        _samples.push_back(static_cast<uint32_t>(raw));
        if (_samples.size() > _p.window)
            _samples.erase(_samples.begin());

        std::vector<uint32_t> sorted(_samples);
        const auto mid = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2);
        std::nth_element(sorted.begin(), mid, sorted.end());
        const uint32_t median = *mid;

        const double blended = _targetUs == 0 ? static_cast<double>(median)
                                              : _targetUs + _p.alpha * (static_cast<double>(median) - _targetUs);
        _targetUs = ClampTarget(blended);

        const int64_t diff = static_cast<int64_t>(_targetUs) - static_cast<int64_t>(_publishedUs);
        const int64_t hysteresis = static_cast<int64_t>(_p.hysteresisUs);
        if (_publishedUs == 0 || diff < -hysteresis || diff > hysteresis)
            _publishedUs = _targetUs;
    }

    // 0 means "not enough frames yet": the caller keeps its own interval.
    uint32_t IntervalUs() const { return _publishedUs; }

  private:
    uint32_t ClampTarget(double value) const
    {
        uint32_t low = _p.minUs;
        uint32_t high = _p.maxUs;

        if (_p.nominalUs != 0)
        {
            const uint32_t delta = std::min(_p.maxDeltaUs, _p.nominalUs);
            low = std::max(low, _p.nominalUs - delta);
            high = std::min(high, _p.nominalUs + _p.maxDeltaUs);
        }

        if (low > high) // a cap outside the hard bounds: stay inside the bounds
        {
            low = _p.minUs;
            high = _p.maxUs;
        }

        const double clamped = std::clamp(value, static_cast<double>(low), static_cast<double>(high));
        return static_cast<uint32_t>(clamped + 0.5);
    }

    DeJitterParams _p;
    std::vector<uint32_t> _samples;
    uint64_t _lastFeedUs = 0;
    uint32_t _targetUs = 0;
    uint32_t _publishedUs = 0;
};
} // namespace lowlatency
