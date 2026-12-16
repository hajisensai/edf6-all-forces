// A drifting parcel represents a patch of scales, not one projectile per fleck.
#include "insect_effects.h"
#include "config.h"
#include "gpufx/gpufx_blastmodel.h"
#include "edf41classes.h"
#include "heli.h"
#include "jet.h"
#include "objref.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "scene.h"
#include <cmath>
#include <list>
#include <new>

namespace crew::insects {
namespace {
struct Cloud {
    WeakRef owner;
    float p[3],v[3],phase;
    unsigned age=0;
    bool heavy;
};
std::list<Cloud> clouds;
unsigned serial=0;
void Scatter(const Cloud& c,bool landed) noexcept {
    const float radius=(c.heavy ? 2.6f : 1.65f)+.012f*c.age;
    gpufx::ModelPuffEvent e{};
    e.kind=c.heavy ? gpufx::ModelPuff::amber : gpufx::ModelPuff::pollen;
    e.count=landed ? 11 : 3;
    e.spread=radius*(landed ? 1.45f : .77f);
    e.size=radius*(landed ? .87f : .54f);
    for(int i=0;i<3;++i) {
        e.pos[i]=c.p[i];
        e.vel[i]=c.v[i]*(landed ? .15f : .82f);
    }
    if(landed) { e.pos[1]+=1.45f;e.vel[1]=1.8f; }
    gpufx::QueueModelPuff(e);
    e.kind=gpufx::ModelPuff::fleck;
    e.count=landed ? 29 : 17;
    e.size=c.heavy ? .23f : .16f;
    e.spread*=1.3f;
    e.vel[0]+=2.f*std::sin(c.phase+c.age*.14f);
    e.vel[2]+=2.f*std::cos(c.phase+c.age*.14f);
    gpufx::QueueModelPuff(e);
}
}

bool Shed(unsigned char* owner,const float* pos,const float* right,const float* velocity,bool heavy,float phase) noexcept {
    if(clouds.size()+3>144 || !edf41c::Ready())return false;
    const float width=heavy ? 8.f : 4.f;
    for(int side=-1;side<=1;++side) {
        try { clouds.emplace_back(); } catch(const std::bad_alloc&) { return false; }
        auto& c=clouds.back();
        c.owner=ObjRef::Of(owner);
        c.phase=phase+side*1.83f;
        c.heavy=heavy;
        for(int i=0;i<3;++i) {
            c.p[i]=pos[i]+right[i]*width*side;
            c.v[i]=velocity[i]*.16f+right[i]*side*3.f;
        }
        c.p[1]-=heavy ? 4.f : 2.7f;
        c.v[1]=-4.f;
        c.age=serial++%3;
        Scatter(c,false);
    }
    InsectCue(pos,false);
    return true;
}

void Tick() noexcept {
    // This module runs once per simulation tick. Sweep to the next position
    // so the contact follows slopes, roofs and newly streamed terrain.
    for(auto it=clouds.begin();it!=clouds.end();) {
        auto& c=*it;
        if(!Cfg().primer || !Cfg().primerFire || ++c.age>480 || !objref::ExistsHeld(c.owner)) {
            it=clouds.erase(it);
            continue;
        }
        const float angle=c.phase+.047f*c.age;
        c.v[0]+=(2.8f*std::sin(angle)-c.v[0])*.033f;
        c.v[2]+=(2.8f*std::cos(angle)-c.v[2])*.033f;
        c.v[1]+=((c.heavy ? -13.f : -10.f)-c.v[1])*.042f;
        const float next[3]={c.p[0]+c.v[0]/60.f,c.p[1]+c.v[1]/60.f,c.p[2]+c.v[2]/60.f};
        float hit[3];
        if(MapFixedRay(c.p,next,hit)>=0.f) {
            for(int i=0;i<3;++i)c.p[i]=hit[i];
            c.p[1]+=.45f;
            Scatter(c,true);
            const bool applied=IsOnlineAuthority(c.owner.Obj()) &&
                edf41c::QuietBlast(c.owner.Obj(),c.p,c.heavy ? 8.f : 6.f,c.heavy ? 24.f : 15.f);
            if(Cfg().primerTrace)Log("POLLEN landed heavy=%d ticks=%u applied=%d",c.heavy,c.age,applied);
            it=clouds.erase(it);
            continue;
        }
        for(int i=0;i<3;++i)c.p[i]=next[i];
        if(c.age%6==0)Scatter(c,false);
        ++it;
    }
}
void Reset() noexcept { clouds.clear();serial=0; }
} // namespace crew::insects
