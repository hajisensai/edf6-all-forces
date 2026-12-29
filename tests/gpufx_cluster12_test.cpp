// Driver-independent contracts by default. --warp and --hardware read
// only the cluster CS blob from the user's local PE, never executing the DLL.
#include "gpufx/gpufx_cluster12.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
using namespace crew::cluster12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("cluster12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("cluster12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
bool Contracts() {
    Command c;
    c.x=c.z=1;c.y=cells;c.count=maxLights;
    REQUIRE(c.Valid());++c.count;REQUIRE(!c.Valid());c.count=0;--c.y;REQUIRE(!c.Valid());
    Stats s;s.executed=s.original=true;s.compared=outputBytes;s.inputCompared=inputBytes;
    REQUIRE(!s.Exact(0));s.changed[1]=4;REQUIRE(!s.Exact(0));
    s.controlExecuted=s.controlOriginal=true;
    s.control.compared=outputBytes;s.control.inputCompared=inputBytes;
    for(auto& v:s.control.changed)v=cells*4;
    REQUIRE(s.Exact(0) && !s.Exact(1));
    --s.control.changed[0];REQUIRE(!s.Exact(0));++s.control.changed[0];
    ++s.control.maskErrors;REQUIRE(!s.Exact(0));s.control.maskErrors=0;
    ++s.flagErrors;REQUIRE(!s.Exact(0));s.flagErrors=0;
    s.hostCount=s.nativeCount=6;REQUIRE(!s.Exact(6));
    s.controlExecuted=s.controlOriginal=false;
    REQUIRE(s.Exact(6) && !s.Exact(0));
    s.returnedDifferent=1;REQUIRE(!s.Exact(6));s.returnedDifferent=0;
    s.inputDifferent=1;REQUIRE(!s.Exact(6));s.inputDifferent=0;
    s.different=1;REQUIRE(!s.Exact(6));
    Renderer renderer;
    REQUIRE(!renderer.Run(nullptr,c,s) && s.failure && !s.executed);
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
        std::printf("cluster12 validation gpu=%d warnings=%u errors=%u\n",gbv,warnings,errors);
        return a && b && !warnings && !errors;
    }
};
struct Array {
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11UnorderedAccessView> uav;
    ComPtr<ID3D11ShaderResourceView> srv;
    bool Make(ID3D11Device* device,UINT stride,UINT n) {
        D3D11_BUFFER_DESC d{};d.ByteWidth=n*stride;d.StructureByteStride=stride;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        HR(device->CreateBuffer(&d,nullptr,&buffer));
        D3D11_SHADER_RESOURCE_VIEW_DESC s{};
        s.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;s.BufferEx.NumElements=n;
        HR(device->CreateShaderResourceView(buffer.Get(),&s,&srv));
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;u.Buffer.NumElements=n;
        HR(device->CreateUnorderedAccessView(buffer.Get(),&u,&uav));return true;
    }
};
struct Snapshot {
    ComPtr<ID3D11Buffer> rows[2];
    UINT count=0,seed=0;
    bool Make(ID3D11Device* dev) {
        D3D11_BUFFER_DESC d{};d.ByteWidth=outputBytes;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(auto& row:rows)HR(dev->CreateBuffer(&d,nullptr,&row));
        return true;
    }
    void Capture(ID3D11DeviceContext* dc,const Array (&actual)[3],const Array (&stock)[3],UINT n,UINT frame) {
        count=n;seed=frame;
        dc->ClearState();
        for(UINT i=0;i<3;++i) {
            dc->CopySubresourceRegion(rows[0].Get(),0,i*planeBytes,0,0,actual[i].buffer.Get(),0,nullptr);
            dc->CopySubresourceRegion(rows[1].Get(),0,i*planeBytes,0,0,stock[i].buffer.Get(),0,nullptr);
        }
    }
    static UINT Word(UINT role,UINT frame,UINT index) noexcept {
        return 0x55000000u+role*0x100000u+frame*0x4000u+index;
    }
    bool Same(ID3D11DeviceContext* dc) {
        D3D11_MAPPED_SUBRESOURCE a{},b{};
        HR(dc->Map(rows[0].Get(),0,D3D11_MAP_READ,0,&a));
        if(FAILED(dc->Map(rows[1].Get(),0,D3D11_MAP_READ,0,&b))){dc->Unmap(rows[0].Get(),0);return false;}
        bool same=!std::memcmp(a.pData,b.pData,outputBytes);
        const auto* words=static_cast<const UINT*>(a.pData);
        const UINT used=(count+31)/32;
        unsigned active[3]{};
        for(UINT i=0;i<3;++i)for(UINT row=0;row<cells;++row) {
            const auto* w=words+(i*cells+row)*65;
            for(UINT j=used;j<64;++j)if(w[j]!=Word(i,seed,row*65+j))same=false;
            if(w[64]==UINT_MAX)++active[i];else if(w[64])same=false;
        }
        dc->Unmap(rows[0].Get(),0);dc->Unmap(rows[1].Get(),0);
        REQUIRE(same);
        for(auto n:active)REQUIRE(count?n>0:n==0);
        return true;
    }
};
struct Fixture {
    const Original& file;
    ID3D11Device* device;
    ID3D11DeviceContext* dc;
    ComPtr<ID3D11ComputeShader> shader11;
    ComPtr<ID3D11Buffer> cb[2];
    Array input,outputs[3],reference[3];
    ComPtr<ID3D11Query> stats;
    Fixture(const Original& original,ID3D11Device* dev,ID3D11DeviceContext* context):file(original),device(dev),dc(context){}
    bool Init() {
        HR(device->CreateComputeShader(file.bytes.data(),file.bytes.size(),nullptr,&shader11));
        D3D11_BUFFER_DESC d{};d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        d.ByteWidth=cameraBytes;HR(device->CreateBuffer(&d,nullptr,&cb[0]));
        d.ByteWidth=lightingBytes;HR(device->CreateBuffer(&d,nullptr,&cb[1]));
        REQUIRE(input.Make(device,lightBytes,maxLights));
        for(UINT i=0;i<3;++i)REQUIRE(outputs[i].Make(device,cellBytes,cells) && reference[i].Make(device,cellBytes,cells));
        const D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};
        HR(device->CreateQuery(&q,&stats));
        return true;
    }
    Command Prepare(UINT count,UINT seed,bool clear=false) {
        dc->ClearState();
        float camera[cameraBytes/4]{};
        camera[64]=1.f+.01f*seed;camera[69]=1.f;camera[74]=1.f;camera[79]=1.f;
        camera[67]=float(seed%9)*.012f;
        unsigned char lighting[lightingBytes]{};
        std::memcpy(lighting+countOffset,&count,4);
        dc->UpdateSubresource(cb[0].Get(),0,nullptr,camera,0,0);
        dc->UpdateSubresource(cb[1].Get(),0,nullptr,lighting,0,0);
        std::vector<float> lights(maxLights*16);
        for(UINT j=0;j<maxLights;++j) {
            auto* point=lights.data()+j*16;
            point[0]=float((j*29+seed)%101)*.0195f-1.f;
            point[1]=float((j*3+seed)%101)*.019f-1.f;
            point[2]=float((j*7+seed)%131)*.007f;
            point[3]=j?.03125f:2.f;
            point[4]=float(j);point[7]=float(seed);
            point[12]=j?point[2]-.015625f:0.f;point[13]=j?point[2]+.015625f:1.f;
        }
        dc->UpdateSubresource(input.buffer.Get(),0,nullptr,lights.data(),0,0);
        Command c{};c.code=file.bytes.data();c.cs=shader11.Get();c.count=count;c.x=c.z=1;c.y=cells;
        c.cb[0]=cb[0].Get();c.cb[1]=cb[1].Get();c.lights=input.srv.Get();
        ID3D11UnorderedAccessView* stock[3]{};
        for(UINT i=0;i<3;++i) {
            std::vector<UINT> words(planeBytes/4);
            for(UINT j=0;j<words.size();++j)
                words[j]=clear && j%65==64?0u:Snapshot::Word(i,seed,j);
            dc->UpdateSubresource(outputs[i].buffer.Get(),0,nullptr,words.data(),0,0);
            dc->UpdateSubresource(reference[i].buffer.Get(),0,nullptr,words.data(),0,0);
            stock[i]=reference[i].uav.Get();c.out[i]=outputs[i].uav.Get();
        }
        dc->CSSetShader(c.cs,nullptr,0);
        dc->CSSetConstantBuffers(0,1,c.cb);dc->CSSetConstantBuffers(2,1,c.cb+1);
        dc->CSSetShaderResources(0,1,&c.lights);
        dc->CSSetUnorderedAccessViews(0,3,stock,nullptr);dc->Dispatch(1,cells,1);
        dc->CSSetUnorderedAccessViews(0,3,c.out,nullptr);
        return c;
    }
    bool Negative(Renderer& engine) {
        auto c=Prepare(32,1);
        Stats s;
        auto bad=c;bad.count=maxLights+1;
        REQUIRE(!engine.Run(dc,bad,s) && !s.executed);
        bad=c;bad.y=1;REQUIRE(!engine.Run(dc,bad,s) && !s.executed);
        bad=c;bad.out[0]=bad.out[1];REQUIRE(!engine.Run(dc,bad,s) && !s.executed);
        bad=c;bad.lights=outputs[0].srv.Get();REQUIRE(!engine.Run(dc,bad,s) && !s.executed);
        bad=c;bad.allowed=[](UINT64) noexcept {return false;};
        REQUIRE(!engine.Run(dc,bad,s) && !s.executed);
        bad=c;bad.count=31;
        REQUIRE(engine.Run(dc,bad,s) && s.original && !s.approved && s.hostCount==32 && s.nativeCount==32 &&
                !s.different && s.failure && s.inputCompared==inputBytes);
        REQUIRE(!engine.Run(dc,c,s) && !s.executed);
        engine.Reset();
        c=Prepare(0,2,true);
        REQUIRE(engine.Run(dc,c,s) && s.original && s.Exact(0) && s.approved && !s.committed &&
                !s.changed[0] && !s.changed[1] && !s.changed[2]);
        REQUIRE(s.controlExecuted && s.controlOriginal && !s.inputSeedErrors &&
                s.control.changed[0]==512 && s.control.changed[1]==512 && s.control.changed[2]==512);
        std::printf("cluster12 empty original=%u private=%u flags=%u/%u/%u maskErrors=%u exact=1\n",
            s.compared,s.control.compared,s.control.changed[0],s.control.changed[1],
            s.control.changed[2],s.control.maskErrors);
        Snapshot check;
        REQUIRE(check.Make(device));
        check.Capture(dc,outputs,reference,0,2);REQUIRE(check.Same(dc));
        c=Prepare(0,3);
        REQUIRE(engine.Run(dc,c,s) && s.committed && !s.original && !s.controlExecuted);
        check.Capture(dc,outputs,reference,0,3);REQUIRE(check.Same(dc));
        return true;
    }
    bool Test(Renderer& engine,bool matrix) {
        REQUIRE(Negative(engine));
        Snapshot snap;REQUIRE(snap.Make(device));
        UINT i=0;
        for(UINT n:{1u,0u,2u,31u,32u,33u,64u,255u,256u,257u,2047u,2048u}) {
            const auto c=Prepare(n,4+i);Stats s;
            dc->Begin(stats.Get());const bool taken=engine.Run(dc,c,s);dc->End(stats.Get());
            std::printf("cluster12 lights=%u host=%u gpu=%u proof=%d native=%d compared=%u changed=%u/%u/%u "
                        "inputs=%u inputDiff=%u outputDiff=%u diff=%u first=%u/%X/%X reused=%d approved=%d status=%s hr=%08lX\n",
                n,s.hostCount,s.nativeCount,s.original,s.committed,s.compared,s.changed[0],s.changed[1],s.changed[2],
                s.inputCompared,s.inputDifferent,s.returnedDifferent,s.different,s.first,s.reference,s.candidate,
                s.reused,s.approved,s.failure?s.failure:"ok",s.hr);
            REQUIRE(taken && !s.failure && s.executed && s.approved && (i?s.committed:s.Exact(n)));
            REQUIRE(s.copies11==13 && s.copies12==8 && (i<2 || s.reused));
            ComPtr<ID3D11ShaderResourceView> src;dc->CSGetShaderResources(0,1,&src);
            REQUIRE(src.Get()==input.srv.Get());
            for(UINT a=0;a<3;++a) {
                ComPtr<ID3D11UnorderedAccessView> dst;dc->CSGetUnorderedAccessViews(a,1,&dst);
                REQUIRE(dst.Get()==c.out[a]);
            }
            snap.Capture(dc,outputs,reference,n,4+i);
            REQUIRE(snap.Same(dc));
            D3D11_QUERY_DATA_PIPELINE_STATISTICS q{};
            REQUIRE(dc->GetData(stats.Get(),&q,sizeof(q),0)==S_OK && (i?!q.CSInvocations:q.CSInvocations>0));
            if(++i==3 && !matrix)return true;
        }
        // The stock frame can issue six distinct cluster commands in a
        // row. Keep all transfers queued and retire before CPU inspection.
        constexpr UINT order[]={2048,1,32,0,1733,257};
        Snapshot batch[6];
        for(UINT j=0;j<6;++j) {
            REQUIRE(batch[j].Make(device));
            const auto c=Prepare(order[j],21+j);Stats s;
            REQUIRE(engine.Run(dc,c,s) && s.committed && !s.original && !s.inputCompared);
            batch[j].Capture(dc,outputs,reference,order[j],21+j);
        }
        engine.Reset();
        for(auto& item:batch)REQUIRE(item.Same(dc));
        std::puts("cluster12 batch=6 exact=6 immediate=0 retire=1");
        auto c=Prepare(maxLights,37);Stats s;
        REQUIRE(engine.Run(dc,c,s) && s.Exact(maxLights));
        // Populated proof cannot authorize even one empty batch.
        c=Prepare(0,38);
        REQUIRE(engine.Run(dc,c,s) && s.original && s.Exact(0) && s.controlExecuted && !s.committed);
        c=Prepare(maxLights,39);
        REQUIRE(engine.Run(dc,c,s) && s.committed && !s.controlExecuted);
        return true;
    }
};
}
int main(int argc,char** argv) {
    if(!Contracts())return 1;
    if(argc==1){std::puts("cluster12 contracts passed");return 0;}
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
    bool ok=false;
    {
        Fixture fixture(original,device.Get(),dc.Get());
        Renderer engine;
        ok=fixture.Init() && fixture.Test(engine,matrix);
        dc->ClearState();engine.Reset();
    }
    dc->Flush();
    if(debug && !layers.Finish(gbv))ok=false;
    std::printf("cluster12 result=%s\n",ok?"ok":"failed");
    return ok?0:4;
}
