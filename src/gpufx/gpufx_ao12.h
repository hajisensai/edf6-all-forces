// The six compute programs used by EDF.dll's 0x1177610. The original
// CPU code chooses the branch, projection, sampling radius and blur count.
#pragma once
#include "gpufx_shared12.h"
#include <array>
#include <memory>

namespace crew::ao12 {
enum class Kernel : unsigned {depth,alongX,alongY,blurX,blurY,clear,count};
enum class Texture : unsigned {depth,a,b,z,none};
enum class Constants : unsigned {clip,camera,settings,blur};
constexpr unsigned kCount=unsigned(Kernel::count);
constexpr unsigned kTextures=unsigned(Texture::none);
struct Program {unsigned rva,size,hash,offset;};
inline constexpr Program programs[kCount]={
    {0x1FEBAB0,0x608,0x1A1047EB,0x190},{0x1FE57E0,0x187C,0x347FF22B,0x8},
    {0x1FE7060,0x19E0,0x35133E54,0x28},{0x1FE8A40,0x1500,0x80517B36,0x98},
    {0x1FE9F40,0x150C,0x4D6360B1,0xB8},{0x1FEC0C0,0x298,0x814181D6,0x218}
};
struct Bindings {Texture src,dst;Constants cb;};
inline constexpr Bindings bindings[kCount]={
    {Texture::depth,Texture::z,Constants::clip},
    {Texture::z,Texture::a,Constants::camera},
    {Texture::z,Texture::b,Constants::camera}, // t2 also reads a
    {Texture::b,Texture::a,Constants::blur},
    {Texture::a,Texture::b,Constants::blur},
    {Texture::none,Texture::b,Constants::clip}
};
inline constexpr UINT sizes[]={16,48,48,16};
inline constexpr UINT offsets[]={0x1E8,0x40,0x68,0x118};
inline constexpr DXGI_FORMAT formats[]={DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R16G16_FLOAT,
                                          DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R32_FLOAT};
UINT Stamp(const void* data,UINT length) noexcept;
struct Groups {UINT x=0,y=0;};
struct Plan {
    Groups groups[kCount]{};
    UINT count=0;
    constexpr bool Clear() const noexcept {return groups[unsigned(Kernel::clear)].x!=0;}
    constexpr bool Writes(unsigned i) const noexcept {
        return i>0 && i<kTextures && (!Clear() || i==unsigned(Texture::b));
    }
    constexpr Kernel At(UINT i) const noexcept {
        return Clear()?Kernel::clear:i<3?Kernel(i):(i&1)?Kernel::blurX:Kernel::blurY;
    }
    bool Append(Kernel k,UINT x,UINT y,UINT z) noexcept;
    bool Valid(UINT w,UINT h,UINT sw,UINT sh) const noexcept;
};
struct Frame {
    Plan plan;
    const void* code[kCount]{};
    ID3D11ComputeShader* shaders[kCount]{};
    ID3D11Texture2D* textures[kTextures]{};
    ID3D11SamplerState* filter=nullptr;
    alignas(16) unsigned char data[4][48]{};
    UINT updated=0;
    void (*stock)(void*)=nullptr;
    void* argument=nullptr;
    bool (*allowed)(UINT64) noexcept=nullptr;
    UINT64 session=0;
    bool Current() const noexcept {return !allowed || allowed(session);}
    bool Update(Constants cb,const void* input,UINT size) noexcept;
};
struct Difference {
    struct Point {UINT x=0,y=0,lane=0,reference=0,candidate=0;};
    Point first{},peak{};
    UINT64 bytes=0,pixels=0,channels=0,special=0;
    UINT maxSteps=0;
    double maxAbsolute=0;
    void Inspect(UINT plane,UINT row,UINT width,const unsigned char* reference,
                 const unsigned char* candidate) noexcept;
};
constexpr UINT kTraceSteps=15;
struct Stats {
    UINT w=0,h=0,sw=0,sh=0,dispatches=0,copies11=0,copies12=0;
    UINT64 compared=0,different=0,changed[kTextures]{};
    Difference planes[kTextures],isolated[kTraceSteps],stock[kTextures];
    Difference table[2],immediate[2]; // private diagnosis for the two occlusion axes
    UINT axisTrials=0;
    UINT traced=0;
    bool checkedStock=false;
    const char* traceFailure=nullptr;
    HRESULT traceHR=S_OK;
    bool issued=false,original=false,approved=false,committed=false,reused=false;
    const char* failure=nullptr;
    HRESULT hr=S_OK;
    bool Exact(const Plan& p) const noexcept {
        return original && sw && sh && compared==UINT64(sw)*sh*(p.Clear()?4:12) &&
               changed[unsigned(Texture::b)] && !different && !failure;
    }
};
class Renderer final {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    // True means the output has already been published by the stock
    // proof or by a qualified DX12 batch. False never mutates the host.
    bool Run(ID3D11DeviceContext* context,const Frame& f,Stats& s) noexcept;
    bool TryRetire(ID3D11DeviceContext* context) noexcept;
    void Reset() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
};
}

namespace crew {
bool InstallNativeAO12(bool enabled) noexcept;
void SetNativeAO12Offline(bool offline) noexcept;
void ResetNativeAO12() noexcept;
}
