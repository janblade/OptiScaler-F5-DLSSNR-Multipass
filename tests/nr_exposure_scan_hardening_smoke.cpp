// Host check of the exposure scan's safeguards (issue 480, FF7 Rebirth): the committed-only mark
// (DlssNr_ExposureScanCommitted.h), the churn guard (DlssNr_ExposureScanChurn.h) and the retire bookkeeping that keeps a
// reference or a readback slot until the GPU has finished the list that copied into it (DlssNr_ExposureScanRetire.h).
// The lifecycle (no automatic re-search, give up for good, search again) is in nr_exposure_auto_smoke. No GPU, no game.
// cl /std:c++20 /EHsc /W4 tests/nr_exposure_scan_hardening_smoke.cpp
#include "../OptiScaler/dlssnr/DlssNr_ExposureScanChurn.h"
#include "../OptiScaler/dlssnr/DlssNr_ExposureScanCommitted.h"
#include "../OptiScaler/dlssnr/DlssNr_ExposureScanRetire.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

using namespace DlssNrExposureScanRetire;

static int fails = 0;
#define CHECK(c)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                                \
            ++fails;                                                                                                   \
        }                                                                                                              \
    } while (0)

// A resource that keeps private data like a real one, and loses it with the object
struct FakeResource
{
    std::map<GUID, std::vector<unsigned char>, bool (*)(const GUID&, const GUID&)> data { [](const GUID& a, const GUID& b)
                                                                                         { return memcmp(&a, &b, sizeof(GUID)) < 0; } };
    HRESULT SetPrivateData(const GUID& key, UINT size, const void* value)
    {
        data[key].assign((const unsigned char*) value, (const unsigned char*) value + size);
        return S_OK;
    }
    HRESULT GetPrivateData(const GUID& key, UINT* size, void* value)
    {
        const auto it = data.find(key);
        if (it == data.end())
            return E_FAIL;
        if (*size < it->second.size())
            return E_NOT_SUFFICIENT_BUFFER;
        *size = (UINT) it->second.size();
        memcpy(value, it->second.data(), it->second.size());
        return S_OK;
    }
};

