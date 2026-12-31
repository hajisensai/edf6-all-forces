// GPU particle effects: the moving bodies' air (gpufx_air.h). Game thread.
#include "gpufx_air.h"
#include "edf/merge_runs.h"
#include "edf/step_objects.h"
#include "edf/walk_trail.h"
#include "../edf_layout.h"
#include "../gravity.h"
#include "../heli.h"
#include "../layout.h"
#include "../lazy_rows.h"
#include "../plugin_body.h"
#include "../aircraft_class.h"
#include "../terrain_destruct.h"
#include "gpufx_jetwash.h"
#include "gpufx_water.h"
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
                        kTdWalkingEnemy=0x202A678,kTdVehicle=0x2006480,kTdHuman=0x2016A98;
// The cling controller's sphere radius (gravity.cpp kClingRadius at the controller: +0xE00 an insect, +0x1160 a
// walking enemy), a CarBase's mass (gravity.cpp kCarMass).
constexpr std::size_t kInsectCling=0xE00,kWalkerCling=0x1160,kClingRadius=0xB0,kCarMass=0x1710;
// The team manager's every-team walk (docs/re/team-manager-re.md 3; commander.cpp WalkTeams): every object a side holds,
// whatever it is (this machine's and the remote players, their NPCs, every vehicle and aircraft, a support's, the
// enemies lockable or not; team 5, the unmanned vehicles, too). The visitor is {vtable {dtor, Visit(visitor, object)}}.
constexpr unsigned kEnumAllTeams=0x5E0C80,kTeamManager=0x20B2978;

// The tracks: the objects of the last gather (in the walk's order; Key: by address), for their velocity.
constexpr int kMostTracks=4096;
struct Track {
    const void* object;
    const void* ctrl;
    float pos[3],vel[3],at;
    float vertical,landing; // unfiltered speed, and the downward speed lost on stopping a fall
};
// This pass alone needs the two pose sets and nearby-candidate sort
// storage. Keep their capacity and address stability, but do not charge
// every mapped module for half a MiB before its first air gather.
struct Candidate { const unsigned char* object;float dist2;int track; };
// The tracks in their objects' address order. The walk gives each team's in that order already (a std::set of pointers),
// so the runs are merged, and only these small rows move.
struct Key { const void* object;int track; };
struct GatherStorage {
    Key order[4][kMostTracks];
    Track previous[kMostTracks],current[kMostTracks];
    Candidate sorted[kMostTracks];
};
LazyRows<GatherStorage,1> storage;
Track* last=nullptr;
Track* next=nullptr;
const Key* lastOrder=nullptr;   // the last gather's, lastUnique of them, one of GatherStorage::order's pairs
int lastCount=0,nextCount=0,lastUnique=0,orderPair=0;
int candidateCount=0;

