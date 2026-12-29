#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>

namespace crew::instance12 {
// Called only by the existing verified shader/layout creation sites.
// Disabled unless the explicit offline map-instance trial is installed.
void TagShader(ID3D11DeviceChild* shader,const void* data,SIZE_T length) noexcept;
void TagLayout(ID3D11InputLayout* layout,const D3D11_INPUT_ELEMENT_DESC* elements,UINT count) noexcept;
bool Install(bool diagnostic) noexcept;
void BeginView() noexcept;
} // namespace crew::instance12
