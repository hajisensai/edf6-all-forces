// Driver-independent contracts by default. --warp and --hardware read
// only the sky CS blob from the user's local PE, never executing the DLL.
#include "gpufx/gpufx_sky12.h"
#include "gpufx/gpufx_sky12_math.h"
#include "gpufx/gpufx_retire12.h"
#include <memory>
#include <thread>
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
using namespace crew::sky12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("sky12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("sky12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
namespace lifetime {
struct Fence {
    UINT64 completed=0;
    UINT64 GetCompletedValue() const noexcept {return completed;}
};
struct Host {
    unsigned calls=0,flushes=0;
    UINT64 target=0;
    bool fail=false;
    int Signal(int*,UINT64 n) noexcept {++calls;target=n;return fail?-1:0;}
    void Flush() noexcept {++flushes;}
};
struct Pending {
    static inline std::atomic<unsigned> constructed{0},released{0},checks{0};
    static inline std::atomic<bool> idle{false},fail{false};
    ID3D11DeviceContext* owner=nullptr;
    Pending() {
        if(fail.load())throw std::bad_alloc();
        ++constructed;
    }
    ~Pending(){++released;}
    bool TryRetire(ID3D11DeviceContext* context) noexcept {
        ++checks;
        return context==owner && idle.load();
    }
};
unsigned callbacks=0,reports=0;
crew::retire12::Summary measured{};
void Snapshot(const crew::retire12::Summary& s) noexcept {measured=s;++reports;}
void Recursive(ID3D11DeviceContext* context) noexcept {
    ++callbacks;crew::retire12::Sweep(context);
}
bool Contracts() {
    using namespace crew::retire12;
    int a=0,b=0;
    auto* dc=reinterpret_cast<ID3D11DeviceContext*>(&a);
    auto* other=reinterpret_cast<ID3D11DeviceContext*>(&b);
    REQUIRE(!Listen(nullptr) && Listen(&Recursive) && Listen(&Recursive));
    Sweep(nullptr);REQUIRE(!callbacks);
    Sweep(dc);REQUIRE(callbacks==1);
    ReturnFence tail;Host host;Fence ready,done;
    auto poll=[&](ID3D11DeviceContext* ctx){return tail.Poll(ctx,dc,&host,&ready,&a,&done,UINT64(51));};
    REQUIRE(!poll(other) && !poll(dc) && !host.calls);
    done.completed=51;tail.unconfirmed=true;
    REQUIRE(!poll(dc) && !host.calls);
    tail.unconfirmed=false;host.fail=true;
    REQUIRE(!poll(dc) && host.calls==1 && !tail.tail && !host.flushes);
    host.fail=false;
    REQUIRE(!poll(dc) && host.calls==2 && host.flushes==1 && host.target==54);
    ready.completed=53;REQUIRE(!poll(dc) && host.calls==2);
    ready.completed=54;REQUIRE(poll(dc) && host.flushes==1 && !poll(other));
    ReturnFence removed;removed.unconfirmed=true;done.completed=UINT64_MAX;
    REQUIRE(removed.Poll(dc,dc,&host,&ready,&a,&done,UINT64(52)) && host.calls==2);

    using Owner=ThreadOwner<Pending,2>;
    auto leave=[dc] {
        thread_local Owner owner{"sky-test"};
        if(auto* p=owner.Acquire(dc))p->owner=dc;
    };
    std::thread first(leave);first.join();
    REQUIRE(Pending::constructed==1 && !Pending::released && !Pending::checks);
    std::thread second(leave);second.join();
    REQUIRE(Pending::constructed==2 && !Pending::released);
    Owner local{"sky-test"};
    REQUIRE(!local.Get() && !local.Acquire(dc) && !Owner::Collect(dc));
    Pending::idle=true;
    REQUIRE(!Owner::Collect(other) && !Pending::released);
    std::thread drainA([dc]{Owner::Collect(dc);}),drainB([dc]{Owner::Collect(dc);});
    drainA.join();drainB.join();
    REQUIRE(Pending::released==2 && !Owner::Collect(dc));
    Pending::fail=true;REQUIRE(!local.Acquire(dc));Pending::fail=false;
    for(unsigned i=0;i<256;++i) {
        auto* p=local.Acquire(dc);REQUIRE(p && p==local.Get() && p==local.Acquire(dc));
        p->owner=dc;Pending::idle=false;
        REQUIRE(!local.Retire(dc) && local.Get()==p && !Owner::Collect(dc));
        Pending::idle=true;
        REQUIRE(!local.Retire(other) && local.Retire(dc) && !local.Get() && local.Retire(dc));
    }
    REQUIRE(Pending::constructed==258 && Pending::released==258);
    auto* previous=local.Acquire(dc);REQUIRE(previous);
    previous->owner=dc;Pending::idle=false;local.Defer();
    REQUIRE(!local && !Owner::Collect(dc));
    auto* replacement=local.Acquire(other);REQUIRE(replacement && replacement!=previous);
    replacement->owner=other;Pending::idle=true;
    REQUIRE(!Owner::Collect(other) && Owner::Collect(dc)==1 && local.Get()==replacement);
    REQUIRE(local.Retire(other) && Pending::constructed==260 && Pending::released==260);

    SessionOwner<Pending> session{"sky-test"};
    const auto bind=[&](Pending& object) {object.owner=dc;return true;};
    REQUIRE(!session.Use(dc,0,bind) && !session.Get());
    REQUIRE(session.Use(dc,1,[&](Pending& object) {
        if(session.Get() || session.Use(dc,1,bind))return false;
        session.Collect(dc,2);
        return bind(object);
    }));
    auto* prior=session.Get();REQUIRE(prior);
    REQUIRE(session.Use(dc,1,bind) && session.Get()==prior);
    Pending::idle=false;
    session.Collect(dc,2);
    REQUIRE(!session.Get() && session.Use(dc,3,bind) && session.Get()!=prior);
    // No slot can be reclaimed from incomplete GPU work.
    REQUIRE(!session.Use(dc,5,bind) && !session.Get());
    Pending::idle=true;
    session.Collect(other,5);REQUIRE(Pending::released==260);
    session.Collect(dc,5);REQUIRE(Pending::released==262);
    REQUIRE(session.Use(dc,5,bind));
    session.Collect(dc,6);
    REQUIRE(!session.Get() && Pending::constructed==263 && Pending::released==263);
    REQUIRE(Changed());
    Report(0,&Snapshot);
    REQUIRE(reports==1 && !Changed() && measured.id && measured.capacity==2);
    REQUIRE(!std::strcmp(measured.channel,"sky-test"));
    REQUIRE(measured.created==263 && measured.released==263 && measured.deferred==5 &&
            measured.collected==5 && measured.failed==1 && measured.full==2);
    REQUIRE(session.Use(dc,7,bind) && Changed());
    Report(100,&Snapshot);REQUIRE(reports==1 && Changed());
    Report(2000,&Snapshot);REQUIRE(reports==2 && measured.created==264 && measured.released==263);
    session.Collect(dc,8);
    Report(4000,&Snapshot);REQUIRE(reports==3 && measured.released==264);
    Report(6000,&Snapshot);REQUIRE(reports==3 && !Changed());
    return true;
}
struct Handoff {
    ID3D11DeviceContext* owner=nullptr;
    Host host;
    Fence ready,done;
    crew::retire12::ReturnFence retirement;
    int alias=0;
    std::shared_ptr<int> stream[8];
    bool TryRetire(ID3D11DeviceContext* current) noexcept {
        using Retire=crew::retire12::ReturnFence;
        return retirement.Poll(current,owner,&host,&ready,&alias,&done,51,Retire::Mode::Handoff);
    }
};
bool HandoffChecks() {
    using Owner=crew::retire12::ThreadOwner<Handoff>;
    int a=0,b=0;
    auto* dc=reinterpret_cast<ID3D11DeviceContext*>(&a);
    auto* other=reinterpret_cast<ID3D11DeviceContext*>(&b);
    Owner owner{"handoff-test"};
    for(unsigned i=0;i<256;++i) {
        auto* p=owner.Acquire(dc);REQUIRE(p);
        p->owner=dc;
        auto mesh=std::make_shared<int>(int(i));
        for(auto& ref:p->stream)ref=mesh;
        std::weak_ptr<int> observed=mesh;mesh.reset();
        p->retirement.unconfirmed=true;
        REQUIRE(!owner.Retire(dc) && !p->host.calls);
        p->retirement.unconfirmed=false;
        REQUIRE(!owner.Retire(other) && !p->host.calls);
        p->host.fail=true;
        REQUIRE(!owner.Retire(dc) && !p->retirement.tail && !p->host.flushes);
        REQUIRE(!owner.Retire(other) && p->host.calls==1);
        p->host.fail=false;
        REQUIRE(!owner.Retire(dc) && p->host.calls==2 && p->host.flushes==1 && p->host.target==54);
        owner.Defer();
        // Either side may finish first. A successor can poll only, never
        // submit another marker through the old immediate context.
        if(i%2)p->ready.completed=54;else p->done.completed=51;
        REQUIRE(!Owner::Collect(other) && observed.use_count()==8 && p->host.calls==2);
        p->ready.completed=54;p->done.completed=51;
        REQUIRE(!Owner::Collect(nullptr) && Owner::Collect(other)==1 && observed.expired());
        REQUIRE(!Owner::Collect(other) && !Owner::Collect(dc));
        std::swap(dc,other);
    }
    return true;
}
}
bool StageChecks() {
    FaceStaging staging;
    UINT64 offset=0;
    REQUIRE(!staging.Place(0,0,offset) && !staging.Place(0,UINT64_MAX,offset) && !staging.Place(15,32,offset));
    for(UINT face=0;face<6;++face) {
        REQUIRE(staging.Place(0,4194304,offset) && !offset);
    }
    REQUIRE(staging.capacity==4194304 && 6*4194304-staging.capacity==20971520);
    for(const UINT faces:{1u,6u})for(const UINT mips:{1u,3u,15u}) {
        FaceStaging chain;
        UINT64 start[90]{},length[90]{};
        for(UINT i=0;i<faces*mips;++i) {
            const UINT mip=i%mips;
            length[i]=mip?257u-mip:513u;
            REQUIRE(chain.Place(mip,length[i],start[i]));
            REQUIRE(start[i]==(mip?1024u+512u*(mip-1):0u));
        }
        REQUIRE(chain.capacity==1024u+512u*(mips-1));
        std::vector<unsigned char> bytes(static_cast<std::size_t>(chain.capacity));
        bool reading=false,valid=true;
        UINT filled=0,loaded=0,barriers=0;
        FaceStaging::Record(faces,mips,[&](UINT i) {
            valid=valid && !reading && i==filled && loaded/mips==i/mips;
            ++filled;
            std::memset(bytes.data()+start[i],int(i+1),static_cast<std::size_t>(length[i]));
        },[&](UINT i) {
            valid=valid && reading && i==loaded && filled==(i/mips+1)*mips;
            for(UINT64 j=0;j<length[i];++j)valid=valid && bytes[start[i]+j]==i+1;
            ++loaded;
        },[&](bool next){valid=valid && next!=reading;reading=next;++barriers;});
        REQUIRE(valid && reading && barriers==faces*2-1 && filled==faces*mips && loaded==filled);
    }
    return true;
}
bool Contracts() {
    REQUIRE(lifetime::Contracts() && lifetime::HandoffChecks() && StageChecks());
    ComPtr<ID3DBlob> program,errors;
    const auto hr=D3DCompile(skyMath,sizeof(skyMath)-1,"sky_system",nullptr,nullptr,"main","cs_5_0",
        D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&program,&errors);
    if(FAILED(hr) && errors)std::puts(static_cast<const char*>(errors->GetBufferPointer()));
    REQUIRE(SUCCEEDED(hr) && program);
    Command c;
    REQUIRE(!c.Groups());
    c.x=240;c.y=135;c.z=1;
    REQUIRE(c.Groups() && !c.Partial(3840,2160) && !c.Partial(3837,2157));
    REQUIRE(c.Partial(3841,2160) && c.Partial(3840,2161));
    c.z=2;REQUIRE(!c.Groups());
    c.z=1;c.x=1025;REQUIRE(!c.Groups());
    Stats s;s.w=3840;s.h=2160;s.format=10;s.executed=s.original=true;s.compared=66355200;
    REQUIRE(!s.Exact());s.changed=1;REQUIRE(s.Exact());s.different=1;REQUIRE(!s.Exact());
    REQUIRE(!Matches(nullptr,shader) && Matches("abc",{0,3,0x1A47E90B}));
    Renderer renderer;REQUIRE(!renderer.Run(nullptr,c,s) && s.failure && !s.executed);
    return true;
}
struct Original {
    std::vector<unsigned char> bytes;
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
            if(sec.VirtualAddress>shader.rva || UINT64(sec.VirtualAddress)+sec.SizeOfRawData<shader.rva+shader.size)continue;
            bytes.resize(shader.size);
            REQUIRE(read(UINT64(sec.PointerToRawData)+shader.rva-sec.VirtualAddress,bytes.data(),shader.size));
        }
        return bytes.size()==shader.size && Matches(bytes.data(),shader);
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
        std::printf("sky12 validation gpu=%d warnings=%u errors=%u\n",gbv,warnings,errors);
        return a && b && !warnings && !errors;
    }
};
struct Input {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    D3D11_TEXTURE2D_DESC d{};
    UINT bytes=1;
    bool compressed=false;
    std::vector<std::vector<BYTE>> blocks;
    std::vector<D3D11_SUBRESOURCE_DATA> data;
    void Pattern(UINT seed) {
        const auto count=d.ArraySize*d.MipLevels;
        data.resize(count);blocks.resize(count);
        for(UINT i=0;i<count;++i) {
            UINT w=d.Width>>(i%d.MipLevels),h=d.Height>>(i%d.MipLevels);
            if(compressed){w=(w+3)/4;h=(h+3)/4;}
            auto& v=blocks[i];v.resize(w*h*bytes);
            for(UINT k=0;k<v.size();++k)v[k]=BYTE(k*3u+i*43u+seed*29u);
            // Use defined compression modes in every generated block.
            if(d.Format==DXGI_FORMAT_BC6H_UF16)
                for(UINT k=0;k<v.size();k+=16)v[k]=BYTE((v[k]&0xE0)|3);
            if(d.Format==DXGI_FORMAT_BC7_UNORM || d.Format==DXGI_FORMAT_BC7_UNORM_SRGB)
                for(UINT k=0;k<v.size();k+=16)v[k]|=0x40;
            data[i]={v.data(),w*bytes,w*h*bytes};
        }
    }
    bool Init(ID3D11Device* device,UINT slot,bool shared,DXGI_FORMAT cubeFormat,bool fixed,UINT seed) {
        const bool cube=slot==2;
        const bool live=cubeFormat==DXGI_FORMAT_BC7_UNORM_SRGB;
        const bool bc=live?cube:cubeFormat!=DXGI_FORMAT_R8G8B8A8_UNORM;
        compressed=bc;
        const bool narrow=!cube || cubeFormat==DXGI_FORMAT_BC1_UNORM || cubeFormat==DXGI_FORMAT_BC1_UNORM_SRGB;
        bytes=bc?(narrow?8u:16u):(cube?4u:1u);
        d.Width=live?(cube?2048u:512u):slot==1?128u:64u;
        d.Height=live?d.Width:64;d.MipLevels=live?1:3;d.ArraySize=cube?6u:1u;
        d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        d.Usage=fixed?D3D11_USAGE_IMMUTABLE:D3D11_USAGE_DEFAULT;
        if(cube)d.MiscFlags=D3D11_RESOURCE_MISC_TEXTURECUBE;
        if(shared)d.MiscFlags|=crew::post12::kSharedFlags;
        d.Format=cube?cubeFormat:(bc?DXGI_FORMAT_BC4_UNORM:DXGI_FORMAT_R8_UNORM);
        Pattern(seed);
        HR(device->CreateTexture2D(&d,data.data(),&texture));
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};desc.Format=d.Format;
        if(cube) {
            desc.ViewDimension=D3D11_SRV_DIMENSION_TEXTURECUBE;
            desc.TextureCube.MostDetailedMip=live?0:1;desc.TextureCube.MipLevels=live?1:2;
        } else {
            desc.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
            desc.Texture2D.MostDetailedMip=live?0:slot;desc.Texture2D.MipLevels=live?1:3-slot;
        }
        HR(device->CreateShaderResourceView(texture.Get(),&desc,&view));
        return !shared || crew::post12::AttachShared(texture.Get());
    }
    void Refresh(ID3D11DeviceContext* dc,UINT seed) {
        if(d.Usage==D3D11_USAGE_IMMUTABLE)return;
        Pattern(seed);
        for(UINT i=0;i<data.size();++i)dc->UpdateSubresource(texture.Get(),i,nullptr,
                    data[i].pSysMem,data[i].SysMemPitch,data[i].SysMemSlicePitch);
    }
};
struct Output {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11UnorderedAccessView> view;
    bool Init(ID3D11Device* device,UINT w,UINT h,DXGI_FORMAT fmt,bool shared) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=fmt;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET|D3D11_BIND_UNORDERED_ACCESS;
        if(shared)d.MiscFlags=crew::post12::kSharedFlags;
        HR(device->CreateTexture2D(&d,nullptr,&texture));
        HR(device->CreateUnorderedAccessView(texture.Get(),nullptr,&view));
        return !shared || crew::post12::AttachShared(texture.Get());
    }
};
struct Fixture {
    const Original& source;
    ID3D11Device* device;
    ID3D11DeviceContext* dc;
    UINT w,h;
    DXGI_FORMAT fmt;
    bool direct=false,immutable=false;
    Input images[3];
    Output host,expected;
    ComPtr<ID3D11Texture2D> read[2];
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11SamplerState> filter;
    ComPtr<ID3D11ComputeShader> cs;
    ComPtr<ID3D11Query> query;
    Fixture(const Original& p,ID3D11Device* d,ID3D11DeviceContext* c,UINT width,UINT height,DXGI_FORMAT f):
        source(p),device(d),dc(c),w(width),h(height),fmt(f){}
    bool Init(bool shared,DXGI_FORMAT cubeFormat,bool fixed=false) {
        direct=shared && cubeFormat==DXGI_FORMAT_R8G8B8A8_UNORM;immutable=fixed;
        for(UINT i=0;i<3;++i)REQUIRE(images[i].Init(device,i,direct && i!=2,cubeFormat,fixed,i+5));
        REQUIRE(host.Init(device,w,h,fmt,shared) && expected.Init(device,w,h,fmt,false));
        D3D11_TEXTURE2D_DESC desc{};expected.texture->GetDesc(&desc);
        desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(auto& t:read)HR(device->CreateTexture2D(&desc,nullptr,&t));
        D3D11_BUFFER_DESC b{};b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;b.ByteWidth=kBytes;
        HR(device->CreateBuffer(&b,nullptr,&constants));
        HR(device->CreateComputeShader(source.bytes.data(),source.bytes.size(),nullptr,&cs));
        D3D11_SAMPLER_DESC a{};
        a.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;a.AddressU=a.AddressV=a.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        a.MaxLOD=D3D11_FLOAT32_MAX;a.MaxAnisotropy=1;a.ComparisonFunc=D3D11_COMPARISON_NEVER;
        HR(device->CreateSamplerState(&a,&filter));
        const D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};
        HR(device->CreateQuery(&q,&query));
        return true;
    }
    Command Bind(UINT seed,bool partial,bool halo) {
        dc->ClearState();
        for(UINT i=0;i<3;++i)images[i].Refresh(dc,i+seed);
        const float initial[]={.15f,.25f,.5f,.75f};
        dc->ClearUnorderedAccessViewFloat(host.view.Get(),initial);
        dc->ClearUnorderedAccessViewFloat(expected.view.Get(),initial);
        const float angle=float(seed)*.071f;
        const float data[12][4]={{.31f},{240.f,230.f,72.f,68.f},{.95f,.51f,.8f,.5f},{.75f,.25f,.8f,.6f},
            {.2f,.55f,.7f,1.f},{.6f*w,float(h)*(.2f+angle)},{.5f},{.91f+angle},
            {1.f,0.f,angle},{0.f,1.f,0.f},{-angle,0.f,1.f},{.32f,.61f,.22f,.03f+angle}};
        static_assert(sizeof(data)==kBytes);
        dc->UpdateSubresource(constants.Get(),0,nullptr,data,0,0);
        Command c{};
        c.program=source.bytes.data();c.cs=cs.Get();c.constants=constants.Get();
        c.output=host.view.Get();c.sampler=filter.Get();
        for(UINT i=0;i<3;++i)c.inputs[i]=(i!=1 || halo)?images[i].view.Get():nullptr;
        std::memcpy(c.data,data,sizeof(data));
        c.x=((partial?w/2:w)+15)/16;c.y=(h+15)/16;c.z=1;
        dc->CSSetShader(c.cs,nullptr,0);
        dc->CSSetConstantBuffers(0,1,&c.constants);
        dc->CSSetSamplers(1,1,&c.sampler);
        dc->CSSetShaderResources(3,3,c.inputs);
        dc->CSSetUnorderedAccessViews(0,1,expected.view.GetAddressOf(),nullptr);
        dc->Dispatch(c.x,c.y,c.z);
        dc->CSSetUnorderedAccessViews(0,1,&c.output,nullptr);
        return c;
    }
    bool Same() {
        dc->ClearState();
        dc->CopyResource(read[0].Get(),expected.texture.Get());
        dc->CopyResource(read[1].Get(),host.texture.Get());
        D3D11_MAPPED_SUBRESOURCE a{},b{};
        HR(dc->Map(read[0].Get(),0,D3D11_MAP_READ,0,&a));
        if(FAILED(dc->Map(read[1].Get(),0,D3D11_MAP_READ,0,&b))){dc->Unmap(read[0].Get(),0);return false;}
        const UINT pitch=w*(fmt==DXGI_FORMAT_R16G16B16A16_FLOAT?8u:4u);
        bool same=true;
        for(UINT y=0;y<h;++y)
            same&=!std::memcmp(static_cast<BYTE*>(a.pData)+a.RowPitch*y,static_cast<BYTE*>(b.pData)+b.RowPitch*y,pitch);
        dc->Unmap(read[0].Get(),0);dc->Unmap(read[1].Get(),0);
        return same;
    }
    bool Negative(Renderer& engine) {
        auto c=Bind(0,false,true);
        Stats s;
        auto bad=c;bad.inputs[0]=bad.inputs[1];
        REQUIRE(!engine.Run(dc,bad,s) && !s.executed && !s.original);
        bad=c;bad.output=expected.view.Get();
        REQUIRE(!engine.Run(dc,bad,s) && !s.executed && !s.original);
        bad=c;bad.program=nullptr;REQUIRE(!engine.Run(dc,bad,s) && !s.executed);
        bad=c;bad.allowed=[](UINT64) noexcept {return false;};
        REQUIRE(!engine.Run(dc,bad,s) && !s.executed && !s.original);
        // A stale b0 copy must never authorize a live submission.
        bad=c;std::memset(bad.data+4*16,0,16);
        REQUIRE(engine.Run(dc,bad,s) && s.executed && s.original && s.different && !s.approved && !s.committed);
        REQUIRE(!engine.Run(dc,c,s) && !s.original && !s.committed && !s.executed);
        REQUIRE(Same());
        engine.Reset();
        c=Bind(0,false,true);
        dc->CopyResource(host.texture.Get(),expected.texture.Get());
        for(UINT i=0;i<3;++i) {
            const bool consumed=engine.Run(dc,c,s);
            std::printf("sky12 zero trial=%u consumed=%d original=%d changed=%llu different=%llu "
                        "first=%u,%u,%u/%08X/%08X approved=%d status=%s hr=%08lX\n",
                        i,consumed,s.original,s.changed,s.different,s.firstX,s.firstY,s.channel,s.reference,
                        s.candidate,s.approved,s.failure?s.failure:"ok",s.hr);
            REQUIRE(consumed && s.original && !s.changed && !s.different && !s.approved && !s.committed);
        }
        REQUIRE(!engine.Run(dc,c,s) && !s.executed && !s.original);
        REQUIRE(Same());engine.Reset();
        return true;
    }
    // Independently check the fail-closed path on BC UNORM where
    // different software backends can decode adjacent channel values.
    bool Decode(Renderer& engine,bool requireMatch) {
        const auto c=Bind(1,false,true);
        Stats s;
        REQUIRE(engine.Run(dc,c,s) && s.executed && s.original && !s.committed);
        REQUIRE(Same());
        std::printf("sky12 cube=%u compared=%llu different=%llu approved=%d status=%s\n",
                    UINT(images[2].d.Format),s.compared,s.different,s.approved,s.failure?s.failure:"identical");
        if(s.Exact())return Step(engine,2,false);
        REQUIRE(!requireMatch && s.different && !s.approved && s.failure);
        auto again=Bind(2,false,true);
        REQUIRE(!engine.Run(dc,again,s) && !s.executed && !s.committed);
        dc->Dispatch(again.x,again.y,again.z);
        return Same();
    }
    bool Step(Renderer& engine,UINT seed,bool proof,bool partial=false,bool halo=true) {
        auto c=Bind(seed,partial,halo);
        Stats s;
        dc->Begin(query.Get());
        const bool ok=engine.Run(dc,c,s);
        dc->End(query.Get());
        std::printf("sky12 extent=%ux%u fmt=%u inputs=%X frame=%u direct=%X partial=%d proof=%d native=%d "
                    "copies=%u/%u reused=%d compared=%llu changed=%llu different=%llu first=%u,%u,%u/%X/%X "
                    "approved=%d status=%s hr=%08lX\n",w,h,UINT(fmt),s.mask,seed,s.direct,s.partial,
                    s.original,s.committed,s.copies11,s.copies12,s.reused,s.compared,s.changed,s.different,
                    s.firstX,s.firstY,s.channel,s.reference,s.candidate,s.approved,s.failure?s.failure:"ok",s.hr);
        REQUIRE(ok && s.approved && s.executed && s.original==proof && s.committed!=proof && !s.failure);
        REQUIRE(proof?s.Exact():!s.compared);
        REQUIRE(s.mask==(halo?7u:5u) && s.direct==(direct?(s.mask&3u):0u) && s.partial==partial);
        UINT blocks=0,copies=0;
        for(UINT i=0;i<3;++i)if(c.inputs[i] && !(s.direct&(1u<<i))) {
            const UINT n=images[i].compressed?images[i].d.ArraySize*images[i].d.MipLevels:0u;
            blocks+=n;
            if(!immutable || !s.reused)copies+=n?n:1u;
        }
        REQUIRE(s.copies12==1+UINT(partial)+blocks*2 && s.copies11==1+UINT(partial)+copies);
        ComPtr<ID3D11ShaderResourceView> cube;dc->CSGetShaderResources(5,1,&cube);
        ComPtr<ID3D11Buffer> cb;dc->CSGetConstantBuffers(0,1,&cb);
        ComPtr<ID3D11UnorderedAccessView> out;dc->CSGetUnorderedAccessViews(0,1,&out);
        REQUIRE(cube.Get()==c.inputs[2] && cb.Get()==c.constants && out.Get()==c.output);
        REQUIRE(Same());
        D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};
        REQUIRE(dc->GetData(query.Get(),&stats,sizeof(stats),0)==S_OK);
        REQUIRE(!stats.IAVertices && !stats.PSInvocations && (proof?stats.CSInvocations>0:!stats.CSInvocations));
        return true;
    }
    bool Test(Renderer& engine,bool extended) {
        if(extended)REQUIRE(Negative(engine));
        REQUIRE(Step(engine,1,true) && Step(engine,2,false));
        if(!extended)return true;
        Output other;REQUIRE(other.Init(device,w,h,fmt,direct));
        std::swap(other,host);
        REQUIRE(Step(engine,3,true));
        std::swap(other,host);
        REQUIRE(Step(engine,4,false));
        REQUIRE(Step(engine,5,true,true) && Step(engine,6,false,true));
        REQUIRE(Step(engine,7,true,false,false) && Step(engine,8,false,false,false));
        return true;
    }
};
}
int main(int argc,char** argv) {
    if(!Contracts())return 1;
    if(argc==1){std::puts("sky12 contracts passed");return 0;}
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
    if(matrix) {
        // The observed residential scene uses two one-mip 512x512 R8
        // masks and a one-mip 2048x2048 BC7 sRGB cube. Use independent
        // synthetic pixels, including high-frequency cube boundaries.
        Renderer engine;
        Fixture live(original,device.Get(),dc.Get(),1920,1080,DXGI_FORMAT_R16G16B16A16_FLOAT);
        ok=live.Init(false,DXGI_FORMAT_BC7_UNORM_SRGB) && live.Test(engine,false) &&
           live.Step(engine,3,false) && live.Step(engine,4,false);
        dc->ClearState();engine.Reset();
    }
    for(UINT role=0;role<8 && ok;++role) {
        if(!matrix && (fourK?role!=4:role!=0))continue;
        const DXGI_FORMAT format=role==1?DXGI_FORMAT_R11G11B10_FLOAT:
                                 role==2?DXGI_FORMAT_R8G8B8A8_UNORM:
                                 role==3?DXGI_FORMAT_R10G10B10A2_UNORM:DXGI_FORMAT_R16G16B16A16_FLOAT;
        Renderer engine;
        Fixture scene(original,device.Get(),dc.Get(),role==4?3840u:641u,role==4?2160u:359u,format);
        const bool fixed=role==2;
        const auto cube=role==1?DXGI_FORMAT_BC6H_UF16:role==2?DXGI_FORMAT_BC1_UNORM_SRGB:
                        role==5?DXGI_FORMAT_BC1_UNORM:role==6?DXGI_FORMAT_BC3_UNORM:
                        role==7?DXGI_FORMAT_BC7_UNORM:DXGI_FORMAT_R8G8B8A8_UNORM;
        ok=scene.Init(shared && !fixed,cube,fixed) && (role<5?scene.Test(engine,!role):
            scene.Decode(engine,driver==D3D_DRIVER_TYPE_HARDWARE));
        dc->ClearState();engine.Reset();
    }
    dc->Flush();
    if(debug && !layers.Finish(gbv))ok=false;
    std::printf("sky12 result=%s\n",ok?"ok":"failed");
    return ok?0:4;
}
