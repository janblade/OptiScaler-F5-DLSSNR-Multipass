#pragma once

// Internal to the exposure scan: Auto's part of it (plan 2026-10-14-exposure-scan-all-apis, story 5). With the white
// point source on Auto the scan runs by itself, judges its candidates with the matcher (DlssNr_ExposureMatch.h) and lets
// go of what it does not need (the lifecycle: DlssNr_ExposureAuto.h). The candidate list and the backends are the
// scan's (DlssNr_ExposureScanCore.h); this keeps the history the matcher reads, the matcher's worker, the lifecycle and
// the found exposure the picture uses (DlssNr_ExposureScan.h AutoStatus, FoundExposure).
//
// Everything *Locked is called under Core::Mutex().

#include "DlssNr_ExposureScanCore.h"

#include <cstddef>

namespace DlssNr
{
namespace ExposureScan
{
namespace AutoScan
{
// The white point source is Auto
bool On();

// Auto's search is live: Auto, and [DlssNr] AutoExposureSearch or a developer override (ScanExposure,
// RecordExposureScan) wants candidates. Plain Auto with the key off is idle: nothing is held, no lifecycle, no status.
// (DlssNrExposureScanGate::AutoSearchLive)
bool SearchOn();

// The scan has nothing to do this frame because SearchOn() is false (Tick's not-wanted path): says once that Auto is
// not searching, and has the search start afresh when it comes back on. Atomics only, cheap on every frame.
void NoteIdle();

// Once per NR frame, by the pass that runs NR (Core::EndFrameLocked), before the recording's row
void FrameLocked(const FrameExposure& frame);

// Core::AdoptLocked takes no candidate of this rank: Auto has finished with candidates (the game hands its exposure
// over, the picture is already exposed, the game's upscaler is not D3D12, or the churn guard closed the search), or,
// once found or given up, a bigger buffer (rank 1), which would be held without ever being searched
bool ClosedLocked(int rank);

// The churn guard tripped (DlssNr_ExposureScanChurn.h): the game releases its buffers too fast to scan. Auto's search
// gives up for good: everything held is let go of and nothing is taken until SearchAgainLocked. No-op when Auto is not
// searching.
void ChurnLocked();

// The search has given up (found nothing, or churn) and "Search again" would start one
bool CanSearchAgainLocked();

// The user asked to search again: a new search from nothing. False when it had not given up.
bool SearchAgainLocked();

// Whether the backend copies this slot's value this frame: every candidate while watching and searching, only the match
// once found, none after giving up (those are held for the next search). Always true when Auto is not on.
bool CopiesLocked(size_t slot);

// Whether every candidate is copied (watching or searching, or Auto not on): candidates waiting for a slot are only
// rotated in then (Core::AdoptLocked)
bool SearchingLocked();
} // namespace AutoScan
} // namespace ExposureScan
} // namespace DlssNr
