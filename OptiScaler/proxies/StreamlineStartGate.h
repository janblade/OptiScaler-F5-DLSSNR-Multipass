#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <excpt.h>
#include <mutex>
#include <thread>

// One start of OptiScaler's own Streamline at a time: loading sl.interposer, slInit, giving it the device.
//
// The gate remembers which thread is starting. Its mutex guards only that record and is never held while the start
// runs: slInit creates devices and waits for its own threads, and those come back through our hooks. A call nested in
// the start on the same thread is refused at once. Another thread is refused too, unless it asks to wait. A caller is
// after one flag ("loaded", "D3D12 inited"): once that is set it is Ready, whatever else runs under the gate.
//
// A start ended by a hardware fault (access violation and the like) that somebody further up swallows never returns:
// the gate is then dead, every later start fails at once, and slInit is not run again. A start that does return after
// all (somebody continued the fault) lifts that; a caller that asked in between was still told Dead.
//
// Standard library and MSVC's __try only: tests/streamline_start_gate_smoke.cpp drives it.
class StreamlineStartGate
{
  public:
    static constexpr std::chrono::milliseconds kNoWait { 0 };
    // For the callers that get no second try (swapchain and device creation)
    static constexpr std::chrono::milliseconds kBoundedWait { 5000 };

    enum class Result
    {
        Acquired,
        BusySameThread,
        BusyOtherThread,
        Dead
    };

    enum class Outcome
    {
        Ready,
        Failed,
        BusySameThread,
        BusyOtherThread,
        Dead
    };

    // What slInit was given, it takes one for the life of the process
    enum class Api
    {
        None,
        D3D11,
        D3D12,
        Vulkan
    };

    // Holds the gate until it goes out of scope, if it got it
    class Entry
    {
      public:
        Entry(StreamlineStartGate* gate, Result result) : _gate(gate), _result(result) {}
        Entry(const Entry&) = delete;
        Entry& operator=(const Entry&) = delete;

        ~Entry()
        {
            if (_gate != nullptr)
                _gate->Leave();
        }

        Result result() const { return _result; }

      private:
        StreamlineStartGate* _gate;
        Result _result;
    };

    Entry Enter(std::chrono::milliseconds wait = kNoWait)
    {
        std::unique_lock lock(_mutex);

        if (IsDead())
            return Entry(nullptr, Result::Dead);

        const auto self = std::this_thread::get_id();

        if (_owner == self)
            return Entry(nullptr, Result::BusySameThread);

        if (!WaitFor(lock, wait, [this] { return IsFree(); }))
            return Entry(nullptr, Result::BusyOtherThread);

        if (IsDead())
            return Entry(nullptr, Result::Dead);

        _owner = self;
        return Entry(this, Result::Acquired);
    }

    // Waits, without taking the gate, until ready is set or no other thread is starting. False: after the wait neither
    // was so.
    bool WaitIdle(const std::atomic_bool& ready, std::chrono::milliseconds wait)
    {
        std::unique_lock lock(_mutex);

        return _owner == std::this_thread::get_id() ||
               WaitFor(lock, wait, [this, &ready] { return ready.load(std::memory_order_acquire) || IsFree(); });
    }

    // Sets a flag and wakes whoever waits for it. For a flag set in the middle of a start.
    void Publish(std::atomic_bool& ready)
    {
        {
            std::lock_guard lock(_mutex);
            ready.store(true, std::memory_order_release);
        }

        _changed.notify_all();
    }

    // Runs start() unless what it makes is ready already. A caller that waited gets the other thread's result, and only
    // a failed start is run again.
    template <typename Start> Outcome StartOnce(std::atomic_bool& ready, std::chrono::milliseconds wait, Start&& start)
    {
        if (ready.load(std::memory_order_acquire))
            return Outcome::Ready;

        std::unique_lock lock(_mutex);
        const auto self = std::this_thread::get_id();
        const bool nested = _owner == self;

        // Not only "gate free": whoever set the flag may take the gate again before we wake
        if (!nested)
            WaitFor(lock, wait, [this, &ready] { return ready.load(std::memory_order_acquire) || IsFree(); });

        if (ready.load(std::memory_order_acquire))
            return Outcome::Ready;

        if (IsDead())
            return Outcome::Dead;

        if (nested)
            return Outcome::BusySameThread;

        if (!IsFree())
            return Outcome::BusyOtherThread;

        _owner = self;
        lock.unlock();

        const Entry entry(this, Result::Acquired);

        if (!RunNotingFaults(start))
            return Outcome::Failed;

        Publish(ready);
        return Outcome::Ready;
    }

    // Under the gate only. Runs init() (slInit) once: after it succeeded, a start that failed further on goes straight
    // to its next step, and another Api is refused.
    template <typename Init> bool InitOnce(Api api, Init&& init)
    {
        if (_initedFor != Api::None)
            return _initedFor == api;

        if (!init())
            return false;

        _initedFor = api;
        return true;
    }

    // Under the gate only
    Api InitedFor() const { return _initedFor; }

    // For good: the start caught a fault itself and said so
    void MarkDead()
    {
        {
            std::lock_guard lock(_mutex);
            _dead = true;
        }

        _changed.notify_all();
    }

    bool IsDead() const { return _dead || _faulted; }

  private:
    bool IsFree() const { return IsDead() || _owner == std::thread::id {}; }

    template <typename Pred> bool WaitFor(std::unique_lock<std::mutex>& lock, std::chrono::milliseconds wait, Pred done)
    {
        if (done())
            return true;

        return wait > kNoWait && _changed.wait_for(lock, wait, done);
    }

    // __try keeps this apart from any function with objects to unwind. The filter only takes note, the fault goes on
    // to whoever handles it. A C++ exception (and any other raised with the "customer" bit) is not a fault: the gate
    // is let go by Entry and the start can be run again.
    template <typename Start> __declspec(noinline) bool RunNotingFaults(Start& start)
    {
        __try
        {
            const bool started = start();

            // It came back after all
            if (_faulted)
                LiftFault();

            return started;
        }
        __except (NoteFault(_exception_code()))
        {
            return false;
        }
    }

    int NoteFault(unsigned long code)
    {
        if ((code & 0xF0000000) == 0xC0000000)
        {
            // The owner stays: nobody takes a dead gate, and if the start returns after all it is still ours
            {
                std::lock_guard lock(_mutex);
                _faulted = true;
            }

            _changed.notify_all();
        }

        return 0; // EXCEPTION_CONTINUE_SEARCH
    }

    void LiftFault()
    {
        std::lock_guard lock(_mutex);
        _faulted = false;
    }

    void Leave()
    {
        {
            std::lock_guard lock(_mutex);
            _owner = std::thread::id {};
        }

        _changed.notify_all();
    }

    std::mutex _mutex;
    std::condition_variable _changed;
    std::thread::id _owner;
    std::atomic_bool _dead { false };
    std::atomic_bool _faulted { false };
    Api _initedFor = Api::None;
};
