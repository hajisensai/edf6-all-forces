#pragma once
#include "gpufx_decal12.h"
#include "gpufx_instance12_logic.h"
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
// A cached immutable copy lives as long as its D3D11 texture. Only
// ordinary textures may take an image back from an earlier packet.
constexpr bool ReusesImage(bool immutable) noexcept {return !immutable;}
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
struct Request {
    ID3D11DeviceContext* context=nullptr;
    UINT indices=0;
    const decal12::Surfaces* surfaces=nullptr;
    UINT64 session=0;
    bool (*allowed)(UINT64) noexcept=nullptr;
    bool (*layout)(ID3D11InputLayout*,UINT) noexcept=nullptr;
    bool Current() const noexcept {return !allowed || allowed(session);}
};
struct Stats {
    UINT recorded=0,original=0,executed=0,committed=0,mask=0,width=0,height=0,inputs=0,uploads=0,bytes=0;
    UINT64 compared=0,changed=0,different=0;
    UINT differing=0,x=0,y=0,plane=0;
    instance12::ColourDelta colour;
    bool proof=false,approved=false;
    HRESULT hr=S_OK;
    const char* failure=nullptr;
    bool Qualified() const noexcept {
        return proof && recorded && original==recorded && executed==recorded && !committed && mask &&
               compared==UINT64(width)*height*28 && changed && !failure &&
               (!different || colour.Safe(different,differing));
    }
};
// Add retains a complete, replayable draw only on success. A rejected
// command drains all earlier commands through their original states.
// The owner draws that command on D3D11 and passes through to list end.
class Renderer {
    struct Impl;
    std::unique_ptr<Impl> state_;
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    bool Add(const Request& command,Stats& s) noexcept;
    void Finish(Stats& s) noexcept;
    void Cancel(Stats& s) noexcept;
    bool TryRetire(ID3D11DeviceContext* context) noexcept;
    void Reset() noexcept;
};
bool Installed() noexcept;
void Tag(ID3D11DeviceChild* shader,const void* bytes,SIZE_T length) noexcept;
}
namespace crew {
bool InstallNativeMarks12(bool enabled) noexcept;
void SetNativeMarks12Offline(bool value) noexcept;
void ResetNativeMarks12() noexcept;
}
