#pragma once
#include "gpufx_mesh12.h"

namespace crew::mesh12 {
// Dispatched by the existing game shader creation hooks.
void OnVertex(ID3D11VertexShader* vs,const void* data,SIZE_T length) noexcept;
void OnPixel(ID3D11PixelShader* ps,const void* data,SIZE_T length) noexcept;
void BeginView() noexcept;
void Install(bool probe,bool mainDepth,bool shadowDepth) noexcept;
}
