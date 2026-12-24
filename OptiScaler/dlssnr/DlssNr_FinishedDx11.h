#pragma once

// Finished Picture on a Direct3D 11 game that calls its own upscaler (rules: dlssnr/DlssNr_FinishedDx11Rules.h).

#include <d3d11.h>

#include <nvsdk_ngx.h>

class IFeature_Dx11;

namespace DlssNr::FinishedDx11
{

// From NVSDK_NGX_D3D11_EvaluateFeature, after the game's upscaler ran (`ran`), for every D3D11 upscaler (a native D3D11
// backend or one w/Dx12): with Finished Picture on, the call's depth and motion go to the paired D3D12 device (the
// w/Dx12 bridge has shared them already) and are copied there for the game's present. Does nothing with Finished
// Picture off.
void OnEvaluate(ID3D11Device* device, ID3D11DeviceContext* context, NVSDK_NGX_Parameter* params, IFeature_Dx11* feature,
                bool ran);

// True when a D3D11 game's DLSS w/Dx12 evaluate is captured at the D3D12 present by the D3D12 path (Late::Capture): the
// game presents through a D3D12 swap chain of its own, with no bridge of ours
// (FinishedDx11Rules::CaptureForD3D12Present with the current State). Both the D3D12 evaluate and the D3D11 entry ask
// this, so they always agree.
bool CapturesForD3D12Present(bool withDx12, bool beforeSr);

} // namespace DlssNr::FinishedDx11
