#pragma once
#include <d3d11.h>

namespace crew::ui12 {
// Release activation is explicit and stays dormant until an offline
// session is confirmed. Shader identities may be registered before that.
void Tag(ID3D11DeviceChild* shader,const void* code,SIZE_T length) noexcept;
void Install(bool release=false) noexcept;
void SetOffline(bool offline) noexcept;
void RequestReset() noexcept;
}
