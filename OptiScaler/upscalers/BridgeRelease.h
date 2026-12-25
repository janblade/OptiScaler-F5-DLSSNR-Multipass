#pragma once
// Standard and D3D12 headers only: tests/bridge_wait_rule_smoke.cpp runs this against a WARP fence
#include "BridgeParked.h"
#include "BridgeWaitRule.h"

#include <d3d12.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <iterator>
#include <utility>

namespace BridgeWait
{
// The D3D11 bridge's release of its lists, allocators and (withFeature) fence. Parks them instead of freeing them when
// the last upscale did not finish within waitMs. withFeature: the upscaler behind the bridge is going too.
//
// retire(objects, event): frees the objects and closes the event (may be null), run now or once the fence passes. Kept
// by a parked closure, so it is copyable and owns nothing through smart pointers. takeFeature(): the closure that
// deletes the upscaler, called only when parking with withFeature. Returns whether the work had drained.
template <size_t N, typename Retire, typename TakeFeature>
bool ReleaseShared(ID3D12GraphicsCommandList* (&lists)[N], ID3D12CommandAllocator* (&allocators)[N],
                   uint64_t (&allocatorValues)[N], ID3D12Fence*& fence, HANDLE& event, uint64_t& fenceValue,
                   bool withFeature, uint32_t waitMs, Parked& parked, uint64_t now, Retire retire,
                   TakeFeature takeFeature)
{
    // The last upscale can still be running on the GPU, only successful signals update the allocator values. After a
    // context change the fence and the values stay, so this keeps seeing work queued before it.
    const auto lastFenceValue = *std::max_element(std::begin(allocatorValues), std::end(allocatorValues));

    // A removed device reads as completed, its objects can go
    const bool drained = fence == nullptr || event == nullptr || Reach(fence, event, lastFenceValue, waitMs);
    auto* parkFence = fence;

    std::array<IUnknown*, N * 2 + 1> objects {};
    HANDLE retiredEvent = nullptr;

    for (size_t i = 0; i < N; i++)
    {
        objects[i * 2] = std::exchange(lists[i], nullptr);
        objects[i * 2 + 1] = std::exchange(allocators[i], nullptr);
    }

    // A context change keeps them: the new lists' waits and the final release must still see the old work, else a
    // fence starting again at 0 reads as drained and the upscaler goes while parked lists that use it are queued
    if (withFeature)
    {
        std::fill(std::begin(allocatorValues), std::end(allocatorValues), 0);
        objects[N * 2] = std::exchange(fence, nullptr);
        retiredEvent = std::exchange(event, nullptr);
        fenceValue = 0;
    }

    if (drained)
    {
        retire(objects, retiredEvent);
        return true;
    }

    // The upscaler's own D3D12 objects are in use too. After a context change it stays, and keeps working.
    if (withFeature)
        parked.Park(parkFence, lastFenceValue, 0, takeFeature(), now);

    parked.Park(
        parkFence, lastFenceValue, 0, [retire, objects, retiredEvent]() { retire(objects, retiredEvent); }, now);
    return false;
}
} // namespace BridgeWait
