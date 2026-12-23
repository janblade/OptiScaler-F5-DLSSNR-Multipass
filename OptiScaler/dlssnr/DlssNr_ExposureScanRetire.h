#pragma once

// When the D3D12 exposure scan may let go of what the GPU could still be using, kept apart so a host test can check it.
//
// The scan records copies of the game's buffers into a readback ring on the game's own command list. Two things must
// not happen before that list has finished on the GPU: releasing the reference the scan holds on a copied resource (the
// game may have released it already, so ours is the last one), and reading, or writing again, the readback slot the
// copies went into. Counting frames is not the same as the GPU being done: with frame generation the GPU runs several
// frames behind the game.
//
// So each Tick that records copies makes a Token: a flag that the lifetime tracker (DlssNr_GpuLifetime.h,
// AfterRecording) sets when the list has finished (kDone) or was reset without ever being submitted (kDiscarded: the
// copies never ran). When the list cannot be watched (the command list hooks are off) the token has no flag and falls
// back to a count of Ticks, long enough to cover frame generation's queue depth.

#include <atomic>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

namespace DlssNrExposureScanRetire
{
enum State : int
{
    kPending = 0,
    kDone = 1,
    kDiscarded = 2
};

// Ticks an unwatched list is given before its copies count as finished: the references and the slot are held that long
// instead (a reference held a little long only keeps a small resource alive; releasing early is the hang)
inline constexpr unsigned long long kUnwatchedTicks = 32;

// What the ring is given when no list was watched: the legacy depth of the ring
inline constexpr unsigned long long kUnwatchedSlotTicks = 4;

// A watched list that never reports finished (a list the game never resets or submits, a tracker that lost it) must not
// hold a reference and a readback slot for the rest of the session: after this many Ticks (about 30 s at 60 fps, longer
// at a low frame rate, like the parked NR items' freed-by-time fallback, DlssNr_Dx12.cpp FreeNrRetired) it counts as
// finished without having run. A list that is merely slow (frame generation keeps the GPU a few frames behind) is far
// inside the bound; releasing a reference a list still uses would be the hang, so the bound is long.
inline constexpr unsigned long long kWatchedMaxTicks = 1800;

struct Token
{
    std::shared_ptr<std::atomic<int>> state; // null: the list could not be watched
    unsigned long long tick = 0;             // the Tick that recorded it, counted from 1; 0: nothing was recorded

    bool Recorded() const { return tick != 0; }

    // The GPU is done with the copies (or they never ran). `lag`: Ticks to wait for a list that could not be watched
    bool Finished(unsigned long long now, unsigned long long lag) const
    {
        if (!Recorded())
            return true;

        if (state != nullptr)
            return state->load(std::memory_order_acquire) != kPending || now >= tick + kWatchedMaxTicks;

        return now >= tick + lag;
    }

    // Watched, never reported, and counted finished only because kWatchedMaxTicks passed
    bool Expired(unsigned long long now) const
    {
        return Recorded() && state != nullptr && state->load(std::memory_order_acquire) == kPending &&
               now >= tick + kWatchedMaxTicks;
    }

    // The copies ran, so the slot holds their values (a discarded or expired list left the slot as it was)
    bool Ran() const { return Recorded() && (state == nullptr || state->load(std::memory_order_acquire) == kDone); }
};

// The watcher the scan hands to the lifetime tracker (DlssNr_GpuLifetime.h): `state` is set when `commands` has
// finished on the GPU (kDone) or was reset without ever being submitted (kDiscarded). The callback only stores an
// atomic, so it is safe to run inside the tracker's Collect while the scan holds its own lock. False when the list is
// not tracked.
template <class Tracker, class List>
bool Watch(Tracker& tracker, List* commands, const std::shared_ptr<std::atomic<int>>& state)
{
    return tracker.AfterRecording(commands, [state](bool submitted) { state->store(submitted ? kDone : kDiscarded); });
}

// A new token for copies recorded this Tick: pending when the list is watched
inline Token Recorded(unsigned long long tick, std::shared_ptr<std::atomic<int>> watched)
{
    Token t;
    t.tick = tick;
    t.state = std::move(watched);
    return t;
}

// Whether a readback slot may be read and written again: the copies last recorded into it have finished
inline bool SlotFree(const Token& last, unsigned long long now) { return last.Finished(now, kUnwatchedSlotTicks); }

// Things let go of by the scan whose last copies may still be in flight, each with the tokens it waits for. `T` is
// whatever is released (an ID3D12Resource*).
template <class T> class Ledger
{
  public:
    // `waits`: the tokens of every copy that could include the thing (the ring's slots), unfinished ones only matter
    void Add(T item, std::vector<Token> waits) { _items.push_back({ std::move(item), std::move(waits) }); }

    // Hands every finished item to `release`; all of them when `all` (teardown, where the caller knows the GPU is
    // done). Returns how many were released.
    template <class F> size_t Release(unsigned long long now, bool all, F&& release)
    {
        size_t released = 0;

        for (size_t i = 0; i < _items.size();)
        {
            bool done = all;

            if (!done)
            {
                done = true;

                for (const Token& t : _items[i].waits)
                {
                    done = done && t.Finished(now, kUnwatchedTicks);

                    if (t.Expired(now))
                        ++_expired;
                }
            }

            if (!done)
            {
                ++i;
                continue;
            }

            release(_items[i].item);
            _items.erase(_items.begin() + (std::ptrdiff_t) i);
            ++released;
        }

        return released;
    }

    // Tokens that only counted as finished because they expired, since the last call (for one log line)
    size_t TakeExpired()
    {
        const size_t n = _expired;
        _expired = 0;
        return n;
    }

    bool Empty() const { return _items.empty(); }
    size_t Size() const { return _items.size(); }

  private:
    struct Entry
    {
        T item;
        std::vector<Token> waits;
    };

    std::vector<Entry> _items;
    size_t _expired = 0;
};
} // namespace DlssNrExposureScanRetire
