#include "sim_lod.h"
#include "origin_shift.h"
#include "sim_lod_logic.h"
#include "edf_layout.h"
#include "layout.h"
#include "objref.h"
#include "soldier_identity.h"
#include "lockon.h"
#include "jet_internal.h"
#include "perf_census.h"
#include "team_native.h"
#include "scene.h"
#include "firstperson.h"
#include "infantryscope.h"
#include "thermal.h"
#include "edf41net.h"
#include "online_authority.h"
#include "object_update_mt.h"
#include "target_grid.h"
#include "step_ab.h"
#include "vhud.h"
#include "plugin_log.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>

namespace crew::simlod {
namespace {
struct Class {unsigned rva;Kind kind;};
constexpr Class classes[]={
    {0x17C0BD0,Kind::humanoid},{0x17C1EF8,Kind::humanoid},{0x17C4D70,Kind::humanoid},
    {0x17CDF28,Kind::soldier},{0x17CF100,Kind::soldier},{0x17CF5B8,Kind::soldier},{0x17D0FF8,Kind::soldier},
    {0x17D8B50,Kind::ground},{0x17D8FA0,Kind::ground},{0x17D9458,Kind::ground},{0x17DA508,Kind::ground},
    {0x17DADB0,Kind::ground},{0x17DB238,Kind::air},{0x17DB590,Kind::ground},{0x17DB9D8,Kind::ground},
    {0x17DBDF8,Kind::ground},{0x17DC250,Kind::ground},{0x17DC620,Kind::ground},{0x17DCAB0,Kind::ground},
    {0x17DCFB8,Kind::ground},{0x17DEF98,Kind::air},{0x17DF338,Kind::air},{0x17DF790,Kind::air},
    {0x17DFDC8,Kind::ground},{0x17E01B0,Kind::ground},{0x17E0A80,Kind::ground},{0x17E1828,Kind::ground}
};
constexpr unsigned kClasses=sizeof classes/sizeof *classes;
static_assert(kClasses==27 && []() constexpr {
    for(unsigned i=1;i<kClasses;++i)if(classes[i-1].rva>=classes[i].rva)return false;
    return true;
}());
Kind KindOf(const unsigned char* vt) noexcept {
    const auto rva=reinterpret_cast<std::uintptr_t>(vt)-reinterpret_cast<std::uintptr_t>(image);
    unsigned lo=0,hi=kClasses;
    while(lo<hi){
        const unsigned mid=(lo+hi)/2;
        if(classes[mid].rva<rva)lo=mid+1;
        else hi=mid;
    }
    return lo<kClasses && classes[lo].rva==rva?classes[lo].kind:Kind::none;
}

struct Entry {
    WeakRef owner;
    const unsigned char* vt;
    const void* resource;
    Hold hold;
    Cadence cadence;
    std::uint32_t seen,serial;
    float hp,position[3];
    Kind kind;
    std::uint8_t period;
    // A phase span can also cover wheels, unscaled modes or slot 4 alone.
    // Only a completed, scaled slot-5 call creates a proxy deadline.
    bool owesWrite,retiring;
    Choice choice;
};
struct StepState {std::uint32_t step;bool valid,enabled,ready,online;ObjectPoseSites sites;};
struct Counts {
    unsigned tracked=0,two=0,three=0,skip4=0,skip5=0,gap=0,faults=0;
};
struct Stats : Counts {unsigned full=0,promote=0,centre=0,held=0,online=0;};
Stats stats{};
Counts adoption{};
std::atomic<unsigned> foreign{0};
std::atomic<DWORD> gameThread{0};
bool installed=false;
StepState state{};
View view;
constexpr unsigned kWays=8,kRows=256*kWays;
ObjRef locks[kRows]{};
unsigned lockCount=0;
void RecordLock(const void* object,const void* control) noexcept {
    if(lockCount<kRows)locks[lockCount++]={object,control};
}
bool Locked(const ObjRef& owner) noexcept {
    for(unsigned i=0;i<lockCount;++i)
        if(locks[i].obj==owner.obj && locks[i].ctrl==owner.ctrl)return true;
    return false;
}
Entry* rows=nullptr;
unsigned cursor=0,retiring=0;
std::uint32_t serial=0;
OriginShiftHook originShift([](const float* off) noexcept {
    view.valid=view.hasEye=state.valid=false;
    if(rows)for(unsigned i=0;i<kRows;++i)if(rows[i].owner){
        AddOffset(rows[i].position,off);
        rows[i].period=1;
        rows[i].cadence.reduced=false;
    }
});

int Note(char* buffer,std::size_t size) noexcept {
    const auto n=adoption;
    adoption={};
    return std::snprintf(buffer,size,"lod tracked=%u two=%u three=%u skip4=%u skip5=%u gap=%u faults=%u",
        n.tracked,n.two,n.three,n.skip4,n.skip5,n.gap,n.faults);
}
bool GameThread() noexcept {return GetCurrentThreadId()==gameThread.load(std::memory_order_relaxed);}
bool FilterHere() noexcept {
    if(!installed)return false;
    const DWORD id=GetCurrentThreadId();
    auto owner=gameThread.load(std::memory_order_relaxed);
    if(owner==id)return true;
    if(!owner && gameThread.compare_exchange_strong(owner,id))return true;
    ++foreign;
    return false;
}
// The step argument captures the counter just before System increments it.
std::uint32_t StepNow() noexcept {return SceneStepNow().count-1;}
unsigned char* ReadPlayer(View& snapshot) noexcept {
    unsigned char* p[2]{};
    snapshot.hasPlayer=LocalPlayers(p,2)==1 && LocalPlayerSoldier(p[0]) &&
        Finite3(reinterpret_cast<const float*>(p[0]+kPosition));
    if(!snapshot.hasPlayer)return nullptr;
    std::memcpy(snapshot.playerPosition,p[0]+kPosition,sizeof snapshot.playerPosition);
    return p[0];
}

// The probe walks team members, not LOD slots. Its identity keys are only
// compared with the current weak-this pair, never dereferenced or retained.
namespace census {
constexpr unsigned capacity=16384,kProbeLimit=128,kEngagedSteps=300;
constexpr const char* names[]={"soldier","humanoid","ground","air","jet","other"};
struct Totals {unsigned n,bins[4],engaged;};
struct History {
    ObjRef key;
    std::uint32_t seen,action;
    float hp;
    bool measured,active;
};
History* history=nullptr;   // made on first use (PerfProbe runs only), not in the image
const unsigned char* members[capacity]{};
Totals sums[6]{};
unsigned samples=0;
std::uint32_t lastSample=0;
bool sampled=false;

History* Find(ObjRef ref,std::uint32_t now) noexcept {
    const auto hash=(reinterpret_cast<std::uintptr_t>(ref.obj)>>4)*0x9E3779B97F4A7C15ull;
    if(!history && !(history=new(std::nothrow) History[capacity]{}))return nullptr;
    History* freeSlot=nullptr;
    // A long mission can cycle through more identities than the live set.
    // Keep lookup cost bounded even if no truly empty slots remain.
    for(unsigned i=0;i<kProbeLimit;++i){
        auto& h=history[((hash>>32)+i)%capacity];
        if(!h.key){if(!freeSlot)freeSlot=&h;break;}
        if(now-h.seen>=kEngagedSteps){if(!freeSlot)freeSlot=&h;continue;}
        if(h.key.obj==ref.obj && h.key.ctrl==ref.ctrl){h.seen=now;return &h;}
    }
    if(freeSlot)*freeSlot={ref,now,0,0,false,false};
    return freeSlot;
}
void Activity(ObjRef ref,std::uint32_t now) noexcept {
    if(!ref.obj || !ref.ctrl)return;
    if(auto* h=Find(ref,now)){h->action=now;h->active=true;}
}
unsigned Category(const unsigned char* o) noexcept {
    if(jet::FindJet(o))return 4;
    switch(KindOf(At<const unsigned char*>(o,0))){
    case Kind::soldier:return 0;
    case Kind::humanoid:return 1;
    case Kind::ground:return 2;
    case Kind::air:return 3;
    default:return 5;
    }
}
void Sample(std::uint32_t now) noexcept {
    if((now&7u) || (sampled && lastSample==now))return;
    lastSample=now;sampled=true;
    if(!Cfg().perfProbe)return;
    View snapshot=view;
    ReadPlayer(snapshot);
    const bool eye=snapshot.hasEye && now-snapshot.step<=kViewSteps;
    if(!eye && !snapshot.hasPlayer)return;
    ++samples;
    const int teams=NativeTeamRows();
    for(int team=0;team<teams;++team){
        const unsigned n=perfcensus::CollectTeamObjects(team,members,capacity,teams);
        for(unsigned i=0;i<n;++i){
            const auto* o=members[i];
            if(!stepobj::Reads(o,kHp+4) || o[kDead] || (o[0x18]&4) || At<const void*>(o,kSelf)!=o)continue;
            const auto* pos=reinterpret_cast<const float*>(o+kPosition);
            if(!Finite3(pos))continue;
            const float d=eye?snapshot.Nearest2(pos,Distance2(pos,snapshot.eye)):Distance2(pos,snapshot.playerPosition);
            auto& t=sums[Category(o)];
            ++t.n;
            ++t.bins[d<Square(150)?0:d<Square(400)?1:d<Square(800)?2:3];
            auto* h=Find(ObjRef::Of(o),now);
            if(!h)continue;
            const float hp=At<float>(o,kHp);
            if(h->measured && hp<h->hp && (!h->active || now-h->action>=8)){
                h->action=now;h->active=true;
            }
            h->hp=hp;h->measured=true;
            if(h->active && now-h->action<kEngagedSteps)++t.engaged;
        }
    }
}
void Finish(bool print) noexcept {
    const auto average=[](unsigned n){return samples?(n+samples/2)/samples:0;};
    for(unsigned i=0;i<6;++i){
        auto& t=sums[i];
        if(print)Log("PERF SIMLOD census kind=%s n=%u near150=%u d150_400=%u d400_800=%u far800=%u engaged=%u",
            names[i],average(t.n),average(t.bins[0]),average(t.bins[1]),average(t.bins[2]),average(t.bins[3]),average(t.engaged));
        t={};
    }
    samples=0;
}
} // namespace census

Entry* Group(const void* o) noexcept {
    const auto hash=(reinterpret_cast<std::uintptr_t>(o)>>4)*0x9E3779B97F4A7C15ull;
    return rows+(hash>>56)*kWays;
}
Entry* Lookup(const void* o) noexcept {
    if(!rows || !o)return nullptr;
    auto* group=Group(o);
    for(unsigned i=0;i<kWays;++i)if(group[i].owner.obj==o)return group+i;
    return nullptr;
}
Entry* Slot(const void* o,std::uint32_t now) noexcept {
    auto* group=Group(o);
    Entry *empty=nullptr,*stale=nullptr;
    for(unsigned i=0;i<kWays;++i){
        Entry& e=group[i];
        if(e.owner.obj==o)return &e;
        if(!e.owner)empty=&e;
        else if(now-e.seen>8 && !objref::ExistsHeld(e.owner))stale=&e;
    }
    return empty?empty:stale;
}
void Forget(Entry& e) noexcept {
    if(e.retiring)--retiring;
    e=Entry{};
}
bool Current(const Entry& e) noexcept {
    const auto* o=e.owner.Obj();
    return objref::ExistsHeld(e.owner) && At<const void*>(o,kSelf)==o &&
        At<const unsigned char*>(o,0)==e.vt && At<const void*>(o,8)==e.resource;
}
void FinishEntry(Entry& e,std::uint32_t now) noexcept {
    // A hit can arrive in the gap. Its independent protection must outlive
    // the old cadence, but only while LOD is enabled for the same identity.
    if(!state.enabled || !e.hold.Active(now)){
        Forget(e);
        return;
    }
    if(e.retiring)--retiring;
    e.retiring=e.owesWrite=false;
    e.cadence.Start(now);
    e.seen=now;e.period=1;e.choice={Act::stock,1};
}
void Retire(Entry& e) noexcept {
    if(!e.retiring){e.retiring=true;++retiring;}
    e.period=1;
}
void ClearTracking() noexcept {
    if(rows)for(unsigned i=0;i<kRows;++i)rows[i]=Entry{};
    cursor=serial=lockCount=retiring=0;
    state={};
}
bool Enabled() noexcept {
    return Cfg().enabled && Cfg().simLod && stepab::On(stepab::Item::distant);
}
bool BeginStep(std::uint32_t step) noexcept {
    if(state.valid && state.step==step)return state.enabled;
    if(!Enabled()){
        if(state.enabled || serial || retiring){
            for(unsigned i=0;i<kRows;++i){
                auto& e=rows[i];
                if(!e.owner)continue;
                if(e.owesWrite && Current(e))Retire(e);
                else Forget(e);
            }
            cursor=serial=lockCount=0;
        }
        state={step,true,false,false,false,{}};
        return false;
    }
    InfantryScopeCue cue{};
    const auto& cfg=Cfg();
    lockCount=0;
    const auto* human=ReadPlayer(view);
    const bool complete=human && VisitPlayerLocks(human,&RecordLock,kRows);
    const bool ready=complete && lockCount<kRows && !GamePaused() && view.Fresh(step) && !InfantryScopeNow(&cue) &&
        thermal::GetStatus(human).requested==thermal::Mode::optical;
    state={step,true,true,ready,edf41net::Online(),cfg.objectUpdateMT?ReadyObjectPoseSites():ObjectPoseSites{}};
    for(unsigned i=0;i<64;++i){
        auto& e=rows[cursor];
        cursor=(cursor+1)%kRows;
        if(e.owner && step-e.seen>8 && !objref::ExistsHeld(e.owner))Forget(e);
    }
    return true;
}
bool PlayerAboard(unsigned char* o) noexcept {
    if(!KnownVehicle(o))return false;
    const unsigned count=SeatCount(o);
    for(unsigned i=0;i<count;++i)if(AnyPlayerIn(SeatAt(o,i)))return true;
    return false;
}
bool Action(unsigned char* o,Kind k) noexcept {
    if(k==Kind::ground || k==Kind::air)return PlayerAboard(o);
    return k==Kind::soldier && (o[kHumanPlayer] || o[0x1180] || o[0x711]!=2 || At<const void*>(o,kHumanVehicleCtrl) ||
        (At<unsigned>(o,0x39C)&~2u) || (At<unsigned>(o,0x5D0)&6u) || At<const void*>(o,0x1A28) || At<unsigned>(o,0xD70));
}
// Commanded and scripted units keep running their logic, only pose updates are throttled.
unsigned Rate(Entry& e,unsigned char* o,float hp,const float* pos,std::uint32_t now) noexcept {
    const bool finite=Finite3(pos);
    if(hp<e.hp || (finite && Distance2(pos,e.position)>Square(kMostMove)) || Action(o,e.kind))e.hold.Extend(now,kActionHold);
    if(!state.ready || o[kDead] || At<const void*>(o,kSelf)!=o || !std::isfinite(hp) || hp<=0 || !finite)return 1;
    if(state.online && (e.kind==Kind::ground || OnlineRunsHere(o))){++stats.online;return 1;}
    if((e.kind==Kind::soldier && !state.sites.soldier) || (e.kind==Kind::humanoid && !state.sites.humanoid))return 1;
    const auto range=RangeOf(e.kind,pos,view,e.cadence.reduced);
    if(range.centre){++stats.centre;e.hold.Extend(now,kCentreHold);}
    // Fire, damage and locks arriving after a cached skip take effect next step (at most 1/60 s later).
    if(lockCount && Locked(e.owner.Ref()))return 1;
    if(e.hold.Active(now)){++stats.held;return 1;}
    return range.period;
}

Entry* Track(const unsigned char* o,const unsigned char* vt,Kind kind,std::uint32_t now){
    auto* slot=Slot(o,now);
    if(!slot){++stats.full;return nullptr;}
    auto& e=*slot;
    const auto* resource=At<const void*>(o,8);
    const bool fresh=!e.owner.Is(o) || e.vt!=vt || e.resource!=resource;
    if(fresh){
        Forget(e);
        e.owner=ObjRef::Of(o);
        if(!e.owner)return nullptr;
        e.vt=vt;e.resource=resource;e.kind=kind;e.serial=serial++;
        e.seen=now-1;e.period=1;
        e.hold.Start(now);e.hold.Extend(now,kActionHold);
        e.cadence.Start(now);
        e.hp=At<float>(o,kHp);
        std::memcpy(e.position,o+kPosition,sizeof e.position);
    }
    return slot;
}
Entry* Select(unsigned char* o,const StepArg& arg){
    const bool enabled=BeginStep(arg.step);
    if(!enabled && !retiring)return nullptr;
    const auto* vt=At<const unsigned char*>(o,0);
    const auto kind=KindOf(vt);
    if(kind==Kind::none)return nullptr;
    auto* slot=enabled?Track(o,vt,kind,arg.step):Lookup(o);
    if(!slot)return nullptr;
    auto& e=*slot;
    if(e.retiring || arg.step-e.seen>1){
        if(!Current(e)){Forget(e);return nullptr;}
        if(!e.owesWrite){FinishEntry(e,arg.step);return nullptr;}
        Retire(e);
    }
    if(e.seen==arg.step)return slot;
    const float hp=At<float>(o,kHp);
    const auto* pos=reinterpret_cast<const float*>(o+kPosition);
    // A paused counter is not elapsed simulation time. Settle on the first
    // actual tick, keeping the identity and decision through both slots.
    if(e.retiring)e.cadence.Start(arg.step);
    if(!state.ready)e.cadence.reduced=false;
    const auto period=e.retiring?1u:Rate(e,o,hp,pos,arg.step);
    const auto last=e.cadence.last;
    if(e.retiring && arg.remaining>0)e.choice={Act::promote,static_cast<unsigned>(arg.remaining)};
    else e.choice=kind==Kind::air ? Choice{Act::stock,1} : e.cadence.Next(arg,period,e.serial);
    // 57518C ignores remaining when +12D4 is clear. 496B81/496C48 skip
    // only in mode 2. We force mode 0 to 2 on synthetic skips only, so
    // after a promotion mode 0 writes again on the very next native tick.
    if(e.choice.span>1){
        if(kind==Kind::soldier && !o[0x12D4])e.choice.span=1;
        if(kind==Kind::humanoid){
            const int mode=At<int>(o,0x9CC);
            if(mode!=2 && (mode!=0 || e.choice.act==Act::promote))e.choice.span=1;
        }
    }
    e.hp=hp;e.seen=arg.step;e.period=static_cast<std::uint8_t>(period);
    std::memcpy(e.position,pos,sizeof e.position);
    ++stats.tracked;++adoption.tracked;
    if(period==2){++stats.two;++adoption.two;}
    else if(period==3){++stats.three;++adoption.three;}
    else ++stats.full;
    if(e.choice.act==Act::promote)++stats.promote;
    if(last!=e.cadence.last){
        const auto gap=arg.step-last;
        if(gap>stats.gap)stats.gap=gap;
        if(gap>adoption.gap)adoption.gap=gap;
    }
    return slot;
}
void Fault(const void* o) noexcept {
    if(auto* e=Lookup(o))Forget(*e);
    ++stats.faults;++adoption.faults;
}
// Native modes can start ignoring remaining between a scaled write and
// its deadline. Check at slot 5, before Adjust temporarily changes mode 0.
bool WritesDespiteRemaining(const Entry& e,const void* o) noexcept {
    if(e.kind==Kind::soldier)return !At<unsigned char>(o,0x12D4);
    const int mode=At<int>(o,0x9CC);
    return mode!=2 && (mode!=0 || e.choice.act!=Act::skip);
}
template<bool slot5>
Entry* Decide(void* o,const StepArg& arg,bool& nativeWrite) noexcept {
    __try {
        auto* e=Select(static_cast<unsigned char*>(o),arg);
        if constexpr(slot5){
            if(e && e->owesWrite && (arg.remaining || e->choice.act==Act::skip))
                nativeWrite=WritesDespiteRemaining(*e,o);
        }
        return e;
    }
    __except(EXCEPTION_EXECUTE_HANDLER){Fault(o);return nullptr;}
}
bool Adjust(void* o,bool& restore) noexcept {
    __try {
        if(At<int>(o,0x9CC)==0){Put<int>(o,0x9CC,2);restore=true;}
        return true;
    }__except(EXCEPTION_EXECUTE_HANDLER){Fault(o);return false;}
}
void Restore(void* o) noexcept {
    __try {Put<int>(o,0x9CC,0);}
    __except(EXCEPTION_EXECUTE_HANDLER){Fault(o);}
}
// Keep both changes scoped to the native call, including C++ unwinding.
struct ScopedUpdate {
    void* object;
    bool restore=false,scaled=false;
    ~ScopedUpdate(){
        if(scaled)SetObjectUpdateSpan(1);
        if(restore)Restore(object);
    }
};
template<bool slot5,class Fn>
auto Dispatch(void* o,void* arg,Fn update) {
    if(!FilterHere())return update(o,arg);
    const auto& step=*static_cast<const StepArg*>(arg);
    if constexpr(!slot5)census::Sample(step.step);
    if(!state.enabled && !retiring && state.valid && state.step==step.step)return update(o,arg);
    bool nativeWrite=false;
    auto* e=Decide<slot5>(o,step,nativeWrite);
    if(!e || e->kind==Kind::air || (slot5 && e->kind==Kind::ground))return update(o,arg);
    const auto choice=e->choice;
    ScopedUpdate scope{o};
    alignas(16) StepArg copy;
    if(choice.act==Act::skip || choice.act==Act::promote){
        if(choice.act==Act::skip){
            if(e->kind==Kind::humanoid && !Adjust(o,scope.restore))return update(o,arg);
            if constexpr(slot5){++stats.skip5;++adoption.skip5;}
            else {++stats.skip4;++adoption.skip4;}
        }
        copy=ArgFor(step,choice.act);
        arg=&copy;
    }
    if constexpr(slot5){
        if(choice.span>1){
            SetObjectUpdateSpan(choice.span);
            scope.scaled=true;
        }
        const bool writes=nativeWrite || !static_cast<const StepArg*>(arg)->remaining;
        const auto result=update(o,arg);
        if(e->retiring)FinishEntry(*e,step.step);
        else if(writes)e->owesWrite=choice.span>1;
        return result;
    }else{
        return update(o,arg);
    }
}
std::uintptr_t Object(void* o,void* arg,ObjectUpdateFn update){
    return Dispatch<true>(o,arg,update);
}
void __fastcall Pre(void* o,void* arg,void(__fastcall* update)(void*,void*)){
    Dispatch<false>(o,arg,update);
}

bool IsPlayers(const void* o) noexcept {
    if(!o || !edf::Readable(o,sizeof(void*)))return false;
    if(IsPlayerClassSoldier(o))return edf::IsAnyPlayer(static_cast<const unsigned char*>(o));
    return PlayerAboard(static_cast<unsigned char*>(const_cast<void*>(o)));
}
void Extend(const void* o,std::uint32_t now,unsigned steps) noexcept {
    if(!o || !stepobj::Reads(o,kSelfCtrl+8))return;
    const auto* vt=At<const unsigned char*>(o,0);
    const auto kind=KindOf(vt);
    if(kind!=Kind::none)
        if(auto* e=Track(static_cast<const unsigned char*>(o),vt,kind,now))e->hold.Extend(now,steps);
}

constexpr unsigned kLoop=0x1199250,kSite=kLoop+12;
constexpr unsigned char kExpected[]={
    0x48,0x8B,0x0B,0xF6,0x41,0x18,0x04,0x75,0x0B,0x48,0x8B,0x01,
    0x48,0x8D,0x54,0x24,0x38,0xFF,0x50,0x20,0x48,0x83,0xC3,0x08,0x48,0x3B,0xDF,0x75,0xE3};
static_assert(kLoop+sizeof kExpected==0x119926D);
unsigned char* MakeCave() noexcept {
    // The extra call and the shadow space put the original step argument at rsp+0x68.
    unsigned char page[64]{};
    const unsigned char code[]={0x48,0x83,0xEC,0x28,0x48,0x8D,0x54,0x24,0x68,0x4C,0x8B,0x40,0x20,
        0xFF,0x15,0x05,0,0,0,0x48,0x83,0xC4,0x28,0xC3};
    static_assert(sizeof code==24);
    const auto target=&Pre;
    const unsigned char unwind[]={0x01,0x04,0x01,0,0x04,0x42,0,0};
    const RUNTIME_FUNCTION entry{0,24,32};
    std::memcpy(page,code,sizeof code);
    std::memcpy(page+24,&target,sizeof target);
    std::memcpy(page+32,unwind,sizeof unwind);
    std::memcpy(page+40,&entry,sizeof entry);
    auto* at=static_cast<unsigned char*>(edf::AllocateNearCode(image+kSite,page,sizeof page));
    if(!at)return nullptr;
    if(!RtlAddFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(at+40),1,reinterpret_cast<DWORD64>(at))){
        VirtualFree(at,0,MEM_RELEASE);
        return nullptr;
    }
    return at;
}
bool Off(const char* why,unsigned char* cave=nullptr) noexcept {
    if(cave && RtlDeleteFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(cave+40)))VirtualFree(cave,0,MEM_RELEASE);
    Log("SIMLOD off: %s",why);
    return false;
}
} // namespace