// Tracked: the objects within the reach (and a margin: one coming in has its velocity when it arrives) of the eye.
struct Walk {
    float now;float eye[3];const float* other;
    float DistanceSquared(const float* p) const noexcept {
        auto d=[p](const float* at){const float x=p[0]-at[0],y=p[1]-at[1],z=p[2]-at[2];return x*x+y*y+z*z;};
        return other ? (std::min)(d(eye),d(other)) : d(eye);
    }
};
// The team manager's walk hands over the objects its sides hold: scene objects, each in this period's copy of the
// System's lists (stepobj: allocated until the frame's release, asked without a page query; stress:100 asked
// edf::Readable ~5,500 times a tick here, ~9 ms a frame of QueryPages, base-1214). One not in the copy (no period
// open, an object added since the copy) is asked the page as before.
void Track1(const Walk& w,const unsigned char* o) noexcept {
    if(!o || nextCount>=kMostTracks || !stepobj::Reads(o,kPosition+12) || o[kDead])return;
    Track& t=next[nextCount];
    std::memcpy(t.pos,o+kPosition,12);
    if(!std::isfinite(t.pos[0]) || !std::isfinite(t.pos[1]) || !std::isfinite(t.pos[2]))return;
    const float d2=w.DistanceSquared(t.pos);
    if(d2>(kReach+300.0f)*(kReach+300.0f))return;
    t.object=o;t.ctrl=At<const void*>(o,kSelfCtrl);t.vertical=t.landing=0.0f;t.at=w.now;t.vel[0]=t.vel[1]=t.vel[2]=0.0f;
    ++nextCount;
}
struct Visitor { const void* const* vtable;const Walk* walk;std::size_t met; };
// What the walk handed over last time: the objects some way on are fetched before they are asked for.
edf::WalkTrail<1> objectTrail;
void __fastcall Ignore(void*) noexcept {}
void __fastcall Visit(Visitor* v,const unsigned char* object) noexcept {
    const std::size_t n=v->met++;
    objectTrail.Ahead(n,[](const edf::WalkTrail<1>::Row& row) noexcept {
        edf::Fetch(row.link[0]);edf::Fetch(row.link[0],kPosition);edf::Fetch(row.link[0],kDead);
    });
    objectTrail.Met(n,{{object}});
    __try { Track1(*v->walk,object); } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
const void* const kVisitorVtable[]={reinterpret_cast<const void*>(&Ignore),reinterpret_cast<const void*>(&Visit)};
// Every team's objects, false: no manager (between missions) or its rows not the walk's (team_walk.h).
bool WalkAll(const Walk& w) noexcept {
    __try {
        void* const manager=At<void*>(image,kTeamManager);
        if(!Readable(manager,0x50) || !team_walk::WalkRows(manager))return false;
        Visitor visitor{kVisitorVtable,&w,0};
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
    // Dedicated fighter/strike bodies (including pre-split SGOs) have a
    // wing wake, even without an active local player flight controller.
    if(aircraft::Dedicated(o)){b.body=Body::jet;return true;}
    // Remaining plugin 506 bodies share the stock helicopter vtable.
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
constexpr int kContactSlots=22,kRotorSlots=4,kGroundEnd=16,kFootEnd=20,kProbeBudget=4;
struct Contact {
    const void* key=nullptr;
    const void* ctrl=nullptr;
    float sampled=-1.0f,at[3]{},dir[2]{},radius=0.0f,drive=0.0f,debt=0.0f;
    float sampleX=0.0f,sampleZ=0.0f,burst=0.0f;
    float cadence=0.f,wetness=0.f,pace=0.f,rippleAt=-1.f;
    unsigned sprayOrdinal=0;
    int surface=-1;
    bool live=false,rotor=false,walking=false,boot=false,wing=false,right=false;
};
Contact contacts[kContactSlots]{};
// The streaming world moved the local origin: the last gather's places (a jump there reads as speed) and the contacts.
OriginShiftHook originShift([](const float* off) noexcept {
    for(int i=0;i<lastCount;++i)AddOffset(last[i].pos,off);
    for(Contact& c:contacts)if(c.sampled>=0.0f){AddOffset(c.at,off);c.sampleX+=off[0];c.sampleZ+=off[2];}
});

// Only a few *new* fixed-floor / water / material queries per frame. Our candidates
// are already nearest first. Reserve rotor slots even in a crowded vehicle depot.
struct ContactBudget { int probes=kProbeBudget,rotors=0,ground=0,feet=0,wings=0; };
void ContactOf(const Candidate& candidate,BodyPose& b,float now,ContactBudget& budget) noexcept {
    const bool rotor=b.body==Body::heli;
    const bool boot=b.body==Body::soldier,wing=b.body==Body::jet;
    const bool creature=b.body==Body::creature || b.body==Body::giant;
    if(rotor) {
        if(!(b.rotorWash>0.0f) || b.up[1]<0.5f || candidate.dist2>240.0f*240.0f || budget.rotors>=kRotorSlots)return;
    } else if(boot) {
        if(candidate.dist2>22.f*22.f || budget.feet>=kFootEnd-kGroundEnd)return;
    } else if(wing) {
        if(candidate.dist2>170.f*170.f || budget.wings>=kContactSlots-kFootEnd)return;
    } else {
        if((b.body!=Body::vehicle && b.body!=Body::creature && b.body!=Body::giant) ||
           candidate.dist2>140.0f*140.0f || budget.ground>=kGroundEnd-kRotorSlots)return;
        if(b.body==Body::giant && IsHelicopter(candidate.object))return; // plugin 506: no wheels
    }
    const Track& track=next[candidate.track];
    // Walkers only. Delivered vehicles already have a landing effect in support_arrival.cpp.
    const float landing=creature || boot ? track.landing : 0.0f;
    const float speed=std::sqrt(b.vel[0]*b.vel[0]+b.vel[2]*b.vel[2]);
    const float minSpeed=wing ? 36.f : boot ? .65f : 2.5f;
    if(!std::isfinite(speed) || (!rotor && landing<=0.f && (speed<minSpeed || speed>(wing ? 400.f : 130.f))))return;
    // PoseOf also assigns Body::soldier to small unknown objects. Only real
    // walkers splash. A seated passenger never adds another pair of wakes.
    if(boot && (!gravity::IsA(candidate.object,kTdHuman) || !HumanOnFoot(candidate.object)))return;
    const auto ctrl=track.ctrl;
    const int first=rotor ? 0 : boot ? kGroundEnd : wing ? kFootEnd : kRotorSlots;
    const int end=rotor ? kRotorSlots : boot ? kFootEnd : wing ? kContactSlots : kGroundEnd;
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
    else if(boot)++budget.feet;
    else if(wing)++budget.wings;
    else ++budget.ground;
    c.live=true;c.rotor=rotor;c.drive=c.burst=0.0f;
    c.boot=boot;c.wing=wing;c.walking=boot || creature;c.pace=speed;
    const float radius=rotor ? b.rotorRadius : boot ? .35f : wing ? 5.f : std::clamp(b.radius,0.6f,5.0f);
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
            const float top[3]{x,y+(boot ? .22f : .65f),z},low[3]{x,y-(wing ? 14.f : boot ? .35f : .6f+radius*.35f),z};
            floor=MapGroundRay(top,low,hit)>=0.0f && std::isfinite(hit[1]);
        }
        const float px=rotor && floor ? hit[0] : x,pz=rotor && floor ? hit[2] : z;
        const auto local=water::SurfaceAt(px,floor ? hit[1] : y,pz);
        const bool hasSea=SeaAt(px,pz,&sea)==Sea::water;
        float height=0.f;
        const bool wet=water::LiquidAt(local,floor,hit[1],y,radius,hasSea,sea,height);
        c.wetness=local.film;
        c.sampled=now;c.sampleX=x;c.sampleZ=z;
        const bool submerged=hasSea && sea>=y+radius && (!floor || sea>hit[1]);
        c.surface=wet ? kSurfWater : floor && !submerged ? TerrainSurfaceAt(hit[0],hit[2],hit[1]) : -1;
        c.at[1]=wet ? height : hit[1];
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
    } else if(wing) {
        // A low pass moving along the coast drives spray with its wake.
        // The engine wash is separate and already has its own footprint.
        if(!(h>0.f && h<14.f) || (c.surface!=kSurfWater && c.wetness<.3f))return;
        c.dir[0]=b.vel[0]/speed;c.dir[1]=b.vel[2]/speed;
        c.radius=radius;c.drive=std::clamp(speed*.11f,0.f,20.f)*(1.f-h/14.f);
    } else {
        if(h>(boot ? .22f : .6f+radius*.35f) || h<-(c.surface==kSurfWater ? radius : .65f))return;
        if(boot && c.surface!=kSurfWater && c.wetness<.28f)return;
        c.radius=radius*(boot ? .62f : .65f);
        if(speed>.01f){c.dir[0]=b.vel[0]/speed;c.dir[1]=b.vel[2]/speed;}
        if(landing>0.0f) {
            c.drive=(std::min)(boot ? 4.f : 16.f,landing*.65f);
            c.burst=(std::min)(16.0f,c.drive*std::sqrt(radius));
        } else {
            c.drive=boot ? std::clamp(speed*.63f,1.f,4.f) : (std::min)(18.0f,(speed-2.5f)*0.45f);
        }
    }
}

}  // namespace

