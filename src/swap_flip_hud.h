// A flip swap chain presents a single-sample image. Its private game
// colour attachment retains the requested MSAA pattern. The HUD creates
// its own D24S8 buffer and must use that attachment's exact sample pair.
#pragma once
#include <d3d11.h>

namespace crew::flip {
inline bool HudDescription(DXGI_SWAP_CHAIN_DESC& desc,const D3D11_TEXTURE2D_DESC& game) noexcept {
    if(desc.SwapEffect!=DXGI_SWAP_EFFECT_FLIP_DISCARD || desc.SampleDesc.Count!=1 || desc.SampleDesc.Quality ||
       !game.Width || !game.Height || game.Width!=desc.BufferDesc.Width || game.Height!=desc.BufferDesc.Height ||
       game.Format==DXGI_FORMAT_UNKNOWN || game.Format!=desc.BufferDesc.Format || game.SampleDesc.Count<=1 ||
       game.ArraySize!=1 || game.MipLevels!=1 || game.Usage!=D3D11_USAGE_DEFAULT ||
       !(game.BindFlags&D3D11_BIND_RENDER_TARGET))return false;
    desc.SampleDesc=game.SampleDesc;
    return true;
}
} // namespace crew::flip
