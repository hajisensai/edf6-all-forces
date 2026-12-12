// GPU particle effects: the moving bodies' air (gpufx_air.h). Game thread.
#include "gpufx_air.h"
#include "../edf_layout.h"
#include "../gravity.h"
#include "../heli.h"
#include "../jet.h"
#include "../memory.h"
#include "../scene.h"
#include "../team_walk.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace crew::gpufx::air {
namespace {

// The classes (MSVC RTTI type descriptors, docs/gravity-re.md §1; the same as gravity.cpp's) and their sizes.
constexpr std::uint32_t kTdInsect=0x202A270,kTdHumanoid=0x203B5B0,kTdMonster=0x203E308,
                        kTdWalkingEnemy=0x202A678,kTdVehicle=0x2006480;
// The cling controller's sphere radius (gravity.cpp kClingRadius at the controller: +0xE00 an insect, +0x1160 a
// walking enemy), a CarBase's mass (gravity.cpp kCarMass).
constexpr std::size_t kInsectCling=0xE00,kWalkerCling=0x1160,kClingRadius=0xB0,kCarMass=0x1710;
// The team manager's every-team walk (docs/team-manager-re.md 3; commander.cpp WalkTeams): every object a side holds,
// whatever it is (this machine's and the remote players, their NPCs, every vehicle and aircraft, a support's, the
// enemies lockable or not; team 5, the unmanned vehicles, too). The visitor is {vtable {dtor, Visit(visitor, object)}}.
constexpr unsigned kEnumAllTeams=0x5E0C80,kTeamManager=0x20B2978;

// The tracks: the objects of the last gather (sorted by address), for their velocity.
constexpr int kMostTracks=4096;
struct Track { const void* object;float pos[3];float vel[3];float at; };
Track tracksA[kMostTracks],tracksB[kMostTracks];
Track* last=tracksA;
Track* next=tracksB;
int lastCount=0,nextCount=0;

struct Candidate { const unsigned char* object;float dist2;int track; };
Candidate candidates[kMostTracks];
int candidateCount=0;

const Track* FindLast(const void* object) noexcept {
    const Track* first=last;
    const Track* end=first+lastCount;
    const Track* t=std::lower_bound(first,end,object,[](const Track& a,const void* o) noexcept { return a.object<o; });
    return t!=end && t->object==object ? t : nullptr;
}

// Tracked: the objects within the reach (and a margin: one coming in has its velocity when it arrives) of the eye.
struct Walk { float now;float eye[3]; };
void Track1(const Walk& w,const unsigned char* o) noexcept {
    if(!o || nextCount>=kMostTracks || !Readable(o,kPosition+12) || o[kDead])return;
    Track& t=next[nextCount];
    std::memcpy(t.pos,o+kPosition,12);
    if(!std::isfinite(t.pos[0]) || !std::isfinite(t.pos[1]) || !std::isfinite(t.pos[2]))return;
    float d2=0.0f;
    for(int a=0;a<3;++a){const float d=t.pos[a]-w.eye[a];d2+=d*d;}
    if(d2>(kReach+300.0f)*(kReach+300.0f))return;
    t.object=o;t.at=w.now;t.vel[0]=t.vel[1]=t.vel[2]=0.0f;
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
    if(!Readable(o,kMatrix+0x30))return false;
    std::memcpy(b.pos,t.pos,12);std::memcpy(b.vel,t.vel,12);
    std::memcpy(b.right,o+kMatrix,12);std::memcpy(b.up,o+kMatrix+0x10,12);std::memcpy(b.fwd,o+kMatrix+0x20,12);
    for(int a=0;a<3;++a)if(!std::isfinite(b.right[a]) || !std::isfinite(b.up[a]) || !std::isfinite(b.fwd[a]))return false;
    if(IsHelicopter(o)) {
        b.body=Body::heli;
        const float hub[3]{b.pos[0]+b.up[0]*3.5f,b.pos[1]+b.up[1]*3.5f,b.pos[2]+b.up[2]*3.5f};
        const float low[3]{hub[0],hub[1]-170.0f,hub[2]};
        float hit[3];
        b.ground=MapGroundRay(hub,low,hit);
        return true;
    }
    if(IsJet(o)){b.body=Body::jet;return true;}
    if(gravity::IsA(o,kTdVehicle)) {
        b.body=Body::vehicle;
        const float kg=Readable(o+kCarMass,4) ? At<float>(o,kCarMass) : 0.0f;
        b.radius=std::isfinite(kg) && kg>=50.0f && kg<=1.0e7f ? 0.5f*std::cbrt(kg/250.0f) : 2.5f;
        return true;
    }
    auto cling=[o](std::size_t at) noexcept {
        const float r=Readable(o+at+kClingRadius,4) ? At<float>(o,at+kClingRadius) : 1.5f;
        return std::isfinite(r) && r>0.0f ? r : 1.5f;
    };
    if(gravity::IsA(o,kTdInsect)){b.body=Body::creature;b.radius=cling(kInsectCling);return true;}
    if(gravity::IsA(o,kTdWalkingEnemy)){b.body=Body::creature;b.radius=cling(kWalkerCling);return true;}
    if(gravity::IsA(o,kTdMonster)){b.body=Body::giant;b.radius=6.0f;return true;}
    if(gravity::IsA(o,kTdHumanoid)){b.body=Body::giant;b.radius=1.5f;return true;}
    b.body=Body::soldier;   // kTdHuman (a soldier, a civilian) and every other small one
    return true;
}

}  // namespace

