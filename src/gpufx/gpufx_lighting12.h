// Native main lighting. The programs remain in the owner's EDF.dll.
// Never synthesize missing inputs or replace a failed proof with a guess.
#pragma once
#include "gpufx_shared12.h"
#include "gpufx_lighting12_shadow.h"
#include <cstdint>
#include <memory>

namespace crew::lighting12 {
using UInt64=std::uint64_t;
enum class Program : unsigned {base,shadow,alternate};
struct Code {
    unsigned rva,size,hash;
    bool Matches(const void* bytes) const noexcept;
};
inline constexpr Code programs[]={
    {0x1FCB890,0x3A18,0x20D31BE6},
    {0x1FCF2B0,0x4090,0x04DCF703},
    {0x1FD3340,0x39F0,0xAA5853B4}
};
// The AO pass owns the call at 0x1130A96 and its setup. Check only
// the light entry, binding/dispatch code and program construction here.
inline constexpr Code checks[]={
    {0x1130A30,0x36,0xF90095DF},{0x1130A9B,0x6FD,0x65FFA419},
    {0x1131198,0x9B,0xA6B4D468},{0x1131233,0x31,0x5FF00E48},
    {0x1129053,0x6F,0xF39D005B},{0x11614D0,0x68,0x62EE764B}
};
inline constexpr unsigned strides[]={80,64,260,260,260};
inline constexpr unsigned constants[]={0,2,10};
inline constexpr unsigned groups=16;
inline constexpr unsigned tileBytes=65536;
inline constexpr unsigned maxBytes=128*tileBytes;
inline constexpr unsigned side=128;
static_assert(side*side*4==tileBytes);

struct Span {
    unsigned src=0,bytes=0,dst=0,stride=0;
    bool operator==(const Span& b) const noexcept {
        return bytes==b.bytes && dst==b.dst && stride==b.stride;
    }
};
// A 128-texel-wide atlas has no horizontal tile swizzle in its linear
// representation. The 512-byte pitch also satisfies D3D12_TEXTURE_DATA_PITCH_ALIGNMENT.
struct Plan {
    Span cb[3]{},srv[5]{};
    unsigned used=0;
    unsigned Tiles() const noexcept {return (used+tileBytes-1)/tileBytes;}
    bool AddConstant(unsigned index,unsigned length,unsigned first,unsigned visible,unsigned wanted) noexcept;
    bool AddStructured(unsigned index,unsigned length,unsigned first,unsigned count,unsigned stride) noexcept;
};
struct Command {
    Program kind=Program::base;
    const void* program=nullptr;
    ID3D11ComputeShader* shader=nullptr;
    ID3D11UnorderedAccessView* target=nullptr;
    UINT x=0,y=0,z=0;
    bool (*allowed)(UINT64) noexcept=nullptr;
    UINT64 session=0;
    bool Current() const noexcept {return !allowed || allowed(session);}
    constexpr bool Covers(UINT width,UINT height) const noexcept {
        return unsigned(kind)<3 && width && height && width<=16384 && height<=16384 &&
               x==(width+15)/groups && y==(height+15)/groups && z==1;
    }
};
enum class Verdict : unsigned {none,exact,bounded,rejected};
constexpr const char* Name(Verdict v) noexcept {
    return v==Verdict::exact?"exact":v==Verdict::bounded?"bounded":v==Verdict::rejected?"rejected":"none";
}
constexpr bool Accepted(Verdict v) noexcept {return v==Verdict::exact || v==Verdict::bounded;}

// Linear RGB errors are measured in HDR units. The display proxy uses
// a Reinhard curve and sRGB transfer, expressed in 8-bit code levels.
struct Quality {
    UInt64 checked=0,missing=0,pixels=0,noticeable=0,alpha=0,nonfinite=0,leaks=0;
    unsigned largest=0,cluster=0;
    double peakAbs=0,peakRel=0,peakDisplay=0,rms=0,displayRms=0,bias=0,clusterPower=0;
};
struct Stats {
    Quality quality{};
    Verdict verdict=Verdict::none;
    unsigned w=0,h=0,texMask=0,sharedMask=0,cbMask=0,bufMask=0,copies11=0,copies12=0;
    unsigned packedBytes=0,tiles=0,cube=0,ambient=0,shadows=0;
    int slot=-1;
    unsigned format=0,type=0,stride=0;
    bool issued=false,original=false,approved=false,committed=false,reused=false;
    UInt64 compared=0,changed=0,different=0;
    const char* failure=nullptr;
    HRESULT hr=S_OK;
    constexpr bool Passed() const noexcept {
        return original && issued && w && h && compared==UInt64(w)*h*8 && quality.checked==UInt64(w)*h &&
               changed && changed<=quality.checked && !quality.missing && !quality.nonfinite && !quality.alpha &&
               !quality.leaks && !failure && hr==S_OK && Accepted(verdict) &&
               (different?verdict==Verdict::bounded:verdict==Verdict::exact);
    }
    constexpr bool Exact() const noexcept {return Passed() && verdict==Verdict::exact;}
};
// Streaming comparison. Exactly one row of RGBA16F from each source
// is required in ascending order. No row padding enters the statistics.
class Comparison final {
public:
    Comparison() noexcept;
    ~Comparison() noexcept;
    Comparison(const Comparison&)=delete;
    Comparison& operator=(const Comparison&)=delete;
    bool Begin(unsigned width,unsigned height) noexcept;
    bool Row(unsigned y,const void* before,const void* original,const void* candidate) noexcept;
    bool Finish(Stats&) const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
};
class Renderer final {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    // True means that exactly one result is visible to later passes.
    // A false return leaves the original destination untouched.
    bool Run(ID3D11DeviceContext*,const Command&,Stats&) noexcept;
    bool TryRetire(ID3D11DeviceContext* context) noexcept;
    void ReleaseShadow() noexcept;
    bool ReadShadow(const ShadowRequest&,UINT64 token,ID3D12Resource**) const noexcept;
    void Reset() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
};
}
namespace crew {
bool InstallNativeLighting12(bool enabled) noexcept;
void SetNativeLighting12Offline(bool value) noexcept;
void ResetNativeLighting12() noexcept;
}
