#include "occlusion_shader.h"
#include "../embedded_dxbc.h"
#include <d3d11.h>

namespace crew::scenedraw::occlusion {
namespace {
constexpr char kShaders[]=R"hlsl(
cbuffer Params:register(b0) {
    uint2 origin,extent;
    uint tile,wide,high,increasing;
}
Texture2D<float> depth:register(t0);
RWTexture2D<float> result:register(u0);
[numthreads(8,8,1)]
void reduce(uint3 id:SV_DispatchThreadID) {
    if(id.x>=wide || id.y>=high)return;
    uint2 first=id.xy*tile;
    uint2 limit=origin+min(first+tile,extent);
    first+=origin;
    float value=increasing ? 0.0 : 1.0;
    for(uint y=first.y;y<limit.y;++y)
        for(uint x=first.x;x<limit.x;++x) {
            float d=depth.Load(int3(x,y,0));
            if(!(d>=0 && d<=1))d=increasing ? 1.0 : 0.0;
            value=increasing ? max(value,d) : min(value,d);
        }
    result[id.xy]=value;
}
)hlsl";

bool Compile(const char* entry,const char* profile,dxbc::Code& out) noexcept {
#ifdef EDF6_EMBED_DXBC
    return dxbc::Get("scene_occlusion",entry,profile,out);
#else
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    return SUCCEEDED(D3DCompile(kShaders,sizeof(kShaders)-1,"scene_occlusion",nullptr,nullptr,
                                entry,profile,dxbc::kFlags,0,&out,&errors));
#endif
}
}

bool CreateShader(ID3D11Device* device,ID3D11ComputeShader** shader) noexcept {
    dxbc::Code code;
    return Compile("reduce","cs_5_0",code) &&
        SUCCEEDED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,shader));
}
}
