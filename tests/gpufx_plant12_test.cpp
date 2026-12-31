// Driver-independent material contracts by default. Offline DX11/12
// runs read only the user's local programs and never load the game DLL.
#include "gpufx/gpufx_plant12.h"
#include "gpufx/gpufx_shared12.h"
#include "gpufx/foliage_render.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
using namespace crew::plant12;
using Microsoft::WRL::ComPtr;
namespace foliage=crew::gpufx::foliage;
namespace windflow=crew::windflow;
#define REQUIRE(expr) do {if(!(expr)){std::printf("plant12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("plant12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
bool Contracts() {
    REQUIRE(ChooseMaterial(true,false)==MaterialSource::fresh);
    REQUIRE(ChooseMaterial(true,true)==MaterialSource::cached);
    REQUIRE(ChooseMaterial(false,false)==MaterialSource::pooled);
    REQUIRE(ChooseMaterial(false,true)==MaterialSource::pooled);
    REQUIRE(!Identify(nullptr,4064) && !Identify("DXBC",4));
    for(unsigned i=0;i<3;++i) {
        REQUIRE(Pair(Kind::grass,i,programs[i==1?14:13].hash,programs[i+10].hash));
        REQUIRE(!Pair(Kind::grass,i,programs[3].hash,programs[2].hash));
    }
    REQUIRE(Pair(Kind::leaf,0,programs[5].hash,programs[6].hash));
    REQUIRE(Pair(Kind::leaf,2,programs[3].hash,programs[2].hash));
    REQUIRE(Pair(Kind::billboard,2,programs[9].hash,programs[2].hash));
    REQUIRE(!Pair(Kind::billboard,0,programs[3].hash,programs[6].hash));
    REQUIRE(!Pair(Kind::leaf,1,programs[4].hash,programs[1].hash));
    REQUIRE(!Pair(Kind::billboard,1,programs[8].hash,programs[7].hash));
    REQUIRE(!Pair(Kind(3),0,programs[8].hash,programs[6].hash));
    REQUIRE(!Pair(Kind::grass,3,0,0));
    return true;
}
struct Original {
    std::vector<unsigned char> bytes[std::size(programs)];
    bool Load(const char* path) {
        std::ifstream file(path,std::ios::binary);
        const auto read=[&](UINT64 offset,void* out,std::size_t size) {
            return bool(file.seekg(std::streamoff(offset)).read(static_cast<char*>(out),std::streamsize(size)));
        };
        IMAGE_DOS_HEADER dos{};IMAGE_NT_HEADERS64 pe{};
        REQUIRE(read(0,&dos,sizeof dos) && dos.e_magic==IMAGE_DOS_SIGNATURE && dos.e_lfanew>0);
        REQUIRE(read(dos.e_lfanew,&pe,sizeof pe) && pe.Signature==IMAGE_NT_SIGNATURE &&
                pe.FileHeader.TimeDateStamp==0x678CCB46 && pe.FileHeader.NumberOfSections<=96 &&
                pe.OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR64_MAGIC);
        for(UINT i=0;i<pe.FileHeader.NumberOfSections;++i) {
            IMAGE_SECTION_HEADER sec{};
            REQUIRE(read(UINT64(dos.e_lfanew)+sizeof(pe)+i*sizeof(sec),&sec,sizeof(sec)));
            for(unsigned j=0;j<std::size(programs);++j) {
                const auto& loc=programs[j];
                if(sec.VirtualAddress>loc.rva || UINT64(sec.VirtualAddress)+sec.SizeOfRawData<loc.rva+loc.size)continue;
                bytes[j].resize(loc.size);
                REQUIRE(read(UINT64(sec.PointerToRawData)+loc.rva-sec.VirtualAddress,bytes[j].data(),loc.size));
            }
        }
        for(UINT i=0;i<std::size(programs);++i) {
            const auto* p=Identify(bytes[i].data(),bytes[i].size());
            REQUIRE(p && p->hash==programs[i].hash);
            auto bad=bytes[i];bad.back()^=1;REQUIRE(!Identify(bad.data(),bad.size()));
        }
        return true;
    }
};
struct Layers {
    ComPtr<ID3D11InfoQueue> host;
    ComPtr<ID3D12InfoQueue> native;
    unsigned warnings=0,errors=0;
    bool Enable(bool gbv) {
        const auto get=crew::dx12::Entry<decltype(&D3D12GetDebugInterface)>(crew::post12::Runtime12(),"D3D12GetDebugInterface");
        REQUIRE(get);
        ComPtr<ID3D12Debug> debug;
        HR(get(IID_PPV_ARGS(&debug)));debug->EnableDebugLayer();
        if(gbv) {
            ComPtr<ID3D12Debug1> extended;HR(debug.As(&extended));
            extended->SetEnableGPUBasedValidation(TRUE);
        }
        return true;
    }
    bool Attach(ID3D11Device* device) {
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;ComPtr<ID3D12Device> d12;
        HR(device->QueryInterface(IID_PPV_ARGS(&host)));HR(device->QueryInterface(IID_PPV_ARGS(&dxgi)));
        HR(dxgi->GetAdapter(&adapter));
        const auto create=crew::dx12::Entry<decltype(&D3D12CreateDevice)>(crew::post12::Runtime12(),"D3D12CreateDevice");
        REQUIRE(create);
        HR(create(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&d12)));HR(d12.As(&native));
        return true;
    }
    template<class Message,class Queue>
    bool Check(Queue* queue,const char* name) {
        REQUIRE(!queue->GetNumMessagesDiscardedByMessageCountLimit());
        const auto n=queue->GetNumStoredMessages();
        for(UINT64 i=0;i<n;++i) {
            SIZE_T length=0;HR(queue->GetMessage(i,nullptr,&length));REQUIRE(length>=sizeof(Message));
            std::vector<unsigned char> buf(length);
            auto* m=reinterpret_cast<Message*>(buf.data());HR(queue->GetMessage(i,m,&length));
            if(unsigned(m->Severity)>unsigned(D3D12_MESSAGE_SEVERITY_WARNING))continue;
            std::printf("%s warning/error %u: %s\n",name,unsigned(m->ID),m->pDescription);
            if(unsigned(m->Severity)==unsigned(D3D12_MESSAGE_SEVERITY_WARNING))++warnings;
            else ++errors;
        }
        return true;
    }
    bool Finish(bool gbv) {
        const bool a=Check<D3D11_MESSAGE>(host.Get(),"DX11"),b=Check<D3D12_MESSAGE>(native.Get(),"DX12");
        std::printf("plant12 validation gpu=%d warnings=%u errors=%u\n",gbv,warnings,errors);
        return a && b && !warnings && !errors;
    }
};
struct Observation {
    static inline Survey last;
    static inline Renderer* engine=nullptr;
    static inline Stats lastResult;
    static inline bool authorize=true;
    static inline UINT count=0;
    static inline const char* status=nullptr;
    static bool Capture(Kind kind,const Request& r) noexcept {
        status=last.Observe(kind,r);++count;
        if(engine)return engine->Run(kind,r,{1,[](UINT64) noexcept {return authorize;}},lastResult);
        return false;
    }
};
struct Fixture {
    const Original& code;
    ID3D11Device* d;
    ID3D11DeviceContext* c;
    Kind kind;
    bool deferred=false;
    bool software=false;
    static constexpr UINT width=144,height=96;
    foliage::Shaders programsGS;
    foliage::Renderer wind;
    foliage::Frame frame{};
    ComPtr<ID3D11Buffer> constants[4],records,indices;
    ComPtr<ID3D11ShaderResourceView> instances,texture,windView;
    ComPtr<ID3D11SamplerState> sampler,previous;
    ComPtr<ID3D11RenderTargetView> targetViews[7];
    ComPtr<ID3D11Texture2D> colors[7];
    ComPtr<ID3D11Texture2D> depth,read;
    ComPtr<ID3D11DepthStencilView> target;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11RasterizerState> raster;
    std::shared_ptr<wt::Binding> lease;
    std::shared_ptr<windflow::Grid> grid;
    float corner[4]{-4,0,-4,0},scale[4]{.125f,.125f,1.f/11.f,9.f};
    bool Buffer(const void* bytes,UINT size,UINT bind,ID3D11Buffer** result,UINT stride=0) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=size;desc.BindFlags=bind;
        if(stride){desc.StructureByteStride=stride;desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;}
        const D3D11_SUBRESOURCE_DATA data{bytes,0,0};
        HR(d->CreateBuffer(&desc,&data,result));return true;
    }
    bool GrassData() {
        const UINT map[8]{0,0,0,1,0,2,0,3};
        const float plant[12]{0,0,5,0,.7f,0,.67f,2.3561945f,0,0,0,0};
        const float tint[4]{1,1,1,1},rotation[4]{0,0,0,1};
        const float atlas[12]{0,0,0,0,1,0,0,0,.01f,.01f,.99f,.99f};
        const void* src[]{map,plant,tint,rotation,atlas};
        const UINT strides[]{8,48,16,16,48};
        for(UINT i=0;i<5;++i) {
            ComPtr<ID3D11Buffer> buf;ComPtr<ID3D11ShaderResourceView> v;
            REQUIRE(Buffer(src[i],strides[i]*(i?1:4),D3D11_BIND_SHADER_RESOURCE,&buf,strides[i]));
            HR(d->CreateShaderResourceView(buf.Get(),nullptr,&v));
            c->VSSetShaderResources(i,1,v.GetAddressOf());
        }
        return true;
    }
    bool Texture(bool immutable,UINT variant,ID3D11ShaderResourceView** view) {
        D3D11_TEXTURE2D_DESC t{};t.Width=t.Height=16;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
        t.Format=DXGI_FORMAT_R8G8B8A8_UNORM;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(immutable)t.Usage=D3D11_USAGE_IMMUTABLE;
        const UINT masks[]{0xffffffff,0xff0000ff,0xff00ff00};
        const UINT colours[]{0xf800001f,0xffe0001f,0xf81f001f};
        UINT pixels[16*16]{};
        // The shadow pass writes no colour, only what alpha lets through: each variant has its own hole.
        const UINT holes[]{6,2,11};
        for(UINT i=0;i<256;++i)pixels[i]=((i%16>=holes[variant] && i%16<holes[variant]+3)?0x00ffffff:0xffffffff)&masks[variant];
        ComPtr<ID3D11Texture2D> rgba;
        D3D11_SUBRESOURCE_DATA init{pixels,64,1024};
        if(deferred) {
            t.Format=DXGI_FORMAT_BC1_UNORM;t.Width=t.Height=512;t.MipLevels=10;
            std::vector<UINT> blocks[10];D3D11_SUBRESOURCE_DATA levels[10]{};
            for(UINT i=0;i<10;++i) {
                const auto length=(std::max)(1u,128u>>i);blocks[i].resize(length*length*2);
                for(UINT j=0;j<length*length;++j) {
                    blocks[i][j*2]=colours[variant];
                    blocks[i][j*2+1]=j%length>length/3 && j%length<length/2 ? UINT_MAX : 0x55555555;
                }
                levels[i]={blocks[i].data(),length*8,length*length*8};
            }
            HR(d->CreateTexture2D(&t,levels,&rgba));
        } else HR(d->CreateTexture2D(&t,&init,&rgba));
        D3D11_SHADER_RESOURCE_VIEW_DESC diffuse{};
        diffuse.Format=t.Format;diffuse.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        diffuse.Texture2DArray.ArraySize=1;diffuse.Texture2DArray.MipLevels=deferred?10:1;
        HR(d->CreateShaderResourceView(rgba.Get(),kind==Kind::grass?&diffuse:nullptr,view));
        return true;
    }
    bool Setup() {
        const auto& v=code.bytes[kind==Kind::grass?13:kind==Kind::billboard?9:5];
        const auto& p=code.bytes[kind==Kind::grass?(deferred?10:12):deferred?(kind==Kind::billboard?6:0):2];
        HR(d->CreateVertexShader(v.data(),v.size(),nullptr,&vs));
        HR(d->CreatePixelShader(p.data(),p.size(),nullptr,&ps));
        REQUIRE(!Shader(vs.Get()) && !Shader(ps.Get()));
        Remember(vs.Get(),v.data(),v.size());Remember(ps.Get(),p.data(),p.size());
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
        if(kind==Kind::grass) {
            const D3D11_INPUT_ELEMENT_DESC elements[]{
                {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
                {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0}};
            ComPtr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(elements,2,v.data(),v.size(),&layout));
            c->IASetInputLayout(layout.Get());
            float vertices[24]{};ComPtr<ID3D11Buffer> stream;UINT vertexStride=24,zero=0;
            REQUIRE(Buffer(vertices,sizeof vertices,D3D11_BIND_VERTEX_BUFFER,&stream));
            c->IASetVertexBuffers(0,1,stream.GetAddressOf(),&vertexStride,&zero);
        }
        REQUIRE(programsGS.Build());
        float sys[38][4]{};
        for(int j=0;j<4;++j)for(auto block:{0,4,8})sys[block+j][j]=1.f;
        float world[3][4]{{1},{0,1},{0,0,1}};
        float info[4][4]{{1,1,1,1},{1,1,0,0}};
        if(kind==Kind::grass) {
            sys[8][0]=sys[9][1]=sys[11][3]=10.f;sys[10][2]=1.f;sys[21][1]=-1;
            info[0][0]=0;info[1][0]=info[1][2]=0;info[2][0]=100;info[2][1]=10;
        }
        REQUIRE(Buffer(sys,sizeof sys,D3D11_BIND_CONSTANT_BUFFER,&constants[0]));
        REQUIRE(Buffer(world,sizeof world,D3D11_BIND_CONSTANT_BUFFER,&constants[1]));
        REQUIRE(Buffer(info,sizeof info,D3D11_BIND_CONSTANT_BUFFER,&constants[2]));
        REQUIRE(Buffer(info,16,D3D11_BIND_CONSTANT_BUFFER,&constants[3]));
        for(UINT i=0;i<3;++i)c->VSSetConstantBuffers(i,1,constants[i].GetAddressOf());
        c->PSSetConstantBuffers(2,1,constants[3].GetAddressOf());
        c->PSSetConstantBuffers(0,1,constants[0].GetAddressOf());
        float table[6][20]{};
        for(UINT i=0;i<4;++i) {
            auto* a=table[i+1];
            a[1]=kind==Kind::billboard?-.54f:0.f;a[2]=.3f;a[6]=1.f;
            a[8]=(i&1?.95f:.05f)+(i&2?1.f:0.f);
            a[9]=.74f;a[10]=(i&1?1.f:-1.f)*(kind==Kind::billboard?1.27f:.91f);
            a[11]=kind==Kind::billboard?(i&2?1.14f:0.f):(i&2?.8f:-.8f);
            for(UINT j=12;j<16;++j)a[j]=1.f;
        }
        REQUIRE(Buffer(table,sizeof table,D3D11_BIND_SHADER_RESOURCE,&records,80));
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;view.BufferEx.FirstElement=1;view.BufferEx.NumElements=4;
        HR(d->CreateShaderResourceView(records.Get(),&view,&instances));c->VSSetShaderResources(0,1,instances.GetAddressOf());
        if(kind==Kind::grass)REQUIRE(GrassData());
        const UINT16 order[]{3,2,0,1,2,3};
        REQUIRE(Buffer(order,sizeof order,D3D11_BIND_INDEX_BUFFER,&indices));
        c->IASetIndexBuffer(indices.Get(),DXGI_FORMAT_R16_UINT,4);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        REQUIRE(Texture(false,0,&texture));
        c->PSSetShaderResources(0,1,texture.GetAddressOf());
        D3D11_SAMPLER_DESC filter{};filter.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        filter.AddressU=filter.AddressV=filter.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        filter.MaxAnisotropy=1;filter.ComparisonFunc=D3D11_COMPARISON_NEVER;
        HR(d->CreateSamplerState(&filter,&sampler));c->PSSetSamplers(0,1,sampler.GetAddressOf());
        filter.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
        HR(d->CreateSamplerState(&filter,&previous));c->GSSetSamplers(7,1,previous.GetAddressOf());
        D3D11_TEXTURE2D_DESC t{};t.MipLevels=t.SampleDesc.Count=1;
        t.Format=DXGI_FORMAT_R32_TYPELESS;t.Width=width;t.Height=height;t.ArraySize=3;
        t.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        HR(d->CreateTexture2D(&t,nullptr,&depth));
        D3D11_DEPTH_STENCIL_VIEW_DESC z{};z.Format=DXGI_FORMAT_D32_FLOAT;
        z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DARRAY;z.Texture2DArray.FirstArraySlice=1;z.Texture2DArray.ArraySize=1;
        HR(d->CreateDepthStencilView(depth.Get(),&z,&target));
        const DXGI_FORMAT formats[]{DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,
            DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT};
        D3D11_TEXTURE2D_DESC m=t;
        m.ArraySize=1;m.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;m.MiscFlags=crew::post12::kSharedFlags;
        ID3D11RenderTargetView* targets[7]{};
        const UINT count=deferred?7:1;
        for(UINT i=0;i<count;++i) {
            m.Format=deferred?formats[i]:DXGI_FORMAT_R8G8B8A8_UNORM;
            HR(d->CreateTexture2D(&m,nullptr,&colors[i]));HR(d->CreateRenderTargetView(colors[i].Get(),nullptr,&targetViews[i]));
            REQUIRE(crew::post12::AttachShared(colors[i].Get()));
            targets[i]=targetViews[i].Get();
        }
        c->OMSetRenderTargets(count,targets,target.Get());
        D3D11_BLEND_DESC blend=CD3D11_BLEND_DESC(D3D11_DEFAULT);
        blend.IndependentBlendEnable=1;
        for(UINT i=0;i<5;++i) {
            auto& targetBlend=blend.RenderTarget[i];targetBlend.BlendEnable=TRUE;
            targetBlend.SrcBlend=D3D11_BLEND_SRC_ALPHA;targetBlend.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
        }
        for(UINT i=5;i<8;++i)blend.RenderTarget[i].RenderTargetWriteMask=0;
        ComPtr<ID3D11BlendState> state;
        HR(d->CreateBlendState(&blend,&state));c->OMSetBlendState(state.Get(),nullptr,UINT_MAX);
        t.BindFlags=0;t.Usage=D3D11_USAGE_STAGING;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;t.ArraySize=1;
        HR(d->CreateTexture2D(&t,nullptr,&read));
        auto rd=CD3D11_RASTERIZER_DESC(D3D11_DEFAULT);rd.CullMode=D3D11_CULL_NONE;
        HR(d->CreateRasterizerState(&rd,&raster));c->RSSetState(raster.Get());
        const D3D11_VIEWPORT viewport{0,0,float(width),float(height),0.f,1.f};c->RSSetViewports(1,&viewport);
        grid=std::make_shared<windflow::Grid>();grid->serial=9;grid->nx=grid->nz=4;
        grid->dx=grid->dz=2;grid->minX=grid->minZ=-4;
        grid->values.resize(16*11);
        for(UINT i=16;i<grid->values.size();++i)grid->values[i]={9,0,.2f,1};
        D3D11_TEXTURE3D_DESC w{};w.Width=w.Height=4;w.Depth=11;w.MipLevels=1;
        w.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;w.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture3D> volume;
        D3D11_SUBRESOURCE_DATA init{grid->values.data(),64,256};
        HR(d->CreateTexture3D(&w,&init,&volume));HR(d->CreateShaderResourceView(volume.Get(),nullptr,&windView));
        frame.time=2.f;frame.active=1.f;
        return true;
    }
    void Publish(UINT64 serial,bool source=true) {
        wt::Publish(lease,wt::Epoch(),c,windView.Get(),sampler.Get(),corner,scale,serial,frame.time,source?grid:nullptr);
    }
    bool Snapshot(std::vector<float>& data) {
        c->CopySubresourceRegion(read.Get(),0,0,0,0,depth.Get(),1,nullptr);
        D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(read.Get(),0,D3D11_MAP_READ,0,&m));
        data.resize(width*height);
        for(UINT y=0;y<height;++y)std::memcpy(data.data()+y*width,static_cast<BYTE*>(m.pData)+y*m.RowPitch,width*4);
        c->Unmap(read.Get(),0);
        return true;
    }
    bool Draw(UINT64 version,bool matching,std::vector<float>& data) {
        Receiver out{kind,&Observation::Capture};const auto before=Observation::count;
        c->ClearDepthStencilView(target.Get(),D3D11_CLEAR_DEPTH,1.f,0);
        REQUIRE(wind.Draw(c,4,0,0,2,programsGS,frame,version,kind!=Kind::grass,&out));
        REQUIRE(!out.handled && Observation::count==before+1 && Observation::status);
        const auto& s=Observation::last;
        REQUIRE(s.wind.matching==matching && s.system && s.windBuffer && s.geometry && s.shader && !s.predicate);
        REQUIRE(!std::strcmp(Observation::status,matching?"observed":"volume"));
        REQUIRE(s.depth==DXGI_FORMAT_D32_FLOAT && s.slice==1 && s.w==width && s.h==height && s.samples==1);
        REQUIRE(s.indices==4 && s.offset==4 && s.indexFormat==DXGI_FORMAT_R16_UINT && s.indexSize==12);
        REQUIRE(s.strides[0]==(kind==Kind::grass?8u:80u) && s.elements[0]==4 && s.gsCB[1]==sizeof(frame)+32);
        ComPtr<ID3D11GeometryShader> after;
        ComPtr<ID3D11ShaderResourceView> view;
        ComPtr<ID3D11SamplerState> filter;
        c->GSGetShader(&after,nullptr,nullptr);c->GSGetShaderResources(7,1,&view);c->GSGetSamplers(7,1,&filter);
        REQUIRE(!after && !view && filter.Get()==previous.Get());
        return Snapshot(data);
    }
    bool Step(Renderer& renderer,UINT version,const char* expected,bool use12,std::vector<BYTE>& result) {
        D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};
        ComPtr<ID3D11Query> pipeline;
        if(software)HR(d->CreateQuery(&q,&pipeline));
        const float clear[4]{.37f,.62f,.3f,1.f};
        for(auto& rt:targetViews)if(rt)c->ClearRenderTargetView(rt.Get(),clear);
        c->ClearDepthStencilView(target.Get(),D3D11_CLEAR_DEPTH,1.f,0);
        Receiver out{kind,&Observation::Capture};Observation::engine=&renderer;
        if(software)c->Begin(pipeline.Get());
        REQUIRE(wind.Draw(c,4,0,0,2,programsGS,frame,version,kind!=Kind::grass,&out));
        if(software)c->End(pipeline.Get());
        Observation::engine=nullptr;
        const auto& s=Observation::lastResult;
        const auto* name=s.failure?s.failure:s.original?"proof":"native";
        std::printf("plant12 site=%X colours=%u direct=%d native=%d proof=%d approved=%d bytes=%llu "
                    "depth=%llu/%llu mask=%llu/%llu uploaded=%d status=%s hr=%08lX\n",sites[unsigned(kind)],s.rtvs,
                    s.direct,s.committed,s.original,s.approved,s.compared,s.depthChanged,s.depthDifferent,
                    s.maskChanged,s.maskDifferent,s.uploaded,name,s.hr);
        REQUIRE(!std::strcmp(name,expected) && s.committed==use12 && out.handled==(s.original || s.committed));
        REQUIRE(!s.original || s.Exact());
        if(use12)REQUIRE(!s.compared && s.direct && s.executed && s.approved && !s.original);
        std::vector<float> z;REQUIRE(Snapshot(z));
        result.resize(z.size()*4);std::memcpy(result.data(),z.data(),result.size());
        for(auto& color:colors)if(color) {
            auto desc=D3D11_TEXTURE2D_DESC{};color->GetDesc(&desc);
            desc.MiscFlags=desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> stage;HR(d->CreateTexture2D(&desc,nullptr,&stage));
            c->CopyResource(stage.Get(),color.Get());D3D11_MAPPED_SUBRESOURCE m{};
            HR(c->Map(stage.Get(),0,D3D11_MAP_READ,0,&m));
            const UINT row=width*(desc.Format==DXGI_FORMAT_R16G16B16A16_FLOAT?8:4);
            for(UINT j=0;j<height;++j) {
                const BYTE* bytes=static_cast<const BYTE*>(m.pData)+m.RowPitch*j;
                result.insert(result.end(),bytes,bytes+row);
            }
            c->Unmap(stage.Get(),0);
        }
        if(software) {
            D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};
            REQUIRE(c->GetData(pipeline.Get(),&stats,sizeof stats,0)==S_OK);
            REQUIRE(use12?(!stats.IAVertices && !stats.GSInvocations && !stats.PSInvocations):
                          (stats.IAVertices==4 && stats.GSInvocations && stats.PSInvocations));
        }
        ComPtr<ID3D11ShaderResourceView> view;c->GSGetShaderResources(7,1,&view);REQUIRE(!view);
        ComPtr<ID3D11SamplerState> samplerAfter;c->GSGetSamplers(7,1,&samplerAfter);
        REQUIRE(samplerAfter.Get()==previous.Get());
        return true;
    }
    bool Materials() {
        Renderer renderer;
        ComPtr<ID3D11ShaderResourceView> A,B,D;
        REQUIRE(Texture(true,1,&A) && Texture(true,2,&B) && Texture(false,0,&D));
        std::vector<BYTE> a,b,dPixels,out;
        const auto draw=[&](ID3D11ShaderResourceView* view,const char* expected,bool use12,std::vector<BYTE>& pixels) {
            c->PSSetShaderResources(0,1,&view);
            return Step(renderer,20,expected,use12,pixels);
        };
        Publish(grid->serial,false);
        REQUIRE(draw(A.Get(),"volume",false,a));
        REQUIRE(draw(B.Get(),"volume",false,b));
        REQUIRE(draw(D.Get(),"volume",false,dPixels));
        REQUIRE(a!=b && a!=dPixels && b!=dPixels);
        Publish(grid->serial);
        // B straight after the first A: that is when a pooled copy of A would be taken and overwritten.
        REQUIRE(draw(A.Get(),"proof",false,out) && out==a && Observation::lastResult.materialCopied);
        REQUIRE(draw(B.Get(),"native",true,out) && out==b && Observation::lastResult.materialCopied);
        REQUIRE(draw(A.Get(),"native",true,out) && out==a && !Observation::lastResult.materialCopied);
        REQUIRE(draw(D.Get(),"native",true,out) && out==dPixels && Observation::lastResult.materialCopied);
        REQUIRE(draw(A.Get(),"native",true,out) && out==a && !Observation::lastResult.materialCopied);
        REQUIRE(draw(D.Get(),"native",true,out) && out==dPixels && Observation::lastResult.materialCopied);
        REQUIRE(draw(B.Get(),"native",true,out) && out==b && !Observation::lastResult.materialCopied);
        c->PSSetShaderResources(0,1,texture.GetAddressOf());
        return true;
    }
    bool Batch() {
        Renderer renderer;
        std::vector<BYTE> first,second,original;
        Publish(grid->serial);
        REQUIRE(Step(renderer,6,"proof",false,first) && Observation::lastResult.uploaded);
        REQUIRE(Step(renderer,6,"native",true,second) && !Observation::lastResult.uploaded && second==first);
        Publish(grid->serial,false);
        REQUIRE(Step(renderer,7,"volume",false,original) && original==first);
        grid=std::make_shared<windflow::Grid>(*grid);++grid->serial;
        for(UINT i=16;i<grid->values.size();++i)grid->values[i].x=-7;
        ComPtr<ID3D11Resource> resource;windView->GetResource(&resource);
        c->UpdateSubresource(resource.Get(),0,nullptr,grid->values.data(),64,256);
        Publish(grid->serial);
        REQUIRE(Step(renderer,8,"native",true,second) && Observation::lastResult.uploaded && second!=first);
        Publish(grid->serial,false);
        REQUIRE(Step(renderer,9,"volume",false,original) && original==second);
        Publish(grid->serial);
        Observation::authorize=false;
        REQUIRE(Step(renderer,10,"inactive",false,original) && original==second);
        Observation::authorize=true;
        renderer.Reset();
        REQUIRE(Step(renderer,11,"proof",false,original) && original==second);
        // A missing alias in the middle of a valid set cannot publish
        // the leading attachments or issue an extra geometry submission.
        const UINT absent=deferred?3u:0u;
        D3D11_TEXTURE2D_DESC desc{};colors[absent]->GetDesc(&desc);desc.MiscFlags=0;
        HR(d->CreateTexture2D(&desc,nullptr,colors[absent].ReleaseAndGetAddressOf()));
        HR(d->CreateRenderTargetView(colors[absent].Get(),nullptr,targetViews[absent].ReleaseAndGetAddressOf()));
        ID3D11RenderTargetView* changed[7]{};
        for(UINT i=0;i<7;++i)changed[i]=targetViews[i].Get();
        c->OMSetRenderTargets(deferred?7:1,changed,target.Get());
        REQUIRE(Step(renderer,12,"unshared MRT",false,original) && original==second && !Observation::lastResult.executed);
        return true;
    }
    bool Test() {
        REQUIRE(Setup());
        std::vector<float> still,flow,again;
        Publish(grid->serial);
        const auto held=wt::Read(c,frame.time);
        REQUIRE(held && held->volume==grid && Draw(1,true,flow));
        Publish(grid->serial+1);
        REQUIRE(!lease->volume && held!=lease && held->volume==grid && held->serial==grid->serial);
        REQUIRE(Draw(2,false,again) && flow==again);
        Publish(grid->serial,false);
        REQUIRE(Draw(3,false,again) && flow==again);
        Publish(grid->serial);
        REQUIRE(Draw(4,true,again) && flow==again);
        corner[0]+=16.f;Publish(grid->serial);
        REQUIRE(Draw(4,false,again)); // previously uploaded b13 has a different local origin
        corner[0]-=16.f;
        wt::Invalidate();REQUIRE(!wt::Read(c,frame.time));
        REQUIRE(Draw(5,false,still) && still!=flow);
        UINT alive=0,moved=0;
        for(UINT i=0;i<flow.size();++i){alive+=flow[i]!=1.f;moved+=flow[i]!=still[i];}
        std::printf("plant12 site=%X shaded=%u windChange=%u stale=3 epoch=1\n",sites[unsigned(kind)],alive,moved);
        REQUIRE(alive && moved && alive<width*height);
        REQUIRE(Materials());
        REQUIRE(Batch());c->ClearState();return true;
    }
};
}
int main(int argc,char** argv) {
    if(!Contracts())return 1;
    if(argc==1){std::puts("plant12 contracts passed");return 0;}
    bool matrix=false,debug=false,gbv=false;
    if(argc<3 || (std::strcmp(argv[1],"--warp") && std::strcmp(argv[1],"--hardware")))return 2;
    for(int i=3;i<argc;++i) {
        if(!std::strcmp(argv[i],"--matrix"))matrix=true;
        else if(!std::strcmp(argv[i],"--sdk"))debug=true;
        else if(!std::strcmp(argv[i],"--gbv"))gbv=debug=true;
        else return 2;
    }
    Original original;
    if(!original.Load(argv[2]))return 3;
    Layers layers;
    if(debug && !layers.Enable(gbv))return 5;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> dc;
    const auto driver=!std::strcmp(argv[1],"--warp") ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
    const D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
    if(FAILED(D3D11CreateDevice(nullptr,driver,nullptr,debug?D3D11_CREATE_DEVICE_DEBUG:0,
                                &level,1,D3D11_SDK_VERSION,&device,nullptr,&dc)))return debug?5:77;
    if(debug && !layers.Attach(device.Get()))return 5;
    bool ok=true;
    for(auto kind:{Kind::grass,Kind::billboard,Kind::leaf})for(auto deferred:{true,false}) {
        if(!ok || (!matrix && (!deferred || kind!=Kind::billboard)))continue;
        Fixture f{original,device.Get(),dc.Get(),kind,deferred,driver==D3D_DRIVER_TYPE_WARP};
        if(!f.Test()){ok=false;break;}
    }
    dc->ClearState();dc->Flush();
    const bool clean=!debug || layers.Finish(gbv);
    return ok && clean?0:6;
}
