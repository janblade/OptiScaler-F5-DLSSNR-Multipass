#pragma once

#include <proxies/NVNGX_Proxy.h>

#include <array>

// The DLSS and DLSS-D features write FreeMemOnReleaseFeature=1 and null Streamline's four allocator callbacks into the
// parameter block of their create call. That block can be the game's own and shared: its later creates (DLSS-G, DLSS-D,
// a game's own Neural Rendering feature) must not inherit those values. The guard remembers the five values when it is
// made and writes them back when the create is done. A value the block did not have is put back as 0 / null, which
// is what reading it gives.
class DlssInitParamsGuard
{
  public:
    explicit DlssInitParamsGuard(NVSDK_NGX_Parameter* params) : _params(params)
    {
        if (_params == nullptr)
            return;

        for (size_t i = 0; i < kCallbacks.size(); i++)
        {
            void* value = nullptr;
            if (_params->Get(kCallbacks[i], &value) != NVSDK_NGX_Result_Success)
                value = nullptr;

            _callbacks[i] = value;
        }

        int freeMem = 0;
        if (_params->Get(NVSDK_NGX_Parameter_FreeMemOnReleaseFeature, &freeMem) != NVSDK_NGX_Result_Success)
            freeMem = 0;

        _freeMem = freeMem;
    }

    ~DlssInitParamsGuard()
    {
        if (_params == nullptr)
            return;

        for (size_t i = 0; i < kCallbacks.size(); i++)
            _params->Set(kCallbacks[i], _callbacks[i]);

        _params->Set(NVSDK_NGX_Parameter_FreeMemOnReleaseFeature, _freeMem);
    }

    DlssInitParamsGuard(const DlssInitParamsGuard&) = delete;
    DlssInitParamsGuard& operator=(const DlssInitParamsGuard&) = delete;

  private:
    static constexpr std::array<const char*, 4> kCallbacks = { NVSDK_NGX_Parameter_ResourceAllocCallback,
                                                               NVSDK_NGX_Parameter_BufferAllocCallback,
                                                               NVSDK_NGX_Parameter_Tex2DAllocCallback,
                                                               NVSDK_NGX_Parameter_ResourceReleaseCallback };

    NVSDK_NGX_Parameter* _params = nullptr;
    std::array<void*, 4> _callbacks {};
    int _freeMem = 0;
};
