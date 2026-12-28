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
// Read-only lease for the sorted draw loop immediately following this
// compute invocation on the same immediate context. A second invocation
// always revokes it, even when the new command falls back to D3D11.
class Surfaces {
    friend class Renderer;
    using Texture=Microsoft::WRL::ComPtr<ID3D11Texture2D>;
    Texture original_[3],transfer_[3];
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    UINT64 generation_=0,session_=0;
    bool (*active_)(UINT64) noexcept=nullptr;
    void Clear() noexcept {
        ++generation_;
        if(!context_)return;
        context_.Reset();device_.Reset();
        for(UINT i=0;i<3;++i){original_[i].Reset();transfer_[i].Reset();}
        active_=nullptr;session_=0;
    }
public:
    Surfaces() noexcept=default;
    Surfaces(const Surfaces&)=delete;
    Surfaces& operator=(const Surfaces&)=delete;
    UINT64 Generation(ID3D11DeviceContext* c) const noexcept {
        return c && context_.Get()==c && (!active_ || active_(session_))?generation_:0;
    }
    // The queue of the consumer must wait on a producer signal from
    // this D3D11 context. Its earlier Wait(done11) precedes publication.
    bool Borrow(ID3D11DeviceContext* c,UINT64 generation,UINT role,ID3D11Texture2D* source,
                ID3D12Device* device,ID3D12Resource** output) const noexcept {
        if(!output)return false;
        *output=nullptr;
        return generation && Generation(c)==generation && role<3 && source && original_[role].Get()==source &&
               device && device_.Get()==device && post12::BorrowShared(transfer_[role].Get(),device,output);
    }
};
class Renderer {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    bool Run(ID3D11DeviceContext* dc,const Command& c,Stats& s,bool publish=false) noexcept;
    const Surfaces& Published() const noexcept {return surfaces_;}
    void Revoke() noexcept {surfaces_.Clear();}
    bool TryRetire(ID3D11DeviceContext* context) noexcept;
    void Reset() noexcept;
private:
    struct Impl;
    Surfaces surfaces_;
    std::unique_ptr<Impl> state_;
    UINT attempts_=0;
};
void EnableMarks() noexcept;
const Surfaces& ActiveSurfaces() noexcept;
void ReleaseSurfaces() noexcept;
}
namespace crew {
bool InstallNativeDecal12(bool enabled) noexcept;
void SetNativeDecal12Offline(bool offline) noexcept;
void ResetNativeDecal12() noexcept;
}
