// A drifting parcel represents a patch of scales, not one projectile per fleck.
#include "insect_effects.h"
#include "config.h"
#include "vhud.h"
#include "gpufx/gpufx.h"
#include "edf_layout.h"
#include "gpufx/gpufx_blastmodel.h"
#include "edf41classes.h"
#include "heli.h"
#include "jet.h"
#include "objref.h"
#include "online_authority.h"
#include "origin_shift.h"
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
    bool heavy,frenzy;
    unsigned arrival;
};
std::list<Cloud> clouds;

// One moving volume per short burst, independent of render particle count.
// Accumulate the weapon's damage for four ticks, then sweep successive
// touching spheres. The original fire entry has already sent the shot.
struct Flame {
    WeakRef owner;
    const void* weapon;
    float p[3],dir[3],left,speed,damage,travel;
    unsigned age,emitter;
    bool replay;
};
std::list<Flame> flames;
// The room's origin moved (origin_shift.h): the clouds and flames in the air.
OriginShiftHook originShift([](const float* off) noexcept {
    for(Cloud& c:clouds)AddOffset(c.p,off);
    for(Flame& f:flames)AddOffset(f.p,off);
});
void Burn() noexcept {
    for(auto it=flames.begin();it!=flames.end();) {
        auto& f=*it;
        if(!objref::ExistsHeld(f.owner)){it=flames.erase(it);continue;}
        if(++f.age<4){++it;continue;}
        const float radius=std::fmin(3.4f,1.1f+.046f*f.travel);
        const float step=std::fmin(f.left,f.speed);
        float next[3],hit[3];
        for(int i=0;i<3;++i)next[i]=f.p[i]+step*f.dir[i];
        const bool wall=MapFixedRay(f.p,next,hit)>=0.f;
        for(int i=0;i<3;++i)f.p[i]=wall ? hit[i]-.12f*f.dir[i] : next[i];
        f.left-=step;
        f.travel+=step;
        gpufx::ModelPuffEvent e{};
        for(int i=0;i<3;++i) {
            e.pos[i]=f.p[i];
            e.vel[i]=wall ? 0.f : f.dir[i]*step*15.f;
        }
        e.vel[1]+=wall ? 3.f : 1.f;
        e.kind=gpufx::ModelPuff::flame;
        e.spread=.55f*radius;e.size=.8f*radius;e.count=2;
        gpufx::QueueModelPuff(e);
        if(f.age%3==1 || wall) {
            e.kind=gpufx::ModelPuff::fleck;e.size=.11f;e.count=6;
            gpufx::QueueModelPuff(e);
        }
        if(!f.replay && IsOnlineAuthority(f.owner.Obj()))
            edf41c::QuietBlast(f.owner.Obj(),f.p,radius,f.damage*step/(2.f*radius));
        if(wall || f.left<=0.f)it=flames.erase(it);
        else ++it;
    }
}

void Scatter(const Cloud& c,bool landed) noexcept {
    const float radius=(c.heavy ? 2.6f : 1.65f)+.012f*c.age;
    gpufx::ModelPuffEvent e{};
    e.kind=c.frenzy ? gpufx::ModelPuff::crimson : c.heavy ? gpufx::ModelPuff::amber : gpufx::ModelPuff::pollen;
    e.count=landed ? 11 : 3;
    e.spread=radius*(landed ? 1.45f : .77f);
    e.size=radius*(landed ? .87f : .54f);
    for(int i=0;i<3;++i) {
        e.pos[i]=c.p[i];
        e.vel[i]=c.v[i]*(landed ? .15f : .82f);
    }
    if(landed) { e.pos[1]+=1.45f;e.vel[1]=1.8f; }
    gpufx::QueueModelPuff(e);
    e.kind=c.frenzy ? gpufx::ModelPuff::crimson : gpufx::ModelPuff::fleck;
    e.count=landed ? 14 : 5;
    e.size=c.heavy ? .23f : .16f;
    e.spread*=1.3f;
    e.vel[0]+=2.f*std::sin(c.phase+c.age*.14f);
    e.vel[2]+=2.f*std::cos(c.phase+c.age*.14f);
    gpufx::QueueModelPuff(e);
}
}

