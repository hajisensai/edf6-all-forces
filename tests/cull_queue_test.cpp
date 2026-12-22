// A build worker's culling registrations (src/cull_queue.cpp) against EDF.dll's own writers, run and clear in a private mapping:
//  - before the hook, what a "worker" queues is in the MapMgr's queue, where the steps run it (the race this is about);
//  - with it, in the worker's own queue whole, the MapMgr's untouched, while another thread runs and clears the MapMgr's
//    without pause (0x11D9C0, the step's start) and the game thread queues into it as ever;
//  - Run hands every command to its function once, in order, and empties the queue; Drop runs none.
// The commands' functions need umbra: each is overwritten in the queue with this file's own.
#include "../src/cull_queue.cpp"
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

namespace crew {
unsigned char* image=nullptr;
void Log(const char* format,...) noexcept {
    va_list args;
    va_start(args,format);
    std::vprintf(format,args);
    va_end(args);
    std::puts("");
}
}  // namespace crew

namespace {
using crew::image;
int checks=0,failed=0;
void Check(bool ok,const char* what) { ++checks;if(!ok){++failed;std::printf("FAIL %s\n",what);} }
bool Connect(std::size_t offset,void* target) {
    DWORD old=0;
    if(!VirtualProtect(image+offset,sizeof target,PAGE_READWRITE,&old))return false;
    std::memcpy(image+offset,&target,sizeof target);
    return true;
}
// The game's queue object as it lies in the MapMgr (and in a cullqueue::Queue).
struct Raw { CRITICAL_SECTION lock; void* head; unsigned char* data; std::size_t capacity,used; };
constexpr std::size_t kRoom=std::size_t{1}<<20;   // never grown: the game's allocator is not connected
void Fit(Raw* q) { q->data=static_cast<unsigned char*>(_aligned_malloc(kRoom,16));std::memset(q->data,0,kRoom);q->capacity=kRoom;q->used=0; }

using MatrixFn=void(__fastcall*)(void* queue,void* object,const float* matrix);   // 0x10A230: the object registered
using WordFn=void(__fastcall*)(void* queue,void* object,int value);               // 0x10A5F0
using ByteFn=void(__fastcall*)(void* queue,void* object,bool value);              // 0x10A830
constexpr std::size_t kMatrixBytes=0x20+0x50;   // the function (0x18, to 16), then the payload
alignas(16) const float kMatrix[16]={1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
void* Object(int i) { return reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x10000+i*0x100)); }
void Build(void* gameQueue,int i) {   // one render object as 0x173460 queues it
    reinterpret_cast<MatrixFn>(image+0x10A230)(gameQueue,Object(i),kMatrix);
    reinterpret_cast<WordFn>(image+0x10A5F0)(gameQueue,Object(i),i);
    reinterpret_cast<ByteFn>(image+0x10A830)(gameQueue,Object(i),true);
}
std::vector<void*> ran;
// A command's function: its context's buffer (+8) and offset (+0x10), which it moves past its payload.
void __fastcall Ran(void*,unsigned char* ctx) {
    unsigned char* const buffer=crew::At<unsigned char*>(ctx,8);
    const std::size_t at=crew::At<std::size_t>(ctx,0x10);
    ran.push_back(crew::At<void*>(crew::At<unsigned char*>(buffer,8),at+0x40));
    crew::Put<std::size_t>(ctx,0x10,at+0x50);
}
}  // namespace

