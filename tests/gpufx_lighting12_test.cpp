// Driver-independent contracts by default. --warp and --hardware read
// only identifying spans and the three lighting programs from the user's local PE, never executing the DLL.
#include "gpufx/gpufx_lighting12.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
using namespace crew::lighting12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("lighting12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("lighting12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
bool Contracts() {
    Command c{};c.x=240;c.y=135;c.z=1;
    REQUIRE(c.Covers(3840,2160) && c.Covers(3825,2159));
    REQUIRE(!c.Covers(3824,2159) && !c.Covers(3840,2161) && !c.Covers(0,0));
    c.z=2;REQUIRE(!c.Covers(3840,2160));
    c.z=1;c.kind=Program(3);REQUIRE(!c.Covers(3840,2160));
    Plan p;
    REQUIRE(p.AddConstant(0,768,0,48,38));
    REQUIRE(p.AddConstant(1,512,0,4096,25));
    REQUIRE(p.AddConstant(2,512,16,16,4));
    REQUIRE(p.cb[0].bytes==608 && p.cb[0].stride==768 && p.cb[1].dst==768 && p.cb[2].src==256);
    REQUIRE(!p.AddConstant(2,512,16,16,4));
    REQUIRE(!Plan{}.AddConstant(0,512,0,32,38));
    REQUIRE(!Plan{}.AddConstant(0,512,1,16,4));
    REQUIRE(!Plan{}.AddConstant(0,512,16,8,16));
    REQUIRE(!Plan{}.AddConstant(2,64,0xffffffff,4,4));
    REQUIRE(!Plan{}.AddConstant(3,64,0,4,4));
    for(UINT i=0;i<5;++i) {
        auto n=strides[i];
        REQUIRE(p.AddStructured(i,260*n,3,256,n));
        const auto& range=p.srv[i];
        REQUIRE(range.src==n*3 && range.dst%n==0 && range.dst%16==0 && range.bytes==n*256);
        REQUIRE(!p.AddStructured(i,260*n,3,256,n));
        REQUIRE(!Plan{}.AddStructured(i,260*n,5,256,n));
        REQUIRE(!Plan{}.AddStructured(i,260*n,0,0xffffffff,n));
        REQUIRE(!Plan{}.AddStructured(i,260*n,0,2,0));
    }
    REQUIRE(p.Tiles()>1 && p.Tiles()*tileBytes>=p.used && (p.Tiles()-1)*tileBytes<p.used);
    REQUIRE(!Plan{}.AddStructured(0,80*104858u,0,104858u,80));
    REQUIRE(!Plan{}.AddStructured(5,80,0,1,80));
    Stats s{};s.w=3840;s.h=2160;s.original=true;s.compared=66355200;
    REQUIRE(!s.Exact());s.changed=4;REQUIRE(s.Exact());
    s.different=1;REQUIRE(!s.Exact());s.different=0;--s.compared;REQUIRE(!s.Exact());
    Diagnosis late;
    for(unsigned i=0;i<100;++i)late.Observe(i,1,i%3,0x3c00,0x3c01);
    late.Observe(912,104,2,0x3c00,0x3c16);
    bool peak=false;
    for(const auto& v:late.samples)if(v.x==912 && v.y==104 && v.channel==2 && v.ulp==22)peak=true;
    REQUIRE(peak && late.maxUlp==22);
    Renderer engine;
    REQUIRE(!engine.Run(nullptr,c,s) && !s.committed && !s.original && s.failure);
    Diagnosis diff;
    diff.Observe(0,0,0,0x0000,0x8000);
    diff.Observe(1,0,1,0x3c00,0x3c01);
    diff.Observe(1,0,2,0xbc00,0xbbff);
    diff.Observe(1,0,3,0x7e02,0x7e40);
    diff.Observe(1,0,3,0x8001,0x0001);
    diff.Observe(1,0,3,0x3c00,0x3c00);
    REQUIRE(diff.halves==5 && diff.zero==1 && diff.adjacent==2 && diff.maxUlp==2 &&
            diff.nonfinite==1 && diff.subnormal==1 && diff.channels[3]==2 && diff.samples[1].candidate==0x3c01);
    const Code code{0,3,0x1A47E90B};REQUIRE(code.Matches("abc") && !code.Matches("abd"));
    return true;
}
struct Original {
    std::vector<unsigned char> bytes[3];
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
        UINT verified=0;
        for(UINT i=0;i<pe.FileHeader.NumberOfSections;++i) {
            IMAGE_SECTION_HEADER sec{};
            REQUIRE(read(UINT64(dos.e_lfanew)+sizeof(pe)+i*sizeof(sec),&sec,sizeof(sec)));
            for(const auto& loc:checks) {
                if(sec.VirtualAddress>loc.rva || UINT64(sec.VirtualAddress)+sec.SizeOfRawData<loc.rva+loc.size)continue;
                std::vector<unsigned char> span(loc.size);
                REQUIRE(read(UINT64(sec.PointerToRawData)+loc.rva-sec.VirtualAddress,span.data(),loc.size));
                REQUIRE(loc.Matches(span.data()));++verified;
            }
            for(unsigned j=0;j<3;++j) {
                const auto& loc=programs[j];
                if(sec.VirtualAddress>loc.rva || UINT64(sec.VirtualAddress)+sec.SizeOfRawData<loc.rva+loc.size)continue;
                bytes[j].resize(loc.size);
                REQUIRE(read(UINT64(sec.PointerToRawData)+loc.rva-sec.VirtualAddress,bytes[j].data(),loc.size));
            }
        }
        REQUIRE(verified==sizeof(checks)/sizeof(checks[0]));
        for(unsigned i=0;i<3;++i)if(bytes[i].size()!=programs[i].size || !programs[i].Matches(bytes[i].data()))return false;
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
        std::printf("lighting12 validation gpu=%d warnings=%u errors=%u\n",gbv,warnings,errors);
        return a && b && !warnings && !errors;
    }
};

