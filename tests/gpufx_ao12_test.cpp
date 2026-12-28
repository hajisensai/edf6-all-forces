// Driver-independent contracts by default. --warp and --hardware read
// only the six CS blobs from the user's local PE, never executing the DLL.
#include "gpufx/gpufx_ao12.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <cmath>
#include <limits>
#include <fstream>
#include <vector>

namespace {
using namespace crew::ao12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("ao12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("ao12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
Plan Sequence(UINT w,UINT h,int blur) {
    const UINT x=w/2,y=h/2;
    Plan p;
    if(blur<0) {
        p.Append(Kernel::clear,(x+7)/8,(y+7)/8,1);
        return p;
    }
    p.Append(Kernel::depth,(x+7)/8,(y+7)/8,1);
    p.Append(Kernel::alongX,(x+95)/96,y,1);
    p.Append(Kernel::alongY,x,(y+95)/96,1);
    for(int i=0;i<blur;++i) {
        p.Append(Kernel::blurX,(x+119)/120,y,1);
        p.Append(Kernel::blurY,x,(y+119)/120,1);
    }
    return p;
}
bool Contracts() {
    Plan p;
    REQUIRE(!p.Append(Kernel::alongY,1,1,1) && !p.Append(Kernel::depth,1,0,1));
    REQUIRE(!p.Append(Kernel::depth,1,1,2) && !p.Append(Kernel::clear,65536,1,1));
    p=Sequence(3840,2160,-1);
    REQUIRE(p.Valid(3840,2160,1920,1080) && p.Clear() && p.count==1 && p.Writes(2) && !p.Writes(3));
    REQUIRE(!p.Append(Kernel::clear,240,135,1));
    for(int pairs:{0,1,2,8}) {
        p=Sequence(3840,2160,pairs);
        REQUIRE(p.Valid(3840,2160,1920,1080) && !p.Clear() && p.count==3+2*UINT(pairs));
        REQUIRE(p.Writes(1) && p.Writes(2) && p.Writes(3) && !p.Writes(0));
        REQUIRE(!p.Valid(3840,2160,1800,1080) && !p.Valid(3800,2160,1920,1080));
        REQUIRE(p.Append(Kernel::blurX,16,1080,1) && !p.Valid(3840,2160,1920,1080));
    }
    REQUIRE(Sequence(317,201,2).Valid(317,201,320,113));
    Frame f{};float clip[4]{};
    REQUIRE(!f.Update(Constants::clip,clip,48) && f.Update(Constants::clip,clip,16));
    REQUIRE(!f.Update(Constants::clip,clip,16));
    Difference d{};
    constexpr BYTE a[]={0,0,0,0,0,0x3C,0,0x38},b[]={0,0,0,0,0,0x3C,2,0x38};
    d.Inspect(1,17,2,a,b);
    REQUIRE(d.bytes==1 && d.pixels==1 && d.channels==1 && !d.special && d.maxSteps==2);
    REQUIRE(d.first.x==1 && d.first.y==17 && d.first.lane==1 && d.maxAbsolute==0.0009765625);
    d=Difference{};
    constexpr BYTE z0[]={0,0,128,63},z1[]={1,0,128,63};
    d.Inspect(3,0,1,z0,z1);
    REQUIRE(d.bytes==1 && d.channels==1 && d.maxSteps==1 && d.maxAbsolute>0.);
    Renderer renderer;Stats s;
    REQUIRE(!renderer.Run(nullptr,f,s) && !s.committed && !s.original && s.failure);
    return true;
}
struct Original {
    std::vector<unsigned char> bytes[kCount];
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
            for(unsigned j=0;j<kCount;++j) {
                const auto& loc=programs[j];
                if(sec.VirtualAddress>loc.rva || UINT64(sec.VirtualAddress)+sec.SizeOfRawData<loc.rva+loc.size)continue;
                bytes[j].resize(loc.size);
                REQUIRE(read(UINT64(sec.PointerToRawData)+loc.rva-sec.VirtualAddress,bytes[j].data(),loc.size));
            }
        }
        for(UINT i=0;i<kCount;++i)REQUIRE(Stamp(bytes[i].data(),programs[i].size)==programs[i].hash);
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
        std::printf("ao12 validation gpu=%d warnings=%u errors=%u\n",gbv,warnings,errors);
        return a && b && !warnings && !errors;
    }
};
struct Image {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
    bool Init(ID3D11Device* d,UINT i,UINT w,UINT h,bool shared=false) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=i?formats[i]:DXGI_FORMAT_R32_TYPELESS;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|(i?(D3D11_BIND_RENDER_TARGET|D3D11_BIND_UNORDERED_ACCESS):
                                                        D3D11_BIND_DEPTH_STENCIL);
        if(shared)desc.MiscFlags=crew::post12::kSharedFlags;
        HR(d->CreateTexture2D(&desc,nullptr,&texture));
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};view.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels=1;view.Format=formats[i];
        HR(d->CreateShaderResourceView(texture.Get(),&view,&srv));
        if(i)HR(d->CreateUnorderedAccessView(texture.Get(),nullptr,&uav));
        return !shared || crew::post12::AttachShared(texture.Get());
    }
};
struct Fixture {
    const Original& code;
    ID3D11Device* device;
    ID3D11DeviceContext* dc;
    UINT w,h,sw,sh;
    Image host[kTextures],expected[kTextures];
    ComPtr<ID3D11Texture2D> input,read[kTextures][2];
    ComPtr<ID3D11ComputeShader> shaders[kCount];
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> constants[4];
    ComPtr<ID3D11Query> work;
    Frame frame;
    bool mismatch=false;
    unsigned originals=0;
    Fixture(const Original& original,ID3D11Device* d,ID3D11DeviceContext* context,UINT width,UINT height,
            UINT physicalWidth,UINT physicalHeight):
        code(original),device(d),dc(context),w(width),h(height),sw(physicalWidth),sh(physicalHeight){}
    bool Init(bool shared) {
        REQUIRE(host[0].Init(device,0,w,h,shared));
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R32_FLOAT;
        HR(device->CreateTexture2D(&desc,nullptr,&input));
        desc.Width=sw;desc.Height=sh;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(UINT i=1;i<kTextures;++i) {
            REQUIRE(host[i].Init(device,i,sw,sh) && expected[i].Init(device,i,sw,sh));
            desc.Format=formats[i];
            for(auto& r:read[i])HR(device->CreateTexture2D(&desc,nullptr,&r));
        }
        for(UINT i=0;i<kCount;++i)
            HR(device->CreateComputeShader(code.bytes[i].data(),code.bytes[i].size(),nullptr,&shaders[i]));
        D3D11_BUFFER_DESC b{};b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        for(UINT i=0;i<4;++i){b.ByteWidth=sizes[i];HR(device->CreateBuffer(&b,nullptr,&constants[i]));}
        D3D11_SAMPLER_DESC s{};s.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
        s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        s.MaxAnisotropy=1;s.ComparisonFunc=D3D11_COMPARISON_ALWAYS;s.MaxLOD=D3D11_FLOAT32_MAX;
        HR(device->CreateSamplerState(&s,&sampler));
        const D3D11_QUERY_DESC query{D3D11_QUERY_PIPELINE_STATISTICS,0};
        HR(device->CreateQuery(&query,&work));
        return true;
    }
    bool Fill(UINT seed,int blur,bool curved=false) {
        std::vector<float> depth(std::size_t(w)*h);
        const float nearZ=.125f+.007f*seed,farZ=512.f+71.f*seed;
        if(curved) {
            // Smooth neighbouring depth deltas put the angular ramp
            // inside its unsaturated range. Noise alone misses the
            // rounding boundary between adjacent half-float outputs.
            for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x) {
                const UINT i=x/2,j=y/2;
                const float slope=std::sin(float(i)*.373f+seed)*std::cos(float(j)*.291f+seed*.21f);
                const float wave=std::sin(float(i+j)*.019f);
                const float noise=float((i*37+j*173+seed*13)%239)*.000021f;
                const float z=1.42f+float(seed)*.91f+slope*(.004f+seed*.003f)+wave*.314f+noise;
                depth[y*w+x]=(farZ-nearZ*farZ/z)/(farZ-nearZ);
            }
        } else for(UINT i=0;i<w*h;++i)depth[i]=.62f+.379f*(float((i*19u+seed*73u)%509)/509.f);
        dc->UpdateSubresource(input.Get(),0,nullptr,depth.data(),w*4,0);
        dc->CopyResource(host[0].texture.Get(),input.Get());
        std::vector<UINT> pattern(std::size_t(sw)*sh);
        for(UINT i=1;i<kTextures;++i) {
            for(UINT j=0;j<sw*sh;++j)pattern[j]=(i==3?0x3fa80000u:0x34e93700u)+(j+seed+i)%113;
            dc->UpdateSubresource(host[i].texture.Get(),0,nullptr,pattern.data(),sw*4,0);
            dc->CopyResource(expected[i].texture.Get(),host[i].texture.Get());
        }
        frame=Frame{};frame.plan=Sequence(w,h,blur);
        frame.stock=&Stock;frame.argument=this;frame.filter=sampler.Get();
        for(UINT i=0;i<kTextures;++i)frame.textures[i]=host[i].texture.Get();
        for(UINT i=0;i<kCount;++i){frame.shaders[i]=shaders[i].Get();frame.code[i]=code.bytes[i].data();}
        if(blur>=0) {
            const float sx=float(w/2),sy=float(h/2),fx=.75f+.11f*seed,fy=1.38f;
            const float clip[]={nearZ,farZ,0.f,0.f};
            const float projection[]={sx,sy,1.f/sx,1.f/sy,2.f/fx,-2.f/fy,-1.f/fx,1.f/fy,fx,fy,1.f/fx,1.f/fy};
            float settings[]={.1f+.12f*seed,.3f,.4f,.8f,31.f,2.f,0.f,0.f,.65f,.25f,1.f,0.f};
            if(curved) {
                const float edgeCase[]={.0001f,.02f+.15f*seed,.13f,.05f,.2f,42.f,0.f,0.f,1.f,20.f,50.f,0.f};
                std::memcpy(settings,edgeCase,sizeof(settings));
            }
            constexpr UINT taps[]={4,4};std::memcpy(settings+6,taps,sizeof(taps));
            const float edge[]={.035f+.01f*seed,1.f,0.f,0.f};
            REQUIRE(frame.Update(Constants::clip,clip,sizeof clip));
            REQUIRE(frame.Update(Constants::camera,projection,sizeof projection));
            REQUIRE(frame.Update(Constants::settings,settings,sizeof settings));
            REQUIRE(frame.Update(Constants::blur,edge,sizeof edge));
        }
        return true;
    }
    void Reference(Image* target) {
        dc->ClearState();
        for(UINT i=0;i<4;++i)dc->UpdateSubresource(constants[i].Get(),0,nullptr,frame.data[i],0,0);
        for(UINT j=0;j<frame.plan.count;++j) {
            const auto k=frame.plan.At(j);const UINT i=unsigned(k);
            const auto& b=bindings[i];
            dc->CSSetShader(shaders[i].Get(),nullptr,0);
            ID3D11ShaderResourceView* inputs[3]{};
            if(b.src!=Texture::none)
                inputs[0]=b.src==Texture::depth?host[0].srv.Get():target[unsigned(b.src)].srv.Get();
            if(k==Kernel::alongY)inputs[2]=target[1].srv.Get();
            dc->CSSetShaderResources(0,3,inputs);
            ID3D11Buffer* cb[]={constants[unsigned(b.cb)].Get(),constants[unsigned(Constants::settings)].Get()};
            dc->CSSetConstantBuffers(0,2,cb);
            dc->CSSetSamplers(0,1,sampler.GetAddressOf());
            dc->CSSetUnorderedAccessViews(0,1,target[unsigned(b.dst)].uav.GetAddressOf(),nullptr);
            const auto g=frame.plan.groups[i];
            dc->Dispatch(g.x,g.y,1);
            dc->ClearState();
        }
    }
    static void Stock(void* opaque) {
        auto& t=*static_cast<Fixture*>(opaque);
        ++t.originals;t.Reference(t.host);
        if(t.mismatch) {
            const float overwrite[]={.05f,.25f,0.f,0.f};
            t.dc->ClearUnorderedAccessViewFloat(t.host[2].uav.Get(),overwrite);
        }
    }
    bool Compare(bool curved) {
        for(UINT i=1;i<kTextures;++i) {
            dc->CopyResource(read[i][0].Get(),host[i].texture.Get());
            dc->CopyResource(read[i][1].Get(),expected[i].texture.Get());
        }
        for(UINT i=1;i<kTextures;++i) {
            D3D11_MAPPED_SUBRESOURCE a{},b{};
            HR(dc->Map(read[i][0].Get(),0,D3D11_MAP_READ,0,&a));
            const auto hr=dc->Map(read[i][1].Get(),0,D3D11_MAP_READ,0,&b);
            if(FAILED(hr)){dc->Unmap(read[i][0].Get(),0);return false;}
            bool same=true;UINT partial=0;
            for(UINT y=0;y<sh;++y) {
                const auto* row=static_cast<const BYTE*>(a.pData)+y*a.RowPitch;
                same&=!std::memcmp(row,static_cast<BYTE*>(b.pData)+y*b.RowPitch,sw*4);
                if(curved && i==2)for(UINT x=0;x<sw;++x) {
                    UINT16 v=0;std::memcpy(&v,row+x*4,sizeof(v));
                    partial+=v && v<0x3c00;
                }
            }
            dc->Unmap(read[i][0].Get(),0);dc->Unmap(read[i][1].Get(),0);
            REQUIRE(same);
            if(curved && i==2)REQUIRE(partial>sw*sh/8);
        }
        return true;
    }
    bool Step(Renderer& renderer,int blur,UINT seed,bool proof,bool curved=false) {
        REQUIRE(Fill(seed,blur,curved));
        Reference(expected);
        Stats s{};
        // The rendering layer must preserve an unrelated consumer binding.
        dc->CSSetConstantBuffers(3,1,constants[0].GetAddressOf());
        const auto calls=originals;
        dc->Begin(work.Get());
        const auto ok=renderer.Run(dc,frame,s);
        dc->End(work.Get());
        std::printf("ao12 extent=%ux%u half=%ux%u blur=%d frame=%u dispatches=%u proof=%d native=%d "
                    "copies=%u/%u compared=%llu changed=%llu/%llu/%llu different=%llu approved=%d "
                    "reused=%d status=%s hr=%08lX\n",w,h,sw,sh,blur,seed,s.dispatches,s.original,s.committed,
                    s.copies11,s.copies12,s.compared,s.changed[1],s.changed[2],s.changed[3],s.different,
                    s.approved,s.reused,s.failure?s.failure:"ok",s.hr);
        REQUIRE(ok && s.approved && s.original==proof && s.committed!=proof && originals==calls+unsigned(proof));
        REQUIRE(s.dispatches==frame.plan.count && (proof?s.Exact(frame.plan):!s.compared));
        REQUIRE(s.copies11==(blur<0?2u:7u) && s.copies12==(blur<0?2u:6u));
        if(!proof) {
            ComPtr<ID3D11Buffer> previous;dc->CSGetConstantBuffers(3,1,&previous);
            REQUIRE(previous.Get()==constants[0].Get());
        }
        dc->ClearState();
        REQUIRE(Compare(curved));
        D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};
        REQUIRE(dc->GetData(work.Get(),&stats,sizeof(stats),0)==S_OK);
        REQUIRE(!stats.VSInvocations && !stats.PSInvocations && (proof?stats.CSInvocations!=0:!stats.CSInvocations));
        return true;
    }
    bool Reject(Renderer& renderer) {
        REQUIRE(Fill(1,1));
        Stats s{};
        auto bad=frame;bad.updated=7;
        REQUIRE(!renderer.Run(dc,bad,s) && !s.original && !s.committed);
        for(const auto cosine:{1.01f,-1.01f,std::numeric_limits<float>::infinity(),
                               std::numeric_limits<float>::quiet_NaN()}) {
            bad=frame;std::memcpy(bad.data[2]+12,&cosine,4);
            REQUIRE(!renderer.Run(dc,bad,s) && !s.original && !s.committed && !s.dispatches);
        }
        bad=frame;std::memset(bad.data[2]+24,0,8);
        REQUIRE(!renderer.Run(dc,bad,s) && !s.original && !s.committed && !s.dispatches);
        bad=frame;bad.textures[1]=bad.textures[2];
        REQUIRE(!renderer.Run(dc,bad,s) && !s.original && !s.committed);
        bad=frame;bad.code[1]=nullptr;
        REQUIRE(!renderer.Run(dc,bad,s) && !s.original && !s.committed);
        bad=frame;bad.allowed=[](UINT64) noexcept {return false;};
        REQUIRE(!renderer.Run(dc,bad,s) && !s.original && !s.committed);
        mismatch=true;
        REQUIRE(renderer.Run(dc,frame,s) && s.original && s.different && !s.approved && s.failure);
        REQUIRE(s.traced==5 && s.checkedStock && !s.traceFailure && s.planes[2].bytes==s.different);
        REQUIRE(s.stock[2].bytes==s.different && !s.stock[1].bytes && !s.stock[3].bytes);
        for(UINT j=0;j<s.traced;++j)REQUIRE(!s.isolated[j].bytes);
        REQUIRE(s.axisTrials==2);
        for(UINT j=0;j<s.axisTrials;++j)REQUIRE(!s.table[j].bytes && !s.immediate[j].bytes);
        mismatch=false;
        REQUIRE(!renderer.Run(dc,frame,s) && !s.original && !s.committed);
        renderer.Reset();
        REQUIRE(Fill(0,-1));
        const float clear[]={1,0,1,1};
        dc->ClearUnorderedAccessViewFloat(host[2].uav.Get(),clear);
        for(UINT i=0;i<3;++i)
            REQUIRE(renderer.Run(dc,frame,s) && s.original && !s.changed[2] && !s.approved && s.failure);
        REQUIRE(!renderer.Run(dc,frame,s) && !s.committed && !s.original);
        renderer.Reset();return true;
    }
    bool Test(Renderer& renderer) {
        if(w==640)REQUIRE(Reject(renderer));
        for(int blur:{-1,0,1,2}) {
            if(w>=1024 && (blur==0 || blur==2))continue;
            REQUIRE(Step(renderer,blur,0,true) && Step(renderer,blur,1,false));
        }
        if(w<1024) {
            REQUIRE(Step(renderer,1,3,false));
            Image replacement;
            REQUIRE(replacement.Init(device,2,sw,sh));
            host[2]=std::move(replacement);
            REQUIRE(Step(renderer,1,4,true) && Step(renderer,1,5,false));
        }
        return true;
    }
};
}
int main(int argc,char** argv) {
    if(!Contracts())return 1;
    if(argc==1){std::puts("ao12 contracts passed");return 0;}
    bool shared=false,fourK=false,debug=false,gbv=false,matrix=false;
    if(argc<3 || (std::strcmp(argv[1],"--warp") && std::strcmp(argv[1],"--hardware")))return 2;
    for(int i=3;i<argc;++i) {
        if(!std::strcmp(argv[i],"--shared"))shared=true;
        else if(!std::strcmp(argv[i],"--4k"))fourK=true;
        else if(!std::strcmp(argv[i],"--matrix"))matrix=true;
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
        Fixture t(original,device.Get(),dc.Get(),fourK?3840u:640u,fourK?2160u:360u,fourK?1920u:320u,fourK?1080u:180u);
        ok=t.Init(shared) && t.Test(engine);
        if(ok && !fourK) {
            Fixture split(original,device.Get(),dc.Get(),317,201,320,113);
            ok=split.Init(shared) && split.Test(engine) && t.Step(engine,1,6,false);
        }
        dc->ClearState();engine.Reset();
    }
    if(ok && matrix) {
        Renderer engine;
        Fixture curves(original,device.Get(),dc.Get(),1920,1080,960,540);
        ok=curves.Init(shared);
        for(UINT seed=0;ok && seed<5;++seed)ok=curves.Step(engine,0,seed,seed==0,true);
        if(ok)ok=curves.Step(engine,1,2,true,true) && curves.Step(engine,1,3,false,true);
        dc->ClearState();engine.Reset();
    }
    if(ok && matrix && !fourK) {
        Renderer engine;
        Fixture large(original,device.Get(),dc.Get(),3840,2160,1920,1080);
        ok=large.Init(shared) && large.Test(engine);
        dc->ClearState();engine.Reset();
    }
    dc->Flush();
    if(debug && !layers.Finish(gbv))ok=false;
    std::printf("ao12 result=%s\n",ok?"ok":"failed");
    return ok?0:4;
}
