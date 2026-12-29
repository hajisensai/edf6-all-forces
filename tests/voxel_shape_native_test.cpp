// Voxel buildings: the shapes EDF.dll's own Havok makes of our blocks (src/voxel_havok_shape.cpp) reach as far as the blocks do,
// every way a block has a face. The DLL is mapped and not started: its imports, a thread's block and a heap are put in by hand.
#define NOMINMAX
#include "voxel_havok_shape.h"
#include "voxel_forms.h"
#include "edf_layout.h"
#include <intrin.h>
#include <malloc.h>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace crew {
unsigned char* image=nullptr;
void Log(const char* format,...) noexcept { va_list args;va_start(args,format);std::vprintf(format,args);va_end(args);std::puts(""); }
}

namespace {
using Byte=unsigned char;
using namespace crew::voxel;

int failed=0,checks=0;
void Check(bool ok,const char* what) { ++checks;if(!ok){++failed;std::printf("FAIL: %s\n",what);} }

void* __fastcall Gone(void* a,int) { return a; }
void* __fastcall Take(void*,std::size_t n,int) { return _aligned_malloc(n,16); }
void __fastcall Give(void*,void* p,std::size_t) { _aligned_free(p); }
void* __fastcall TakeSome(void*,int* n,int) { return _aligned_malloc(static_cast<std::size_t>(*n),16); }
void* __fastcall Again(void*,void* p,std::size_t old,int* n,int) {
    void* const q=_aligned_malloc(static_cast<std::size_t>(*n),16);
    if(p!=nullptr && q!=nullptr){std::memcpy(q,p,(std::min)(old,static_cast<std::size_t>(*n)));_aligned_free(p);}
    return q;
}
void __fastcall Odd() { std::puts("FAIL: a slot of the heap nobody has written");std::fflush(stdout);ExitProcess(1); }
void* methods[32];
void* heap[1]={methods};
template<class F> F Fn(unsigned rva) { return reinterpret_cast<F>(crew::image+rva); }
void Write(void* at,const void* value) { DWORD old;VirtualProtect(at,8,PAGE_READWRITE,&old);std::memcpy(at,value,8); }

bool Start() {
    Byte* const image=crew::image;
    void* const slots[]={reinterpret_cast<void*>(&Gone),reinterpret_cast<void*>(&Take),reinterpret_cast<void*>(&Give),
        reinterpret_cast<void*>(&TakeSome),reinterpret_cast<void*>(&Give),reinterpret_cast<void*>(&Again)};
    for(std::size_t i=0;i<std::size(methods);++i)methods[i]=i<std::size(slots) ? slots[i] : reinterpret_cast<void*>(&Odd);
    const auto* const nt=reinterpret_cast<IMAGE_NT_HEADERS64*>(image+reinterpret_cast<IMAGE_DOS_HEADER*>(image)->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46)return false;
    for(auto* d=reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(image+nt->OptionalHeader.DataDirectory[1].VirtualAddress);d->Name!=0;++d) {
        const char* const name=reinterpret_cast<char*>(image)+d->Name;
        bool ours=false;
        for(const char* const some:{"api-ms","vcruntime","kernel32","msvcp"})ours=ours || _strnicmp(name,some,std::strlen(some))==0;
        const HMODULE from=ours ? LoadLibraryA(name) : nullptr;
        if(from==nullptr)continue;
        const auto* want=reinterpret_cast<IMAGE_THUNK_DATA64*>(image+d->OriginalFirstThunk);
        for(auto* to=reinterpret_cast<IMAGE_THUNK_DATA64*>(image+d->FirstThunk);want->u1.AddressOfData!=0;++want,++to) {
            if((want->u1.Ordinal&IMAGE_ORDINAL_FLAG64)!=0)continue;
            const FARPROC got=GetProcAddress(from,reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(image+want->u1.AddressOfData)->Name);
            Write(to,&got);
        }
    }
    // The thread's block of the DLL, in a table of blocks of our own, and in it Havok's router with the heap behind it.
    static Byte block[0x1000];
    static void* blocks[128];
    static void* thread[0x100];
    alignas(16) static void* router[0x40];
    const auto* const tls=reinterpret_cast<IMAGE_TLS_DIRECTORY64*>(image+nt->OptionalHeader.DataDirectory[9].VirtualAddress);
    std::memcpy(block,reinterpret_cast<void*>(tls->StartAddressOfRawData),static_cast<std::size_t>(tls->EndAddressOfRawData-tls->StartAddressOfRawData));
    void** const was=reinterpret_cast<void**>(__readgsqword(0x58));
    MEMORY_BASIC_INFORMATION about{};
    VirtualQuery(was,&about,sizeof about);
    std::memcpy(blocks,was,8*(std::min)(std::size_t{64},static_cast<std::size_t>(static_cast<Byte*>(about.BaseAddress)+about.RegionSize-reinterpret_cast<Byte*>(was))/8));
    blocks[100]=block;
    *reinterpret_cast<int*>(tls->AddressOfIndex)=100;
    thread[0]=router;thread[1]=thread+0x31;
    Fn<void*(__fastcall*)(void*)>(0x979C10)(router);
    constexpr std::size_t kStack=64u<<20;
    Byte* const stack=static_cast<Byte*>(_aligned_malloc(kStack,128));
    if(stack==nullptr)return false;
    router[2]=reinterpret_cast<void*>(kStack);router[3]=stack;router[4]=stack+kStack;
    for(int slot=0x50/8;slot<=0x70/8;++slot)router[slot]=heap;
    void* const mine=thread;
    std::memcpy(block+8,&mine,8);block[0x24]=1;
    __writegsqword(0x58,reinterpret_cast<unsigned long long>(blocks));
    void* const table=methods;
    for(unsigned at=0x20B7200;at<0x20B7240;at+=8)Write(image+at,&table);
    InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(image+0x213A638));
    int result[4]{};
    Fn<void*(__fastcall*)(int*,void**)>(0xD9A450)(result,reinterpret_cast<void**>(image+0x20F1930));
    return true;
}

