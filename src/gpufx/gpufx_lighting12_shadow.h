// Read-only interop for the already submitted main-light shadow array.
// The execution must still belong to this viewport and both surfaces.
// No ownership transfer, frame cache or alternate depth source.
#pragma once
#include "gpufx_shared12.h"

namespace crew::lighting12 {
struct ShadowRequest {
    ID3D11DeviceContext* context=nullptr;
    ID3D11Texture2D* target=nullptr;
    ID3D11Texture2D* source=nullptr;
    ID3D12Device* device=nullptr;
    ID3D12CommandQueue* direct=nullptr;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    UINT width=0,height=0,first=0,layers=0;

    bool Same(const ShadowRequest& b) const noexcept {
        return context && target && source && target!=source && device && direct &&
               width && height && layers && format!=DXGI_FORMAT_UNKNOWN &&
               context==b.context && device==b.device && direct==b.direct &&
               target==b.target && source==b.source && format==b.format &&
               width==b.width && height==b.height && first==b.first && layers==b.layers;
    }
    bool Covers(const D3D12_RESOURCE_DESC& d) const noexcept {
        return d.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.Width==width && d.Height==height &&
               d.Format==format && d.MipLevels==1 && d.SampleDesc.Count==1 && !d.SampleDesc.Quality &&
               first<d.DepthOrArraySize && layers && layers<=d.DepthOrArraySize-first &&
               !(d.Flags&(D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE|D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL));
    }
};
using ShadowAccess=bool(*)(const ShadowRequest&,ID3D12Resource**) noexcept;
bool BorrowShadow(const ShadowRequest&,ID3D12Resource**) noexcept;
void EndShadowView() noexcept;
}
