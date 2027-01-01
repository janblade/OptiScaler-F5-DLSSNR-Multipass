#include "pch.h"
#include "SpatialPipeline.h"
#include <proxies/D3D12_Proxy.h>
#include <wrl/client.h>

namespace native::fsr1
{
namespace
{
constexpr GUID rootKey { 0x841d3cce, 0xb812, 0x4595, { 0x8e, 0x88, 0x08, 0x63, 0xac, 0x92, 0x14, 0x5c } };
constexpr GUID pipelineKey { 0x54f152a1, 0x57ad, 0x492a, { 0x86, 0xf6, 0x3e, 0xb9, 0x87, 0x43, 0xae, 0x08 } };
constinit std::atomic<uint64_t> pipelines[16384] {};
constexpr uint64_t pointerMask = (1ull << 48) - 1;

// Keep the full record on the PSO. A full table or a non-canonical key falls back to the object.
bool Flag(ID3D12PipelineState* pso, const Pass* update = nullptr)
{
    const auto key = uintptr_t(pso);
    if (key > pointerMask)
        return true;
    const auto first = (key * 0x9E3779B97F4A7C15ull) >> 50;
    for (unsigned i = 0; i < 16; ++i)
    {
        auto& slot = pipelines[(first + i) & 16383];
        auto value = slot.load(std::memory_order_acquire);
        if (update && !value)
        {
            if (slot.compare_exchange_strong(value, key | (uint64_t(*update) << 48)))
                return true;
        }
        if ((value & pointerMask) != key)
            continue;
        if (update)
            slot.store(key | (uint64_t(*update) << 48), std::memory_order_release);
        return (value >> 48) != 0;
    }
    return true;
}

Binding Find(const D3D12_ROOT_SIGNATURE_DESC& layout, D3D12_DESCRIPTOR_RANGE_TYPE type, int reg, int space, Pipeline& p)
{
    Binding result;
    const bool compute = p.shader.stage == Stage::Compute;
    if (reg < 0 || space < 0 || layout.NumParameters > 64 ||
        (!compute && (layout.Flags & D3D12_ROOT_SIGNATURE_FLAG_DENY_PIXEL_SHADER_ROOT_ACCESS)))
        return {};
    for (UINT i = 0; i < layout.NumParameters; ++i)
    {
        const auto& param = layout.pParameters[i];
        if (param.ShaderVisibility != D3D12_SHADER_VISIBILITY_ALL &&
            (compute || param.ShaderVisibility != D3D12_SHADER_VISIBILITY_PIXEL))
            continue;
        Binding match;
        if (param.ParameterType == D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE)
        {
            const auto& table = param.DescriptorTable;
            uint64_t at = 0;
            for (UINT j = 0; j < table.NumDescriptorRanges; ++j)
            {
                const auto& r = table.pDescriptorRanges[j];
                if (r.OffsetInDescriptorsFromTableStart != D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND)
                    at = r.OffsetInDescriptorsFromTableStart;
                const auto delta = uint64_t(reg) - r.BaseShaderRegister;
                if (r.RangeType == type && r.RegisterSpace == UINT(space) && delta < r.NumDescriptors)
                {
                    if (r.NumDescriptors == UINT_MAX)
                        p.bindless = true;
                    if (match.kind || at + delta > UINT_MAX)
                        return {};
                    match = { Binding::Table, i, UINT(at + delta) };
                }
                at += r.NumDescriptors;
            }
        }
        else if (type == D3D12_DESCRIPTOR_RANGE_TYPE_CBV)
        {
            if (param.ParameterType == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS &&
                param.Constants.ShaderRegister == UINT(reg) && param.Constants.RegisterSpace == UINT(space))
                match = { Binding::Constants, i };
            if (param.ParameterType == D3D12_ROOT_PARAMETER_TYPE_CBV && param.Descriptor.ShaderRegister == UINT(reg) &&
                param.Descriptor.RegisterSpace == UINT(space))
                match = { Binding::Root, i };
        }
        if (match.kind)
        {
            if (result.kind)
                return {};
            result = match;
        }
    }
    return result;
}

void Bindings(Pipeline& p, ID3D12RootSignature* rs, const D3D12_SHADER_BYTECODE& code)
{
    std::vector<uint8_t> blob;
    if (rs)
    {
        UINT size = 0;
        auto hr = rs->GetPrivateData(rootKey, &size, nullptr);
        if (hr == DXGI_ERROR_NOT_FOUND)
        {
            p.infer = true;
            return;
        }
        if (!size)
            return;
        blob.resize(size);
        if (FAILED(rs->GetPrivateData(rootKey, &size, blob.data())))
            return;
    }
    Microsoft::WRL::ComPtr<ID3D12VersionedRootSignatureDeserializer> reader;
    auto create = D3d12Proxy::D3D12CreateVersionedRootSignatureDeserializer_();
    if (!create)
        create = D3d12Proxy::D3D12CreateVersionedRootSignatureDeserializer_Hooked();
    if (!create)
        return;
    if (FAILED(create(rs ? blob.data() : code.pShaderBytecode, rs ? blob.size() : code.BytecodeLength,
                      IID_PPV_ARGS(&reader))))
        return;
    const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* layout = nullptr;
    if (FAILED(reader->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_0, &layout)))
        return;
    auto& d = layout->Desc_1_0;
    auto& s = p.shader;
    p.input = Find(d, D3D12_DESCRIPTOR_RANGE_TYPE_SRV, s.textureRegister, s.textureSpace, p);
    p.output = Find(d, D3D12_DESCRIPTOR_RANGE_TYPE_UAV, s.outputRegister, s.outputSpace, p);
    p.constants = Find(d, D3D12_DESCRIPTOR_RANGE_TYPE_CBV, s.constantRegister, s.constantSpace, p);
}

void Publish(ID3D12PipelineState* pso, ID3D12RootSignature* rs, const D3D12_SHADER_BYTECODE& code, Pipeline p)
{
    if (!pso)
        return;
    ++examined;
    p.shader = Classify(code.pShaderBytecode, code.BytecodeLength);
    if (p.shader.pass != Pass::None)
    {
        ++classified;
        Bindings(p, rs, code);
        const auto* bytes = static_cast<const uint8_t*>(code.pShaderBytecode);
        uint32_t hash[4];
        std::memcpy(hash, bytes + 4, sizeof(hash));
        detail::Container container;
        detail::ParseContainer(bytes, code.BytecodeLength, container);
        LOG_INFO("FSR1: {} {} {} hash={:08x}{:08x}{:08x}{:08x}, RTV={}, infer={}",
                 p.shader.pass == Pass::Easu ? "EASU" : "RCAS", p.shader.stage == Stage::Compute ? "CS" : "PS",
                 container.dxil.data ? "DXIL" : "DXBC", hash[0], hash[1], hash[2], hash[3], int(p.rtvFormat), p.infer);
        if (FAILED(pso->SetPrivateData(pipelineKey, sizeof(p), &p)))
            p.shader.pass = Pass::None;
    }
    Flag(pso, &p.shader.pass);
}
} // namespace

