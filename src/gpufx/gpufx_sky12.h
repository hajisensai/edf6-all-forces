#pragma once
#include "gpufx_shared12.h"
#include <memory>

namespace crew::sky12 {
struct Program {UINT rva,size,hash;};
inline constexpr Program shader{0x1F562E0,0xB4C,0xE8DE0505};
inline constexpr UINT site=0x17C61E,kBytes=192;
bool Matches(const void* bytes,const Program& program) noexcept;

// All mips of one face occupy distinct 512-byte-aligned footprints.
// The next face can overwrite those bytes only after the face's reads.
struct FaceStaging {
    UINT64 cursor=0,capacity=0;
    bool Place(UINT mip,UINT64 length,UINT64& offset) noexcept {
        if(!length || length>UINT_MAX || mip>=15)return false;
        if(!mip)cursor=0;
        offset=cursor;
        cursor=(cursor+length+511)&~UINT64(511);
        if(capacity<cursor)capacity=cursor;
        return true;
    }
    template<class Load,class Store,class Barrier>
    static void Record(UINT faces,UINT mips,Load load,Store store,Barrier transition) noexcept {
        for(UINT face=0;face<faces;++face) {
            if(face)transition(false);
            for(UINT m=0;m<mips;++m)load(face*mips+m);
            transition(true);
            for(UINT m=0;m<mips;++m)store(face*mips+m);
        }
    }
};

struct Command {
    const void* program=nullptr;
    ID3D11ComputeShader* cs=nullptr;
    ID3D11Buffer* constants=nullptr;
    ID3D11ShaderResourceView* inputs[3]{}; // t3 sun, t4 halo, t5 sky cube
    ID3D11SamplerState* sampler=nullptr; // s1
    ID3D11UnorderedAccessView* output=nullptr;
    unsigned char data[kBytes]{}; // exact current b0 upload
    UINT x=0,y=0,z=0;
    bool (*allowed)(UINT64) noexcept=nullptr;
    UINT64 session=0;
    bool Current() const noexcept {return !allowed || allowed(session);}
    constexpr bool Groups() const noexcept {return x && y && x<=1024 && y<=1024 && z==1;}
    constexpr bool Partial(UINT w,UINT h) const noexcept {return x*16<w || y*16<h;}
};
struct Stats {
    UINT w=0,h=0,format=0,inputs[3]{},sizes[3]{},mips[3]{},mask=0,direct=0;
    UINT copies11=0,copies12=0,firstX=0,firstY=0,channel=0,reference=0,candidate=0;
    UINT64 compared=0,changed=0,different=0,resident=0;
    bool original=false,executed=false,committed=false,approved=false,partial=false,reused=false;
    HRESULT hr=S_OK;
    const char* failure=nullptr;
    bool Exact() const noexcept {
        return original && executed && w && h && changed && !different && !failure &&
               compared==UINT64(w)*h*(format==DXGI_FORMAT_R16G16B16A16_FLOAT?8:4);
    }
};
class Renderer {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    bool Run(ID3D11DeviceContext* dc,const Command& command,Stats& s) noexcept;
    bool TryRetire(ID3D11DeviceContext* context) noexcept;
    void Reset() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
    UINT attempts_=0;
};
}
namespace crew {
bool InstallNativeSky12(bool enabled) noexcept;
void SetNativeSky12Offline(bool offline) noexcept;
void ResetNativeSky12() noexcept;
}
