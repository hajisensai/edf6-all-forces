#pragma once
#include "gpufx_shared12.h"
#include <memory>

namespace crew::decal12 {
struct Program {UINT size,hash;};
inline constexpr Program stock{0x1010,0x3E002B37},projected{4152,0xE10C9151};
inline constexpr UINT site=0x2D338B,constantBytes=176;
inline constexpr DXGI_FORMAT outputs[]={DXGI_FORMAT_R16G16B16A16_FLOAT,
                                        DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R32_FLOAT};
bool Matches(const void* bytes,Program expected) noexcept;
struct Command {
    const void* program=nullptr;
    UINT length=0;
    ID3D11ComputeShader* shader=nullptr;
    ID3D11Buffer* constants=nullptr;
    ID3D11ShaderResourceView* source[3]{};
    ID3D11UnorderedAccessView* target[3]{};
    unsigned char data[constantBytes]{};
    UINT x=0,y=0,z=0;
    bool (*allowed)(UINT64) noexcept=nullptr;
    UINT64 session=0;
    bool Current() const noexcept {return !allowed || allowed(session);}
    bool Extent(UINT& w,UINT& h) const noexcept;
};
struct Stats {
    UINT w=0,h=0,activeW=0,activeH=0,formats[3]{},direct=0,copies11=0,copies12=0;
    UINT64 resident=0,compared=0,changed[3]{},different[3]{};
    UINT plane=0,firstX=0,firstY=0,lane=0,reference=0,candidate=0;
    bool original=false,executed=false,committed=false,approved=false,reused=false;
    HRESULT hr=S_OK;
    const char* failure=nullptr;
    UINT64 Differences()const noexcept {return different[0]+different[1]+different[2];}
    bool Exact() const noexcept {
        return w && h && compared==UINT64(w)*h*20 && original && executed && !failure &&
               !Differences() && (changed[0] || changed[1] || changed[2]);
    }
};
class Renderer {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    bool Run(ID3D11DeviceContext* dc,const Command& c,Stats& s) noexcept;
    void Reset() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
    UINT attempts_=0;
};
}
namespace crew {
bool InstallNativeDecal12(bool enabled) noexcept;
void SetNativeDecal12Offline(bool offline) noexcept;
void ResetNativeDecal12() noexcept;
}