struct Image {
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11ShaderResourceView> texture;
    ComPtr<ID3D11UnorderedAccessView> store;
    ComPtr<ID3D11RenderTargetView> clear;
    ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID3D11RenderTargetView> levels[4];
    bool Init(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,bool shared,bool output=false) {
        D3D11_TEXTURE2D_DESC t{};t.Width=w;t.Height=h;t.Format=format;
        t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
        t.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        if(output)t.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;
        if(shared)t.MiscFlags=crew::post12::kSharedFlags;
        HR(d->CreateTexture2D(&t,nullptr,&image));HR(d->CreateShaderResourceView(image.Get(),nullptr,&texture));
        if(output)HR(d->CreateUnorderedAccessView(image.Get(),nullptr,&store));
        HR(d->CreateRenderTargetView(image.Get(),nullptr,&clear));
        return !shared || crew::post12::AttachShared(image.Get());
    }
    bool Array(ID3D11Device* d,bool env) {
        D3D11_TEXTURE2D_DESC t{};t.Width=t.Height=16;
        t.MipLevels=env?5u:1u;t.ArraySize=env?12u:3u;t.SampleDesc.Count=1;
        t.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        t.Format=env?DXGI_FORMAT_R16G16B16A16_FLOAT:DXGI_FORMAT_R32_TYPELESS;
        if(env)t.MiscFlags=D3D11_RESOURCE_MISC_TEXTURECUBE;
        else t.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        HR(d->CreateTexture2D(&t,nullptr,&image));
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.ViewDimension=env?D3D11_SRV_DIMENSION_TEXTURECUBEARRAY:D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        srv.Format=env?t.Format:DXGI_FORMAT_R32_FLOAT;
        if(env)srv.TextureCubeArray={0,t.MipLevels,6,1};
        else srv.Texture2DArray={0,1,1,2};
        HR(d->CreateShaderResourceView(image.Get(),&srv,&texture));
        if(!env) {
            D3D11_DEPTH_STENCIL_VIEW_DESC ds{};ds.Format=DXGI_FORMAT_D32_FLOAT;
            ds.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
            ds.Texture2DArray={0,0,t.ArraySize};HR(d->CreateDepthStencilView(image.Get(),&ds,&depth));
            return true;
        }
        D3D11_RENDER_TARGET_VIEW_DESC rt{};rt.Format=srv.Format;
        rt.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        rt.Texture2DArray={0,0,t.ArraySize};
        HR(d->CreateRenderTargetView(image.Get(),&rt,&clear));
        for(UINT i=1;i<t.MipLevels;++i){rt.Texture2DArray.MipSlice=i;HR(d->CreateRenderTargetView(image.Get(),&rt,&levels[i-1]));}
        return true;
    }
    bool Blocks(ID3D11Device* d,DXGI_FORMAT format) {
        D3D11_TEXTURE2D_DESC t{};
        t.Format=format;t.Width=t.Height=16;t.ArraySize=12;t.MipLevels=5;t.SampleDesc.Count=1;
        t.BindFlags=D3D11_BIND_SHADER_RESOURCE;t.MiscFlags=D3D11_RESOURCE_MISC_TEXTURECUBE;
        t.Usage=D3D11_USAGE_IMMUTABLE;
        const UINT block=format==DXGI_FORMAT_BC1_UNORM?8u:16u;
        D3D11_SUBRESOURCE_DATA initial[60]{};
        BYTE raw[60][4*4*16]{};
        for(UINT i=0;i<60;++i) {
            const auto width=(std::max)(1u,4u>>(i%5));
            auto* p=raw[i];
            for(UINT n=0;n<width*width;++n,p+=block) {
                if(format==DXGI_FORMAT_BC6H_UF16)continue;
                if(block==16)p[0]=0xff;
                p[block-8]=BYTE(17*(i/5));p[block-7]=BYTE(255-23*(i%5));
                p[block-6]=0x0f;p[block-5]=0x10;
            }
            initial[i]={raw[i],width*block,width*width*block};
        }
        HR(d->CreateTexture2D(&t,initial,&image));
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=format;srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
        srv.TextureCubeArray={0,5,6,1};HR(d->CreateShaderResourceView(image.Get(),&srv,&texture));
        return true;
    }
    void Set(ID3D11DeviceContext* dc,float x,float y=0,float z=0,float w=1) {
        if(depth){dc->ClearDepthStencilView(depth.Get(),D3D11_CLEAR_DEPTH,x,0);return;}
        if(!clear)return;
        float rgba[4]={x,y,z,w};dc->ClearRenderTargetView(clear.Get(),rgba);
        for(const auto& v:levels)if(v){rgba[1]+=.1f;dc->ClearRenderTargetView(v.Get(),rgba);}
    }
};
struct Lamps {
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> view;
    std::vector<UINT> data;
    UINT stride=0,elements=0,first=0;
    bool Init(ID3D11Device* device,UINT slot,bool subrange) {
        first=subrange?2u:0u;
        stride=strides[slot];elements=slot==0?(subrange?15625u:1u):slot==1?2048u:128u;
        D3D11_BUFFER_DESC b{};
        b.ByteWidth=stride*(elements+first+UINT(subrange));b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        b.StructureByteStride=stride;b.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        data.assign(b.ByteWidth/4,0);
        D3D11_SUBRESOURCE_DATA initial{data.data(),0,0};
        HR(device->CreateBuffer(&b,&initial,&buffer));
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        if(subrange){v.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;v.Buffer={first,elements};}
        else {v.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;v.BufferEx={first,elements,0};}
        HR(device->CreateShaderResourceView(buffer.Get(),&v,&view));
        return true;
    }
    UINT* At(UINT i) {return &data[(i+first)*(stride/4)];}
    void Set(ID3D11DeviceContext* dc) {dc->UpdateSubresource(buffer.Get(),0,nullptr,data.data(),0,0);}
};
constexpr DXGI_FORMAT f26=DXGI_FORMAT_R11G11B10_FLOAT,f10=DXGI_FORMAT_R16G16B16A16_FLOAT;
struct Fixture {
    const Original& code;
    ID3D11Device* d;
    ID3D11DeviceContext* dc;
    UINT w,h;
    bool shared;
    ComPtr<ID3D11ComputeShader> shaders[3];
    ComPtr<ID3D11Buffer> cb[3];
    ComPtr<ID3D11SamplerState> samplers[2];
    ComPtr<ID3D11Query> query;
    ComPtr<ID3D11DeviceContext1> ranges;
    ComPtr<ID3D11Texture2D> staging[2];
    Image input[16],target,stock;
    Lamps light[5];
    Fixture(const Original& programs_,ID3D11Device* device,ID3D11DeviceContext* context,UINT x,UINT y,bool direct):
            code(programs_),d(device),dc(context),w(x),h(y),shared(direct){}
    bool Init() {
        if(w%16)HR(dc->QueryInterface(IID_PPV_ARGS(&ranges)));
        constexpr DXGI_FORMAT formats[]={f26,f26,f10,DXGI_FORMAT_R16G16_FLOAT,f10,f26,f26};
        for(UINT i=0;i<7;++i)REQUIRE(input[i].Init(d,w,h,formats[i],shared));
        REQUIRE(input[8].Array(d,true) && input[9].Init(d,w/2,h/2,DXGI_FORMAT_R16G16_FLOAT,false) &&
                input[15].Array(d,false));
        REQUIRE(target.Init(d,w,h,f10,shared,true) && stock.Init(d,w,h,f10,false,true));
        for(UINT i=0;i<3;++i) {
            HR(d->CreateComputeShader(code.bytes[i].data(),code.bytes[i].size(),nullptr,&shaders[i]));
            D3D11_BUFFER_DESC b{};b.ByteWidth=i==2?(ranges?512u:80u):i==1?400u:608u;
            b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            if(i==2 && ranges){b.Usage=D3D11_USAGE_DYNAMIC;b.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;}
            HR(d->CreateBuffer(&b,nullptr,&cb[i]));
        }
        for(UINT i=0;i<5;++i)REQUIRE(light[i].Init(d,i,bool(ranges)));
        D3D11_TEXTURE2D_DESC t{};target.image->GetDesc(&t);
        t.BindFlags=0;t.MiscFlags=0;t.Usage=D3D11_USAGE_STAGING;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(UINT i=0;i<2;++i){
            D3D11_SAMPLER_DESC sample{};
            sample.AddressU=sample.AddressV=sample.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
            sample.ComparisonFunc=D3D11_COMPARISON_NEVER;
            sample.MinLOD=0;sample.MaxLOD=FLT_MAX;sample.MaxAnisotropy=1;
            sample.Filter=i?D3D11_FILTER_MIN_MAG_MIP_POINT:D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            HR(d->CreateSamplerState(&sample,&samplers[i]));
            HR(d->CreateTexture2D(&t,nullptr,&staging[i]));
        }
        D3D11_QUERY_DESC desc{D3D11_QUERY_PIPELINE_STATISTICS,0};
        HR(d->CreateQuery(&desc,&query));
        return true;
    }
    static void Bits(float& f,UINT i){std::memcpy(&f,&i,4);}
    bool Fill(UINT frame,bool sky,bool projected=false) {
        dc->ClearState();
        target.Set(dc,-4,-2,-1,-1);
        input[0].Set(dc,.6f,.1f*float(frame+1),.2f);
        input[1].Set(dc,.2f,.5f,.3f);
        input[2].Set(dc,0,0,-1);
        input[3].Set(dc,.2f,.6f);
        input[4].Set(dc,.15f,.35f,sky?65504.f:1.5f);
        input[5].Set(dc,.2f,.65f,.8f);
        input[6].Set(dc,.05f,.04f,.03f);
        input[8].Set(dc,.1f,.25f,.1f);
        input[9].Set(dc,.5f);
        input[15].Set(dc,.8f);
        float values[3][256]{};
        auto& g=values[0];
        g[16]=g[21]=g[26]=g[31]=1;
        g[21*4+2]=1;
        g[22*4]=g[22*4+1]=g[22*4+2]=.4f;
        g[23*4]=g[23*4+1]=g[23*4+2]=.1f;
        g[33*4]=.2f;g[33*4+1]=.3f;g[33*4+2]=.25f;g[33*4+3]=.4f;
        g[34*4]=.01f;g[34*4+2]=1;g[34*4+3]=.02f;g[35*4+1]=1;
        g[35*4+3]=sky?1.f:0.f;
        auto& l=values[1];
        for(unsigned i:{0u,36u}) {
            l[i]=l[i+5]=l[i+10]=l[i+15]=1;
            l[i+16]=l[i+21]=.01f;l[i+26]=.25f;l[i+31]=1;
            l[i+32]=100;l[i+33]=.001f;l[i+34]=.25f;
        }
        if(projected) {
            l[0]=.9123f;l[1]=.34567f;l[2]=.025f;l[4]=-.31123f;l[5]=.9032f;l[6]=.12f;
            l[16]=.853f;l[17]=.1123f;l[18]=.1031f;l[20]=.0003f;l[21]=.7312f;l[22]=.00231f;
            g[88]=.7f;g[89]=.35f;g[90]=.571f;g[92]=.2119f;
        }
        Bits(l[76],1);Bits(l[77],1);
        l[80]=.125f*(frame+1);l[81]=.875f;l[82]=.25f;
        l[92+3]=.5f;l[96+3]=1;
        auto& env=values[2];
        for(unsigned i=0;i<3;++i){env[i+4]=.1f;env[i+8]=10;Bits(env[i+12],1);}
        for(unsigned i=0;i<2;++i)dc->UpdateSubresource(cb[i].Get(),0,nullptr,values[i],0,0);
        if(ranges){
            D3D11_MAPPED_SUBRESOURCE mapped{};HR(dc->Map(cb[2].Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped));
            std::memset(mapped.pData,0,512);
            std::memcpy(static_cast<BYTE*>(mapped.pData)+256,env,64);
            dc->Unmap(cb[2].Get(),0);
        } else dc->UpdateSubresource(cb[2].Get(),0,nullptr,env,0,0);
        light[0].At(0)[16]=1;
        const float lamp[16]={.2f,.2f,.4f,80,.05f*(frame+1),.1f,.3f,1.f/80,0,0,0,0,0,0,1.f,2.f};
        std::memcpy(light[1].At(0),lamp,sizeof lamp);
        for(unsigned i=2;i<5;++i)for(UINT n=0;n<128;++n){
            light[i].At(n)[0]=1;light[i].At(n)[64]=1;
        }
        for(auto& lampData:light)lampData.Set(dc);
        return true;
    }
    Command Bind(Program p,Image& out) {
        dc->ClearState();
        auto* shader=shaders[unsigned(p)].Get();
        dc->CSSetShader(shader,nullptr,0);
        for(unsigned i=0;i<3;++i)dc->CSSetConstantBuffers(constants[i],1,cb[i].GetAddressOf());
        if(ranges){
            const UINT first=16,count=16;
            ranges->CSSetConstantBuffers1(10,1,cb[2].GetAddressOf(),&first,&count);
        }
        for(unsigned i=0;i<2;++i)dc->CSSetSamplers(10+i,1,samplers[i].GetAddressOf());
        for(unsigned i=0;i<10;++i)if(i!=7)dc->CSSetShaderResources(i,1,input[i].texture.GetAddressOf());
        for(unsigned i=0;i<5;++i)dc->CSSetShaderResources(10+i,1,light[i].view.GetAddressOf());
        if(p==Program::shadow)dc->CSSetShaderResources(15,1,input[15].texture.GetAddressOf());
        dc->CSSetUnorderedAccessViews(0,1,out.store.GetAddressOf(),nullptr);
        return Command{p,code.bytes[unsigned(p)].data(),shader,out.store.Get(),(w+15)/16,(h+15)/16,1};
    }
    bool CheckState(const Command& c) {
        ComPtr<ID3D11ComputeShader> shader;dc->CSGetShader(&shader,nullptr,nullptr);
        ComPtr<ID3D11UnorderedAccessView> ua;dc->CSGetUnorderedAccessViews(0,1,&ua);
        REQUIRE(shader.Get()==c.shader && ua.Get()==c.target);
        for(UINT i=0;i<16;++i) {
            ID3D11ShaderResourceView* view=(i>=10 && i<=14)?light[i-10].view.Get():input[i].texture.Get();
            if(i==15 && c.kind!=Program::shadow)view=nullptr;
            ComPtr<ID3D11ShaderResourceView> actual;dc->CSGetShaderResources(i,1,&actual);
            REQUIRE(view==actual.Get());
        }
        for(UINT i=0;i<3;++i) {
            ComPtr<ID3D11Buffer> data;dc->CSGetConstantBuffers(constants[i],1,&data);
            REQUIRE(data.Get()==cb[i].Get());
            if(i==2 && ranges) {
                UINT first=0,count=0;
                ComPtr<ID3D11Buffer> ranged;
                ranges->CSGetConstantBuffers1(10,1,&ranged,&first,&count);
                REQUIRE(first==16 && count==16 && ranged.Get()==data.Get());
            }
        }
        for(UINT i=0;i<2;++i){
            ComPtr<ID3D11SamplerState> actual;dc->CSGetSamplers(10+i,1,&actual);
            REQUIRE(actual.Get()==samplers[i].Get());
        }
        return true;
    }
    bool Compare(UInt64& sum) {
        dc->ClearState();
        dc->CopyResource(staging[0].Get(),stock.image.Get());
        dc->CopyResource(staging[1].Get(),target.image.Get());
        D3D11_MAPPED_SUBRESOURCE a{},b{};
        HR(dc->Map(staging[0].Get(),0,D3D11_MAP_READ,0,&a));
        if(FAILED(dc->Map(staging[1].Get(),0,D3D11_MAP_READ,0,&b))){dc->Unmap(staging[0].Get(),0);return false;}
        bool equal=true;sum=0;
        for(UINT y=0;y<h;++y) {
            const auto* src=static_cast<const BYTE*>(a.pData)+y*a.RowPitch;
            equal&=!std::memcmp(src,static_cast<const BYTE*>(b.pData)+y*b.RowPitch,w*8);
            for(UINT i=0;i<w*8;++i)sum+=src[i];
        }
        dc->Unmap(staging[0].Get(),0);dc->Unmap(staging[1].Get(),0);
        return equal;
    }
    bool Step(Renderer& renderer,Program p,UINT frame,bool proof) {
        REQUIRE(Fill(frame,frame==2));
        const auto old=Bind(p,stock);dc->Dispatch(old.x,old.y,old.z);
        const auto c=Bind(p,target);
        Stats s;
        if(!frame){
            auto bad=c;
            bad.x+=1;REQUIRE(!renderer.Run(dc,bad,s) && !s.original && !s.committed);
            bad=c;bad.target=stock.store.Get();REQUIRE(!renderer.Run(dc,bad,s));
            bad=c;bad.shader=shaders[(unsigned(p)+1)%3].Get();REQUIRE(!renderer.Run(dc,bad,s));
            bad=c;bad.allowed=[](UINT64) noexcept {return false;};REQUIRE(!renderer.Run(dc,bad,s));
            auto bytes=code.bytes[unsigned(p)];bytes[50]^=1;bad=c;bad.program=bytes.data();
            REQUIRE(!renderer.Run(dc,bad,s));
            dc->CSSetShaderResources(10,1,light[1].view.GetAddressOf());
            REQUIRE(!renderer.Run(dc,c,s) && !s.original && !s.committed && s.slot==10 && s.stride==64);
            dc->CSSetShaderResources(10,1,light[0].view.GetAddressOf());
            dc->CSSetShaderResources(4,1,input[9].texture.GetAddressOf());
            REQUIRE(!renderer.Run(dc,c,s) && !s.original && !s.committed && s.slot==4);
            dc->CSSetShaderResources(4,1,input[4].texture.GetAddressOf());
            REQUIRE(CheckState(c));
        }
        dc->Begin(query.Get());
        const bool ok=renderer.Run(dc,c,s);
        dc->End(query.Get());
        std::printf("lighting12 shader=%u size=%ux%u f=%u proof=%d native=%d approved=%d views=%x direct=%x "
                    "buffers=%x cb=%x packed=%u tiles=%u copied=%u/%u reused=%d bytes=%llu changed=%llu diff=%llu "
                    "slot=%d type=%u format=%u stride=%u status=%s hr=%08lX\n",
                    unsigned(p),s.w,s.h,frame,s.original,s.committed,s.approved,s.texMask,s.sharedMask,
                    s.bufMask,s.cbMask,s.packedBytes,s.tiles,s.copies11,s.copies12,s.reused,s.compared,s.changed,s.different,
                    s.slot,s.type,s.format,s.stride,s.failure?s.failure:"ok",s.hr);
        REQUIRE(ok && s.approved && !s.failure && s.original==proof && s.committed!=proof);
        REQUIRE(!s.different && (proof?s.Exact():s.compared==0 && s.reused));
        REQUIRE(s.sharedMask==(shared?0x7fu:0u));
        REQUIRE(s.cbMask==0x405 && s.bufMask==0x7c00 && s.texMask==(p==Program::shadow?0x837fu:0x37fu));
        REQUIRE(s.ambient==DXGI_FORMAT_R16G16_FLOAT && s.shadows==(p==Program::shadow?DXGI_FORMAT_R32_FLOAT:0u));
        const bool compressed=s.cube==DXGI_FORMAT_BC1_UNORM || s.cube==DXGI_FORMAT_BC3_UNORM_SRGB ||
                              s.cube==DXGI_FORMAT_BC6H_UF16;
        REQUIRE(s.tiles>1 && s.copies12==(p==Program::shadow?65u:62u)+(compressed?60u:0u));
        if(ranges)REQUIRE(s.tiles==23 && s.packedBytes==1483040);
        REQUIRE(CheckState(c));
        UInt64 sum=0;REQUIRE(Compare(sum) && sum);
        D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};
        REQUIRE(dc->GetData(query.Get(),&stats,sizeof stats,0)==S_OK);
        REQUIRE(stats.CSInvocations==(proof?UINT64(c.x)*c.y*256:0));
        std::printf("DX11 shader invocations=%llu colour sum=%llu\n",stats.CSInvocations,sum);
        return true;
    }
    bool Edges(Renderer& renderer) {
        dc->ClearState();
        // AO can remain half of the full display in a smaller split view.
        input[9]=Image{};REQUIRE(input[9].Init(d,320,180,DXGI_FORMAT_R16G16_FLOAT,false));
        for(auto format:{DXGI_FORMAT_BC1_UNORM,DXGI_FORMAT_BC3_UNORM_SRGB,DXGI_FORMAT_BC6H_UF16}) {
            input[8]=Image{};
            REQUIRE(input[8].Blocks(d,format));
            for(UINT i=0;i<2;++i)REQUIRE(Step(renderer,Program::shadow,7+i,i==0));
            dc->ClearState();
        }
        input[8]=Image{};REQUIRE(input[8].Array(d,true));
        // Deliberately disagree on which genuine program was selected.
        // The proof must leave exactly the original output, deny the
        // offending combination and refuse to reuse that command list.
        REQUIRE(Fill(2,false));
        const auto stockCall=Bind(Program::base,stock);dc->Dispatch(stockCall.x,stockCall.y,stockCall.z);
        auto c=Bind(Program::shadow,target);
        c.shader=shaders[0].Get();dc->CSSetShader(c.shader,nullptr,0);
        Stats s;
        REQUIRE(renderer.Run(dc,c,s) && s.original && !s.approved && !s.committed && s.different && s.failure);
        const auto discrepancy=s.different;
        const auto& diag=s.diagnosis;
        std::printf("lighting12 diagnostic pixels=%u components=%u published=%llu stock=%llu native=%llu "
                    "cross=%llu complete=%d reason=%s hr=%08lX\n",
                    diag.pixels,diag.halves,diag.published,diag.repeat11,diag.repeat12,diag.cross,diag.complete,
                    diag.failure?diag.failure:"ok",diag.hr);
        std::printf("lighting12 transfers checked=%d masks=%x bad=%x bytes=%llu diff=%llu floats=%d "
                    "h11=%04x h12=%04x f11=%08x f12=%08x\n",
                    diag.checkedInputs,diag.inputs,diag.badInputs,diag.checkedBytes,diag.differentBytes,diag.checkedFloats,
                    diag.samples[0].reference,diag.samples[0].candidate,diag.samples[0].float11,diag.samples[0].float12);
        REQUIRE(diag.checkedInputs && diag.checkedFloats && !diag.badInputs && !diag.differentBytes &&
                diag.inputs==0x405ff7f && diag.checkedBytes>s.packedBytes && diag.samples[0].float11!=diag.samples[0].float12);
        for(unsigned k=0;k<2;++k) {
            const auto& e=diag.samples[0].trace[k];
            std::printf("lighting12 observation=%u ready=%u complete=%u locked=%u events=%u errors=%u/%u\n",
                        k,diag.observations[k],e.complete,e.Locked(),e.events,e.hostError,e.nativeError);
            REQUIRE(diag.observations[k] && e.complete && e.events && !e.Locked() && e.hostError);
        }
        const auto& terms=diag.samples[0].trace[2];
        REQUIRE(diag.observations[2] && terms.complete && !terms.Locked() && terms.hostError);
        REQUIRE(diag.pixels && diag.halves && diag.complete && !diag.published && !diag.repeat11 &&
                !diag.repeat12 && diag.cross==discrepancy && CheckState(c));
        REQUIRE(!renderer.Run(dc,c,s) && !s.original && !s.committed && s.failure);
        UInt64 sum=0;
        REQUIRE(Compare(sum) && sum);
        renderer.Reset();
        // An image already equal to the source is not execution evidence.
        dc->CopyResource(target.image.Get(),stock.image.Get());
        c=Bind(Program::base,target);
        for(unsigned n=0;n<3;++n)
            REQUIRE(renderer.Run(dc,c,s) && s.original && !s.approved && !s.committed && !s.changed && !s.different);
        REQUIRE(!renderer.Run(dc,c,s) && !s.original && !s.committed);
        REQUIRE(Compare(sum) && sum);
        renderer.Reset();
        // Abort after private submission but before entering the game's
        // output. Neither the new candidate nor the reference may run
        // against an expired world.
        REQUIRE(Fill(3,false));
        dc->CopyResource(stock.image.Get(),target.image.Get());
        c=Bind(Program::base,target);
        static unsigned allowedChecks=0;allowedChecks=0;
        c.allowed=[](UINT64) noexcept {return ++allowedChecks<3;};
        REQUIRE(!renderer.Run(dc,c,s) && s.hr==E_ABORT && !s.original && !s.committed && allowedChecks==3);
        REQUIRE(CheckState(c) && Compare(sum));
        renderer.Reset();
        std::printf("lighting12 negative proof refused=%llu empty=3 aborted=1 retained=1\n",discrepancy);
        return true;
    }
    // Distinct in-range values per pixel exercise the driver's floating
    // calculations. Flat clears can hide differences at half boundaries.
    bool Pattern(UINT seed) {
        const auto bits=[&](UINT n) {
            seed=seed*1664525u+1013904223u;
            return (seed>>8)%n;
        };
        for(auto i:{0u,1u,5u,6u}) {
            std::vector<UINT> rgb(w*h);
            for(auto& value:rgb) {
                const UINT r=0x200+bits(0x1b0),g=0x200+bits(0x1b0),b=0x100+bits(0xd0);
                value=r|(g<<11)|(b<<22);
            }
            dc->UpdateSubresource(input[i].image.Get(),0,nullptr,rgb.data(),w*4,0);
        }
        for(auto i:{2u,3u,4u,9u}) {
            D3D11_TEXTURE2D_DESC t{};input[i].image->GetDesc(&t);
            const UINT channels=i==2 || i==4?4u:2u;
            std::vector<UINT16> data(t.Width*t.Height*channels);
            for(UINT n=0;n<t.Width*t.Height;++n){
                auto* texel=data.data()+n*channels;
                for(UINT k=0;k<2;++k)texel[k]=UINT16(0x2800+bits(0x10f0));
                if(i==2 || i==4) {
                    texel[0]|=UINT16(bits(2)<<15);texel[1]|=UINT16(bits(2)<<15);
                    texel[2]=UINT16(i==2?0xbb00+bits(0x100):0x3c00+bits(0x400));
                    texel[3]=0x3c00;
                }
            }
            dc->UpdateSubresource(input[i].image.Get(),0,nullptr,data.data(),t.Width*channels*2,0);
        }
        D3D11_TEXTURE2D_DESC t{};input[15].image->GetDesc(&t);
        t.Format=DXGI_FORMAT_R32_FLOAT;t.ArraySize=1;t.BindFlags=0;
        std::vector<float> depth(t.Width*t.Height);
        for(auto& v:depth)v=bits(1000)*.001f;
        ComPtr<ID3D11Texture2D> surface;
        D3D11_SUBRESOURCE_DATA initial{depth.data(),t.Width*4,0};
        HR(d->CreateTexture2D(&t,&initial,&surface));
        for(UINT i=0;i<3;++i)dc->CopySubresourceRegion(input[15].image.Get(),i,0,0,0,surface.Get(),0,nullptr);
        return true;
    }
    bool Gradient(Renderer& renderer) {
        bool exact=true;
        for(auto role:{Program::shadow,Program::base,Program::alternate}) {
            REQUIRE(Fill(1,false) && Pattern(37721));
            const auto orig=Bind(role,stock);dc->Dispatch(orig.x,orig.y,orig.z);
            const auto c=Bind(role,target);
            Stats s;
            REQUIRE(renderer.Run(dc,c,s) && s.original && !s.committed && CheckState(c));
            UInt64 sum=0;REQUIRE(Compare(sum) && sum);
            const auto& diag=s.diagnosis;
            std::printf("lighting12 gradient p=%u order=%d approved=%d diff=%llu changed=%llu sum=%llu "
                        "d11=%llu d12=%llu cross=%llu ulp=%u adjacent=%u transport=%x bad=%x "
                        "floats=%d status=%s\n",unsigned(role),s.materialOrder,s.approved,s.different,s.changed,sum,
                        diag.repeat11,diag.repeat12,diag.cross,diag.maxUlp,diag.adjacent,diag.inputs,diag.badInputs,
                        diag.checkedFloats,diag.failure?diag.failure:"ok");
            for(unsigned n=0;n<diag.halves && n<diag.limit;++n) {
                const auto& v=diag.samples[n];
                std::printf("delta x=%u y=%u c=%u h11=%04x h12=%04x f11=%08x f12=%08x\n",v.x,v.y,v.channel,
                            v.reference,v.candidate,v.float11,v.float12);
            }
            exact&=s.Exact() && s.approved;
            if(s.different)REQUIRE(!s.approved && diag.complete && diag.checkedInputs && diag.checkedFloats);
            // Never use another image to approve a failed primary proof.
            // With an approved program, vary inputs in place and require
            // the command list alone to match every independent reference.
            if(role==Program::shadow && s.Exact() && s.approved) {
                for(unsigned seed:{3691u,444811u,539873u,991903u}) {
                    const bool projected=seed==991903;
                    REQUIRE(Fill(projected?5:4,false,projected) && Pattern(seed));
                    Bind(role,stock);dc->Dispatch(c.x,c.y,c.z);
                    Bind(role,target);
                    REQUIRE(renderer.Run(dc,c,s) && s.committed && !s.original && CheckState(c));
                    REQUIRE(Compare(sum) && sum);
                    std::printf("lighting12 independent seed=%u order=%d native=1 bytes=%llu different=0\n",
                                seed,s.materialOrder,UInt64(w)*h*8);
                }
            }
        }
        return exact;
    }
    bool Test(Renderer& renderer) {
        for(UINT i=0;i<(w>1024?2u:4u);++i)
            for(auto p:{Program::base,Program::shadow,Program::alternate})REQUIRE(Step(renderer,p,i,i==0));
        if(w<1024) {
            dc->ClearState();
            Image fresh;REQUIRE(fresh.Init(d,w,h,f10,shared,true));target=std::move(fresh);
            REQUIRE(Step(renderer,Program::shadow,4,true));
            REQUIRE(Step(renderer,Program::shadow,5,false));
            renderer.Reset();
            REQUIRE(Step(renderer,Program::base,6,true));
        }
        return true;
    }
};
}
int main(int argc,char** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if(!Contracts())return 1;
    if(argc==1){std::puts("lighting12 contracts passed");return 0;}
    bool shared=false,fourK=false,debug=false,gbv=false,edges=false,gradient=false;
    if(argc<3 || (std::strcmp(argv[1],"--warp") && std::strcmp(argv[1],"--hardware")))return 2;
    for(int i=3;i<argc;++i) {
        if(!std::strcmp(argv[i],"--shared"))shared=true;
        else if(!std::strcmp(argv[i],"--4k"))fourK=true;
        else if(!std::strcmp(argv[i],"--sdk"))debug=true;
        else if(!std::strcmp(argv[i],"--edges"))edges=true;
        else if(!std::strcmp(argv[i],"--gradient"))gradient=true;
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
    bool ok=false;
    {
        Renderer renderer;
        Fixture test(original,device.Get(),dc.Get(),fourK?3840:640,fourK?2160:360,shared);
        ok=test.Init() && (gradient?test.Gradient(renderer):test.Test(renderer));
        if(ok && !fourK && !gradient) {
            Fixture odd(original,device.Get(),dc.Get(),317,201,shared);
            ok=odd.Init() && odd.Test(renderer) && (!edges || odd.Edges(renderer));
        }
        dc->ClearState();renderer.Reset();
    }
    dc->Flush();
    if(debug && !layers.Finish(gbv))ok=false;
    std::printf("lighting12 result=%s\n",ok?"ok":"failed");
    return ok?0:4;
}