void SaveRoot(ID3D12RootSignature* signature, const void* bytes, SIZE_T length)
{
    if (signature && bytes && length && length <= UINT_MAX)
        signature->SetPrivateData(rootKey, UINT(length), bytes);
}

bool Lookup(ID3D12PipelineState* pso, Pipeline& pipeline)
{
    UINT size = sizeof(pipeline);
    return pso && Flag(pso) && SUCCEEDED(pso->GetPrivateData(pipelineKey, &size, &pipeline)) &&
           size == sizeof(pipeline);
}

void Register(ID3D12PipelineState* pso, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& d)
{
    Pipeline p;
    auto& blend = d.BlendState.RenderTarget[0];
    p.blend = blend.BlendEnable || blend.LogicOpEnable;
    p.mask = blend.RenderTargetWriteMask;
    p.targets = d.NumRenderTargets;
    auto& depth = d.DepthStencilState;
    p.depthWrite = (depth.DepthEnable && depth.DepthWriteMask != D3D12_DEPTH_WRITE_MASK_ZERO) ||
                   (depth.StencilEnable && depth.StencilWriteMask);
    p.rtvFormat = d.RTVFormats[0];
    Publish(pso, d.pRootSignature, d.PS, p);
}

void Register(ID3D12PipelineState* pso, const D3D12_COMPUTE_PIPELINE_STATE_DESC& d)
{
    Publish(pso, d.pRootSignature, d.CS, {});
}

