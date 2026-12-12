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
    if(failures){std::printf("%d failure(s)\n",failures);return 1;}
    std::printf("aircraft_obstacle: ok\n");
    return 0;
}
