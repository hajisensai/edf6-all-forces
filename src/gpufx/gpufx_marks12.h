#pragma once
#include "gpufx_shared12.h"
#include <memory>

namespace crew::marks12 {
// SGO entries 4 and 5 are intentional dummies, skipped before the draw.
struct Program {UINT rva,size,hash;};
struct Material {
    UINT id;
    Program vs,ps;
    UINT userRows,textures,samplers;
    bool rainBuffer;
    // The last two techniques also write slot 6, leaving slot 5 alone.
    UINT outputs;
};
inline constexpr Material materials[]{
    {0,{0x1F59380,3508,0x7BBBFD66},{0x1F57490,7908,0xB2D08727},14,4,2,false,0x1f},
    {1,{0x1F5BD90,3508,0x7BBBFD66},{0x1F5A1E0,7084,0xA99448DE},19,4,2,false,0x1f},
    {2,{0x1F5E540,3264,0xF3665CFB},{0x1F5CBF0,6480,0xF7756BB8},14,5,2,false,0x1f},
    {3,{0x1F61D70,3264,0xF3665CFB},{0x1F5F2B0,10940,0x1C5A5233},15,4,2,true,0x1f},
    {6,{0x1F64CB0,3748,0x782A3258},{0x1F62AE0,8644,0x5631F0B2},17,6,4,false,0x5f},
    {7,{0x1F68130,3748,0x782A3258},{0x1F65C00,9508,0xC77338F5},13,6,4,false,0x5f}
};
inline constexpr UINT site=0x2D47C0;
const Program* Identify(const void* bytes,SIZE_T length) noexcept;
const Material* Match(UINT vertex,UINT pixel) noexcept;
void Remember(ID3D11DeviceChild* shader,const void* data,SIZE_T size) noexcept;
UINT Shader(ID3D11DeviceChild* shader) noexcept;
struct Surface {
    UINT format=0,resource=0,w=0,h=0,count=0,mips=0,shared=0;
    void Read(ID3D11View* view,DXGI_FORMAT format) noexcept;
};
struct Survey {
    UINT vertex=0,pixel=0,topology=0,vb=0,stride=0,offset=0,indexFormat=0,indexOffset=0,ib=0;
    UINT constants[4]{},filters[4]{},address[4]{},usage[6]{};
    Surface input[6]{},out[8]{},depth;
    UINT mask=0,blend[8]{},shared=0,z=0,write=0,compare=0,stencil=0,cull=0,clip=0,scissor=0;
    UINT viewports=0,depthFlags=0;
    D3D11_VIEWPORT vp{};
    bool predicate=false,geometry=false;
    const Material* Observe(ID3D11DeviceContext* c) noexcept;
};
void Tag(ID3D11DeviceChild* shader,const void* bytes,SIZE_T length) noexcept;
}
namespace crew {
bool InstallNativeMarks12(bool enabled) noexcept;
void SetNativeMarks12Offline(bool value) noexcept;
void ResetNativeMarks12() noexcept;
}