int main()
{
    // ---- committed-only ----
    {
        FakeResource committed, placed;
        DlssNrExposureScanCommitted::Mark(&committed); // what NoteResource does for a committed resource only
        CHECK(DlssNrExposureScanCommitted::IsMarked(&committed));
        CHECK(!DlssNrExposureScanCommitted::IsMarked(&placed)); // the placed hook never marks: NoteUav turns it away
        CHECK(!DlssNrExposureScanCommitted::IsMarked((FakeResource*) nullptr));

        // A new object at an old address has no mark: the mark lives and dies with the resource
        FakeResource* again = new FakeResource;
        DlssNrExposureScanCommitted::Mark(again);
        delete again;
        again = new FakeResource;
        CHECK(!DlssNrExposureScanCommitted::IsMarked(again));
        delete again;

        // Another value under the key is not a mark
        FakeResource other;
        const unsigned int wrong = 7;
        other.SetPrivateData(DlssNrExposureScanCommitted::kKey, sizeof(wrong), &wrong);
        CHECK(!DlssNrExposureScanCommitted::IsMarked(&other));
    }

    // ---- churn guard ----
    {
        using namespace DlssNrExposureScanChurn;

        // FF7's pattern: ~20 a second trips it within the window
        Guard g;
        bool tripped = false;
        double tripAt = 0.0;
        for (int i = 0; i < 400 && !tripped; ++i)
        {
            tripped = g.Note(i * 0.05, 1);
            tripAt = i * 0.05;
        }
        CHECK(tripped && g.Tripped() && tripAt < kWindowSeconds);
        CHECK(!g.Note(100.0, 5)); // trips once
        g.Reset();
        CHECK(!g.Tripped() && g.InWindow() == 0);

        // A level unload frees every candidate at once (64) and the ones that waited: not churn
        Guard unload;
        CHECK(!unload.Note(5.0, 64));
        CHECK(!unload.Note(5.1, 64)); // exactly kLetGos in the window: still not over
        CHECK(!unload.Tripped());
        CHECK(unload.Note(5.2, 1)); // one more tips it

        // Slow turnover never trips, however long: the window slides
        Guard slow;
        for (int i = 0; i < 5000; ++i)
            CHECK(!slow.Note(i * 1.0, 3)); // 3 a second = 30 in the window
        CHECK(!slow.Tripped() && slow.InWindow() <= 33);

        // A burst then quiet: the burst leaves the window, a later one counts on its own
        Guard burst;
        CHECK(!burst.Note(0.0, 100));
        CHECK(!burst.Note(30.0, 100));
        CHECK(!burst.Tripped());
        CHECK(burst.Note(31.0, 60)); // 160 within 10 s

        CHECK(!Guard().Note(1.0, 0));
    }

    // ---- what counts as churn: transients only ----
    {
        using namespace DlssNrExposureScanChurn;

        CHECK(CountsAsTransient(true, 0.1) && CountsAsTransient(true, 1.9));
        CHECK(!CountsAsTransient(true, 2.0) && !CountsAsTransient(true, 60.0)); // a level unload frees old buffers
        CHECK(!CountsAsTransient(false, 0.1));                                  // never copied (held in Found / waiting)

        // 200 releases of candidates aged 60 s (one level's worth, then more): never trips
        Guard old;
        for (int i = 0; i < 200; ++i)
            old.Note(i * 0.01, CountsAsTransient(true, 60.0) ? 1 : 0);
        CHECK(!old.Tripped() && old.InWindow() == 0);

        // 200 candidates the game never saw copied, released young: not churn either
        Guard held;
        for (int i = 0; i < 200; ++i)
            held.Note(i * 0.01, CountsAsTransient(false, 0.5) ? 1 : 0);
        CHECK(!held.Tripped());

        // FF7's stream: ~20 a second, each freed 50 ms after it was taken and copied
        Guard ff7;
        bool tripped = false;
        for (int i = 0; i < 400 && !tripped; ++i)
            tripped = ff7.Note(i * 0.05, CountsAsTransient(true, 0.05) ? 1 : 0);
        CHECK(tripped);
    }

    // ---- tokens: when the GPU is done ----
    {
        const auto watched = [] { return std::make_shared<std::atomic<int>>(kPending); };

        Token none;
        CHECK(none.Finished(0, 32) && !none.Ran() && SlotFree(none, 0));

        // Watched: finished when the flag says so, not by the count
        Token t = Recorded(10, watched());
        CHECK(!t.Finished(10, 32) && !t.Finished(1000, 32) && !SlotFree(t, 1000) && !t.Ran());
        t.state->store(kDone);
        CHECK(t.Finished(10, 32) && t.Ran() && SlotFree(t, 10));

        // Reset without being submitted: finished, never ran (the slot holds nothing new)
        Token d = Recorded(11, watched());
        d.state->store(kDiscarded);
        CHECK(d.Finished(11, 32) && !d.Ran());

        // Watched but never reported: finished by time without having run, and says so
        Token stuck = Recorded(5, watched());
        CHECK(!stuck.Finished(5 + kWatchedMaxTicks - 1, 32) && !stuck.Expired(5 + kWatchedMaxTicks - 1));
        CHECK(stuck.Finished(5 + kWatchedMaxTicks, 32) && stuck.Expired(5 + kWatchedMaxTicks) && !stuck.Ran());
        stuck.state->store(kDone);
        CHECK(!stuck.Expired(5 + kWatchedMaxTicks) && stuck.Ran()); // reported after all

        // Unwatched: by count only, the slot after kUnwatchedSlotTicks, a reference after kUnwatchedTicks
        Token u = Recorded(10, nullptr);
        CHECK(u.Ran());
        CHECK(!SlotFree(u, 10 + kUnwatchedSlotTicks - 1) && SlotFree(u, 10 + kUnwatchedSlotTicks));
        CHECK(!u.Finished(10 + kUnwatchedTicks - 1, kUnwatchedTicks) && u.Finished(10 + kUnwatchedTicks, kUnwatchedTicks));
    }

    // ---- ledger: a reference is released only after every list it could be in has finished ----
    {
        const auto watched = [] { return std::make_shared<std::atomic<int>>(kPending); };
        int released = 0;
        const auto release = [&](int) { ++released; };

        Token a = Recorded(1, watched()), b = Recorded(2, watched());
        Ledger<int> ledger;
        ledger.Add(1, { a, b });
        ledger.Add(2, {}); // nothing in flight when it was let go of
        CHECK(ledger.Size() == 2);

        // Count of frames passing changes nothing for watched copies
        ledger.Release(1000, false, release);
        CHECK(released == 1 && ledger.Size() == 1); // the one with nothing to wait for goes at once

        a.state->store(kDone);
        ledger.Release(1001, false, release);
        CHECK(released == 1); // b still runs

        b.state->store(kDiscarded);
        ledger.Release(1002, false, release);
        CHECK(released == 2 && ledger.Empty());

        // Unwatched: after the lag, not before
        Ledger<int> late;
        late.Add(3, { Recorded(50, nullptr) });
        CHECK(late.Release(50 + kUnwatchedTicks - 1, false, release) == 0);
        CHECK(late.Release(50 + kUnwatchedTicks, false, release) == 1);

        // A list that never reports: its reference goes after the bound, and the ledger says it was by time
        Ledger<int> neverDone;
        neverDone.Add(6, { Recorded(100, watched()) });
        CHECK(neverDone.Release(100 + kWatchedMaxTicks - 1, false, release) == 0 && neverDone.TakeExpired() == 0);
        CHECK(neverDone.Release(100 + kWatchedMaxTicks, false, release) == 1 && neverDone.TakeExpired() == 1);
        CHECK(neverDone.TakeExpired() == 0);

        // Teardown (all): everything, whatever the GPU says
        Ledger<int> teardown;
        teardown.Add(4, { Recorded(1, watched()) });
        CHECK(teardown.Release(1, false, release) == 0);
        CHECK(teardown.Release(1, true, release) == 1 && teardown.Empty());

        // The flag can be set from another thread's Collect while the scan holds its lock: it only reads an atomic
        Token cross = Recorded(7, watched());
        Ledger<int> l2;
        l2.Add(5, { cross });
        cross.state->store(kDone, std::memory_order_release);
        CHECK(l2.Release(7, false, release) == 1);
    }

    // ---- a readback ring of kSlots: a slot still in flight is skipped, not waited for, and not overwritten ----
    {
        constexpr int kRing = 4;
        Token ring[kRing];
        unsigned long long ticks = 0, frames12 = 0;
        int recorded = 0, skipped = 0;
        std::shared_ptr<std::atomic<int>> inFlight[kRing];

        // The GPU is slow: a list finishes six Ticks after it was recorded
        const auto tick = [&]
        {
            ++ticks;

            for (int i = 0; i < kRing; ++i)
                if (inFlight[i] && ring[i].tick + 6 <= ticks)
                    inFlight[i]->store(kDone);

            const int slot = (int) (frames12 % kRing);

            if (!SlotFree(ring[slot], ticks))
            {
                ++skipped;
                return; // the slot's copies are still in flight: no copy this Tick, and the ring does not advance
            }

            ring[slot] = Token {};
            inFlight[slot] = std::make_shared<std::atomic<int>>(kPending);
            ring[slot] = Recorded(ticks, inFlight[slot]);
            ++recorded;
            ++frames12;
        };

        for (int i = 0; i < 40; ++i)
            tick();

        CHECK(skipped > 0 && recorded > 0);
        CHECK(recorded + skipped == 40);

        // No slot was ever written while its previous list was still pending
        // (the loop above never replaces a pending token: checked by SlotFree) -- and a fast GPU never skips
        for (auto& f : inFlight)
            f.reset();
        Token fast[kRing];
        std::shared_ptr<std::atomic<int>> fastFlight[kRing];
        unsigned long long t2 = 0, f2 = 0;
        int skipped2 = 0;
        for (int i = 0; i < 40; ++i)
        {
            ++t2;
            const int slot = (int) (f2 % kRing);
            if (fastFlight[slot])
                fastFlight[slot]->store(kDone); // done by the time the ring comes round
            if (!SlotFree(fast[slot], t2))
            {
                ++skipped2;
                continue;
            }
            fastFlight[slot] = std::make_shared<std::atomic<int>>(kPending);
            fast[slot] = Recorded(t2, fastFlight[slot]);
            ++f2;
        }
        CHECK(skipped2 == 0 && f2 == 40);
    }

    if (fails == 0)
        printf("nr_exposure_scan_hardening_smoke: all passed\n");
    return fails == 0 ? 0 : 1;
}
