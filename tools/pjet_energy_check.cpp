// The player's fixed wings' speed offline, as the real aircraft each flies as (src/aero.h Along, the very step
// playerjet.cpp Air takes; 2026-11-30, the user: 「根据机体具体的速度和重量来」「不同机体的阻力之类的都不同」「全按真实数据」).
// Per airframe it prints its mass, stall and corner speeds, the level speed on military power (the lever let go) and
// on the afterburner, what sustained 3 / 5 g turns and its hardest settle on, and the seconds from military to 95% of
// its top; and checks them against the prototypes' public figures (sea level):
//   F-16C ~M1.2 (1400-1500 km/h) on the burner, F-15C likewise, F/A-18C ~1300, A-10C ~706 (720-780 here), B-52H at its
//   Vne 722, C-130H 520-600, XQ-58A ~M0.75-0.85;
// the burner holding a hard turn better than military power; and the catch's corner lever (aero::LeverFor) holding it.
//
//   cmake --build build --target pjet_energy_check && build\pjet_energy_check.exe
#include "aero.h"
#include <cmath>
#include <cstdio>

namespace {
using namespace crew;
int failures=0;
void Check(bool ok,const char* type,const char* what) {
    if(!ok){std::printf("FAIL  %s: %s\n",type,what);++failures;}
}
constexpr float kDt=1.0f/60.0f,kKmh=3.6f;

// Level, pulling `g` (at most what the wing gives), the lever at `lever`, for `secs`, from `v`; never past its Vne.
float Settle(const aero::Airframe& a,float lever,float g,float v,float secs=400.0f) {
    const float corner=aero::Corner(a);
    for(int i=0;i<static_cast<int>(secs/kDt);++i) {
        const float wing=v<corner ? (v/corner)*(v/corner) : 1.0f,n=std::fmin(g,a.gLimit*wing);
        v+=aero::Along(a,v,lever,n,1.0f,0.0f,false,0.0f)*kDt;
        v=v<25.0f ? 25.0f : v>a.vne ? a.vne : v;
    }
    return v;
}
float SecondsTo(const aero::Airframe& a,float from,float to) {
    float v=from;
    for(int i=0;i<60*180;++i){if(v>=to)return static_cast<float>(i)*kDt;v+=aero::Along(a,v,1.0f,1.0f,1.0f,0.0f,false,0.0f)*kDt;}
    return 180.0f;
}

void Airframe(const aero::Airframe& a,float abLo,float abHi) {
    const float mil=Settle(a,aero::kLever,1.0f,aero::Stall(a)*1.5f),top=Settle(a,1.0f,1.0f,aero::Stall(a)*1.5f);
    const float mil3=Settle(a,aero::kLever,3.0f,mil),mil5=Settle(a,aero::kLever,5.0f,mil);
    const float milX=Settle(a,aero::kLever,a.gLimit,mil),abX=Settle(a,1.0f,a.gLimit,top);
    const float boost=SecondsTo(a,mil,0.95f*top);
    std::printf("%-8s %6.0f %4.0f %4.0f | %5.0f %5.0f | %5.0f %5.0f %5.0f %5.0f | %5.1f\n",a.type,a.mass,aero::Stall(a)*kKmh,
                aero::Corner(a)*kKmh,mil*kKmh,top*kKmh,mil3*kKmh,mil5*kKmh,milX*kKmh,abX*kKmh,boost);
    Check(top*kKmh>=abLo && top*kKmh<=abHi,a.type,"its top speed is its prototype's");
    Check(std::fabs(mil-aero::Level(a,aero::kLever))<0.02f*mil && std::fabs(top-aero::Level(a,1.0f))<0.02f*top,a.type,
          "aero::Level is where it settles");
    Check(milX<=mil,a.type,"its hardest turn costs speed on military power");
    Check(abX>=milX,a.type,"the burner holds a hard turn at least as well");
    const float corner=aero::Corner(a);
    if(corner<a.vne)
        Check(std::fabs(Settle(a,aero::LeverFor(a,corner),1.0f,corner)-corner)<0.05f*corner,a.type,"LeverFor holds the corner speed");
}
}

int main() {
    std::printf("km/h       mass  stall corner | mil    AB  | mil3  mil5  milX  ABX  | boost s\n");
    Airframe(aero::kF16,1400.0f,1500.0f);
    Airframe(aero::kF15,1380.0f,1500.0f);
    Airframe(aero::kFA18,1200.0f,1370.0f);
    Airframe(aero::kA10,700.0f,790.0f);
    Airframe(aero::kB52,715.0f,725.0f);   // its Vne
    Airframe(aero::kC130,520.0f,600.0f);
    Airframe(aero::kAC130,500.0f,580.0f);
    Airframe(aero::kXQ58,800.0f,1050.0f);
    std::printf(failures ? "%d FAILED\n" : "all ok\n",failures);
    return failures ? 1 : 0;
}
