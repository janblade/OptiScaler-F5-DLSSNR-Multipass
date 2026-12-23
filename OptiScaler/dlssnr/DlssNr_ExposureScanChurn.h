#pragma once

// The churn guard of the D3D12 exposure scan, kept apart so a host test can check it.
//
// Issue 480 (FF7 Rebirth): about 20 times a second the scan adopted a tiny buffer the engine made for one pass and
// "let go: the game has released it" a moment later, until the device hung. A buffer the game frees within moments is a
// transient, not an exposure (that one lives for the whole session), so a game that does this over and over is not one
// the scan can search safely. When the game has released more candidates than kLetGos within kWindowSeconds, the scan
// stops taking new ones for the session (and Auto's search closes: DlssNr_ExposureAuto.h GiveUpForGood). The user can
// open it again from the menu ("Search again").
//
// 128: a level unload can free every one of the 64 candidates at once and a few more that waited for a slot, which is
// not churn; FF7's ~20 a second reaches 128 in about six seconds.

#include <cstddef>
#include <deque>
#include <utility>

namespace DlssNrExposureScanChurn
{
inline constexpr unsigned int kLetGos = 128;
inline constexpr float kWindowSeconds = 10.0f;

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
