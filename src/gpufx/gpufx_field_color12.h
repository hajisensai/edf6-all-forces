#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>

// The field vertex shader is common to all Deferred variants. The actual
// pixel program, textures, samplers, structured buffers and colour masks
// belong to the draw. Never substitute another variant or a guessed bind.
namespace crew::fieldcolor {
struct Program {
    UINT signature=0,bytes=0,arrays=0,system=0,user=0,outputs=0;
};
bool VertexMatch(const void* data,SIZE_T length) noexcept;
bool DescribePixel(const void* data,SIZE_T length,Program& result) noexcept;
void OnVertex(ID3D11VertexShader* shader,const void* data,SIZE_T length) noexcept;
void OnPixel(ID3D11PixelShader* shader,const void* data,SIZE_T length) noexcept;
void Observe(ID3D11DeviceContext* dc,unsigned indices,const unsigned char* self) noexcept;
bool Tagged(ID3D11DeviceChild* shader,Program& program) noexcept;
bool ReadProgram(ID3D11DeviceChild* shader,void* data,UINT length) noexcept;
}
