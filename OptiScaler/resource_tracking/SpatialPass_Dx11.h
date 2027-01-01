#pragma once

#include <d3d11.h>

struct ID3D12CommandQueue;

namespace SpatialPassDx11
{
// The same watched immediate context as the depth finder. No state is recorded on deferred contexts.
bool Attach(void* create, void* set);
void Installed();
bool OwnsContext();
bool BridgeRoute();
IDXGISwapChain* FGPresenter();
bool Owns(const void* feature);
void Present(IDXGISwapChain* chain, IDXGISwapChain* wrapper, bool tracked, HWND bridgeWindow = nullptr,
             ID3D12CommandQueue* copyQueue = nullptr);
void ForgetPresenter(IDXGISwapChain* wrapper);
const char* Status();
void Bind(ID3D11DeviceContext* context, ID3D11DepthStencilView* depth);
void Clear(ID3D11DeviceContext* context, ID3D11DepthStencilView* depth, float value);
void Viewport(UINT count, const D3D11_VIEWPORT* views);
using DrawTriangle = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
bool Replace(ID3D11DeviceContext* context, DrawTriangle draw);
struct DrawInfo
{
    UINT count = 0, instances = 1, first = 0;
    bool indexed = false;
};
bool Geometry(ID3D11DeviceContext* context, const DrawInfo& draw, D3D11_VIEWPORT& original, D3D11_VIEWPORT& moved);
} // namespace SpatialPassDx11
