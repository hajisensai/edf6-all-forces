// The Vehicler's hover hulls (zw_hover.h; the pure part zw_hover_logic.h).
#include "zw_hover.h"
#include "zw_hover_logic.h"
#include "zw_vehicle_catalog.h"
#include "zw_vehicle_dispatch.h"
#include "edf_layout.h"
#include "edf/seat.h"
#include "memory.h"
#include "objref.h"
#include "online_authority.h"
#include "plugin_log.h"
#include <cmath>
#include <cstdint>

namespace crew {
namespace {
constexpr int kHullsMost=16;
// A 506's flight block (docs/aircraft-re.md 2; zw_hover_logic.h): read by the slot 57 0x6519A0 every frame.
constexpr std::size_t kLift=0x1610,kVertDamp=0x1618,kMass=0x161C,kGround=0x163C,kTilt=0x1640,kRotorUp=0x1BCC,kRotorDown=0x1BD0;
// A CarBase / TankBase hull's chassis body (physics.cpp: car_base_body_name, 0x663A70) and Havok's velocity calls
// (docs/aircraft-re.md: GetLinearVelocity 0x11B1300 returns the body's vector, SetLinearVelocity 0x11B18F0).
constexpr std::size_t kChassisBody=0x1698;
constexpr unsigned kGetLinVel=0x11B1300,kSetLinVel=0x11B18F0;
using GetVecFn=const float*(*)(void*);
using SetVecFn=std::uintptr_t(*)(void*,const float*);

bool IsHull(const unsigned char* v,const ZwVehicleSpec* s) noexcept {
    return s && Readable(v,8) && At<const void*>(v,0)==image+s->vtable;
}

// ---- V9: the saucer's flight, once a hull ----
// A hull is taken once its flight block holds a heli's values (its setup may come after the dispatch recorded it: until
// then each frame looks again, said once a mission).
WeakRef saucers[kHullsMost]{};
bool saucerWaitLogged=false;

void Saucer(unsigned char* v) noexcept {
    for(auto& w:saucers)if(w && w.Is(v))return;
    WeakRef* slot=nullptr;
    for(auto& w:saucers)if(!w || !objref::Exists(w)){slot=&w;break;}
    if(!slot)return;
    __try {
        if(!Readable(v+kLift,0x34,true) || !Readable(v+kRotorUp,8,true)){Log("ZW hover: VZ-9 %p: its flight block unreadable, left stock",static_cast<void*>(v));*slot=ObjRef::Of(v);return;}
        zwhover::Flight own;
        own.tilt=At<float>(v,kTilt);own.vertDamp=At<float>(v,kVertDamp);own.lift=At<float>(v,kLift);own.mass=At<float>(v,kMass);
        own.ground=At<float>(v,kGround);own.rotorUp=At<float>(v,kRotorUp);own.rotorDown=At<float>(v,kRotorDown);
        if(!zwhover::Sane(own)) {
            if(!saucerWaitLogged)Log("ZW hover: VZ-9 %p: its flight block is not a heli's yet (lift %.3f, mass %.3f, damping %.3f), waiting",
                                     static_cast<void*>(v),own.lift,own.mass,own.vertDamp);
            saucerWaitLogged=true;
            return;
        }
        *slot=ObjRef::Of(v);
        const zwhover::Flight f=zwhover::Saucer(own);
        Put<float>(v,kTilt,f.tilt);Put<float>(v,kVertDamp,f.vertDamp);Put<float>(v,kLift,f.lift);Put<float>(v,kMass,f.mass);
        Put<float>(v,kGround,f.ground);Put<float>(v,kRotorUp,f.rotorUp);Put<float>(v,kRotorDown,f.rotorDown);
        Log("ZW hover: VZ-9 %p flies as a saucer: tilt %.1f -> %.1f deg, climb %.1f -> %.1f, damping %.2f -> %.2f, rotor rate %.4f -> %.4f",
            static_cast<void*>(v),own.tilt*57.29578f,f.tilt*57.29578f,zwhover::TopClimb(own),zwhover::TopClimb(f),own.vertDamp,
            f.vertDamp,own.rotorUp,f.rotorUp);
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("ZW hover: VZ-9 %p: its flight block faulted",static_cast<void*>(v));}
}

// ---- V5: the hovercraft's slide ----
struct SkimRec { WeakRef hull{}; zwhover::Skim skim{}; };
SkimRec skims[kHullsMost]{};
bool skimLogged=false;

SkimRec* SkimFor(unsigned char* v) noexcept {
    for(auto& r:skims)if(r.hull && r.hull.Is(v))return &r;
    for(auto& r:skims)if(!r.hull || !objref::Exists(r.hull)){r=SkimRec{};r.hull=ObjRef::Of(v);return &r;}
    return nullptr;
}

void Skim(unsigned char* v) noexcept {
    if(v[kDead] || !edf::SeatCount(v))return;
    SkimRec* r=SkimFor(v);
    if(!r)return;
    // A player of this machine at the wheel, and this machine runs the hull (online: the driver's).
    if(edf::SeatRider(image,edf::SeatAt(v,0))!=edf::Rider::player || !OnlineRunsHere(v)){r->skim=zwhover::Skim{};return;}
    void* const body=At<void*>(v,kChassisBody);
    if(!body)return;
    const float* const now=reinterpret_cast<GetVecFn>(image+kGetLinVel)(body);
    if(!now || !Readable(now,16))return;
    // The hull's horizontal right (its matrix row 0, the vertical part taken out).
    const float* const right=reinterpret_cast<const float*>(v+kMatrix);
    float rx=right[0],rz=right[2];
    const float rl=std::sqrt(rx*rx+rz*rz);
    if(!(rl>0.2f))return;   // on its side: no slide
    rx/=rl;rz/=rl;
    alignas(16) float vel[4]={now[0],now[1],now[2],now[3]};
    if(!std::isfinite(vel[0]) || !std::isfinite(vel[2]))return;
    const float lateral=vel[0]*rx+vel[2]*rz;
    const float speed=std::sqrt(vel[0]*vel[0]+vel[2]*vel[2]);
    const float want=zwhover::SkimStep(r->skim,lateral,speed);
    const float add=want-lateral;
    if(std::fabs(add)<1e-4f)return;
    vel[0]+=rx*add;vel[2]+=rz*add;
    reinterpret_cast<SetVecFn>(image+kSetLinVel)(body,vel);
    if(!skimLogged){skimLogged=true;Log("ZW hover: Object 760 %p skims (slide %.1f m/s at %.1f m/s)",static_cast<void*>(v),want,speed);}
}
}  // namespace

void ZwHoverTick() noexcept {
    unsigned char* hulls[kHullsMost]{};int kinds[kHullsMost]{};
    const int n=ZwMadeHulls(hulls,kinds,kHullsMost);
    for(int i=0;i<n;++i) {
        const ZwVehicleSpec* s=ZwVehicleInfo(kinds[i]);
        if(!s || (s->behavior!=ZwBehavior::saucer && s->behavior!=ZwBehavior::skim))continue;
        __try {
            if(!IsHull(hulls[i],s))continue;
            if(s->behavior==ZwBehavior::saucer)Saucer(hulls[i]);
            else Skim(hulls[i]);
        } __except(EXCEPTION_EXECUTE_HANDLER){}
    }
}

void ResetZwHover() noexcept {
    for(auto& w:saucers)w=WeakRef{};
    saucerWaitLogged=false;
    for(auto& r:skims)r=SkimRec{};
    skimLogged=false;
}
}  // namespace crew
