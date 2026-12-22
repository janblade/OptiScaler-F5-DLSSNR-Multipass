#pragma once

// When the D3D12 exposure scan runs (DlssNr_ExposureScan.cpp), kept apart so a host test can check it.
//
// Not while NR runs on a finished picture: that pass keeps its own display white point and never reads what the scan
// finds, and copying the game's buffers for nothing hung FF7 Rebirth on an 8 GB card (DRED stopped inside the scan's
// copies, first on frame generation's queue, then on the game's own list). Only the frame's own answer counts: with
// [DlssNr] FinishedPicture set, NR still runs at the upscaler under the virtual upscaler's backend, where Automatic
// exposure uses the scan. Before NR's first frame there is no answer yet, and the setting stands in.

namespace DlssNrExposureScanGate
{
// The frame's answer as stored: -1 until NR's first frame, then 0 or 1
inline constexpr int kNoFrameYet = -1;

inline constexpr bool FinishedPictureNow(int noted, bool setting) { return noted < 0 ? setting : noted != 0; }

// `asked`: ScanExposure, RecordExposureScan or white point source Scan. `autoOn`: white point source Auto.
// `autoSearch`: [DlssNr] AutoExposureSearch. Plain Auto no longer copies the game's buffers unless asked to: the copies
// hung FF7 Rebirth again (issue 480) and the search found nothing there. The explicit modes are unchanged.
inline constexpr bool Wanted(bool asked, bool autoOn, bool autoSearch, bool finishedPicture)
{
    return (asked || (autoOn && autoSearch)) && !finishedPicture;
}

// Would run, but stands aside for a finished picture (Auto's status line and the log say so instead of going quiet)
inline constexpr bool Paused(bool asked, bool autoOn, bool autoSearch, bool finishedPicture)
{
    return (asked || (autoOn && autoSearch)) && finishedPicture;
}

// Auto's own search (lifecycle, status line, found exposure) is live: Auto, and either the key or a developer override
// (ScanExposure, RecordExposureScan) wants candidates. With the key off and nothing asked it is idle, and the lifecycle
// state is started afresh when it comes back on.
// The search went from idle to live: its state starts afresh
inline constexpr bool RestartNeeded(bool wasLive, bool live) { return live && !wasLive; }

inline constexpr bool AutoSearchLive(bool askedByOverride, bool autoOn, bool autoSearch)
{
    return autoOn && (autoSearch || askedByOverride);
}
} // namespace DlssNrExposureScanGate
