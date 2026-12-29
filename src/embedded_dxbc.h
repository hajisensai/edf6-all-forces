// DX11 bytecode is baked with exactly the same flags and simulation
// constants as the source path exercised by the WARP tests. Only immutable
// bytes cross device resets. Shader objects still belong to their device.
#pragma once
#include <cstddef>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace crew::dxbc {
constexpr UINT kFlags=D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3;
#ifdef EDF6_EMBED_DXBC
struct Code {
    const unsigned char* data=nullptr;
    std::size_t size=0;
    const Code* operator->() const noexcept {return this;}
    const void* GetBufferPointer() const noexcept {return data;}
    std::size_t GetBufferSize() const noexcept {return size;}
};
bool Get(const char* unit,const char* entry,const char* profile,Code& out) noexcept;
#else
using Code=Microsoft::WRL::ComPtr<ID3DBlob>;
#endif
} // namespace crew::dxbc
