#pragma once
#include <d3d12.h>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

// Objects of a Vulkan / D3D11 bridge whose D3D12 work did not finish in time. They are released when their fence gets
// there after all, polled by DeferredRelease (presents and upscaler calls, no thread of its own). A free closure that
// is dropped instead leaks what it holds, so it must own nothing through smart pointers.
namespace BridgeWait
{
// Past this the work is not going to finish, the objects stay for the process's life. An upscaler given up so stays
// counted in IFeature_Dx12::LiveFeatures.
constexpr uint32_t ParkCapMs = 60000;

struct PollResult
{
    size_t freed = 0;   // entries whose fence passed, released now
    size_t leaked = 0;  // entries given up on at the cap
    size_t dropped = 0; // closures refused by Park since the last Poll: their device was already destroyed
};

class Parked
{
  public:
    // owner: the API device the closure needs (a VkDevice), 0 for none. The fence is kept alive here.
    void Park(ID3D12Fence* fence, uint64_t value, uint64_t owner, std::function<void()> free, uint64_t now)
    {
        std::lock_guard lock(_mutex);

        // Its device is already gone, nothing can be released on it any more. Counted for Poll's caller to log, a
        // device created again with the same handle is taken off _destroyed by Revive.
        if (fence == nullptr || (owner != 0 && _destroyed.contains(owner)))
        {
            _dropped++;
            return;
        }

        fence->AddRef();
        _entries.push_back({ fence, value, owner, now + ParkCapMs, std::move(free) });
    }

    // Releases what its fence allows
    PollResult Poll(uint64_t now)
    {
        std::vector<Entry> ready;
        std::vector<ID3D12Fence*> givenUp;
        PollResult result;

        {
            std::lock_guard lock(_mutex);
            result.dropped = std::exchange(_dropped, 0);

            std::erase_if(_entries,
                          [&](Entry& entry)
                          {
                              // A removed device reads as completed
                              if (entry.fence->GetCompletedValue() >= entry.value)
                              {
                                  ready.push_back(std::move(entry));
                                  return true;
                              }

                              if (now < entry.deadline)
                                  return false;

                              // The closure leaks what it holds, the fence is ours
                              givenUp.push_back(entry.fence);
                              result.leaked++;
                              return true;
                          });
        }

        for (auto* fence : givenUp)
            fence->Release();

        Run(ready);
        result.freed = ready.size();
        return result;
    }

    // The owner's device is being destroyed and so is idle: its closures run now, whatever their fence says
    void ReleaseOwner(uint64_t owner)
    {
        std::vector<Entry> ready;

        {
            std::lock_guard lock(_mutex);
            _destroyed.insert(owner);

            std::erase_if(_entries,
                          [&](Entry& entry)
                          {
                              if (entry.owner != owner)
                                  return false;

                              ready.push_back(std::move(entry));
                              return true;
                          });
        }

        Run(ready);
    }

    // A device was just created with this handle: what is parked for it from now on is its own. Only the create hook
    // knows that, a handle in a live list can still be the destroyed device's.
    void Revive(uint64_t owner)
    {
        std::lock_guard lock(_mutex);
        _destroyed.erase(owner);
    }

    // Devices destroyed without the hook seeing it: nothing of theirs may be released any more. keep: the live
    // devices.
    void DropOwnersExcept(const std::unordered_set<uint64_t>& keep)
    {
        std::vector<ID3D12Fence*> fences;

        {
            std::lock_guard lock(_mutex);

            std::erase_if(_entries,
                          [&](const Entry& entry)
                          {
                              if (entry.owner == 0 || keep.contains(entry.owner))
                                  return false;

                              // The closure leaks what it holds, the fence is ours
                              fences.push_back(entry.fence);
                              return true;
                          });
        }

        for (auto* fence : fences)
            fence->Release();
    }

  private:
    struct Entry
    {
        ID3D12Fence* fence;
        uint64_t value;
        uint64_t owner;
        uint64_t deadline;
        std::function<void()> free;
    };

    static void Run(std::vector<Entry>& entries)
    {
        for (auto& entry : entries)
        {
            entry.free();
            entry.fence->Release();
        }
    }

    std::mutex _mutex;
    std::vector<Entry> _entries;
    std::unordered_set<uint64_t> _destroyed;
    size_t _dropped = 0;
};

inline Parked& ParkedObjects()
{
    static Parked parked;
    return parked;
}

// For a parked upscaler feature: its destructor is heavy, and Poll runs inside a present or an upscaler call. device:
// a reference to drop after it.
template <typename Feature> std::function<void()> DeleteOnOwnThread(Feature* feature, ID3D12Device* device)
{
    return [feature, device]()
    {
        std::thread(
            [feature, device]()
            {
                delete feature;

                if (device != nullptr)
                    device->Release();
            })
            .detach();
    };
}
} // namespace BridgeWait
