#include "pch.h"
#include "DeferredRelease.h"

#include <State.h>
#include <upscalers/BridgeParked.h>

#include <atomic>
#include <mutex>
#include <vector>

namespace
{
constexpr uint64_t MinPresents = 8;
constexpr auto MinAge = std::chrono::milliseconds(500);

// Without hooked presents only the age tells when the GPU is done
constexpr auto FallbackAge = std::chrono::seconds(2);

struct Entry
{
    std::function<void()> destroy;
    uint64_t owner = 0;
    uint64_t present = 0;
    std::chrono::steady_clock::time_point time;
};

std::mutex mutex;
std::vector<Entry> entries;
uint64_t presentCounter = 0;
} // namespace

void DeferredRelease::Enqueue(std::function<void()> destroy, uint64_t owner)
{
    if (!destroy)
        return;

    // The process is going away, the OS cleans up
    if (State::Instance().isShuttingDown)
        return;

    std::lock_guard lock(mutex);
    entries.push_back({ std::move(destroy), owner, presentCounter, std::chrono::steady_clock::now() });
}

void DeferredRelease::DropOwnersExcept(const std::unordered_set<uint64_t>& keep)
{
    BridgeWait::ParkedObjects().DropOwnersExcept(keep);

    std::lock_guard lock(mutex);

    const auto dropped =
        std::erase_if(entries, [&keep](const Entry& entry) { return entry.owner != 0 && !keep.contains(entry.owner); });

    if (dropped > 0)
        LOG_WARN("Dropped {} deferred objects of a previous device", dropped);
}

void DeferredRelease::ReleaseOwner(uint64_t owner)
{
    size_t released = 0;

    // The device is idle: what waits for a stuck bridge's fence goes now, into the entries below
    BridgeWait::ParkedObjects().ReleaseOwner(owner);

    // Destroying an entry can enqueue new ones for the same owner
    while (true)
    {
        std::vector<std::function<void()>> ready;

        {
            std::lock_guard lock(mutex);

            std::erase_if(entries,
                          [&](Entry& entry)
                          {
                              if (entry.owner != owner)
                                  return false;

                              ready.push_back(std::move(entry.destroy));
                              return true;
                          });
        }

        if (ready.empty())
            break;

        for (auto& destroy : ready)
            destroy();

        released += ready.size();
    }

    if (released > 0)
        LOG_DEBUG("Released {} deferred objects of a destroyed device", released);
}

void DeferredRelease::ReviveOwner(uint64_t owner) { BridgeWait::ParkedObjects().Revive(owner); }

static void ReleaseReady(bool present)
{
    if (State::Instance().isShuttingDown)
        return;

    // A stuck bridge's objects, once its fence is reached. Outside the lock: releasing them enqueues here.
    const auto parked = BridgeWait::ParkedObjects().Poll(GetTickCount64());

    if (parked.freed > 0)
        LOG_INFO("A bridge's late D3D12 work finished, releasing {} sets of its GPU objects", parked.freed);

    if (parked.leaked > 0)
        LOG_ERROR("A bridge's D3D12 work did not finish within {} ms, keeping {} sets of its GPU objects",
                  BridgeWait::ParkCapMs, parked.leaked);

    // A feature released after its VkDevice: nothing can be destroyed on that device any more
    static std::atomic<bool> droppedLogged = false;

    if (parked.dropped > 0 && !droppedLogged.exchange(true))
        LOG_WARN("{} sets of a stuck bridge's GPU objects were for a destroyed device, leaking them", parked.dropped);

    std::vector<std::function<void()>> ready;

    {
        std::lock_guard lock(mutex);

        if (present)
            presentCounter++;

        if (entries.empty())
            return;

        const auto now = std::chrono::steady_clock::now();

        std::erase_if(entries,
                      [&](Entry& entry)
                      {
                          const auto age = now - entry.time;
                          const bool presentsPassed = presentCounter - entry.present >= MinPresents && age >= MinAge;

                          // Presents are only counted when the swapchain is hooked
                          if (!presentsPassed && age < FallbackAge)
                              return false;

                          ready.push_back(std::move(entry.destroy));
                          return true;
                      });
    }

    for (auto& destroy : ready)
        destroy();

    if (!ready.empty())
        LOG_DEBUG("Released {} deferred objects", ready.size());
}

void DeferredRelease::Process() { ReleaseReady(true); }

void DeferredRelease::Collect() { ReleaseReady(false); }
