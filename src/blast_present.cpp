// The explosion model's travel as shown and felt (docs/plans/plan-2026-12-16-explosion-model.md §8; the pure half
// blast_present_logic.h, tests/blast_present_logic_test.cpp; the sound's half is blastsound.cpp, which reads the same
// first arrival, blast_propagation.h BlastArrivalAt).
//
// The stock's burst effects (EffectGenUtil::Explosion 0x2E5ED0, Explosion_Big 0x2E7A30) shake the camera through one
// call, 0x104C00 (the position, the strength, the range 800 x its 3rd argument, 1): a camera event 0x10000020 whose
// handler (0x1042B0) keeps the largest of "strength less distance / range" in the camera's shake (camera+0x270). The two
// effects' calls (0x2E6262, 0x2E7AB1) are chained to this module: with the model in effect the call is not made; the
// burst is kept (its centre, a stock radius read back from the strength: blast_present_logic.h StockRadiusOfShake) and
//   - when its front reaches the camera (blast_propagation.h BlastArrivalAt: the traced first arrival, later and weaker
//     round cover; a burst whose wave hit nothing is traced on request, RequestBlastTrace), one 0x104C00 is made at the camera with the strength the wave there has (ShakeStrength: its peak overpressure
//     and impulse): far off the flash comes first, then the sound, then the shake;
//   - each frame, a charge big enough (RingWanted) has its ring of puffs moved out to the front's real radius
//     (FrontRadius, the same table): gpufx::QueueShockRing, a dust ring too while the burst is low.
// Model off: the call is made as it was. Only this machine's own effects call these sites: no message.
// Threads: both sites are reached only from the game thread (the burst effects' callers are bullets' slot 5, slot 18 / 48
// from the damage settles of objects' slot 4 / 5, the mission script; Havok's contact callbacks only queue damage:
// docs/re/explosion-re.md §10). Keep still casts nothing: the ground under a burst is looked for by the tick.
#include "blast_present.h"
#include "blast_present_logic.h"
#include "blast_propagation.h"
#include "edf_layout.h"
#include "gpufx/gpufx.h"
#include "gpufx/gpufx_shockring.h"
#include "heli.h"
#include "host_settings.h"
#include "memory.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "scene.h"
#include "sound.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew {
namespace {
constexpr unsigned kShakeCall=0x104C00;            // (const float pos[4], strength, range scale, 1)
constexpr unsigned kExplosionSite=0x2E6262,kBigSite=0x2E7AB1;
// The code as read: the flag and call of each site (mov r9d,1 ... call), the bytes before the call's range load.
constexpr unsigned char kFlagSig[]={0x41,0xB9,0x01,0x00,0x00,0x00};   // 0x2E6251 / 0x2E7AA4
constexpr unsigned kExplosionFlag=0x2E6251,kBigFlag=0x2E7AA4;
constexpr float kLeastRadius=0.5f;     // a burst this small (stock radius, m) keeps its stock shake
constexpr int kMostBursts=32;
constexpr double kMostAge=40.0;        // s: a burst this old is dropped (its front is past the table's end by then)
constexpr double kShakeRange=3000.0;   // m: a burst farther than this from the camera is not felt
constexpr int kMostRingsAFrame=6;
// s: the trace asked for this long without an answer (dropped, or the rays' budget far behind): the shake goes by the
// free field's arrival instead of never.
constexpr double kTraceWait=1.5;

using ShakeFn=void(__fastcall*)(const float* pos,float strength,float range,int flag);
ShakeFn explosionNext=nullptr,bigNext=nullptr;
bool installed=false;

struct Burst {
    bool live=false;
    float centre[3]{};
    float radius=0.0f;       // the stock radius (m)
    ULONGLONG born=0;        // GameMs
    bool seen=false;         // the arrival at the camera worked out (its trace done)
    int frames=0;            // ticks that asked for the arrival (the second requests the trace: the wave's own, if any, begun by then)
    bool shaken=false;
    float arrival=0.0f;      // s after the burst, at the camera
    blast::PropagationSample way{};
    double lastRing=0.0;     // the radius of the last ring made (m)
    float ground=0.0f;       // the ground under the centre; NaN: the burst is not low
    bool probed=false;       // the ground looked for (the tick's: no ray from the hook)
};
Burst bursts[kMostBursts];
float lastEye[3]{};          // the camera at the last tick (the slots' worth)
bool haveEye=false;
SRWLOCK lock=SRWLOCK_INIT;   // the hook is called from the game thread (docs/re/explosion-re.md §10); the lock all the same
OriginShiftHook originShift([](const float* off) noexcept {
    AcquireSRWLockExclusive(&lock);
    for(Burst& b:bursts) {
        if(!b.live)continue;
        AddOffset(b.centre,off);
        b.ground+=off[1];   // NaN (not low) stays NaN
        b.frames=0;         // its trace is dropped (blast_propagation.cpp): asked for again
    }
    AddOffset(lastEye,off);
    ReleaseSRWLockExclusive(&lock);
});

float Distance(const float* a,const float* b) noexcept {
    const float x=a[0]-b[0],y=a[1]-b[1],z=a[2]-b[2];
    return std::sqrt(x*x+y*y+z*z);
}

// The burst kept (no game call, no ray: only the record; its ground is the tick's to find). One moment at one place
// is one burst, the stronger (blast_present_logic.h SameBurst); every slot taken, the least felt one gives way, and a
// new burst felt less than every kept one is not kept (KeepPriority): never a near burst for a far one.
bool Keep(const float* pos,float strength,bool big) noexcept {
    namespace pr=blast::present;
    if(!pos || !ExplosionModelInEffect())return false;
    const double r=pr::StockRadiusOfShake(strength,big);
    if(!(r>=kLeastRadius) || !std::isfinite(r))return false;
    const float c[3]{pos[0],pos[1],pos[2]};
    if(!std::isfinite(c[0]+c[1]+c[2]))return false;
    const ULONGLONG now=GameMs();
    AcquireSRWLockExclusive(&lock);
    for(Burst& b:bursts) {
        if(!b.live || b.born>now || !pr::SameBurst(Distance(b.centre,c),static_cast<double>(now-b.born),b.radius,r))continue;
        if(r>b.radius) {   // the stronger's place and size; its ring and shake as the kept one's so far
            std::memcpy(b.centre,c,sizeof(c));
            b.radius=static_cast<float>(r);
            b.probed=false;b.ground=0.0f;
            b.seen=false;b.frames=0;
        }
        ReleaseSRWLockExclusive(&lock);
        return true;
    }
    Burst* slot=nullptr;
    for(Burst& b:bursts)if(!b.live){slot=&b;break;}
    if(!slot) {
        const auto worth=[](const float* at,double radius,bool shaken) noexcept {
            return pr::KeepPriority(radius,haveEye ? Distance(lastEye,at) : 1.0,shaken);
        };
        double least=worth(bursts[0].centre,bursts[0].radius,bursts[0].shaken);
        slot=&bursts[0];
        for(Burst& b:bursts) {
            const double v=worth(b.centre,b.radius,b.shaken);
            if(v<least){least=v;slot=&b;}
        }
        if(worth(c,r,false)<=least){ReleaseSRWLockExclusive(&lock);return true;}   // felt less than every kept one
    }
    *slot=Burst{};
    slot->live=true;
    std::memcpy(slot->centre,c,sizeof(c));
    slot->radius=static_cast<float>(r);
    slot->born=now;
    ReleaseSRWLockExclusive(&lock);
    return true;
}

void __fastcall ExplosionShake(const float* pos,float strength,float range,int flag) {
    if(!Keep(pos,strength,false))explosionNext(pos,strength,range,flag);
}
void __fastcall BigShake(const float* pos,float strength,float range,int flag) {
    if(!Keep(pos,strength,true))bigNext(pos,strength,range,flag);
}

bool Chain(unsigned rva,void* hook,void** next) noexcept {
    __try {
        unsigned char* const site=image+rva;
        if(!Readable(site,5) || site[0]!=0xE8)return false;
        std::int32_t rel=0;std::memcpy(&rel,site+1,sizeof(rel));
        unsigned char* const now=site+5+rel;
        const bool thunk=now!=image+kShakeCall && Readable(now,12) && now[0]==0x48 && now[1]==0xB8 && now[10]==0xFF && now[11]==0xE0;
        if(now!=image+kShakeCall && !thunk)return false;
        *next=now;
        bool changed=false;
        if(RedirectCall(site,now,hook,changed,edf::Claim::kLayered) || changed)return changed;
        *next=nullptr;
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// The camera shaken with `strength` as if at its own place (the stock's: strength less distance / range, here distance 0).
void ShakeCamera(const float* at,float strength) noexcept {
    __try {
        const float pos[4]{at[0],at[1],at[2],0.0f};
        reinterpret_cast<ShakeFn>(image+kShakeCall)(pos,strength,1.0f,1);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

}  // namespace

bool InstallBlastPresent() noexcept {
    if(installed)return true;
    if(!Matches(kExplosionFlag,kFlagSig,sizeof(kFlagSig)) || !Matches(kBigFlag,kFlagSig,sizeof(kFlagSig))) {
        Log("BLASTPRESENT the burst effects' shake is not as read: the stock shake stays");
        return false;
    }
    void* next=nullptr;
    if(!Chain(kExplosionSite,reinterpret_cast<void*>(&ExplosionShake),&next)){Log("BLASTPRESENT 0x%X not chained",kExplosionSite);return false;}
    explosionNext=reinterpret_cast<ShakeFn>(next);
    if(!Chain(kBigSite,reinterpret_cast<void*>(&BigShake),&next)){Log("BLASTPRESENT 0x%X not chained",kBigSite);return false;}
    bigNext=reinterpret_cast<ShakeFn>(next);
    installed=true;
    Log("BLASTPRESENT installed: a burst's shake and ring follow its front (ini ExplosionModel)");
    return true;
}

void BlastPresentTick() noexcept {
    if(!installed)return;
    namespace pr=blast::present;
    AcquireSRWLockExclusive(&lock);
    bool any=false;
    for(const Burst& b:bursts)any=any || b.live;
    if(!any){ReleaseSRWLockExclusive(&lock);return;}
    if(!ExplosionModelInEffect()) {   // switched off while travelling: what was kept is let go (its shake gone with it)
        for(Burst& b:bursts)b=Burst{};
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    float eye[3]{};
    haveEye=ListenerAt(eye);
    if(haveEye)std::memcpy(lastEye,eye,sizeof(eye));
    const ULONGLONG now=GameMs();
    for(Burst& b:bursts) {
        if(!b.live)continue;
        const double age=static_cast<double>(now-b.born)*0.001;
        if(age>kMostAge){b=Burst{};continue;}
        if(!b.probed) {   // low enough for dust: the ground within the stock radius's half under it (here: the game thread)
            b.probed=true;
            b.ground=std::nanf("");
            if(pr::RingWanted(b.radius)) {
                float y=0.0f;
                const float depth=static_cast<float>((std::max)(4.0,0.5*b.radius));
                if(ScorchGroundAt(b.centre[0],b.centre[1]+0.5f,b.centre[2],b.centre[1]-depth,&y) && std::isfinite(y))b.ground=y;
            }
        }
        const double front=pr::FrontRadius(age,b.radius);
        const double reach=pr::RingReach(b.radius);
        // The ring: the radii the front has gone past since the last.
        if(pr::RingWanted(b.radius) && b.lastRing<reach) {
            double radii[kMostRingsAFrame];
            const int n=pr::RingRadii(b.lastRing,front,reach,radii,kMostRingsAFrame);
            for(int i=0;i<n;++i) {
                const double r=radii[i];
                if(haveEye && std::fabs(Distance(eye,b.centre)-static_cast<float>(r))>1200.0f)continue;   // out of sight
                gpufx::ShockRingEvent e;
                std::memcpy(e.pos,b.centre,sizeof(e.pos));
                e.ground=b.ground;
                e.radius=static_cast<float>(r);
                e.scale=pr::PuffScale(r);
                e.count=pr::PuffCount(r);
                e.drift=static_cast<float>(std::clamp(0.1*pr::FrontSpeed(r,b.radius),2.0,30.0));
                gpufx::QueueShockRing(e);
            }
            if(n>0)b.lastRing=radii[n-1];
            else if(front>=reach)b.lastRing=reach;
        }
        // The shake: once, when the front reaches the camera.
        if(!b.shaken && haveEye) {
            if(!b.seen) {
                const double range=Distance(eye,b.centre);
                BlastArrival a;
                if(range>kShakeRange)b.shaken=true;   // too far
                else if(BlastArrivalAt(b.centre,b.radius,eye,&a)) {
                    b.seen=true;
                    b.arrival=a.seconds;
                    // Beyond the traced field (pressure 0): the shadow's share (blast_physics_logic.h kShadowScale), not none.
                    const float share=a.pressure_scale>0.0f ? a.pressure_scale : blast::kShadowScale;
                    b.way=blast::PropagationSample{a.seconds,share,share,{}};
                } else if(age>=kTraceWait) {
                    b.seen=true;
                    b.arrival=static_cast<float>(pr::FieldAt(range,b.radius).ta);
                    b.way=blast::PropagationSample{b.arrival,1.0f,1.0f,{}};
                } else if(++b.frames==2) {
                    RequestBlastTrace(b.centre,b.radius);   // a burst no wave traced (it hit nothing): traced for the camera
                }
            }
            if(!b.shaken && b.seen && age>=static_cast<double>(b.arrival)) {
                b.shaken=true;
                const double range=Distance(eye,b.centre);
                const blast::Wave w=blast::Apply(pr::FieldAt(range,b.radius),b.way);
                const float strength=pr::ShakeStrength(w);
                if(strength>0.0f)ShakeCamera(eye,strength);
            }
        }
        const bool ringDone=!pr::RingWanted(b.radius) || b.lastRing>=reach;
        if(b.shaken && ringDone)b=Burst{};
    }
    ReleaseSRWLockExclusive(&lock);
}

void ResetBlastPresent() noexcept {
    AcquireSRWLockExclusive(&lock);
    for(Burst& b:bursts)b=Burst{};
    haveEye=false;
    ReleaseSRWLockExclusive(&lock);
}
}  // namespace crew
