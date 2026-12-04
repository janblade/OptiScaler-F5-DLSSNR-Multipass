#pragma once

#include "Arbitration.h"
#include "BufferLevel.h"
#include "PresentScheduler.h"

#include <Config.h>
#include <State.h>
#include <misc/IdentifyGpu.h>
#include <native/NativeLowLatency.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

// Runtime owner of the post-render buffer. The mechanism is a bounded delay of the game's own Present:
// the finished back buffer is not flipped until the smoothed deadline, so the previous frame stays on
// screen for the hold. No swap chain is owned, no texture is copied and no thread is spawned, which keeps
// the fork's deadlock and GPU-lifetime risks out of the picture. The copy/pool model is a later follow-up.
//
// The present hook calls HoldBeforePresentUs once per game present; the menu reads LastHoldMs/Active.
class PostRenderBufferRuntime
{
  public:
    // Microseconds to wait before the real Present, 0 = present at once.
    uint64_t HoldBeforePresentUs(uint64_t nowUs)
    {
        auto* config = Config::Instance();
        auto& state = State::Instance();

        smoothing::Inputs in;
        in.deJitter = config->DeJitterEnabled.value_or_default();
        in.postRenderBuffer = config->PostRenderBufferEnabled.value_or_default();
        // activeFgOutput is the output applied at startup, not the live "Active" checkbox: an output can stay
        // selected while FG is off. FG started by the game through Streamline counts too.
        in.frameGeneration = (config->IsFGEnabled() && state.activeFgOutput != FGOutput::NoFG) ||
                             state.dlssgInputGameRequest.load(std::memory_order_relaxed).enabled;
        in.bufferAvailable = state.swapchainApi == API::DX12 &&
                             state.swapchainInteropApi == SwapchainInteropApi::None &&
                             !IdentifyGpu::getPrimaryGpu().usesDxvk;
        in.lowLatencyActive = native::lowlatency::Running();

        const auto level = smoothing::ClampLevel(config->BufferLevel.value_or_default());
        const float capFps = config->FramerateLimit.value_or_default();
        const double capCadenceMs = capFps > 0.0f ? 1000.0 / capFps : 1000.0 / 60.0;

        std::lock_guard lock(_mutex);

        // The next present happens after our own hold, so the raw timestamp would measure our delay as
        // game cadence. The clock removes the cumulative hold we added; subtracting only the last one
        // would cancel out in the interval and let the hold run away to the hard cap.
        const double nowMs = static_cast<double>(nowUs) / 1000.0;
        const double gameNowMs = _clock.GameTime(nowMs);
        _sched.Feed(gameNowMs);
        const double measured = _sched.CadenceMs();
        // Until two presents have been seen there is no measured cadence: the frame is released at once.
        const double cadence = measured > 0.0 ? measured : capCadenceMs;

        if (level != _level)
        {
            smoothing::PresentScheduleParams p;
            p.maxLatencyMs = smoothing::BudgetMs(level, cadence);
            p.window = 8;
            _sched = smoothing::PresentScheduler(p);
            // Re-seed from the same instant after a reset: no cadence is available yet.
            _sched.Feed(gameNowMs);
            _lastPresentUs = 0;
            _level = level;
        }

        const double budgetMs = smoothing::BudgetMs(level, cadence);
        in.bufferLatencyMs = budgetMs;
        // Stable level budget for the menu warning: the instantaneous hold can be 0 on a late frame
        // or before cadence is measured, which would make the warning read "0.0 ms".
        _budgetMs = budgetMs;

        const auto decision = smoothing::Decide(in);
        _mode = decision.mode;
        _warning = decision.warning;
        // Deadline scheduling: wait for the previous present plus one smoothed cadence, capped by the
        // level budget. A constant sleep would only add latency and cost FPS, not even out the intervals.
        const uint64_t holdUs = decision.mode == smoothing::Mode::PostRenderBuffer && measured > 0.0
                                    ? smoothing::PresentDeadline::WaitUs(nowUs, _lastPresentUs, cadence, budgetMs)
                                    : 0ULL;
        _holdMs = static_cast<double>(holdUs) / 1000.0;

        // Log the first buffer warning and each change, never every frame and never a DeJitter warning.
        const std::string text =
            smoothing::IsBufferWarning(decision.warning) ? smoothing::WarningText(decision) : std::string {};
        if (text != _lastLogged)
        {
            _lastLogged = text;
            _logPending = !text.empty();
        }

        if (decision.mode != smoothing::Mode::PostRenderBuffer)
        {
            _sched.Reset();
            _lastPresentUs = 0;
            return 0;
        }

        // The clock accumulates the hold so cadence stays the game's own time; the deadline uses wall
        // clock because the next Present happens after this wait.
        _clock.AddHold(_holdMs);
        _lastPresentUs = nowUs + holdUs;
        return holdUs;
    }

    bool Active() const
    {
        std::lock_guard lock(_mutex);
        return _mode == smoothing::Mode::PostRenderBuffer;
    }

    double LastHoldMs() const
    {
        std::lock_guard lock(_mutex);
        return _holdMs;
    }

    std::string Warning() const
    {
        std::lock_guard lock(_mutex);
        if (!smoothing::IsBufferWarning(_warning))
            return {};
        return smoothing::WarningText({ _mode, _warning, _budgetMs });
    }

    // One-shot log hook for the present thread: returns the current warning once after each change.
    std::string PendingWarningLog()
    {
        std::lock_guard lock(_mutex);
        if (!_logPending)
            return {};
        _logPending = false;
        return _lastLogged;
    }

  private:
    mutable std::mutex _mutex;
    smoothing::HoldFreeClock _clock;
    smoothing::PresentScheduler _sched;
    smoothing::BufferLevel _level = smoothing::BufferLevel::Low;
    smoothing::Mode _mode = smoothing::Mode::None;
    smoothing::Warning _warning = smoothing::Warning::None;
    double _holdMs = 0.0;
    double _budgetMs = 0.0;
    uint64_t _lastPresentUs = 0;
    std::string _lastLogged;
    bool _logPending = false;
};

// One instance for the present hook and the menu.
inline PostRenderBufferRuntime& PostRenderBuffer()
{
    static PostRenderBufferRuntime runtime;
    return runtime;
}