void Glimmer(const float* pos,const float* basis,float beat,float progress,bool frenzy) noexcept {
    // A sweep of reflected light from the hinge to the leading edge.
    const float span=2.f+(frenzy ? 26.f : 15.f)*progress;
    for(int sign=-1;sign<=1;sign+=2) {
        gpufx::ModelPuffEvent e{};
        for(int i=0;i<3;++i) {
            const float outward=static_cast<float>(sign)*basis[i]*std::cos(beat)+basis[i+4]*std::sin(beat);
            e.pos[i]=pos[i]+outward*span+basis[i+8]*(1.7f+span*.45f);
            e.vel[i]=outward*2.4f-basis[i+8]*1.3f;
        }
        e.kind=frenzy ? gpufx::ModelPuff::crimson : gpufx::ModelPuff::mist;
        e.ornament=!frenzy;
        e.count=2;e.spread=1.25f;e.size=1.8f;
        gpufx::QueueModelPuff(e);
        if(frenzy)continue;
        for(int i=0;i<3;++i)e.pos[i]=pos[i]+basis[i]*sign*1.1f-basis[i+8]*(1.f+6.f*progress);
        e.count=2;e.spread=.58f;e.size=1.35f;e.secondary=true;
        gpufx::QueueModelPuff(e);
    }
}

void Unfurl(const float* pos,const float* basis) noexcept {
    // One purely visual fan on opening. No contact volume or damage.
    for(int i=-5;i<=5;++i) {
        gpufx::ModelPuffEvent e{};
        for(int k=0;k<3;++k) {
            e.pos[k]=pos[k]+basis[k]*static_cast<float>(i)*1.75f;
            e.vel[k]=basis[k]*static_cast<float>(i)*3.2f+basis[k+4]*5.f;
        }
        e.spread=1.55f;e.size=2.6f;e.count=3;e.kind=gpufx::ModelPuff::crimson;
        gpufx::QueueModelPuff(e);
        e.size=.19f;e.count=14;e.kind=gpufx::ModelPuff::fleck;e.ornament=true;
        gpufx::QueueModelPuff(e);
    }
}

bool Shed(unsigned char* owner,const float* pos,const float* right,const float* target,bool heavy,bool frenzy,float phase) noexcept {
    if(clouds.size()>=256 || !edf41c::Ready())return false;
    try { clouds.emplace_back(); } catch(const std::bad_alloc&) { return false; }
    auto& c=clouds.back();
    c.owner=ObjRef::Of(owner);
    c.phase=phase;
    c.heavy=heavy;c.frenzy=frenzy;
    const float side=std::sin(phase)>=0.f ? 1.f : -1.f;
    const float width=frenzy ? 14.f : heavy ? 8.f : 5.f;
    float distance2=0.f;
    for(int i=0;i<3;++i) {
        c.p[i]=pos[i]+right[i]*width*side;
        c.v[i]=target[i]-c.p[i]+right[i]*3.f*std::sin(2.f*phase);
        distance2+=c.v[i]*c.v[i];
    }
    c.arrival=static_cast<unsigned>(std::fmax(18.f,std::sqrt(distance2)*(frenzy ? .84f : 1.16f)));
    for(float& speed:c.v)speed*=60.f/static_cast<float>(c.arrival);
    Scatter(c,false);
    if(!frenzy)InsectCue(pos,false);
    return true;
}

