#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <cstdint>
#include <cstring>

namespace crew::fieldcolor {
// For an explicitly requested shared-resource diagnostic only. Keep the
// native owner and descriptors. Only opt in the observed terrain layouts.
namespace surfaces {
constexpr DXGI_FORMAT formats[]={DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,
    DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,
    DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT};
inline bool Target(UINT index,const D3D11_TEXTURE2D_DESC& d) noexcept {
    return index<7 && d.Format==formats[index] && d.Width && d.Height &&
           d.BindFlags==(D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE) &&
           d.MipLevels==1 && d.ArraySize==1 && d.SampleDesc.Count==1 && !d.SampleDesc.Quality &&
           !d.MiscFlags && !d.CPUAccessFlags && d.Usage==D3D11_USAGE_DEFAULT;
}
inline UINT Field(const unsigned char* p,unsigned offset) noexcept {
    UINT value;
    std::memcpy(&value,p+offset,sizeof(value));return value;
}
inline bool Array(const unsigned char* header,const unsigned char* payload,SIZE_T bytes,SIZE_T maximum) noexcept {
    if(!header || !payload ||
       reinterpret_cast<std::uintptr_t>(payload)-reinterpret_cast<std::uintptr_t>(header)!=0x90 ||
       Field(header,0)!=124 || Field(header,0x48)!=32 || !(Field(header,0x4C)&4) ||
       Field(header,0x50)!=0x30315844 || Field(header,0x7C)!=DXGI_FORMAT_BC1_UNORM ||
       Field(header,0x80)!=D3D11_RESOURCE_DIMENSION_TEXTURE2D || Field(header,0x84))return false;
    const auto width=Field(header,12),mips=Field(header,24),slices=Field(header,0x88);
    if(Field(header,8)!=width || (maximum && maximum<width) ||
       !((width==1024 && mips==11 && slices==17) || (width==512 && mips==10 && slices==12)))return false;
    SIZE_T total=0;
    for(UINT mip=0;mip<mips;++mip) {
        const SIZE_T blocks=((width>>mip)+3)/4;
        total+=blocks*blocks*8*slices;
    }
    return bytes>=total;
}
}
bool InstallMaterialTargets(unsigned mask) noexcept;
bool InstallSharedColours(bool release=false) noexcept;
}