template <class T> struct alignas(void*) StreamPart
{
    D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;
    T value;
};
void Register(ID3D12PipelineState* pso, const D3D12_PIPELINE_STATE_STREAM_DESC& input)
{
    const auto* desc = &input;
    if (!pso)
        return;
    const Pass none = Pass::None;
    Flag(pso, &none);
    if (!desc || !desc->pPipelineStateSubobjectStream)
        return;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d {};
    d.BlendState.RenderTarget[0].RenderTargetWriteMask = 15;
    d.DepthStencilState.DepthEnable = TRUE;
    d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    D3D12_SHADER_BYTECODE cs {};
    const auto* bytes = static_cast<const uint8_t*>(desc->pPipelineStateSubobjectStream);
    UINT64 seen = 0;
    for (size_t at = 0; at < desc->SizeInBytes;)
    {
        if (desc->SizeInBytes - at < sizeof(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE))
            return;
        D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;
        memcpy(&type, bytes + at, sizeof(type));
        if (UINT(type) >= 64 || (seen & (1ull << UINT(type))))
            return;
        seen |= 1ull << UINT(type);
        size_t size = 0;
#define PART(Enum, Type, Read)                                                                                         \
    case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_##Enum:                                                                   \
    {                                                                                                                  \
        size = sizeof(StreamPart<Type>);                                                                               \
        if (size > desc->SizeInBytes - at)                                                                             \
            return;                                                                                                    \
        Type value;                                                                                                    \
        memcpy(&value, bytes + at + offsetof(StreamPart<Type>, value), sizeof(value));                                 \
        Read;                                                                                                          \
        break;                                                                                                         \
    }
        switch (type)
        {
            PART(ROOT_SIGNATURE, ID3D12RootSignature*, d.pRootSignature = value);
            PART(PS, D3D12_SHADER_BYTECODE, d.PS = value);
            PART(CS, D3D12_SHADER_BYTECODE, cs = value);
            PART(BLEND, D3D12_BLEND_DESC, d.BlendState = value);
            PART(RENDER_TARGET_FORMATS, D3D12_RT_FORMAT_ARRAY, d.NumRenderTargets = value.NumRenderTargets;
                 memcpy(d.RTVFormats, value.RTFormats, sizeof(d.RTVFormats)));
            PART(DEPTH_STENCIL, D3D12_DEPTH_STENCIL_DESC, d.DepthStencilState = value);
            PART(DEPTH_STENCIL1, D3D12_DEPTH_STENCIL_DESC1,
                 memcpy(&d.DepthStencilState, &value, sizeof(d.DepthStencilState)));
            PART(DEPTH_STENCIL2, D3D12_DEPTH_STENCIL_DESC2, d.DepthStencilState.DepthEnable = value.DepthEnable;
                 d.DepthStencilState.DepthWriteMask = value.DepthWriteMask;
                 d.DepthStencilState.StencilEnable = value.StencilEnable;
                 d.DepthStencilState.StencilWriteMask =
                     UINT8(value.FrontFace.StencilWriteMask | value.BackFace.StencilWriteMask));
            PART(SAMPLE_DESC, DXGI_SAMPLE_DESC, d.SampleDesc = value);
            PART(VS, D3D12_SHADER_BYTECODE, (void) value);
            PART(DS, D3D12_SHADER_BYTECODE, (void) value);
            PART(HS, D3D12_SHADER_BYTECODE, (void) value);
            PART(GS, D3D12_SHADER_BYTECODE, (void) value);
            PART(AS, D3D12_SHADER_BYTECODE, (void) value);
            PART(MS, D3D12_SHADER_BYTECODE, (void) value);
            PART(STREAM_OUTPUT, D3D12_STREAM_OUTPUT_DESC, (void) value);
            PART(SAMPLE_MASK, UINT, (void) value);
            PART(RASTERIZER, D3D12_RASTERIZER_DESC, (void) value);
            PART(RASTERIZER1, D3D12_RASTERIZER_DESC1, (void) value);
            PART(RASTERIZER2, D3D12_RASTERIZER_DESC2, (void) value);
            PART(INPUT_LAYOUT, D3D12_INPUT_LAYOUT_DESC, (void) value);
            PART(IB_STRIP_CUT_VALUE, D3D12_INDEX_BUFFER_STRIP_CUT_VALUE, (void) value);
            PART(PRIMITIVE_TOPOLOGY, D3D12_PRIMITIVE_TOPOLOGY_TYPE, (void) value);
            PART(DEPTH_STENCIL_FORMAT, DXGI_FORMAT, (void) value);
            PART(NODE_MASK, UINT, (void) value);
            PART(CACHED_PSO, D3D12_CACHED_PIPELINE_STATE, (void) value);
            PART(FLAGS, D3D12_PIPELINE_STATE_FLAGS, (void) value);
            PART(VIEW_INSTANCING, D3D12_VIEW_INSTANCING_DESC, (void) value);
        default:
            return;
        }
#undef PART
        at += size;
    }
    if (cs.pShaderBytecode)
        Publish(pso, d.pRootSignature, cs, {});
    else
        Register(pso, d);
}
} // namespace native::fsr1
