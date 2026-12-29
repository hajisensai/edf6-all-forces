#pragma once
#include <d3d11.h>

namespace crew::lit12 {
// Called after the UI adapter has established its single indexed receiver.
bool Install(bool publish) noexcept;
void Tag(ID3D11DeviceChild* shader,const void* bytes,SIZE_T length) noexcept;
bool Try(ID3D11DeviceContext* dc,UINT indices) noexcept;
}
