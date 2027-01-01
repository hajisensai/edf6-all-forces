// Procedural mechanical sandworm boss for Combined Arms (mech_worm.h, mech_worm_logic.h).
// Driven on the game thread from CombinedArmsTick; published as an Instance snapshot read on the render thread
// by gpufx_gpu.cpp (mech_worm_gpu.inc). Player projectiles are registered from damagestats.cpp SpawnHook.
#include "mech_worm.h"
#include "bench_view.h"
#include "config.h"
#include "streamworld.h"
#include "origin_shift.h"
#include "mech_worm_logic.h"
#include "mech_worm_net.h"
#include "plugin_net.h"
#include "command_identity.h"
#include "online_authority.h"
#include "edf_layout.h"
#include "gpufx/gpufx.h"
#include "gpufx/gpufx_blastmodel.h"
#include "heli.h"
#include "memory.h"
#include "plugin_log.h"
#include "scene.h"
#include "sidecar.h"
#include "objref.h"
#include "gravity.h"
#include "terrain_destruct.h"
#include "fleet_escort.h"
#include "game_message.h"
#include "soldier_identity.h"
#include "gpufx/gpufx_shapes.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew::worm {
namespace {
constexpr float kPi=3.14159265358979323846f;
constexpr float kHeadRadius=14.0f;
constexpr float kSegBaseRadius=13.0f;
constexpr float kMiniRadius=2.4f;
constexpr int kMaxMinis=4;
constexpr int kMiniLinks=6;
constexpr int kMaxTrackedShots=256;

// Bullet core & soldier offsets (matching src/ammo_ballistics.cpp / src/combined_arms.cpp).
constexpr std::size_t kRoundCore=0x140;
constexpr std::size_t kCoreGdiDmg=0x780;
constexpr std::size_t kCoreLife=0xA08;
constexpr std::size_t kCoreFlags=0xAF4;
constexpr std::size_t kCoreAge=0xAF8;
constexpr std::size_t kCorePos=0xB80;
constexpr std::uint32_t kFlagDead=1u;
constexpr std::size_t kHpMax=0x2F4;
constexpr std::size_t kHp=0x2F8;

struct Basis {
    V fwd{1,0,0},right{0,0,1},up{0,1,0};
};

Basis MakeBasis(V dir) noexcept {
    Basis b{};
    b.fwd=dir.unit();
    const V ref=std::fabs(b.fwd.y)<0.92f ? V{0,1,0} : V{0,0,1};
    b.right=b.fwd.cross(ref).unit();
    b.up=b.right.cross(b.fwd).unit();
    return b;
}

Instance MakeInstance(Part part,V pos,const Basis& b,float scale,float rollRad,float pitchRad,float flashW) noexcept {
    const float cr=std::cos(rollRad),sr=std::sin(rollRad);
    const V r1=b.right*cr+b.up*sr;
    const V u1=b.up*cr-b.right*sr;
    const float cp=std::cos(pitchRad),sp=std::sin(pitchRad);
    const V f2=b.fwd*cp+u1*sp;
    const V u2=u1*cp-b.fwd*sp;
    Instance inst{};
    inst.x[0]=f2.x*scale;inst.x[1]=f2.y*scale;inst.x[2]=f2.z*scale;inst.x[3]=0.0f;
    inst.y[0]=u2.x*scale;inst.y[1]=u2.y*scale;inst.y[2]=u2.z*scale;inst.y[3]=0.0f;
    inst.z[0]=r1.x*scale;inst.z[1]=r1.y*scale;inst.z[2]=r1.z*scale;inst.z[3]=0.0f;
    inst.p[0]=pos.x;inst.p[1]=pos.y;inst.p[2]=pos.z;inst.p[3]=flashW;
    inst.part=part;
    return inst;
}

void PushInstance(Frame& f,const Instance& inst) noexcept {
    if(f.count<384)f.list[f.count++]=inst;
}

float GroundAt(float x,float z,float refY) noexcept {
    float h=refY;
    if(MapGroundNear(x,z,refY,&h,false))return h;
    return refY;
}

void QueueDirtBurst(V p,float radius) noexcept {
    gpufx::ModelPuffEvent e{};
    e.kind=gpufx::ModelPuff::clod;
    e.pos[0]=p.x;e.pos[1]=p.y;e.pos[2]=p.z;
    e.vel[0]=0.0f;e.vel[1]=18.0f;e.vel[2]=0.0f;
    e.size=radius*0.45f;
    e.spread=radius*0.6f;
    e.count=6;
    gpufx::QueueModelPuff(e);
}

void QueueHitSpark(V p,bool big) noexcept {
    gpufx::ModelPuffEvent e{};
    e.kind=big ? gpufx::ModelPuff::fireball : gpufx::ModelPuff::flash;
    e.pos[0]=p.x;e.pos[1]=p.y;e.pos[2]=p.z;
    e.vel[0]=0.0f;e.vel[1]=big ? 10.0f : 3.0f;e.vel[2]=0.0f;
    e.size=big ? 9.0f : 3.5f;
    e.spread=big ? 6.0f : 1.5f;
    e.count=big ? 4 : 2;
    gpufx::QueueModelPuff(e);
}

struct TrackedShot {
    unsigned char* round=nullptr;
    const void* vtbl=nullptr;
    ObjRef identity{};
    V prev{};
};

struct MiniWorm {
    bool alive=false;
    float hp=1800.0f;
    float flash=0.0f;
    float biteCd=0.0f;
    float phase=0.0f;
    V dir{1,0,0};
    Spine spine{};
};

enum class Phase : int { Burrow,Breach,Dive,Dying };

struct WorldState {
    bool initialized=false;
    Phase phase=Phase::Burrow;
    ULONGLONG lastMs=0;
    float phaseTime=0.0f;
    float spinAngle=0.0f;
    float jawOpen=0.0f;
    float emerge[segments]{};
    int launched[segments]{};
    V previousMouth{},lastDig{},safe{},aim{};
    bool digStarted=false,hasMouth=false;
    float tailWait=0,gate=0,shipCd=0,scan=0;
    int passes=0;
    ObjRef passenger{},driver{};
    bool vehicle=false,lethal=false,reportExit=false;
    float hitFlash[segments]{};
    V dir{1,0,0};
    V breachTarget{};
    bool wasAboveGround=false;
    Spine spine{};
    Health health{};
    Transit transit{};
    MiniWorm minis[kMaxMinis]{};
    TrackedShot shots[kMaxTrackedShots]{};
    int shotCursor=0;
    V segPos[segments]{};
};

SRWLOCK stateLock=SRWLOCK_INIT;
std::atomic<bool> activeFlag{false},replicaOnly{false};
std::atomic<std::uint64_t> drawnFrames{0};
WorldState st{};
Frame published{};
struct Session {
    bool online=false,host=false,dirty=false,received=false,ended=false;
    std::uint32_t origin=0,seq=0,rideSerial=0;
    ULONGLONG lastSend=0,lastReceive=0;
    net::Passenger ride{};
    net::Pose incoming{};
    ObjRef target{};
    int targetSlot=-1,pass=-1;
    bool remote=false;
    std::uint32_t shots[kMaxMinis]{};
    unsigned victim[kMaxMinis]{};
    V laser[kMaxMinis]{};

};
Session session{};
static_assert(kMaxMinis==net::kMiniCount);

OriginShiftHook shiftWorm([](const float* off) noexcept {
    AcquireSRWLockExclusive(&stateLock);
    const V delta{off[0],off[1],off[2]};
    if(session.ride.phase!=net::Ride::idle)session.ride.position=session.ride.position+delta;
    if(session.received)session.incoming.Shift(delta);
    if(st.initialized) {
        st.spine.shift(delta);
        for(auto& mini:st.minis)if(mini.alive)mini.spine.shift(delta);
        st.breachTarget=st.breachTarget+delta;
        st.aim=st.aim+delta;
        st.safe=st.safe+delta;
        if(st.hasMouth)st.previousMouth=st.previousMouth+delta;
        if(st.digStarted)st.lastDig=st.lastDig+delta;
        for(auto& pos:st.segPos)pos=pos+delta;
        for(auto& shot:st.shots)if(shot.round)shot.prev=shot.prev+delta;
        for(unsigned i=0;i<published.count;++i)AddOffset(published.list[i].p,off);
    }
    ReleaseSRWLockExclusive(&stateLock);
});

void SpawnMini(V origin,V forward) noexcept {
    for(MiniWorm& m:st.minis) {
        if(m.alive)continue;
        m.alive=true;
        session.victim[&m-st.minis]=net::kNoPlayer;
        m.hp=1800.0f;
        m.flash=0.0f;
        m.biteCd=0.0f;
        m.phase=0.0f;
        m.dir=forward.unit();
        m.spine.start(origin,m.dir);
        return;
    }
}

void SteerToward(V& dir,V desired,float maxTurnRad) noexcept {
    const V cur=dir.unit();
    const V want=desired.unit();
    const float d=(std::clamp)(cur.dot(want),-1.0f,1.0f);
    const float angle=std::acos(d);
    if(angle<=maxTurnRad || angle<1e-4f){dir=want;return;}
    const float t=maxTurnRad/angle;
    dir=(cur*(1.0f-t)+want*t).unit();
}

// Same damage message and hit record as commander.cpp. Dispatch outside stateLock:
// native callbacks may synchronously spawn another round.
struct HitQueue {
    struct Entry { ObjRef who{}; float amount=0; V at{}; };
    Entry items[24]{};
    unsigned count=0;
    void add(const void* obj,float amount,V at){
        if(obj && count<24 && std::isfinite(amount) && amount>0)
            items[count++]={ObjRef::Of(obj),amount,at};
    }
    void deliver() const noexcept {
        constexpr unsigned char sig[]={0x48,0x89,0x5C,0x24,0x18,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x01,0x48,0x8B,0xF9};
        if(!count || !Matches(0x1DA480,sig,sizeof(sig)))return;
        for(unsigned i=0;i<count;i++){
            const auto& e=items[i];
            if(!objref::Alive(e.who))continue;
            alignas(16) unsigned char gdi[0x90]{};
            alignas(16) float record[12]={e.at.x,e.at.y,e.at.z,1,0,1};
            std::memcpy(gdi+0x30,record,16);
            Put<int>(gdi,0x24,-1);
            Put<float>(gdi,0x50,e.amount);
            Put<void*>(gdi,0x78,record);
            reinterpret_cast<bool(__fastcall*)(void*,std::uint32_t,void*)>(image+0x1DA480)(
                const_cast<void*>(e.who.obj),kMsgDamage,gdi);
        }
    }
};

V location(const void* o){
    const auto* f=reinterpret_cast<const float*>(static_cast<const unsigned char*>(o)+kPosition);
    return {f[0],f[1],f[2]};
}
V hullPoint(const fleetescort::Hull& h,V from){
    const float along=std::clamp((from.x-h.x)*h.fx+(from.z-h.z)*h.fz,-182.f,182.f);
    const float across=std::clamp((from.x-h.x)*h.fz-(from.z-h.z)*h.fx,-32.f,32.f);
    const float x=h.x+h.fx*along+h.fz*across,z=h.z+h.fz*along-h.fx*across;
    return {x,GroundAt(x,z,from.y)+14,z};
}
bool ShipTarget(V from,V& out){
    if(!fleetescort::enabled)return false;
    float best=600;
    for(const auto& h:fleetescort::hulls){
        if(h.fx*h.fx+h.fz*h.fz<.9f)continue;
        const V p=hullPoint(h,from);
        if((p-from).len()<best){best=(p-from).len();out=p;}
    }
    return best<600;
}
struct BiteScan {
    V mouth;
    HitQueue* hits;
    static void visit(void* ctx,const void* o,const float*){
        auto& b=*static_cast<BiteScan*>(ctx);
        if(!o || !Readable(o,kPosition+12) || !Readable(o,kHpMax+4) || At<unsigned char>(o,kDead))return;
        const V p=location(o);
        const float hp=At<float>(o,kHpMax);
        if(At<const void*>(o,0)==image+0x17C6900 && st.shipCd<=0 && fleetescort::enabled){
            // LandShip's own marker, not every MovingFortress on the map.
            using FindKey=const void*(*)(const void*,const wchar_t*);
            if(!reinterpret_cast<FindKey>(image+0x528A0)(static_cast<const unsigned char*>(o)+0xA0,L"edf6vc_land_battleship"))return;
            V impact;
            if(ShipTarget(b.mouth,impact) && (impact-b.mouth).len()<22 && (impact-p).len()<280){
                b.hits->add(o,hp*.075f,impact);
                QueueHitSpark(impact,true);st.shipCd=7;
            }
        }else if((b.mouth-p).len()<10 && IsPlayerClassSoldier(o) && !IsAnyPlayer(static_cast<const unsigned char*>(o)) && !At<const void*>(o,kHumanPad) && HumanOnFoot(static_cast<const unsigned char*>(o))){
            b.hits->add(o,hp*2,p);
        }
    }
};
void Dig(V mouth){
    if(st.digStarted && (mouth-st.lastDig).len()<6)return;
    int material=0;
    float y=0;
    if(!TerrainGroundAt(mouth.x,mouth.z,mouth.y,&y,&material) || std::fabs(y-mouth.y)>13)return;
    const float depth=cutDepth(mouth.y,y);
    if(depth<=0)return;
    const float centre[]={mouth.x,y,mouth.z};
    TerrainMeltAt(centre,13.f,depth,true,false,true);
    st.lastDig=mouth;st.digStarted=true;
    QueueDirtBurst({mouth.x,y,mouth.z},12);
}
bool fitVehicle(unsigned char* vehicle){
    float mid[3],half[3];
    return gravity::VehicleBox(vehicle,mid,half) && fits(half[0]*2,half[1]*2,half[2]*2);
}
bool MovePassenger(unsigned char* o,V point,bool vehicle){
    if(vehicle){
        V d=point-location(o);
        const float delta[]={d.x,d.y,d.z};
        return gravity::ShiftVehicle(o,delta);
    }
    const float p[]={point.x,point.y,point.z};
    return WarpHuman(o,p);
}
// Observe what the game actually published on the next advancing tick. A
// successful move request, or the tail's target height, cannot prove this.
// Game thread only. Do not hold the worm lock while checking terrain residency.
void ReportExit(unsigned char* human,const float* pos,bool foot,bool alive) noexcept {
    st.reportExit=false;
    const auto* actor=foot?human:At<unsigned char*>(human,kHumanVehicleCtrl-sizeof(void*));
    const bool same=(st.vehicle!=foot) && st.driver.Is(human) && objref::Exists(st.passenger) &&
                    st.passenger.Is(actor);
    float floor=0;
    const bool measured=same && StreamWorldRouteReady(pos) &&
                        MapGroundNear(pos[0],pos[2],pos[1],&floor,true) && std::isfinite(floor);
    Log("MECHWORM release actor=%s same=%d alive=%d at=(%.3f,%.3f,%.3f) measured=%d floor=%.3f",
        st.vehicle?"vehicle":"player",same,alive,pos[0],pos[1],pos[2],measured,measured?floor:0.f);
}
void Carry(unsigned char* human,V riderPos,bool foot,bool alive,V mouth,float dt,HitQueue& hits){
    auto& t=st.transit;
    auto* vehicle=foot?nullptr:At<unsigned char*>(human,kHumanVehicleCtrl-sizeof(void*));
    auto* o=foot?human:vehicle;
    if(t.held && (!alive || !st.driver.Is(human) || !objref::Alive(st.passenger) || !st.passenger.Is(o))){
        if(!session.remote && alive && foot && st.driver.Is(human))MovePassenger(human,st.safe,false);
        if(session.online){session.ride.phase=net::Ride::cancelled;session.ride.position=st.safe;session.dirty=true;}
        if(Cfg().debug)Log("MECHWORM carry cancelled: rider changed or lost");
        t.held=false;t.cooldown=6;st.lethal=false;
    }
    if(!t.held){
        t.step(dt,false);
        if(!alive || !o || BenchViewHolds(human) || st.phase==Phase::Dying || t.cooldown>0 || st.jawOpen<.55f ||
            hit(st.hasMouth?st.previousMouth:mouth,mouth,riderPos,kHeadRadius)>1 || !Readable(o,kHpMax+4))return;
        const float maxHp=At<float>(o,kHpMax);
        if(!foot && !fitVehicle(o)){
            hits.add(o,maxHp*.075f,mouth);t.cooldown=6;return;
        }
        net::Passenger ticket{};
        if(session.online) {
            unsigned char id[32]{};
            int slot=-1;
            if(!PlayerRequesterOf(human,id) || !netref::IsPlayer(id,&slot))return;
            if(!foot && (!EncodeNetRef(o,ticket.vehicle) || !netref::IsNative(ticket.vehicle)))return;
            ticket.slot=static_cast<unsigned>(slot);
        }
        if(!t.take(maxHp))return;
        if(session.online) {
            ticket.phase=net::Ride::held;
            if(!++session.rideSerial)++session.rideSerial;
            ticket.serial=session.rideSerial;
            session.ride=ticket;session.dirty=true;
        }
        st.driver=ObjRef::Of(human);st.passenger=ObjRef::Of(o);st.vehicle=!foot;st.lethal=false;
        if(Cfg().debug)Log("MECHWORM carry actor=%s object=%p",foot?"player":"vehicle",o);
        st.safe=riderPos;st.safe.y=GroundAt(riderPos.x,riderPos.z,riderPos.y)+(!foot?9.f:2.f);
        st.tailWait=0;
    }
    const V tail=st.spine.at(tailJoint);
    const V exit=tail-(st.spine.at(tailJoint-6)-tail).unit()*24;
    float floor=0;
    const bool valid=t.distance>=pathLength-6 && MapGroundNear(exit.x,exit.z,exit.y,&floor,true) && std::isfinite(floor);
    const bool clear=valid && exit.y>floor+3 && tail.y>GroundAt(tail.x,tail.z,tail.y)+3;
    if(t.distance>=pathLength)st.tailWait+=dt;
    const bool rescue=st.phase==Phase::Dying || st.tailWait>=6;
    bool exited=t.step(dt,(clear && st.tailWait>=.45f) || rescue);
    // Map the distance budget from the cutter face to the last joint.
    const float through=t.distance-28;
    V point=through<0 ? st.spine.head-st.dir*through : st.spine.at(through);
    if(!exited && clear && t.distance>=pathLength && st.tailWait<.45f){
        point=tail+(exit-tail)*(st.tailWait/.45f);
    }
    if(exited){
        point=valid?V{exit.x,floor+(foot?2.f:9.f),exit.z}:st.safe;
        st.gate=1;
    }
    if(session.online) {
        session.ride.position=point;
        if(exited){session.ride.phase=net::Ride::released;session.dirty=true;}
    }
    // The remote actor is moved and damaged only by its owning client.
    if(session.remote) {
        while(t.nextDamage()>0.f){} // Only advance the authoritative pulse counter here.
        if(session.ride.pulse!=static_cast<unsigned>(t.pulse))session.dirty=true;
        session.ride.pulse=static_cast<unsigned>(t.pulse);
        return;
    }
    if(!MovePassenger(o,point,st.vehicle)){
        if(session.online){session.ride.phase=net::Ride::cancelled;session.ride.position=st.safe;session.dirty=true;}
        const bool restored=MovePassenger(o,st.safe,st.vehicle);
        t.held=false;t.cooldown=6;exited=true;
        if(Cfg().debug)Log("MECHWORM carry failed restored=%d",restored);
    } else if(exited && Cfg().debug)st.reportExit=true;
    // The controller cannot transport a dead ragdoll. Reserve the lethal
    // point until the casualty has been placed at the exit.
    while(float damage=t.nextDamage()){
        if(!st.lethal){
            const float hp=At<float>(o,kHp);
            if(hp<=damage){st.lethal=true;damage=(std::max)(0.f,hp-1);}
            hits.add(o,damage,point);
            Log("MECHWORM swallow pulse=%d distance=%.1f amount=%.1f",t.pulse,t.distance,damage);
        }
    }
    if(session.online)session.ride.pulse=static_cast<unsigned>(t.pulse);
    if(exited && st.lethal){hits.add(o,At<float>(o,kHp)+1,point);st.lethal=false;}
}

void ProcessShots() noexcept {
    for(TrackedShot& ts:st.shots) {
        if(!ts.round)continue;
        bool keep=false;
        __try {
            unsigned char* const r=ts.round;
            if(!objref::Exists(ts.identity) || !Readable(r,kRoundCore+kCorePos+12) || At<const void*>(r,0)!=ts.vtbl) {
                ts=TrackedShot{};
                continue;
            }
            unsigned char* const core=r+kRoundCore;
            const std::uint32_t flags=At<std::uint32_t>(core,kCoreFlags);
            if(flags&kFlagDead) {
                ts=TrackedShot{};
                continue;
            }
            const V cur{At<float>(core,kCorePos),At<float>(core,kCorePos+4),At<float>(core,kCorePos+8)};
            float dmg=At<float>(core,kCoreGdiDmg);
            if(!std::isfinite(dmg) || dmg<=0.0f)dmg=40.0f;

            float bestT=2.0f;
            const V mouth=st.spine.head+st.dir*27.5f;
            const float headHit=hit(ts.prev,cur,mouth,11);
            if(headHit<=1)bestT=headHit;
            int hitSeg=-1;
            int hitMini=-1;
            for(int i=0;i<segments;++i) {
                const float rad=kSegBaseRadius*sizeAt(i);
                const float t=hit(ts.prev,cur,st.segPos[i],rad);
                if(t>=0.0f && t<=1.0f && t<bestT){bestT=t;hitSeg=i;}
            }
            for(int m=0;m<kMaxMinis;++m) {
                if(!st.minis[m].alive)continue;
                const float t=hit(ts.prev,cur,st.minis[m].spine.head,kMiniRadius);
                if(t>=0.0f && t<=1.0f && t<bestT){bestT=t;hitSeg=-1;hitMini=m;}
            }

            if(hitSeg<0 && hitMini<0 && headHit<=1){
                const bool open=st.jawOpen>.65f;
                const V contact=ts.prev+(cur-ts.prev)*headHit;
                const V arm=contact-mouth;
                const bool centre=arm.cross(st.dir).len()<4 && arm.dot(st.dir)>0;
                st.health.life-=dmg*(open?(centre?5.f:2.f):.05f);
                QueueHitSpark(contact,false);
                Put<std::uint32_t>(core,kCoreFlags,flags|kFlagDead);
                Put<std::int32_t>(core,kCoreAge,At<std::int32_t>(core,kCoreLife));
                ts=TrackedShot{};
            }else if(hitSeg>=0) {
                const bool wasIntact=st.health.plate[hitSeg]<3200.0f;
                const bool coreWasAlive=st.health.core[hitSeg]<1600.0f;
                st.health.damage(hitSeg,dmg);
                st.hitFlash[hitSeg]=0.18f;
                const bool brokeNow=(wasIntact && st.health.plate[hitSeg]>=3200.0f) ||
                                    (coreWasAlive && st.health.core[hitSeg]>=1600.0f);
                const V impact=ts.prev+(cur-ts.prev)*bestT;
                QueueHitSpark(impact,brokeNow);
                Put<std::uint32_t>(core,kCoreFlags,flags|kFlagDead);
                Put<std::int32_t>(core,kCoreAge,At<std::int32_t>(core,kCoreLife));
                ts=TrackedShot{};
            } else if(hitMini>=0) {
                MiniWorm& mw=st.minis[hitMini];
                mw.hp-=dmg;
                mw.flash=0.18f;
                const V impact=ts.prev+(cur-ts.prev)*bestT;
                QueueHitSpark(impact,mw.hp<=0.0f);
                if(mw.hp<=0.0f)mw.alive=false;
                Put<std::uint32_t>(core,kCoreFlags,flags|kFlagDead);
                Put<std::int32_t>(core,kCoreAge,At<std::int32_t>(core,kCoreLife));
                ts=TrackedShot{};
            } else {
                ts.prev=cur;
                keep=true;
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            ts=TrackedShot{};
        }
        if(!keep)ts=TrackedShot{};
    }
}

void BuildFrame(Frame& out) noexcept {
    out.count=0;
    const V headPos=st.spine.head;
    const V neckPos=st.spine.at(6.0f);
    const Basis headBasis=MakeBasis(headPos-neckPos);
    const float headFlash=st.hitFlash[0]>0.0f ? 2.0f : 1.0f;

    PushInstance(out,MakeInstance(Head,headPos,headBasis,1.0f,0.0f,0.0f,headFlash));
    PushInstance(out,MakeInstance(Disc,headPos+headBasis.fwd*27.5f,headBasis,1.0f,st.spinAngle,0.0f,1.0f));
    PushInstance(out,MakeInstance(Grinder,headPos+headBasis.fwd*17.5f,headBasis,1.0f,-st.spinAngle*1.7f,0.0f,1.0f));

    for(int j=0;j<6;++j) {
        const float roll=static_cast<float>(j)*(2.0f*kPi/6.0f);
        const float pitch=1.74533f*st.jawOpen;
        const V axis=headBasis.up*std::cos(roll+st.spinAngle)-headBasis.right*std::sin(roll+st.spinAngle);
        PushInstance(out,MakeInstance(Jaw,headPos+headBasis.fwd*29.1f+axis*10.4f,headBasis,1.0f,roll+st.spinAngle,pitch,1.0f));
    }

    for(int i=0;i<segments;++i) {
        const float d=segmentCentre(i);
        const V p=st.spine.at(d);
        const V prev=st.spine.at((std::max)(0.0f,d-4.0f));
        const V next=st.spine.at(d+4.0f);
        const Basis b=MakeBasis(prev-next);
        const float sc=sizeAt(i);
        const float fl=st.hitFlash[i]>0.0f ? 2.0f : 1.0f;
        if(st.health.plate[i]<3200.0f) {
            const Part pkind=(i%3==1) ? Drive : Plate;
            PushInstance(out,MakeInstance(pkind,p,b,sc,0.0f,0.0f,fl));
        } else {
            PushInstance(out,MakeInstance(Broken,p,b,sc,0.0f,0.0f,fl));
            if(st.health.core[i]<1600.0f) {
                const float coreW=(st.hitFlash[i]>0.0f || st.health.stagger>0.0f) ? 2.0f : 1.0f;
                PushInstance(out,MakeInstance(Core,p,b,sc,st.spinAngle*0.4f,0.0f,coreW));
            }
        }
    }

    const V tailPos=st.spine.at(tailJoint);
    const V tailPrev=st.spine.at(tailJoint-6.0f);
    const Basis tailBasis=MakeBasis(tailPrev-tailPos);
    PushInstance(out,MakeInstance(Tail,tailPos,tailBasis,0.72f,0.0f,0.0f,1.0f));
    const float gateOpen=(st.transit.held && st.transit.distance>pathLength*0.75f) || st.gate>0 ? 0.85f : 0.f;
    for(int g=0;g<6;++g) {
        const float roll=static_cast<float>(g)*(kPi/3);
        const V axis=tailBasis.up*std::cos(roll)-tailBasis.right*std::sin(roll);
        PushInstance(out,MakeInstance(Gate,tailPos+(axis*4.23f-tailBasis.fwd*14.4f)*.72f,tailBasis,0.72f,roll,-gateOpen,1.0f));
    }

    for(const MiniWorm& mw:st.minis) {
        if(!mw.alive)continue;
        const V mh=mw.spine.head;
        const Basis mb=MakeBasis(mh-mw.spine.at(1.5f));
        const float mfl=mw.flash>0.0f ? 2.0f : 1.0f;
        PushInstance(out,MakeInstance(Mini,mh,mb,1.0f,0.0f,0.0f,mfl));
        for(int t=0;t<6;++t) {
            const float roll=static_cast<float>(t)*(kPi/3);
            const V axis=mb.up*std::cos(roll)-mb.right*std::sin(roll);
            PushInstance(out,MakeInstance(Tooth,mh+mb.fwd*1.84f+axis*.88f,mb,1.0f,roll,(mw.biteCd>2.2f || mw.biteCd<.3f)?.91f:0.f,mfl));
        }
        for(int s=0;s<kMiniLinks;++s) {
            const float d=1.25f+static_cast<float>(s)*1.9f;
            if(mw.phase*22.f/3.5f<d-.85f)continue;
            const V sp=mw.spine.at(d);
            const Basis sb=MakeBasis(mw.spine.at(d-1.0f)-mw.spine.at(d+1.0f));
            PushInstance(out,MakeInstance((s%2==1) ? Fin : Link,sp,sb,1.0f,0.0f,0.0f,mfl));
        }
        const float td=11.9f;
        if(mw.phase*22.f/3.5f<td-.2f)continue;
        const V tp=mw.spine.at(td);
        const Basis tb=MakeBasis(mw.spine.at(td-1.0f)-tp);
        PushInstance(out,MakeInstance(Tip,tp,tb,1.0f,0.0f,0.0f,mfl));
    }
}
}  // namespace

void Reset() noexcept {
    AcquireSRWLockExclusive(&stateLock);
    st=WorldState{};
    session=Session{};
    replicaOnly.store(false,std::memory_order_relaxed);
    published.count=0;
    activeFlag.store(false,std::memory_order_release);
    drawnFrames.store(0,std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&stateLock);
}

bool Active() noexcept {
    return activeFlag.load(std::memory_order_acquire);
}

int TransitPulse() noexcept {
    // Read by CombinedArmsTick on this same game thread.
    return st.transit.held && !session.remote ? st.transit.pulse : 0;
}

bool Carries(const void* actor) noexcept {
    // Transit owns movement even before the first damage pulse. Check the
    // live object's control block, not just the address saved on intake.
    if(!st.transit.held)return false;
    return st.passenger.Is(actor) || st.driver.Is(actor);
}

void Snapshot(Frame& frame) noexcept {
    AcquireSRWLockShared(&stateLock);
    frame=published;
    ReleaseSRWLockShared(&stateLock);
}

void Drawn() noexcept {
    drawnFrames.fetch_add(1,std::memory_order_relaxed);
}

void Shot(unsigned char* round) noexcept {
    if(!round || !Active())return;
    const void* vtbl=nullptr;
    V pos{};
    __try {
        if(!Readable(round,kRoundCore+kCorePos+12) || !gravity::IsA(round,0x2022E80))return;
        vtbl=At<const void*>(round,0);
        unsigned char* const core=round+kRoundCore;
        const int team=At<int>(core,0xA00);
        if((team!=0 && team!=2) || (At<std::uint32_t>(core,kCoreFlags)&kFlagDead))return;
        pos={At<float>(core,kCorePos),At<float>(core,kCorePos+4),At<float>(core,kCorePos+8)};
    } __except(EXCEPTION_EXECUTE_HANDLER) { return; }

    AcquireSRWLockExclusive(&stateLock);
    if(replicaOnly.load(std::memory_order_relaxed)){ReleaseSRWLockExclusive(&stateLock);return;}
    TrackedShot& slot=st.shots[st.shotCursor];
    slot.round=round;
    slot.vtbl=vtbl;
    slot.identity=ObjRef::Of(round);
    slot.prev=pos;
    st.shotCursor=(st.shotCursor+1)%kMaxTrackedShots;
    ReleaseSRWLockExclusive(&stateLock);
}

void Tick(unsigned char* human,const float* pos,bool foot,bool alive) noexcept {
    if(!human || !pos || !std::isfinite(pos[0]+pos[1]+pos[2]))return;
    const ULONGLONG now=GameMs();
    const bool paused=GamePaused();
    const V playerPos{pos[0],pos[1],pos[2]};
    if(st.reportExit && !paused && now>st.lastMs)ReportExit(human,pos,foot,alive);
    HitQueue hits{};

    AcquireSRWLockExclusive(&stateLock);
    if(!st.initialized) {
        if(!alive) {
            ReleaseSRWLockExclusive(&stateLock);
            return;
        }
        st=WorldState{};
        st.initialized=true;
        st.lastMs=now;
        st.phase=Phase::Burrow;
        const float startX=playerPos.x+240.0f;
        const float startZ=playerPos.z+120.0f;
        const float g=GroundAt(startX,startZ,playerPos.y);
        st.dir=(V{playerPos.x-startX,0.0f,playerPos.z-startZ}).unit();
        st.spine.start(V{startX,g-28.0f,startZ},st.dir);
        for(int i=0;i<segments;++i)st.segPos[i]=st.spine.at(segmentCentre(i));
        BuildFrame(published);
        activeFlag.store(true,std::memory_order_release);
        Log("MECHWORM spawned at (%.0f, %.0f, %.0f)",startX,g-28.0f,startZ);
        ReleaseSRWLockExclusive(&stateLock);
        return;
    }

    if(!activeFlag.load(std::memory_order_relaxed)) {
        ReleaseSRWLockExclusive(&stateLock);
        return;
    }

    float dt=0.0f;
    if(!paused && now>st.lastMs) {
        dt=static_cast<float>(now-st.lastMs)*0.001f;
        if(dt>0.1f)dt=0.1f;
    }
    st.lastMs=now;

    if(dt>0.0f && drawnFrames.load(std::memory_order_relaxed)) {
        st.shipCd-=dt;st.scan-=dt;st.gate-=dt;
        st.phaseTime+=dt;
        st.spinAngle+=dt*(st.health.stagger>0.0f ? 1.5f : 5.2f);
        if(st.health.stagger>0.0f)st.health.stagger=(std::max)(0.0f,st.health.stagger-dt);
        if(st.health.combo>0.0f)st.health.combo=(std::max)(0.0f,st.health.combo-dt);
        for(float& fl:st.hitFlash)if(fl>0.0f)fl=(std::max)(0.0f,fl-dt);

        const float groundY=GroundAt(st.spine.head.x,st.spine.head.z,playerPos.y);
        const bool above=st.spine.head.y>groundY-2.0f;
        if(above!=st.wasAboveGround) {
            QueueDirtBurst(V{st.spine.head.x,groundY+2.0f,st.spine.head.z},18.0f);
            st.wasAboveGround=above;
        }

        if(st.health.life<=0.0f && st.phase!=Phase::Dying) {
            st.phase=Phase::Dying;
            st.phaseTime=0.0f;
            for(int i=0;i<segments;i+=4)QueueHitSpark(st.segPos[i],true);
            Log("MECHWORM defeated");
        }

        V focus=st.transit.held?st.safe:playerPos;
        if(st.passes%3==1 && !st.transit.held)ShipTarget(st.spine.head,focus);
        V goal=focus;
        float speed=34.0f*st.health.speed();
        float turnRate=0.95f;

        switch(st.phase) {
        case Phase::Burrow: {
            speed=28.0f*st.health.speed()*st.health.drill();
            goal=V{focus.x,groundY-26.0f,focus.z};
            const float horiz=std::hypot(focus.x-st.spine.head.x,focus.z-st.spine.head.z);
            if(horiz<135.0f && st.phaseTime>3.5f) {
                st.phase=Phase::Breach;
                st.phaseTime=0.0f;
                st.aim=focus;
                st.breachTarget=focus+(focus-st.spine.head).unit()*110.f;
            }
            break;
        }
        case Phase::Breach: {
            speed=42.0f*st.health.speed();
            turnRate=1.25f;
            goal=(st.aim-st.spine.head).dot(st.dir)>18 ? st.aim : st.breachTarget;
            if((st.breachTarget-st.spine.head).len()<28.0f || st.phaseTime>4.5f) {
                st.phase=Phase::Dive;
                st.phaseTime=0.0f;
            }
            break;
        }
        case Phase::Dive: {
            speed=38.0f*st.health.speed();
            goal=V{st.spine.head.x+st.dir.x*30,groundY-32.0f,st.spine.head.z+st.dir.z*30};
            if(st.spine.head.y<groundY-20.0f && st.phaseTime>2.0f) {
                ++st.passes;st.phase=Phase::Burrow;
                st.phaseTime=0.0f;
            }
            break;
        }
        case Phase::Dying: {
            speed=18.0f;
            goal=V{st.spine.head.x+st.dir.x*40.0f,groundY-90.0f,st.spine.head.z+st.dir.z*40.0f};
            if(st.phaseTime>6.0f && !st.transit.held) {
                session.dirty=true;
                published.count=0;
                activeFlag.store(false,std::memory_order_release);
                ReleaseSRWLockExclusive(&stateLock);
                return;
            }
            break;
        }
        }

        if(st.transit.held && st.phase!=Phase::Dying){
            goal=st.spine.head+V{st.dir.x*90,groundY+36-st.spine.head.y,st.dir.z*90};
            speed=(std::max)(speed,38.f);
        }
        SteerToward(st.dir,goal-st.spine.head,turnRate*dt);
        st.spine.step(st.spine.head+st.dir*(speed*dt));

        const float headDist=(playerPos-st.spine.head).len();
        const float targetJaw=(st.health.stagger>0 || st.phase==Phase::Breach || headDist<60.0f) ? 1.0f : 0.15f;
        st.jawOpen+=(targetJaw-st.jawOpen)*(std::min)(1.0f,dt*4.0f);

        for(int i=0;i<segments;++i)st.segPos[i]=st.spine.at(segmentCentre(i));

        const V mouth=st.spine.head+st.dir*27.5f;
        if(st.phase!=Phase::Dying){
            Dig(mouth);
            if(st.scan<=0 && st.jawOpen>.55f){
                BiteScan b{mouth,&hits};
                VisitEnemiesOf(1,BiteScan::visit,&b);st.scan=.12f;
            }
        }
        Carry(human,playerPos,foot,alive,mouth,dt,hits);
        st.previousMouth=mouth;st.hasMouth=true;
        // Broods are housed in the plate; destroying the exposed core
        // before the next launch cancels the remaining drones.
        for(int i=0;i<segments && st.phase!=Phase::Dying;i++){
            if(st.health.plate[i]<3200 || st.health.core[i]>=1600 || st.launched[i]>=3)continue;
            st.emerge[i]+=dt;
            if(st.emerge[i]<.55f+.9f*st.launched[i])continue;
            const float d=segmentCentre(i);
            const Basis b=MakeBasis(st.spine.at(d-2)-st.spine.at(d+2));
            const int slot=st.launched[i]++-1;
            const float ang=slot*1.0123f;
            const V radial=b.up*std::cos(ang)-b.right*std::sin(ang);
            SpawnMini(st.segPos[i]+(b.fwd*(3.45f*slot)+radial*9.8f)*sizeAt(i),radial);
        }
        for(MiniWorm& mw:st.minis) {
            if(!mw.alive)continue;
            if(mw.flash>0.0f)mw.flash=(std::max)(0.0f,mw.flash-dt);
            if(mw.biteCd>0.0f)mw.biteCd=(std::max)(0.0f,mw.biteCd-dt);
            mw.phase+=dt*3.5f;
            const float mg=GroundAt(mw.spine.head.x,mw.spine.head.z,playerPos.y);
            const V target{playerPos.x,(std::max)(playerPos.y+1.2f,mg+1.5f)+std::sin(mw.phase)*2.5f,playerPos.z};
            if(mw.phase>2.6f)SteerToward(mw.dir,target-mw.spine.head,2.4f*dt);
            mw.spine.step(mw.spine.head+mw.dir*(22.0f*dt));
            if(alive && !st.transit.held && mw.phase>4 && mw.biteCd<=0 && (playerPos-mw.spine.head).len()<110){
                V from=mw.spine.head+mw.dir*1.12f;
                V end=from+mw.dir*110;
                gpufx::shapes::Beam beam{};
                std::memcpy(beam.from,&from,12);std::memcpy(beam.to,&end,12);
                beam.radius=.19f;beam.color[0]=1;beam.color[1]=.07f;beam.color[2]=.01f;
                beam.env={.22f,.02f,.09f};gpufx::shapes::Spawn(beam);
                const bool struck=foot && hit(from,end,playerPos+V{0,1,0},1.4f)<=1;
                if(session.online) {
                    const auto index=&mw-st.minis;
                    if(!++session.shots[index])++session.shots[index];
                    session.laser[index]=mw.dir;
                    session.victim[index]=struck && session.remote && session.targetSlot>=0 ?
                        static_cast<unsigned>(session.targetSlot) : net::kNoPlayer;
                    session.dirty=true;
                }
                if(struck && !session.remote)hits.add(human,80,playerPos);
                mw.biteCd=2.6f;
            }
        }

        ProcessShots();
    }

    BuildFrame(published);
    ReleaseSRWLockExclusive(&stateLock);
    hits.deliver();
}
namespace {
struct Candidates {
    int previous=-1;
    int slot=-1;
    unsigned char* human=nullptr;
    void Consider(const void* actor) noexcept {
        auto* const h=static_cast<unsigned char*>(const_cast<void*>(actor));
        if(!IsPlayerClassSoldier(h) || !IsAnyPlayer(h) || !Readable(h,kHumanVehicleCtrl+8) || h[kDead])return;
        unsigned char id[32]{};
        int candidate=-1;
        if(!PlayerRequesterOf(h,id) || !netref::IsPlayer(id,&candidate))return;
        const auto rank=[&](int s){return s>previous ? s : s+netref::kPlayerSlots;};
        if(!human || rank(candidate)<rank(slot)){slot=candidate;human=h;}
    }
    static void Visit(void* ctx,const void* actor,const float*) noexcept {
        static_cast<Candidates*>(ctx)->Consider(actor);
    }
};

void PublishPose(ULONGLONG now) noexcept {
    if(!st.initialized || (!session.dirty && now-session.lastSend<50))return;
    if(!session.origin)session.origin=plugin_net::NewOrigin();
    net::Pose p{};
    p.origin=session.origin;
    if(!++session.seq)++session.seq;
    p.seq=session.seq;
    p.live=Active();
    p.spin=st.spinAngle;p.jaw=st.jawOpen;
    p.stagger=st.health.stagger>0;
    p.gate=st.gate>0 || (st.transit.held && st.transit.distance>pathLength*.75f);
    p.spine=st.spine;p.ride=session.ride;
    for(int i=0;i<segments;i++) {
        if(st.health.plate[i]>=3200)p.broken|=1u<<i;
        if(st.health.core[i]>=1600)p.cores|=1u<<i;
        if(st.hitFlash[i]>0)p.flash|=1u<<i;
    }
    for(int i=0;i<kMaxMinis;++i) {
        const auto& m=st.minis[i];
        auto& q=p.mini[i];
        if(!m.alive)continue;
        q.shot=session.shots[i];q.victim=q.shot?session.victim[i]:net::kNoPlayer;
        if(q.shot)q.direction=session.laser[i];
        q.live=true;q.spine=m.spine;q.phase=m.phase;q.flash=m.flash>0;q.bite=m.biteCd;
    }
    unsigned char bytes[net::kPayload];
    const auto size=net::Encode(p,bytes,sizeof(bytes));
    if(!size)return;
    // Reliable intake, damage boundaries and terminal events. Every
    // subsequent snapshot also includes the cumulative pulse count.
    if(session.dirty)session.dirty=plugin_net::Broadcast(bytes,size)!=plugin_net::PeerCount();
    else plugin_net::BroadcastState(plugin_net::StateKey(plugin_net::StateStream::wormPose,0),bytes,size);
    session.lastSend=now;
}

void ReleaseReplica() noexcept {
    if(!st.transit.held)return;
    st.transit.held=false;
    if(objref::Alive(st.driver) && objref::Alive(st.passenger) && st.driver.Is(PlayerHuman())) {
        auto* h=const_cast<unsigned char*>(static_cast<const unsigned char*>(st.driver.obj));
        auto* o=HumanOnFoot(h)?h:At<unsigned char*>(h,kHumanVehicleCtrl-sizeof(void*));
        if(st.passenger.Is(o) && (!st.vehicle || IsOnlineAuthority(o)))MovePassenger(o,st.safe,st.vehicle);
    }
    session.ended=true;
}

void FollowRide(const net::Passenger& a,unsigned char* human,bool foot,bool alive,HitQueue& hits) noexcept {
    unsigned char id[32]{};
    int slot=-1;
    if(!alive || !PlayerRequesterOf(human,id) || !netref::IsPlayer(id,&slot) ||
       a.slot!=static_cast<unsigned>(slot) || a.phase==net::Ride::cancelled || a.phase==net::Ride::idle) {
        ReleaseReplica();return;
    }
    if(a.serial!=session.rideSerial) {
        if(!net::Newer(a.serial,session.rideSerial))return;
        ReleaseReplica();
        session.rideSerial=a.serial;session.ended=false;
        // Never apply a former occupant's terminal record on late join.
        if(a.phase!=net::Ride::held){session.ended=true;return;}
    }
    if(session.ended)return;
    auto* o=foot?human:At<unsigned char*>(human,kHumanVehicleCtrl-sizeof(void*));
    unsigned char vehicle[32]{};
    if(!o || !Readable(o,kHp+4) || foot!=netref::IsNone(a.vehicle) ||
       (!foot && (!IsOnlineAuthority(o) || !EncodeNetRef(o,vehicle) || std::memcmp(a.vehicle,vehicle,32)))) {
        ReleaseReplica();session.ended=true;return;
    }
    auto& t=st.transit;
    if(!t.held) {
        t=Transit{};
        if(!t.take(At<float>(o,kHpMax))){session.ended=true;return;}
        st.driver=ObjRef::Of(human);st.passenger=ObjRef::Of(o);st.vehicle=!foot;
        st.safe=location(o);st.lethal=false;
        if(Cfg().debug)Log("MECHWORM carry actor=%s object=%p",foot?"player":"vehicle",o);
    }
    if(!st.driver.Is(human) || !st.passenger.Is(o) || !objref::Alive(st.passenger) ||
       !MovePassenger(o,a.position,!foot)) {ReleaseReplica();return;}
    float hp=At<float>(o,kHp);
    while(static_cast<unsigned>(t.pulse)<a.pulse) {
        const float amount=net::ConsumePulse(t,a.pulse,hp,st.lethal);
        hits.add(o,amount,a.position);
        if(Cfg().debug)Log("MECHWORM swallow pulse=%d distance=%.1f amount=%.1f",t.pulse,crushAt[t.pulse-1],amount);
    }
    if(a.phase==net::Ride::released) {
        if(st.lethal)hits.add(o,hp+1,a.position);
        t.held=false;session.ended=true;st.reportExit=Cfg().debug;
    }
}

void Replica(unsigned char* human,const float* pos,bool foot,bool alive,ULONGLONG now) noexcept {
    if(st.reportExit && !GamePaused())ReportExit(human,pos,foot,alive);
    if(!session.lastReceive || now-session.lastReceive>1500) {
        session.received=false;
        ReleaseReplica();
        activeFlag.store(false,std::memory_order_release);
        AcquireSRWLockExclusive(&stateLock);
        published.count=0;
        ReleaseSRWLockExclusive(&stateLock);
        return;
    }
    if(!session.received)return;
    session.received=false;
    const auto& p=session.incoming;
    HitQueue hits{};
    FollowRide(p.ride,human,foot,alive,hits);
    unsigned char local[32]{};
    int slot=-1;
    if(alive && foot && PlayerRequesterOf(human,local))netref::IsPlayer(local,&slot);
    for(int i=0;i<kMaxMinis;++i) {
        const auto& m=p.mini[i];
        if(!m.live || !net::Newer(m.shot,session.shots[i]))continue;
        session.shots[i]=m.shot;
        if(m.bite<2.1f || !p.live)continue;
        const V from=m.spine.head+m.direction*1.12f;
        const V end=from+m.direction*110;
        gpufx::shapes::Beam beam{};
        std::memcpy(beam.from,&from,12);std::memcpy(beam.to,&end,12);
        beam.radius=.19f;beam.color[0]=1;beam.color[1]=.07f;beam.color[2]=.01f;
        beam.env={.22f,.02f,.09f};gpufx::shapes::Spawn(beam);
        if(slot>=0 && m.victim==static_cast<unsigned>(slot))hits.add(human,80,location(human));
    }
    AcquireSRWLockExclusive(&stateLock);
    st.initialized=true;st.spine=p.spine;st.spinAngle=p.spin;st.jawOpen=p.jaw;
    st.gate=p.gate?1.f:0.f;st.health.stagger=p.stagger?1.f:0.f;
    for(int i=0;i<segments;++i) {
        if(st.hitFlash[i]<=0 && (p.flash&(1u<<i))) {
            const bool broke=((p.broken&(1u<<i)) && st.health.plate[i]<3200.f) ||
                             ((p.cores&(1u<<i)) && st.health.core[i]<1600.f);
            QueueHitSpark(st.spine.at(segmentCentre(i)),broke);
        }
        st.health.plate[i]=(p.broken&(1u<<i))?3200.f:0.f;
        st.health.core[i]=(p.cores&(1u<<i))?1600.f:0.f;
        st.hitFlash[i]=(p.flash&(1u<<i))?.18f:0.f;
    }
    for(int i=0;i<kMaxMinis;++i) {
        auto& m=st.minis[i];
        const auto& q=p.mini[i];
        m.alive=q.live;
        if(!m.alive)continue;
        m.spine=q.spine;m.phase=q.phase;m.flash=q.flash?.18f:0.f;m.biteCd=q.bite;
    }
    if(p.live)BuildFrame(published);
    else published.count=0;
    activeFlag.store(p.live,std::memory_order_release);
    ReleaseSRWLockExclusive(&stateLock);
    hits.deliver();
}
} // namespace

bool IsPose(const void* data,std::size_t size) noexcept {return net::Packet(data,size);}
void Receive(const void* data,std::size_t size) noexcept {
    if(!plugin_net::Ready() || plugin_net::Host())return;
    net::Pose p{};
    if(!net::Decode(data,size,p))return;
    if(session.online && session.host)OnlineReset();
    if(!net::AcceptPose(session.origin,session.seq,p))return;
    if(!session.online)Reset();
    session.online=true;session.origin=p.origin;session.seq=p.seq;
    session.lastReceive=GetTickCount64();session.incoming=p;session.received=true;
}
void OnlineReset() noexcept {
    if(!session.online)return;
    if(!session.host)ReleaseReplica();
    Reset();
}
void OnlineTick(unsigned char* human,const float* pos,bool foot,bool alive) noexcept {
    if(!plugin_net::Ready()){OnlineReset();return;}
    const bool host=plugin_net::Host();
    if(session.online && session.host!=host)OnlineReset();
    if(!session.online){Reset();session.online=true;session.host=host;}
    const auto now=GetTickCount64();
    if(!host){
        replicaOnly.store(true,std::memory_order_relaxed);
        Replica(human,pos,foot,alive,now);return;
    }
    if(!st.transit.held && (session.pass!=st.passes || !objref::Alive(session.target))) {
        Candidates choice{};
        choice.previous=session.targetSlot;
        choice.Consider(human);
        VisitEnemiesOf(1,Candidates::Visit,&choice);
        session.target=choice.human ? ObjRef::Of(choice.human) : ObjRef{};
        session.targetSlot=choice.slot;session.pass=st.passes;
    }
    auto* target=human;
    if(objref::Alive(session.target))target=const_cast<unsigned char*>(static_cast<const unsigned char*>(session.target.obj));
    session.remote=target!=human;
    if(session.remote) {
        foot=HumanOnFoot(target);alive=!target[kDead] && At<float>(target,kHp)>0;
        const auto* actor=foot?target:At<const unsigned char*>(target,kHumanVehicleCtrl-sizeof(void*));
        if(actor && Readable(actor,kPosition+12))pos=reinterpret_cast<const float*>(actor+kPosition);
        else alive=false;
    }
    Tick(target,pos,foot,alive);
    PublishPose(now);
}

}  // namespace crew::worm