// How far a shape goes along `n`: its corners and the round over them. A compound's instance: turned and put.
struct alignas(16) Instance { float rotation[4],place[3];std::uint32_t flags;float scale[3];std::uint32_t id;std::int64_t child,rest; };
const Byte* ChildOf(const Instance& in) { return reinterpret_cast<const Byte*>(&in.child)+in.child; }     // from where it is written
const Instance* InstancesOf(const Byte* compound) {
    std::int64_t offset=0;
    std::memcpy(&offset,compound+0x48,8);
    return reinterpret_cast<const Instance*>(compound+0x48+offset);
}
float Reach(const Instance& in,const float n[3]) {
    const Byte* const child=ChildOf(in);
    const float* const q=in.rotation;
    const auto turned=[&](const float v[3],float out[3]) {
        const float t[3]{2*(q[1]*v[2]-q[2]*v[1]),2*(q[2]*v[0]-q[0]*v[2]),2*(q[0]*v[1]-q[1]*v[0])};
        out[0]=v[0]+q[3]*t[0]+q[1]*t[2]-q[2]*t[1];
        out[1]=v[1]+q[3]*t[1]+q[2]*t[0]-q[0]*t[2];
        out[2]=v[2]+q[3]*t[2]+q[0]*t[1]-q[1]*t[0];
    };
    std::int32_t offset=0,count=0;
    std::memcpy(&offset,child+0x40,4);std::memcpy(&count,child+0x44,4);count&=0xFFFF;
    float radius=0,most=-1e9f;
    std::memcpy(&radius,child+0x20,4);
    for(int c=0;c<count;++c) {
        float v[3],p[3];
        std::memcpy(v,child+0x40+offset+12*c,12);
        turned(v,p);
        most=(std::max)(most,(p[0]+in.place[0])*n[0]+(p[1]+in.place[1])*n[1]+(p[2]+in.place[2])*n[2]);
    }
    return most+radius;
}

