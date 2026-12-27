// Whitelist the resource layouts of the deferred model materials checked
// against the installed program set. Actual code is always taken from
// the current shader object at draw time.
#pragma once
#include "gpufx_mesh12_clip.h"

namespace crew::mesh12::paint {
using clip::Family;
constexpr UINT kChannels=8,kMaxPS=11264;
struct Pixel {
    clip::Pixel code{};
    UINT textures=0;
};
struct Pair {
    Family family;
    UINT bytes,hash,vectors,textures;
};
constexpr clip::Vertices vertices[]={
    {Family::frame,{4468,4728,4880,5020,5160},{0x9AEA29EA,0x05A947CC,0xC8CB2225,0xBD4B60D7,0xF7197A49}},
    {Family::secondary,{4560,4820,4972,5112,5252},{0xA2C660DA,0xBA16E44F,0x74363A51,0xB015174A,0xF3FD8879}},
    {Family::damage,{4540,4800,4952,5092,5232},{0x1AD726B4,0xC4C38CA2,0xC21CD000,0x79A45CD2,0x2860B0CE}},
    {Family::tread,{5160,5424,5576,5716,5856},{0x4587E3A7,0x16D1A0FD,0xC21DB747,0xC5E72997,0xCBB89031}}
};
// A damage shader has its structured mask immediately after the
// textures. Sampler indices equal the corresponding colour SRV indices.
constexpr Pair pixels[]={
    {Family::frame,5212,0x0B391C92,3,3},{Family::frame,5416,0x942732B2,4,3},
    {Family::frame,5668,0x119C28A3,5,4},{Family::frame,5876,0x6456DDC4,5,4},
    // Native two-colour and our EDF4.1-specific diffuse adjustment.
    // Both keep their own code. Identity is checked before every PSO.
    {Family::frame,6524,0x4C5D6B29,7,4},{Family::frame,6524,0x0DB11EDC,7,4},
    {Family::secondary,6220,0xCFC8D128,5,4},{Family::secondary,5348,0xAD93128F,3,4},
    {Family::damage,9500,0x8E4769CE,11,6},
    {Family::damage,9124,0xF4045DF4,10,6},{Family::damage,8552,0x6B3ECFF9,6,7},
    {Family::tread,5584,0x35ECA78E,4,4}
};
inline clip::Vertex IdentifyVS(const void* code,std::size_t bytes) noexcept {
    if(!code || !bytes || bytes>clip::kMaxVertex)return {};
    for(const auto& t:vertices)for(UINT i=0;i<kKinds;++i)
        if(t.sizes[i]==bytes && Stamp(code,bytes)==t.hashes[i])return {Kind(i),t.family,UINT(bytes)};
    return {};
}
inline Pixel IdentifyPS(const void* code,std::size_t bytes) noexcept {
    if(!code || !bytes || bytes>kMaxPS)return {};
    for(const auto& p:pixels)if(p.bytes==bytes && Stamp(code,bytes)==p.hash)
        return {{p.family,p.bytes,p.hash,p.vectors,0},p.textures};
    return {};
}
void TagVertex(ID3D11VertexShader* shader,const void* data,SIZE_T length) noexcept;
void TagPixel(ID3D11PixelShader* shader,const void* data,SIZE_T length) noexcept;
bool Supported(ID3D11DeviceContext* dc,UINT* id=nullptr,std::uint64_t* generation=nullptr) noexcept;
} // namespace crew::mesh12::paint
