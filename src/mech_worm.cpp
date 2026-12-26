// Procedural mechanical sandworm boss for single-player Combined Arms (mech_worm.h, mech_worm_logic.h).
// Driven on the game thread from CombinedArmsTick; published as an Instance snapshot read on the render thread
// by gpufx_gpu.cpp (mech_worm_gpu.inc). Player projectiles are registered from damagestats.cpp SpawnHook.
#include "mech_worm.h"
#include "origin_shift.h"
#include "mech_worm_logic.h"
#include "edf_layout.h"
#include "gpufx/gpufx.h"
#include "gpufx/gpufx_blastmodel.h"
#include "heli.h"
#include "memory.h"
#include "plugin_log.h"
#include "scene.h"
#include "sidecar.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew::worm {
namespace {
constexpr float kPi=3.14159265358979323846f;
constexpr float kSegStep=13.5f;
constexpr float kFirstSegDist=18.0f;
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
    b.right=ref.cross(b.fwd).unit();
    b.up=b.fwd.cross(b.right).unit();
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
    float miniSpawnTimer=12.0f;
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
std::atomic<bool> activeFlag{false};
std::atomic<std::uint64_t> drawnFrames{0};
WorldState st{};
Frame published{};
OriginShiftHook shiftWorm([](const float* off) noexcept {
    AcquireSRWLockExclusive(&stateLock);
    if(st.initialized) {
        const V delta{off[0],off[1],off[2]};
        const auto moveSpine=[&](Spine& spine) {
            spine.head=spine.head+delta;
            for(auto& point:spine.trail)point=point+delta;
        };
        moveSpine(st.spine);
        for(auto& mini:st.minis)if(mini.alive)moveSpine(mini.spine);
        st.breachTarget=st.breachTarget+delta;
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

void ApplyPlayerDamage(unsigned char* human,float dmg) noexcept {
    if(!human || dmg<=0.0f)return;
    __try {
        if(!Readable(human,kHp+4))return;
        const float hp=At<float>(human,kHp);
        const float next=(std::max)(0.0f,hp-dmg);
        Put<float>(human,kHp,next);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

void ProcessShots() noexcept {
    for(TrackedShot& ts:st.shots) {
        if(!ts.round)continue;
        bool keep=false;
        __try {
            unsigned char* const r=ts.round;
            if(!Readable(r,kRoundCore+kCorePos+12) || At<const void*>(r,0)!=ts.vtbl) {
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

            if(hitSeg>=0) {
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
    PushInstance(out,MakeInstance(Disc,headPos+headBasis.fwd*24.0f,headBasis,1.0f,st.spinAngle,0.0f,1.0f));
    PushInstance(out,MakeInstance(Grinder,headPos+headBasis.fwd*17.5f,headBasis,1.0f,-st.spinAngle*1.7f,0.0f,1.0f));

    for(int j=0;j<6;++j) {
        const float roll=static_cast<float>(j)*(2.0f*kPi/6.0f);
        const float pitch=0.12f+0.55f*st.jawOpen;
        PushInstance(out,MakeInstance(Jaw,headPos+headBasis.fwd*22.0f,headBasis,1.0f,roll,pitch,1.0f));
    }

    for(int i=0;i<segments;++i) {
        const float d=kFirstSegDist+static_cast<float>(i)*kSegStep;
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

    const V tailPos=st.spine.at(pathLength);
    const V tailPrev=st.spine.at(pathLength-6.0f);
    const Basis tailBasis=MakeBasis(tailPrev-tailPos);
    PushInstance(out,MakeInstance(Tail,tailPos,tailBasis,0.72f,0.0f,0.0f,1.0f));
    const float gateOpen=st.transit.held && st.transit.distance>pathLength*0.75f ? 0.85f : 0.12f;
    for(int g=0;g<4;++g) {
        const float roll=static_cast<float>(g)*(0.5f*kPi);
        PushInstance(out,MakeInstance(Gate,tailPos-tailBasis.fwd*14.0f,tailBasis,0.72f,roll,-gateOpen,1.0f));
    }

    for(const MiniWorm& mw:st.minis) {
        if(!mw.alive)continue;
        const V mh=mw.spine.head;
        const Basis mb=MakeBasis(mh-mw.spine.at(1.5f));
        const float mfl=mw.flash>0.0f ? 2.0f : 1.0f;
        PushInstance(out,MakeInstance(Mini,mh,mb,1.0f,0.0f,0.0f,mfl));
        for(int t=0;t<4;++t) {
            const float roll=static_cast<float>(t)*(0.5f*kPi);
            PushInstance(out,MakeInstance(Tooth,mh+mb.fwd*1.4f,mb,1.0f,roll,0.28f,mfl));
        }
        for(int s=0;s<kMiniLinks;++s) {
            const float d=2.0f+static_cast<float>(s)*1.8f;
            const V sp=mw.spine.at(d);
            const Basis sb=MakeBasis(mw.spine.at(d-1.0f)-mw.spine.at(d+1.0f));
            PushInstance(out,MakeInstance((s%2==1) ? Fin : Link,sp,sb,1.0f,0.0f,0.0f,mfl));
        }
        const float td=2.0f+static_cast<float>(kMiniLinks)*1.8f;
        const V tp=mw.spine.at(td);
        const Basis tb=MakeBasis(mw.spine.at(td-1.0f)-tp);
        PushInstance(out,MakeInstance(Tip,tp,tb,1.0f,0.0f,0.0f,mfl));
    }
}
}  // namespace

void Reset() noexcept {
    AcquireSRWLockExclusive(&stateLock);
    st=WorldState{};
    published.count=0;
    activeFlag.store(false,std::memory_order_release);
    drawnFrames.store(0,std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&stateLock);
}

bool Active() noexcept {
    return activeFlag.load(std::memory_order_acquire);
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
        if(!Readable(round,kRoundCore+kCorePos+12))return;
        vtbl=At<const void*>(round,0);
        unsigned char* const core=round+kRoundCore;
        if(At<std::uint32_t>(core,kCoreFlags)&kFlagDead)return;
        pos={At<float>(core,kCorePos),At<float>(core,kCorePos+4),At<float>(core,kCorePos+8)};
    } __except(EXCEPTION_EXECUTE_HANDLER) { return; }

    AcquireSRWLockExclusive(&stateLock);
    TrackedShot& slot=st.shots[st.shotCursor];
    slot.round=round;
    slot.vtbl=vtbl;
    slot.prev=pos;
    st.shotCursor=(st.shotCursor+1)%kMaxTrackedShots;
    ReleaseSRWLockExclusive(&stateLock);
}

void Tick(unsigned char* human,const float* pos,bool foot,bool alive) noexcept {
    if(!human || !pos)return;
    const ULONGLONG now=GameMs();
    const bool paused=GamePaused();
    const V playerPos{pos[0],pos[1],pos[2]};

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
        for(int i=0;i<segments;++i)st.segPos[i]=st.spine.at(kFirstSegDist+static_cast<float>(i)*kSegStep);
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

    if(dt>0.0f) {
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

        V goal=playerPos;
        float speed=34.0f*st.health.speed();
        float turnRate=0.95f;

        switch(st.phase) {
        case Phase::Burrow: {
            speed=28.0f*st.health.speed()*st.health.drill();
            goal=V{playerPos.x,groundY-26.0f,playerPos.z};
            const float horiz=std::hypot(playerPos.x-st.spine.head.x,playerPos.z-st.spine.head.z);
            if(horiz<135.0f && st.phaseTime>3.5f) {
                st.phase=Phase::Breach;
                st.phaseTime=0.0f;
                st.breachTarget=V{playerPos.x,groundY+48.0f,playerPos.z};
            }
            break;
        }
        case Phase::Breach: {
            speed=42.0f*st.health.speed();
            turnRate=1.25f;
            goal=st.breachTarget;
            if((st.breachTarget-st.spine.head).len()<28.0f || st.phaseTime>4.5f) {
                st.phase=Phase::Dive;
                st.phaseTime=0.0f;
            }
            break;
        }
        case Phase::Dive: {
            speed=38.0f*st.health.speed();
            goal=V{playerPos.x,groundY-32.0f,playerPos.z};
            if(st.spine.head.y<groundY-20.0f && st.phaseTime>2.0f) {
                st.phase=Phase::Burrow;
                st.phaseTime=0.0f;
            }
            break;
        }
        case Phase::Dying: {
            speed=18.0f;
            goal=V{st.spine.head.x+st.dir.x*40.0f,groundY-90.0f,st.spine.head.z+st.dir.z*40.0f};
            if(st.phaseTime>6.0f) {
                published.count=0;
                activeFlag.store(false,std::memory_order_release);
                ReleaseSRWLockExclusive(&stateLock);
                return;
            }
            break;
        }
        }

        SteerToward(st.dir,goal-st.spine.head,turnRate*dt);
        st.spine.step(st.spine.head+st.dir*(speed*dt));

        const float headDist=(playerPos-st.spine.head).len();
        const float targetJaw=(st.phase==Phase::Breach || headDist<60.0f) ? 1.0f : 0.15f;
        st.jawOpen+=(targetJaw-st.jawOpen)*(std::min)(1.0f,dt*4.0f);

        for(int i=0;i<segments;++i)st.segPos[i]=st.spine.at(kFirstSegDist+static_cast<float>(i)*kSegStep);

        // Swallow / transit channel for on-foot player when bitten by the head.
        if(st.phase!=Phase::Dying && alive && foot && !st.transit.held && headDist<kHeadRadius) {
            if(st.transit.take()) {
                float maxHp=1000.0f;
                __try {
                    if(Readable(human,kHpMax+4))maxHp=At<float>(human,kHpMax);
                } __except(EXCEPTION_EXECUTE_HANDLER) {}
                ApplyPlayerDamage(human,biteDamage(maxHp));
            }
        }
        if(st.transit.held) {
            const V tailP=st.spine.at(pathLength);
            const float tailG=GroundAt(tailP.x,tailP.z,tailP.y);
            const bool clear=tailP.y>tailG+4.0f;
            const bool exited=st.transit.step(dt,clear);
            if(alive) {
                V warpP=st.spine.at(st.transit.distance);
                if(exited) {
                    const V tailDir=(st.spine.at(pathLength-6.0f)-tailP).unit();
                    warpP=tailP-tailDir*18.0f;
                    const float ejG=GroundAt(warpP.x,warpP.z,warpP.y);
                    if(warpP.y<ejG+2.5f)warpP.y=ejG+2.5f;
                }
                const float wp[3]={warpP.x,warpP.y,warpP.z};
                WarpHuman(human,wp);
            } else {
                st.transit.held=false;
            }
        }

        // Mini-worm swarm management.
        if(st.phase!=Phase::Dying) {
            st.miniSpawnTimer-=dt;
            if(st.miniSpawnTimer<=0.0f) {
                st.miniSpawnTimer=18.0f;
                const V tailP=st.spine.at(pathLength);
                const float tg=GroundAt(tailP.x,tailP.z,playerPos.y);
                SpawnMini(V{tailP.x,(std::max)(tailP.y,tg+2.0f),tailP.z},playerPos-tailP);
            }
        }
        for(MiniWorm& mw:st.minis) {
            if(!mw.alive)continue;
            if(mw.flash>0.0f)mw.flash=(std::max)(0.0f,mw.flash-dt);
            if(mw.biteCd>0.0f)mw.biteCd=(std::max)(0.0f,mw.biteCd-dt);
            mw.phase+=dt*3.5f;
            const float mg=GroundAt(mw.spine.head.x,mw.spine.head.z,playerPos.y);
            const V target{playerPos.x,(std::max)(playerPos.y+1.2f,mg+1.5f)+std::sin(mw.phase)*2.5f,playerPos.z};
            SteerToward(mw.dir,target-mw.spine.head,2.4f*dt);
            mw.spine.step(mw.spine.head+mw.dir*(22.0f*dt));
            if(alive && mw.biteCd<=0.0f && (playerPos-mw.spine.head).len()<kMiniRadius+1.2f) {
                ApplyPlayerDamage(human,80.0f);
                mw.biteCd=1.8f;
            }
        }

        ProcessShots();
    }

    BuildFrame(published);
    ReleaseSRWLockExclusive(&stateLock);
}
}  // namespace crew::worm
