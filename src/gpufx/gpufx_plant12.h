#pragma once
#include "gpufx_plant12_game.h"
#include <d3d11_1.h>

namespace crew::plant12 {
struct Program {UINT rva,size,hash;};
inline constexpr Program programs[]{
    {0x176C390,4064,0x241DC55D},{0x176D370,10220,0x5325F58B},{0x176FB60,1428,0xFEA78686},
    {0x1770100,5992,0x77945145},{0x1771870,6024,0x4ADF73EA},{0x1773000,5992,0x77945145},
    {0x1774880,4064,0x47AD7F91},{0x1775860,1428,0xFEA78686},
    {0x1775E00,6264,0x0DDFBB26},{0x1777680,6264,0x0DDFBB26},
    {0x1779070,4600,0x372B1BFC},{0x177A270,10780,0xEF5BEF9D},{0x177CC90,1872,0xB2207081},
    {0x177D3E0,8260,0xC0B31C1E},{0x177F430,8832,0x6A376FA5},{0x17816B0,8260,0xC0B31C1E}
};
const Program* Identify(const void* bytes,SIZE_T size) noexcept;
bool Pair(Kind kind,UINT pass,UINT vs,UINT ps) noexcept;
void Remember(ID3D11DeviceChild* shader,const void* bytes,SIZE_T size) noexcept;
UINT Shader(ID3D11DeviceChild* shader) noexcept;
// A cached immutable copy lives as long as its D3D11 texture, so it
// must never be drawn from, or returned to, the reusable image pool.
enum class MaterialSource {cached,fresh,pooled};
constexpr MaterialSource ChooseMaterial(bool immutable,bool cached) noexcept {
    return !immutable?MaterialSource::pooled:cached?MaterialSource::cached:MaterialSource::fresh;
}
struct Wind {
    UINT nx=0,nz=0;
    UINT64 serial=0,epoch=0;
    bool published=false,matching=false;
    bool Read(const Request& r) noexcept;
};
struct Survey {
    Wind wind{};
    UINT vs=0,ps=0,topology=0,indices=0,offset=0,indexFormat=0,indexSize=0,indexUsage=0;
    UINT vb[5]{},elements[5]{},strides[5]{},vsCB[3]{},psCB[4]{},gsCB[2]{};
    UINT textureFormat=0,textureResource=0,textureWidth=0,textureHeight=0,mips=0,slices=0;
    UINT rtv[8]{},depth=0,depthStorage=0,slice=0,w=0,h=0,samples=0;
    UINT depthEnable=0,write=0,comparison=0,stencil=0,cull=0,ccw=0,clip=0,scissor=0,msaa=0;
    INT bias=0;
    float slope=0,clamp=0;
    UINT viewports=0,alphaCoverage=0,mask=0;
    D3D11_VIEWPORT viewport{};
    bool shader=false,geometry=false,system=false,windBuffer=false,predicate=false;
    const char* Observe(Kind kind,const Request& r) noexcept;
};
struct Authority {
    UINT64 serial=0;
    bool (*active)(UINT64) noexcept=nullptr;
    bool Current() const noexcept {return !active || active(serial);}
};
struct Stats {
    bool direct=false,executed=false,original=false,committed=false,approved=false,uploaded=false,materialCopied=false;
    UINT width=0,height=0,slice=0,rtvs=0,bytes=0,firstX=0,firstY=0,reference=0,candidate=0;
    UINT64 compared=0,depthChanged=0,depthDifferent=0,maskChanged=0,maskDifferent=0;
    HRESULT hr=S_OK;
    const char* failure=nullptr;
    bool Exact() const noexcept {
        return executed && original && compared && (depthChanged || maskChanged) && !depthDifferent && !maskDifferent && !failure;
    }
};
class Renderer {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    bool Run(Kind kind,const Request& draw,const Authority& allowed,Stats& stats) noexcept;
    bool TryRetire(ID3D11DeviceContext* context) noexcept;
    void Reset() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
};
}
