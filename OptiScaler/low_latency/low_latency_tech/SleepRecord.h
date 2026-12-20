#pragma once

// Where each low latency output notes that it really slept (native/NativeLowLatencyRule.h SleepRecord): the overlay's
// "Low latency is off" notice and the log line read it. A sleep an output skipped (XeLL with low latency off) is not
// one.

#include <optional>

#include <Util.h>
#include <native/NativeLowLatencyRule.h>

namespace native::lowlatency
{
inline SleepRecord g_sleepRecord;

// Put one on the stack where the output's sleep runs, after the checks that make it skip: it notes the sleep and the
// time it took when the scope ends
class SleepRan
{
  public:
    SleepRan() : _start(Util::MillisecondsNow()) {}

    ~SleepRan()
    {
        const auto now = Util::MillisecondsNow();
        g_sleepRecord.Ran(now, now - _start);
    }

    SleepRan(const SleepRan&) = delete;
    SleepRan& operator=(const SleepRan&) = delete;

  private:
    double _start;
};
} // namespace native::lowlatency
