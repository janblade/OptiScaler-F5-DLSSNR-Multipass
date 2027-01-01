#pragma once
#include <d3d12.h>
#include <cstdint>

namespace native::descriptors
{
enum class Kind : uint8_t
{
    None,
    Cbv,
    Srv,
    Uav,
    Rtv,
    Dsv
};
struct View
{
    ID3D12Resource* resource = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS va = 0;
    uint32_t size = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    // SRV, UAV and RTV dimension enums differ; this is their canonical D3D12_RESOURCE_DIMENSION.
    uint8_t kind = 0, dimension = 0, mip = 0, plane = 0;
    uint16_t firstSlice = 0, sliceCount = 0;
};

using Cpu = D3D12_CPU_DESCRIPTOR_HANDLE;
using Type = D3D12_DESCRIPTOR_HEAP_TYPE;

struct Heap
{
    SIZE_T cpu = 0;
    UINT64 gpu = 0;
    UINT step = 0, count = 0;
    View At(ID3D12Device* device, D3D12_GPU_DESCRIPTOR_HANDLE table, UINT offset) const;
};

View Lookup(ID3D12Device* device, Cpu address, Type type);
void Clear(ID3D12Device* device, ID3D12DescriptorHeap* heap);
void Write(ID3D12Device* device, Cpu address, Kind kind, ID3D12Resource* resource, const void* desc);
void Copy(ID3D12Device* device, UINT nd, const Cpu* dst, const UINT* dn, UINT ns, const Cpu* src, const UINT* sn,
          Type type);
} // namespace native::descriptors
