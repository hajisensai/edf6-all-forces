// Production hooks with recording init/destruction and per-instance chunks. Optional EDF.dll mode executes the
// real empty chunk constructor, shared_ptr destructor and deactivation in a DONT_RESOLVE_DLL_REFERENCES mapping.
// Optional WARP test uses local buffers. No game process, view rendering or game-directory writes.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <atomic>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <wrl/client.h>
DWORD TestWait(HANDLE,DWORD);
#define WaitForSingleObject TestWait
#include "../src/fieldshare.cpp"
#undef WaitForSingleObject

namespace crew {
unsigned char* image=nullptr;
Config config{};
const Config& Cfg() noexcept { return config; }
void Log(const char*,...) noexcept {}
std::shared_ptr<const void> poolForTest;
std::shared_ptr<const streamworld::fringe::Landscape> landForTest;
std::shared_ptr<const void> StreamPoolIdentity(const float*) noexcept {return poolForTest;}
std::shared_ptr<const streamworld::fringe::Landscape> StreamWorldFringeLoading() noexcept {return landForTest;}
}
namespace {
using namespace crew;
std::atomic<int> allocations{0},deallocations{0},stockTasks{0},starts{0},splatTasks{0};
int checks=0;
bool failAllocation=false,failCtor=false,emptyInit=false,native=false;
unsigned char* destroyDuringWait=nullptr;
HANDLE donorGate=nullptr,donorStarted=nullptr;
unsigned char* blockedRender=nullptr;
unsigned char* reenterRender=nullptr;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}
void* __fastcall Allocate(std::size_t size) {
    if(failAllocation)return nullptr;
    ++allocations;
    return std::calloc(1,size);
}
void __fastcall Delete(void* p,std::size_t) { if(p){++deallocations;std::free(p);} }
void __fastcall Ctor(unsigned char* c) {
    if(failCtor)RaiseException(0xE0000079,0,0,nullptr);
    std::memset(c,0,0x190);
}
void __fastcall DestroyChunk(unsigned char*) {}
void __fastcall DestroyBlock(unsigned char* b) { Delete(b,kChunkBlock); }
void __fastcall Deactivate(unsigned char*) {}
void Jump(std::size_t rva,const void* to) {
    unsigned char code[12]={0x48,0xB8};
    std::memcpy(code+2,&to,8);code[10]=0xFF;code[11]=0xE0;
    DWORD old=0;
    Check(VirtualProtect(image+rva,sizeof(code),PAGE_EXECUTE_READWRITE,&old)!=0,"patch private fixture code");
    std::memcpy(image+rva,code,sizeof(code));
    DWORD ignored=0;VirtualProtect(image+rva,sizeof(code),old,&ignored);
    FlushInstructionCache(GetCurrentProcess(),image+rva,sizeof(code));
}
Ref Make(int type) {
    auto b=static_cast<unsigned char*>(Allocate(kChunkBlock));
    *reinterpret_cast<const void**>(b)=image+kChunkBlockVtbl;
    *reinterpret_cast<long*>(b+8)=1;*reinterpret_cast<long*>(b+12)=1;
    reinterpret_cast<ChunkCtorFn>(image+kEmptyChunk)(b+16);
    auto c=b+16;
    *reinterpret_cast<int*>(c)=type;
    float bounds[8]={1,2,3,0,4,5,6,0};std::memcpy(c+0x10,bounds,sizeof(bounds));
    *reinterpret_cast<unsigned char**>(c+0xF8)=c;
    return {c,b};
}
void** __fastcall StockTask(void**,void** out,int index) {
    ++stockTasks;
    if(splats::building)++splatTasks;
    const Ref r=Make(index%3);out[0]=r.chunk;out[1]=r.block;return out;
}
std::uint64_t __fastcall StockInit(unsigned char* fr,void* device,const void* file,unsigned char* param) {
    ++starts;
    if(reenterRender) {
        auto nested=reenterRender;reenterRender=nullptr;
        InitHook(nested,device,file,param);
    }
    if(fr==blockedRender){SetEvent(donorStarted);Check(::WaitForSingleObject(donorGate,5000)==WAIT_OBJECT_0,"release donor gate");}
    if(emptyInit)return 0;
    auto chunks=new Ref[3]{};
    // The game's task wrapper takes a closure (vtable followed by four captured words) and an index pointer.
    // In native mode run that wrapper too, so the hook sees its real adjusted RCX and dereferenced R8.
    void* closure[5]={nullptr,nullptr,fr,nullptr,param};
    for(int i=0;i<3;++i) {
        if(native)reinterpret_cast<void**(__fastcall*)(void**,void**,int*)>(image+kTaskSigAt)(closure,
            reinterpret_cast<void**>(&chunks[i]),&i);
        else TaskHook(closure+1,reinterpret_cast<void**>(&chunks[i]),i);
    }
    *reinterpret_cast<Ref**>(fr+kChunks)=chunks;
    *reinterpret_cast<std::size_t*>(fr+kChunkCount)=3;
    return 42;
}
void* __fastcall StockDtor(unsigned char* self,unsigned) {
    auto fr=self+kFieldRender;
    auto chunks=*reinterpret_cast<Ref**>(fr+kChunks);
    const auto count=*reinterpret_cast<std::size_t*>(fr+kChunkCount);
    for(std::size_t i=0;i<count;++i)Release(chunks[i].block);
    delete[] chunks;
    *reinterpret_cast<Ref**>(fr+kChunks)=nullptr;
    *reinterpret_cast<std::size_t*>(fr+kChunkCount)=0;
    return self;
}
struct Piece {
    alignas(16) unsigned char bytes[0x1350]{};
    unsigned char* fr(){return bytes+kFieldRender;}
    Ref* chunks(){return *reinterpret_cast<Ref**>(fr()+kChunks);}
};
void Clean() {
    Check(byFmb.empty() && byRender.empty() && pending.empty(),"all cache indices released");
    Check(allocations==deallocations,"all chunk blocks released exactly once");
}

