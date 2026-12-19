#pragma once

// Whether a created FG swapchain keeps the queues (and fences) the kept one had, or takes the new ones. XeFG can free
// its old proxy inside the create and the heap can hand the same address back for a NEW chain, so an equal address
// alone is not reuse: a present queue the library's new chain just noted (FGHooks::NoteLibraryPresentQueue) means a new
// chain. Pure rule (no OptiScaler state), host-tested in tests/fg_queue_reuse_rule_smoke.cpp.
namespace FgQueues
{
constexpr bool KeepsQueues(bool sameAddress, bool newPresentQueueNoted, bool haveHeldQueue)
{
    return sameAddress && !newPresentQueueNoted && haveHeldQueue;
}
} // namespace FgQueues