int wmain(int argc,wchar_t** argv) {
    if(argc!=2 || !argv[1][0] || GetFileAttributesW(argv[1])==INVALID_FILE_ATTRIBUTES){std::puts("SKIP: supported EDF.dll required");return 77;}
    HMODULE module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    if(!module){std::puts("FAIL: private native image mapping");return 1;}
    image=reinterpret_cast<unsigned char*>(module);
    const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46){std::puts("SKIP: supported EDF.dll required");return 77;}
    unsigned char* const mgr=static_cast<unsigned char*>(_aligned_malloc(0x400,16));
    std::memset(mgr,0,0x400);
    Raw* const game=reinterpret_cast<Raw*>(mgr+0x1E8);
    InitializeCriticalSection(&game->lock);
    Fit(game);
    if(!Connect(0x1755870,reinterpret_cast<void*>(&EnterCriticalSection)) || !Connect(0x17555D0,reinterpret_cast<void*>(&LeaveCriticalSection)) ||
       !Connect(0x20B2990,mgr)){std::puts("FAIL: the mapping's imports");return 1;}
    static crew::cullqueue::Queue own;
    Raw* const mine=reinterpret_cast<Raw*>(&own);
    Fit(mine);

    {
        const crew::cullqueue::Take take(own);
        Build(game,1);
    }
    Check(game->used!=0 && mine->used==0,"before the hook a worker's registrations are in the steps' queue");
    game->used=0;
    Check(crew::cullqueue::Install() && crew::cullqueue::Installed(),"the queue's opening is taken");

    // The worker builds; another thread runs the steps' queue (empty: a command in it would be run into umbra) all along.
    constexpr int kMany=1000;
    std::atomic<bool> over{false};
    std::atomic<bool> strayed{false};
    std::thread steps([&]{
        while(!over.load(std::memory_order_acquire)) {
            if(game->used){strayed.store(true);game->used=0;}
            reinterpret_cast<void(__fastcall*)(void*)>(image+0x11D9C0)(mgr);
        }
    });
    std::thread worker([&]{
        const crew::cullqueue::Take take(own);
        for(int i=0;i<kMany;++i)Build(game,i);
    });
    worker.join();
    over.store(true,std::memory_order_release);
    steps.join();
    Check(!strayed.load(),"nothing of the worker's in the steps' queue");
    std::size_t at=0,whole=0;
    for(int i=0;i<kMany && at+kMatrixBytes<=mine->used;++i) {
        const unsigned char* const c=mine->data+at;
        whole+=crew::At<const void*>(c,0)==image+0x10ACF0 && crew::At<void*>(c,0x20+0x40)==Object(i) && std::memcmp(c+0x20,kMatrix,0x40)==0 ? 1 : 0;
        at+=kMatrixBytes+2*(0x20+0x10);
    }
    Check(whole==kMany && at==mine->used,"every registration in the worker's own queue, whole and in order");

    // The game thread, no queue of its own: the MapMgr's as ever, with the worker's full beside it.
    const std::size_t before=mine->used;
    Build(game,7);
    Check(game->used!=0 && mine->used==before,"a thread with no queue of its own writes the MapMgr's");
    game->used=0;
    // A queue that is not the MapMgr's culling one stays its own.
    Raw other{};
    InitializeCriticalSection(&other.lock);
    Fit(&other);
    {const crew::cullqueue::Take take(own);Build(&other,3);}
    Check(other.used!=0 && mine->used==before,"another queue is left alone");

    crew::cullqueue::Drop(own);
    Check(own.Empty() && ran.empty(),"dropped: forgotten, none run");
    {
        const crew::cullqueue::Take take(own);
        for(int i=0;i<5;++i)reinterpret_cast<MatrixFn>(image+0x10A230)(game,Object(i),kMatrix);
    }
    for(std::size_t c=0;c<mine->used;c+=kMatrixBytes)crew::Put<void*>(mine->data,c,reinterpret_cast<void*>(&Ran));
    crew::cullqueue::Run(own);
    bool inOrder=ran.size()==5;
    for(int i=0;inOrder && i<5;++i)inOrder=ran[static_cast<std::size_t>(i)]==Object(i);
    Check(inOrder && own.Empty(),"run: each once, in order, the queue empty after");
    crew::cullqueue::Run(own);
    Check(ran.size()==5,"an empty queue runs nothing");
    std::printf("cull queue: %d checks, %d failed\n",checks,failed);
    return failed ? 1 : 0;
}
