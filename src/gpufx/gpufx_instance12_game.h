#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>

namespace crew::instance12 {
// Called only by the existing verified shader/layout creation sites.
// The explicit offline renderer and the diagnostic observer share the same terminal.
void TagShader(ID3D11DeviceChild* shader,const void* data,SIZE_T length) noexcept;
void TagLayout(ID3D11InputLayout* layout,const D3D11_INPUT_ELEMENT_DESC* elements,UINT count) noexcept;
bool Install(bool diagnostic,bool release=false) noexcept;
void BeginView() noexcept;
} // namespace crew::instance12
