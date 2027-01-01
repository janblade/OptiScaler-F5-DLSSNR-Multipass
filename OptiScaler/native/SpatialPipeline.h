#pragma once
#include "Fsr1Pass.h"
#include <atomic>

namespace native::fsr1
{
inline constinit std::atomic<uint64_t> examined {}, classified {};
struct Binding
{
    enum Kind : uint8_t
    {
        Missing,
        Table,
        Root,
        Constants
    } kind = Missing;
    UINT parameter = 0, offset = 0;
};

struct Pipeline
{
    ShaderInfo shader;
    Binding input, output, constants;
    bool infer = false, bindless = false, blend = false, depthWrite = false;
    UINT targets = 0;
    UINT8 mask = 0;
    DXGI_FORMAT rtvFormat = DXGI_FORMAT_UNKNOWN;
};

void SaveRoot(ID3D12RootSignature* signature, const void* bytes, SIZE_T length);
void Register(ID3D12PipelineState* pso, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& d);
void Register(ID3D12PipelineState* pso, const D3D12_COMPUTE_PIPELINE_STATE_DESC& d);
void Register(ID3D12PipelineState* pso, const D3D12_PIPELINE_STATE_STREAM_DESC& d);
bool Lookup(ID3D12PipelineState* pso, Pipeline& pipeline);
} // namespace native::fsr1
