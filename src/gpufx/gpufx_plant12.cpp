#include "../render_transfer11.h"
#include "gpufx_plant12.h"
#include "../wind_grid.h"
#include "gpufx_shared12.h"
#include "gpufx_retire12.h"
#include <algorithm>
#include <new>
#include <cstring>

namespace crew::plant12 {
using Microsoft::WRL::ComPtr;
namespace {
constexpr GUID marker{0xf4d471a1,0xf5b0,0x4b66,{0x9c,0x9e,0x54,0x1b,0x2c,0x62,0x79,0x28}};
constexpr GUID bytecode{0x5fd69353,0x847c,0x4cc4,{0x89,0x98,0xf7,0x3e,0xd7,0x55,0x8c,0x17}};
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
    // GrassPass selects a material table. It does not directly encode
    // the PS outputs. Identify the active deferred or cutout program.
    if(kind==Kind::grass) {
        if(pass==1)return vs==programs[14].hash && ps==programs[11].hash;
        return vs==programs[13].hash && (ps==programs[10].hash || ps==programs[12].hash);
    }
    if(pass==1 || vs!=programs[kind==Kind::leaf?3:8].hash)return false;
    return ps==programs[2].hash || ps==programs[6].hash || (kind==Kind::leaf && ps==programs[0].hash);
}
void Remember(ID3D11DeviceChild* shader,const void* bytes,SIZE_T size) noexcept {
    if(!shader)return;
    const auto* p=Identify(bytes,size);
    if(p && SUCCEEDED(shader->SetPrivateData(bytecode,UINT(size),bytes)))shader->SetPrivateData(marker,sizeof(UINT),&p->hash);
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
// One isolated submission at the original DrawIndexed site. All GPU
// payloads are captured in command order. Only the immutable grid that
// produced the bound t7 is uploaded, never a newly sampled simulation.
namespace {
constexpr UINT tile=D3D11_2_TILED_RESOURCE_TILE_SIZE_IN_BYTES,side=128,limit=128*tile;
static_assert(tile==side*side*4);
constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
constexpr auto readShader=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto to=D3D12_RESOURCE_STATE_COPY_DEST,from=D3D12_RESOURCE_STATE_COPY_SOURCE;
constexpr UINT rtCount=5,ring=12;
using State=D3D12_RESOURCE_STATES;
bool Fail(Stats& s,const char* name,HRESULT hr=E_INVALIDARG) noexcept {
    s.failure=name;s.hr=hr;return false;
}
#define PLANT_HR(expr,name) do{const HRESULT hr_=(expr);if(FAILED(hr_))return Fail(s,name,hr_);}while(0)
void Change(ID3D12GraphicsCommandList* l,ID3D12Resource* r,State before,State after) noexcept {
    D3D12_RESOURCE_BARRIER b{};b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
    l->ResourceBarrier(1,&b);
}
struct Isolation {
    ID3D11DeviceContext4* dc;
    ComPtr<ID3DDeviceContextState> previous;
    Isolation(ID3D11DeviceContext4* c,ID3DDeviceContextState* clean) noexcept : dc(c) {
        dc->SwapDeviceContextState(clean,&previous);dc->ClearState();
    }
    ~Isolation() noexcept {dc->ClearState();dc->SwapDeviceContextState(previous.Get(),nullptr);}
};
struct Span {
    ComPtr<ID3D11Buffer> src;
    UINT base=0,size=0,offset=0,stride=0;
};
struct Plan {
    // VS b0/1/2, PS b0/2, GS b13. GS b12 uses exactly the VS b0 slice.
    Span constants[6]{},input[5]{},index,vertices;
    UINT used=0,count=0;
    DXGI_FORMAT format{};
    UINT Tiles() const noexcept {return (used+tile-1)/tile;}
    bool Pack(Span& span,UINT64 start,UINT64 bytes,UINT stride) noexcept {
        if(!span.src || !bytes || !stride || start+bytes>Width(span.src.Get()))return false;
        const UINT at=(used+stride-1)/stride*stride;
        if(bytes>limit || at+bytes>limit)return false;
        span.base=UINT(start);span.size=UINT(bytes);span.offset=at;span.stride=stride;
        used=at+UINT(bytes);return true;
    }
    bool Constant(ID3D11DeviceContext1* c,UINT i,UINT slot,UINT need) noexcept {
        auto& span=constants[i];
        UINT offset=0,n=0;
        if(i<3)c->VSGetConstantBuffers1(slot,1,&span.src,&offset,&n);
        else if(i<5)c->PSGetConstantBuffers1(slot,1,&span.src,&offset,&n);
        else c->GSGetConstantBuffers1(slot,1,&span.src,&offset,&n);
        if(!span.src || offset || n<need)return false;
        D3D11_BUFFER_DESC d{};span.src->GetDesc(&d);
        if(d.BindFlags!=D3D11_BIND_CONSTANT_BUFFER || d.ByteWidth<need*16u || d.ByteWidth>65536)return false;
        for(UINT j=0;j<i;++j)if(span.src.Get()==constants[j].src.Get()) {
            span=constants[j];span.size=0;return true;
        }
        return Pack(span,0,d.ByteWidth,D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    }
    bool Capture(ID3D11DeviceContext1* c,Kind kind,bool deferred,const Request& r,Stats& s) noexcept {
        const bool grass=kind==Kind::grass;
        if(!Constant(c,0,0,kind==Kind::leaf?12:22) || (!grass && !Constant(c,1,1,3)) ||
           !Constant(c,2,2,grass?3:4) || (deferred && !Constant(c,3,0,21)) ||
           (!grass && !Constant(c,4,2,1)) || !Constant(c,5,13,1542) ||
           constants[5].src.Get()!=r.constants)return Fail(s,"constants");
        ComPtr<ID3D11Buffer> system;
        UINT offset=0,n=0;
        c->GSGetConstantBuffers1(12,1,&system,&offset,&n);
        if(system.Get()!=constants[0].src.Get() || offset || n<12)return Fail(s,"geometry constants");
        if(grass) {
            // The original grass signature still declares POSITION and
            // NORMAL, even though all positions come from its five SRVs.
            UINT stride=0,first=0;
            ComPtr<ID3D11InputLayout> layout;c->IAGetInputLayout(&layout);
            c->IAGetVertexBuffers(0,1,&vertices.src,&stride,&first);
            const UINT bytes=Width(vertices.src.Get());
            if(!layout || stride!=24 || first>=bytes || (bytes-first)%stride ||
               !Pack(vertices,first,bytes-first,stride))return Fail(s,"grass layout");
        }
        constexpr UINT strides[]{8,48,16,16,48};
        count=grass?5:1;
        for(UINT i=0;i<count;++i) {
            ComPtr<ID3D11ShaderResourceView> view;c->VSGetShaderResources(i,1,&view);
            if(!view)return Fail(s,"vertex input");
            D3D11_SHADER_RESOURCE_VIEW_DESC v{};view->GetDesc(&v);
            const bool ex=v.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
            if(v.Format!=DXGI_FORMAT_UNKNOWN || (ex?v.BufferEx.Flags!=0:v.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER))
                return Fail(s,"structured view");
            ComPtr<ID3D11Resource> resource;view->GetResource(&resource);
            PLANT_HR(resource.As(&input[i].src),"vertex buffer");
            D3D11_BUFFER_DESC b{};input[i].src->GetDesc(&b);
            const UINT stride=grass?strides[i]:80;
            if(!(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) || b.StructureByteStride!=stride ||
               !Pack(input[i],UINT64(ex?v.BufferEx.FirstElement:v.Buffer.FirstElement)*stride,
                   UINT64(ex?v.BufferEx.NumElements:v.Buffer.NumElements)*stride,stride))return Fail(s,"vertex bounds");
        }
        c->IAGetIndexBuffer(&index.src,&format,&offset);
        if(!index.src || (format!=DXGI_FORMAT_R16_UINT && format!=DXGI_FORMAT_R32_UINT))return Fail(s,"index format");
        const UINT stride=format==DXGI_FORMAT_R16_UINT?2:4;
        if(offset%stride || !Pack(index,offset,UINT64(r.indices)*stride,stride))return Fail(s,"index bounds");
        s.bytes=used;return true;
    }
    void Copy(ID3D11DeviceContext* context,ID3D11Buffer* linear) const noexcept {
        auto copy=[&](const Span& span,bool complete) {
            if(!span.size)return;
            const D3D11_BOX box{span.base,0,0,span.base+span.size,1,1};
            crew::coverage::Host11(crew::coverage::HostStage::plant,context).CopySubresourceRegion(linear,0,span.offset,0,0,span.src.Get(),0,complete?nullptr:&box);
        };
        for(const auto& constant:constants)copy(constant,true);
        for(UINT i=0;i<count;++i)copy(input[i],false);
        copy(vertices,false);copy(index,false);
    }
};
struct Output {
    ComPtr<ID3D11Texture2D> host;
    D3D11_TEXTURE2D_DESC desc{};
    UINT slice=0,bytes=0;
    DXGI_FORMAT view{};
    bool Read(ID3D11View* source,DXGI_FORMAT format,UINT sub,Stats& s) noexcept {
        ComPtr<ID3D11Resource> resource;source->GetResource(&resource);
        PLANT_HR(resource.As(&host),"output texture");
        host->GetDesc(&desc);slice=sub;view=format;
        if(desc.SampleDesc.Count!=1 || desc.SampleDesc.Quality || desc.MipLevels!=1 || slice>=desc.ArraySize ||
           desc.Usage!=D3D11_USAGE_DEFAULT || desc.CPUAccessFlags)return Fail(s,"output layout");
        if(view==DXGI_FORMAT_D32_FLOAT) {
            if(desc.Format!=DXGI_FORMAT_R32_TYPELESS && desc.Format!=view)return Fail(s,"depth format");
            bytes=4;return true;
        }
        if(view!=desc.Format)return Fail(s,"typed target");
        switch(view) {
        case DXGI_FORMAT_R8_UNORM:bytes=1;break;
        case DXGI_FORMAT_R16_FLOAT:bytes=2;break;
        case DXGI_FORMAT_R11G11B10_FLOAT:case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R32_FLOAT:
        case DXGI_FORMAT_R16G16_FLOAT:bytes=4;break;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:bytes=8;break;
        default:return Fail(s,"colour format");
        }
        return true;
    }
};
struct Draw {
    Plan plan;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11GeometryShader> geometry;
    ComPtr<ID3D11Texture2D> source;
    D3D11_TEXTURE2D_DESC texture{};
    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
    D3D11_SAMPLER_DESC sampler[2]{};
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depth;
    ComPtr<ID3D11BlendState> blend;
    D3D11_RASTERIZER_DESC rs=CD3D11_RASTERIZER_DESC(D3D11_DEFAULT);
    D3D11_DEPTH_STENCIL_DESC ds=CD3D11_DEPTH_STENCIL_DESC(D3D11_DEFAULT);
    D3D11_BLEND_DESC bs=CD3D11_BLEND_DESC(D3D11_DEFAULT);
    D3D11_VIEWPORT viewport{};
    D3D11_RECT scissor{};
    FLOAT factors[4]{};
    UINT mask=0;
    Output targets[rtCount+1]{};
    bool Capture(Kind kind,const Request& r,Stats& s) noexcept {
        auto* c=r.context;
        if(!c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || r.indices<3 || !r.frame || r.first || r.base ||
           !r.code || !r.geometry || !r.constants || unsigned(kind)>2 || (r.pass!=2 && r.pass!=0))return Fail(s,"command");
        Wind volume{};
        if(!volume.Read(r))return Fail(s,"volume");
        c->VSGetShader(&vertex,nullptr,nullptr);c->PSGetShader(&pixel,nullptr,nullptr);c->GSGetShader(&geometry,nullptr,nullptr);
        if(geometry.Get()!=r.geometry || !Pair(kind,r.pass,Shader(vertex.Get()),Shader(pixel.Get())))return Fail(s,"shader pair");
        ComPtr<ID3D11DeviceContext1> context;
        PLANT_HR(c->QueryInterface(IID_PPV_ARGS(&context)),"context1");
        ComPtr<ID3D11Predicate> predicate;BOOL predicateValue=FALSE;c->GetPredication(&predicate,&predicateValue);
        D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);
        if(predicate || topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)return Fail(s,"pipeline");
        ComPtr<ID3D11HullShader> hull;ComPtr<ID3D11DomainShader> domain;
        c->HSGetShader(&hull,nullptr,nullptr);c->DSGetShader(&domain,nullptr,nullptr);
        ID3D11Buffer* stream[4]{};c->SOGetTargets(4,stream);
        bool linked=false;for(auto* item:stream)if(item){item->Release();linked=true;}
        if(linked || hull || domain)return Fail(s,"additional stages");
        const UINT pixelID=Shader(pixel.Get());
        const bool deferred=pixelID!=programs[2].hash && pixelID!=programs[12].hash;
        if(!plan.Capture(context.Get(),kind,deferred,r,s))return false;
        ComPtr<ID3D11ShaderResourceView> colour;c->PSGetShaderResources(0,1,&colour);
        ComPtr<ID3D11SamplerState> filter;c->PSGetSamplers(0,1,&filter);
        if(!colour || !filter)return Fail(s,"material");
        colour->GetDesc(&srv);filter->GetDesc(&sampler[0]);r.binding->sampler->GetDesc(&sampler[1]);
        ComPtr<ID3D11Resource> resource;colour->GetResource(&resource);
        PLANT_HR(resource.As(&source),"material texture");source->GetDesc(&texture);
        if(srv.ViewDimension!=(kind==Kind::grass?D3D11_SRV_DIMENSION_TEXTURE2DARRAY:D3D11_SRV_DIMENSION_TEXTURE2D) ||
           texture.SampleDesc.Count!=1 || texture.SampleDesc.Quality || (texture.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE) ||
           (texture.Usage!=D3D11_USAGE_DEFAULT && texture.Usage!=D3D11_USAGE_IMMUTABLE))return Fail(s,"material layout");
        switch(srv.Format) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC1_UNORM_SRGB:
        case DXGI_FORMAT_BC2_UNORM:case DXGI_FORMAT_BC2_UNORM_SRGB:
        case DXGI_FORMAT_BC3_UNORM:case DXGI_FORMAT_BC3_UNORM_SRGB:break;
        default:return Fail(s,"material format");
        }
        c->RSGetState(&raster);if(raster)raster->GetDesc(&rs);
        UINT ref=0;c->OMGetDepthStencilState(&depth,&ref);if(depth)depth->GetDesc(&ds);
        if(!ds.DepthEnable || ds.StencilEnable || ds.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ALL)
            return Fail(s,"depth state");
        c->OMGetBlendState(&blend,factors,&mask);
        if(blend) {
            blend->GetDesc(&bs);
            ComPtr<ID3D11BlendState1> advanced;
            if(SUCCEEDED(blend.As(&advanced))) {
                D3D11_BLEND_DESC1 state{};advanced->GetDesc1(&state);
                for(const auto& out:state.RenderTarget)if(out.LogicOpEnable)return Fail(s,"logic op");
            }
        }
        if(rs.FillMode!=D3D11_FILL_SOLID || bs.AlphaToCoverageEnable)return Fail(s,"raster state");
        UINT views=0;c->RSGetViewports(&views,nullptr);
        if(views!=1)return Fail(s,"viewport count");
        c->RSGetViewports(&views,&viewport);
        ComPtr<ID3D11DepthStencilView> dsv;
        ID3D11RenderTargetView* raw[8]{};
        c->OMGetRenderTargets(8,raw,&dsv);
        ComPtr<ID3D11RenderTargetView> rt[8];
        for(UINT i=0;i<8;++i)rt[i].Attach(raw[i]);
        if(!dsv)return Fail(s,"missing depth");
        D3D11_DEPTH_STENCIL_VIEW_DESC v{};dsv->GetDesc(&v);
        const bool array=v.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        if(v.Flags || v.Format!=DXGI_FORMAT_D32_FLOAT ||
           (array?(v.Texture2DArray.MipSlice || !v.Texture2DArray.ArraySize):
                  (v.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D || v.Texture2D.MipSlice)))return Fail(s,"depth view");
        const UINT base=array?v.Texture2DArray.FirstArraySlice:0;
        if(!targets[0].Read(dsv.Get(),v.Format,base,s))return false;
        s.width=targets[0].desc.Width;s.height=targets[0].desc.Height;s.slice=base;
        scissor={0,0,LONG(s.width),LONG(s.height)};
        if(rs.ScissorEnable) {
            UINT count=0;c->RSGetScissorRects(&count,nullptr);if(count!=1)return Fail(s,"scissor count");
            c->RSGetScissorRects(&count,&scissor);
        }
        // The verified shadow PS exports a single mask. The two deferred
        // shaders declare five outputs, leaving higher attachments intact.
        const UINT colours=deferred?rtCount:1;
        for(UINT i=0;i<colours;++i) {
            if(!rt[i])continue;
            if(s.rtvs!=i)return Fail(s,"sparse outputs");
            D3D11_RENDER_TARGET_VIEW_DESC d{};rt[i]->GetDesc(&d);
            const bool layered=d.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            if(layered?(d.Texture2DArray.MipSlice || !d.Texture2DArray.ArraySize):
                       (d.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || d.Texture2D.MipSlice))return Fail(s,"colour view");
            auto& out=targets[++s.rtvs];
            if(!out.Read(rt[i].Get(),d.Format,layered?d.Texture2DArray.FirstArraySlice:0,s))return false;
            if(out.desc.Width!=s.width || out.desc.Height!=s.height || out.host.Get()==source.Get())return Fail(s,"colour extent");
        }
        if(deferred && s.rtvs!=rtCount)return Fail(s,"deferred layout");
        return true;
    }
};
struct Image {
    ComPtr<ID3D11Texture2D> host;
    ComPtr<ID3D12Resource> native;
    bool borrowed=false;
    bool Matches(const D3D11_TEXTURE2D_DESC& d) const noexcept {
        if(borrowed || !host || !native)return false;
        D3D11_TEXTURE2D_DESC original{};host->GetDesc(&original);
        return original.Format==d.Format && original.Width==d.Width && original.Height==d.Height &&
               original.ArraySize==d.ArraySize && original.MipLevels==d.MipLevels && original.BindFlags==d.BindFlags;
    }
    bool Open(ID3D11Device* g,ID3D12Device* device,D3D11_TEXTURE2D_DESC d,Stats& s) noexcept {
        d.MiscFlags=post12::kSharedFlags;d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;
        PLANT_HR(g->CreateTexture2D(&d,nullptr,&host),"shared image");
        if(!post12::AttachShared(host.Get()) || !post12::BorrowShared(host.Get(),device,&native))
            return Fail(s,"image import",E_NOINTERFACE);
        return true;
    }
};
struct Proof {
    ComPtr<ID3D11Texture2D> before[2],stages[2];
    bool Begin(ID3D11Device* g,const Draw& draw,Stats& s) noexcept {
        for(UINT i=0;i<=UINT(s.rtvs!=0);++i) {
            auto d=draw.targets[i].desc;d.MiscFlags=d.BindFlags=0;d.ArraySize=1;
            d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.Usage=D3D11_USAGE_STAGING;
            PLANT_HR(g->CreateTexture2D(&d,nullptr,&before[i]),"proof prior");
        }
        return true;
    }
    bool Compare(ID3D11DeviceContext* c,ID3D11Device* g,const Draw& draw,const Image* images,Stats& s) noexcept {
        for(UINT i=0;i<=s.rtvs;++i) {
            auto& out=draw.targets[i];
            auto d=out.desc;d.MiscFlags=d.BindFlags=0;d.ArraySize=1;
            d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.Usage=D3D11_USAGE_STAGING;
            // D32 copies must cover an entire subresource. Other MRTs
            // are read in bounded strips only for the first visible proof.
            if(i)d.Height=(std::min)(d.Height,128u);
            for(auto& item:stages)PLANT_HR(g->CreateTexture2D(&d,nullptr,item.ReleaseAndGetAddressOf()),"proof staging");
            for(UINT top=0;top<s.height;top+=d.Height) {
                const UINT rows=(std::min)(d.Height,s.height-top);
                const D3D11_BOX box{0,top,0,d.Width,top+rows,1};
                crew::coverage::Host11(crew::coverage::HostStage::plant,c).CopySubresourceRegion(stages[0].Get(),0,0,0,0,out.host.Get(),out.slice,i?&box:nullptr);
                crew::coverage::Host11(crew::coverage::HostStage::plant,c).CopySubresourceRegion(stages[1].Get(),0,0,0,0,images[i].host.Get(),0,i?&box:nullptr);
                ID3D11Texture2D* src[]{stages[0].Get(),stages[1].Get(),i<2?before[i].Get():nullptr};
                D3D11_MAPPED_SUBRESOURCE m[3]{};
                const UINT total=src[2]?3:2;
                for(UINT n=0;n<total;++n) {
                    const auto hr=c->Map(src[n],0,D3D11_MAP_READ,0,&m[n]);
                    if(FAILED(hr)) {
                        while(n)c->Unmap(src[--n],0);
                        return Fail(s,"proof map",hr);
                    }
                }
                for(UINT row=0;row<rows;++row) {
                    const auto* a=static_cast<const BYTE*>(m[0].pData)+row*m[0].RowPitch;
                    const auto* b=static_cast<const BYTE*>(m[1].pData)+row*m[1].RowPitch;
                    const auto* old=src[2]?static_cast<const BYTE*>(m[2].pData)+(row+top)*m[2].RowPitch:nullptr;
                    const auto width=d.Width*out.bytes;
                    if(old)for(UINT j=0;j<width;j+=out.bytes)
                        if(std::memcmp(a+j,old+j,out.bytes))++(i?s.maskChanged:s.depthChanged);
                    s.compared+=width;
                    if(!std::memcmp(a,b,width))continue;
                    for(UINT j=0;j<width;++j)if(a[j]!=b[j]) {
                        if(!s.depthDifferent && !s.maskDifferent) {
                            s.firstX=j/out.bytes;s.firstY=row+top;
                            const auto at=j-j%out.bytes;
                            const auto len=(std::min)(out.bytes,4u);
                            std::memcpy(&s.reference,a+at,len);std::memcpy(&s.candidate,b+at,len);
                        }
                        ++(i?s.maskDifferent:s.depthDifferent);
                    }
                }
                for(UINT n=0;n<total;++n)c->Unmap(src[n],0);
            }
        }
        return (!s.depthDifferent && !s.maskDifferent) || Fail(s,"output mismatch",E_FAIL);
    }
};
struct Pipeline {
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11GeometryShader> geometry;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depth;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D12PipelineState> object;
    DXGI_FORMAT target[rtCount+1]{},format{},material{};
    UINT mask=0,width=0,height=0,rtvs=0,misses=0;
    bool approved=false,closed=false;
    bool Matches(const Draw& b,const Stats& s) const noexcept {
        if(!object || vertex.Get()!=b.vertex.Get() || pixel.Get()!=b.pixel.Get() || geometry.Get()!=b.geometry.Get() ||
           raster.Get()!=b.raster.Get() || depth.Get()!=b.depth.Get() || blend.Get()!=b.blend.Get() ||
           width!=s.width || height!=s.height || rtvs!=s.rtvs || format!=b.plan.format ||
           mask!=b.mask || material!=b.srv.Format)return false;
        for(UINT i=0;i<=s.rtvs;++i)if(target[i]!=b.targets[i].view)return false;
        return true;
    }
    bool Init(ID3D12Device* device,ID3D12RootSignature* root,const Draw& b,const Request& r,Stats& s) noexcept {
        vertex=b.vertex;pixel=b.pixel;geometry=b.geometry;raster=b.raster;depth=b.depth;blend=b.blend;
        mask=b.mask;format=b.plan.format;width=s.width;height=s.height;rtvs=s.rtvs;material=b.srv.Format;
        for(UINT i=0;i<=rtvs;++i)target[i]=b.targets[i].view;
        BYTE vs[8832]{},ps[10780]{};UINT v=sizeof vs,p=sizeof ps;
        PLANT_HR(vertex->GetPrivateData(bytecode,&v,vs),"VS bytes");
        PLANT_HR(pixel->GetPrivateData(bytecode,&p,ps),"PS bytes");
        const auto* vsid=Identify(vs,v);const auto* psid=Identify(ps,p);
        if(!vsid || !psid || vsid->hash!=Shader(vertex.Get()) || psid->hash!=Shader(pixel.Get()))return Fail(s,"bytecode");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};d.pRootSignature=root;
        d.VS={vs,v};d.PS={ps,p};d.GS={r.code->GetBufferPointer(),r.code->GetBufferSize()};
        const D3D12_INPUT_ELEMENT_DESC layout[]{
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}};
        if(b.plan.vertices.src)d.InputLayout={layout,2};
        d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.IBStripCutValue=format==DXGI_FORMAT_R16_UINT?D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF:
                                                      D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF;
        d.SampleDesc.Count=1;d.SampleMask=mask;
        d.DSVFormat=target[0];d.NumRenderTargets=rtvs;
        auto& z=d.DepthStencilState;z.DepthEnable=TRUE;z.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
        z.DepthFunc=D3D12_COMPARISON_FUNC(b.ds.DepthFunc);
        z.FrontFace=z.BackFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        auto& rs=d.RasterizerState;
        rs.FillMode=D3D12_FILL_MODE(b.rs.FillMode);rs.CullMode=D3D12_CULL_MODE(b.rs.CullMode);
        rs.FrontCounterClockwise=b.rs.FrontCounterClockwise;rs.DepthBias=b.rs.DepthBias;
        rs.SlopeScaledDepthBias=b.rs.SlopeScaledDepthBias;rs.DepthBiasClamp=b.rs.DepthBiasClamp;
        rs.DepthClipEnable=b.rs.DepthClipEnable;rs.MultisampleEnable=b.rs.MultisampleEnable;
        rs.AntialiasedLineEnable=b.rs.AntialiasedLineEnable;
        d.BlendState.IndependentBlendEnable=TRUE;
        for(UINT i=0;i<rtvs;++i) {
            d.RTVFormats[i]=target[i+1];
            const auto& in=b.bs.RenderTarget[b.bs.IndependentBlendEnable?i:0];auto& out=d.BlendState.RenderTarget[i];
            out.BlendEnable=in.BlendEnable;out.RenderTargetWriteMask=in.RenderTargetWriteMask;
            out.SrcBlend=D3D12_BLEND(in.SrcBlend);out.DestBlend=D3D12_BLEND(in.DestBlend);out.BlendOp=D3D12_BLEND_OP(in.BlendOp);
            out.SrcBlendAlpha=D3D12_BLEND(in.SrcBlendAlpha);out.DestBlendAlpha=D3D12_BLEND(in.DestBlendAlpha);
            out.BlendOpAlpha=D3D12_BLEND_OP(in.BlendOpAlpha);
        }
        PLANT_HR(device->CreateGraphicsPipelineState(&d,IID_PPV_ARGS(&object)),"plant PSO");
        return true;
    }
};
struct Packet {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Resource> wind,upload;
    Image targets[rtCount+1],material;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT region{};
    UINT64 complete=0;
};
}
struct Renderer::Impl {
    retire12::ReturnFence retirement;
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11Buffer> pool,linear;
    ComPtr<ID3D11Texture2D> tiled,atlas;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Resource> transfer,packed,wind;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    ComPtr<ID3D12RootSignature> signature;
    ComPtr<ID3D12DescriptorHeap> views,samplers,depth,targets;
    std::weak_ptr<const windflow::Grid> previous;
    ComPtr<ID3D11ShaderResourceView> previousView;
    UINT64 previousEpoch=0,previousSerial=0,serial=0,producer=0;
    UINT tiles=0;
    bool closed=false;
    Packet packets[ring];
    Pipeline pipelines[20];
    ~Impl() noexcept {
        // A pool release can unmap a tile still queued for copy-back
        // after the D3D12 completion signal. Drain on the owning D3D11
        // context at renderer retirement, never during a regular frame.
        if(producer && SUCCEEDED(graphics->GetDeviceRemovedReason()) && SUCCEEDED(device->GetDeviceRemovedReason())) {
            if(SUCCEEDED(crew::coverage::Host11(crew::coverage::HostStage::plant,dc).Signal(ready11.Get(),producer+1))) {
                crew::coverage::Host11(crew::coverage::HostStage::plant,dc).Flush();ready->SetEventOnCompletion(producer+1,nullptr);
            } else if(serial && done->GetCompletedValue()<serial) {
                crew::coverage::Host11(crew::coverage::HostStage::plant,dc).Flush();done->SetEventOnCompletion(serial,nullptr);
            }
        }
    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias,Stats& s) noexcept {
        HANDLE handle=nullptr;
        PLANT_HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"fence");
        PLANT_HR(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"fence handle");
        const auto hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&alias));CloseHandle(handle);
        return SUCCEEDED(hr) || Fail(s,"fence import",hr);
    }
    bool Buffer(ComPtr<ID3D12Resource>& buffer,UINT bytes,D3D12_RESOURCE_FLAGS flags,bool upload,Stats& s) noexcept {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type=upload?D3D12_HEAP_TYPE_UPLOAD:D3D12_HEAP_TYPE_DEFAULT;
        hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width=bytes;d.Height=d.SampleDesc.Count=d.DepthOrArraySize=d.MipLevels=1;
        d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;d.Flags=flags;
        PLANT_HR(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,upload?D3D12_RESOURCE_STATE_GENERIC_READ:
                  D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&buffer)),"buffer");
        return true;
    }
    bool Transport(UINT capacity,Stats& s) noexcept {
        D3D11_FEATURE_DATA_D3D11_OPTIONS1 options{};
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support{DXGI_FORMAT_R32_UINT,0};
        PLANT_HR(graphics->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1,&options,sizeof(options)),"options");
        PLANT_HR(graphics->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&support,sizeof(support)),"tile format");
        if(options.TiledResourcesTier<D3D11_TILED_RESOURCES_TIER_1 ||
           !(support.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_TILED))return Fail(s,"tiles",DXGI_ERROR_UNSUPPORTED);
        D3D11_BUFFER_DESC b{};b.ByteWidth=capacity*tile;b.MiscFlags=D3D11_RESOURCE_MISC_TILE_POOL;
        PLANT_HR(graphics->CreateBuffer(&b,nullptr,&pool),"pool");
        b.MiscFlags=0;PLANT_HR(graphics->CreateBuffer(&b,nullptr,&linear),"linear");
        D3D11_TEXTURE2D_DESC t{};t.Width=side;t.Height=capacity*side;t.Format=DXGI_FORMAT_R32_UINT;
        t.ArraySize=t.MipLevels=t.SampleDesc.Count=1;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        t.MiscFlags=D3D11_RESOURCE_MISC_TILED;
        PLANT_HR(graphics->CreateTexture2D(&t,nullptr,&tiled),"tile");
        D3D11_PACKED_MIP_DESC mip{};D3D11_TILE_SHAPE shape{};D3D11_SUBRESOURCE_TILING sub{};
        UINT total=0,n=1;
        graphics->GetResourceTiling(tiled.Get(),&total,&mip,&shape,&n,0,&sub);
        if(total!=capacity || n!=1 || mip.NumPackedMips || shape.WidthInTexels!=side ||
           shape.HeightInTexels!=side || shape.DepthInTexels!=1 || sub.WidthInTiles!=1 ||
           sub.HeightInTiles!=capacity || sub.DepthInTiles!=1 || sub.StartTileIndexInOverallResource)
            return Fail(s,"tile shape");
        const UINT offset=0;
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE area{capacity,FALSE,0,0,0};
        PLANT_HR(dc->UpdateTileMappings(tiled.Get(),1,&origin,&area,pool.Get(),1,nullptr,&offset,&capacity,0),"tile map");
        t.MiscFlags=post12::kSharedFlags;t.BindFlags|=D3D11_BIND_RENDER_TARGET;
        PLANT_HR(graphics->CreateTexture2D(&t,nullptr,&atlas),"atlas");
        if(!post12::AttachShared(atlas.Get()) || !post12::BorrowShared(atlas.Get(),device.Get(),&transfer))
            return Fail(s,"atlas import",E_NOINTERFACE);
        tiles=capacity;
        return Buffer(packed,capacity*tile,D3D12_RESOURCE_FLAG_NONE,false,s);
    }
    bool Init(ID3D11DeviceContext* context,Stats& s) noexcept {
        owner=context;
        MEMORYSTATUSEX mem{};mem.dwLength=sizeof(mem);
        if(!GlobalMemoryStatusEx(&mem) || mem.ullAvailPageFile<UINT64(limit)*8+(128ull<<20))
            return Fail(s,"commit reserve",E_OUTOFMEMORY);
        const HMODULE runtime=post12::Runtime12();
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Fail(s,"runtime",E_NOINTERFACE);
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        PLANT_HR(base.As(&graphics),"device5");
        PLANT_HR(context->QueryInterface(IID_PPV_ARGS(&dc)),"context4");
        const auto level=graphics->GetFeatureLevel();
        const UINT flags=graphics->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED ?
                         D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        PLANT_HR(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                  nullptr,&isolated),"isolated state");
        PLANT_HR(dx12::Hub::Acquire(base.Get(),device,queue),"shared direct queue");
        if(!Fence(ready,ready11,s) || !Fence(done,done11,s))return false;

        // Stage-visible tables avoid aliasing VS and PS t0/b0/b2.
        D3D12_ROOT_PARAMETER params[11]{};
        constexpr UINT cbSlots[]{0,1,2,0,2,13,12};
        for(UINT i=0;i<7;++i) {
            params[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;params[i].Descriptor={cbSlots[i],0};
            params[i].ShaderVisibility=i<3?D3D12_SHADER_VISIBILITY_VERTEX:i<5?D3D12_SHADER_VISIBILITY_PIXEL:
                                                                      D3D12_SHADER_VISIBILITY_GEOMETRY;
        }
        D3D12_DESCRIPTOR_RANGE ranges[]{
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,5,0,0,0},{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,7,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,1,0,0,0},{D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,1,7,0,1}
        };
        for(UINT i=0;i<4;++i) {
            auto& param=params[7+i];param.ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            param.DescriptorTable={i==3?2u:1u,&ranges[i]};
            param.ShaderVisibility=i==0?D3D12_SHADER_VISIBILITY_VERTEX:i==1?D3D12_SHADER_VISIBILITY_PIXEL:
                                    i==2?D3D12_SHADER_VISIBILITY_GEOMETRY:D3D12_SHADER_VISIBILITY_ALL;
        }
        D3D12_ROOT_SIGNATURE_DESC root{};root.NumParameters=11;root.pParameters=params;
        root.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ComPtr<ID3DBlob> blob;
        PLANT_HR(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"root serialize");
        PLANT_HR(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
               IID_PPV_ARGS(&signature)),"signature");
        auto heap=[&](D3D12_DESCRIPTOR_HEAP_TYPE type,UINT count,ID3D12DescriptorHeap** result) {
            D3D12_DESCRIPTOR_HEAP_DESC d{};d.Type=type;d.NumDescriptors=count*ring;
            d.Flags=(type==D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV || type==D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER)?
                     D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE:D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
            return device->CreateDescriptorHeap(&d,IID_PPV_ARGS(result));
        };
        PLANT_HR(heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,7,&views),"views");
        PLANT_HR(heap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,2,&samplers),"samplers");
        PLANT_HR(heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1,&depth),"depth descriptors");
        PLANT_HR(heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV,rtCount,&targets),"colour descriptors");
        return true;
    }
    bool Resources(Packet& p,const Draw& b,const Request& r,bool proof,Stats& s) noexcept {
        UINT64 total=0;
        D3D11_TEXTURE2D_DESC outputs[rtCount+1]{};
        for(UINT i=0;i<=s.rtvs;++i) {
            auto& d=outputs[i];d=b.targets[i].desc;d.ArraySize=1;
            if(!i)d.Format=DXGI_FORMAT_R32_TYPELESS;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE|(i?D3D11_BIND_RENDER_TARGET:D3D11_BIND_DEPTH_STENCIL);
            if(i) {
                // Never spend two extra full-scene copies per plant draw.
                // Confirm every writable attachment before proof or publish.
                ComPtr<ID3D12Resource> alias;
                if(d.MipLevels!=1 || b.targets[i].desc.ArraySize!=1 || b.targets[i].slice ||
                   !post12::BorrowShared(b.targets[i].host.Get(),device.Get(),&alias))return Fail(s,"unshared MRT");
                const auto desc=alias->GetDesc();
                if(desc.Format!=d.Format || desc.Width!=d.Width || desc.Height!=d.Height ||
                   desc.MipLevels!=1 || desc.DepthOrArraySize!=1 || desc.SampleDesc.Count!=1 ||
                   !(desc.Flags&D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) ||
                   !(desc.Flags&D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS))return Fail(s,"MRT alias");
                if(!proof) {
                    p.targets[i]={b.targets[i].host,alias,true};s.direct=true;continue;
                }
            }
            if(!p.targets[i].Matches(d)) {
                p.targets[i]={};
                for(auto& a:packets)if(a.targets[i].Matches(d)){p.targets[i]=a.targets[i];break;}
            }
            if(!p.targets[i].host)total+=UINT64(s.width)*s.height*b.targets[i].bytes;
            if(proof && i<2)total+=UINT64(s.width)*s.height*b.targets[i].bytes*(i?1:3);
        }
        auto material=b.texture;material.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D12Resource> cachedMat;
        const bool immutable=material.Usage==D3D11_USAGE_IMMUTABLE;
        const bool cached=immutable &&
            post12::FindImmutable12(b.source.Get(),device.Get(),material,material.ArraySize,material.Format,&cachedMat);
        switch(ChooseMaterial(immutable,cached)) {
        case MaterialSource::cached:
            p.material={b.source,cachedMat,true};
            break;
        case MaterialSource::fresh:
            p.material={};
            break;
        case MaterialSource::pooled:
            if(!p.material.Matches(material) || p.material.borrowed) {
                p.material={};
                for(auto& a:packets)if(!a.material.borrowed && a.material.Matches(material)){p.material=a.material;break;}
            }
            break;
        }
        if(!p.material.host)total+=UINT64(material.Width)*material.Height*material.ArraySize*6u;
        if(total) {
            MEMORYSTATUSEX m{};m.dwLength=sizeof m;
            if(!GlobalMemoryStatusEx(&m) || m.ullAvailPageFile<total+(192ull<<20))
                return Fail(s,"image budget",E_OUTOFMEMORY);
        }
        for(UINT i=0;i<=s.rtvs;++i)if(!p.targets[i].host &&
            !p.targets[i].Open(graphics.Get(),device.Get(),outputs[i],s))return false;
        for(UINT i=s.rtvs+1;i<=rtCount;++i)p.targets[i]={};
        if(!p.material.host && !p.material.Open(graphics.Get(),device.Get(),material,s))return false;
        const auto& binding=*r.binding;
        const auto& grid=*binding.volume;
        const auto old=previous.lock();
        const bool reuse=wind && previousEpoch==binding.epoch && previousSerial==binding.serial &&
            previousView.Get()==binding.view.Get() && old.get()==&grid &&
            !old.owner_before(binding.volume) && !binding.volume.owner_before(old);
        p.wind=wind;
        if(reuse)return true;
        D3D12_RESOURCE_DESC t{};t.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        t.Width=grid.nx;t.Height=grid.nz;t.DepthOrArraySize=windflow::kLevels+1;
        t.MipLevels=1;t.SampleDesc.Count=1;t.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
        if(!p.wind || p.wind->GetDesc().Width!=t.Width || p.wind->GetDesc().Height!=t.Height) {
            D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
            PLANT_HR(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&t,common,nullptr,
                     IID_PPV_ARGS(p.wind.ReleaseAndGetAddressOf())),"wind volume");
        }
        UINT rows=0;UINT64 row=0,bytes=0;
        device->GetCopyableFootprints(&t,0,1,0,&p.region,&rows,&row,&bytes);
        if(rows!=grid.nz || row!=grid.nx*sizeof(windflow::Value) || p.region.Offset ||
           p.region.Footprint.Depth!=windflow::kLevels+1 || bytes>limit || !bytes)return Fail(s,"wind layout");
        if(!p.upload || p.upload->GetDesc().Width<bytes) {
            p.upload.Reset();
            if(!Buffer(p.upload,UINT(bytes),D3D12_RESOURCE_FLAG_NONE,true,s))return false;
        }
        D3D12_RANGE none{};void* mapped=nullptr;
        PLANT_HR(p.upload->Map(0,&none,&mapped),"wind upload");
        for(UINT i=0;i<rows*(windflow::kLevels+1);++i)
            std::memcpy(static_cast<BYTE*>(mapped)+i*p.region.Footprint.RowPitch,grid.values.data()+i*grid.nx,SIZE_T(row));
        p.upload->Unmap(0,nullptr);s.uploaded=true;
        return true;
    }
    void Descriptors(ID3D12GraphicsCommandList* l,Packet& p,UINT slot,const Draw& b,Stats& s) noexcept {
        const auto step=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto handle=views->GetCPUDescriptorHandleForHeapStart();handle.ptr+=slot*7*step;
        auto table=views->GetGPUDescriptorHandleForHeapStart();table.ptr+=slot*7*step;
        ID3D12DescriptorHeap* heaps[]{views.Get(),samplers.Get()};
        l->SetDescriptorHeaps(2,heaps);
        for(UINT i=0;i<5;++i) {
            D3D12_SHADER_RESOURCE_VIEW_DESC d{};d.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
            d.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            const auto& span=b.plan.input[i];
            d.Buffer.StructureByteStride=span.stride?span.stride:4;
            d.Buffer.FirstElement=span.offset/d.Buffer.StructureByteStride;
            d.Buffer.NumElements=span.stride?span.size/span.stride:1;
            device->CreateShaderResourceView(span.src?packed.Get():nullptr,&d,handle);handle.ptr+=step;
        }
        l->SetGraphicsRootDescriptorTable(7,table);table.ptr+=step*5;
        D3D12_SHADER_RESOURCE_VIEW_DESC d{};d.Format=b.srv.Format;
        d.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if(b.srv.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2DARRAY) {
            d.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            const auto& src=b.srv.Texture2DArray;
            d.Texture2DArray={src.MostDetailedMip,src.MipLevels,src.FirstArraySlice,src.ArraySize,0,0};
        } else {
            d.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
            d.Texture2D={b.srv.Texture2D.MostDetailedMip,b.srv.Texture2D.MipLevels,0,0};
        }
        device->CreateShaderResourceView(p.material.native.Get(),&d,handle);handle.ptr+=step;
        l->SetGraphicsRootDescriptorTable(8,table);table.ptr+=step;
        d={};d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;d.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        d.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE3D;d.Texture3D.MipLevels=1;
        device->CreateShaderResourceView(p.wind.Get(),&d,handle);l->SetGraphicsRootDescriptorTable(9,table);
        const auto ss=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        handle=samplers->GetCPUDescriptorHandleForHeapStart();handle.ptr+=slot*2*ss;
        table=samplers->GetGPUDescriptorHandleForHeapStart();table.ptr+=slot*2*ss;
        for(const auto& source:b.sampler) {
            D3D12_SAMPLER_DESC f{};f.Filter=D3D12_FILTER(source.Filter);
            f.AddressU=D3D12_TEXTURE_ADDRESS_MODE(source.AddressU);f.AddressV=D3D12_TEXTURE_ADDRESS_MODE(source.AddressV);
            f.AddressW=D3D12_TEXTURE_ADDRESS_MODE(source.AddressW);f.MipLODBias=source.MipLODBias;
            f.MaxAnisotropy=source.MaxAnisotropy;f.ComparisonFunc=D3D12_COMPARISON_FUNC(source.ComparisonFunc);
            std::memcpy(f.BorderColor,source.BorderColor,sizeof f.BorderColor);f.MinLOD=source.MinLOD;f.MaxLOD=source.MaxLOD;
            device->CreateSampler(&f,handle);handle.ptr+=ss;
        }
        l->SetGraphicsRootDescriptorTable(10,table);
        const auto addr=packed->GetGPUVirtualAddress();
        for(UINT i=0;i<6;++i)l->SetGraphicsRootConstantBufferView(i,addr+b.plan.constants[i].offset);
        l->SetGraphicsRootConstantBufferView(6,addr+b.plan.constants[0].offset);
        const auto rs=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        auto out=targets->GetCPUDescriptorHandleForHeapStart();out.ptr+=slot*rtCount*rs;
        handle=out;
        for(UINT i=1;i<=s.rtvs;++i) {
            D3D12_RENDER_TARGET_VIEW_DESC desc{};desc.Format=b.targets[i].view;
            desc.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2D;
            device->CreateRenderTargetView(p.targets[i].native.Get(),&desc,handle);handle.ptr+=rs;
        }
        auto z=depth->GetCPUDescriptorHandleForHeapStart();
        z.ptr+=slot*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        D3D12_DEPTH_STENCIL_VIEW_DESC desc{};desc.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
        desc.Format=DXGI_FORMAT_D32_FLOAT;device->CreateDepthStencilView(p.targets[0].native.Get(),&desc,z);
        l->OMSetRenderTargets(s.rtvs,s.rtvs?&out:nullptr,TRUE,&z);l->OMSetBlendFactor(b.factors);
    }
    bool Record(Packet& p,UINT slot,const Draw& b,const Request& r,const Pipeline& program,Stats& s) noexcept {
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(p.list) {
            PLANT_HR(p.allocator->Reset(),"allocator reset");
            PLANT_HR(p.list->Reset(p.allocator.Get(),program.object.Get()),"list reset");
        } else {
            PLANT_HR(device->CreateCommandAllocator(type,IID_PPV_ARGS(&p.allocator)),"allocator");
            PLANT_HR(device->CreateCommandList(0,type,p.allocator.Get(),program.object.Get(),IID_PPV_ARGS(&p.list)),"command list");
        }
        auto* l=p.list.Get();
        D3D12_TEXTURE_COPY_LOCATION tex{},buffer{};
        tex.pResource=transfer.Get();tex.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        buffer.pResource=packed.Get();buffer.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        buffer.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,side,side*b.plan.Tiles(),1,side*4};
        const D3D12_BOX box{0,0,0,side,side*b.plan.Tiles(),1};
        const auto read=readShader|D3D12_RESOURCE_STATE_INDEX_BUFFER|D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        Change(l,transfer.Get(),common,from);Change(l,packed.Get(),common,to);
        l->CopyTextureRegion(&buffer,0,0,0,&tex,&box);
        Change(l,transfer.Get(),from,common);Change(l,packed.Get(),to,read);
        if(s.uploaded) {
            Change(l,p.wind.Get(),common,to);tex.pResource=p.wind.Get();
            buffer.pResource=p.upload.Get();buffer.PlacedFootprint=p.region;
            l->CopyTextureRegion(&tex,0,0,0,&buffer,nullptr);
        }
        Change(l,p.wind.Get(),s.uploaded?to:common,readShader);
        Change(l,p.material.native.Get(),common,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        for(UINT i=0;i<=s.rtvs;++i)
            Change(l,p.targets[i].native.Get(),common,i?D3D12_RESOURCE_STATE_RENDER_TARGET:D3D12_RESOURCE_STATE_DEPTH_WRITE);
        l->SetGraphicsRootSignature(signature.Get());Descriptors(l,p,slot,b,s);
        const auto& v=b.viewport;
        const D3D12_VIEWPORT vp{v.TopLeftX,v.TopLeftY,v.Width,v.Height,v.MinDepth,v.MaxDepth};
        l->RSSetViewports(1,&vp);l->RSSetScissorRects(1,&b.scissor);
        const D3D12_INDEX_BUFFER_VIEW ib{packed->GetGPUVirtualAddress()+b.plan.index.offset,b.plan.index.size,b.plan.format};
        l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);l->IASetIndexBuffer(&ib);
        if(b.plan.vertices.src) {
            const auto& vtx=b.plan.vertices;
            const D3D12_VERTEX_BUFFER_VIEW vb{packed->GetGPUVirtualAddress()+vtx.offset,vtx.size,vtx.stride};
            l->IASetVertexBuffers(0,1,&vb);
        }
        l->DrawIndexedInstanced(r.indices,1,0,0,0);
        for(UINT i=0;i<=s.rtvs;++i)
            Change(l,p.targets[i].native.Get(),i?D3D12_RESOURCE_STATE_RENDER_TARGET:D3D12_RESOURCE_STATE_DEPTH_WRITE,common);
        Change(l,packed.Get(),read,common);Change(l,p.wind.Get(),readShader,common);
        Change(l,p.material.native.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,common);
        PLANT_HR(l->Close(),"close");
        return true;
    }
    bool Submit(Packet& p,const Draw& b,const Request& r,const Authority& auth,Proof* check,Stats& s) noexcept {
        retirement.touched=true;
        Isolation guard(dc.Get(),isolated.Get());
        b.plan.Copy(dc.Get(),linear.Get());
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE region{b.plan.Tiles(),FALSE,0,0,0};
        const D3D11_BOX box{0,0,0,side,side*b.plan.Tiles(),1};
        crew::coverage::Host11(crew::coverage::HostStage::plant,dc).CopyTiles(tiled.Get(),&origin,&region,linear.Get(),0,D3D11_TILE_COPY_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
        crew::coverage::Host11(crew::coverage::HostStage::plant,dc).CopySubresourceRegion(atlas.Get(),0,0,0,0,tiled.Get(),0,&box);
        if(!p.material.borrowed) {
            crew::coverage::Host11(crew::coverage::HostStage::plant,dc).CopyResource(p.material.host.Get(),b.source.Get());
            s.materialCopied=true;
        }
        for(UINT i=0;i<=s.rtvs;++i) {
            if(p.targets[i].borrowed)continue;
            const auto& out=b.targets[i];
            crew::coverage::Host11(crew::coverage::HostStage::plant,dc).CopySubresourceRegion(p.targets[i].host.Get(),0,0,0,0,out.host.Get(),out.slice,nullptr);
            if(check && i<2)crew::coverage::Host11(crew::coverage::HostStage::plant,dc).CopySubresourceRegion(check->before[i].Get(),0,0,0,0,out.host.Get(),out.slice,nullptr);
        }
        const auto next=++producer;
        PLANT_HR(crew::coverage::Host11(crew::coverage::HostStage::plant,dc).Signal(ready11.Get(),next),"producer signal");crew::coverage::Host11(crew::coverage::HostStage::plant,dc).Flush();
        PLANT_HR(queue->Wait(ready.Get(),next),"producer wait");
        // Last reversible point. The bound material, grid and game-thread
        // permission must still match before submitting any shared output.
        if(!auth.Current() || wt::Read(r.context,r.time).get()!=r.binding)return Fail(s,"expired handoff",E_ABORT);
        retirement.unconfirmed=true;
        ID3D12CommandList* list=p.list.Get();queue->ExecuteCommandLists(1,&list);s.executed=true;
        if(!p.material.borrowed && b.texture.Usage==D3D11_USAGE_IMMUTABLE && p.material.native) {
            post12::StoreImmutable12(b.source.Get(),p.material.native.Get());
            // From here on the copy belongs to the cache, not to this ring.
            p.material=Image{b.source,p.material.native,true};
        }
        // The original targets may use alpha blending. A successfully
        // submitted list can never be issued a second time on D3D11.
        const auto publish=[&] {
            if(check)return;
            crew::coverage::Host11(crew::coverage::HostStage::plant,dc).CopySubresourceRegion(b.targets[0].host.Get(),b.targets[0].slice,0,0,0,p.targets[0].host.Get(),0,nullptr);
            s.approved=s.committed=true;
        };
        const auto signal=queue->Signal(done.Get(),next);
        if(FAILED(signal)) {
            ++producer;
            if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(queue->Signal(ready.Get(),producer)) &&
               SUCCEEDED(ready->SetEventOnCompletion(producer,nullptr))) {
                retirement.unconfirmed=false;publish();
            }
            return Fail(s,"consumer signal",signal);
        }
        serial=p.complete=next;
        retirement.unconfirmed=false;
        const auto wait=crew::coverage::Host11(crew::coverage::HostStage::plant,dc).Wait(done11.Get(),next);
        if(FAILED(wait)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(done->SetEventOnCompletion(next,nullptr)))publish();
            return Fail(s,"consumer wait",wait);
        }
        // Complete the already submitted draw. Re-evaluating permission
        // here could split its colour and depth across different epochs.
        publish();
        wind=p.wind;previous=r.binding->volume;previousView=r.binding->view;
        previousSerial=r.binding->serial;previousEpoch=r.binding->epoch;
        return true;
    }
    bool Execute(const Draw& b,const Request& r,const Authority& auth,Stats& s) noexcept {
        if(closed)return Fail(s,"closed",E_FAIL);
        const auto complete=done->GetCompletedValue();
        if(complete==UINT64_MAX || FAILED(device->GetDeviceRemovedReason()) || FAILED(graphics->GetDeviceRemovedReason())) {
            closed=true;return Fail(s,"device lost",DXGI_ERROR_DEVICE_REMOVED);
        }
        if(tiles<b.plan.Tiles()) {
            if(complete<serial)return Fail(s,"atlas busy",DXGI_ERROR_WAS_STILL_DRAWING);
            tiled.Reset();pool.Reset();linear.Reset();atlas.Reset();transfer.Reset();packed.Reset();tiles=0;
            UINT capacity=1;while(capacity<b.plan.Tiles())capacity*=2;
            if(!Transport(capacity,s)){closed=true;return false;}
        }
        UINT slot=0;
        while(slot<ring && packets[slot].complete>complete)++slot;
        if(slot==ring)return Fail(s,"ring busy",DXGI_ERROR_WAS_STILL_DRAWING);
        auto& packet=packets[slot];
        Pipeline* pipeline=nullptr;
        for(auto& item:pipelines) {
            if(item.Matches(b,s)){pipeline=&item;break;}
            if(!item.object && !pipeline)pipeline=&item;
        }
        if(!pipeline)return Fail(s,"pipeline limit");
        if(!pipeline->object && !pipeline->Init(device.Get(),signature.Get(),b,r,s))return false;
        if(pipeline->closed)return Fail(s,"unapproved",E_FAIL);
        if(!pipeline->approved && pipeline->misses>=3 && pipeline->misses++%120)return Fail(s,"await coverage",S_FALSE);
        Proof proof;
        if(!Resources(packet,b,r,!pipeline->approved,s) ||
           (!pipeline->approved && !proof.Begin(graphics.Get(),b,s)))return false;
        if(!Record(packet,slot,b,r,*pipeline,s)){packet=Packet{};closed=true;return false;}
        if(!auth.Current() || wt::Read(r.context,r.time).get()!=r.binding)return Fail(s,"expired",E_ABORT);
        if(!Submit(packet,b,r,auth,pipeline->approved?nullptr:&proof,s)) {
            closed=true;
            return s.committed || (s.executed && s.direct);
        }
        if(pipeline->approved){s.approved=s.committed=true;return true;}
        dc->DrawIndexed(r.indices,r.first,r.base);s.original=true;
        Isolation guard(dc.Get(),isolated.Get());
        if(!proof.Compare(dc.Get(),graphics.Get(),b,packet.targets,s))pipeline->closed=true;
        else if(!auth.Current() || wt::Read(r.context,r.time).get()!=r.binding)Fail(s,"expired proof",E_ABORT);
        else if(s.Exact())pipeline->approved=s.approved=true;
        else {++pipeline->misses;Fail(s,"no coverage",S_FALSE);}
        return true;
    }
};
Renderer::Renderer() noexcept=default;
Renderer::~Renderer() noexcept=default;
bool Renderer::TryRetire(ID3D11DeviceContext* context) noexcept {
    if(!state_)return true;
    auto& p=*state_;
    if(!p.retirement.Poll(context,p.owner.Get(),p.dc.Get(),p.ready.Get(),p.ready11.Get(),p.done.Get(),p.serial))
        return false;
    p.producer=0;Reset();return true;
}
void Renderer::Reset() noexcept {state_.reset();}
bool Renderer::Run(Kind kind,const Request& r,const Authority& auth,Stats& s) noexcept {
    s=Stats{};
    if(!auth.Current())return Fail(s,"inactive",E_ABORT);
    Draw b;
    if(!b.Capture(kind,r,s))return false;
    if(state_ && (state_->owner.Get()!=r.context || state_->retirement.tail))return Fail(s,"context retiring",E_ABORT);
    if(!state_) {
        state_.reset(new(std::nothrow) Impl);
        if(!state_)return Fail(s,"state",E_OUTOFMEMORY);
        if(!state_->Init(r.context,s)) {
            state_.reset(new(std::nothrow) Impl);
            if(state_){state_->owner=r.context;state_->closed=true;}
            return false;
        }
    }
    return state_->Execute(b,r,auth,s);
}
#undef PLANT_HR
}
