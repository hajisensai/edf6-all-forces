#include "gpufx_field_color12.h"
#include "../plugin_log.h"
#include <d3d11_1.h>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>

namespace crew::fieldcolor {
namespace {
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
constexpr GUID kCode={0x8b63ea5b,0x6d8e,0x45b0,{0x89,0xc1,0xd0,0xa1,0xbe,0x6f,0xbc,0x71}};
constexpr GUID kMetadata={0xf679341c,0xcdc7,0x47ca,{0xa8,0xdf,0x59,0x18,0x89,0x22,0x89,0xb6}};
UINT Signature(const void* data,SIZE_T length) noexcept {
    UINT hash=2166136261u;
    const auto* bytes=static_cast<const Byte*>(data);
    for(SIZE_T i=0;i<length;++i)hash=(hash^bytes[i])*16777619u;
    return hash;
}
void Tag(ID3D11DeviceChild* shader,const void* bytes,const Program& p) noexcept {
    if(SUCCEEDED(shader->SetPrivateData(kCode,p.bytes,bytes)))
        shader->SetPrivateData(kMetadata,sizeof(p),&p);
}
UINT Width(ID3D11Buffer* b) noexcept {
    D3D11_BUFFER_DESC d{};
    if(b)b->GetDesc(&d);
    return d.ByteWidth;
}
}
bool VertexMatch(const void* data,SIZE_T length) noexcept {
    return data && length==3748 && Signature(data,length)==0x7B0F7384;
}
bool DescribePixel(const void* data,SIZE_T length,Program& result) noexcept {
    result={};
    if(!data || length<2048 || length>256*1024 || std::memcmp(data,"DXBC",4))return false;
    // Avoid reflecting the rest of the game's shader cache.
    constexpr char label[]="g_material_id_list";
    const auto* bytes=static_cast<const char*>(data);
    const auto* end=bytes+2048;
    if(std::search(bytes,end,label,label+sizeof(label))==end)return false;
    ComPtr<ID3D11ShaderReflection> r;
    if(FAILED(D3DReflect(data,length,IID_PPV_ARGS(&r))))return false;
    D3D11_SHADER_DESC d{};
    if(FAILED(r->GetDesc(&d)) || d.Version!=0x50 || d.InputParameters!=5 ||
       d.OutputParameters!=5 || (d.BoundResources!=9 && d.BoundResources!=10))return false;
    const auto arrays=d.BoundResources-8;
    const auto at=[&](const char* name,D3D_SHADER_INPUT_TYPE type,UINT index) {
        D3D11_SHADER_INPUT_BIND_DESC desc{};
        return SUCCEEDED(r->GetResourceBindingDescByName(name,&desc)) && desc.Type==type &&
               desc.BindPoint==index && desc.BindCount==1 &&
               (type!=D3D_SIT_TEXTURE || desc.Dimension==D3D_SRV_DIMENSION_TEXTURE2DARRAY);
    };
    if(!at("xgl_system",D3D_SIT_CBUFFER,0) || !at("xgl_user_param",D3D_SIT_CBUFFER,2) ||
       !at("g_color_array_sampler",D3D_SIT_SAMPLER,0) || !at("g_N_array_sampler",D3D_SIT_SAMPLER,1) ||
       !at("g_color_array",D3D_SIT_TEXTURE,0) || (arrays==2 && !at("g_N_array",D3D_SIT_TEXTURE,1)) ||
       !at("g_mass",D3D_SIT_STRUCTURED,arrays) || !at("g_material_id_list",D3D_SIT_STRUCTURED,arrays+1) ||
       !at("g_materials",D3D_SIT_STRUCTURED,arrays+2) || !at("g_orientations",D3D_SIT_STRUCTURED,arrays+3))return false;
    for(UINT i=0;i<d.OutputParameters;++i) {
        D3D11_SIGNATURE_PARAMETER_DESC out{};
        if(FAILED(r->GetOutputParameterDesc(i,&out)) || out.SystemValueType!=D3D_NAME_TARGET ||
           out.Register!=i || out.Mask!=15 || out.ComponentType!=D3D_REGISTER_COMPONENT_FLOAT32)return false;
    }
    D3D11_SHADER_BUFFER_DESC sys{},user{};
    if(FAILED(r->GetConstantBufferByName("xgl_system")->GetDesc(&sys)) ||
       FAILED(r->GetConstantBufferByName("xgl_user_param")->GetDesc(&user)))return false;
    result={Signature(data,length),UINT(length),arrays,sys.Size,user.Size,d.OutputParameters};
    return true;
}
void OnVertex(ID3D11VertexShader* shader,const void* data,SIZE_T length) noexcept {
    if(shader && VertexMatch(data,length))Tag(shader,data,{0x7B0F7384,UINT(length),0,608,0,0});
}
void OnPixel(ID3D11PixelShader* shader,const void* data,SIZE_T length) noexcept {
    Program p{};
    if(shader && DescribePixel(data,length,p))Tag(shader,data,p);
}
bool Tagged(ID3D11DeviceChild* shader,Program& program) noexcept {
    UINT size=sizeof(program);
    return shader && SUCCEEDED(shader->GetPrivateData(kMetadata,&size,&program)) && size==sizeof(program);
}
bool ReadProgram(ID3D11DeviceChild* shader,void* data,UINT length) noexcept {
    UINT size=length;
    return shader && data && SUCCEEDED(shader->GetPrivateData(kCode,&size,data)) && size==length;
}

void Observe(ID3D11DeviceContext* dc,unsigned indices,const unsigned char* self) noexcept {
    if(!dc || !self || !indices)return;
    static thread_local unsigned samples=0;
    if(++samples>8 && (samples&4095))return;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    dc->VSGetShader(&vs,nullptr,nullptr);
    dc->PSGetShader(&ps,nullptr,nullptr);
    Program vertex{},pixel{};
    Tagged(vs.Get(),vertex);Tagged(ps.Get(),pixel);
    static thread_local UINT seen[12]{},entries=0;
    for(UINT i=0;i<entries;++i)if(seen[i]==pixel.signature)return;
    if(entries>=12)return;
    seen[entries++]=pixel.signature;
    ComPtr<ID3D11Buffer> camera,world,system,user;
    dc->VSGetConstantBuffers(0,1,&camera);dc->VSGetConstantBuffers(1,1,&world);
    dc->PSGetConstantBuffers(0,1,&system);dc->PSGetConstantBuffers(2,1,&user);
    ComPtr<ID3D11BlendState> blend;
    FLOAT factors[4]{};
    UINT sampleMask=0;
    dc->OMGetBlendState(&blend,factors,&sampleMask);
    D3D11_BLEND_DESC b{};
    b.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    if(blend)blend->GetDesc(&b);
    unsigned enabled=0,writes=0,logic=0;
    ComPtr<ID3D11BlendState1> ext;
    D3D11_BLEND_DESC1 b1{};
    if(blend && SUCCEEDED(blend.As(&ext)))ext->GetDesc1(&b1);
    ID3D11RenderTargetView* rt[8]{};
    ComPtr<ID3D11DepthStencilView> depth;
    dc->OMGetRenderTargets(8,rt,&depth);
    UINT formats[8]{},samplesPerPixel=0,quality=0;
    for(UINT i=0;i<8;++i)if(rt[i]) {
        D3D11_RENDER_TARGET_VIEW_DESC v{};
        rt[i]->GetDesc(&v);
        formats[i]=UINT(v.Format);
        if(!i) {
            ComPtr<ID3D11Resource> r;ComPtr<ID3D11Texture2D> texture;
            rt[i]->GetResource(&r);
            if(r && SUCCEEDED(r.As(&texture))) {
                D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
                samplesPerPixel=d.SampleDesc.Count;quality=d.SampleDesc.Quality;
            }
        }
        const auto slot=b.IndependentBlendEnable ? i : 0;
        const auto& state=b.RenderTarget[slot];
        if(state.BlendEnable)enabled|=1u<<i;
        if(b1.RenderTarget[slot].LogicOpEnable)logic|=1u<<i;
        writes|=UINT(state.RenderTargetWriteMask)<<(4*i);
        rt[i]->Release();
    }
    D3D11_DEPTH_STENCIL_VIEW_DESC dsv{};
    if(depth)depth->GetDesc(&dsv);
    UINT ref=0;
    ComPtr<ID3D11DepthStencilState> depthState;
    dc->OMGetDepthStencilState(&depthState,&ref);
    D3D11_DEPTH_STENCIL_DESC z{};
    z.DepthEnable=TRUE;z.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;z.DepthFunc=D3D11_COMPARISON_LESS;
    if(depthState)depthState->GetDesc(&z);
    Log("FIELDCOLOR12 indices=%u vs=%08X ps=%08X/%u outputs=%u arrays=%u cb=%u/%u/%u/%u sameB0=%d reflected=%u/%u",
        indices,vertex.signature,pixel.signature,pixel.bytes,pixel.outputs,pixel.arrays,
        Width(camera.Get()),Width(world.Get()),Width(system.Get()),Width(user.Get()),camera.Get()==system.Get(),
        pixel.system,pixel.user);
    Log("FIELDCOLOR12 rtv=%u/%u/%u/%u/%u/%u/%u/%u dsv=%u flags=%u z=%d/%u/%u stencil=%d/%u "
        "samples=%u/%u mask=%08X alpha=%d independent=%d blend=%02X logic=%02X writes=%08X",
        formats[0],formats[1],formats[2],formats[3],formats[4],formats[5],formats[6],formats[7],
        UINT(dsv.Format),dsv.Flags,z.DepthEnable,UINT(z.DepthWriteMask),UINT(z.DepthFunc),z.StencilEnable,ref,
        samplesPerPixel,quality,sampleMask,b.AlphaToCoverageEnable,b.IndependentBlendEnable,enabled,logic,writes);
    for(UINT i=0;i<6;++i) {
        ComPtr<ID3D11ShaderResourceView> srv;
        dc->PSGetShaderResources(i,1,&srv);
        if(!srv){Log("FIELDCOLOR12 t%u empty",i);continue;}
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};srv->GetDesc(&view);
        ComPtr<ID3D11Resource> res; srv->GetResource(&res);
        ComPtr<ID3D11Texture2D> t;
        ComPtr<ID3D11Buffer> buffer;
        if(res && SUCCEEDED(res.As(&t))) {
            D3D11_TEXTURE2D_DESC tex{};t->GetDesc(&tex);
            const auto& slice=view.Texture2DArray;
            Log("FIELDCOLOR12 t%u texture=%u/%u dim=%u %ux%u slices=%u mips=%u srv=%u/%u/%u/%u",
                i,UINT(tex.Format),UINT(view.Format),UINT(view.ViewDimension),tex.Width,tex.Height,tex.ArraySize,tex.MipLevels,
                slice.FirstArraySlice,slice.ArraySize,slice.MostDetailedMip,slice.MipLevels);
        } else if(res && SUCCEEDED(res.As(&buffer))) {
            D3D11_BUFFER_DESC desc{};buffer->GetDesc(&desc);
            Log("FIELDCOLOR12 t%u buffer=%u stride=%u view=%u/%u fmt=%u type=%u",i,desc.ByteWidth,desc.StructureByteStride,
                view.Buffer.FirstElement,view.Buffer.NumElements,UINT(view.Format),UINT(view.ViewDimension));
        }
    }
    for(UINT i=0;i<2;++i) {
        ComPtr<ID3D11SamplerState> sampler;
        dc->PSGetSamplers(i,1,&sampler);
        D3D11_SAMPLER_DESC d{};
        if(sampler)sampler->GetDesc(&d);
        Log("FIELDCOLOR12 s%u bound=%d filter=%u uvw=%u/%u/%u anisotropy=%u cmp=%u bias=%g lod=%g/%g",i,
            sampler.Get()!=nullptr,UINT(d.Filter),UINT(d.AddressU),UINT(d.AddressV),UINT(d.AddressW),
            d.MaxAnisotropy,UINT(d.ComparisonFunc),double(d.MipLODBias),double(d.MinLOD),double(d.MaxLOD));
    }
}
} // namespace crew::fieldcolor
