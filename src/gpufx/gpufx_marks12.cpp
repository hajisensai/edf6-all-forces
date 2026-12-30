#include "../render_transfer11.h"
#include "gpufx_marks12.h"
#include "gpufx_retire12.h"
#include <algorithm>
#include <new>
#include <vector>
#include <cstring>

namespace crew::marks12 {
using Microsoft::WRL::ComPtr;
namespace {
constexpr GUID marker{0x55d0a290,0x9335,0x4c19,{0x9c,0xd4,0x33,0x95,0x0f,0x63,0xc9,0x41}};
constexpr GUID code{0xec7bfd2d,0x9776,0x481c,{0x90,0x3f,0x25,0xcc,0x00,0x5c,0x60,0x54}};
UINT Width(ID3D11Buffer* source) noexcept {
    if(!source)return 0;
    D3D11_BUFFER_DESC d{};source->GetDesc(&d);return d.ByteWidth;
}
}
const Program* Identify(const void* bytes,SIZE_T length) noexcept {
    if(!bytes)return nullptr;
    bool likely=false;
    for(const auto& m:materials)if(m.vs.size==length || m.ps.size==length){likely=true;break;}
    if(!likely || std::memcmp(bytes,"DXBC",4))return nullptr;
    UINT hash=2166136261u;
    for(UINT i=0;i<length;++i)hash=(hash^static_cast<const BYTE*>(bytes)[i])*16777619u;
    for(const auto& m:materials) {
        if(m.vs.size==length && m.vs.hash==hash)return &m.vs;
        if(m.ps.size==length && m.ps.hash==hash)return &m.ps;
    }
    return nullptr;
}
const Material* Match(UINT vertex,UINT pixel) noexcept {
    for(const auto& m:materials)if(m.vs.hash==vertex && m.ps.hash==pixel)return &m;
    return nullptr;
}
void Remember(ID3D11DeviceChild* shader,const void* bytes,SIZE_T length) noexcept {
    const auto* program=Identify(bytes,length);
    if(shader && program && SUCCEEDED(shader->SetPrivateData(code,UINT(length),bytes)))
        shader->SetPrivateData(marker,sizeof(UINT),&program->hash);
}
UINT Shader(ID3D11DeviceChild* shader) noexcept {
    UINT result=0,bytes=sizeof(result);
    return shader && SUCCEEDED(shader->GetPrivateData(marker,&bytes,&result)) && bytes==sizeof(result)?result:0;
}
void Surface::Read(ID3D11View* view,DXGI_FORMAT fmt) noexcept {
    if(!view)return;
    format=fmt;
    ComPtr<ID3D11Resource> source;view->GetResource(&source);
    if(!source)return;
    ComPtr<ID3D11Texture2D> texture;
    if(SUCCEEDED(source.As(&texture))) {
        D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
        resource=desc.Format;w=desc.Width;h=desc.Height;count=desc.ArraySize;mips=desc.MipLevels;
        ComPtr<ID3D12Resource> alias;UINT size=sizeof(ID3D12Resource*);
        shared=SUCCEEDED(texture->GetPrivateData(post12::kSharedTexture,&size,alias.GetAddressOf())) && alias;
        return;
    }
    ComPtr<ID3D11Buffer> buffer;
    if(SUCCEEDED(source.As(&buffer))) {
        D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);w=d.ByteWidth;h=d.StructureByteStride;
    }
}
const Material* Survey::Observe(ID3D11DeviceContext* c) noexcept {
    *this=Survey{};
    if(!c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return nullptr;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;ComPtr<ID3D11GeometryShader> gs;
    c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);c->GSGetShader(&gs,nullptr,nullptr);
    vertex=Shader(vs.Get());pixel=Shader(ps.Get());geometry=gs.Get()!=nullptr;
    ComPtr<ID3D11Predicate> pred;BOOL value=FALSE;c->GetPredication(&pred,&value);predicate=pred.Get()!=nullptr;
    ComPtr<ID3D11Buffer> inputBuffer,index;
    DXGI_FORMAT format{};D3D11_PRIMITIVE_TOPOLOGY primitive{};c->IAGetPrimitiveTopology(&primitive);
    c->IAGetVertexBuffers(0,1,&inputBuffer,&stride,&offset);c->IAGetIndexBuffer(&index,&format,&indexOffset);
    vb=Width(inputBuffer.Get());ib=Width(index.Get());indexFormat=format;topology=primitive;
    for(UINT i=0;i<4;++i) {
        ComPtr<ID3D11Buffer> cb;
        if(i<2)c->VSGetConstantBuffers(i,1,&cb);
        else c->PSGetConstantBuffers(i==2?0:2,1,&cb);
        constants[i]=Width(cb.Get());
        ComPtr<ID3D11SamplerState> filter;c->PSGetSamplers(i,1,&filter);
        if(filter) {
            D3D11_SAMPLER_DESC d{};filter->GetDesc(&d);filters[i]=d.Filter;
            address[i]=d.AddressU | (d.AddressV<<4) | (d.AddressW<<8);
        }
    }
    for(UINT i=0;i<6;++i) {
        ComPtr<ID3D11ShaderResourceView> view;c->PSGetShaderResources(i,1,&view);
        if(view) {
            D3D11_SHADER_RESOURCE_VIEW_DESC d{};view->GetDesc(&d);usage[i]=d.ViewDimension;
            input[i].Read(view.Get(),d.Format);
        }
    }
    ID3D11RenderTargetView* targets[8]{};ComPtr<ID3D11DepthStencilView> dsv;
    c->OMGetRenderTargets(8,targets,&dsv);
    ComPtr<ID3D11BlendState> state;FLOAT factor[4]{};c->OMGetBlendState(&state,factor,&mask);
    D3D11_BLEND_DESC mixes=CD3D11_BLEND_DESC(D3D11_DEFAULT);if(state)state->GetDesc(&mixes);
    for(UINT i=0;i<8;++i)if(targets[i]) {
        D3D11_RENDER_TARGET_VIEW_DESC v{};targets[i]->GetDesc(&v);
        out[i].Read(targets[i],v.Format);targets[i]->Release();
        if(out[i].shared)shared|=1u<<i;
        const auto& a=mixes.RenderTarget[mixes.IndependentBlendEnable?i:0];
        blend[i]=(a.RenderTargetWriteMask<<24)|(a.BlendEnable<<20)|(a.SrcBlend<<12)|(a.DestBlend<<4)|a.BlendOp;
    }
    if(dsv) {
        D3D11_DEPTH_STENCIL_VIEW_DESC v{};dsv->GetDesc(&v);depthFlags=v.Flags;depth.Read(dsv.Get(),v.Format);
    }
    ComPtr<ID3D11DepthStencilState> test;UINT ref=0;c->OMGetDepthStencilState(&test,&ref);
    D3D11_DEPTH_STENCIL_DESC ds=CD3D11_DEPTH_STENCIL_DESC(D3D11_DEFAULT);if(test)test->GetDesc(&ds);
    z=ds.DepthEnable;write=ds.DepthWriteMask;compare=ds.DepthFunc;stencil=ds.StencilEnable;
    ComPtr<ID3D11RasterizerState> raster;c->RSGetState(&raster);
    D3D11_RASTERIZER_DESC rs=CD3D11_RASTERIZER_DESC(D3D11_DEFAULT);if(raster)raster->GetDesc(&rs);
    cull=rs.CullMode;clip=rs.DepthClipEnable;scissor=rs.ScissorEnable;
    c->RSGetViewports(&viewports,nullptr);if(viewports==1)c->RSGetViewports(&viewports,&vp);
    return Match(vertex,pixel);
}
#include "gpufx_marks12_native.inc"
}
