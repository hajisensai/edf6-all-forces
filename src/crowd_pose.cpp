#include "crowd_pose.h"
#include "crowd_pose_logic.h"
#include "step_ab.h"
#include "native_bone_range.h"
#include "native_bone_update.h"
#include "object_update_mt.h"
#include "config.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "plugin_log.h"
#include "worker_pool.h"
#include <algorithm>
#include <cstdio>
#include <intrin.h>
#include <iterator>

namespace crew::crowdpose {
namespace {
constexpr unsigned kAntTable=0x17BB798,kGetter=0x332CD0;
constexpr unsigned kSystemUpdate=0x1195F20,kPhysics=0x6EDCA0,kBuild=0x1100B90;
constexpr unsigned kStepCall=0x11993D6,kPhysicsCall=0x4A9835,kBuildCall=0x4A9850;
using PhysicsFn=void(*)(unsigned char*);
using BuildFn=void(*)(unsigned char*,const float*);

struct Counters {
    unsigned used,stock,late,moved,probed,stale,faults;
};
Counters totals{};
bool failed=false;
// Only the thread that opened this step can consume its table and pair the two calls.
thread_local bool active=false,tracking=false;
thread_local unsigned char* ready=nullptr;
void* const* list=nullptr;
unsigned count=0,cursor=0;
State states[kMaxObjects]{};
struct Context { const void* antTable; };

int Note(char* buffer,std::size_t size) noexcept {
    const int length=std::snprintf(buffer,size,"pose used=%u stock=%u late=%u moved=%u probed=%u stale=%u faults=%u",
        totals.used,totals.stock,totals.late,totals.moved,totals.probed,totals.stale,totals.faults);
    totals={};
    active=false;
    tracking=false;
    ready=nullptr;
    return length;
}

void Body(void* context,std::uint32_t begin,std::uint32_t end) noexcept {
    const auto table=static_cast<const Context*>(context)->antTable;
    for(unsigned i=begin;i<end;++i) {
        if(i+2<count) {
            const auto* next=static_cast<const char*>(list[i+2]);
            if(next) {
                _mm_prefetch(next,_MM_HINT_T0);
                _mm_prefetch(next+kTransform,_MM_HINT_T0);
            }
        }
        auto* ant=static_cast<unsigned char*>(list[i]);
        if(Plain(ant,table) && BuildWorldFrom(ant+kModel,reinterpret_cast<const float*>(ant+kTransform)))
            states[i]=State::ready;
    }
}

void Prepare(const unsigned char* system,const StepArg& arg) noexcept {
    const auto size=Read<std::uint64_t>(system,0x458);
    stepab::Population(static_cast<unsigned>(size));
    active=false;
    ready=nullptr;
    const auto& cfg=Cfg();
    // Count native calls even on steps that do not qualify for a batch.
    tracking=cfg.stepAb!=0;
    if(!cfg.enabled || !cfg.crowdPose || !stepab::On(stepab::Item::pose) || arg.remaining ||
       failed || size<kFewest || size>kMaxObjects)return;
    FlushObjectUpdates();
    list=Read<void* const*>(system,0x448);
    count=static_cast<unsigned>(size);
    cursor=0;
    std::fill_n(states,count,State::stock);
    Context ctx{image+kAntTable};
    workers::Fault fault;
    {
        stepab::Blocked b;
        workers::ParallelFor(workers::Lane::Sim,count,kGrain,&Body,&ctx,&fault);
    }
    if(fault.count) {
        failed=true;
        totals.faults+=static_cast<unsigned>(fault.count);
        Log("CROWDPOSE FAULT 0x%08lX at %d",fault.code,fault.index);
        return;
    }
    active=true;
}

__declspec(noinline) void StepWindow(void* system) noexcept {
    const auto arg=*reinterpret_cast<const StepArg*>(static_cast<unsigned char*>(_AddressOfReturnAddress())+8+0x38);
    stepab::Begin(arg.step);
    reinterpret_cast<void(*)(void*)>(image+kSystemUpdate)(system);
    Prepare(static_cast<unsigned char*>(system),arg);
}

void PhysicsPose(unsigned char* container) noexcept {
    ready=nullptr;
    const auto original=reinterpret_cast<PhysicsFn>(image+kPhysics);
    if(!active)return original(container);
    auto* ant=container-kContainer;
    const int i=Seek(list,count,cursor,ant);
    if(i<0 || states[i]!=State::ready)return original(container);
    // An earlier object of this loop can have killed it or made it a ragdoll: its bones then follow the bodies (0x6EDCA0).
    if(!Plain(ant,image+kAntTable)) {
        ++totals.late;
        return original(container);
    }
    ready=ant;
}

void Probe(unsigned char* model,const float* matrix,unsigned char* records) noexcept {
    using namespace native_bones;
    static unsigned char saved[64][64];
    const auto n=Read<std::uint64_t>(model,0x20);
    if(n>std::size(saved))return;
    for(unsigned i=0;i<n;++i)std::memcpy(saved[i],records+i*kStride+kWorld,64);
    reinterpret_cast<BuildFn>(image+kBuild)(model,matrix);
    ++totals.probed;
    for(unsigned i=0;i<n;++i)if(std::memcmp(saved[i],records+i*kStride+kWorld,64)) {
        ++totals.stale;
        break;
    }
}

void BuildPose(unsigned char* model,const float* matrix) noexcept {
    auto* ant=model-kModel;
    const auto* candidate=ready;
    ready=nullptr;
    if(candidate && candidate==ant) {
        auto* records=Read<unsigned char*>(model,0x10);
        if(records && !std::memcmp(records+native_bones::kWorld,matrix,64)) {
            if((++totals.used&255)==0)Probe(model,matrix,records);
            return;
        }
        ++totals.moved;
    }
    if((active || tracking) && Read<const void*>(ant,0)==image+kAntTable)++totals.stock;
    reinterpret_cast<BuildFn>(image+kBuild)(model,matrix);
}

constexpr unsigned char window[]={0x49,0x8B,0xCE,0xE8,0x45,0xCB,0xFF,0xFF};
constexpr unsigned char objects[]={0x4D,0x8B,0xBE,0x48,4,0,0,0x49,0x8B,0x86,0x58,4,0,0};
// StepArg is at rsp+38h. The call after it (0x119940D) belongs to target_grid.cpp, which has replaced it by now.
constexpr unsigned char slot[]={0x48,0x8D,0x54,0x24,0x38,0x48,0x8B,0xCF};
constexpr unsigned char physics[]={0x48,0x8D,0x8F,0x10,0x0B,0,0,0xE8,0x66,0x44,0x24,0};
constexpr unsigned char build[]={0x48,0x8B,7,0x48,0x8B,0xCF,0xFF,0x90,0x68,1,0,0,0x48,0x8B,0xD0,
    0x48,0x8D,0x8F,0xD0,6,0,0,0xE8,0x3B,0x73,0xC5,0};
constexpr unsigned char getter[]={0x48,0x8D,0x81,0x20,0x10,0,0,0xC3};
struct Signature { unsigned rva; const unsigned char* bytes; std::size_t size; };
constexpr Signature signatures[]={
    {0x11993D3,window,sizeof window},{0x11993DB,objects,sizeof objects},{0x1199405,slot,sizeof slot},
    {0x4A982E,physics,sizeof physics},{0x4A983A,build,sizeof build},{kGetter,getter,sizeof getter}
};

bool Off(unsigned rva) noexcept {
    Log("CROWDPOSE off: 0x%X",rva);
    return false;
}
}

void EndWindow() noexcept {
    active=false;
    tracking=false;
    ready=nullptr;
    list=nullptr;
    count=0;
}

bool Install() noexcept {
    if(!image || !ObjectUpdateWorkersReady())return Off(kStepCall);
    for(const auto& s:signatures)
        if(!edf::Readable(image+s.rva,s.size) || !edf::Matches(image,s.rva,s.bytes,s.size))return Off(s.rva);
    constexpr unsigned entry=kAntTable+0x168;
    if(!edf::Readable(image+entry,sizeof(void*)) || Read<const void*>(image,entry)!=image+kGetter)return Off(entry);

    struct Hook { unsigned site,target; void* callback; const unsigned char* original; unsigned char written[5]; };
    Hook hooks[]={
        {kStepCall,kSystemUpdate,reinterpret_cast<void*>(&StepWindow),window+3,{}},
        {kPhysicsCall,kPhysics,reinterpret_cast<void*>(&PhysicsPose),physics+7,{}},
        {kBuildCall,kBuild,reinterpret_cast<void*>(&BuildPose),build+22,{}}
    };
    unsigned installed=0;
    for(auto& h:hooks) {
        bool changed=false;
        const bool ok=edf::RedirectCall(image+h.site,image+h.target,h.callback,changed);
        if(changed) {
            std::memcpy(h.written,image+h.site,sizeof h.written);
            ++installed;
        }
        if(!ok || !changed) {
            while(installed) {
                const auto& undo=hooks[--installed];
                if(!edf::PatchCode(image+undo.site,undo.written,undo.original,sizeof undo.written))
                    Log("CROWDPOSE rollback failed: 0x%X",undo.site);
            }
            return Off(h.site);
        }
    }
    stepab::AddNote(&Note);
    Log("CROWDPOSE installed");
    return true;
}
}
