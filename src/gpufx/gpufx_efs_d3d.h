#pragma once
#include "../render_transfer11.h"
#include <cstddef>
#include <d3d11.h>

namespace crew::gpufx::efspool {
struct Native {
    const void* vt;
    void* resource;
    unsigned char* ctrl;
    void* renderer;
    void* alias;
};
static_assert(sizeof(Native)==0x28 && offsetof(Native,ctrl)==0x10);
// Draw sites bind a copy of the wrapper (0x15E646), which increments
// the strong count at +8. Keep that same ownership for the pool and
// every temporary. Drop calls the original destructor on eviction.
inline void Copy(Native& dest,const Native& src) noexcept {
    InterlockedIncrement(reinterpret_cast<volatile LONG*>(src.ctrl+8));
    dest=src;
}

inline bool MatchesBuffer(ID3D11Buffer* buffer,unsigned stride,unsigned count) noexcept {
    D3D11_BUFFER_DESC d{};
    buffer->GetDesc(&d);
    return d.ByteWidth==stride*count && d.StructureByteStride==stride && d.Usage==D3D11_USAGE_DEFAULT &&
           (d.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) && (d.BindFlags&D3D11_BIND_SHADER_RESOURCE);
}
inline void Upload(ID3D11DeviceContext* dc,ID3D11Buffer* buffer,Native& out,const Native& held,const void* data) noexcept {
    crew::coverage::Host11(crew::coverage::HostStage::material,dc).UpdateSubresource(buffer,0,nullptr,data,0,0);
    Copy(out,held);
}
} // namespace crew::gpufx::efspool
