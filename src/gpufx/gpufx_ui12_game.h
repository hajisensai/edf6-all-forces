#pragma once
#include <d3d11.h>

namespace crew::ui12 {
// Called by the existing two shader creation sites. No activation by
// default. Only debug builds with an explicit developer probe call Install.
void Tag(ID3D11DeviceChild* shader,const void* code,SIZE_T length) noexcept;
void Install() noexcept;
void RequestReset() noexcept;
}
