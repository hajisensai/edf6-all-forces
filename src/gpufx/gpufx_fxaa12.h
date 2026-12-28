#pragma once
#include "gpufx_ui12.h"

namespace crew::fxaa12 {
struct Location {UINT rva,bytes,hash;};
inline constexpr Location programs[]={{0x1FEC360,0x25C,0x5AB794EB},{0x1FEC5C0,0x2830,0x84836C8B}};
bool Verified(const void* bytes,const Location& location) noexcept;
bool Quartet(const ui12::IndexedQuad& quad) noexcept;
struct Draw {
    ui12::Pair program{};
    ID3D11VertexShader* vs=nullptr;
    ID3D11PixelShader* ps=nullptr;
    ID3D11InputLayout* layout=nullptr;
    ID3D11Buffer* vb=nullptr;
    ID3D11Buffer* ib=nullptr;
    ID3D11ShaderResourceView* source=nullptr;
    ID3D11RenderTargetView* destination=nullptr;
    ID3D11SamplerState* sampler=nullptr;
    UINT count=0,start=0;
    INT base=0;
    bool (*allowed)(UINT64) noexcept=nullptr;
    UINT64 session=0;
};
class Renderer {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    bool Run(ID3D11DeviceContext* dc,const Draw& draw,ui12::Evidence& e) noexcept;
    bool TryRetire(ID3D11DeviceContext* context) noexcept;
    void Reset() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
};
}
namespace crew {
bool InstallNativeFXAA12(bool enabled) noexcept;
void SetNativeFXAA12Offline(bool value) noexcept;
void ResetNativeFXAA12() noexcept;
}
