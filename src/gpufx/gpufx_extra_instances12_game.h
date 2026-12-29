#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>

namespace crew::extra_instances12 {
bool Install(bool diagnostic,bool release=false) noexcept;
void TagShader(ID3D11DeviceChild* shader,const void* bytes,SIZE_T length) noexcept;
void TagLayout(ID3D11InputLayout* layout,const D3D11_INPUT_ELEMENT_DESC* input,UINT n) noexcept;
void BeginView() noexcept;
}