bool FlameShot(unsigned char* weapon,unsigned muzzle,bool replay,const float* modifiers) noexcept {
    if(!Cfg().enabled || !weapon || !IsFlameRound(weapon) || !gpufx::StrikeLayersEnabled() || !edf41c::QuietBlastsReady())return false;
    // Use the same muzzle basis as gpufx::ShotBegin, after first-person aim.
    const auto owner=At<unsigned char*>(weapon,0x120);
    if(!owner || At<int>(owner,kTeam)==1)return false;
    const auto list=At<const unsigned char*>(weapon,0x1D0);
    const auto count=At<std::uint64_t>(weapon,0x1E0);
    if(!list || !count || count>64)return false;
    const auto m=list+(muzzle%count)*0xF0;
    // A special shot can substitute a different projectile factory.
    if(modifiers && At<const void*>(modifiers,0x10))return false;
    const float damage=At<float>(weapon,0x89C)*(modifiers ? modifiers[0] : 1.f);
    const float speed=At<float>(weapon,0x894);
    const float reach=speed*static_cast<float>(At<int>(weapon,0x898))*(modifiers ? modifiers[1] : 1.f);
    if(!(std::isfinite(damage) && damage>0.f && speed>0.f && reach>0.f && reach<1000.f))return false;
    const auto ref=ObjRef::Of(owner);
    if(!ref || !objref::ExistsHeld(ref))return false;
    const auto dir=reinterpret_cast<const float*>(m+0x70);
    const float norm=dir[0]*dir[0]+dir[1]*dir[1]+dir[2]*dir[2];
    if(!(norm>.98f && norm<1.02f))return false;
    for(auto& f:flames) {
        if(f.age>=4 || f.emitter!=muzzle%count || f.weapon!=weapon || f.owner.ctrl!=ref.ctrl || f.replay!=replay)continue;
        if(f.dir[0]*dir[0]+f.dir[1]*dir[1]+f.dir[2]*dir[2]<.99f)continue;
        f.damage+=damage;
        return true;
    }
    if(flames.size()>=256)return false;
    try { flames.emplace_back(); } catch(const std::bad_alloc&) { return false; }
    auto& f=flames.back();
    f.emitter=static_cast<unsigned>(muzzle%count);
    f.weapon=weapon;f.owner=ref;f.damage=damage;f.replay=replay;
    f.speed=std::fmin(2.f,std::fmax(.6f,speed));f.left=reach;
    for(int i=0;i<3;++i) {
        f.p[i]=At<float>(m,0x80+4*i);
        f.dir[i]=dir[i];
    }
    return true;
}

void Tick() noexcept {
    if(Cfg().enabled)Burn();else flames.clear();
    // This module runs once per simulation tick. Sweep to the next position
    // so the contact follows slopes, roofs and newly streamed terrain.
    for(auto it=clouds.begin();it!=clouds.end();) {
        auto& c=*it;
        if(!Cfg().primer || !Cfg().primerFire || ++c.age>480 || !objref::ExistsHeld(c.owner)) {
            it=clouds.erase(it);
            continue;
        }
        const float next[3]={c.p[0]+c.v[0]/60.f,c.p[1]+c.v[1]/60.f,c.p[2]+c.v[2]/60.f};
        float hit[3];
        const bool blocked=MapFixedRay(c.p,next,hit)>=0.f;
        if(blocked || c.age>=c.arrival) {
            for(int i=0;i<3;++i)c.p[i]=blocked ? hit[i] : next[i];
            Scatter(c,true);
            const bool applied=IsOnlineAuthority(c.owner.Obj()) &&
                edf41c::QuietBlast(c.owner.Obj(),c.p,c.heavy ? 8.f : 6.f,c.frenzy ? 6.f : c.heavy ? 24.f : 15.f);
            if(Cfg().primerTrace)Log("POLLEN landed heavy=%d ticks=%u applied=%d",c.heavy,c.age,applied);
            it=clouds.erase(it);
            continue;
        }
        for(int i=0;i<3;++i)c.p[i]=next[i];
        if(c.age%(c.frenzy ? 3 : 5)==0)Scatter(c,false);
        ++it;
    }
}
void Reset() noexcept { flames.clear();clouds.clear(); }
} // namespace crew::insects
