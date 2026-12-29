#pragma once
#include "gpufx_mesh12.h"

namespace crew::continuous { struct ViewKey; }
namespace crew::field12 { enum class Submission; }
namespace crew::mesh12 {
// Independent of model draws, batching, performance probes and view hooks.
bool InstallLayoutsOnly() noexcept;
// Dispatched by the existing game shader creation hooks.
void OnVertex(ID3D11VertexShader* vs,const void* data,SIZE_T length) noexcept;
void OnPixel(ID3D11PixelShader* ps,const void* data,SIZE_T length) noexcept;
// Request from any thread. COM and retained material ownership are
// released on the original render thread after its fence retires.
void RequestReset() noexcept;
void BeginView() noexcept;
bool Batching() noexcept;
bool SelectView(const continuous::ViewKey& key) noexcept;
using Classifier=field12::Submission(*)(const unsigned char*) noexcept;
// True when the entire depth block belongs to the joint dispatcher.
// Original DX11 calls still own any unselected or unsupported material.
bool BeforeSubmit(const void* commander,const void* object,int pass,Classifier classify) noexcept;
using MarkDepth=void(*)(std::size_t,unsigned) noexcept;
bool Terrain(ID3D11DeviceContext* dc,UINT count,int pass,const void* object,std::size_t event,MarkDepth mark) noexcept;
void EndRun() noexcept;
// Borrow the existing opaque submission and pass-end dispatchers. The
// opt-in multi-model path cannot span callbacks without both boundaries.
void OpaqueEndInstalled() noexcept;
void BeforeOpaque(const void* system,const void* object,int pass,bool thermalOverride) noexcept;
void EndOpaque() noexcept;
bool Install(bool probe,bool mainDepth,bool shadowDepth,bool allowDense,bool release=false) noexcept;
}
