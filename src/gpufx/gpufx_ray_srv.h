#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <utility>

namespace crew::gpufx::rays {

// One world-end colour per view. Allow both rayBridge[2] eyes to alternate
// two buffers each. Key by the actual texture, since views can also share it.
class HdrRaySrvCache {
    using View=Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>;
    struct Entry {
        ID3D11Texture2D* texture=nullptr; // kept alive by view, never the reverse
        DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
        UINT mip=0;
        View view;
    };
    std::array<Entry,2*2> entries_{};
    size_t next_=0;
    UINT width_=0,height_=0;
public:
    void Clear() noexcept {
        entries_={};
        next_=0;
    }
    // Run even when DXR is busy or the native pack bypasses this cache.
    void ObserveSize(UINT width,UINT height) noexcept {
        if(width_==width && height_==height)return;
        Clear();
        width_=width;
        height_=height;
    }

    template<class Device>
    View Get(Device* device,ID3D11Texture2D* texture,const D3D11_RENDER_TARGET_VIEW_DESC& rtv) noexcept {
        const UINT mip=rtv.Texture2D.MipSlice;
        for(const auto& e:entries_)
            if(e.texture==texture && e.format==rtv.Format && e.mip==mip)return e.view;

        // Every entry is a single-mip Texture2D view by construction.
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
        desc.Format=rtv.Format;
        desc.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        desc.Texture2D.MostDetailedMip=mip;
        desc.Texture2D.MipLevels=1;
        View view;
        if(FAILED(device->CreateShaderResourceView(texture,&desc,&view)) || !view)return {};
        auto& entry=entries_[next_];
        entry={texture,rtv.Format,mip,std::move(view)};
        next_=(next_+1)%entries_.size();
        return entry.view;
    }
};

} // namespace crew::gpufx::rays
