// The player's fixed wings' speed offline (src/pjet_handling.h Accelerate / ThrustShare, the very step playerjet.cpp Air
// takes): War Thunder's engine and drag (2026-11-30, the user: 「固定翼飞的那么慢」「抄一下战雷的速度之类的，还有阻力什么的」).
// Per kind it prints the level speed with the lever let go (military power) and open (afterburner), what a sustained
// 3 / 5 g turn settles on at each, and the seconds from the let-go cruise to 95% of top; and checks:
//  - let go, every jet holds at least its NPC's cruise less a little (the player's wingmen no longer outrun it);
//  - open, it levels at its top; let go, a 3 g turn keeps most of its cruise (the old lever-as-a-speed sank it to ~120);
//  - a max-g turn still bleeds (energy matters), the burner holds more of it than military power;
//  - the catch autopilot's corner lever (playerjet.cpp AutoFly) holds the corner speed;
//  - ThrustShare / LeverFor are each other's inverse.
//
//   cmake --build build --target pjet_energy_check && build\pjet_energy_check.exe
#include "playerjet_kinds.h"
#include "pjet_handling.h"
#include <cmath>
#include <cstdio>

namespace {
using namespace crew;
int failures=0;
void Check(bool ok,const char* kind,const char* what) {
    if(!ok){std::printf("FAIL  %s: %s\n",kind,what);++failures;}
}
constexpr float kDt=1.0f/60.0f,kStallFloor=25.0f,kBodyTop=340.0f;
struct K { const char* name; float minAir,top,thrust,brake,maxG,corner; };

// Level, pulling `g` (at most what the wing gives), the lever at `lever`, for `secs`, from `v`.
float Settle(const K& k,float lever,float g,float v,float secs=90.0f) {
    for(int i=0;i<static_cast<int>(secs/kDt);++i) {
        const float wing=v<k.corner ? (v/k.corner)*(v/k.corner) : 1.0f,n=std::fmin(g,k.maxG*wing);
        v=handling::Accelerate(v,lever,k.minAir,k.top,k.thrust,k.brake,k.corner,n,1.0f,0.0f,false,0.0f,kDt);
        v=v<kStallFloor ? kStallFloor : v>kBodyTop ? kBodyTop : v;
    }
    return v;
}
float SecondsTo(const K& k,float lever,float from,float to) {
    float v=from;
    for(int i=0;i<60*120;++i){if(v>=to)return static_cast<float>(i)*kDt;
        v=handling::Accelerate(v,lever,k.minAir,k.top,k.thrust,k.brake,k.corner,1.0f,1.0f,0.0f,false,0.0f,kDt);}
    return 120.0f;
}

void Kind(const K& k,float npcCruise) {
    const float mil=handling::kCruiseThrottle;
    const float cruise=Settle(k,mil,1.0f,k.top*0.5f),top=Settle(k,1.0f,1.0f,k.top*0.5f);
    const float mil3=Settle(k,mil,3.0f,cruise),mil5=Settle(k,mil,5.0f,cruise),ab3=Settle(k,1.0f,3.0f,top),ab5=Settle(k,1.0f,5.0f,top);
    const float milMax=Settle(k,mil,k.maxG,cruise),abMax=Settle(k,1.0f,k.maxG,top);
    const float boost=SecondsTo(k,1.0f,cruise,0.95f*k.top);
    std::printf("%-14s %4.0f %4.0f | %4.0f %4.0f %4.0f %4.0f | %4.0f %4.0f | %5.1f | %4.0f\n",k.name,cruise*3.6f,top*3.6f,mil3*3.6f,mil5*3.6f,
                ab3*3.6f,ab5*3.6f,milMax*3.6f,abMax*3.6f,boost,npcCruise*3.6f);
    Check(std::fabs(cruise-handling::Cruise(k.minAir,k.top))<0.04f*cruise,k.name,"let go, it levels at Cruise()");
    Check(std::fabs(top-k.top)<0.03f*k.top,k.name,"open, it levels at its top");
    if(npcCruise>0.0f)Check(cruise>=0.95f*npcCruise,k.name,"let go, at least its NPC's cruise");
    if(k.maxG>=3.0f)Check(mil3>=0.8f*cruise,k.name,"a 3 g turn let go keeps 80% of its cruise");
    Check(milMax<0.97f*cruise,k.name,"its hardest turn still bleeds at military power");
    Check(abMax>milMax,k.name,"the burner holds more of a hard turn");
    Check(boost<30.0f,k.name,"cruise to 95% of top inside 30 s");
    const float lever=handling::LeverFor((k.corner/k.top)*(k.corner/k.top)+handling::kInduced/k.thrust,k.minAir,k.top);
    const float atCorner=Settle(k,lever,1.0f,k.corner);
    Check(k.corner<=k.minAir || std::fabs(atCorner-k.corner)<0.05f*k.corner,k.name,"the catch's corner lever holds the corner speed");
    for(float t=0.0f;t<=1.0f;t+=0.05f)
        Check(std::fabs(handling::LeverFor(handling::ThrustShare(t,k.minAir,k.top),k.minAir,k.top)-t)<1e-3f,k.name,"LeverFor inverts ThrustShare");
}
}

int main() {
    std::printf("km/h           mil   AB  | mil3 mil5  AB3  AB5 | milX  ABX | boost | NPC cruise\n");
    Kind(K{"fighter*",65.0f,260.0f,16.0f,32.0f,6.0f,150.0f},210.0f);   // playerjet.cpp kKinds[0]; jet_internal.h fighter
    Kind(K{"strike*",60.0f,240.0f,11.0f,26.0f,5.0f,140.0f},190.0f);    // kKinds[1]; strike
    for(const auto& b:pjet::kBoardable) {
        if(b.frame!=pjet::Airframe::wing)continue;
        const auto& p=b.perf;
        // The NPC's cruise: its attack less 25 (playerjet_kinds.h top = attack + kTopOver; the rows cruise 25 under attack).
        Kind(K{p.name,p.minAir,p.top,p.thrust,p.brake,p.maxG,p.corner},p.top-50.0f);
    }
    std::printf(failures ? "%d FAILED\n" : "all ok\n",failures);
    return failures ? 1 : 0;
}