int SpawnContacts(SlotPool<kGpuParticles>& pool,const JetWashDescs& desc,Rng& rng,float dt,float lod,
                  const decor::Views& views) noexcept {
    int made=0,reserved=0;
    for(Contact& c:contacts) {
        if(!c.live)continue;
        c.live=false; // one gather consumed, even if air is disabled on the next tick
        if(!(c.drive>0.0f) || !(dt>0.0f) || !(lod>0.0f) || !desc.Ready())continue;
        const bool wet=c.surface==kSurfWater;
        const auto response=water::Response(c.wetness,wet);
        const float dust=c.boot || c.wing ? 0.f : response.dust*jetwash::SurfaceOf(c.surface).lift;
        const float spray=response.water*1.2f;
        const float lift=dust+spray;
        if(!(lift>0.f))continue;
        const bool landing=c.burst>0.f;
        if(c.walking) {
            if(!water::Stride(c.cadence,c.pace*dt,c.radius,landing))continue;
            c.right=!c.right;
        }
        const bool ring=c.rotor || landing;
        const float rate=(std::min)(54.0f,2.5f*c.drive*lift*std::sqrt(c.radius));
        const float stride=(c.boot ? 2.8f : std::clamp(1.1f*c.drive*std::sqrt(c.radius),1.f,14.f))*lift;
        c.debt+=lod*(landing ? c.burst*lift : c.walking ? stride : dt*rate);
        const int want=static_cast<int>(c.debt);
        c.debt-=static_cast<float>(want);
        c.rippleAt-=dt;
        if(wet && (c.walking || c.rippleAt<=0.f)) {
            const float strength=c.boot ? .115f : landing ? .88f : std::clamp(c.drive*.043f,.11f,.72f);
            const float sign=c.right ? 1.f : -1.f;
            const float lateral=c.walking ? sign*c.radius*.65f : 0.f;
            const float at[]{c.at[0]+c.dir[1]*lateral,c.at[1],c.at[2]-c.dir[0]*lateral};
            water::Touch(at,strength);
            c.rippleAt=c.rotor ? .26f : .15f;
        }
        const auto drops=want>0 && spray>0 && !landing && !c.boot ?
            views.At(c.at,1.1f*c.radius,&decor::Stats::spray) : decor::Filter{};
        for(int i=0;i<want && reserved<48;++i) {
            const float angle=rng.Range(0.f,6.2831853f);
            if(!c.walking)c.right=!c.right;
            const float side=c.right ? 1.f : -1.f;
            // Translating contact: alternating left and right track wakes.
            // Walking contact: a single foot, resampled only after a stride.
            const float dx=ring ? std::cos(angle) : -.6f*c.dir[0]+side*.8f*c.dir[1];
            const float dz=ring ? std::sin(angle) : -.6f*c.dir[1]-side*.8f*c.dir[0];
            const float reach=c.radius*rng.Range(.55f,1.1f);
            const bool liquid=spray>0.f && (dust<=0.f || rng.Unit()*lift<spray);
            const float outward=c.drive*rng.Range(.25f,.7f);
            const float up=c.drive*rng.Range(.15f,liquid ? .65f : .35f);
            // Thin successive pairs, not all droplets on just one track.
            // Preserve the global contact cap and later contacts' RNG phase.
            if(liquid && drops.Omit(c.sprayOrdinal++ >> 1)) {
                decor::Skip(pool,rng);
                ++reserved;
                continue;
            }
            const float at[3]{c.at[0]+dx*reach,c.at[1]+(c.boot ? .04f : .15f),c.at[2]+dz*reach};
            const float vel[3]{dx*outward,up,dz*outward};
            const float size=c.boot ? .16f : std::clamp(.4f*c.radius,.3f,1.7f);
            if(pool.Spawn(liquid ? desc.spray : desc.dust[c.surface],at,vel,rng,size)>=0){++made;++reserved;}
        }
    }
    return made;
}

