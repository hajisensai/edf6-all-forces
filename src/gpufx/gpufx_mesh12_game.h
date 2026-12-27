#pragma once
#include "gpufx_mesh12.h"

namespace crew::mesh12 {
// Dispatched by the existing game shader creation hooks.
void OnVertex(ID3D11VertexShader* vs,const void* data,SIZE_T length) noexcept;
void OnPixel(ID3D11PixelShader* ps,const void* data,SIZE_T length) noexcept;
void BeginView() noexcept;
bool Batching() noexcept;
// True when the entire depth block belongs to the joint dispatcher.
// Original DX11 calls still own any unselected or unsupported material.
bool BeforeSubmit(const void* commander,const void* object,int pass,bool queued,bool terrain) noexcept;
using MarkDepth=void(*)(std::size_t,unsigned) noexcept;
bool Terrain(ID3D11DeviceContext* dc,UINT count,int pass,const void* object,std::size_t event,MarkDepth mark) noexcept;
void EndRun() noexcept;
void Install(bool probe,bool mainDepth,bool shadowDepth) noexcept;
}
