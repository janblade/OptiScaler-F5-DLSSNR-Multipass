#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

// Pure deadline policy for a post-render buffer: when a finished frame may be shown. It never owns a
// swapchain, a queue or a thread. A frame is never held longer than the latency budget; if the cadence
// is not known yet the frame is released immediately, so an unproven feature cannot add latency.
namespace smoothing
{
struct PresentScheduleParams
{
    double maxLatencyMs = 8.0;
    uint32_t window = 8;
    double minIntervalMs = 1.0;
    double maxIntervalMs = 1000.0;
};

// Present timestamps include the hold we add before the real Present. To measure the game's own cadence,
// subtract the *cumulative* hold applied so far. Subtracting only the last hold cancels out in the
// interval (both endpoints shift) and feeds the hold back into the measured cadence: with a one-frame
// hold that has no stable point and the hold runs away to the hard cap.
class HoldFreeClock
{
  public:
    double GameTime(double nowMs) const { return nowMs - _heldMs; }
    void AddHold(double holdMs) { _heldMs += holdMs; }

  private:
    double _heldMs = 0.0;
};

// Sleep toward the cadence of the previous real Present instead of adding a fixed delay: a constant
// hold does not make intervals more even. The wait is capped by the level's budget and skipped when the
// game is already late, so a slow frame is never held back.
class PresentDeadline
{
  public:
    static uint64_t WaitUs(uint64_t nowUs, uint64_t lastPresentUs, double cadenceMs, double budgetMs)
    {
        if (!(cadenceMs > 0.0) || !(budgetMs > 0.0) || lastPresentUs == 0)
            return 0;

        const double deadlineUs = static_cast<double>(lastPresentUs) + cadenceMs * 1000.0;
        return static_cast<uint64_t>(std::clamp(deadlineUs - static_cast<double>(nowUs), 0.0, budgetMs * 1000.0));
    }
};

class PresentScheduler
{
  public:
    enum class Decision : uint8_t
    {
        Wait,
        Present
    };

    explicit PresentScheduler(PresentScheduleParams params = {}) : _p(params)
    {
        _p.window = std::clamp(_p.window, 1u, 64u);
        _p.maxLatencyMs = Valid(_p.maxLatencyMs) ? std::clamp(_p.maxLatencyMs, 0.0, 50.0) : 8.0;
        _samples.reserve(_p.window);
        Reset();
    }

    void Reset()
    {
        _samples.clear();
        _lastFeedMs = 0.0;
    }

    // One timestamp per game present (not per generated frame).
    void Feed(double nowMs)
    {
        if (!(nowMs > 0.0) || nowMs < _lastFeedMs)
            return;

        const double raw = _lastFeedMs == 0.0 ? 0.0 : nowMs - _lastFeedMs;
        _lastFeedMs = nowMs;

        if (!(raw >= _p.minIntervalMs && raw <= _p.maxIntervalMs))
            return;

        _samples.push_back(raw);
        if (_samples.size() > _p.window)
            _samples.erase(_samples.begin());
    }

    double CadenceMs() const
    {
        if (_samples.empty())
            return 0.0;

        std::vector<double> sorted(_samples);
        const auto mid = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2);
        std::nth_element(sorted.begin(), mid, sorted.end());
        return *mid;
    }

    double DeadlineMs(double enqueueMs) const
    {
        const double cadence = CadenceMs();
        if (cadence <= 0.0)
            return enqueueMs; // no cadence measured yet: do not hold the frame

        return enqueueMs + std::min(cadence, _p.maxLatencyMs);
    }

    bool Expired(double nowMs, double enqueueMs) const { return nowMs - enqueueMs >= _p.maxLatencyMs; }

    Decision Decide(double nowMs, double enqueueMs) const
    {
        if (Expired(nowMs, enqueueMs) || nowMs >= DeadlineMs(enqueueMs))
            return Decision::Present;

        return Decision::Wait;
    }

  private:
    static bool Valid(double value) { return value == value; }

    PresentScheduleParams _p;
    std::vector<double> _samples;
    double _lastFeedMs = 0.0;
};
} // namespace smoothing