Plate PlateOf(int axis,int depth,std::initializer_list<Int3> corners) {
    Plate p{};
    p.axis=static_cast<std::uint8_t>(axis);p.corners=static_cast<std::uint8_t>(corners.size());p.depth=static_cast<std::int16_t>(depth);
    int c=0;
    for(const Int3 at:corners){p.at[c][0]=static_cast<std::int16_t>(at.x);p.at[c][1]=static_cast<std::int16_t>(at.y);p.at[c][2]=static_cast<std::int16_t>(at.z);++c;}
    return p;
}
}  // namespace

int main(int argc,char** argv) {
    const HMODULE module=argc==2 ? LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES) : nullptr;
    crew::image=reinterpret_cast<Byte*>(module);
    if(module==nullptr){std::puts("SKIP: supported EDF.dll required");return 77;}
    if(!Start()){std::puts("SKIP: supported EDF.dll required");return 77;}
    Check(havok::ShapesMatch(),"every function is what was read");
    if(failed!=0)return 1;

    const auto forms=std::make_shared<Forms>();
    forms->plates={
        PlateOf(1,-46,{{0,0,0},{0,0,512},{480,260,512},{480,260,0}}),                       // a roof's: square corners, a steep fall
        PlateOf(1,-46,{{0,0,0},{0,0,300},{200,40,0}}),
        PlateOf(0,51,{{0,0,0},{0,128,0},{60,128,200},{90,60,300},{60,0,200}}),              // of a wall that is not along the cells
        PlateOf(2,-51,{{0,0,0},{128,0,30},{256,128,60},{256,300,60},{128,420,30},{0,420,0},{-90,300,-21},{-90,128,-21}}),
        PlateOf(0,-40,{{0,0,0},{0,0,512},{0,512,512},{0,512,0}}),                           // along a line after all
    };
    std::vector<Block> blocks;
    for(std::uint32_t p=0;p<forms->plates.size();++p)for(int i=0;i<2;++i)
        blocks.push_back({{0,0,0},{1,1,1},forms,p,{3.0f*static_cast<float>(p)+0.25f,7.0f*static_cast<float>(i),-2.5f}});
    blocks.push_back({{1,2,3},{1.5f,2.2f,6},{},0,{}});

    havok::Shapes shapes;
    const char* refused=nullptr;
    Byte* const made=static_cast<Byte*>(shapes.Make(blocks,&refused));
    Check(made!=nullptr && refused==nullptr,"a shape is made of all");
    if(made==nullptr)return 1;
    const Instance* const instances=InstancesOf(made);
    float worst=0;
    for(std::size_t i=0;i<blocks.size();++i) {
        const Prism prism=PrismOf(blocks[i]);
        for(int k=0;k<prism.sides;++k) {
            const float off=Reach(instances[i],prism.planes[k])-prism.planes[k][3];
            worst=(std::max)(worst,std::abs(off));
            if(std::abs(off)>0.012f)std::printf("  block %zu side %d: %.4f m off\n",i,k,off);
        }
    }
    std::printf("voxel_shape_native: a face lies %.4f m from its block's at most\n",worst);
    Check(worst<=0.012f,"every face is where the block's is");
    Check(ChildOf(instances[0])==ChildOf(instances[1]) && ChildOf(instances[4])==ChildOf(instances[5]),"one shape of a plate for all its places");
    Byte* const again=static_cast<Byte*>(shapes.Make(blocks,&refused));
    Check(again!=nullptr && ChildOf(InstancesOf(again)[0])==ChildOf(instances[0]),"and for the next shape too");
    havok::Release(again);havok::Release(made);

    const auto began=std::chrono::steady_clock::now();
    constexpr int kTimes=200;
    for(int i=0;i<kTimes;++i)havok::Release(shapes.Make(blocks,&refused));
    std::printf("voxel_shape_native: %.1f us a shape of %zu\n",std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-began).count()/kTimes,blocks.size());
    blocks[0].at[1]=std::nanf("");
    Check(shapes.Make(blocks,&refused)==nullptr && refused!=nullptr,"a block that is no number is refused");
    std::printf("voxel_shape_native: %d checks, %d failed\n",checks,failed);
    std::fflush(stdout);
    ExitProcess(failed==0 ? 0 : 1);         // the DLL was never started: nothing of it may run at the end
}
