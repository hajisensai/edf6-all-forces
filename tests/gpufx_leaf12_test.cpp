// Driver-independent contracts by default. --warp and --hardware read
// only the two leaf CS blobs from the user's local PE, never executing the DLL.
#include "gpufx/gpufx_leaf12.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
using namespace crew::leaf12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("leaf12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("leaf12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
bool Contracts() {
    Plan p{};
    REQUIRE(!p.Add(1,208,0,1,208) && !p.Add(4,32,0,1,32));
    REQUIRE(p.Add(4,16,1,3,64) && p.Add(5,32,0,33,1056));
    REQUIRE(p.srv[4].dst==64 && p.Tiles()==1 && !p.Finish(0,131,132*80,2));
    REQUIRE(!p.Finish(0,132,132*80,1) && p.Finish(0,132,132*80,2));
    REQUIRE(p.output.bytes==132*80 && p.used==1120);
    Plan q{};q.kind=Kind::leaf;
    REQUIRE(q.Add(1,208,0,1,208) && q.Add(2,68,0,1,68));
    REQUIRE(!(q.srv[1].dst%68) && !q.Finish(0,4,320,1));
    REQUIRE(!q.Add(3,96,UINT_MAX,1,96) && !q.Add(4,16,0,UINT_MAX,UINT_MAX));
    REQUIRE(!q.Add(5,48,0,limit/48+1,limit+48));
    REQUIRE(q.Add(3,96,0,1,96) && q.Add(4,16,0,1,16) && q.Add(5,48,0,1,48));
    REQUIRE(q.Finish(2,12,14*80,1) && q.output.src==160 && q.output.bytes==960 && q.used==q.output.dst+960);
    Renderer engine;Stats s;
    REQUIRE(!engine.Run(nullptr,Command{},s) && s.failure && !s.executed);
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
        std::printf("leaf12 validation gpu=%d warnings=%u errors=%u\n",gbv,warnings,errors);
        return a && b && !warnings && !errors;
    }
};
struct Buffer {
    ComPtr<ID3D11Buffer> data;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
    UINT first=0,n=0,stride=0;
    std::vector<BYTE> payload;
    bool Create(ID3D11Device* device,UINT size,UINT elements,UINT prefix,bool output=false) {
        stride=size;n=elements;first=prefix;
        D3D11_BUFFER_DESC b{};b.StructureByteStride=stride;b.ByteWidth=(n+first+5)*stride;
        b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;b.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        payload.resize(b.ByteWidth,0);HR(device->CreateBuffer(&b,nullptr,&data));
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;view.BufferEx.FirstElement=first;view.BufferEx.NumElements=n;
        HR(device->CreateShaderResourceView(data.Get(),&view,&srv));
        if(output) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC d{};d.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
            d.Buffer.FirstElement=first;d.Buffer.NumElements=n;
            HR(device->CreateUnorderedAccessView(data.Get(),&d,&uav));
        }
        return true;
    }
    template<class T>void Write(UINT i,UINT offset,T value) {
        std::memcpy(payload.data()+(i+first)*stride+offset,&value,4);
    }
    void Upload(ID3D11DeviceContext* dc) {
        dc->UpdateSubresource(data.Get(),0,nullptr,payload.data(),0,0);
    }
};
struct Fixture {
    const Original& source;
    ID3D11Device* device;
    ID3D11DeviceContext* dc;
    Kind kind;
    UINT count,vertices;
    Buffer input[5],target,reference;
    ComPtr<ID3D11Buffer> staging[2],cb;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11Query> work;
    Fixture(const Original& code,ID3D11Device* dev,ID3D11DeviceContext* context,Kind k,UINT n):
        source(code),device(dev),dc(context),kind(k),count(n),vertices(k==Kind::leaf?8*n:4*n){}
    bool Init() {
        const auto& bytes=source.bytes[unsigned(kind)];
        HR(device->CreateComputeShader(bytes.data(),bytes.size(),nullptr,&shader));
        D3D11_BUFFER_DESC b{};b.ByteWidth=32;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        HR(device->CreateBuffer(&b,nullptr,&cb));
        if(kind==Kind::leaf) {
            REQUIRE(input[0].Create(device,208,1,1) && input[1].Create(device,68,1,2) &&
                    input[2].Create(device,96,1,1));
            for(UINT k=0;k<4;++k) {
                input[0].Write(0,48*k+0,.125f*k);
                input[0].Write(0,48*k+4,.25f*k);
                input[0].Write(0,48*k+8,.5f);
                input[0].Write(0,48*k+12,1.f);
                input[0].Write(0,48*k+20,1.f);
                input[2].Write(0,16*k+k*4,1.f);
            }
            input[2].Write(0,76,1.f);input[2].Write(0,80,1.f);input[2].Write(0,84,.25f);
        }
        REQUIRE(input[3].Create(device,16,7,2) && input[4].Create(device,kind==Kind::leaf?48:32,count,3));
        REQUIRE(target.Create(device,80,vertices+4,2,true) && reference.Create(device,80,vertices+4,2,true));
        b.ByteWidth=UINT(target.payload.size());b.BindFlags=0;b.Usage=D3D11_USAGE_STAGING;b.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(auto& item:staging)HR(device->CreateBuffer(&b,nullptr,&item));
        const D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};
        HR(device->CreateQuery(&q,&work));
        return true;
    }
    Command Bind(UINT seed) {
        dc->ClearState();
        for(UINT i=0;i<7;++i) {
            input[3].Write(i,0,.25f*i);input[3].Write(i,4,.06f*seed);
            input[3].Write(i,8,.51f);input[3].Write(i,12,1.f);
        }
        for(UINT i=0;i<count;++i) {
            auto& v=input[4];
            if(kind==Kind::leaf) {
                v.Write(i,4,1u);v.Write(i,8,i%7);v.Write(i,12,i*2);
                v.Write(i,32,1.f);v.Write(i,36,.25f);v.Write(i,40,.5f);
            } else {v.Write(i,4,i%7);v.Write(i,8,.75f);v.Write(i,12,1.25f);}
            v.Write(i,16,float(i%91));v.Write(i,20,1.f+seed);v.Write(i,24,float(i%13));v.Write(i,28,.25f);
        }
        ID3D11ShaderResourceView* views[5]{};
        for(UINT i=0;i<5;++i)if(input[i].data) {
            input[i].Upload(dc);views[i]=input[i].srv.Get();
        }
        for(auto* dst:{&target,&reference}) {
            std::memset(dst->payload.data(),0x30+(seed%10),dst->payload.size());
            dst->Upload(dc);
        }
        Command c{};c.kind=kind;c.code=source.bytes[unsigned(kind)].data();c.shader=shader.Get();
        c.cb=cb.Get();c.target=target.uav.Get();c.x=(count+31)/32;c.y=c.z=1;
        const UINT pattern=1;std::memcpy(c.constants,&pattern,4);
        const float wind[]={float(seed)*.125f,.2f+.04f*seed};
        std::memcpy(c.constants+16,wind,sizeof(wind));
        dc->UpdateSubresource(cb.Get(),0,nullptr,c.constants,0,0);
        dc->CSSetConstantBuffers(0,1,&c.cb);dc->CSSetShader(c.shader,nullptr,0);
        dc->CSSetShaderResources(1,5,views);dc->CSSetUnorderedAccessViews(0,1,reference.uav.GetAddressOf(),nullptr);
        dc->Dispatch(c.x,1,1);dc->CSSetUnorderedAccessViews(0,1,&c.target,nullptr);
        return c;
    }
    bool Same(UINT seed) {
        dc->ClearState();
        dc->CopyResource(staging[0].Get(),target.data.Get());dc->CopyResource(staging[1].Get(),reference.data.Get());
        D3D11_MAPPED_SUBRESOURCE x{},y{};
        HR(dc->Map(staging[0].Get(),0,D3D11_MAP_READ,0,&x));
        if(FAILED(dc->Map(staging[1].Get(),0,D3D11_MAP_READ,0,&y))){dc->Unmap(staging[0].Get(),0);return false;}
        bool equal=!std::memcmp(x.pData,y.pData,target.payload.size());
        auto* data=static_cast<const BYTE*>(x.pData);
        const auto guard=BYTE(0x30+seed%10);
        for(UINT v=0;v<target.payload.size()/80;++v)
            if(v<2 || v>=2+vertices || (kind==Kind::leaf && (v-2)%8>=4))
                for(UINT j=0;j<80;++j)equal&=data[v*80+j]==guard;
        dc->Unmap(staging[0].Get(),0);dc->Unmap(staging[1].Get(),0);
        return equal;
    }
    bool Reject(Renderer& renderer) {
        auto c=Bind(1);Stats s;
        auto bad=c;bad.x++;
        REQUIRE(!renderer.Run(dc,bad,s) && !s.executed && !s.original);
        bad=c;bad.target=reference.uav.Get();
        REQUIRE(!renderer.Run(dc,bad,s) && !s.executed && !s.original);
        bad=c;bad.allowed=[](UINT64) noexcept {return false;};
        REQUIRE(!renderer.Run(dc,bad,s) && !s.executed);
        bad=c;std::memset(bad.constants+16,0,8);
        REQUIRE(renderer.Run(dc,bad,s) && s.original && !s.committed && s.different && !s.approved);
        REQUIRE(!renderer.Run(dc,c,s) && !s.executed);
        REQUIRE(Same(1));renderer.Reset();
        return true;
    }
    bool Step(Renderer& renderer,UINT seed,bool proof,bool retire) {
        auto c=Bind(seed);Stats s;
        dc->Begin(work.Get());const auto accepted=renderer.Run(dc,c,s);dc->End(work.Get());
        std::printf("leaf12 kind=%u count=%u groups=%u proof=%d native=%d compared=%llu changed=%llu different=%llu "
                    "first=%u/%X/%X copies=%u/%u tiles=%u reused=%d approved=%d status=%s hr=%08lX\n",
                    unsigned(kind),count,c.x,s.original,s.committed,s.compared,s.changed,s.different,s.first,
                    s.reference,s.candidate,s.copies11,s.copies12,s.tiles,s.reused,s.approved,s.failure?s.failure:"ok",s.hr);
        REQUIRE(accepted && !s.failure && s.executed && s.original==proof && s.committed!=proof && s.approved);
        REQUIRE(proof?s.Exact():(!s.compared && s.reused));
        REQUIRE(s.elements==count && s.vertices==(kind==Kind::billboard?vertices:vertices+4));
        ComPtr<ID3D11ShaderResourceView> src;dc->CSGetShaderResources(5,1,&src);
        ComPtr<ID3D11UnorderedAccessView> output;dc->CSGetUnorderedAccessViews(0,1,&output);
        REQUIRE(src.Get()==input[4].srv.Get() && output.Get()==target.uav.Get());
        if(retire)renderer.Reset();
        REQUIRE(Same(seed));
        D3D11_QUERY_DATA_PIPELINE_STATISTICS pipeline{};
        REQUIRE(dc->GetData(work.Get(),&pipeline,sizeof(pipeline),0)==S_OK);
        REQUIRE(!pipeline.IAVertices && (proof?pipeline.CSInvocations!=0:!pipeline.CSInvocations));
        return true;
    }
};
}
int main(int argc,char** argv) {
    if(!Contracts())return 1;
    if(argc==1){std::puts("leaf12 contracts passed");return 0;}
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
    for(auto kind:{Kind::billboard,Kind::leaf})for(UINT n:{1u,33u,257u,1053u}) {
        if(!ok || (!matrix && n!=33))continue;
        Renderer engine;
        Fixture fixture(original,device.Get(),dc.Get(),kind,n);
        ok=fixture.Init() && fixture.Reject(engine) && fixture.Step(engine,1,true,false) &&
           fixture.Step(engine,2,false,false) && fixture.Step(engine,3,false,true);
        dc->ClearState();engine.Reset();
    }
    dc->Flush();
    if(debug && !layers.Finish(gbv))ok=false;
    std::printf("leaf12 result=%s\n",ok?"ok":"failed");
    return ok?0:4;
}
