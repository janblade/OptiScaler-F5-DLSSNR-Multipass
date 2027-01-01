#include "pch.h"
#include "DescriptorTrackerDx12.h"

namespace native::descriptors
{
namespace
{
// CPU handles are opaque and increments need not agree across devices or heap types.
using Cell = std::atomic<View>;
struct Page
{
    ID3D12Device* device;
    Type type;
    SIZE_T base;
    Page* next;
    Cell* cells;
};
constexpr SIZE_T pageSize = 65536;
constinit std::atomic<Page*> buckets[4096] {};

Cell* Find(ID3D12Device* device, Type type, SIZE_T address, UINT step, bool create)
{
    if (!address || !step)
        return nullptr;
    const SIZE_T base = address & ~(pageSize - 1);
    auto& bucket = buckets[(base / pageSize) % std::size(buckets)];
    Page* added = nullptr;
    auto* head = bucket.load();
    do
    {
        for (auto* p = head; p; p = p->next)
            if (p->base == base && p->device == device && p->type == type)
            {
                if (added)
                    VirtualFree(added, 0, MEM_RELEASE);
                return &p->cells[(address - base) / step];
            }
        if (!create)
            return nullptr;
        if (!added)
        {
            const auto count = (pageSize + step - 1) / step;
            auto* mem =
                VirtualAlloc(nullptr, sizeof(Page) + count * sizeof(Cell), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (!mem)
                return nullptr;
            added = new (mem) Page { device, type, base };
            added->cells = new (added + 1) Cell[count] {};
        }
        added->next = head;
    } while (!bucket.compare_exchange_weak(head, added));
    return &added->cells[(address - base) / step];
}

View Describe(Kind kind, ID3D12Resource* resource, const void* desc)
{
    View v {};
    v.resource = resource;
    v.kind = uint8_t(kind);
    if (kind == Kind::Cbv && desc)
    {
        auto& d = *static_cast<const D3D12_CONSTANT_BUFFER_VIEW_DESC*>(desc);
        v.va = d.BufferLocation;
        v.size = d.SizeInBytes;
        return v;
    }
    if (!resource)
        return {};
    v.dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    v.sliceCount = 1;
    if (!desc)
    {
        auto d = resource->GetDesc();
        v.dimension = uint8_t(d.Dimension);
        v.format = d.Format;
        v.sliceCount = d.DepthOrArraySize;
    }
    else if (kind == Kind::Dsv)
        v.format = static_cast<const D3D12_DEPTH_STENCIL_VIEW_DESC*>(desc)->Format;
    else if (kind == Kind::Srv)
    {
        auto& d = *static_cast<const D3D12_SHADER_RESOURCE_VIEW_DESC*>(desc);
        v.format = d.Format;
        if (d.ViewDimension == D3D12_SRV_DIMENSION_TEXTURE2D)
        {
            if (d.Texture2D.MostDetailedMip || d.Texture2D.PlaneSlice)
                return {};
        }
        else if (d.ViewDimension != D3D12_SRV_DIMENSION_TEXTURE2DARRAY || d.Texture2DArray.MostDetailedMip ||
                 d.Texture2DArray.PlaneSlice || d.Texture2DArray.FirstArraySlice || d.Texture2DArray.ArraySize != 1)
            return {};
    }
    else
    {
        auto target = [&](auto& d, auto single, auto array)
        {
            v.format = d.Format;
            if (d.ViewDimension == single)
                return !d.Texture2D.MipSlice && !d.Texture2D.PlaneSlice;
            return d.ViewDimension == array && !d.Texture2DArray.MipSlice && !d.Texture2DArray.PlaneSlice &&
                   !d.Texture2DArray.FirstArraySlice && d.Texture2DArray.ArraySize == 1;
        };
        if (kind == Kind::Rtv ? !target(*static_cast<const D3D12_RENDER_TARGET_VIEW_DESC*>(desc),
                                        D3D12_RTV_DIMENSION_TEXTURE2D, D3D12_RTV_DIMENSION_TEXTURE2DARRAY)
                              : !target(*static_cast<const D3D12_UNORDERED_ACCESS_VIEW_DESC*>(desc),
                                        D3D12_UAV_DIMENSION_TEXTURE2D, D3D12_UAV_DIMENSION_TEXTURE2DARRAY))
            return {};
    }
    if (v.format == DXGI_FORMAT_UNKNOWN)
        v.format = resource->GetDesc().Format;
    return v;
}
} // namespace

View Lookup(ID3D12Device* device, Cpu address, Type type)
{
    auto* cell = Find(device, type, address.ptr, device->GetDescriptorHandleIncrementSize(type), false);
    return cell ? cell->load() : View {};
}

View Heap::At(ID3D12Device* device, D3D12_GPU_DESCRIPTOR_HANDLE table, UINT offset) const
{
    if (!step || table.ptr < gpu || (table.ptr - gpu) % step)
        return {};
    const UINT64 index = (table.ptr - gpu) / step;
    if (index >= count || offset >= count - index)
        return {};
    auto* cell = Find(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, cpu + (index + offset) * step, step, false);
    return cell ? cell->load() : View {};
}

void Clear(ID3D12Device* device, ID3D12DescriptorHeap* heap)
{
    auto d = heap->GetDesc();
    if (d.Type == D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER)
        return;
    auto step = device->GetDescriptorHandleIncrementSize(d.Type);
    auto address = heap->GetCPUDescriptorHandleForHeapStart().ptr;
    if (!step)
        return;
    while (d.NumDescriptors)
    {
        const auto n = std::min<UINT>(d.NumDescriptors, UINT((pageSize - address % pageSize + step - 1) / step));
        if (auto* first = Find(device, d.Type, address, step, false))
            for (UINT i = 0; i < n; ++i)
                first[i].store({});
        address += SIZE_T(n) * step;
        d.NumDescriptors -= n;
    }
}

void Write(ID3D12Device* device, Cpu address, Kind kind, ID3D12Resource* resource, const void* desc)
{
    const auto type = kind == Kind::Rtv   ? D3D12_DESCRIPTOR_HEAP_TYPE_RTV
                      : kind == Kind::Dsv ? D3D12_DESCRIPTOR_HEAP_TYPE_DSV
                                          : D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    if (auto* cell = Find(device, type, address.ptr, device->GetDescriptorHandleIncrementSize(type), true))
        cell->store(Describe(kind, resource, desc));
}

void Copy(ID3D12Device* device, UINT nd, const Cpu* dst, const UINT* dn, UINT ns, const Cpu* src, const UINT* sn,
          Type type)
{
    if (type == D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER || !dst || !src)
        return;
    const UINT step = device->GetDescriptorHandleIncrementSize(type);
    UINT i = 0, j = 0, x = 0, y = 0;
    while (i < nd && j < ns)
    {
        if (x == (dn ? dn[i] : 1))
        {
            ++i;
            x = 0;
            continue;
        }
        if (y == (sn ? sn[j] : 1))
        {
            ++j;
            y = 0;
            continue;
        }
        auto* from = Find(device, type, src[j].ptr + SIZE_T(y++) * step, step, false);
        if (auto* to = Find(device, type, dst[i].ptr + SIZE_T(x++) * step, step, from != nullptr))
            to->store(from ? from->load() : View {});
    }
}
} // namespace native::descriptors
