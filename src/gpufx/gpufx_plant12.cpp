#include "gpufx_plant12.h"
#include "../wind_grid.h"
#include <cstring>

namespace crew::plant12 {
using Microsoft::WRL::ComPtr;
namespace {
constexpr GUID marker{0xf4d471a1,0xf5b0,0x4b66,{0x9c,0x9e,0x54,0x1b,0x2c,0x62,0x79,0x28}};
UINT Width(ID3D11Buffer* buffer) noexcept {
    if(!buffer)return 0;
    D3D11_BUFFER_DESC b{};buffer->GetDesc(&b);return b.ByteWidth;
}
}
const Program* Identify(const void* data,SIZE_T bytes) noexcept {
    if(!data)return nullptr;
    bool candidate=false;
    for(const auto& p:programs)if(p.size==bytes){candidate=true;break;}
    if(!candidate || std::memcmp(data,"DXBC",4))return nullptr;
    UINT hash=2166136261u;
    for(UINT i=0;i<bytes;++i)hash=(hash^static_cast<const BYTE*>(data)[i])*16777619u;
    for(const auto& p:programs)if(p.size==bytes && p.hash==hash)return &p;
    return nullptr;
}
bool Pair(Kind kind,UINT pass,UINT vs,UINT ps) noexcept {
    if(pass>2 || unsigned(kind)>2)return false;
    if(kind==Kind::grass) {
        return vs==programs[pass==1?14:13].hash && ps==programs[10+pass].hash;
    }
    // Wind is not bound to the canopy's forward path. Its vertex code
    // does not supply the FOG_FADE value required by the pixel shader.
    if(pass==1 || vs!=programs[kind==Kind::leaf?3:8].hash)return false;
    if(pass==2)return ps==programs[2].hash;
    // Matte foliage can select the billboard's original deferred PS.
    return ps==programs[6].hash || (kind==Kind::leaf && ps==programs[0].hash);
}
void Remember(ID3D11DeviceChild* shader,const void* bytes,SIZE_T size) noexcept {
    if(shader)if(const auto* p=Identify(bytes,size))shader->SetPrivateData(marker,sizeof(UINT),&p->hash);
}
UINT Shader(ID3D11DeviceChild* shader) noexcept {
    UINT hash=0,n=sizeof(hash);
    return shader && SUCCEEDED(shader->GetPrivateData(marker,&n,&hash)) && n==sizeof(hash)?hash:0;
}
bool Wind::Read(const Request& r) noexcept {
    *this=Wind{};
    const auto* b=r.binding;
    if(!r.context || !b)return false;
    serial=b->serial;epoch=b->epoch;
    const auto& grid=b->volume;
    if(!grid || !grid->Valid() || !serial || serial!=grid->serial || !b->sampler || !b->view ||
       wt::Read(r.context,r.time).get()!=b || std::memcmp(&b->parameters,&r.parameters,sizeof r.parameters))return false;
    published=true;nx=grid->nx;nz=grid->nz;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11SamplerState> sampler;
    r.context->GSGetShaderResources(7,1,&view);r.context->GSGetSamplers(7,1,&sampler);
    if(view.Get()!=b->view.Get() || sampler.Get()!=b->sampler.Get())return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC v{};view->GetDesc(&v);
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11Texture3D> texture;
    view->GetResource(&resource);
    if(!resource || FAILED(resource.As(&texture)))return false;
    D3D11_TEXTURE3D_DESC t{};texture->GetDesc(&t);
    matching=t.Width==nx && t.Height==nz && t.Depth==windflow::kLevels+1 && t.MipLevels==1 &&
             t.Format==DXGI_FORMAT_R32G32B32A32_FLOAT && v.Format==t.Format &&
             v.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE3D && v.Texture3D.MostDetailedMip==0 &&
             v.Texture3D.MipLevels==1 && wt::Epoch()==epoch;
    return matching;
}
const char* Survey::Observe(Kind kind,const Request& r) noexcept {
    *this=Survey{};
    auto* c=r.context;
    if(!c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !r.indices || !r.frame || r.first || r.base ||
       !r.code || !r.geometry || !r.constants || unsigned(kind)>2 || r.pass>2)return "command";
    indices=r.indices;
    ComPtr<ID3D11VertexShader> vert;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11GeometryShader> geom;
    c->VSGetShader(&vert,nullptr,nullptr);c->PSGetShader(&pixel,nullptr,nullptr);c->GSGetShader(&geom,nullptr,nullptr);
    vs=Shader(vert.Get());ps=Shader(pixel.Get());shader=Pair(kind,r.pass,vs,ps);geometry=geom.Get()==r.geometry;
    ComPtr<ID3D11Buffer> sys;
    for(UINT i=0;i<3;++i) {
        ComPtr<ID3D11Buffer> cb;c->VSGetConstantBuffers(i,1,&cb);vsCB[i]=Width(cb.Get());
        if(i==0)sys=cb;
    }
    for(UINT i=0;i<4;++i) {
        ComPtr<ID3D11Buffer> cb;c->PSGetConstantBuffers(i,1,&cb);psCB[i]=Width(cb.Get());
    }
    for(UINT i=0;i<2;++i) {
        ComPtr<ID3D11Buffer> cb;c->GSGetConstantBuffers(i+12,1,&cb);gsCB[i]=Width(cb.Get());
        if(i==0)system=cb && cb.Get()==sys.Get();
        else windBuffer=cb.Get()==r.constants;
    }
    wind.Read(r);
    D3D11_PRIMITIVE_TOPOLOGY p{};c->IAGetPrimitiveTopology(&p);topology=p;
    ComPtr<ID3D11Buffer> ib;
    DXGI_FORMAT fmt{};c->IAGetIndexBuffer(&ib,&fmt,&offset);indexFormat=fmt;
    if(ib) {D3D11_BUFFER_DESC d{};ib->GetDesc(&d);indexSize=d.ByteWidth;indexUsage=d.Usage;}
    for(UINT i=0;i<(kind==Kind::grass?5u:1u);++i) {
        ComPtr<ID3D11ShaderResourceView> input;
        c->VSGetShaderResources(i,1,&input);
        if(!input)continue;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};input->GetDesc(&v);
        ComPtr<ID3D11Resource> resource;input->GetResource(&resource);
        ComPtr<ID3D11Buffer> buffer;
        if(!resource || FAILED(resource.As(&buffer)))continue;
        D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);
        elements[i]=v.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX?v.BufferEx.NumElements:v.Buffer.NumElements;
        vb[i]=d.ByteWidth;strides[i]=d.StructureByteStride;
    }
    ComPtr<ID3D11ShaderResourceView> tx;
    c->PSGetShaderResources(0,1,&tx);
    if(tx) {
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};tx->GetDesc(&v);textureFormat=v.Format;
        ComPtr<ID3D11Resource> resource;tx->GetResource(&resource);ComPtr<ID3D11Texture2D> texture;
        if(resource && SUCCEEDED(resource.As(&texture))) {
            D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
            textureResource=desc.Format;textureWidth=desc.Width;textureHeight=desc.Height;mips=desc.MipLevels;slices=desc.ArraySize;
        }
    }
    ComPtr<ID3D11DepthStencilView> dsv;
    ID3D11RenderTargetView* targets[8]{};
    c->OMGetRenderTargets(8,targets,&dsv);
    for(UINT i=0;i<8;++i)if(targets[i]) {
        D3D11_RENDER_TARGET_VIEW_DESC d{};targets[i]->GetDesc(&d);
        rtv[i]=d.Format;targets[i]->Release();
    }
    if(dsv) {
        D3D11_DEPTH_STENCIL_VIEW_DESC v{};dsv->GetDesc(&v);depth=v.Format;
        if(v.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2DARRAY)slice=v.Texture2DArray.FirstArraySlice;
        ComPtr<ID3D11Resource> resource;dsv->GetResource(&resource);ComPtr<ID3D11Texture2D> texture;
        if(resource && SUCCEEDED(resource.As(&texture))) {
            D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
            depthStorage=d.Format;w=d.Width;h=d.Height;samples=d.SampleDesc.Count;
        }
    }
    ComPtr<ID3D11DepthStencilState> z;
    UINT ref=0;c->OMGetDepthStencilState(&z,&ref);
    D3D11_DEPTH_STENCIL_DESC desc=CD3D11_DEPTH_STENCIL_DESC(D3D11_DEFAULT);
    if(z)z->GetDesc(&desc);
    depthEnable=desc.DepthEnable;write=desc.DepthWriteMask;comparison=desc.DepthFunc;stencil=desc.StencilEnable;
    ComPtr<ID3D11RasterizerState> rs;c->RSGetState(&rs);
    D3D11_RASTERIZER_DESC raster=CD3D11_RASTERIZER_DESC(D3D11_DEFAULT);
    if(rs)rs->GetDesc(&raster);
    cull=raster.CullMode;ccw=raster.FrontCounterClockwise;clip=raster.DepthClipEnable;scissor=raster.ScissorEnable;
    msaa=raster.MultisampleEnable;bias=raster.DepthBias;slope=raster.SlopeScaledDepthBias;clamp=raster.DepthBiasClamp;
    ComPtr<ID3D11BlendState> blend;FLOAT factor[4]{};c->OMGetBlendState(&blend,factor,&mask);
    if(blend){D3D11_BLEND_DESC d{};blend->GetDesc(&d);alphaCoverage=d.AlphaToCoverageEnable;}
    c->RSGetViewports(&viewports,nullptr);
    if(viewports==1)c->RSGetViewports(&viewports,&viewport);
    ComPtr<ID3D11Predicate> pred;BOOL value=FALSE;c->GetPredication(&pred,&value);predicate=pred.Get()!=nullptr;
    if(!shader)return "program";
    if(!geometry || !system || !windBuffer)return "geometry";
    if(!wind.matching)return "volume";
    if(predicate || !ib || topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP || viewports!=1)return "state";
    return "observed";
}
}
