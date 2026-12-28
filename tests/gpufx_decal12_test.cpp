// Driver-independent contracts by default. --warp and --hardware read
// only the decal shader from the user's local PE, never executing the DLL.
#include "gpufx/gpufx_decal12.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <cmath>
#include <limits>
#include "decal_depth.h"
#include <algorithm>
#include <fstream>
#include <vector>

namespace {
using namespace crew::decal12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("decal12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("decal12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
bool Contracts() {
    Command c{};UINT w=0,h=0;
    REQUIRE(!c.Extent(w,h));
    const float size[]={641.f,359.f};std::memcpy(c.data,size,sizeof(size));
    c.x=81;c.y=45;c.z=1;REQUIRE(c.Extent(w,h) && w==641 && h==359);
    c.x=80;REQUIRE(!c.Extent(w,h));c.x=81;
    for(auto bad:{0.f,641.5f,std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
        std::memcpy(c.data,&bad,4);REQUIRE(!c.Extent(w,h));
    }
    Renderer renderer;Stats s;
    REQUIRE(!renderer.Run(nullptr,c,s) && !s.executed);
    REQUIRE(!renderer.Published().Generation(nullptr));
    REQUIRE(!renderer.Published().Borrow(nullptr,1,0,nullptr,nullptr,nullptr));
    s.original=s.executed=true;s.failure=nullptr;s.w=3840;s.h=2160;s.compared=165888000;
    REQUIRE(!s.Exact());s.changed[2]=1;REQUIRE(s.Exact());s.different[0]=1;REQUIRE(!s.Exact());
    return true;
}
struct Original {
    std::vector<unsigned char> bytes,corrected;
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
            if(sec.VirtualAddress>0x1F68FF0 || UINT64(sec.VirtualAddress)+sec.SizeOfRawData<0x1F68FF0+stock.size)continue;
            bytes.resize(stock.size);
            REQUIRE(read(UINT64(sec.PointerToRawData)+0x1F68FF0-sec.VirtualAddress,bytes.data(),stock.size));
        }
        return bytes.size()==stock.size && Matches(bytes.data(),stock) &&
               crew::decaldepth::Rewrite(bytes.data(),bytes.size(),&corrected) &&
               corrected.size()==projected.size && Matches(corrected.data(),projected);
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
        std::printf("decal12 validation gpu=%d warnings=%u errors=%u\n",gbv,warnings,errors);
        return a && b && !warnings && !errors;
    }
};

struct Image {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
    bool Init(ID3D11Device* device,UINT w,UINT h,DXGI_FORMAT format,bool output,bool shared,bool depth=false) {
        D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=depth?DXGI_FORMAT_R32_TYPELESS:format;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|(depth?D3D11_BIND_DEPTH_STENCIL:D3D11_BIND_RENDER_TARGET);
        if(output)d.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;
        if(shared)d.MiscFlags=crew::post12::kSharedFlags;
        HR(device->CreateTexture2D(&d,nullptr,&texture));
        D3D11_SHADER_RESOURCE_VIEW_DESC s{};s.Format=format;s.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        s.Texture2D.MipLevels=1;
        HR(device->CreateShaderResourceView(texture.Get(),&s,&srv));
        if(output)HR(device->CreateUnorderedAccessView(texture.Get(),nullptr,&uav));
        return !shared || crew::post12::AttachShared(texture.Get());
    }
};
struct Fixture {
    const Original& files;
    ID3D11Device* device;
    ID3D11DeviceContext* dc;
    UINT w,h;
    bool shared;
    Image src[3],result[3],expected[3];
    ComPtr<ID3D11Texture2D> depth,read[2][2];
    ComPtr<ID3D11ComputeShader> shaders[2];
    ComPtr<ID3D11Buffer> cb;
    ComPtr<ID3D11Query> query;
    static constexpr UINT stripe=128;
    Fixture(const Original& f,ID3D11Device* d,ID3D11DeviceContext* context,UINT width,UINT height,bool direct):
        files(f),device(d),dc(context),w(width),h(height),shared(direct){}
    bool Init() {
        REQUIRE(src[0].Init(device,w,h,DXGI_FORMAT_R32_FLOAT,false,false,true));
        REQUIRE(src[1].Init(device,w,h,DXGI_FORMAT_R11G11B10_FLOAT,false,shared));
        REQUIRE(src[2].Init(device,w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,false,shared));
        for(UINT i=0;i<3;++i) {
            REQUIRE(result[i].Init(device,w,h,outputs[i],true,false));
            REQUIRE(expected[i].Init(device,w,h,outputs[i],true,false));
        }
        D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R32_FLOAT;
        HR(device->CreateTexture2D(&d,nullptr,&depth));
        d.Height=(std::min)(h,stripe);d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(UINT i=0;i<2;++i) {
            d.Format=outputs[2*i];
            for(auto& row:read[i])HR(device->CreateTexture2D(&d,nullptr,&row));
            const auto& program=i?files.corrected:files.bytes;
            HR(device->CreateComputeShader(program.data(),program.size(),nullptr,&shaders[i]));
        }
        D3D11_BUFFER_DESC buffer{};buffer.BindFlags=D3D11_BIND_CONSTANT_BUFFER;buffer.ByteWidth=constantBytes;
        HR(device->CreateBuffer(&buffer,nullptr,&cb));
        D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};
        HR(device->CreateQuery(&q,&query));return true;
    }
    Command Bind(UINT seed,bool custom,bool split) {
        dc->ClearState();
        const UINT width=split?w/2:w,height=split?h-13:h;
        const float nearZ=custom?.03f:.1f,farZ=custom?12000.f:1000.f;
        const float q=farZ/(farZ-nearZ),qn=nearZ*q;
        std::vector<float> hardware(std::size_t(w)*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x) {
            const float z=7.f+.25f*seed+.03f*(x%24)+.05f*(y%32);
            hardware[y*w+x]=(x%157==0 || y%103==0)?1.f:q-qn/z;
        }
        dc->UpdateSubresource(depth.Get(),0,nullptr,hardware.data(),4*w,0);
        dc->CopyResource(src[0].texture.Get(),depth.Get());
        std::vector<UINT> pixels(std::size_t(w)*h);
        for(UINT i=0;i<w*h;++i)pixels[i]=(0x340+i%40)|((0x360+seed%8)<<11)|((0x1d0+i%21)<<22);
        dc->UpdateSubresource(src[1].texture.Get(),0,nullptr,pixels.data(),4*w,0);
        std::vector<UINT16> ids(std::size_t(w)*h*4);
        for(UINT i=0;i<w*h;++i) {
            ids[4*i]=0x3c00;ids[4*i+1]=0x4000;ids[4*i+2]=0x4300;
            ids[4*i+3]=UINT16(0x3c00+(i+seed)%1024);
        }
        dc->UpdateSubresource(src[2].texture.Get(),0,nullptr,ids.data(),8*w,0);
        const float angle=.12f*seed,co=std::cos(angle),si=std::sin(angle);
        const float constants[11][4]={
            {float(width),float(height),1.f/width,1.f/height},
            {2.f/(1.375f*width),-2.f/(1.75f*height),-1.f/1.375f,1.f/1.75f},
            {1.375f,1.75f,0,0},{1.f/1.375f,0,0,0},{0,1.f/1.75f,0,0},{0,0,0,1},{0,0,-1.f/qn,1.f/nearZ},
            {co,0,si,0},{0,1,0,0},{-si,0,co,0},{0,0,0,1}};
        static_assert(sizeof(constants)==constantBytes);
        Command c;
        c.shader=shaders[unsigned(custom)].Get();c.constants=cb.Get();
        c.program=custom?files.corrected.data():files.bytes.data();
        c.length=custom?projected.size:stock.size;
        c.x=(width+7)/8;c.y=(height+7)/8;c.z=1;
        std::memcpy(c.data,constants,constantBytes);dc->UpdateSubresource(cb.Get(),0,nullptr,c.data,0,0);
        const float initial[]={.17f,.11f,.42f,.75f};
        ID3D11UnorderedAccessView* reference[3]{};
        for(UINT i=0;i<3;++i) {
            c.source[i]=src[i].srv.Get();c.target[i]=result[i].uav.Get();reference[i]=expected[i].uav.Get();
            dc->ClearUnorderedAccessViewFloat(c.target[i],initial);dc->ClearUnorderedAccessViewFloat(reference[i],initial);
        }
        dc->CSSetShader(c.shader,nullptr,0);dc->CSSetConstantBuffers(0,1,&c.constants);
        dc->CSSetShaderResources(0,3,c.source);
        dc->CSSetUnorderedAccessViews(0,3,reference,nullptr);dc->Dispatch(c.x,c.y,c.z);
        dc->CSSetUnorderedAccessViews(0,3,c.target,nullptr);return c;
    }
    bool Compare(UINT seed,bool split) {
        dc->ClearState();
        const UINT activeW=split?w/2:w,activeH=split?h-13:h;
        for(UINT i=0;i<3;++i) {
            const UINT size=i==2?4u:8u;
            auto& row=read[i==2?1:0];
            for(UINT y=0;y<h;y+=stripe) {
                const D3D11_BOX band{0,y,0,w,(std::min)(h,y+stripe),1};
                dc->CopySubresourceRegion(row[0].Get(),0,0,0,0,expected[i].texture.Get(),0,&band);
                dc->CopySubresourceRegion(row[1].Get(),0,0,0,0,result[i].texture.Get(),0,&band);
                D3D11_MAPPED_SUBRESOURCE a{},b{};
                HR(dc->Map(row[0].Get(),0,D3D11_MAP_READ,0,&a));
                if(FAILED(dc->Map(row[1].Get(),0,D3D11_MAP_READ,0,&b))){dc->Unmap(row[0].Get(),0);return false;}
                bool same=true;
                for(UINT j=0;j<band.bottom-y;++j) {
                    const auto* actual=static_cast<const BYTE*>(b.pData)+b.RowPitch*j;
                    same&=!std::memcmp(static_cast<const BYTE*>(a.pData)+a.RowPitch*j,actual,w*size);
                    if(i<2 && y+j<activeH) {
                        // t2.w carries the exact per-pixel object ID.
                        for(UINT x=0;x<activeW;++x) {
                            UINT16 id=0;std::memcpy(&id,actual+8*x+6,2);
                            same&=id==UINT16(0x3c00+((y+j)*w+x+seed)%1024);
                        }
                    }
                }
                for(auto& item:row)dc->Unmap(item.Get(),0);
                REQUIRE(same);
            }
        }
        return true;
    }
    bool Negative(Renderer& engine) {
        auto c=Bind(1,true,false);Stats s;
        auto bad=c;bad.target[0]=bad.target[1];
        REQUIRE(!engine.Run(dc,bad,s) && !s.executed);
        bad=c;bad.x++;REQUIRE(!engine.Run(dc,bad,s) && !s.executed);
        bad=c;bad.length=stock.size;REQUIRE(!engine.Run(dc,bad,s) && !s.executed);
        bad=c;bad.program=nullptr;REQUIRE(!engine.Run(dc,bad,s) && !s.executed);
        bad=c;bad.allowed=[](UINT64) noexcept {return false;};
        REQUIRE(!engine.Run(dc,bad,s) && !s.executed);
        bad=c;std::memset(bad.data+7*16,0,3*16);
        REQUIRE(engine.Run(dc,bad,s) && s.original && s.Differences() && !s.approved && !s.committed);
        REQUIRE(!engine.Run(dc,c,s) && !s.executed && !s.original);
        REQUIRE(Compare(1,false));engine.Reset();return true;
    }
    bool Lease(Renderer& engine,bool proof) {
        const auto& active=engine.Published();
        const auto generation=active.Generation(dc);
        if(proof)return !generation;
        REQUIRE(generation && !active.Generation(nullptr));
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> parent;ComPtr<ID3D12Device> gpu;
        HR(device->QueryInterface(IID_PPV_ARGS(&dxgi)));HR(dxgi->GetAdapter(&parent));
        const auto create=crew::dx12::Entry<decltype(&D3D12CreateDevice)>(crew::post12::Runtime12(),"D3D12CreateDevice");
        REQUIRE(create);HR(create(parent.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&gpu)));
        for(UINT i=0;i<3;++i) {
            ComPtr<ID3D12Resource> returned;
            auto* t=result[i].texture.Get();
            REQUIRE(!active.Borrow(dc,generation-1,i,t,gpu.Get(),&returned));
            REQUIRE(!active.Borrow(dc,generation,i,t,nullptr,&returned));
            REQUIRE(!active.Borrow(dc,generation,i,expected[i].texture.Get(),gpu.Get(),&returned));
            REQUIRE(!active.Borrow(dc,generation,(i+1)%3,t,gpu.Get(),&returned));
            REQUIRE(active.Borrow(dc,generation,i,t,gpu.Get(),&returned));
            const auto desc=returned->GetDesc();
            REQUIRE(desc.Width==w && desc.Height==h && desc.Format==outputs[i]);
        }
        engine.Revoke();
        ComPtr<ID3D12Resource> returned;
        return !active.Generation(dc) && !active.Borrow(dc,generation,0,result[0].texture.Get(),gpu.Get(),&returned);
    }
    bool Step(Renderer& engine,UINT seed,bool custom,bool split,bool proof) {
        const auto c=Bind(seed,custom,split);Stats s;
        dc->Begin(query.Get());const bool ok=engine.Run(dc,c,s,true);dc->End(query.Get());
        std::printf("decal12 program=%u extent=%ux%u active=%ux%u direct=%X proof=%d native=%d "
                    "compared=%llu changed=%llu/%llu/%llu different=%llu/%llu/%llu first=%u/%u,%u,%u/%X/%X "
                    "approved=%d status=%s hr=%08lX\n",c.length,s.w,s.h,s.activeW,s.activeH,s.direct,
                    s.original,s.committed,s.compared,s.changed[0],s.changed[1],s.changed[2],
                    s.different[0],s.different[1],s.different[2],s.plane,s.firstX,s.firstY,s.lane,s.reference,
                    s.candidate,s.approved,s.failure?s.failure:"ok",s.hr);
        REQUIRE(ok && s.executed && s.original==proof && s.committed!=proof && !s.failure && s.approved);
        REQUIRE(Lease(engine,proof));
        REQUIRE(s.direct==(shared?6u:0u) && s.copies12==(split?6u:3u));
        REQUIRE(proof?s.Exact():(!s.compared && s.reused));
        for(UINT i=0;i<3;++i) {
            ComPtr<ID3D11ShaderResourceView> srcView;dc->CSGetShaderResources(i,1,&srcView);
            ComPtr<ID3D11UnorderedAccessView> dstView;dc->CSGetUnorderedAccessViews(i,1,&dstView);
            REQUIRE(srcView.Get()==c.source[i] && dstView.Get()==c.target[i]);
        }
        REQUIRE(Compare(seed,split));
        D3D11_QUERY_DATA_PIPELINE_STATISTICS q{};
        REQUIRE(dc->GetData(query.Get(),&q,sizeof(q),0)==S_OK && (proof?q.CSInvocations>0:!q.CSInvocations));
        return true;
    }
    bool Test(Renderer& renderer) {
        if(w<1024)REQUIRE(Negative(renderer));
        for(bool custom:{false,true}) {
            REQUIRE(Step(renderer,1,custom,false,true) && Step(renderer,2,custom,false,false));
            if(w<1024)REQUIRE(Step(renderer,3,custom,true,true) && Step(renderer,4,custom,true,false));
        }
        return true;
    }
};
}
int main(int argc,char** argv) {
    if(!Contracts())return 1;
    if(argc==1){std::puts("decal12 contracts passed");return 0;}
    bool matrix=false,shared=false,fourK=false,debug=false,gbv=false;
    if(argc<3 || (std::strcmp(argv[1],"--warp") && std::strcmp(argv[1],"--hardware")))return 2;
    for(int i=3;i<argc;++i) {
        if(!std::strcmp(argv[i],"--matrix"))matrix=true;
        else if(!std::strcmp(argv[i],"--shared"))shared=true;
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
    bool ok=true;
    for(UINT role=0;role<3 && ok;++role) {
        if(!matrix && role!=(fourK?2u:0u))continue;
        Renderer engine;
        Fixture scene(original,device.Get(),dc.Get(),role==2?3840u:role==1?1920u:641u,
                      role==2?2160u:role==1?1080u:357u,shared && role!=1);
        ok=scene.Init() && scene.Test(engine);
        dc->ClearState();engine.Reset();
    }
    dc->Flush();
    if(debug && !layers.Finish(gbv))ok=false;
    std::printf("decal12 result=%s\n",ok?"ok":"failed");
    return ok?0:4;
}