int Gather(const float eye[3],float now,Disturber* out,int most) noexcept {
    nextCount=0;
    Walk w{now,{eye[0],eye[1],eye[2]}};
    if(!WalkAll(w))nextCount=0;
    // This machine's player even when the walk was refused (it is in a team row otherwise: dropped below as a duplicate).
    __try { Track1(w,PlayerHuman()); } __except(EXCEPTION_EXECUTE_HANDLER) {}
    std::sort(next,next+nextCount,[](const Track& a,const Track& b) noexcept { return a.object<b.object; });
    // Velocities from the last gather (a jump past 400 m/s: a teleport, a respawn; no air from it), smoothed a little.
    candidateCount=0;
    for(int i=0;i<nextCount;++i) {
        Track& t=next[i];
        if(i>0 && next[i-1].object==t.object){t.object=nullptr;continue;}
        if(const Track* p=FindLast(t.object)) {
            const float dt=t.at-p->at;
            if(dt>1e-3f) {
                float v[3],v2=0.0f;
                for(int a=0;a<3;++a){v[a]=(t.pos[a]-p->pos[a])/dt;v2+=v[a]*v[a];}
                const float k=(std::min)(1.0f,dt*12.0f);
                for(int a=0;a<3;++a)t.vel[a]=v2<400.0f*400.0f ? p->vel[a]+(v[a]-p->vel[a])*k : 0.0f;
            } else {
                std::memcpy(t.vel,p->vel,12);t.at=p->at;std::memcpy(t.pos,p->pos,12);
            }
        }
        float d2=0.0f;
        for(int a=0;a<3;++a){const float d=t.pos[a]-eye[a];d2+=d*d;}
        if(d2<=kReach*kReach)candidates[candidateCount++]=Candidate{static_cast<const unsigned char*>(t.object),d2,i};
    }
    // The nearest bodies first (a jet's two parts count as two).
    std::sort(candidates,candidates+candidateCount,[](const Candidate& a,const Candidate& b) noexcept { return a.dist2<b.dist2; });
    int n=0;
    for(int c=0;c<candidateCount && n+kMostPerBody<=most;++c) {
        BodyPose b;
        bool ok=false;
        __try { ok=PoseOf(candidates[c].object,next[candidates[c].track],b); } __except(EXCEPTION_EXECUTE_HANDLER) { ok=false; }
        if(!ok)continue;
        n+=ShapeOf(b,out+n);
    }
    // This gather's tracks become the last (the removed duplicates squeezed out).
    int kept=0;
    for(int i=0;i<nextCount;++i)if(next[i].object)next[kept++]=next[i];
    std::swap(last,next);lastCount=kept;
    return n;
}

void Reset() noexcept { lastCount=nextCount=candidateCount=0; }

}  // namespace crew::gpufx::air
