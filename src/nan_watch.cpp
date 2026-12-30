// NANWATCH (nan_watch.h). Log line, one per object and channel (all on one line):
//   NANWATCH first <pos|vel|bodypos> obj=0x.. cls=<RTTI class> sgo=<SGO name> vt=EDF+0x.. clone=<0|1> ported=<0|1> team=N
//     step=<scene step seen> prevStep=<step of the pass before, 0: first pass> hp=.. dead=<0|1> hadFinite=<0|1>
//     prevPos=(..) pos=(..) prevVel=(..) vel=(..) bodyPos=(..)   (prev*: the last finite sample, none: never; n/a: not readable)
//     gravity=[followed carried pending | none] enemyControl=<0|1: enemy control owns it>  otherNan=<channel:step ..>
// `step` is the System's scene step (+0xCE0) at the pass: a frame steps 0..3 times, so the NaN came in the steps between
// prevStep and step. clone=1: the object's vtable is the plugin's own clone (src/edf41classes.h), outside EDF.dll. ported=1:
// clone, or an SGO named for EDF4.1 / EDF5 (heuristic).
#include "nan_watch.h"
#include "nan_watch_logic.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "gravity.h"
#include "enemy_control.h"
#include "origin_shift.h"
#include "perf_census.h"
#include "edf/host.h"
#include "edf/step_objects.h"
#include "edf/memory.h"
#include <atomic>
#include "lazy_rows.h"
#include <utility>
#include <cstdio>
#include <cstring>
#include <array>
#include <algorithm>

