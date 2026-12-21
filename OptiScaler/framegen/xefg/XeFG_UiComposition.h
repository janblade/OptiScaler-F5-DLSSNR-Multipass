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

    // Once per dispatched frame. `wanted`: the config asks for it and HUD-less is not disabled. `hudless`: this
    // frame has one tagged. `hudfix`: HUDFix is on.
    Action Frame(bool wanted, bool hudless, bool hudfix)
    {
        if (!wanted)
        {
            _misses = 0;
            return Set(false, Reason::Config);
        }

        if (hudless)
        {
            _misses = 0;
            return Set(true, Reason::Hudless);
        }

        if (!_applied)
            return Action::None;

        const int limit = hudfix ? kMissLimit : kMissLimitNoHudfix;
        if (++_misses >= limit)
        {
            _misses = 0;
            return Set(false, Reason::NoHudless);
        }

        return Action::None;
    }

    // A new XeFG context starts with composition off
    void Reset()
    {
        _applied = false;
        _misses = 0;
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
    Reason _reason = Reason::Config;
};
} // namespace xefg
