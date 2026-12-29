#pragma once
#include <d3d11.h>

namespace crew::lit12 {
struct Material;
struct Strip;
// Hand the terminal to the same ordered HDR renderer used for ribbons.
// No pointer survives the original synchronous indexed upload.
using Receiver=bool(*)(ID3D11DeviceContext*,const unsigned char*,const Strip&,const Material&,unsigned) noexcept;
using EarlyReceiver=bool(*)(unsigned char*,const Strip&,unsigned) noexcept;
void SetReceiver(Receiver callback,EarlyReceiver before) noexcept;
// Called after the UI adapter has established its single indexed receiver.
bool Install(bool publish) noexcept;
void Tag(ID3D11DeviceChild* shader,const void* bytes,SIZE_T length) noexcept;
bool Try(ID3D11DeviceContext* dc,UINT indices) noexcept;
}
