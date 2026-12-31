#include "lock_walk.h"
#include "edf_layout.h"
#include "perf_probe.h"
#include "plugin_log.h"
#include "edf/memory.h"
#include "edf/walk_trail.h"

namespace crew {
namespace {
constexpr unsigned kVisit=0x22E510,kRelation=0x22DC10;
using Callback=void(__fastcall*)(void*,void*);
using Relation=bool(__fastcall*)(void*,int);
using Trail=edf::WalkTrail<3>;
Trail trail;   // Only the simulation thread. Independent of heli.cpp's walks of the same registry.

template<bool Prefetch>
inline void Walk(void* registry,int team,Callback cb,void* ctx) {
    const auto related=reinterpret_cast<Relation>(image+kRelation);
    auto* head=At<unsigned char*>(registry,8);
    std::size_t i=0;
    for(auto* n=At<unsigned char*>(head,0);n!=head;++i) {
        if constexpr(Prefetch)trail.Ahead(i,[](const Trail::Row& row) noexcept {
            edf::Fetch(row.link[0]);
            edf::Fetch(row.link[1]);
            edf::Fetch(row.link[1],0x29);
            edf::Fetch(row.link[2],8);
        });
        const auto* c=At<const void*>(n,0x20);
        const bool alive=c && At<int>(c,8)!=0;
        void* const t=alive ? At<void*>(n,0x10) : nullptr;
        if constexpr(Prefetch)trail.Met(i,{{n,t,c}});
        if(alive && At<unsigned>(t,0)-1u<=1u && related(t,team))cb(n+0x18,ctx);
        // The callback can change both links. Never advance from the hints or a saved successor.
        n=At<unsigned char*>(n,0);
        head=At<unsigned char*>(registry,8);
    }
}

void __fastcall VisitWeak(void* registry,int team,Callback cb,void* ctx) noexcept(false) {
    if(GetCurrentThreadId()==perfprobe::GameThread())Walk<true>(registry,team,cb,ctx);
    else Walk<false>(registry,team,cb,ctx);
}

bool Stock(unsigned begin,unsigned end,std::uint64_t expected) noexcept {
    if(!edf::Readable(image+begin,end-begin))return false;
    std::uint64_t hash=14695981039346656037ull;
    for(unsigned i=begin;i<end;++i)hash=(hash^image[i])*1099511628211ull;
    return hash==expected;
}
}  // namespace

bool InstallLockWalk() noexcept {
    const bool visit=Stock(kVisit,0x22E597,0x5847504F7D004C9Cull);
    const bool relation=Stock(kRelation,0x22DC89,0x924EE8AB3609859Dull);
    if(!visit || !relation) {
        Log("LOCKWALK stock fingerprint mismatch: 22E510=%d 22DC10=%d, off",visit,relation);
        return false;
    }
    constexpr unsigned char entry[]{0x48,0x89,0x5C,0x24,0x08};
    auto* const site=image+kVisit;
    void* const thunk=edf::AllocateNearThunk(site,reinterpret_cast<void*>(&VisitWeak));
    if(!thunk || !edf::RedirectToThunk(site,entry,sizeof(entry),thunk,edf::Branch::kJump)) {
        if(thunk)VirtualFree(thunk,0,MEM_RELEASE);
        Log("LOCKWALK 22E510 redirect failed, off");
        return false;
    }
    Log("LOCKWALK 22E510 installed, prefetch %zu ahead",Trail::kAhead);
    return true;
}
}  // namespace crew
