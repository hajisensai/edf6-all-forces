// Driver-independent contracts by default. --warp and --hardware read
// only the static quad and two shaders from the user's local PE, never executing the DLL.
#include "gpufx/gpufx_fxaa12.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
using namespace crew::fxaa12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("fxaa12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("fxaa12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
using crew::ui12::Evidence;
using crew::ui12::IndexedQuad;
using crew::ui12::FullVertex;
constexpr auto hdr=DXGI_FORMAT_R16G16B16A16_FLOAT;
bool Contracts() {
    IndexedQuad quad{};
    REQUIRE(!Quartet(quad));
    constexpr UINT16 order[]={0,1,2,2,3,0};
    std::memcpy(quad.indices,order,sizeof(order));REQUIRE(Quartet(quad));
    quad.indices[1]=4;REQUIRE(!Quartet(quad));
    REQUIRE(!Verified(nullptr,programs[0]) && Verified("abc",{0,3,0x1A47E90B}));
    Draw d{};Renderer renderer;Evidence e{};
    REQUIRE(!renderer.Run(nullptr,d,e) && e.failure && !e.consumed);
    return true;
}
struct Original {
    std::vector<unsigned char> bytes[2];
    IndexedQuad quad;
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
        std::vector<IMAGE_SECTION_HEADER> sections(pe.FileHeader.NumberOfSections);
        REQUIRE(read(UINT64(dos.e_lfanew)+sizeof(pe),sections.data(),sections.size()*sizeof(IMAGE_SECTION_HEADER)));
        const auto original=[&](UINT rva,void* buffer,UINT length) {
            for(const auto& sec:sections)if(sec.VirtualAddress<=rva &&
                UINT64(sec.VirtualAddress)+sec.SizeOfRawData>=UINT64(rva)+length)
                return read(UINT64(sec.PointerToRawData)+rva-sec.VirtualAddress,buffer,length);
            return false;
        };
        for(UINT i=0;i<2;++i) {
            const auto& p=programs[i];bytes[i].resize(p.bytes);
            REQUIRE(original(p.rva,bytes[i].data(),p.bytes) && Verified(bytes[i].data(),p));
        }
        // Read the same five 16-byte blocks and three immediate words
        // used by the original 0x1178510 constructor.
        constexpr UINT blocks[]={0x1AE16C0,0x1AE16D0,0x1AE1700,0x1AE16E0,0x1AE16F0};
        constexpr UINT indices[]={0x117859F,0x11785B2,0x11785C3};
        for(UINT i=0;i<5;++i)REQUIRE(original(blocks[i],reinterpret_cast<BYTE*>(quad.vertices)+16*i,16));
        for(UINT i=0;i<3;++i)REQUIRE(original(indices[i],quad.indices+2*i,4));
        REQUIRE(Quartet(quad));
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
        std::printf("fxaa12 validation gpu=%d warnings=%u errors=%u\n",gbv,warnings,errors);
        return a && b && !warnings && !errors;
    }
};
struct Surface {
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11RenderTargetView> rtv;
    bool Make(ID3D11Device* dev,UINT w,UINT h,bool shared,UINT samples=1) {
        D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=1;
        d.SampleDesc.Count=samples;d.Format=hdr;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        if(samples==1)d.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;
        if(shared)d.MiscFlags=crew::post12::kSharedFlags;
        HR(dev->CreateTexture2D(&d,nullptr,&image));
        HR(dev->CreateShaderResourceView(image.Get(),nullptr,&srv));HR(dev->CreateRenderTargetView(image.Get(),nullptr,&rtv));
        return !shared || crew::post12::AttachShared(image.Get());
    }
};
struct Scene {
    const Original& files;
    ID3D11Device* dev;
    ID3D11DeviceContext* dc;
    UINT w,h;
    bool shared;
    Surface source,dest,reference,next,expected;
    ComPtr<ID3D11Texture2D> read[2];
    ComPtr<ID3D11Buffer> vb,ib;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11SamplerState> filter;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11Query> work;
    Scene(const Original& input,ID3D11Device* d,ID3D11DeviceContext* ctx,UINT width,UINT height,bool direct):
        files(input),dev(d),dc(ctx),w(width),h(height),shared(direct){}
    bool Init() {
        REQUIRE(source.Make(dev,w,h,shared) && dest.Make(dev,w,h,shared) && reference.Make(dev,w,h,false) &&
                next.Make(dev,w,h,false) && expected.Make(dev,w,h,false));
        D3D11_TEXTURE2D_DESC d{};reference.image->GetDesc(&d);
        d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(auto& tex:read)HR(dev->CreateTexture2D(&d,nullptr,&tex));
        const auto& v=files.bytes[0];const auto& p=files.bytes[1];
        HR(dev->CreateVertexShader(v.data(),v.size(),nullptr,&vs));HR(dev->CreatePixelShader(p.data(),p.size(),nullptr,&ps));
        const D3D11_INPUT_ELEMENT_DESC elements[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0}};
        HR(dev->CreateInputLayout(elements,2,v.data(),v.size(),&layout));
        D3D11_BUFFER_DESC b{};b.BindFlags=D3D11_BIND_VERTEX_BUFFER;b.ByteWidth=sizeof(files.quad.vertices);
        D3D11_SUBRESOURCE_DATA values{files.quad.vertices,0,0};
        HR(dev->CreateBuffer(&b,&values,&vb));
        b.BindFlags=D3D11_BIND_INDEX_BUFFER;b.ByteWidth=sizeof(files.quad.indices);values.pSysMem=files.quad.indices;
        HR(dev->CreateBuffer(&b,&values,&ib));
        D3D11_SAMPLER_DESC s{};s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        s.ComparisonFunc=D3D11_COMPARISON_NEVER;s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        s.MaxAnisotropy=1;s.MaxLOD=D3D11_FLOAT32_MAX;
        HR(dev->CreateSamplerState(&s,&filter));
        D3D11_RASTERIZER_DESC rs{};rs.FillMode=D3D11_FILL_SOLID;rs.CullMode=D3D11_CULL_NONE;
        rs.DepthClipEnable=TRUE;rs.ScissorEnable=TRUE;HR(dev->CreateRasterizerState(&rs,&raster));
        D3D11_BLEND_DESC bd{};
        auto& r=bd.RenderTarget[0];
        r.BlendEnable=TRUE;r.SrcBlend=D3D11_BLEND_SRC_ALPHA;r.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
        r.SrcBlendAlpha=D3D11_BLEND_ONE;r.DestBlendAlpha=D3D11_BLEND_ZERO;
        r.BlendOp=r.BlendOpAlpha=D3D11_BLEND_OP_ADD;r.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        HR(dev->CreateBlendState(&bd,&blend));
        D3D11_QUERY_DESC query{D3D11_QUERY_PIPELINE_STATISTICS,0};
        HR(dev->CreateQuery(&query,&work));
        return true;
    }
    void Fill(UINT seed) {
        std::vector<UINT16> data(std::size_t(w)*h*4);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x) {
            const UINT i=x+y*w;
            data[i*4]=UINT16(((x+seed*5)/8%2)?0x3700:0x3c00);
            data[i*4+1]=UINT16((x+seed*7>y*2)?0x3080:0x39a4);
            data[i*4+2]=UINT16(0x3100+((x+y+seed*31)*19)%0xdc0);
            data[i*4+3]=UINT16(0x3800+((x*5+y+seed*37)%0x3ff));
        }
        dc->ClearState();dc->UpdateSubresource(source.image.Get(),0,nullptr,data.data(),w*8,0);
        const float clear[]={.05f+.02f*seed,.125f,.375f,.7f};
        for(auto* t:{&dest,&reference,&next,&expected})dc->ClearRenderTargetView(t->rtv.Get(),clear);
    }
    Draw Bind(Surface& in,Surface& out,bool clip=false) {
        dc->ClearState();
        dc->OMSetRenderTargets(1,out.rtv.GetAddressOf(),nullptr);
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->IASetInputLayout(layout.Get());
        UINT stride=sizeof(FullVertex),offset=0;
        dc->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);dc->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);
        dc->PSSetSamplers(0,1,filter.GetAddressOf());dc->PSSetShaderResources(0,1,in.srv.GetAddressOf());
        dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);dc->RSSetState(raster.Get());
        const D3D11_VIEWPORT view{0,0,float(w),float(h),0.f,1.f};
        const D3D11_RECT rect{clip?7:0,clip?3:0,LONG(w),LONG(h)};
        dc->RSSetViewports(1,&view);dc->RSSetScissorRects(1,&rect);dc->OMSetBlendState(blend.Get(),nullptr,UINT_MAX);
        Draw d{};
        d.program={{files.bytes[0].data(),programs[0].bytes},{files.bytes[1].data(),programs[1].bytes}};
        d.vs=vs.Get();d.ps=ps.Get();d.layout=layout.Get();d.vb=vb.Get();d.ib=ib.Get();
        d.source=in.srv.Get();d.destination=out.rtv.Get();d.sampler=filter.Get();d.count=6;
        return d;
    }
    bool Compare(Surface& a,Surface& b) {
        dc->CopyResource(read[0].Get(),a.image.Get());dc->CopyResource(read[1].Get(),b.image.Get());
        D3D11_MAPPED_SUBRESOURCE x{},y{};
        HR(dc->Map(read[0].Get(),0,D3D11_MAP_READ,0,&x));
        if(FAILED(dc->Map(read[1].Get(),0,D3D11_MAP_READ,0,&y))){dc->Unmap(read[0].Get(),0);return false;}
        bool same=true;
        for(UINT i=0;i<h;++i)
            same&=!std::memcmp(static_cast<BYTE*>(x.pData)+x.RowPitch*i,static_cast<BYTE*>(y.pData)+y.RowPitch*i,w*8);
        dc->Unmap(read[1].Get(),0);dc->Unmap(read[0].Get(),0);
        return same;
    }
    bool Refuse(Renderer& renderer) {
        Evidence e;
        auto d=Bind(source,dest);
        d.base=1;REQUIRE(!renderer.Run(dc,d,e) && !e.consumed);
        d.base=0;d.count=3;REQUIRE(!renderer.Run(dc,d,e) && !e.consumed);
        d=Bind(source,dest);d.allowed=[](UINT64) noexcept {return false;};
        REQUIRE(!renderer.Run(dc,d,e) && !e.consumed && e.hr==E_ABORT);
        d=Bind(source,dest);d.source=reference.srv.Get();
        REQUIRE(!renderer.Run(dc,d,e) && !e.consumed);
        d=Bind(source,dest);d.program.ps.bytes-=4;
        REQUIRE(!renderer.Run(dc,d,e) && !e.consumed);
        d=Bind(source,dest);dc->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,2);
        REQUIRE(!renderer.Run(dc,d,e) && !e.consumed);
        for(UINT samples:{8u,4u}) {
            UINT quality=0;
            if(FAILED(dev->CheckMultisampleQualityLevels(hdr,samples,&quality)) || !quality)continue;
            Surface ms;
            REQUIRE(ms.Make(dev,w,h,false,samples));
            d=Bind(source,ms);
            REQUIRE(!renderer.Run(dc,d,e) && !e.consumed && e.samples==samples);
            std::printf("fxaa12 rejected multisample=%u\n",samples);
            break;
        }
        dc->ClearState();return true;
    }
    bool Step(Renderer& engine,UINT seed,bool clipped,bool proof,UINT64 session) {
        Fill(seed);
        Bind(source,reference,clipped);dc->DrawIndexed(6,0,0);
        Bind(reference,expected);dc->DrawIndexed(6,0,0);
        auto d=Bind(source,dest,clipped);d.session=session;
        Evidence e;
        dc->Begin(work.Get());
        const bool consumed=engine.Run(dc,d,e);
        dc->End(work.Get());
        std::printf("fxaa12 extent=%ux%u seed=%u indices=6 samples=%u proof=%d native=%d direct=%d compared=%llu "
                    "changed=%llu different=%llu reused=%d status=%s hr=%08lX\n",w,h,seed,e.samples,e.proof,e.committed,
                    e.directSource,e.bytes,e.changed,e.different,e.reused,e.failure?e.failure:"ok",e.hr);
        REQUIRE(consumed && e.consumed && !e.failure && !e.different && e.samples==1 && e.directSource==shared);
        REQUIRE(proof?(e.Exact() && e.bytes==UINT64(w)*h*8):(!e.proof && e.committed && !e.bytes));
        // Follow the published RTV immediately through its own SRV.
        Bind(dest,next);dc->DrawIndexed(6,0,0);dc->ClearState();
        REQUIRE(Compare(reference,dest) && Compare(expected,next));
        D3D11_QUERY_DATA_PIPELINE_STATISTICS q{};
        REQUIRE(dc->GetData(work.Get(),&q,sizeof(q),0)==S_OK);
        REQUIRE(proof?(q.IAVertices==6 && q.PSInvocations!=0):(!q.IAVertices && !q.VSInvocations && !q.PSInvocations));
        return true;
    }
    bool Test(Renderer& engine) {
        if(w<1024)REQUIRE(Refuse(engine));
        REQUIRE(Step(engine,1,false,true,1) && Step(engine,2,false,false,1));
        if(w>1024)return true;
        REQUIRE(Step(engine,3,true,true,1) && Step(engine,4,true,false,1));
        REQUIRE(Step(engine,2,false,false,1));
        Surface replacement;REQUIRE(replacement.Make(dev,w,h,shared));std::swap(dest,replacement);
        REQUIRE(Step(engine,5,true,true,1) && Step(engine,6,true,false,1));
        std::swap(dest,replacement);
        REQUIRE(Step(engine,6,true,false,1));
        REQUIRE(Step(engine,7,true,true,3) && Step(engine,8,true,false,3));
        return true;
    }
};
}
int main(int argc,char** argv) {
    if(!Contracts())return 1;
    if(argc==1){std::puts("fxaa12 contracts passed");return 0;}
    bool shared=false,fourK=false,debug=false,gbv=false;
    if(argc<3 || (std::strcmp(argv[1],"--warp") && std::strcmp(argv[1],"--hardware")))return 2;
    for(int i=3;i<argc;++i) {
        if(!std::strcmp(argv[i],"--shared"))shared=true;
        else if(!std::strcmp(argv[i],"--4k"))fourK=true;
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
    bool ok=false;
    {
        Renderer engine;
        Scene t(original,device.Get(),dc.Get(),fourK?3840u:639u,fourK?2160u:361u,shared);
        ok=t.Init() && t.Test(engine);
        dc->ClearState();engine.Reset();
    }
    dc->Flush();
    if(debug && !layers.Finish(gbv))ok=false;
    std::printf("fxaa12 result=%s\n",ok?"ok":"failed");
    return ok?0:4;
}