namespace crew::nanwatch {
namespace {
constexpr std::size_t kHp=0x2F8;
constexpr unsigned kMostObjects=4096,kMostEvents=64;
constexpr int kTeams[]={1,2,0};   // enemies, friends, the player's team: PERF OBJECTS' three counts

LazyRows<Table<8192>,1> table;
// The room's origin moved (origin_shift.h): the last finite positions, so a log line's prev and now are of one origin.
OriginShiftHook originShift([](const float* off) noexcept {
    for(auto& t:table)for(Track& s:t.slots)if(s.key) {
        if(s.pos.hadPrev)AddOffset(s.pos.last,off);
        if(s.body.hadPrev)AddOffset(s.body.last,off);
    }
});
const unsigned char* objects[kMostObjects];
std::uint64_t passNo=0,sweepTick=0;
std::uint32_t lastStep=0;
bool announced=false;

struct Event {
    const unsigned char* o;
    char what[8];
    char cls[48],sgo[48];
    std::size_t vt;
    bool clone,ported,dead,hadFinite,ctrl;
    std::int32_t team;
    std::uint32_t step,prevStep,otherPosStep,otherVelStep,otherBodyStep;
    unsigned held;
    float hp;
    bool hadPos,hadVel,haveVel,haveBody;
    float prevPos[3],pos[3],prevVel[3],vel[3],body[3];
};
Event events[kMostEvents];
unsigned eventCount=0,dropped=0;

bool PortedName(const char* sgo) noexcept {
    auto starts=[&](const char* p){
        for(;*p;++p,++sgo)if((*sgo|0x20)!=(*p|0x20))return false;
        return true;
    };
    const char* s=sgo;
    return starts("EDF41") || (sgo=s,starts("EDF5")) || (sgo=s,starts("E41_")) || (sgo=s,starts("E5_"));
}

void Fill(Event& e,const unsigned char* o,const char* what,const Track& t,const float* pos,const float* vel,
          const float* body,std::uint32_t step) noexcept {
    std::memset(&e,0,sizeof(e));
    e.o=o;
    std::snprintf(e.what,sizeof(e.what),"%s",what);
    perfcensus::NameObject(o,e.cls,sizeof(e.cls),e.sgo,sizeof(e.sgo));
    const auto vt=At<const unsigned char*>(o,0);
    e.clone=vt<image || vt>=image+edf::kImageSize;
    e.vt=e.clone ? 0 : static_cast<std::size_t>(vt-image);
    e.ported=e.clone || PortedName(e.sgo);
    e.team=At<std::int32_t>(o,kTeam);
    e.dead=At<std::uint8_t>(o,kDead)!=0;
    e.hp=At<float>(o,kHp);
    e.step=step;e.prevStep=t.prevStep;
    e.hadFinite=(what[0]=='p' ? t.pos : what[0]=='v' ? t.vel : t.body).hadPrev;
    e.hadPos=t.pos.hadPrev;e.hadVel=t.vel.hadPrev;
    std::memcpy(e.prevPos,t.pos.last,12);std::memcpy(e.prevVel,t.vel.last,12);
    std::memcpy(e.pos,pos,12);
    e.haveVel=vel!=nullptr;if(vel)std::memcpy(e.vel,vel,12);
    e.haveBody=body!=nullptr;if(body)std::memcpy(e.body,body,12);
    e.otherPosStep=t.pos.reported ? t.pos.firstStep : 0;
    e.otherVelStep=t.vel.reported ? t.vel.firstStep : 0;
    e.otherBodyStep=t.body.reported ? t.body.firstStep : 0;
    e.held=gravity::Holding(o);
    e.ctrl=EnemyControlTargetActive(o);
}

void Print(const Event& e) noexcept {
    char prevPos[64]="none",prevVel[64]="none",vel[64]="n/a",body[64]="n/a",others[96]="";
    if(e.hadPos)std::snprintf(prevPos,sizeof(prevPos),"(%.3f,%.3f,%.3f)",e.prevPos[0],e.prevPos[1],e.prevPos[2]);
    if(e.hadVel)std::snprintf(prevVel,sizeof(prevVel),"(%.3f,%.3f,%.3f)",e.prevVel[0],e.prevVel[1],e.prevVel[2]);
    if(e.haveVel)std::snprintf(vel,sizeof(vel),"(%.3f,%.3f,%.3f)",e.vel[0],e.vel[1],e.vel[2]);
    if(e.haveBody)std::snprintf(body,sizeof(body),"(%.3f,%.3f,%.3f)",e.body[0],e.body[1],e.body[2]);
    int n=0;
    if(e.otherPosStep && std::strcmp(e.what,"pos"))n+=std::snprintf(others+n,sizeof(others)-n,"pos:%u ",e.otherPosStep);
    if(e.otherVelStep && std::strcmp(e.what,"vel"))n+=std::snprintf(others+n,sizeof(others)-n,"vel:%u ",e.otherVelStep);
    if(e.otherBodyStep && std::strcmp(e.what,"bodypos"))std::snprintf(others+n,sizeof(others)-n,"bodypos:%u",e.otherBodyStep);
    char held[40];
    std::snprintf(held,sizeof(held),"%s%s%s%s",e.held&gravity::kHoldFollowed ? "followed " : "",
                  e.held&gravity::kHoldCarried ? "carried " : "",e.held&gravity::kHoldPending ? "pending " : "",e.held ? "" : "none");
    Log("NANWATCH first %s obj=%p cls=%s sgo=%s vt=EDF+%#zx clone=%d ported=%d team=%d step=%u prevStep=%u hp=%.1f dead=%d "
        "hadFinite=%d prevPos=%s pos=(%.3f,%.3f,%.3f) prevVel=%s vel=%s bodyPos=%s gravity=[%s] enemyControl=%d otherNan=[%s]",
        e.what,static_cast<const void*>(e.o),e.cls,e.sgo,e.vt,e.clone,e.ported,e.team,e.step,e.prevStep,e.hp,e.dead,
        e.hadFinite,prevPos,e.pos[0],e.pos[1],e.pos[2],prevVel,vel,body,held,e.ctrl,others);
}

void Add(const unsigned char* o,const char* what,const Track& t,const float* pos,const float* vel,const float* body,
         std::uint32_t step) noexcept {
    if(eventCount>=kMostEvents){++dropped;return;}
    Fill(events[eventCount++],o,what,t,pos,vel,body,step);
}

// One object. Game thread; the team lock is not held. `gravity` bodies are read per object (a call into the game's physics
// accessors), which is why this runs under Debug=1 only.
void Watch(const unsigned char* o,std::uint32_t step) noexcept {
    if(!stepobj::Reads(o,kHp+4))return;
    const auto ctrl=At<std::uintptr_t>(o,kSelfCtrl);
    Track* t=table[0].Touch(reinterpret_cast<std::uintptr_t>(o),ctrl,passNo,step);
    if(!t)return;
    float pos[3];
    std::memcpy(pos,o+kPosition,12);
    gravity::RawState raw;
    const bool haveRaw=gravity::RawBody(o,&raw);   // checks the current physics world itself
    const float* vel=haveRaw && raw.haveVel ? raw.vel : nullptr;
    const float* body=haveRaw && raw.havePos ? raw.pos : nullptr;
    // Observe before Add: Add reads the tracks' last finite samples, which Observe must not have overwritten (it only does
    // for finite samples, so a bad sample leaves them; a finite channel's `last` is then the previous pass's, or this one's).
    const bool newPos=Observe(t->pos,pos,step);
    const bool newVel=Observe(t->vel,vel,step);
    const bool newBody=Observe(t->body,body,step);
    if(newPos)Add(o,"pos",*t,pos,vel,body,step);
    if(newVel)Add(o,"vel",*t,pos,vel,body,step);
    if(newBody)Add(o,"bodypos",*t,pos,vel,body,step);
}
}  // namespace

void Tick() noexcept {
    if(!Cfg().debug || !table.Allocate("NaN watch history"))return;
    const SceneStep s=SceneStepNow();
    if(!s.scene || s.count==lastStep)return;   // no scene, or paused / no new step since the last pass
    lastStep=s.count;
    // Check every object's position at +0x90 every step inside SEH (no per-object page query or Havok call),
    // and run the full Watch (track table + Havok gravity::RawBody velocity/bodyPos) immediately on any
    // non-finite position plus on a rotating 1/16 slice of live objects per step (~0.26 s full physics sweep;
    // NANWRITE already catches any bad body-place write instantaneously at the write site).
    constexpr unsigned kStride=16;
    const unsigned phase=static_cast<unsigned>(sweepTick&(kStride-1));
    unsigned seen=0;
    for(const int team:kTeams) {
        const unsigned n=perfcensus::CollectTeamObjects(team,objects,kMostObjects);
        for(unsigned i=0;i<n;++i) {
            const unsigned char* const o=objects[i];
            __try {
                float pos[3];
                std::memcpy(pos,o+kPosition,12);
                if(!Finite3(pos) || ((seen+i)&(kStride-1))==phase)Watch(o,s.count);
            } __except(EXCEPTION_EXECUTE_HANDLER) {}
        }
        seen+=n;
    }
    if(seen) {
        ++sweepTick;
        if((sweepTick&(kStride-1))==0)++passNo;
    }
    if(!announced){announced=true;Log("NANWATCH on (teams 1, 2, 0: place at +0x90, body place and speed; a line the first time one is not finite)");}
    for(unsigned i=0;i<eventCount;++i)Print(events[i]);
    if(dropped){Log("NANWATCH %u more events dropped this pass",dropped);dropped=0;}
    eventCount=0;
}
// ---- NANWRITE ----
namespace {
using SetPlace=void(__fastcall*)(void*,const float*);
SetPlace setPlace=nullptr;
std::size_t imageBytes=0;
SRWLOCK reportLock=SRWLOCK_INIT;
unsigned writeReports=0;

// An address as EDF+0x.. (or '?'), appended to `out` (`at`: the length so far).
void AppendRva(char* out,std::size_t size,std::size_t& at,const void* p) noexcept {
    const auto a=reinterpret_cast<std::uintptr_t>(p),b=reinterpret_cast<std::uintptr_t>(image);
    const int n=a>=b && a-b<imageBytes ? std::snprintf(out+at,size-at," %zX",static_cast<std::size_t>(a-b))
                                       : std::snprintf(out+at,size-at," ?");
    if(n>0)at=(std::min)(size-1,at+static_cast<std::size_t>(n));
}
// The Cling controller around `place` (its +0x20) when its body pointer (+0x10) is `body`; false when not readable.
bool ReadCling(const float* place,const void* body,unsigned char (&out)[0xC0]) noexcept {
    __try {
        const auto* const c=reinterpret_cast<const unsigned char*>(place)-kClingPlace;
        if(*reinterpret_cast<void* const*>(c+kClingBody)!=body)return false;
        std::memcpy(out,c,sizeof(out));
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool ReadPlace(const float* p,float (&out)[4]) noexcept {
    __try { std::memcpy(out,p,sizeof(out)); return true; } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
const float* F(const unsigned char* c,unsigned off) noexcept { return reinterpret_cast<const float*>(c+off); }

void ReportWrite(unsigned site,void* body,const float* place,const float (&p)[4]) noexcept {
    AcquireSRWLockExclusive(&reportLock);
    const bool take=TakeWriteReport(writeReports);
    ReleaseSRWLockExclusive(&reportLock);
    if(!take)return;
    void* frames[14]{};
    const USHORT n=RtlCaptureStackBackTrace(1,14,frames,nullptr);
    char path[200]{};
    std::size_t at=0;
    for(USHORT i=0;i<n;++i)AppendRva(path,sizeof(path),at,frames[i]);
    Log("NANWRITE body place site=EDF+0x%X thread=%lu body=%p arg=%p place=(%g,%g,%g) path%s",site,GetCurrentThreadId(),body,
        static_cast<const void*>(place),p[0],p[1],p[2],path);
    unsigned char c[0xC0];
    if(!ClingSite(site) || !ReadCling(place,body,c))return;
    // The insect's controller sits at its +0xE00 (InsectBase): obj = controller - 0xE00, for NANWATCH's obj=.
    Log("NANWRITE cling ctrl=%p (insect obj=%p) mode=%u quat30=(%g,%g,%g,%g) quat40=(%g,%g,%g,%g) n50=(%g,%g,%g) n60=(%g,%g,%g) "
        "landed70=%u contact73=%u b71=%u b75=%u v80=(%g,%g,%g) n90=(%g,%g,%g) g=(%g,%g,%g) r=%g+%g",
        static_cast<const void*>(place-kClingPlace/4),static_cast<const void*>(reinterpret_cast<const unsigned char*>(place)-kClingPlace-0xE00),
        *reinterpret_cast<const unsigned*>(c),F(c,0x30)[0],F(c,0x30)[1],F(c,0x30)[2],F(c,0x30)[3],F(c,0x40)[0],F(c,0x40)[1],
        F(c,0x40)[2],F(c,0x40)[3],F(c,0x50)[0],F(c,0x50)[1],F(c,0x50)[2],F(c,0x60)[0],F(c,0x60)[1],F(c,0x60)[2],c[0x70],c[0x73],
        c[0x71],c[0x75],F(c,0x80)[0],F(c,0x80)[1],F(c,0x80)[2],F(c,0x90)[0],F(c,0x90)[1],F(c,0x90)[2],F(c,0xA0)[0],F(c,0xA0)[1],
        F(c,0xA0)[2],F(c,0xB0)[0],F(c,0xB0)[1]);
}
template<unsigned I> void __fastcall CheckedSetPlace(void* body,const float* place) noexcept {
    float p[4];
    if(ReadPlace(place,p) && !Finite3(p))ReportWrite(kBodyPlaceSites[I],body,place,p);
    setPlace(body,place);
}
template<std::size_t... I> constexpr auto MakeHooks(std::index_sequence<I...>) noexcept {
    return std::array<void*,sizeof...(I)>{reinterpret_cast<void*>(&CheckedSetPlace<static_cast<unsigned>(I)>)...};
}
}  // namespace

bool InstallNanWriter() noexcept {
    if(!Cfg().debug)return false;
    const auto* const dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    imageBytes=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew)->OptionalHeader.SizeOfImage;
    setPlace=reinterpret_cast<SetPlace>(image+kSetBodyPlace);
    static const auto hooks=MakeHooks(std::make_index_sequence<kBodyPlaceSiteCount>{});
    unsigned watched=0;
    for(unsigned i=0;i<kBodyPlaceSiteCount;++i) {
        bool changed=false;
        if(edf::RedirectCall(image+kBodyPlaceSites[i],image+kSetBodyPlace,hooks[i],changed))++watched;
        else Log("NANWRITE site EDF+0x%X not watched (no longer reaches 0x11B1A00)",kBodyPlaceSites[i]);
    }
    Log("NANWRITE on: %u/%u sites of the body place write 0x11B1A00 checked for a non-finite place",watched,kBodyPlaceSiteCount);
    return watched!=0;
}
}  // namespace crew::nanwatch
