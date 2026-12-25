#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

// One start of OptiScaler's own Streamline at a time: loading sl.interposer, slInit, giving it the device.
//
// The gate remembers which thread is starting. Its mutex guards only that record and is never held while the start
// runs: slInit creates devices and waits for its own threads, and those come back through our hooks. A call nested in
// the start on the same thread is refused at once. Another thread is refused too, unless it asks to wait.
//
// Standard library only: tests/streamline_start_gate_smoke.cpp drives it.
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
        BusyOtherThread
    };

    enum class Outcome
    {
        Ready,
        Failed,
        BusySameThread,
        BusyOtherThread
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
        const auto self = std::this_thread::get_id();

        if (_owner == self)
            return Entry(nullptr, Result::BusySameThread);

        if (!WaitUntilFree(lock, wait))
            return Entry(nullptr, Result::BusyOtherThread);

        _owner = self;
        return Entry(this, Result::Acquired);
    }

    // Waits out another thread's start without taking the gate. False: it was still running after the wait.
    bool WaitIdle(std::chrono::milliseconds wait)
    {
        std::unique_lock lock(_mutex);
        return _owner == std::this_thread::get_id() || WaitUntilFree(lock, wait);
    }

    // Runs start() unless what it makes is ready already. ready is looked at again once the gate is ours, so a caller
    // that waited gets the other thread's result, and only a failed start is run again.
    template <typename Start> Outcome StartOnce(std::atomic_bool& ready, std::chrono::milliseconds wait, Start&& start)
    {
        if (ready.load(std::memory_order_acquire))
            return Outcome::Ready;

        const Entry entry = Enter(wait);

        if (entry.result() == Result::BusySameThread)
            return Outcome::BusySameThread;

        if (entry.result() == Result::BusyOtherThread)
            return Outcome::BusyOtherThread;

        if (ready.load(std::memory_order_acquire))
            return Outcome::Ready;

        if (!start())
            return Outcome::Failed;

        ready.store(true, std::memory_order_release);
        return Outcome::Ready;
    }

  private:
    bool WaitUntilFree(std::unique_lock<std::mutex>& lock, std::chrono::milliseconds wait)
    {
        const auto isFree = [this] { return _owner == std::thread::id {}; };

        if (isFree())
            return true;

        return wait > kNoWait && _free.wait_for(lock, wait, isFree);
    }

    void Leave()
    {
        {
            std::lock_guard lock(_mutex);
            _owner = std::thread::id {};
        }

        _free.notify_all();
    }

    std::mutex _mutex;
    std::condition_variable _free;
    std::thread::id _owner;
};
