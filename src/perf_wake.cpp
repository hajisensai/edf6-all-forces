// Debug-only observation of still, active dynamic bodies. No solver,
// activation or mass call originates here. All write-interface calls
// are forwarded to their previous owner, including unobserved worlds.
#include "perf_wake.h"
#include "perf_wake_logic.h"
#include "perf_bodies.h"
#include "perf_census.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "config.h"
#include <cmath>
#include <cstring>
#include <intrin.h>

namespace crew::perfwake {
namespace {
using Byte=unsigned char;
constexpr unsigned kMotionLimit=1u<<20;
constexpr std::size_t kTable=0x18BC740,kWriter=0x18;
constexpr unsigned kIndices[kOps]={21,22,24,25,26,41};
constexpr unsigned kTargets[kOps]={0xE4FD90,0xE4F620,0xE4EAD0,0xE4E550,0xE4E780,0xDAF260};
using SetVector=void(__fastcall*)(void*,std::uint32_t,const float*,int);
using ApplyAt=void(__fastcall*)(void*,std::uint32_t,const float*,const float*,int);
using Activate=bool(__fastcall*)(void*,std::uint32_t,int);
void* original[kOps]{};
std::size_t extent=0;
WriteCounts counts;
bool installed=false,failed=false;

bool Requested() noexcept {
    const auto& cfg=Cfg();
    return cfg.debug && cfg.perfProbe==1 && cfg.perfCombat;
}
inline void Note(void* self,std::uint32_t id,unsigned slot,const void* caller) noexcept {
    const auto address=reinterpret_cast<std::uintptr_t>(caller)-reinterpret_cast<std::uintptr_t>(image);
    counts.Record(reinterpret_cast<std::uintptr_t>(self),id,slot,address<extent ? unsigned(address) : 0);
}
template<unsigned slot>
void __fastcall VectorHook(void* self,std::uint32_t id,const float* value,int mode) {
    Note(self,id,slot,_ReturnAddress());
    reinterpret_cast<SetVector>(original[slot])(self,id,value,mode);
}
void __fastcall PointHook(void* self,std::uint32_t id,const float* value,const float* point,int mode) {
    Note(self,id,4,_ReturnAddress());
    reinterpret_cast<ApplyAt>(original[4])(self,id,value,point,mode);
}
bool __fastcall ActivateHook(void* self,std::uint32_t id,int mode) {
    if(!mode)Note(self,id,5,_ReturnAddress());
    return reinterpret_cast<Activate>(original[5])(self,id,mode);
}
bool Compatible(void* fn,unsigned rva) noexcept {
    if(fn==image+rva)return true;
    // Another loaded module may already have chained the slot. A
    // different address in EDF.dll means the original ABI is unknown.
    const auto offset=reinterpret_cast<std::uintptr_t>(fn)-reinterpret_cast<std::uintptr_t>(image);
    if(!fn || offset<extent)return false;
    MEMORY_BASIC_INFORMATION region{};
    return VirtualQuery(fn,&region,sizeof region) && region.Type==MEM_IMAGE && region.State==MEM_COMMIT &&
           !(region.Protect&(PAGE_GUARD|PAGE_NOACCESS)) &&
           (region.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY));
}
struct Member {
    Track sample;
    std::int32_t island=-1;
    unsigned slot=0,motion=0,peers=0;
};
struct State {
    Member rows[kMost]{};
    unsigned used=0,round=0,steps=0;
    unsigned firstMin=255,firstMax=0;
    bool activeMismatch=false;
    const Byte* owner=nullptr;
    // Epoch-local workspace. A motion may back more than one active body.
    unsigned seen[kMotionLimit/32];
    Candidate* candidates=nullptr;
    unsigned capacity=0;
    bool Reserve(unsigned n) noexcept {
        if(capacity>=n)return true;
        auto* fresh=new(std::nothrow) Candidate[n];
        if(!fresh)return false;
        delete[] candidates;
        candidates=fresh;capacity=n;
        return true;
    }
};
State* state=nullptr;
void Fault(const char* why) noexcept {
    counts.Stop();
    failed=true;
    Log("PERF BODIES WAKE FAULT reason=%s",why);
}

// Only game-thread snapshots use the native arrays. Validate their live
// lengths, including the deactivation manager's own hkArray size.
struct World {
    const Byte* bodies=nullptr;
    const Byte* motions=nullptr;
    const Byte* deactivation=nullptr;
    unsigned size=0,moves=0,records=0;
    const Byte* Body(unsigned i) const noexcept {return bodies+0xB0*i;}
    const Byte* Motion(unsigned i) const noexcept {return motions+0x80*i;}
    const Byte* Record(unsigned i) const noexcept {return deactivation+0x20*i;}
    bool Bind(const Byte* world,bool step) noexcept {
        if(!DiagnosticReadable(world,0x730))return false;
        bodies=At<const Byte*>(world,0x38);size=At<unsigned>(world,0x40);
        motions=At<const Byte*>(world,0x178);moves=At<unsigned>(world,0x180);
        if(size>0x1000000u || moves>kMotionLimit ||
           (size && !DiagnosticReadable(bodies,size*0xB0ull)) ||
           (moves && !DiagnosticReadable(motions,moves*0x80ull)))return false;
        if(!step)return true;
        const auto* manager=At<const Byte*>(world,0x728);
        if(!DiagnosticReadable(manager,0x398))return false;
        deactivation=At<const Byte*>(manager,0x388);records=At<unsigned>(manager,0x390);
        return records<=kMotionLimit && DiagnosticReadable(deactivation,0x20ull*records);
    }
};
bool Dynamic(const Byte* body,unsigned i) noexcept {
    const auto flags=At<unsigned>(body,0x54);
    return (At<unsigned>(body,0x50)&0xFFFFFFu)==i && body[0x88] && !(flags&5u);
}
float Speed2(const Byte* motion) noexcept {
    float v[3],w[3];
    std::memcpy(v,motion+0x60,sizeof v);
    std::memcpy(w,motion+0x70,sizeof w);
    const auto linear=perfbodies::Length2(v),angular=perfbodies::Length2(w);
    return std::isfinite(linear) && std::isfinite(angular) ? (std::max)(linear,angular) : -1.f;
}

// Avoid one VirtualQuery per body of a multi-part object. This cache
// cannot survive the choice operation or affect the gameplay page cache.
struct ReadWindow {
    std::uintptr_t lo=0,hi=0;
    bool Check(const Byte* object) noexcept {
        constexpr auto size=kDead+1;
        const auto p=reinterpret_cast<std::uintptr_t>(object);
        if(p>=lo && p<hi && hi-p>=size)return true;
        MEMORY_BASIC_INFORMATION range{};
        if(!VirtualQuery(object,&range,sizeof range) || range.State!=MEM_COMMIT ||
           (range.Protect&(PAGE_GUARD|PAGE_NOACCESS)) || !(range.Protect&(PAGE_READONLY|PAGE_READWRITE|
           PAGE_WRITECOPY|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))return false;
        lo=reinterpret_cast<std::uintptr_t>(range.BaseAddress);hi=lo+range.RegionSize;
        return hi-p>=size || DiagnosticReadable(object,size);
    }
};
bool Collect(State& s,const Byte* world) noexcept {
    World arrays;
    if(!arrays.Bind(world,false))return false;
    const auto mask=At<unsigned>(world,0xE4);
    const auto* base=At<const Byte*>(world,0xD8);
    if(!base || !mask || mask>0xFFFF || (mask&(mask+1)) || !DiagnosticReadable(base,16ull*(mask+1)))return false;
    if(!s.Reserve((std::min)(arrays.size,kMotionLimit)))return false;
    perfbodies::ProbeBudget limit;
    ReadWindow window;
    unsigned n=0;
    for(unsigned i=0;i<arrays.size;++i) {
        const auto* body=arrays.Body(i);
        if(!Dynamic(body,i) || !(At<unsigned>(body,0x54)&8u))continue;
        const auto motion=At<unsigned>(body,0x80);
        if(motion>=arrays.moves)return false;
        const auto speed=Speed2(arrays.Motion(motion));
        if(speed<0.f || speed>=perfbodies::kStillLinear*perfbodies::kStillLinear)continue;
        const auto* object=perfbodies::CollisionOwner(world,i,&limit);
        if(!limit.left || (object && !window.Check(object)) || n==s.capacity)return false;
        const auto type=object ? At<std::uintptr_t>(object,0) : 0;
        if(object && !type)return false;
        s.candidates[n++]={type,i,!object || object[kDead]!=0};
    }
    const auto pick=ChooseSlots(s.candidates,n);
    counts.Begin();
    s.owner=world;s.steps=0;s.used=pick.count;
    ++s.round;
    for(unsigned i=0;i<s.used;++i) {
        auto& member=s.rows[i];
        member=Member{};
        const auto& chosen=pick.items[i];
        auto& t=member.sample;
        const auto* body=arrays.Body(chosen.index);
        const auto* object=perfbodies::CollisionOwner(world,chosen.index,&limit);
        if(!limit.left || (object && !window.Check(object)))return false;
        t.id=At<unsigned>(body,0x50);t.round=s.round;t.crowd=chosen.crowd;
        t.layer=At<unsigned>(body,0x8C)&31u;t.quality=body[0x89];
        t.owned=object!=nullptr;t.dead=object && object[kDead];
        if(object)perfcensus::NameObject(object,t.cls,sizeof t.cls,t.sgo,sizeof t.sgo);
        else strcpy_s(t.cls,"none");
        if(!t.cls[0])strcpy_s(t.cls,"?");
        if(!t.sgo[0])strcpy_s(t.sgo,"-");
        member.slot=counts.Register(t.id);
        if(member.slot==~0u)return false;
    }
    if(s.used)counts.Publish(reinterpret_cast<std::uintptr_t>(world)+kWriter);
    Log("PERF BODIES WATCH round=%u count=%u",s.round,s.used);
    return true;
}

// Motion +0x4C is a packed solver slot (0xE48030 swaps in the last
// active entry). It is not an island ID. Only count distinct motions
// with an equal, non-negative deactivation record +0x10.
struct Islands {
    struct Row {std::int32_t id=-1;unsigned count=0;};
    Row rows[128]{};
    unsigned used=0;
    Row* Find(std::int32_t island,bool create) noexcept {
        if(island<0)return nullptr;
        unsigned i=(unsigned(island)*0x9E3779B1u)>>25;
        while(rows[i].id>=0) {
            if(rows[i].id==island)return &rows[i];
            i=(i+1)&127u;
        }
        if(!create)return nullptr;
        rows[i].id=island;
        ++used;
        return &rows[i];
    }
};
bool Peers(const World& arrays,State& s,Islands& map) noexcept {
    std::fill_n(s.seen,(arrays.moves+31)/32,0u);
    for(unsigned i=0;i<arrays.size;++i) {
        const auto* body=arrays.Body(i);
        if(!Dynamic(body,i) || !(At<unsigned>(body,0x54)&8u))continue;
        const unsigned motion=At<unsigned>(body,0x80);
        if(motion>=arrays.moves || motion>=arrays.records)return false;
        auto& word=s.seen[motion>>5];
        const auto bit=1u<<(motion&31u);
        if(word&bit)continue;
        word|=bit;
        if(auto* row=map.Find(At<std::int32_t>(arrays.Record(motion),0x10),false))++row->count;
    }
    return true;
}

void Publish(State& s) noexcept {
    counts.Stop();
    for(unsigned i=0;i<s.used;++i) {
        const auto& m=s.rows[i];
        const auto& t=m.sample;
        const auto evidence=counts.Read(m.slot);
        const auto& w=evidence.writes;
        const auto& callers=evidence.writers;
        Log("PERF BODIES WAKE class=%s sgo=%s id=%X round=%u crowd=%u dead=%d owned=%d quality=%u layer=%u "
            "steps=%u asleep=%u never=%u counter=%u/%u resets=%u mates=%u speed=%.3f "
            "writes=%u,%u,%u,%u,%u,%u writers=%X,%X,%X,%X fate=%s gone=%d",
            t.cls,t.sgo,t.id,t.round,t.crowd,int(t.dead),int(t.owned),t.quality,t.layer,t.seen,t.asleep,t.never,
            t.lowest,t.highest,t.resets,t.islandMates,std::sqrt(t.fastest),w[0],w[1],w[2],w[3],w[4],w[5],
            callers[0],callers[1],callers[2],callers[3],Name(Judge(t,evidence.Total())),int(t.gone));
    }
    s.used=0;
}
bool Update(State& s,const Byte* world) noexcept {
    World arrays;
    if(!arrays.Bind(world,true))return false;
    Islands map;
    Reading readings[kMost]{};
    for(unsigned i=0;i<s.used;++i) {
        auto& m=s.rows[i];
        const auto& t=m.sample;
        const unsigned index=t.id&0xFFFFFFu;
        if(t.gone || index>=arrays.size)continue;
        const auto* body=arrays.Body(index);
        if(At<unsigned>(body,0x50)!=t.id || !Dynamic(body,index))continue;
        const auto motion=At<unsigned>(body,0x80);
        if(motion>=arrays.moves || motion>=arrays.records)return false;
        const auto* record=arrays.Record(motion);
        const auto island=At<std::int32_t>(record,0x10);
        const bool active=(At<unsigned>(body,0x54)&8u)!=0;
        const float speed=Speed2(arrays.Motion(motion));
        if(speed<0.f)return false;
        readings[i]={true,active,record[0xB],island,0,speed};
        if(s.round<=3) {
            const unsigned counter=readings[i].counter;
            s.firstMin=(std::min)(s.firstMin,counter);
            s.firstMax=(std::max)(s.firstMax,counter);
            const auto solver=At<unsigned>(arrays.Motion(motion),0x4C);
            s.activeMismatch|=active!=(solver!=0x7FFFFFFFu);
        }
        if(!active || island<0 || island!=m.island || motion!=m.motion)m.peers=0;
        if(active && island>=0 && (island!=m.island || motion!=m.motion || s.steps%30==0))map.Find(island,true);
        m.island=active ? island : -1;
        m.motion=motion;
    }
    if(map.used && !Peers(arrays,s,map))return false;
    for(unsigned i=0;i<s.used;++i) {
        auto& m=s.rows[i];
        auto& r=readings[i];
        if(r.active) {
            if(const auto* group=map.Find(r.island,false))m.peers=group->count ? group->count-1 : 0;
            r.mates=m.peers;
        }
        Add(m.sample,r);
    }
    if(++s.steps==kSteps) {
        if(s.round==3 && s.firstMin==s.firstMax && s.activeMismatch) {
            Fault("counter/active disagreement");
            return true;
        }
        Publish(s);
    }
    return true;
}
} // namespace

bool Install(std::size_t imageBytes) noexcept {
    if(installed || failed || !Requested())return installed;
    if(!image || imageBytes<kTable+(kIndices[kOps-1]+1)*sizeof(void*))return false;
    extent=imageBytes;
    auto** table=reinterpret_cast<void**>(image+kTable);
    void* handlers[kOps]={reinterpret_cast<void*>(&VectorHook<0>),reinterpret_cast<void*>(&VectorHook<1>),
        reinterpret_cast<void*>(&VectorHook<2>),reinterpret_cast<void*>(&VectorHook<3>),
        reinterpret_cast<void*>(&PointHook),reinterpret_cast<void*>(&ActivateHook)};
    edf::VtableHook plan[kOps]{};
    for(unsigned i=0;i<kOps;++i) {
        auto** at=table+kIndices[i];
        if(!Compatible(*at,kTargets[i])) {
            Log("PERF BODIES WAKE unavailable slot=%u",kIndices[i]);
            return false;
        }
        plan[i]={at,handlers[i],&original[i]};
    }
    installed=edf::ChainVtableSlots(plan,kOps);
    Log("HOOK perf wake slots=%u",installed?kOps:0u);
    return installed;
}

void Reset() noexcept {
    counts.Stop();
    if(state) {
        state->owner=nullptr;
        state->used=state->steps=state->round=0;
        state->firstMin=255;state->firstMax=0;state->activeMismatch=false;
    }
}
void Choose(const Byte* world) noexcept {
    if(!installed || failed || !world || !Requested() || (state && state->used))return;
    if(!state)state=new(std::nothrow) State();
    if(!state){Fault("allocation");return;}
    __try {
        if(!Collect(*state,world))Fault("selection");
    } __except(EXCEPTION_EXECUTE_HANDLER) {Fault("selection read");}
}
void Step(const Byte* world) noexcept {
    if(!installed || failed || !state || !state->used)return;
    if(!Requested() || !world || world!=state->owner){Reset();return;}
    __try {
        if(!Update(*state,world))Fault("read");
    } __except(EXCEPTION_EXECUTE_HANDLER) {Fault("step");}
}
} // namespace crew::perfwake
