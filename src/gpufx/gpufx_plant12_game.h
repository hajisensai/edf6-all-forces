#pragma once
#include "gpufx_wind_texture.h"

// The callback is synchronous and valid only between binding and restoring
// the original geometry shader. Returning false always draws on D3D11.
namespace crew::plant12 {
namespace wt=gpufx::windtexture;
enum class Kind : unsigned {grass,leaf,billboard};
inline constexpr UINT sites[]{0x15EC6D,0x15EF57,0x15F227};
struct Request {
    ID3D11DeviceContext* context;
    UINT indices,first;
    INT base;
    UINT pass;
    ID3D11GeometryShader* geometry;
    ID3DBlob* code;
    ID3D11Buffer* constants;
    const wt::Parameters& parameters;
    const wt::Binding* binding;
    float time;
    UINT64 frame;
};
struct Receiver {
    Kind kind;
    bool (*take)(Kind,const Request&) noexcept;
    bool handled=false;
};
bool Take(Kind kind,const Request& draw) noexcept;
bool Installed() noexcept;
void Tag(ID3D11DeviceChild* shader,const void* bytes,SIZE_T size) noexcept;
}
namespace crew {
bool InstallNativePlant12(bool enabled) noexcept;
void SetNativePlant12Offline(bool value) noexcept;
void ResetNativePlant12() noexcept;
}
