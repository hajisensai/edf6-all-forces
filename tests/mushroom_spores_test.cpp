#include "mushroom_spore_flight.h"
#include <cstdio>
#include <cstdlib>

using namespace crew::mushroom;

static void Require(bool ok,const char* what) {
    if(!ok) { std::fprintf(stderr,"spore test failed: %s\n",what);std::exit(1); }
}

int main() {
    const float left[3]={-4.0f,5.5f,0.0f},right[3]={4.0f,5.5f,0.0f};
    const float target[3]={0.0f,1.5f,55.0f},side[3]={1.0f,0.0f,0.0f};
    auto floorRay=[](const float* from,const float* to,float* hit) {
        if(from[1]<0.0f || to[1]>0.0f || to[1]>=from[1])return -1.0f;
        const float t=from[1]/(from[1]-to[1]);
        for(int i=0;i<3;++i)hit[i]=from[i]+(to[i]-from[i])*t;
        return crew::vec::Dist(from,hit);
    };
    auto floor=[](const float*) { return true; };
    const float dodged[3]={80.0f,1.5f,55.0f};
    int closeBursts=0;
    for(int i=0;i<kSporesPerFan;++i) {
        auto a=LaunchSpore(left,target,side,true,i),b=LaunchSpore(right,target,side,false,i);
        Require(std::abs(a.velocity[0]+b.velocity[0])<1e-5f,"mirrored spread");
        if(i)Require(a.velocity[0]!=LaunchSpore(left,target,side,true,i-1).velocity[0],"four separate trajectories");
        for(int step=0;step<210 && a.flying;++step) {
            const auto event=AdvanceSpore(a,target,floorRay,floor);
            if(event==SporeStep::proximity) {
                Require(crew::vec::Dist(a.pos,target)<=kSporeFuse+0.0001f,"burst at fuse entry");
                ++closeBursts;
            }
        }
        int bounces=0,afterBounce=0;
        float landing[3]{};
        while(b.flying) {
            const auto event=AdvanceSpore(b,dodged,floorRay,floor);
            Require(event!=SporeStep::proximity,"a target that dodged does not trigger the fuse");
            if(bounces)++afterBounce;
            if(event==SporeStep::bounce) { std::memcpy(landing,b.pos,sizeof(landing));++bounces; }
        }
        Require(bounces==1 && afterBounce>0 && afterBounce<=32,"one short ground bounce");
        Require(crew::vec::Flat(landing,b.pos)<8.0f,"bounce stays local");
    }
    Require(closeBursts>0,"salvo reaches a standing target");
    SporeFlight shortShot;
    shortShot.velocity[2]=4.0f;
    const float behindWall[3]={0,0,3.6f};
    auto wall=[](const float*,const float*,float* hit) { hit[0]=hit[1]=0;hit[2]=0.4f;return 0.4f; };
    auto noFloor=[](const float*) { return false; };
    Require(AdvanceSpore(shortShot,behindWall,wall,noFloor)==SporeStep::impact,"first obstacle precedes proximity");
    std::puts("mushroom spores: mirrored four-lane fans, moving target, ordered collision and one bounce passed");
}
