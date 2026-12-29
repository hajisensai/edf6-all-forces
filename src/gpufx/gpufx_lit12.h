#pragma once
#include "gpufx_shared12.h"
#include <cstdint>

namespace crew::lit12 {
inline constexpr UINT producer=0x1155525,site=0x113EDF6,layout=0x1AA64D8;
struct Program {UINT rva,size,hash;};
struct Material {Program vs,ps;bool vertexLights;};
inline constexpr Material profiles[]{
    {{0x1AA3D90,5136,0xF8CBDAA7},{0x1AA0230,9864,0xD9E17E65},false},
    {{0x1AB9070,13096,0x912F6E2D},{0x1AB8170,2040,0xA81E28DE},true}
};
struct Vertex {float position[3],color[4],normal[3],parameters[3];};
static_assert(sizeof(Vertex)==52 && offsetof(Vertex,color)==12 && offsetof(Vertex,normal)==28 &&
              offsetof(Vertex,parameters)==40);
struct Strip {
    const Vertex* vertices=nullptr;
    const UINT16* indices=nullptr;
    UINT count=0,elements=0;
    bool Valid() const noexcept;
};
bool Layout(const void* table,std::uintptr_t imageBase) noexcept;
const Program* Identify(const void* data,SIZE_T bytes) noexcept;
const Material* Pair(UINT vertex,UINT pixel) noexcept;
void Remember(ID3D11DeviceChild* shader,const void* data,SIZE_T length) noexcept;
UINT Shader(ID3D11DeviceChild* shader) noexcept;
}
