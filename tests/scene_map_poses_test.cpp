#include "scene_draw/map_poses.cpp"
#include <d3dcompiler.h>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>

namespace crew {
unsigned char* image=nullptr;
Config config;
const Config& Cfg() noexcept {return config;}
unsigned activations=0;
bool nativeActivation=false;
unsigned long long reportedHits=0,reportedStock=0;
void Log(const char* format,...) noexcept {
    va_list args;
    va_start(args,format);
    char line[256]{};
    std::vsnprintf(line,sizeof(line),format,args);
    va_end(args);
    std::puts(line);
    if(std::strncmp(line,"POSES ring active ",18)==0) {
        ++activations;
        nativeActivation=std::strcmp(line,"POSES ring active dimension=11 stride=32")==0;
    }
    unsigned long long hits=0,stock=0;
    if(sscanf_s(line,"POSES ring=%llu stock=%llu",&hits,&stock)==2) {
        reportedHits+=hits;
        reportedStock+=stock;
    }
}
}

namespace {
using namespace crew::scenedraw;
using namespace crew::scenedraw::mapposes;
using Microsoft::WRL::ComPtr;
int checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::printf("FAIL %d: %s\n",__LINE__,#x);}}while(0)
#define REQUIRE_OK(x) do{const HRESULT hr=(x);CHECK(SUCCEEDED(hr));if(FAILED(hr)){std::printf("%s: %08lX\n",#x,hr);return;}}while(0)

void Allocation() {
    std::uint32_t cursor=0;
    CHECK(Take(cursor,1).offset==0);
    CHECK(Take(cursor,513).offset==512);
    CHECK(Take(cursor,32).offset==1536);
    cursor=kCapacity-512;
    const auto full=Take(cursor,512);
    CHECK(full.offset==kCapacity-512 && !full.discard && cursor==kCapacity);
    const auto over=Take(cursor,1);
    CHECK(over.discard && over.offset==0);
    cursor=kCapacity-512;
    const auto extra=Take(cursor,513);
    CHECK(extra.discard && extra.offset==0);

    std::mt19937 random(17583);
    unsigned end=0;
    cursor=0;
    for(unsigned i=0;i<100000;++i) {
        const unsigned bytes=1+random()%65536;
        const unsigned aligned=(end+511)/512*512;
        const auto slice=Take(cursor,bytes);
        CHECK(slice.offset%512==0);
        CHECK(slice.discard==(aligned+bytes>2097152));
        CHECK(slice.discard ? slice.offset==0 : slice.offset>=end && slice.offset==aligned);
        end=slice.offset+bytes;
        CHECK(end<=2097152);
        CHECK(cursor==(end+511)/512*512);
    }
}

void Installation() {
    auto* site=crew::image+0x175D83;
    unsigned char before[18+64];
    std::memcpy(before,site,sizeof(before));
    CHECK(MatchesSite(before));
    before[17]^=1;
    CHECK(!MatchesSite(before));
    InstallMapPoses();
    CHECK(ready && upload==reinterpret_cast<UploadFn>(crew::image+0x1116A10));
    CHECK(site[0]==0xE8);
    auto* thunk=site+5+edf::At<std::int32_t>(site,1);
    CHECK(edf::Readable(thunk,12) && thunk[0]==0x48 && thunk[1]==0xB8 &&
          edf::At<void*>(thunk,2)==reinterpret_cast<void*>(&Poses) && thunk[10]==0xFF && thunk[11]==0xE0);
    constexpr unsigned char nops[]={0x0F,0x1F,0x84,0,0,0,0,0,0x0F,0x1F,0x44,0,0};
    CHECK(std::memcmp(site+5,nops,sizeof(nops))==0);
    CHECK(std::memcmp(site+18,before+18,64)==0);
    std::memcpy(before,site,sizeof(before));
    InstallMapPoses();
    CHECK(std::memcmp(site,before,sizeof(before))==0);
    CHECK(viewEdges[0].load()==ViewEdge && !viewEdges[1].load());
}

void MeasureChain(const wchar_t* executable) {
    // A shared compiler cache can preserve another worktree's __FILE__.
    const auto root=std::filesystem::absolute(executable).parent_path().parent_path();
    std::ifstream file(root/"src/scene_draw/measure.cpp");
    CHECK(file.is_open());
    const std::string code((std::istreambuf_iterator<char>(file)),{});
    CHECK(code.find("using PoseFn=void*(__fastcall*)")!=std::string::npos);
    const auto hook=code.find("void* __fastcall PosesHook(");
    const auto end=code.find("\n}",hook);
    CHECK(end!=std::string::npos && code.find("return nextPoses(target,ctx,first,count,data);",hook)<end);
}

struct Holder {ID3D11Buffer* source;ID3D11ShaderResourceView* view;};
struct Target {unsigned char pad[0x20]{};Holder* holder;};
struct Context {void* pad=nullptr;ID3D11DeviceContext* dc;};
struct Call {
    unsigned calls=0;
    void* target=nullptr;
    void* ctx=nullptr;
    int first=0,count=0;
    const void* data=nullptr;
} last;
void __fastcall Stock(void* target,void* ctx,int first,int count,const void* data) {
    last={last.calls+1,target,ctx,first,count,data};
}

struct Source {
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> view;
    Holder holder{};
    ComPtr<ID3D11UnorderedAccessView> uav;

    void Native(ID3D11Device* device,bool raw=false) {
        // The original creator fills the holder at owner+8 through the device at renderer+0x80.
        struct NativeHolder {Holder pair; ID3D11UnorderedAccessView* output; UINT bytes;};
        NativeHolder result{};
        struct Owner {void* pad; NativeHolder* value; void* unused[2];} owner{nullptr,&result,{}};
        struct Renderer {unsigned char pad[0x80]; ID3D11Device* value;} renderer{{},device};
        using CreateFn=bool(__fastcall*)(Owner*,Renderer*,const D3D11_BUFFER_DESC*,const D3D11_SUBRESOURCE_DATA*);
        const auto create=reinterpret_cast<CreateFn>(crew::image+0x113F520);
        D3D11_BUFFER_DESC d{};
        d.ByteWidth=9000*32;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        d.MiscFlags=raw ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d.StructureByteStride=raw ? 0u : 32u;
        CHECK(create(&owner,&renderer,&d,nullptr));
        holder=result.pair;
        buffer.Attach(holder.source);
        view.Attach(holder.view);
        uav.Attach(result.output);
        CHECK(buffer && view && result.bytes==d.ByteWidth);
        if(!view)return;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        view->GetDesc(&v);
        CHECK(v.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX);
        CHECK(v.Format==(raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN));
        CHECK(v.BufferEx.Flags==(raw ? D3D11_BUFFEREX_SRV_FLAG_RAW : 0u));
        CHECK(!v.BufferEx.FirstElement && v.BufferEx.NumElements==d.ByteWidth/(raw ? 4 : 32));
        CHECK(raw || uav);
        if(!raw) {
            // Isolate the flag check: a real RAW view also fails the format check.
            CHECK(Format::Read(d,v).bytes==32);
            v.BufferEx.Flags=D3D11_BUFFEREX_SRV_FLAG_RAW;
            CHECK(!Format::Read(d,v).bytes);
        }
    }

    void Make(ID3D11Device* device,DXGI_FORMAT type) {
        const bool structured=type==DXGI_FORMAT_UNKNOWN;
        D3D11_BUFFER_DESC d{};
        d.ByteWidth=131072;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        d.Usage=D3D11_USAGE_DEFAULT;
        if(structured) {
            d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride=32;
        }
        REQUIRE_OK(device->CreateBuffer(&d,nullptr,&buffer));
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        srv.Format=type;
        srv.Buffer.NumElements=d.ByteWidth/(structured ? 32 : type==DXGI_FORMAT_R32_FLOAT ? 4 : 16);
        REQUIRE_OK(device->CreateShaderResourceView(buffer.Get(),&srv,&view));
        holder={buffer.Get(),view.Get()};
    }
};

void ExpectStock(Context& ctx,Holder holder,int first=0,int count=1) {
    Target target{{},&holder};
    unsigned data[8]{};
    const auto calls=last.calls;
    const auto cursor=ring.cursor;
    CHECK(Poses(&target,&ctx,first,count,data)==holder.view);
    CHECK(last.calls==calls+1 && last.target==&target && last.ctx==&ctx &&
          last.first==first && last.count==count && last.data==data);
    CHECK(cursor==ring.cursor);
}

void Isolation(Context& ctx,Holder& holder) {
    ComPtr<ID3D11DeviceContext> deferred;
    REQUIRE_OK(ring.device->CreateDeferredContext(0,&deferred));
    Context recording{nullptr,deferred.Get()};
    Target target{{},&holder};
    unsigned data[8]{};
    const auto cursor=ring.cursor,entries=ring.entries;
    const auto buffer=ring.buffer;
    const auto hits=crew::reportedHits+stats.hits,stock=crew::reportedStock+stats.stock;
    const auto unchanged=[&] {
        CHECK(ring.cursor==cursor && ring.entries==entries && !ring.disabled);
        CHECK(ring.context.Get()==ctx.dc && ring.buffer.Get()==buffer.Get());
        CHECK(crew::reportedHits+stats.hits==hits && crew::reportedStock+stats.stock==stock);
    };
    const auto calls=last.calls;
    void* result=nullptr;
    // Keep the world view open while a worker with the very same immediate context uploads.
    std::thread worker([&]{result=Poses(&target,&ctx,0,1,data);});
    worker.join();
    CHECK(result==holder.view && last.calls==calls+1 && last.target==&target &&
          last.ctx==&ctx && !last.first && last.count==1 && last.data==data);
    unchanged();
    ExpectStock(recording,holder);
    unchanged();
}

void Fallbacks() {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    REQUIRE_OK(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&dc));
    Context ctx{nullptr,dc.Get()};
    Source good,bad;
    good.Make(device.Get(),DXGI_FORMAT_R32G32B32A32_FLOAT);
    bad.Make(device.Get(),DXGI_FORMAT_R32_FLOAT);
    if(!good.view || !bad.view)return;
    crew::config.scenePoses=1;
    ExpectStock(ctx,good.holder);
    NoteViewEdge(nullptr,nullptr,true);
    crew::config.scenePoses=0;
    ExpectStock(ctx,good.holder);
    crew::config.scenePoses=1;
    ready=false;
    ExpectStock(ctx,good.holder);
    ready=true;
    ExpectStock(ctx,good.holder,1);
    ExpectStock(ctx,good.holder,0,0);
    ExpectStock(ctx,good.holder,0,-1);
    ExpectStock(ctx,good.holder,0,2049);
    ExpectStock(ctx,{good.buffer.Get(),nullptr});
    CHECK(!ring.device);
    ExpectStock(ctx,bad.holder);
    CHECK(ring.disabled);
    ExpectStock(ctx,good.holder);
    NoteViewEdge(nullptr,nullptr,false);
}

void Warp(bool structured,bool native=false) {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    REQUIRE_OK(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&dc));
    Context ctx{nullptr,dc.Get()};
    Source source,other,raw;
    if(native) {
        source.Native(device.Get());
        raw.Native(device.Get(),true);
    } else source.Make(device.Get(),structured ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R32G32B32A32_FLOAT);
    other.Make(device.Get(),structured ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_UNKNOWN);
    if(!source.view || !other.view)return;
    Target target{{},&source.holder};
    const char* code=structured ? R"(
        struct Pose { uint4 a; uint4 b; };
        StructuredBuffer<Pose> poses : register(t0);
        RWBuffer<uint4> result : register(u0);
        [numthreads(1,1,1)] void main(uint3 id : SV_DispatchThreadID) {
            result[2*id.x]=poses[id.x].a;
            result[2*id.x+1]=poses[id.x].b;
        })" : R"(
        Buffer<float4> poses : register(t0);
        RWBuffer<uint4> result : register(u0);
        [numthreads(1,1,1)] void main(uint3 id : SV_DispatchThreadID) {
            result[2*id.x]=asuint(poses[2*id.x]);
            result[2*id.x+1]=asuint(poses[2*id.x+1]);
        })";
    ComPtr<ID3DBlob> blob;
    REQUIRE_OK(D3DCompile(code,std::strlen(code),nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&blob,nullptr));
    ComPtr<ID3D11ComputeShader> shader;
    REQUIRE_OK(device->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
    dc->CSSetShader(shader.Get(),nullptr,0);
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth=65536;
    desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Buffer> output,readback;
    REQUIRE_OK(device->CreateBuffer(&desc,nullptr,&output));
    desc.BindFlags=0;
    desc.Usage=D3D11_USAGE_STAGING;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    REQUIRE_OK(device->CreateBuffer(&desc,nullptr,&readback));
    D3D11_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format=DXGI_FORMAT_R32G32B32A32_UINT;
    uav.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
    uav.Buffer.NumElements=4096;
    ComPtr<ID3D11UnorderedAccessView> out;
    REQUIRE_OK(device->CreateUnorderedAccessView(output.Get(),&uav,&out));
    dc->CSSetUnorderedAccessViews(0,1,out.GetAddressOf(),nullptr);

    NoteViewEdge(nullptr,nullptr,true);
    const unsigned calls=last.calls;
    const auto before=crew::reportedHits+stats.hits;
    unsigned ringHits=0;
    unsigned end=0,wraps=0;
    ID3D11ShaderResourceView* firstView=nullptr;
    std::array<unsigned,65536/4> data{};
    for(unsigned i=0;i<500;++i) {
        const unsigned count=i==0 ? 2048 : i*173%499+1;
        const unsigned bytes=count*32;
        // Keep the float inputs normal so typed loads preserve every bit.
        for(unsigned j=0;j<count*8;++j)data[j]=0x3F800000u | (i<<14) | j;
        auto* view=static_cast<ID3D11ShaderResourceView*>(Poses(&target,&ctx,0,int(count),data.data()));
        CHECK(view && view!=source.view.Get() && last.calls==calls);
        if(!view || last.calls!=calls) {
            NoteViewEdge(nullptr,nullptr,false);
            return;
        }
        if(view!=source.view.Get())++ringHits;
        unsigned start=(end+511)/512*512;
        if(start+bytes>2097152) {
            start=0;
            ++wraps;
            CHECK(view==firstView);
        }
        end=start+bytes;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        view->GetDesc(&v);
        const unsigned stride=structured ? 32 : 16;
        CHECK(v.Format==(structured ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R32G32B32A32_FLOAT));
        CHECK(v.ViewDimension==(native ? D3D11_SRV_DIMENSION_BUFFEREX : D3D11_SRV_DIMENSION_BUFFER));
        const bool ex=v.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
        CHECK(!ex || !v.BufferEx.Flags);
        CHECK((ex ? v.BufferEx.FirstElement : v.Buffer.FirstElement)*stride==start);
        CHECK((ex ? v.BufferEx.NumElements : v.Buffer.NumElements)*stride==(2097152-start<65536 ? 2097152-start : 65536));
        if(!i) {
            firstView=view;
            CHECK(ring.device.Get()==device.Get() && ring.entries==1);
            D3D11_BUFFER_DESC b{};
            ring.buffer->GetDesc(&b);
            CHECK(b.ByteWidth==2097152 && b.Usage==D3D11_USAGE_DYNAMIC &&
                  b.CPUAccessFlags==D3D11_CPU_ACCESS_WRITE && b.BindFlags==D3D11_BIND_SHADER_RESOURCE);
            CHECK(b.StructureByteStride==(structured ? 32u : 0u));
            CHECK(b.MiscFlags==(structured ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0u));
        }
        dc->CSSetShaderResources(0,1,&view);
        dc->Dispatch(count,1,1);
        dc->CopyResource(readback.Get(),output.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        REQUIRE_OK(dc->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped));
        CHECK(std::memcmp(mapped.pData,data.data(),bytes)==0);
        dc->Unmap(readback.Get(),0);
    }
    CHECK(wraps>0);
    CHECK(ringHits==500);
    CHECK(crew::reportedHits+stats.hits==before+ringHits);
    CHECK(crew::activations==1 && crew::nativeActivation);
    CHECK(ring.entries==1);
    if(native)Isolation(ctx,source.holder);
    ExpectStock(ctx,other.holder);
    ExpectStock(ctx,other.holder);
    CHECK(ring.entries==2);
    Source plain;
    if(native) {
        ExpectStock(ctx,raw.holder);
        // Same device and stride, same offset after wrap, different kind of view.
        plain.Make(device.Get(),DXGI_FORMAT_UNKNOWN);
        Target plainTarget{{},&plain.holder};
        ring.cursor=kCapacity;
        auto* view=static_cast<ID3D11ShaderResourceView*>(Poses(&plainTarget,&ctx,0,1,data.data()));
        CHECK(view && view!=plain.view.Get() && view!=firstView);
        if(view) {
            D3D11_SHADER_RESOURCE_VIEW_DESC v{};
            view->GetDesc(&v);
            CHECK(v.ViewDimension==D3D11_SRV_DIMENSION_BUFFER && !v.Buffer.FirstElement);
        }
    }
    NoteViewEdge(nullptr,nullptr,true);
    CHECK(!ring.entries && depth==2);
    NoteViewEdge(nullptr,nullptr,false);
    CHECK(depth==1);
    NoteViewEdge(nullptr,nullptr,false);
    ExpectStock(ctx,source.holder);
    dc->ClearState();
    std::printf("WARP %s: ring=%u, %u wraps\n",native ? "native BUFFEREX" : structured ? "structured" : "float4",ringHits,wraps);
}
}

int wmain(int argc,wchar_t** argv) {
    if(argc!=2 || !*argv[1])return 77;
    const auto module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    CHECK(module!=nullptr);
    if(!module)return 1;
    crew::image=reinterpret_cast<unsigned char*>(module);
    Allocation();
    MeasureChain(argv[0]);
    Installation();
    if(ready) {
        upload=Stock;
        crew::config.debug=true;
        Fallbacks();
        CHECK(!crew::activations);
        Warp(true,true);
        Warp(true);
        Warp(false);
    }
    FreeLibrary(module);
    std::printf("scene map poses: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
