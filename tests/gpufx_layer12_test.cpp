// Driver-independent contracts by default. --warp and --hardware read
// only the two CS blobs from the user's local PE, never executing the DLL.
#include "gpufx/gpufx_layer12.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
using namespace crew::layer12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("layer12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("layer12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
bool Contracts() {
    Command c{};
    c.x=240;c.y=135;c.z=1;
    REQUIRE(c.Covers(3840,2160) && c.Covers(3825,2159));
    REQUIRE(!c.Covers(3824,2159) && !c.Covers(3840,2161) && !c.Covers(0,0));
    c.z=2;REQUIRE(!c.Covers(3840,2160));
    c.z=1;c.role=Role::history;REQUIRE(c.Covers(3840,2160));
    c.role=Role(2);REQUIRE(!c.Covers(3840,2160));
    Stats s{};s.w=3840;s.h=2160;s.original=true;s.compared=66355200;
    REQUIRE(!s.Exact());s.changed=1;REQUIRE(s.Exact());
    s.different=1;REQUIRE(!s.Exact());s.different=0;--s.compared;REQUIRE(!s.Exact());
    Renderer renderer;
    REQUIRE(!renderer.Run(nullptr,c,s) && !s.committed && !s.original && s.failure);
    constexpr Location abc{0,3,0x1A47E90B};
    REQUIRE(Matches("abc",abc) && !Matches("abd",abc) && !Matches(nullptr,abc));
    return true;
}
struct Original {
    std::vector<unsigned char> bytes[2];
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
            for(unsigned j=0;j<2;++j) {
                const auto& loc=programs[j];
                if(sec.VirtualAddress>loc.rva || UINT64(sec.VirtualAddress)+sec.SizeOfRawData<loc.rva+loc.size)continue;
                bytes[j].resize(loc.size);
                REQUIRE(read(UINT64(sec.PointerToRawData)+loc.rva-sec.VirtualAddress,bytes[j].data(),loc.size));
            }
        }
        return Matches(bytes[0].data(),programs[0]) && Matches(bytes[1].data(),programs[1]);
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
        std::printf("layer12 validation gpu=%d warnings=%u errors=%u\n",gbv,warnings,errors);
        return a && b && !warnings && !errors;
    }
};
struct Image {
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11ShaderResourceView> read;
    ComPtr<ID3D11UnorderedAccessView> write;
    bool Init(ID3D11Device* d,UINT w,UINT h,bool shared=false) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        if(shared)desc.MiscFlags=crew::post12::kSharedFlags;
        HR(d->CreateTexture2D(&desc,nullptr,&image));HR(d->CreateShaderResourceView(image.Get(),nullptr,&read));
        HR(d->CreateUnorderedAccessView(image.Get(),nullptr,&write));
        return !shared || crew::post12::AttachShared(image.Get());
    }
};
struct Fixture {
    const Original& original;
    ID3D11Device* d;
    ID3D11DeviceContext* dc;
    UINT w,h;
    bool shared;
    ComPtr<ID3D11ComputeShader> cs[2];
    ComPtr<ID3D11Texture2D> pixels[2];
    ComPtr<ID3D11Query> work;
    Image src,dst,stock,next;
    Fixture(const Original& code,ID3D11Device* device,ID3D11DeviceContext* context,UINT width,UINT height,bool interop):
            original(code),d(device),dc(context),w(width),h(height),shared(interop){}
    bool Init() {
        REQUIRE(src.Init(d,w,h,shared) && dst.Init(d,w,h,shared) && stock.Init(d,w,h) && next.Init(d,w,h));
        D3D11_TEXTURE2D_DESC desc{};
        stock.image->GetDesc(&desc);
        desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(UINT i=0;i<2;++i) {
            const auto& code=original.bytes[i];
            HR(d->CreateComputeShader(code.data(),code.size(),nullptr,&cs[i]));
            HR(d->CreateTexture2D(&desc,nullptr,&pixels[i]));
        }
        D3D11_QUERY_DESC query{D3D11_QUERY_PIPELINE_STATISTICS,0};
        HR(d->CreateQuery(&query,&work));
        return true;
    }
    Command Bind(Role role,Image& from,Image& to) {
        dc->ClearState();
        Command c{role,original.bytes[unsigned(role)].data(),cs[unsigned(role)].Get(),
                  from.read.Get(),to.write.Get(),(w+15)/16,(h+15)/16,1};
        dc->CSSetShader(c.shader,nullptr,0);
        dc->CSSetShaderResources(0,1,&c.source);
        dc->CSSetUnorderedAccessViews(0,1,&c.target,nullptr);
        return c;
    }
    void Stock(Role role,Image& from,Image& to) {
        const auto c=Bind(role,from,to);dc->Dispatch(c.x,c.y,c.z);dc->ClearState();
    }
    void Fill(unsigned seed) {
        std::vector<std::uint16_t> words(std::size_t(w)*h*4);
        for(unsigned pass=0;pass<2;++pass) {
            for(unsigned i=0;i<w*h;++i) {
                const UINT k=(i*37+seed*17)%0x17ff;
                words[i*4]=std::uint16_t((pass ? 0x3400:0x2900)+k);
                words[i*4+1]=std::uint16_t((pass ? 0x2b00:0x3600)+k);
                words[i*4+2]=std::uint16_t((pass ? 0x3300:0xb100)+k);
                constexpr std::uint16_t alpha[]={0,0x3c00,0x3800,0x3400,0x3a17,0x361d,0x302d};
                words[i*4+3]=alpha[(i+seed+pass)%7];
            }
            dc->UpdateSubresource(pass?dst.image.Get():src.image.Get(),0,nullptr,words.data(),w*8,0);
        }
    }
    bool Compare() {
        dc->CopyResource(pixels[0].Get(),stock.image.Get());dc->CopyResource(pixels[1].Get(),next.image.Get());
        D3D11_MAPPED_SUBRESOURCE a{},b{};
        HR(dc->Map(pixels[0].Get(),0,D3D11_MAP_READ,0,&a));
        const auto hr=dc->Map(pixels[1].Get(),0,D3D11_MAP_READ,0,&b);
        if(FAILED(hr)){dc->Unmap(pixels[0].Get(),0);return false;}
        bool equal=true;
        for(UINT y=0;y<h;++y)equal&=!std::memcmp(static_cast<BYTE*>(a.pData)+y*a.RowPitch,
                                                  static_cast<BYTE*>(b.pData)+y*b.RowPitch,w*8);
        dc->Unmap(pixels[1].Get(),0);dc->Unmap(pixels[0].Get(),0);
        return equal;
    }
    bool Step(Renderer& engine,Role role,unsigned iteration,bool proof) {
        Fill(iteration);
        dc->CopyResource(stock.image.Get(),dst.image.Get());
        Stock(role,src,stock);
        auto c=Bind(role,src,dst);
        Stats s;
        if(!iteration) {
            auto wrong=c;wrong.target=stock.write.Get();REQUIRE(!engine.Run(dc,wrong,s));
            wrong=c;wrong.program=original.bytes[1-unsigned(role)].data();
            // The replacement for a program must be at least as large as
            // the pinned blob before asking the renderer to fingerprint it.
            if(role==Role::history)REQUIRE(!engine.Run(dc,wrong,s));
            wrong=c;++wrong.y;REQUIRE(!engine.Run(dc,wrong,s));
        }
        dc->Begin(work.Get());
        const auto accepted=engine.Run(dc,c,s);
        dc->End(work.Get());
        std::printf("layer12 %s extent=%ux%u frame=%u proof=%d native=%d direct=%d/%d copies=%u/%u "
                    "compared=%llu changedPixels=%llu different=%llu approved=%d reused=%d status=%s hr=%08lX\n",
                    role==Role::alpha?"alpha":"history",w,h,iteration,s.original,s.committed,s.sourceDirect,
                    s.priorDirect,s.copies11,s.copies12,s.compared,s.changed,s.different,s.approved,s.reused,
                    s.failure?s.failure:"ok",s.hr);
        REQUIRE(accepted && !s.failure && s.approved && s.original==proof && s.committed!=proof);
        REQUIRE(s.sourceDirect==shared && s.priorDirect==(shared && role==Role::alpha));
        REQUIRE(s.copies11==1u+unsigned(!shared)*(role==Role::alpha?2u:1u));
        REQUIRE(s.copies12==(role==Role::alpha?2u:1u));
        REQUIRE(proof?s.Exact():!s.compared);
        ComPtr<ID3D11ComputeShader> actual;
        ComPtr<ID3D11ShaderResourceView> input;
        ComPtr<ID3D11UnorderedAccessView> output;
        dc->CSGetShader(&actual,nullptr,nullptr);
        dc->CSGetShaderResources(0,1,&input);dc->CSGetUnorderedAccessViews(0,1,&output);
        REQUIRE(actual.Get()==c.shader && input.Get()==c.source && output.Get()==c.target);
        // Immediate consumer follows the real transition before any CPU
        // map or flush, and propagates the entire alpha channel too.
        Stock(Role::history,dst,next);
        REQUIRE(Compare());
        D3D11_QUERY_DATA_PIPELINE_STATISTICS q{};
        REQUIRE(dc->GetData(work.Get(),&q,sizeof(q),0)==S_OK);
        REQUIRE(!q.IAVertices && !q.PSInvocations && !q.VSInvocations &&
                (proof?q.CSInvocations!=0:q.CSInvocations==0));
        return true;
    }
    bool Negative(Renderer& engine) {
        // A dispatcher whose real shader differs from the pinned program
        // must leave exactly the stock image and never learn that pair.
        engine.Reset();Fill(17);
        Stock(Role::history,src,stock);
        auto c=Bind(Role::history,src,dst);
        c.role=Role::alpha;c.program=original.bytes[0].data();
        Stats s;
        c.allowed=[](UINT64) noexcept {return false;};
        REQUIRE(!engine.Run(dc,c,s) && !s.original && !s.committed && s.hr==E_ABORT);
        c.allowed=nullptr;
        REQUIRE(engine.Run(dc,c,s) && s.original && !s.committed && !s.approved && s.different && s.failure);
        REQUIRE(!engine.Run(dc,c,s) && !s.committed && !s.original);
        Stock(Role::history,dst,next);
        REQUIRE(Compare());
        engine.Reset();
        dc->CopyResource(dst.image.Get(),src.image.Get());
        c=Bind(Role::history,src,dst);
        for(unsigned i=0;i<3;++i)
            REQUIRE(engine.Run(dc,c,s) && s.original && !s.committed && !s.changed && !s.approved && !s.Exact());
        REQUIRE(!engine.Run(dc,c,s) && !s.original && !s.committed);
        engine.Reset();
        Fill(19);
        Stock(Role::history,src,stock);
        c=Bind(Role::history,src,dst);
        // Withdraw the session at proof time. The host retains the stock
        // dispatch, and the new texture pair never becomes approved.
        static unsigned checks;
        checks=0;
        c.allowed=[](UINT64) noexcept {return ++checks<=2;};
        REQUIRE(engine.Run(dc,c,s) && s.original && !s.approved && s.hr==E_ABORT && !s.compared);
        c.allowed=nullptr;
        REQUIRE(!engine.Run(dc,c,s) && !s.committed && !s.original);
        Stock(Role::history,dst,next);
        REQUIRE(Compare());
        dc->ClearState();engine.Reset();
        return true;
    }
    bool Chain(Renderer& engine) {
        Image history;
        REQUIRE(history.Init(d,w,h,shared));
        for(unsigned i=0;i<3;++i) {
            Fill(32+i);
            dc->CopyResource(stock.image.Get(),dst.image.Get());
            Stock(Role::alpha,src,stock);
            auto alpha=Bind(Role::alpha,src,dst);
            Stats a,b;
            dc->Begin(work.Get());
            REQUIRE(engine.Run(dc,alpha,a) && a.committed);
            auto save=Bind(Role::history,dst,history);
            REQUIRE(engine.Run(dc,save,b) && (i ? b.committed : b.Exact()));
            dc->End(work.Get());
            Stock(Role::history,history,next);
            REQUIRE(Compare());
            D3D11_QUERY_DATA_PIPELINE_STATISTICS q{};
            REQUIRE(dc->GetData(work.Get(),&q,sizeof(q),0)==S_OK && (i ? !q.CSInvocations : q.CSInvocations!=0));
        }
        std::printf("layer12 chain extent=%ux%u immediate=3 nativePairs=2 different=0\n",w,h);
        return true;
    }
    bool Test(Renderer& engine) {
        if(w<1024)REQUIRE(Negative(engine));
        const unsigned count=w>1024?2u:6u;
        for(unsigned i=0;i<count;++i) {
            if(i==4) {
                Image fresh;
                REQUIRE(fresh.Init(d,w,h,shared));
                dst=std::move(fresh);
            }
            for(auto role:{Role::alpha,Role::history})REQUIRE(Step(engine,role,i,!i || i==4));
        }
        return Chain(engine);
    }
};
}
int main(int argc,char** argv) {
    if(!Contracts())return 1;
    if(argc==1){std::puts("layer12 contracts passed");return 0;}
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
        Fixture t(original,device.Get(),dc.Get(),fourK?3840u:640u,fourK?2160u:360u,shared);
        ok=t.Init() && t.Test(engine);
        if(ok && !fourK) {
            Fixture odd(original,device.Get(),dc.Get(),317,201,shared);
            ok=odd.Init() && odd.Step(engine,Role::alpha,0,true) && odd.Step(engine,Role::history,0,true) &&
               odd.Step(engine,Role::alpha,1,false) && odd.Step(engine,Role::history,1,false) &&
               t.Step(engine,Role::alpha,7,false) && t.Step(engine,Role::history,7,false);
        }
        dc->ClearState();engine.Reset();
    }
    dc->Flush();
    if(debug && !layers.Finish(gbv))ok=false;
    std::printf("layer12 result=%s\n",ok?"ok":"failed");
    return ok?0:4;
}
