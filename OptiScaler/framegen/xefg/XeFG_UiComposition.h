#pragma once

namespace xefg
{
// When XeFG's UI composition is switched on and off: on at the first HUD-less picture, then it stays on until the
// setting (or something else that rules it out, see XeFG_Dx12::UiCompositionWanted) switches it off. Each change costs
// a 10 frame pause of frame generation.
// It does not go off when the HUD-less stops: our init leaves the UI mode at AUTO, which picks it from the inputs given
// (f5low: every frame), and with neither a HUD-less nor a UI picture that is the same as composition off. Guessing that
// the HUD-less stopped made frame generation drop about once a second in a game that tags its own: no HUD-less is taken
// while paused, so every resume looked like a stop.
class UiCompositionPolicy
{
  public:
    enum class Action
    {
        None,
        Enable,
        Disable
    };

    // Once per dispatched frame. `wanted`: the config asks for it and nothing rules it out. `hudless`: the frame being
    // dispatched has one tagged
    Action Frame(bool wanted, bool hudless)
    {
        if (!wanted)
            return Set(false);

        return hudless ? Set(true) : Action::None;
    }

    // Frame generation is about to come back after a pause: the free moment to switch composition off when it is not
    // wanted any more, instead of a second pause later
    Action Resume(bool wanted) { return wanted ? Action::None : Set(false); }

    // A new XeFG context starts with composition off
    void Reset() { _applied = false; }

    bool Applied() const { return _applied; }

  private:
    Action Set(bool on)
    {
        if (on == _applied)
            return Action::None;

        _applied = on;
        return on ? Action::Enable : Action::Disable;
    }

    bool _applied = false;
};
} // namespace xefg
