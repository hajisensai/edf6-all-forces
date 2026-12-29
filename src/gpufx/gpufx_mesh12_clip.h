// Stock depth techniques with a real alpha/discard shader.
// Identify the exact pair supplied at run time. No source or binary
// from a game archive is linked into the plugin.
#pragma once
#include "gpufx_mesh12.h"

namespace crew::mesh12::clip {
enum class Family : UINT { opaque,frame,simple,uv,secondary,damage,tread,track,unknown };
constexpr UINT kMaxVertex=5992,kMaxPixel=3812;
struct Vertices {
    Family family;
    UINT sizes[kKinds];
    UINT hashes[kKinds];
};
constexpr Vertices vertices[]={
    {Family::frame,{4396,4656,4808,4948,5088},{0xE0752E47,0x6CCCA6F0,0x77317F92,0x939602FF,0x34B7579B}},
    {Family::simple,{3876,4096,4312,4452,4592},{0x9518ECBC,0x959CB751,0xB8EA0382,0x1BF9B4BC,0xD7415FDA}},
    {Family::uv,{3616,3816,4064,4204,4344},{0x7D9721B1,0x80FEBBF9,0xD4BA347C,0x885CF86E,0xF47DA294}},
    {Family::secondary,{4488,4748,0,0,0},{0x46C7D323,0xDA38B02F,0,0,0}},
    {Family::damage,{4468,4728,4880,5020,5160},{0x1B36BB56,0xCB650CD0,0x2BE542E1,0xC9A24577,0x221AFFA8}},
    {Family::tread,{5088,5352,5504,5644,5784},{0x98C56EB3,0x0A483E5B,0xE3E27BCA,0x0AF63EC7,0x02BCA95C}},
    {Family::track,{5296,5560,5712,5852,5992},{0x34693A78,0x665D8BBA,0x41BE1091,0x4A75543C,0x569F90E0}}
};
struct Pixel {
    Family family=Family::unknown;
    UINT bytes=0,hash=0,vectors=0,texture=0;
    bool Clips() const noexcept {return family!=Family::unknown && family!=Family::opaque;}
    bool VertexConstants() const noexcept {return family==Family::tread || family==Family::track;}
    bool Structured() const noexcept {return family==Family::damage;}
    bool NeedsNormal() const noexcept {return Clips() && family!=Family::uv;}
    bool NeedsFrame() const noexcept {return NeedsNormal() && family!=Family::simple;}
    bool ExtraUV() const noexcept {return family==Family::secondary || VertexConstants();}
};
constexpr Pixel pixels[]={
    {Family::frame,1632,0x0BEE6F01,4,0},{Family::frame,1680,0x00F8CDAF,5,0},
    {Family::frame,1604,0xD6197D65,3,2},{Family::frame,1660,0x958306BA,4,2},
    {Family::frame,1904,0xFF312D59,6,2},{Family::simple,1992,0x55F0DC0E,4,0},
    {Family::simple,1364,0xF5E478B4,3,0},{Family::simple,1484,0x217CB4F3,2,2},
    {Family::simple,1408,0x4FA61441,3,2},{Family::uv,1104,0x9BFF3C48,1,0},
    {Family::secondary,1628,0x8471E486,3,2},{Family::secondary,1876,0x3CC1B587,5,2},
    {Family::damage,3620,0xDDA06860,6,0},{Family::damage,3644,0x4E06CE15,6,0},
    {Family::damage,3812,0x132C67C2,7,0},{Family::tread,1628,0x1392AE5A,4,0},
    {Family::track,1832,0x5A4A87F4,5,0}
};
struct Vertex {
    Kind kind=Kind::count;
    Family family=Family::unknown;
    UINT bytes=0;
};
inline Vertex IdentifyVS(const void* code,std::size_t bytes) noexcept {
    if(!code || !bytes || bytes>kMaxVertex)return {};
    const Kind type=VertexKind(code,bytes);
    if(type!=Kind::count)return Vertex{type,Family::opaque,UINT(bytes)};
    for(const auto& t:vertices)for(UINT i=0;i<kKinds;++i)
        if(t.sizes[i]==bytes && Stamp(code,bytes)==t.hashes[i])return Vertex{Kind(i),t.family,UINT(bytes)};
    return {};
}
inline Pixel IdentifyPS(const void* code,std::size_t bytes) noexcept {
    if(!code || !bytes || bytes>kMaxPixel)return {};
    if(PixelSupported(code,bytes))return Pixel{Family::opaque,kPixelBytes,kPixelId,0,0};
    for(const auto& p:pixels)if(p.bytes==bytes && Stamp(code,bytes)==p.hash)return p;
    return {};
}
inline bool ValidElement(Element e,UINT stride) noexcept {
    return e.bytes && e.offset<stride && e.bytes<=stride-e.offset;
}
inline bool Valid(const Pixel& shader,const Layout& layout,UINT stride) noexcept {
    if(!shader.Clips())return shader.family==Family::opaque;
    if(!ValidElement(layout.uv,stride) || (shader.ExtraUV() && !ValidElement(layout.uv2,stride)))return false;
    if(shader.NeedsNormal() && !ValidElement(layout.normal,stride))return false;
    if(shader.NeedsFrame() && (!ValidElement(layout.binormal,stride) || !ValidElement(layout.tangent,stride)))return false;
    return true;
}
} // namespace crew::mesh12::clip