int Gather(const float eye[3],float now,Disturber* out,int most,const float* other,const void** owners) noexcept {
    nextCount=0;
    if(!storage.Allocate("particle airflow history"))return 0;
    auto& scratch=storage[0];
    if(!last){last=scratch.previous;next=scratch.current;}
    auto* const candidates=scratch.sorted;
    Walk w{now,{eye[0],eye[1],eye[2]},other};
    if(!WalkAll(w))nextCount=0;
    // This machine's player even when the walk was refused (it is in a team row otherwise: dropped below as a duplicate).
    __try { Track1(w,PlayerHuman()); } __except(EXCEPTION_EXECUTE_HANDLER) {}
    Key* order=scratch.order[orderPair*2];
    for(int i=0;i<nextCount;++i)order[i]={next[i].object,i};
    order=edf::MergeRuns(order,scratch.order[orderPair*2+1],nextCount,
                         [](const Key& a,const Key& b) noexcept { return a.object<b.object; });
    // Velocities from the last gather (a jump past 400 m/s: a teleport, a respawn; no air from it), smoothed a little.
    // Merge two sorted, unique streams in linear time. In particular the
    // local player may be present in the team walk as well as PlayerHuman().
    const int unique=static_cast<int>(std::unique(order,order+nextCount,[](const Key& a,const Key& b) noexcept {
        return a.object==b.object;
    })-order);
    candidateCount=0;
    int previous=0;
    for(int k=0;k<unique;++k) {
        const int i=order[k].track;
        Track& t=next[i];
        while(previous<lastUnique && lastOrder[previous].object<t.object)++previous;
        const Track* const p=previous<lastUnique && lastOrder[previous].object==t.object ? &last[lastOrder[previous].track] : nullptr;
        if(p && p->ctrl==t.ctrl) {
            const float dt=t.at-p->at;
            if(dt>1e-3f) {
                float v[3],v2=0.0f;
                for(int a=0;a<3;++a){v[a]=(t.pos[a]-p->pos[a])/dt;v2+=v[a]*v[a];}
                if(v2<400.0f*400.0f) {
                    t.vertical=v[1];
                    if(p->vertical<-5.0f && v[1]>-2.0f && v[1]<12.0f)t.landing=-p->vertical;
                }
                const float ease=(std::min)(1.0f,dt*12.0f);
                for(int a=0;a<3;++a)t.vel[a]=v2<400.0f*400.0f ? p->vel[a]+(v[a]-p->vel[a])*ease : 0.0f;
            } else {
                std::memcpy(t.vel,p->vel,12);t.vertical=p->vertical;t.at=p->at;std::memcpy(t.pos,p->pos,12);
            }
        }
        const float d2=w.DistanceSquared(t.pos);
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
        const int made=ShapeOf(b,out+n);
        if(owners)for(int i=0;i<made;++i)owners[n+i]=candidates[c].object;
        n+=made;
    }
    std::swap(last,next);lastCount=nextCount;
    lastOrder=order;lastUnique=unique;orderPair^=1;
    return n;
}

void Reset() noexcept {
    lastCount=nextCount=candidateCount=lastUnique=0;
    for(auto& c:contacts)c=Contact{};
}

}  // namespace crew::gpufx::air
