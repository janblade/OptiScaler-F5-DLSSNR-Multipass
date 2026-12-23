#pragma once

// Which resources the D3D12 exposure scan may adopt: only the ones the game made with CreateCommittedResource.
//
// A committed resource owns its memory, so holding a reference to it and copying from it touches nothing else. A placed
// resource lives in a heap other resources alias (UE's render graph hands the same memory to different transients
// within a frame), so what looks like a tiny UAV buffer is only valid between its first and last use and the memory
// under it is someone else's the rest of the time. Issue 480 (FF7 Rebirth) ended in a flood of those. The scan never
// adopts a placed resource, in any mode.
//
// The mark is private data on the resource itself, set when the committed resource is made: it goes away with the
// resource, so a new resource at an old address is never taken for a committed one (a set of pointers would need to
// hear about every release). NoteUav, which sees a resource only when a view is made on it, adopts it only when it is
// marked.
//
// Templated on the resource type so a host test can use real D3D12 resources or a stand-in.

#include <cstdint>
#include <guiddef.h>
#include <winerror.h>

namespace DlssNrExposureScanCommitted
{
// {7b9c6a1e-3f52-4d0a-9c1b-5e8a2f4d6b13}
inline constexpr GUID kKey = { 0x7b9c6a1e, 0x3f52, 0x4d0a, { 0x9c, 0x1b, 0x5e, 0x8a, 0x2f, 0x4d, 0x6b, 0x13 } };
inline constexpr uint32_t kMark = 0x434F4D54; // "COMT"

template <class Resource> void Mark(Resource* resource)
{
    const uint32_t mark = kMark;

    if (resource != nullptr)
        resource->SetPrivateData(kKey, sizeof(mark), &mark);
}

template <class Resource> bool IsMarked(Resource* resource)
{
    if (resource == nullptr)
        return false;

    uint32_t mark = 0;
    unsigned int size = sizeof(mark);
    return SUCCEEDED(resource->GetPrivateData(kKey, &size, &mark)) && size == sizeof(mark) && mark == kMark;
}
} // namespace DlssNrExposureScanCommitted
