#pragma once
#include <d3d12.h>
#include <cstdint>

// The CPU waits of the Vulkan and D3D11 bridges on their own D3D12 fences. All of them are bounded: a hung GPU or a
// fence nobody signals must not freeze the game's thread. tests/bridge_wait_rule_smoke.cpp states every case.
namespace BridgeWait
{
// The previous upscale is late: wait this long before aborting submits the game has not sent to the queue
constexpr uint32_t LateMs = 1000;
// Longer than this and the GPU is not going to finish: the same bound as the D3D11 bridge's allocator wait
constexpr uint32_t StuckMs = 5000;
constexpr uint32_t MaxAbortedWaits = 3;

// True when the fence reached value within timeoutMs. The event is auto-reset and reused: a wait that timed out before
// leaves its registration behind, so a signalled event alone does not mean this value was reached.
inline bool Reach(ID3D12Fence* fence, HANDLE event, uint64_t value, uint32_t timeoutMs)
{
    if (fence->GetCompletedValue() >= value)
        return true;

    if (fence->SetEventOnCompletion(value, event) != S_OK)
        return false;

    const auto start = GetTickCount64();

    while (fence->GetCompletedValue() < value)
    {
        const auto spent = GetTickCount64() - start;

        if (spent >= timeoutMs || WaitForSingleObject(event, static_cast<DWORD>(timeoutMs - spent)) != WAIT_OBJECT_0)
            return fence->GetCompletedValue() >= value;
    }

    return true;
}

struct Late
{
    bool stuck = false;   // give the upscaler up
    bool aborted = false; // submits were aborted this time
};

// wait(ms) -> the previous upscale finished within ms. abort() -> how many pending submits were aborted.
template <typename Wait, typename Abort> Late WaitForLateUpscale(uint32_t& abortedWaits, Wait wait, Abort abort)
{
    Late late;

    if (wait(LateMs))
        return late;

    late.aborted = abort() > 0;

    // The engine records the next upscale before submitting the previous one, every frame would stall
    if (late.aborted && ++abortedWaits >= MaxAbortedWaits)
    {
        late.stuck = true;
        return late;
    }

    // Nothing to abort means the GPU is just slow (shader compiles etc.)
    late.stuck = !wait(late.aborted ? LateMs : StuckMs);
    return late;
}
} // namespace BridgeWait
