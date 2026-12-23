#pragma once

// The churn guard of the D3D12 exposure scan, kept apart so a host test can check it.
//
// Issue 480 (FF7 Rebirth): about 20 times a second the scan adopted a tiny buffer the engine made for one pass and
// "let go: the game has released it" a moment later, until the device hung. A buffer the game frees within moments of
// the scan taking it, after the scan has copied it, is a transient, not an exposure (that one lives for the whole
// session), so a game that does this over and over is not one the scan can search safely.
//
// Only that counts (CountsAsTransient): a candidate the scan never copied (held while Auto had found its match or had
// given up, or waiting for a slot) and an old one (a level unload frees buffers that lived for minutes) are not churn.
// When more than kLetGos transients are released within kWindowSeconds, the scan stops taking new D3D12 candidates for
// the session, and Auto's search gives up for good (DlssNr_ExposureAuto.h GiveUpForGood) unless it already found the
// exposure. The menu's "Search again" (Auto) or "Scan again" (white point source Scanned exposure) opens it again.
//
// 128 within 10 s: FF7's ~20 a second reaches it in about six seconds; a scene change that frees every one of the 64
// candidates at once does not, even when they were all young.

#include <cstddef>
#include <deque>
#include <utility>

namespace DlssNrExposureScanChurn
{
inline constexpr unsigned int kLetGos = 128;
inline constexpr float kWindowSeconds = 10.0f;

// A candidate released by the game this soon after the scan took it, and after a copy of it was recorded, is a
// transient
inline constexpr double kTransientSeconds = 2.0;

inline constexpr bool CountsAsTransient(bool copied, double ageSeconds)
{
    return copied && ageSeconds < kTransientSeconds;
}

class Guard
{
  public:
    // `n` candidates the game released at time `seconds`. Returns true once, when this makes the guard trip.
    bool Note(double seconds, unsigned int n)
    {
        if (_tripped || n == 0)
            return false;

        _events.emplace_back(seconds, n);
        _inWindow += n;

        while (!_events.empty() && seconds - _events.front().first > kWindowSeconds)
        {
            _inWindow -= _events.front().second;
            _events.pop_front();
        }

        if (_inWindow > kLetGos)
        {
            _tripped = true;
            return true;
        }

        return false;
    }

    bool Tripped() const { return _tripped; }

    // Released candidates in the window now (for the log line)
    unsigned int InWindow() const { return _inWindow; }

    void Reset()
    {
        _events.clear();
        _inWindow = 0;
        _tripped = false;
    }

  private:
    std::deque<std::pair<double, unsigned int>> _events;
    unsigned int _inWindow = 0;
    bool _tripped = false;
};
} // namespace DlssNrExposureScanChurn
