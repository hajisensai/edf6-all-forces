// Exercise the same EDF.dll entry before and after installing the jump in a private mapping.
#include "lock_walk.h"
#include "edf_layout.h"
#include "perf_probe.h"
#include "plugin_log.h"
#include "edf/host.h"
#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <intrin.h>
#include <new>
#include <numeric>
#include <random>
#include <thread>
#include <utility>
#include <vector>

namespace crew {
unsigned char* image=nullptr;
const DWORD simulationThread=GetCurrentThreadId();
DWORD perfprobe::GameThread() noexcept { return simulationThread; }
void Log(const char* fmt,...) noexcept {
    va_list args;
    va_start(args,fmt);
    std::vprintf(fmt,args);
    va_end(args);
    std::putchar('\n');
}
}  // namespace crew

namespace {
using crew::image;
using Byte=unsigned char;
using Callback=void(__fastcall*)(void*,void*);
using Visit=void(__fastcall*)(void*,int,Callback,void*);
constexpr unsigned kEntry=0x22E510,kTeams=0x20B2978;
constexpr int kCount=3000;

void Check(bool ok,const char* what) {
    if(!ok){std::printf("FAIL: %s\n",what);std::exit(1);}
}

struct Node { Node* next; Node* prev; Byte* target; void* weak; Byte* control; };
struct Registry { void* pad; Node* head; };
static_assert(offsetof(Node,weak)==0x18 && offsetof(Node,control)==0x20);

// Separate random pages for nodes, control blocks, targets and actors, with varying cache set indices.
struct World {
    static constexpr unsigned kPages=65536,kPage=4096;
    Byte* pool=static_cast<Byte*>(VirtualAlloc(nullptr,kPages*kPage,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    Node* nodes[kCount]{};
    Byte manager[0x40]{},teams[7][0x38]{};
    int relations[7][7]{};
    Node head{};
    Registry registry{nullptr,&head};

    World() {
        Check(pool!=nullptr,"256 MiB allocation");
        std::mt19937 rng(0x22E510);
        std::vector<unsigned> pages(kPages);
        std::iota(pages.begin(),pages.end(),0u);
        std::shuffle(pages.begin(),pages.end(),rng);
        auto slot=[&] {
            const auto page=pages.back();
            pages.pop_back();
            return pool+page*kPage+(rng()%192)*16;
        };
        for(auto& n:nodes) {
            n=new(slot()) Node{};
            n->control=slot();
            n->target=slot();
            edf::Put(n->target,8,slot());
        }
        edf::Put(manager,0x38,teams);
        for(int i=0;i<7;++i)edf::Put(teams[i],0x18,relations[i]);
        edf::Put(image,kTeams,manager);
    }
    ~World() {
        edf::Put(image,kTeams,static_cast<void*>(nullptr));
        VirtualFree(pool,0,MEM_RELEASE);
    }
    void Link(int count) {
        registry.head=&head;
        head.next=head.prev=&head;
        for(int j=0;j<count;++j) {
            auto* n=nodes[j];
            n->prev=head.prev;
            n->next=&head;
            head.prev->next=n;
            head.prev=n;
        }
    }
    void Populate(unsigned seed,bool allLive=false) {
        std::mt19937 rng(seed);
        for(auto& row:relations)for(int& r:row)r=allLive ? 1 : int(rng()%3);
        for(auto* n:nodes) {
            // Keep the control address in the weak payload even for a null control, for the next draw.
            if(!n->weak)n->weak=n->control;
            const unsigned state=allLive ? 2 : rng()%3;
            n->control=state ? static_cast<Byte*>(n->weak) : nullptr;
            if(state)edf::Put(n->control,8,state==1 ? 0 : 1+int(rng()%4));
            edf::Put(n->target,0,allLive ? 1 : int(rng()%4));
            edf::Put(n->target,0x29,static_cast<Byte>(allLive || (rng()&1)));
            edf::Put(edf::At<Byte*>(n->target,8),0x314,allLive ? 0 : int(rng()%8)-1);
        }
    }
};

enum class Edit { None,EraseNext,Append,ReplaceHead };
using Trace=std::vector<std::pair<void*,void*>>;
struct Context {
    World& world;
    Trace calls;
    Edit edit=Edit::None;
    Node otherHead{};
};

void __fastcall Record(void* weak,void* ctx) {
    auto& c=*static_cast<Context*>(ctx);
    c.calls.emplace_back(weak,ctx);
    if(c.calls.size()!=1)return;
    Node* const n=reinterpret_cast<Node*>(static_cast<Byte*>(weak)-offsetof(Node,weak));
    auto& head=c.world.head;
    if(c.edit==Edit::EraseNext) {
        auto* gone=n->next;
        n->next=gone->next;
        n->next->prev=n;
        gone->next=nullptr;
    } else if(c.edit==Edit::Append) {
        auto* extra=c.world.nodes[4];
        extra->prev=head.prev;
        extra->next=&head;
        head.prev->next=extra;
        head.prev=extra;
    } else if(c.edit==Edit::ReplaceHead) {
        c.otherHead.next=head.next;
        c.otherHead.prev=head.prev;
        head.prev->next=&c.otherHead;
        head.next->prev=&c.otherHead;
        c.world.registry.head=&c.otherHead;
    }
}

using Traces=std::vector<Trace>;
Traces Exercise(Visit visit,Context& c) {
    World& w=c.world;
    Traces results;
    auto run=[&](int team,Edit edit=Edit::None) {
        c.edit=edit;
        c.calls.clear();
        visit(&w.registry,team,Record,&c);
        results.push_back(c.calls);
    };
    for(unsigned seed=1;seed<=8;++seed) {
        w.Populate(seed);
        for(int count:{0,1,11,12,13,kCount}) {
            w.Link(count);
            for(int team=-1;team<=6;++team)run(team);
        }
    }
    w.Populate(0,true);
    for(Edit edit:{Edit::EraseNext,Edit::Append,Edit::ReplaceHead}) {
        w.Link(4);
        run(0,edit);
        Check(c.calls.size()==(edit==Edit::EraseNext ? 3u : edit==Edit::Append ? 5u : 4u),"live edits");
    }
    return results;
}

void CheckStaleHints(Visit visit,Context& c) {
    auto& w=c.world;
    w.Link(32);
    auto* page=static_cast<Byte*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    Check(page!=nullptr,"old nodes");
    Node sentinel{};
    Registry old{nullptr,&sentinel};
    sentinel.next=&sentinel;
    for(int i=0;i<32;++i) {
        auto* n=new(page+128*i) Node(*w.nodes[i]);
        n->target=page+128*i+48;
        n->control=page+128*i+96;
        edf::Put(n->target,0,3);
        edf::Put(n->control,8,1);
        n->next=sentinel.next;
        sentinel.next=n;
    }
    c.edit=Edit::None;
    c.calls.clear();
    visit(&old,0,Record,&c);
    Check(c.calls.empty(),"type 3");
    Check(VirtualFree(page,4096,MEM_DECOMMIT)!=0,"release old nodes");
    Check(VirtualAlloc(page,4096,MEM_COMMIT,PAGE_NOACCESS)==page,"protect old addresses");
    // Invalid targets behind both failed control checks must also remain unread.
    auto* first=w.nodes[0];
    auto* second=w.nodes[1];
    auto* a=first->target;
    auto* b=second->target;
    first->target=second->target=page;
    first->control=nullptr;
    edf::Put(second->control,8,0);
    visit(&w.registry,0,Record,&c);
    Check(c.calls.size()==30,"protected addresses");
    for(int i=2;i<32;++i)Check(c.calls[i-2]==std::make_pair(static_cast<void*>(&w.nodes[i]->weak),
                                                       static_cast<void*>(&c)),"protected walk order");
    first->target=a;
    second->target=b;
    Check(VirtualFree(page,0,MEM_RELEASE)!=0,"release guard");
}

// Printed, not judged: a busy machine moves wall clock. Flush the same data before every timed call. Retain the previous walk's hint stream.
double Median(Visit visit,Context& c) {
    auto& w=c.world;
    w.Populate(1231);
    w.Link(kCount);
    c.edit=Edit::None;
    c.calls.clear();
    visit(&w.registry,0,Record,&c);
    const auto count=c.calls.size();
    Check(count!=0,"nonempty timed walk");
    std::vector<double> times;
    for(int pass=0;pass<101;++pass) {
        for(const auto* n:w.nodes) {
            const auto* t=n->target;
            _mm_clflush(edf::At<Byte*>(t,8)+0x314);
            _mm_clflush(t+0x29);
            _mm_clflush(t);
            if(n->control)_mm_clflush(n->control+8);
            _mm_clflush(&n->control);
            _mm_clflush(n);
        }
        _mm_mfence();
        c.calls.clear();
        const auto begin=std::chrono::steady_clock::now();
        visit(&w.registry,0,Record,&c);
        const auto end=std::chrono::steady_clock::now();
        Check(c.calls.size()==count,"timed callbacks");
        times.push_back(std::chrono::duration<double,std::micro>(end-begin).count());
    }
    std::sort(times.begin(),times.end());
    return times[times.size()/2];
}

void RejectChange(unsigned rva) {
    DWORD old=0,unused=0;
    Check(VirtualProtect(image+rva,1,PAGE_EXECUTE_READWRITE,&old)!=0,"make private code writable");
    const Byte entry=image[kEntry];
    image[rva]^=1;
    Check(!crew::InstallLockWalk() && image[kEntry]==entry,"changed fingerprint accepted");
    image[rva]^=1;
    Check(VirtualProtect(image+rva,1,old,&unused)!=0,"restore code protection");
    Check(FlushInstructionCache(GetCurrentProcess(),image+rva,1)!=0,"flush code");
}
}  // namespace

int wmain(int argc,wchar_t** argv) {
    if(argc<2 || !*argv[1] || GetFileAttributesW(argv[1])==INVALID_FILE_ATTRIBUTES) {
        std::puts("SKIP: lock walk requires EDF.dll");
        return 77;
    }
    image=edf::IdentifyImage(LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
    Check(image!=nullptr,"supported EDF.dll mapping");
    const auto visit=reinterpret_cast<Visit>(image+kEntry);
    World world;
    Context ctx{world,{}};
    const auto reference=Exercise(visit,ctx);
    CheckStaleHints(visit,ctx);
    const double stock=Median(visit,ctx);
    RejectChange(0x22E596);
    RejectChange(0x22DC88);
    Check(crew::InstallLockWalk() && image[kEntry]==0xE9,"install jump");
    Check(Exercise(visit,ctx)==reference,"simulation thread callback sequences");
    CheckStaleHints(visit,ctx);
    std::thread worker([&]{Check(Exercise(visit,ctx)==reference,"other thread callback sequences");});
    worker.join();
    const double hooked=Median(visit,ctx);
    std::size_t calls=0;
    for(const auto& seq:reference)calls+=seq.size();
    std::printf("%zu walks, %zu callbacks per thread, 0 differences; 3000 nodes / 256 MiB, median of 101: "
                "stock %.2f us, hooked %.2f us\n",reference.size(),calls,stock,hooked);
    return 0;
}
