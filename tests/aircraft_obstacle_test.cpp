// A giant among the objects an aircraft's obstacle ray meets, by the met body's own world box (src/aircraft_obstacle_logic.h;
// the decision board, 2026-11-30: not by how far the hit lies from the object's root).
#include "../src/aircraft_obstacle_logic.h"
#include <cmath>
#include <cstdio>

namespace {
int failures=0;
void Check(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}
}  // namespace

int main() {
    using crew::obstacle::BigBox;
    const float ant[6]={-2,0,-3,2,2,3};                    // a giant ant: 4 x 2 x 6 m
    const float leg[6]={-3,0,-3,3,40,3};                   // an Erginus's leg: 40 m tall, 6 m thick
    const float hull[6]={-150,500,-150,150,540,150};       // a mothership's hull
    const float frog[6]={-7,0,-6.5f,7,9,6.5f};             // 14 m long
    Check(!BigBox(ant),"an ant is not a giant");
    Check(BigBox(leg),"a tall leg is, by its height alone");
    Check(BigBox(hull),"a hull is");
    Check(BigBox(frog),"a 14 m frog is");
    // A small body far from its object's root (the old guess's false giant: a soldier's arm 12 m off its vehicle's root)
    // is not: only the body's own size counts.
    const float arm[6]={30,10,30,31,11,32};
    Check(!BigBox(arm),"a small body far from its root is not a giant");
    const float edge[6]={0,0,0,12,1,1},under[6]={0,0,0,11.9f,1,1};
    Check(BigBox(edge) && !BigBox(under),"kBigBody is the line");
    const float bad[6]={1,0,0,0,1,1},nan[6]={0,0,0,std::nanf(""),20,1};
    Check(!BigBox(bad) && !BigBox(nan),"an inside-out or unmeasured box is not");
    float hit[3]={2,3,4};
    const auto ray=[](float* point,std::uint32_t* id){*id=17;point[0]=8;return 8.f;};
    const auto moving=[](std::uint32_t id){return id==17;};
    Check(crew::obstacle::NearestHull(2.f,hit,ray,moving)==2.f && hit[0]==2,"nearer object wins");
    Check(crew::obstacle::NearestHull(-1.f,hit,ray,[](std::uint32_t){return false;})<0.f,"fixed roof stays map geometry");
    Check(crew::obstacle::NearestHull(10.f,hit,ray,moving)==8.f && hit[0]==8,"moving map body wins at flight height");
    using crew::obstacle::Blocked;
    using crew::obstacle::Exit;
    crew::obstacle::Escape escape{};
    const float east[]={1.f,0.f,0.f},south[]={0.f,0.f,-1.f};
    int probes=0;
    const auto exits=[&](const float* dir,float& movingHit) {
        ++probes;movingHit=dir[0]>0.2f ? 4.0f : -1.f;
        return movingHit>=0 ? movingHit : 180.f;
    };
    Check(!Blocked(escape,east,100,exits) && !probes,"single block retains the original slide");
    Check(Blocked(escape,south,500,exits) && probes==8 && escape.direction[0]<0 && escape.direction[1]>0,
          "conflicting normals at a hull choose a clear path away");
    Check(Blocked(escape,east,1100,exits) && probes==8,"keep the chosen course without probing every contact");
    Check(!Blocked(escape,east,3500,exits),"an expired escape cannot be reused");
    Check(!Blocked(escape,south,3700,[](const float* d,float&){return 180.f+d[0];}),"no moving hull");
    const auto open=[](const float* d,float&){return 180.f+d[0];};
    Check(Blocked(escape,south,3950,open,true),"a third actual stall can recover from inside an obstacle");
    escape={};
    Check(!Blocked(escape,east,4000,exits) &&
          !Blocked(escape,east,4300,[](const float* p,float& d){d=1+p[0];return d;}),"no open exit");
    escape={};
    const float first[]={0,320,0},nearby[]={10,325,20},far[]={100,320,20},higher[]={10,400,20};
    Blocked(escape,east,100,exits);
    Check(Blocked(escape,south,500,exits,false,Exit::climb,first),"remember the start of a climb");
    using crew::obstacle::TryLower;
    Check(!TryLower(escape,nearby,1500) && !TryLower(escape,far,3600) && !TryLower(escape,higher,3600) &&
          !TryLower(escape,nearby,8100) && TryLower(escape,nearby,3600),"lower only after a failed climb here");
    using crew::obstacle::Route;
    using crew::obstacle::Active;
    Check(Route(escape,nearby,3600,119.f,true,true)==Exit::climb &&
          Route(escape,nearby,3600,-1e9f,true,true)==Exit::climb &&
          Route(escape,nearby,3600,140.f,true,false)==Exit::climb &&
          Route(escape,nearby,3600,140.f,false,true)==Exit::climb &&
          Route(escape,nearby,3600,140.f,true,true)==Exit::shallow &&
          Route(escape,nearby,3600,180.f,true,true)==Exit::lower,"only stalled drones with enough floor clearance");
    auto fallback=escape;
    auto risingOnly=[](const float* p,float& hull) {
        hull=p[0]>.2f ? 5.f : -1.f;
        return hull>0 ? hull : p[1]<0 ? 179.f : 180.f;
    };
    Blocked(fallback,east,3200,risingOnly,true,Exit::shallow,nearby);
    Check(Blocked(fallback,south,3600,risingOnly,true,Exit::shallow,nearby) && !fallback.shallow &&
          fallback.direction[1]>0,"a blocked shallow route falls back to the normal climb");
    auto low=escape;
    Blocked(low,east,3200,exits,true,Exit::shallow,nearby);
    Check(Blocked(low,south,3600,exits,true,Exit::shallow,nearby) && low.shallow &&
          std::fabs(low.direction[1]+.15f)<1e-6f && !TryLower(low,nearby,6400),"no consecutive shallow descents");
    auto longRun=low;
    const float dropped[]={10,298,20},beyond[]={190,325,20};
    Check(Active(low,nearby,3800) && !Active(low,dropped,3900) && !Active(low,nearby,4000) &&
          !Active(longRun,beyond,3800),"shallow steering ends at vertical or distance limit");
    Blocked(escape,east,3200,exits,true,Exit::lower,nearby);
    Check(Blocked(escape,south,3600,exits,true,Exit::lower,nearby) && escape.direction[1]<0,
          "clear shallow exit from under a roof");
    Check(!TryLower(escape,nearby,6400),"do not chain descent manoeuvres");
    escape={};
    auto blockedBelow=[](const float* p,float& d){d=4+p[0];return p[0]>0 ? 100.f : d;};
    Blocked(escape,east,100,blockedBelow,true,Exit::lower,first);
    Check(!Blocked(escape,south,500,blockedBelow,true,Exit::lower,first),"require the full descending probe to be clear");
    if(failures){std::printf("%d failure(s)\n",failures);return 1;}
    std::printf("aircraft_obstacle: ok\n");
    return 0;
}
