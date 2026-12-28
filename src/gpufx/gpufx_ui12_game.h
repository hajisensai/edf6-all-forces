#pragma once
#include <d3d11.h>

namespace crew::ui12 {
// Release activation is explicit and stays dormant until an offline
// session is confirmed. Shader identities may be registered before that.
void Tag(ID3D11DeviceChild* shader,const void* code,SIZE_T length) noexcept;
void Install(bool release=false) noexcept;
void SetOffline(bool offline) noexcept;
// Optional development scope. Every retained draw is drained before a
// subsequent unsupported command or return to the surrounding stock pass.
bool NeedsHudSource() noexcept;
void BeginHud(const void* native) noexcept;
void EndHud() noexcept;
void RequestReset() noexcept;
}
