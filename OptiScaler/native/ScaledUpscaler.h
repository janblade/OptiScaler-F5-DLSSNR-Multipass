#pragma once

#include "NativeProducer.h"
#include <memory>
#include <wrl/client.h>

class IFeature_Dx12;
struct NVNGX_Parameters;
enum class Upscaler;

namespace native
{
// Owned by one generation, including its feature handle. Never registers as an NGX game feature.
class ScaledUpscaler
{
  public:
    struct Key
    {
        ID3D12Device* device;
        Upscaler backend;
        UINT width, height; // maximum input
        UINT outputWidth, outputHeight;
        DXGI_FORMAT inputFormat, outputFormat;
        bool hdr;
        bool operator==(const Key&) const = default;
    };

    struct Descriptors
    {
        ID3D12DescriptorHeap* heap;
        UINT offset; // bytes
    };

    ScaledUpscaler();
    ~ScaledUpscaler();

    // Record on the generation's preparation list, inside its barrier capture. Retain the instance through the fence.
    bool Prepare(ID3D12GraphicsCommandList* list, const Key& key, NativeProducer& producer,
                 ID3D12Resource* sharedOutput = nullptr);
    bool IsInput(ID3D12Resource* resource) const { return resource == _testColor.Get() || resource == _neutral.Get(); }
    void FinishPreparation();
    bool Accepts(UINT width, UINT height) const;
    UINT DescriptorCount() const { return _descriptors; }
    IFeature_Dx12* Feature() const { return _feature.get(); }
    NVNGX_Parameters* Parameters() const { return _params.get(); }
    ID3D12Resource* Output() const { return _output.Get(); }
    bool Record(ID3D12GraphicsCommandList* list, const NativeFrame& frame, const OpticalFlowDx12::Region& region,
                Descriptors descriptors);

  private:
    using Texture = Microsoft::WRL::ComPtr<ID3D12Resource>;
    using Heap = Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>;
    Key _key {};
    UINT _minWidth = 1, _minHeight = 1, _descriptors = 0, _stride = 0;
    bool _rehearsed = false, _ready = false;
    Texture _output, _neutral, _testColor;
    Heap _rtvs, _testDescriptors;
    std::unique_ptr<NVNGX_Parameters> _params;
    std::unique_ptr<IFeature_Dx12> _feature;

    bool Evaluate(ID3D12GraphicsCommandList* list, const NativeFrame& frame, const OpticalFlowDx12::Region& region,
                  Descriptors descriptors);
};
} // namespace native
