#pragma once

#include <cstdint>

namespace xefg
{
// When XeFG's UI composition is switched on and off. It is only worth having while a HUD-less picture is tagged, so
// the state follows the config AND the HUD-less: switched on when one arrives, off when none came for a while (HUDFix
// unticked, HUD-less disabled, the game stopped sending it) or the setting went off. Each change costs a 10 frame
// pause, so a HUD-less missed on a frame or two (HUDFix misses ~3.5 % of frames) must not toggle it.
class UiCompositionPolicy
{
  public:
    enum class Action
    {
        None,
        Enable,
        Disable
    };

    // Frames without a HUD-less before it is let go: a few seconds of misses in a row never happen while HUDFix works;
    // a HUD-less every frame has nothing to count
    static constexpr int kMissLimit = 120;
    // Same with HUDFix off: nothing captures a HUD-less then, so only a game that tags its own keeps it
    static constexpr int kMissLimitNoHudfix = 10;
    // After it was let go for lack of a HUD-less, it only comes back after this many dispatched frames in a row with
    // one, and the miss limit doubles each time (up to this many times over), so a game that tags a HUD-less now and
    // then does not flip it on and off every few frames
    static constexpr int kReenableFrames = 30;
    static constexpr int kMaxLimitScale = 8;

    // Once per dispatched frame. `wanted`: the config asks for it and HUD-less is not disabled. `hudless`: the frame
    // being dispatched has one tagged. `hudlessAny`: any frame slot has one (only a frame with none is a miss).
    // `hudfix`: HUDFix is on.
    Action Frame(bool wanted, bool hudless, bool hudlessAny, bool hudfix)
    {
        if (!wanted)
            return ConfigOff();

        if (hudless)
        {
            _misses = 0;
            if (_holdOff && ++_hits < kReenableFrames)
                return Action::None;

            _holdOff = false;
            _hits = 0;
            return Set(true, Reason::Hudless);
        }

        _hits = 0;

        if (!_applied || hudlessAny)
            return Action::None;

        const int limit = (hudfix ? kMissLimit : kMissLimitNoHudfix) * _limitScale;
        if (++_misses >= limit)
            return DropForNoHudless();

        return Action::None;
    }

    // Frame generation is about to come back after a pause. That pause is the free moment to switch composition off:
    // do it now when it is not wanted, or when HUDFix is off and no slot has a HUD-less, instead of costing a second
    // pause later
    Action Resume(bool wanted, bool hudlessAny, bool hudfix)
    {
        if (!_applied)
            return Action::None;

        if (!wanted)
            return ConfigOff();

        if (!hudfix && !hudlessAny)
            return DropForNoHudless();

        return Action::None;
    }

    // A new XeFG context starts with composition off
    void Reset()
    {
        _applied = false;
        _misses = 0;
        _hits = 0;
        _holdOff = false;
        _limitScale = 1;
    }

    bool Applied() const { return _applied; }

    enum class Reason
    {
        Config,
        Hudless,
        NoHudless
    };
    Reason LastReason() const { return _reason; }

  private:
    Action ConfigOff()
    {
        _misses = 0;
        _hits = 0;
        _holdOff = false;
        _limitScale = 1;
        return Set(false, Reason::Config);
    }

    Action DropForNoHudless()
    {
        _misses = 0;
        _hits = 0;
        _holdOff = true;
        if (_limitScale < kMaxLimitScale)
            _limitScale *= 2;
        return Set(false, Reason::NoHudless);
    }

    Action Set(bool on, Reason reason)
    {
        if (on == _applied)
            return Action::None;

        _applied = on;
        _reason = reason;
        return on ? Action::Enable : Action::Disable;
    }

    bool _applied = false;
    int _misses = 0;
    int _hits = 0;
    bool _holdOff = false;
    int _limitScale = 1;
    Reason _reason = Reason::Config;
};
} // namespace xefg