void CheckPool(unsigned char* param) {
    Piece first,copy,different;
    std::vector<unsigned char> file(4660+28*15);
    const unsigned h[]={0x424D46,0x110,127,44,552,556,564,256,4660,15,500};
    std::memcpy(file.data(),h,sizeof h);
    auto clone=file;
    poolForTest=std::make_shared<int>(1);
    const int before=stockTasks;
    InitHook(first.fr(),nullptr,file.data(),param);
    InitHook(copy.fr(),nullptr,clone.data(),param);
    Check(stockTasks==before+3,"equal stream templates from different resources share one decode");
    Check(SharedPoolLeaf(copy.fr(),copy.chunks()[1].chunk,first.chunks()[1].chunk),"movable slot source is recognized");
    clone.back()=1;
    InitHook(different.fr(),nullptr,clone.data(),param);
    Check(stockTasks==before+6,"one changed layer byte takes its own path");
    DtorHook(first.bytes,0);DtorHook(copy.bytes,0);DtorHook(different.bytes,0);
    poolForTest.reset();Clean();
}

std::wstring Wide(const char* name) {
    const int n=MultiByteToWideChar(CP_UTF8,0,name,-1,nullptr,0);
    std::wstring path(static_cast<std::size_t>(n),L'\0');
    MultiByteToWideChar(CP_UTF8,0,name,-1,path.data(),n);
    return path;
}
unsigned char* PrivatePrefix(const char* name,std::size_t bytes=kPlainBytes) {
    HANDLE file=CreateFileW(Wide(name).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    Check(file!=INVALID_HANDLE_VALUE,"read-only plain FMB");
    HANDLE mapping=CreateFileMappingW(file,nullptr,PAGE_WRITECOPY,0,0,nullptr);
    CloseHandle(file);
    Check(mapping!=nullptr,"private file mapping");
    auto data=static_cast<unsigned char*>(MapViewOfFile(mapping,FILE_MAP_COPY,0,0,bytes));
    CloseHandle(mapping);
    Check(data!=nullptr,"plain prefix fits");
    return data;
}
void __fastcall CountDrop(terrain_splat::Native* n) {
    InterlockedDecrement(reinterpret_cast<volatile LONG*>(n->ctrl+8));
}
void CheckSplatBank() {
    using namespace terrain_splat;
    if(!content::LoadHash())return;
    alignas(8) unsigned char ctrl[24]{};
    auto* const refs=reinterpret_cast<volatile LONG*>(ctrl+8);
    *refs=1;
    Native n{ctrl,ctrl,ctrl,ctrl,ctrl};
    Native copy{};copy.vt=n.vt;
    unsigned char bytes[kStride*4]{};
    Key key,changed,other;
    Check(!key.Set(ctrl,16,4,bytes) && !key.Set(ctrl,kStride,0,bytes),"reject unrelated arrays");
    Check(key.Set(ctrl,kStride,4,bytes) && other.Set(ctrl+8,kStride,4,bytes),"weight array keys");
    bytes[sizeof(bytes)-1]=1;
    Check(changed.Set(ctrl,kStride,4,bytes),"last weight byte");
    {
        auto bank=std::make_unique<Bank>(&CountDrop);
        bank->Keep(key,n);bank->Keep(key,n);
        Check(*refs==2 && bank->saved==1,"one temporary native reference for a published key");
        Check(!bank->Borrow(changed,copy) && !bank->Borrow(other,copy),"never share altered weights or devices");
        Check(bank->Borrow(key,copy) && *refs==3 && copy.alias==n.alias,"each consumer owns a native reference");
        Check(!bank->Borrow(key,copy),"nonempty native wrapper stays untouched");
        std::atomic<int> hits{0};
        auto take=[&] {
            Native out{};out.vt=n.vt;
            if(bank->Borrow(key,out)){++hits;CountDrop(&out);}
        };
        std::thread a(take),b(take);a.join();b.join();
        Check(hits==2 && bank->hits==3 && bank->bytes==3*sizeof(bytes),"worker reuse accounting");
    }
    Check(*refs==2,"the live wrapper survives the end of the load");
    CountDrop(&copy);CountDrop(&n);Check(*refs==0,"balanced native releases");

    // Two native creations completed before either worker's first result
    // became visible to the other. Only one of their unpublished references
    // can be returned to the native destructor.
    alignas(8) unsigned char ca[24]{},cb[24]{};
    auto* const ra=reinterpret_cast<volatile LONG*>(ca+8);
    auto* const rb=reinterpret_cast<volatile LONG*>(cb+8);
    *ra=1;*rb=1;
    Native one{ctrl,ca,ca,ctrl,ca},two{ctrl,cb,cb,ctrl,cb};
    {
        auto bank=std::make_unique<Bank>(&CountDrop);
        std::atomic<unsigned> losers{0};
        auto publish=[&](Native* mesh) {
            auto unused=bank->Keep(key,*mesh);
            if(unused.ctrl) {
                ++losers;
                Native nested{};nested.vt=ctrl;
                if(bank->Borrow(key,nested))CountDrop(&nested); // release may re-enter
                CountDrop(&unused);
            }
        };
        std::thread a(publish,&one),b(publish,&two);a.join();b.join();
        Check(losers==1 && bank->saved==1 && bank->races==1 && bank->hits==2 &&
              bank->bytes==2*sizeof(bytes),"concurrent publication keeps one owner and allows reentry");
        Check(one.ctrl==two.ctrl && *ra+*rb==3 && (*ra==0 || *rb==0),"both native consumers share the winner");
        auto otherRenderer=one;otherRenderer.renderer=cb;otherRenderer.ctrl=ctrl;
        otherRenderer.resource=otherRenderer.alias=ctrl;
        Check(!bank->Keep(key,otherRenderer).ctrl && otherRenderer.ctrl==ctrl,"renderer mismatch keeps ordinary result");
        auto otherType=otherRenderer;otherType.renderer=ctrl;otherType.vt=ca;
        Check(!bank->Keep(key,otherType).ctrl && otherType.ctrl==ctrl,"wrapper type mismatch is never published over");
    }
    Check(*ra+*rb==2,"both consumers outlive the temporary publication bank");
    CountDrop(&one);CountDrop(&two);
    Check(!*ra && !*rb,"both initial allocations are released exactly once");
}
void CheckNativeSplats() {
    using Microsoft::WRL::ComPtr;
    using namespace terrain_splat;
    const auto lib=LoadLibraryExW(L"d3d11.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib)return;
    const auto proc=GetProcAddress(lib,"D3D11CreateDevice");
    decltype(&D3D11CreateDevice) create=nullptr;
    std::memcpy(&create,&proc,sizeof proc);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if(!create || FAILED(create(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
                                &device,nullptr,&context)))return;
    // Isolated EDF.dll: choose the native immediate-release thread and
    // populate the single thread-ID import reached by the wrapper drop.
    DWORD old=0,ignored=0;
    Check(VirtualProtect(image+0x17556A8,8,PAGE_READWRITE,&old)!=0,"thread ID import in private fixture");
    Put(image,0x17556A8,&GetCurrentThreadId);
    VirtualProtect(image+0x17556A8,8,old,&ignored);
    auto* renderer=image+splats::kRenderer;
    Put(renderer,0x80,device.Get());Put(renderer,0x2928,GetCurrentThreadId());
    const auto init=reinterpret_cast<void(__fastcall*)(Native*)>(image+0x1116740);
    const auto destroy=reinterpret_cast<DestroyFn>(image+splats::kDestroy);
    Native first{},copy{},other{},outside{};
    init(&first);init(&copy);init(&other);init(&outside);
    unsigned char bytes[kStride*16]{};
    bytes[10]=77;
    {
        auto bank=std::make_unique<Bank>(destroy);
        splats::building=bank.get();
        Check(splats::Make(&first,renderer,kStride,16,bytes) && bank->saved==1,"native WARP first owner");
        Check(splats::Make(&copy,renderer,kStride,16,bytes) && copy.ctrl==first.ctrl,"same weight data on native wrappers");
        bytes[sizeof(bytes)-1]=1;
        Check(splats::Make(&other,renderer,kStride,16,bytes) && other.ctrl!=first.ctrl,"distinct WARP weight data");
        bytes[sizeof(bytes)-1]=0;
        splats::building=nullptr;
        Check(splats::Make(&outside,renderer,kStride,16,bytes) && outside.ctrl!=first.ctrl,"outside the build scope stays independent");
        Key key;
        Check(key.Set(device.Get(),kStride,16,bytes),"native race key");
        const auto losing=outside.ctrl;
        auto unused=bank->Keep(key,outside);
        Check(unused.ctrl==losing && outside.ctrl==first.ctrl && bank->races==1,"native race transfers only the duplicate");
        destroy(&unused);
        destroy(&outside);destroy(&other);destroy(&first);
    }
    auto* buffer=At<ID3D11Buffer*>(copy.resource,0);
    D3D11_BUFFER_DESC desc{};buffer->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    desc.BindFlags=desc.MiscFlags=desc.StructureByteStride=0;
    ComPtr<ID3D11Buffer> read;
    Check(SUCCEEDED(device->CreateBuffer(&desc,nullptr,&read)),"WARP staging");
    context->CopyResource(read.Get(),buffer);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    Check(SUCCEEDED(context->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped)),"WARP weight readback");
    Check(desc.ByteWidth==sizeof(bytes) && !std::memcmp(mapped.pData,bytes,sizeof(bytes)),"native survivor retains every source byte");
    context->Unmap(read.Get(),0);
    destroy(&copy);Put(renderer,0x80,static_cast<void*>(nullptr));Put(renderer,0x2928,0u);
    Clean();
    std::puts("native structured wrappers and WARP readback passed");
}
void CheckPlain(unsigned char* param,const char* firstName,const char* secondName) {
    auto a=PrivatePrefix(firstName),b=PrivatePrefix(secondName);
    Check(!std::memcmp(a,b,kPlainBytes),"separate native resources have byte-identical render data");
    auto device=param;
    auto& y=reinterpret_cast<float*>(param+kParamWorld)[13];
    const float old=y;
    streamworld::fringe::Profile profile;
    profile.x1=profile.z1=4;profile.cols=profile.rows=2;profile.core.resize(4);
    landForTest=std::make_shared<streamworld::fringe::Landscape>(profile);
    y=-40000.f;
    Check(!RetiredPlain(device,a,param),"reject an authored interior");
    profile.streamedCore=true;
    landForTest=std::make_shared<streamworld::fringe::Landscape>(profile);
    y=0;
    Check(!RetiredPlain(device,a,param),"a live placement never shares with a disabled one");
    y=-40000.f;
    b[kPlainBytes-1]^=1;
    Check(!RetiredPlain(device,b,param),"a change in the last layer record refuses geometry reuse");
    b[kPlainBytes-1]^=1;
    Piece first,copy,otherDevice,otherScene;
    const int before=stockTasks;
    InitHook(first.fr(),device,a,param);
    InitHook(copy.fr(),device,b,param);
    Check(splatTasks==3 && !splats::building,"only verified dormant donor tasks have an active weight bank");
    auto leaf=first.chunks()[1].chunk;
    Check(stockTasks==before+3 && *reinterpret_cast<unsigned char**>(copy.chunks()[1].chunk+0xF8)==leaf,
          "identical parked render data shares across plant variants");
    Check(!SharedPoolLeaf(copy.fr(),copy.chunks()[1].chunk,leaf),"a dormant field is never a movable slot");
    InitHook(otherDevice.fr(),device+1,a,param);
    Check(stockTasks==before+6 && splatTasks==3,"no reuse on another device");
    landForTest=std::make_shared<streamworld::fringe::Landscape>(profile);
    InitHook(otherScene.fr(),device,a,param);
    Check(stockTasks==before+9 && splatTasks==6,"a new map never consumes the previous donor");
    DtorHook(first.bytes,0);DtorHook(otherDevice.bytes,0);DtorHook(otherScene.bytes,0);DtorHook(copy.bytes,0);
    landForTest.reset();y=old;Clean();
    UnmapViewOfFile(a);UnmapViewOfFile(b);
}
}
DWORD TestWait(HANDLE h,DWORD ms) {
    if(destroyDuringWait) {
        auto self=destroyDuringWait;destroyDuringWait=nullptr;
        crew::DtorHook(self,0);
        return WAIT_FAILED;
    }
    return ::WaitForSingleObject(h,ms);
}
int main(int argc,char** argv) {
    using namespace crew;
    if(argc==2 || argc==4 || argc==8) {
        const auto path=Wide(argv[1]);
        image=reinterpret_cast<unsigned char*>(LoadLibraryExW(path.c_str(),nullptr,DONT_RESOLVE_DLL_REFERENCES));
        if(!image){std::puts("SKIP: EDF.dll unavailable");return 77;}
        const auto dos=reinterpret_cast<IMAGE_DOS_HEADER*>(image);
        const auto pe=reinterpret_cast<IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
        Check(pe->FileHeader.TimeDateStamp==0x678CCB46 && pe->OptionalHeader.SizeOfImage==0x22CE000,"supported native image");
        Check(Matches(kEmptyChunk,kEmptyChunkSig,sizeof(kEmptyChunkSig)),"native constructor profile");
        Check(Matches(kInitSigAt,kInitSig,sizeof(kInitSig)) && Matches(kTaskSigAt,kTaskSig,sizeof(kTaskSig)),"native call-site ABI profile");
        Check(Matches(kDtor,kDtorSig,sizeof(kDtorSig)),"native destruction profile");
        // Only the CRT memset import is needed by the native empty constructor. Sized allocation/free are recorders.
        DWORD old=0;Check(VirtualProtect(image+0x1756068,8,PAGE_READWRITE,&old)!=0,"private memset import writable");
        *reinterpret_cast<void**>(image+0x1756068)=reinterpret_cast<void*>(&std::memset);
        DWORD ignored=0;VirtualProtect(image+0x1756068,8,old,&ignored);
        native=true;
    } else {
        image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1800000,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));
        Check(image!=nullptr,"fixture image");
        Jump(kEmptyChunk,reinterpret_cast<void*>(&Ctor));
        Jump(kDeactivate,reinterpret_cast<void*>(&Deactivate));
        auto vt=reinterpret_cast<void**>(image+kChunkBlockVtbl);
        vt[0]=reinterpret_cast<void*>(&DestroyChunk);vt[1]=reinterpret_cast<void*>(&DestroyBlock);
        for(int i=0;i<4;++i)reinterpret_cast<float*>(image+kObbW)[i]=1;
    }
    Jump(kNew,reinterpret_cast<void*>(&Allocate));Jump(kDelete,reinterpret_cast<void*>(&Delete));
    if(native)Check(InstallTerrainShare(),"installs native task/init/destructor hooks in private mapping");
    realInit=&StockInit;realTask=&StockTask;realDtor=&StockDtor;config.terrainShare=true;
    unsigned char param[0x80]{};
    const float world[16]={0,0,-1,0,0,2,0,0,1,0,0,0,100,200,300,1};
    std::memcpy(param+kParamWorld,world,sizeof(world));
    CheckPool(param);
    CheckSplatBank();
    if(native) {
        Check(splats::installed,"installs only the native 0x50 terrain material upload site");
        CheckNativeSplats();
    }
    if(argc>=4)CheckPlain(param,argv[2],argv[3]);
    if(argc==8)for(int k=0;k<4;++k) {
        const auto& side=kSides[k];
        auto* data=PrivatePrefix(argv[k+4],side.bytes);
        Check(PlainMatches(data,side.bytes,side.digest),"seamless side render prefix");
        UnmapViewOfFile(data);
    }
    const unsigned fmb[11]={79};
    for(int pass=0;pass<2;++pass) {
        Piece donor,copy;
        Check(InitHook(donor.fr(),nullptr,&fmb,param)==42,"donor init result preserved");
        const int before=stockTasks;
        Check(InitHook(copy.fr(),nullptr,&fmb,param)==42,"copy init result preserved");
        Check(stockTasks==before,"copy avoids stock decode");
        Check(copy.chunks()[0].chunk==donor.chunks()[0].chunk,"type 0 node shared");
        for(int i=1;i<3;++i) {
            auto c=copy.chunks()[i].chunk;
            Check(c!=donor.chunks()[i].chunk,"polygon has instance-local chunk");
            Check(*reinterpret_cast<unsigned char**>(c+0xF8)==donor.chunks()[i].chunk,"geometry points to donor");
            Check(*reinterpret_cast<unsigned char**>(c+0xA8)==copy.fr(),"owner belongs to copy");
            Check(std::memcmp(c+0x100,world,sizeof(world))==0,"instance world transform retained");
            auto box=reinterpret_cast<float*>(c+0xB0);
            Check(box[2]==-4 && box[5]==10 && box[8]==6 && box[12]==103 && box[13]==204 && box[14]==299,
                  "rotated/scaled world OBB correct");
        }
        const Ref kept=donor.chunks()[1];
        if(pass==0) {
            DtorHook(donor.bytes,0);
            Check(*reinterpret_cast<long*>(kept.block+8)==1,"geometry remains pinned after donor destroyed");
            Check(*reinterpret_cast<unsigned char**>(copy.chunks()[1].chunk+0xF8)==kept.chunk,"copy geometry remains valid");
            DtorHook(copy.bytes,0);
        } else {DtorHook(copy.bytes,0);DtorHook(donor.bytes,0);}
        Clean();
    }
    {
        Piece outer,nested;
        const int baseline=stockTasks;
        reenterRender=nested.fr();
        InitHook(outer.fr(),nullptr,&fmb,param);
        Check(stockTasks==baseline+6 && byRender.size()==1,"same-thread nested init uses stock without waiting on itself");
        DtorHook(nested.bytes,0);DtorHook(outer.bytes,0);Clean();
    }
    // Real waiter/donor concurrency: exactly one decoder, independent instance-local chunks.
    Piece first,second;donorGate=CreateEventW(nullptr,TRUE,FALSE,nullptr);donorStarted=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    blockedRender=first.fr();const int before=stockTasks;
    std::thread a([&]{InitHook(first.fr(),nullptr,&fmb,param);});
    Check(::WaitForSingleObject(donorStarted,5000)==WAIT_OBJECT_0,"donor entered init");
    std::thread b([&]{InitHook(second.fr(),nullptr,&fmb,param);});
    bool waiting=false;
    for(int i=0;i<5000 && !waiting;++i) {
        AcquireSRWLockShared(&lock);waiting=byFmb.at(&fmb)->waiting==1;ReleaseSRWLockShared(&lock);
        if(!waiting)Sleep(1);
    }
    Check(waiting,"second initializer pins donor while waiting");SetEvent(donorGate);a.join();b.join();
    blockedRender=nullptr;CloseHandle(donorGate);CloseHandle(donorStarted);
    Check(stockTasks==before+3,"concurrent instances decode only once");
    DtorHook(first.bytes,0);DtorHook(second.bytes,0);Clean();
    // The last waiter drops the final cache pin even if its wait fails after the donor is destroyed.
    Piece dying,fallback;InitHook(dying.fr(),nullptr,&fmb,param);destroyDuringWait=dying.bytes;
    InitHook(fallback.fr(),nullptr,&fmb,param);
    Check(byFmb.empty(),"failed last waiter releases orphaned entry");DtorHook(fallback.bytes,0);Clean();
    emptyInit=true;Piece empty;InitHook(empty.fr(),nullptr,&fmb,param);emptyInit=false;Clean();
    // Both allocation and post-construction faults fall back without leaking the attempted copy.
    const Ref donor=Make(1);void* out[2]{};
    failAllocation=true;Check(!CopyChunk(first.fr(),param,1,donor,out),"allocation failure falls back");failAllocation=false;
    const int live=allocations-deallocations;
    Check(!CopyChunk(first.fr(),nullptr,1,donor,out),"fault after construction falls back");
    Check(allocations-deallocations==live,"post-construction fault frees chunk");
    if(!native) {
        failCtor=true;Check(!CopyChunk(first.fr(),param,1,donor,out),"constructor fault falls back");failCtor=false;
        Check(allocations-deallocations==live,"constructor fault frees allocation");
    }
    Release(donor.block);Clean();
    config.terrainShare=false;Piece disabled;InitHook(disabled.fr(),nullptr,&fmb,param);
    Check(byFmb.empty(),"disabled option does not cache");DtorHook(disabled.bytes,0);Clean();
    std::printf("fieldshare: %d checks passed (%s chunks); no game launched\n",checks,native ? "native empty" : "recording");
    return 0;
}
