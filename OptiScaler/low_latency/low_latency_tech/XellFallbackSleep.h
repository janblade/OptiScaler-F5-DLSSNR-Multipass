#pragma once

// Where XeLL sleeps for a game that sends frame markers but never calls Sleep (Red Dead Redemption 2 with Reflex off
// in its menu and Force Reflex = Force Enable). A sleep in the SIMULATION_START marker is too late for a game that
// marks its input first: the wait then makes the input older, and without a cap XeLL hardly waits at all (measured:
// 44-46 ms to Present against 29 ms with the game's own sleep, same cap). For such a game the sleep runs in the
// frame's INPUT_SAMPLE marker, the place the game's own Sleep has with Reflex on. Every other game keeps
// SIMULATION_START.

#include <atomic>
#include <cstdint>

namespace native::lowlatency
{
class XellFallbackSleep
{
  public:
    // Frames without a Sleep of the input before the markers do the sleeping
    static constexpr uint64_t kFramesWithoutSleep = 10;
    // Frames in a row with the input marked before the simulation start, on its thread, before the sleep moves there
    static constexpr uint32_t kOrderedFrames = 3;
    // An id this far below the last sleep's is another count (OptiScaler's calls ran before the game's own), not a
    // late marker
    static constexpr uint64_t kOtherCount = 64;

    // The input sleeps for this frame id: false = a marker slept for it already (the game started to sleep in the
    // middle of a frame), once
    bool OnSleep(uint64_t id)
    {
        _sleepId = id;

        if (_sleptId != id)
            return true;

        _sleptId = 0;
        return false;
    }

    void OnSimulationEnd(uint64_t id) { _simEndId = id; }

    void OnPresentStart(uint64_t id, uint32_t thread)
    {
        _presentId = id;
        _presentThread = thread;
    }

    // The frame's INPUT_SAMPLE, before it goes to XeLL: true = sleep for this id now
    bool OnInputSample(uint64_t id, uint32_t thread)
    {
        NoteCount(id);
        _inputId = id;
        _inputThread = thread;

        // Inside or after its frame's simulation, on another thread, or an order not seen often enough: not here
        if (!Needed(id) || id <= _simId || thread != _simThread || _ordered < kOrderedFrames || _sleptId == id)
            return false;

        // Not while the frame before still simulates, or waits on this thread to be presented: the wait would hold it
        // back
        if (!LastFrameLeft(thread))
            return false;

        _sleptId = id;
        return true;
    }

    // The frame's SIMULATION_START, before it goes to XeLL: true = sleep for this id now
    bool OnSimulationStart(uint64_t id, uint32_t thread)
    {
        NoteCount(id);
        const bool ordered = _inputId == id && _inputThread == thread;
        const uint32_t frames = _ordered;
        _ordered = !ordered ? 0 : frames < kOrderedFrames ? frames + 1 : frames;
        _simId = id;
        _simThread = thread;

        if (!Needed(id) || _sleptId == id)
            return false;

        _sleptId = id;
        return true;
    }

    uint64_t SimulationId() const { return _simId; }

  private:
    // The frame ids start over below the last sleep's: that sleep says nothing about them
    void NoteCount(uint64_t id)
    {
        if (id + kOtherCount < _sleepId)
            _sleepId = 0;
    }

    bool Needed(uint64_t id) const { return _sleepId + kFramesWithoutSleep < id; }

    bool LastFrameLeft(uint32_t thread) const
    {
        // Some games send no SIMULATION_END, or not in every scene: it only counts while they come
        const bool sendsEnds = _simEndId != 0 && _simEndId + kFramesWithoutSleep >= _simId;

        if (sendsEnds && _simEndId < _simId)
            return false;

        return _presentThread != thread || _presentId >= _simId;
    }

    // Atomic: a game may mark its input, its simulation and its presents on different threads
    std::atomic<uint64_t> _sleepId = 0; // the last id the input slept for
    std::atomic<uint64_t> _simId = 0;
    std::atomic<uint64_t> _simEndId = 0;
    std::atomic<uint64_t> _inputId = 0;
    std::atomic<uint64_t> _presentId = 0;
    std::atomic<uint64_t> _sleptId = 0; // the last id a marker slept for
    std::atomic<uint32_t> _simThread = 0;
    std::atomic<uint32_t> _inputThread = 0;
    std::atomic<uint32_t> _presentThread = 0;
    std::atomic<uint32_t> _ordered = 0;
};
} // namespace native::lowlatency
