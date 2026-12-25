// GPU particle effects: the moving bodies' air (gpufx_air.h). Game thread.
#include "gpufx_air.h"
#include "edf/step_objects.h"
#include "../edf_layout.h"
#include "../gravity.h"
#include "../heli.h"
#include "../layout.h"
#include "../plugin_body.h"
#include "../terrain_destruct.h"
#include "gpufx_jetwash.h"
#include "../memory.h"
#include "../origin_shift.h"
#include "../scene.h"
#include "../team_walk.h"
#include "edf/step_objects.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace crew::gpufx::air {
namespace {

// The classes (MSVC RTTI type descriptors, docs/re/gravity-re.md §1; the same as gravity.cpp's) and their sizes.
constexpr std::uint32_t kTdInsect=0x202A270,kTdHumanoid=0x203B5B0,kTdMonster=0x203E308,
                        kTdWalkingEnemy=0x202A678,kTdVehicle=0x2006480;
// The cling controller's sphere radius (gravity.cpp kClingRadius at the controller: +0xE00 an insect, +0x1160 a
// walking enemy), a CarBase's mass (gravity.cpp kCarMass).
constexpr std::size_t kInsectCling=0xE00,kWalkerCling=0x1160,kClingRadius=0xB0,kCarMass=0x1710;
// The team manager's every-team walk (docs/re/team-manager-re.md 3; commander.cpp WalkTeams): every object a side holds,
// whatever it is (this machine's and the remote players, their NPCs, every vehicle and aircraft, a support's, the
// enemies lockable or not; team 5, the unmanned vehicles, too). The visitor is {vtable {dtor, Visit(visitor, object)}}.
constexpr unsigned kEnumAllTeams=0x5E0C80,kTeamManager=0x20B2978;

// The tracks: the objects of the last gather (sorted by address), for their velocity.
constexpr int kMostTracks=4096;
struct Track {
    const void* object;
    const void* ctrl;
    float pos[3],vel[3],at;
    float vertical,landing; // unfiltered speed, and the downward speed lost on stopping a fall
};
Track tracksA[kMostTracks],tracksB[kMostTracks];
Track* last=tracksA;
Track* next=tracksB;
int lastCount=0,nextCount=0;

struct Candidate { const unsigned char* object;float dist2;int track; };
Candidate candidates[kMostTracks];
int candidateCount=0;

// Tracked: the objects within the reach (and a margin: one coming in has its velocity when it arrives) of the eye.
struct Walk { float now;float eye[3]; };
// The team manager's walk hands over the objects its sides hold: scene objects, each in this period's copy of the
// System's lists (stepobj: allocated until the frame's release, asked without a page query; stress:100 asked
// edf::Readable ~5,500 times a tick here, ~9 ms a frame of QueryPages, base-1214). One not in the copy (no period
// open, an object added since the copy) is asked the page as before.
void Track1(const Walk& w,const unsigned char* o) noexcept {
    if(!o || nextCount>=kMostTracks || !stepobj::Reads(o,kPosition+12) || o[kDead])return;
    Track& t=next[nextCount];
    std::memcpy(t.pos,o+kPosition,12);
    if(!std::isfinite(t.pos[0]) || !std::isfinite(t.pos[1]) || !std::isfinite(t.pos[2]))return;
    float d2=0.0f;
    for(int a=0;a<3;++a){const float d=t.pos[a]-w.eye[a];d2+=d*d;}
    if(d2>(kReach+300.0f)*(kReach+300.0f))return;
    t.object=o;t.ctrl=At<const void*>(o,kSelfCtrl);t.vertical=t.landing=0.0f;t.at=w.now;t.vel[0]=t.vel[1]=t.vel[2]=0.0f;
    ++nextCount;
}
struct Visitor { const void* const* vtable;const Walk* walk; };
void __fastcall Ignore(void*) noexcept {}
void __fastcall Visit(Visitor* v,const unsigned char* object) noexcept {
    __try { Track1(*v->walk,object); } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
const void* const kVisitorVtable[]={reinterpret_cast<const void*>(&Ignore),reinterpret_cast<const void*>(&Visit)};
// Every team's objects, false: no manager (between missions) or its rows not the walk's (team_walk.h).
bool WalkAll(const Walk& w) noexcept {
    __try {
        void* const manager=At<void*>(image,kTeamManager);
        if(!Readable(manager,0x50) || !team_walk::WalkRows(manager))return false;
        Visitor visitor{kVisitorVtable,&w};
        reinterpret_cast<void(__fastcall*)(void*,void*)>(image+kEnumAllTeams)(manager,&visitor);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// The body's class and pose, false: not one that moves air we draw (unreadable).
bool PoseOf(const unsigned char* o,const Track& t,BodyPose& b) noexcept {
    // Trusted (stepobj): every member below is the object's own class's (asked by class first), read without a query.
    const bool trusted=stepobj::Trusted(o);
    if(!trusted && !Readable(o,kMatrix+0x30))return false;
    std::memcpy(b.pos,t.pos,12);std::memcpy(b.vel,t.vel,12);
    std::memcpy(b.right,o+kMatrix,12);std::memcpy(b.up,o+kMatrix+0x10,12);std::memcpy(b.fwd,o+kMatrix+0x20,12);
    for(int a=0;a<3;++a)if(!std::isfinite(b.right[a]) || !std::isfinite(b.up[a]) || !std::isfinite(b.fwd[a]))return false;
    // The plugin's 506 bodies share the stock helicopter vtable, not its rotor.
    if(IsHelicopter(o)) {
        const auto body=BodyOf(o);
        if(body==PluginBody::jet || body==PluginBody::playerJet){b.body=Body::jet;return true;}
        if(body!=PluginBody::none){b.body=Body::giant;b.radius=6.0f;return true;}
        b.body=Body::heli;
        // Same flight state and rotor disc estimates as heli.cpp (kRotor, kRotorIdle, kHeliTypes).
        constexpr std::size_t rotorAt=0x1BF8,idleAt=0x1BD4;
        const auto vt=At<const unsigned char*>(o,0);
        b.rotorRadius=vt==image+kVt410 ? 10.0f : vt==image+kVt409 ? 5.0f : 4.8f;
        if(!trusted && !Readable(o+idleAt,rotorAt+4-idleAt))return true;
        const float rotor=At<float>(o,rotorAt),idle=At<float>(o,idleAt);
        if(!std::isfinite(rotor) || !std::isfinite(idle) || idle<0.0f || idle>=1.0f || rotor<=0.05f || rotor<=idle+0.01f)return true;
        b.rotorWash=12.0f*std::sqrt(std::clamp((rotor-idle)/(1.0f-idle),0.0f,1.0f));
        const float hub[3]{b.pos[0]+b.up[0]*3.5f,b.pos[1]+b.up[1]*3.5f,b.pos[2]+b.up[2]*3.5f};
        if(b.up[1]>0.3f) {
            const float end[3]{hub[0]-170.0f*b.up[0],hub[1]-170.0f*b.up[1],hub[2]-170.0f*b.up[2]};
            float hit[3];
            b.ground=MapGroundRay(hub,end,hit);
        }
        return true;
    }
    if(gravity::IsA(o,kTdVehicle)) {
        b.body=Body::vehicle;
        const float kg=trusted || Readable(o+kCarMass,4) ? At<float>(o,kCarMass) : 0.0f;
        b.radius=std::isfinite(kg) && kg>=50.0f && kg<=1.0e7f ? 0.5f*std::cbrt(kg/250.0f) : 2.5f;
        return true;
    }
    auto cling=[o,trusted](std::size_t at) noexcept {
        const float r=trusted || Readable(o+at+kClingRadius,4) ? At<float>(o,at+kClingRadius) : 1.5f;
        return std::isfinite(r) && r>0.0f ? r : 1.5f;
    };
    if(gravity::IsA(o,kTdInsect)){b.body=Body::creature;b.radius=cling(kInsectCling);return true;}
    if(gravity::IsA(o,kTdWalkingEnemy)){b.body=Body::creature;b.radius=cling(kWalkerCling);return true;}
    if(gravity::IsA(o,kTdMonster)){b.body=Body::giant;b.radius=6.0f;return true;}
    if(gravity::IsA(o,kTdHumanoid)){b.body=Body::giant;b.radius=1.5f;return true;}
    b.body=Body::soldier;   // kTdHuman (a soldier, a civilian) and every other small one
    return true;
}

// Keep the cold contacts independent of the much hotter booster footprints. A moving
// body carries its fractional emission debt with it. No retained game pointer is dereferenced.
constexpr int kContactSlots=16,kRotorSlots=4,kProbeBudget=4;
struct Contact {
    const void* key=nullptr;
    const void* ctrl=nullptr;
    float sampled=-1.0f,at[3]{},dir[2]{},radius=0.0f,drive=0.0f,debt=0.0f;
    float sampleX=0.0f,sampleZ=0.0f,burst=0.0f;
    int surface=-1;
    bool live=false,rotor=false;
};
Contact contacts[kContactSlots]{};
// The streaming world moved the local origin: the last gather's places (a jump there reads as speed) and the contacts.
OriginShiftHook originShift([](const float* off) noexcept {
    for(int i=0;i<lastCount;++i)AddOffset(last[i].pos,off);
    for(Contact& c:contacts)if(c.sampled>=0.0f){AddOffset(c.at,off);c.sampleX+=off[0];c.sampleZ+=off[2];}
});

// Only a few *new* fixed-floor / water / material queries per frame. Our candidates
// are already nearest first. Reserve rotor slots even in a crowded vehicle depot.
struct ContactBudget { int probes=kProbeBudget,rotors=0,ground=0; };
void ContactOf(const Candidate& candidate,BodyPose& b,float now,ContactBudget& budget) noexcept {
    const bool rotor=b.body==Body::heli;
    if(rotor) {
        if(!(b.rotorWash>0.0f) || b.up[1]<0.5f || candidate.dist2>240.0f*240.0f || budget.rotors>=kRotorSlots)return;
    } else {
        if((b.body!=Body::vehicle && b.body!=Body::creature && b.body!=Body::giant) ||
           candidate.dist2>140.0f*140.0f || budget.ground>=kContactSlots-kRotorSlots)return;
        if(b.body==Body::giant && IsHelicopter(candidate.object))return; // plugin 506: no wheels
    }
    const Track& track=next[candidate.track];
    // Only creatures: delivered vehicles already have a touchdown effect in support_arrival.cpp.
    const float landing=b.body==Body::creature || b.body==Body::giant ? track.landing : 0.0f;
    const float speed=std::sqrt(b.vel[0]*b.vel[0]+b.vel[2]*b.vel[2]);
    if(!std::isfinite(speed) || (!rotor && landing<=0.0f && (speed<2.5f || speed>130.0f)))return;
    const auto ctrl=track.ctrl;
    const int first=rotor ? 0 : kRotorSlots,end=rotor ? kRotorSlots : kContactSlots;
    int slot=-1;
    for(int i=first;i<end;++i) {
        Contact& c=contacts[i];
        if(c.key==candidate.object && c.ctrl==ctrl){slot=i;break;}
        if(!c.live && (slot<0 || c.sampled<contacts[slot].sampled))slot=i;
    }
    if(slot<0)return;
    Contact& c=contacts[slot];
    if(c.key!=candidate.object || c.ctrl!=ctrl){c=Contact{};c.key=candidate.object;c.ctrl=ctrl;}
    if(rotor)++budget.rotors;
    else ++budget.ground;
    c.live=true;c.rotor=rotor;c.drive=c.burst=0.0f;
    const float radius=rotor ? b.rotorRadius : std::clamp(b.radius,0.6f,5.0f);
    // Check water under the hub even when there is no floor in range. Above a bridge
    // the road wins. Do not put a water wake on a unit fully under the surface.
    const float x=b.pos[0],z=b.pos[2],y=b.pos[1];
    const float dx=x-c.sampleX,dz=z-c.sampleZ;
    const float age=now-c.sampled;
    const float offset2=dx*dx+dz*dz;
    if(landing>0.0f && budget.probes==0)return;
    if((landing>0.0f || age>0.12f || age<0.0f || (age>0.05f && offset2>4.0f)) && budget.probes>0) {
        --budget.probes;
        float hit[3]{},sea=0.0f;
        bool floor=false;
        if(rotor) {
            // PoseOf already cast down the tilted rotor axis. Reuse its first hit.
            floor=b.ground>=0.0f && b.ground<=6.0f*radius;
            if(floor)for(int a=0;a<3;++a)hit[a]=b.pos[a]+(3.5f-b.ground)*b.up[a];
        } else {
            const float top[3]{x,y+0.65f,z},low[3]{x,y-(0.6f+radius*0.35f),z};
            floor=MapGroundRay(top,low,hit)>=0.0f && std::isfinite(hit[1]);
        }
        const bool wet=SeaAt(x,z,&sea)==Sea::water && std::isfinite(sea) && sea<y+radius &&
                       (!floor || sea>hit[1]+0.05f);
        c.sampled=now;c.sampleX=x;c.sampleZ=z;
        c.surface=wet ? kSurfWater : floor ? TerrainSurfaceAt(hit[0],hit[2],hit[1]) : -1;
        c.at[1]=wet ? sea : hit[1];
    } else if(age>0.24f || age<0.0f || offset2>16.0f)return;
    if(c.surface<0 || c.surface>=kSurfaces)return;
    const float h=y-c.at[1];
    c.at[0]=x;c.at[2]=z;
    if(rotor) {
        const float along=3.5f+h/b.up[1];
        if(!(along>0.0f) || along>6.0f*radius)return;
        if(c.surface==kSurfWater) {
            if(b.ground>=0.0f && along>b.ground+0.05f)return;
            b.ground=along;
        } else if(b.ground<0.0f || std::fabs(b.ground-along)>1.5f)return;
        c.at[0]+=(3.5f-along)*b.up[0];c.at[2]+=(3.5f-along)*b.up[2];
        c.radius=radius;
        c.drive=b.rotorWash*std::exp(-along/(3.0f*radius))*b.up[1];
    } else {
        if(h>0.6f+radius*0.35f || h<-(c.surface==kSurfWater ? radius : 0.65f))return;
        c.radius=radius*0.65f;
        if(landing>0.0f) {
            c.drive=(std::min)(16.0f,landing*0.65f);
            c.burst=(std::min)(16.0f,c.drive*std::sqrt(radius));
        } else {
            c.dir[0]=b.vel[0]/speed;c.dir[1]=b.vel[2]/speed;
            c.drive=(std::min)(18.0f,(speed-2.5f)*0.45f);
        }
    }
}

}  // namespace

int SpawnContacts(SlotPool<kGpuParticles>& pool,const JetWashDescs& desc,Rng& rng,float dt,float lod) noexcept {
    int made=0;
    for(Contact& c:contacts) {
        if(!c.live)continue;
        c.live=false; // one gather consumed, even if air is disabled on the next tick
        if(!(c.drive>0.0f) || !(dt>0.0f) || !(lod>0.0f) || !desc.Ready())continue;
        const bool wet=c.surface==kSurfWater;
        const float lift=wet ? 1.2f : jetwash::SurfaceOf(c.surface).lift;
        const float rate=(std::min)(54.0f,2.5f*c.drive*lift*std::sqrt(c.radius));
        c.debt+=lod*(c.burst>0.0f ? c.burst*lift : dt*rate);
        const bool ring=c.rotor || c.burst>0.0f;
        const int want=static_cast<int>(c.debt);
        c.debt-=static_cast<float>(want);
        for(int i=0;i<want && made<48;++i) {
            const float angle=rng.Range(0.0f,6.2831853f),side=rng.Range(0.0f,1.0f)<0.5f ? -1.0f : 1.0f;
            // Rotor or landing: a ring. Ground motion: two diverging wakes behind the body.
            const float dx=ring ? std::cos(angle) : -0.6f*c.dir[0]+side*0.8f*c.dir[1];
            const float dz=ring ? std::sin(angle) : -0.6f*c.dir[1]-side*0.8f*c.dir[0];
            const float reach=c.radius*rng.Range(0.55f,1.1f);
            const float outward=c.drive*rng.Range(0.25f,0.7f);
            const float up=c.drive*rng.Range(0.15f,wet ? 0.65f : 0.35f);
            const float at[3]{c.at[0]+dx*reach,c.at[1]+0.15f,c.at[2]+dz*reach};
            const float vel[3]{dx*outward,up,dz*outward};
            if(pool.Spawn(wet ? desc.spray : desc.dust[c.surface],at,vel,rng,
                          std::clamp(0.4f*c.radius,0.3f,1.7f))>=0)++made;
        }
    }
    return made;
}

int Gather(const float eye[3],float now,Disturber* out,int most) noexcept {
    nextCount=0;
    Walk w{now,{eye[0],eye[1],eye[2]}};
    if(!WalkAll(w))nextCount=0;
    // This machine's player even when the walk was refused (it is in a team row otherwise: dropped below as a duplicate).
    __try { Track1(w,PlayerHuman()); } __except(EXCEPTION_EXECUTE_HANDLER) {}
    std::sort(next,next+nextCount,[](const Track& a,const Track& b) noexcept { return a.object<b.object; });
    // Velocities from the last gather (a jump past 400 m/s: a teleport, a respawn; no air from it), smoothed a little.
    // Merge two sorted, unique streams in linear time. In particular the
    // local player may be present in the team walk as well as PlayerHuman().
    nextCount=static_cast<int>(std::unique(next,next+nextCount,[](const Track& a,const Track& b) noexcept {
        return a.object==b.object;
    })-next);
    candidateCount=0;
    int previous=0;
    for(int i=0;i<nextCount;++i) {
        Track& t=next[i];
        while(previous<lastCount && last[previous].object<t.object)++previous;
        if(previous<lastCount && last[previous].object==t.object && last[previous].ctrl==t.ctrl) {
            const Track* p=&last[previous];
            const float dt=t.at-p->at;
            if(dt>1e-3f) {
                float v[3],v2=0.0f;
                for(int a=0;a<3;++a){v[a]=(t.pos[a]-p->pos[a])/dt;v2+=v[a]*v[a];}
                if(v2<400.0f*400.0f) {
                    t.vertical=v[1];
                    if(p->vertical<-5.0f && v[1]>-2.0f && v[1]<12.0f)t.landing=-p->vertical;
                }
                const float k=(std::min)(1.0f,dt*12.0f);
                for(int a=0;a<3;++a)t.vel[a]=v2<400.0f*400.0f ? p->vel[a]+(v[a]-p->vel[a])*k : 0.0f;
            } else {
                std::memcpy(t.vel,p->vel,12);t.vertical=p->vertical;t.at=p->at;std::memcpy(t.pos,p->pos,12);
            }
        }
        float d2=0.0f;
        for(int a=0;a<3;++a){const float d=t.pos[a]-eye[a];d2+=d*d;}
        if(d2<=kReach*kReach)candidates[candidateCount++]=Candidate{static_cast<const unsigned char*>(t.object),d2,i};
    }
    // The nearest bodies first (a jet's two parts count as two).
    std::sort(candidates,candidates+candidateCount,[](const Candidate& a,const Candidate& b) noexcept { return a.dist2<b.dist2; });
    int n=0;
    for(auto& c:contacts)c.live=false;
    ContactBudget budget{};
    for(int c=0;c<candidateCount && n+kMostPerBody<=most;++c) {
        BodyPose b;
        bool ok=false;
        __try {
            ok=PoseOf(candidates[c].object,next[candidates[c].track],b);
            if(ok)ContactOf(candidates[c],b,now,budget);
        } __except(EXCEPTION_EXECUTE_HANDLER) { ok=false; }
        if(!ok)continue;
        n+=ShapeOf(b,out+n);
    }
    std::swap(last,next);lastCount=nextCount;
    return n;
}

void Reset() noexcept {
    lastCount=nextCount=candidateCount=0;
    for(auto& c:contacts)c=Contact{};
}

}  // namespace crew::gpufx::air