bool Install() noexcept {
    if(!image || !edf::Matches(image,kLoop,kExpected,sizeof kExpected))return Off("slot 4 loop");
    if(!rows)rows=new(std::nothrow) Entry[kRows]{};
    if(!rows)return Off("entry storage");
    auto* cave=MakeCave();
    if(!cave)return Off("slot 4 cave");
    unsigned char written[8]{};
    const auto* expected=kExpected+(kSite-kLoop);
    if(!edf::RedirectToThunk(image+kSite,expected,sizeof written,cave,edf::Branch::kCall,written))
        return Off("slot 4 redirect",cave);
    if(!SetObjectUpdateFilter(&Object)){
        if(!edf::PatchCode(image+kSite,written,expected,sizeof written))return Off("slot 5 unavailable, slot 4 restore failed");
        return Off("slot 5 unavailable",cave);
    }
    installed=true;
    stepab::Ready(stepab::Item::distant,&Config::simLod);
    stepab::AddNote(&Note);
    Log("SIMLOD installed");
    return true;
}

void SeeView(const float* camera,float fov) noexcept {
    if(GameThread())view.Set(camera,fov,StepNow());
}
void NoteRound(const void* owner,const void* control) noexcept {
    if(GameThread() && Cfg().perfProbe)census::Activity({owner,control},StepNow());
}
void NoteFire(const void* shooter) noexcept {
    if(!GameThread() || !shooter)return;
    __try {
        if(Cfg().perfProbe && stepobj::Reads(shooter,kSelfCtrl+8))census::Activity(ObjRef::Of(shooter),StepNow());
        if(Enabled())Extend(shooter,StepNow(),kActionHold);
    }
    __except(EXCEPTION_EXECUTE_HANDLER){Fault(shooter);}
}
void NoteDamage(const void* attacker,const void* victim) noexcept {
    if(!GameThread())return;
    NoteFire(attacker);
    __try {
        const auto now=StepNow();
        if(Cfg().perfProbe && victim && stepobj::Reads(victim,kSelfCtrl+8))census::Activity(ObjRef::Of(victim),now);
        if(!Enabled())return;
        if(IsPlayers(attacker) || IsPlayers(victim)){
            Extend(attacker,now,kPlayerHold);
            Extend(victim,now,kPlayerHold);
        }else Extend(victim,now,kActionHold);
    }__except(EXCEPTION_EXECUTE_HANDLER){Fault(attacker);if(auto* e=Lookup(victim))Forget(*e);}
}
unsigned Period(const void* object) noexcept {
    if(!GameThread())return 1;
    const auto* e=Lookup(object);
    __try {
        return e && e->owner.Is(object) && StepNow()-e->seen<=2?e->period:1;
    }__except(EXCEPTION_EXECUTE_HANDLER){Fault(object);return 1;}
}
void Reset() noexcept {
    ClearTracking();
    census::Finish(false);
    census::sampled=false;
    if(census::history)std::fill_n(census::history,census::capacity,census::History{});
    view={};
}
void Report(unsigned frames) noexcept {
    const auto other=foreign.exchange(0);
    if(Cfg().perfProbe)Log("PERF SIMLOD frames=%u tracked=%u full=%u reduced2=%u reduced3=%u skip4=%u skip5=%u "
        "promote=%u centre=%u held=%u online=%u maxGap=%u foreign=%u faults=%u",frames,stats.tracked,stats.full,
        stats.two,stats.three,stats.skip4,stats.skip5,stats.promote,stats.centre,stats.held,stats.online,stats.gap,other,stats.faults);
    census::Finish(Cfg().perfProbe!=0);
    stats={};
}
} // namespace crew::simlod
