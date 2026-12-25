// The Rune Blade's R4 Ether Barrage Beacon (runeblade_beacon.h; docs/re/airstrike-re.md 「以太炮击信标」).
//  - the landing: SmokeCandleBullet01's state function 0x2A9900 hands its InitParam P to IFC_Start 0x2B5DA0 at
//    0x2A9B62 (rcx = the bullet +0x18D0, its IFC; P: +0x14 its damage, +0x50 where it lies). Redirected here: the stock
//    IFC_Start runs, then a marked beacon's (its core's AmmoHitSizeAdjust, bullet +0x140+0xA34: runeblade::Mark::beacon)
//    stock barrage is put out (IFC +0x80 = +0x84 = 0: no shell left to fire, docs/re/mission-airstrike-re.md's recipe) on
//    every machine, and the caller's machine (the bullet's owner, +0xAE8, this machine's player) starts the barrage kind
//    ether there along the way the beacon flew (from its owner to where it lies), its damage the beacon's (a pillar each);
//  - the light: every machine that plays an ether barrage (barrage.cpp Start) draws its rune circle and pillars from its
//    rounds (runeblade_beacon_logic.h PillarAt), on gpufx shapes; the rounds themselves fly and hit as every barrage's.
#include "runeblade_beacon.h"
#include "runeblade_beacon_logic.h"
#include "runeblade_weapons_logic.h"
#include "gpufx/gpufx_shapes.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include "scene.h"
#include "strikes.h"
#include "soldier_identity.h"
#include "origin_shift.h"
#include <cmath>
#include <cstring>

namespace crew {
namespace {
namespace shapes=gpufx::shapes;
using barrage::Round;
using runeblade::beacon::Phase;
using runeblade::beacon::Pillar;

constexpr unsigned kIfcStart=0x2B5DA0,kIfcStartCall=0x2A9B62;
constexpr std::size_t kSmokeCandleVtable=0x17A5830;
// 0x2A9B57: lea rcx,[rsi+0x18D0] (the bullet's IFC); lea rdx,[rbp+0x50] (P); call 0x2B5DA0.
const unsigned char kCallCode[]={0x48,0x8D,0x8E,0xD0,0x18,0x00,0x00,0x48,0x8D,0x55,0x50,0xE8,0x39,0xC2,0x00,0x00};
const unsigned char kIfcStartSig[]={0x48,0x89,0x5C,0x24,0x18,0x56,0x57,0x41,0x56,0x48,0x83,0xEC,0x60,0x48,0x8B,0x05};
constexpr std::size_t kBulletIfc=0x18D0,kBulletMark=0x140+0xA34,kBulletOwner=0xAE8;
constexpr std::size_t kIfcLeft=0x80,kIfcCount=0x84;      // the shells to fire, the barrage's count
constexpr std::size_t kParamDamage=0x14,kParamAt=0x50;   // P: the bullet's damage, the translation of its matrix

using IfcStartFn=void*(__fastcall*)(void*,void*);
bool hooked=false;

// ---- the landing ----
bool Heading(const unsigned char* owner,const float* at,float* out) noexcept {
    const float* p=reinterpret_cast<const float*>(owner+kPosition);
    float x=at[0]-p[0],z=at[2]-p[2];
    float l=std::sqrt(x*x+z*z);
    if(!(l>1.0f)) {   // thrown at its own feet: the way its owner faces (its matrix's forward row)
        const float* f=reinterpret_cast<const float*>(owner+kMatrix+0x20);
        x=f[0];z=f[2];l=std::sqrt(x*x+z*z);
    }
    if(!(l>1e-4f) || !std::isfinite(l))return false;
    out[0]=x/l;out[1]=0.0f;out[2]=z/l;
    return true;
}

void Landed(unsigned char* ifc,const unsigned char* param) noexcept {
    unsigned char* const bullet=ifc-kBulletIfc;
    if(!Readable(bullet,kBulletIfc+kIfcCount+4,true) || At<const void*>(bullet,0)!=image+kSmokeCandleVtable)return;
    if(runeblade::MarkOf(At<float>(bullet,kBulletMark))!=runeblade::Mark::beacon)return;
    Put<std::int32_t>(ifc,kIfcLeft,0);Put<std::int32_t>(ifc,kIfcCount,0);   // its stock barrage out (every machine)
    unsigned char* const owner=At<unsigned char*>(bullet,kBulletOwner);
    if(!owner || !LocalPlayerSoldier(owner) || !Readable(param,kParamAt+12))return;   // a peer's copy: its caller tells us
    const float* at=reinterpret_cast<const float*>(param+kParamAt);
    float heading[3];
    if(!std::isfinite(at[0]+at[1]+at[2]) || !Heading(owner,at,heading)) {
        Log("RUNE BEACON: landed at no point / no heading: no barrage");
        return;
    }
    const float damage=At<float>(param,kParamDamage);
    const BarrageResult got=BarrageStart(static_cast<int>(barrage::Kind::ether),owner,at,heading,damage);
    Log("RUNE BEACON landed at (%.0f, %.0f, %.0f) heading (%.2f, %.2f), damage %.0f a pillar: barrage %s",at[0],at[1],at[2],
        heading[0],heading[2],damage,got==BarrageResult::started ? "started" : "not started");
}

void* __fastcall BeaconIfcStart(void* ifc,void* param) noexcept {
    void* const r=reinterpret_cast<IfcStartFn>(image+kIfcStart)(ifc,param);
    __try { Landed(static_cast<unsigned char*>(ifc),static_cast<const unsigned char*>(param)); }
    __except(EXCEPTION_EXECUTE_HANDLER){Log("RUNE BEACON: its landing could not be read");}
    return r;
}

// ---- the light ----
constexpr int kShows=4;
constexpr float kFps=60.0f;
const float kViolet[3]{0.55f,0.38f,1.0f};
const float kPale[3]{0.85f,0.8f,1.0f};
const float kWhite[3]{1.0f,1.0f,1.0f};

struct Light {
    bool on=false;
    ULONGLONG start=0;
    int n=0,end=0;
    Round rounds[barrage::kEtherPillars];
    Phase phase[barrage::kEtherPillars];
    shapes::Handle aim[barrage::kEtherPillars],beam[barrage::kEtherPillars];
};
Light lights[kShows];
// The room's origin moved: the positions kept here over a frame move with it.
OriginShiftHook originShift([](const float* off) noexcept {
    for(Light& l:lights)if(l.on)for(int i=0;i<l.n;++i) {
        Round& r=l.rounds[i];
        AddOffset(r.from,off);AddOffset(r.to,off);
        r.cruiseY+=off[1];r.popY+=off[1];
    }
});
bool saidOff=false;

float Seconds(int frames) noexcept { return static_cast<float>(frames)/kFps; }

void Circle(const float* at,int end,std::uint32_t seed) noexcept {
    const float life=Seconds(end)+0.5f;
    shapes::RuneDisc outer;
    std::memcpy(outer.center,at,12);outer.center[1]+=0.15f;
    outer.radius=runeblade::beacon::kCircle;outer.lineWidth=0.006f;
    std::memcpy(outer.color,kViolet,12);std::memcpy(outer.core,kPale,12);
    outer.intensity=5.0f;outer.spin=0.25f;outer.revealTime=1.2f;outer.seed=seed;outer.soft=0.6f;
    outer.env={life,0.4f,1.0f};
    shapes::RuneDisc inner=outer;
    inner.radius=runeblade::beacon::kInner;inner.lineWidth=0.012f;inner.spin=-0.6f;inner.revealTime=0.6f;
    inner.seed=seed^0x5A5Au;inner.intensity=6.0f;inner.center[1]+=0.1f;
    shapes::GlowSphere glow;
    std::memcpy(glow.center,at,12);glow.center[1]+=1.5f;
    glow.radius=6.0f;std::memcpy(glow.color,kViolet,12);std::memcpy(glow.core,kWhite,12);
    glow.intensity=2.5f;glow.hardness=0.4f;glow.env={life,0.3f,1.0f};
    const bool made=shapes::Spawn(outer)!=0;
    shapes::Spawn(inner);shapes::Spawn(glow);
    if(!made && !saidOff) {
        Log("RUNE BEACON: the GPU effects are off: its circle and pillars are not drawn (its rounds still fall)");
        saidOff=true;
    }
}

// Pillar i's spot: a small disc, its aim beam (forever, set and released by the tick).
void Aim(Light& l,int i) noexcept {
    const Round& r=l.rounds[i];
    const int left=runeblade::beacon::Impact(r)+runeblade::beacon::kBurn-static_cast<int>(GameFrame()-l.start);
    shapes::RuneDisc spot;
    std::memcpy(spot.center,r.to,12);spot.center[1]+=0.2f;
    spot.radius=r.blast*0.55f;spot.lineWidth=0.012f;
    std::memcpy(spot.color,kViolet,12);std::memcpy(spot.core,kPale,12);
    spot.intensity=5.0f;spot.spin=1.2f;spot.revealTime=0.5f;spot.seed=0x2000u+static_cast<std::uint32_t>(i);
    spot.env={Seconds(left>0 ? left : 1)+0.3f,0.2f,0.6f};
    shapes::Spawn(spot);
    shapes::Beam b;
    std::memcpy(b.from,r.to,12);
    b.to[0]=r.to[0];b.to[1]=r.to[1]+runeblade::beacon::kSky;b.to[2]=r.to[2];
    b.radius=0.35f;b.coreWidth=0.4f;std::memcpy(b.color,kViolet,12);std::memcpy(b.core,kPale,12);
    b.intensity=3.0f;b.flicker=0.3f;b.flickerHz=12.0f;b.farFade=0.5f;b.seed=0x3000u+static_cast<std::uint32_t>(i);
    b.env={shapes::kForever,0.3f,0.2f};
    l.aim[i]=shapes::Spawn(b);
}

void Fall(Light& l,int i,const Pillar& p) noexcept {
    shapes::Release(l.aim[i]);l.aim[i]=0;
    shapes::Beam b;
    std::memcpy(b.from,p.head,12);std::memcpy(b.to,p.top,12);
    b.radius=l.rounds[i].blast*0.22f;b.coreWidth=0.35f;
    std::memcpy(b.color,kViolet,12);std::memcpy(b.core,kWhite,12);
    b.intensity=9.0f;b.flicker=0.12f;b.flickerHz=24.0f;b.farFade=0.35f;b.seed=0x4000u+static_cast<std::uint32_t>(i);
    b.env={shapes::kForever,0.08f,0.5f};
    l.beam[i]=shapes::Spawn(b);
}

void Strike(Light& l,int i) noexcept {
    const Round& r=l.rounds[i];
    shapes::GlowSphere flash;
    std::memcpy(flash.center,r.to,12);flash.center[1]+=2.0f;
    flash.radius=r.blast;std::memcpy(flash.color,kViolet,12);std::memcpy(flash.core,kWhite,12);
    flash.intensity=8.0f;flash.hardness=0.55f;flash.env={0.9f,0.02f,0.7f};
    shapes::Spawn(flash);
    shapes::RuneDisc ring;
    std::memcpy(ring.center,r.to,12);ring.center[1]+=0.3f;
    ring.radius=r.blast*1.1f;ring.lineWidth=0.01f;
    std::memcpy(ring.color,kViolet,12);std::memcpy(ring.core,kWhite,12);
    ring.intensity=7.0f;ring.spin=2.5f;ring.revealTime=0.0f;ring.seed=0x5000u+static_cast<std::uint32_t>(i);
    ring.env={1.2f,0.0f,0.9f};
    shapes::Spawn(ring);
}

void Step(Light& l) noexcept {
    const int frame=static_cast<int>(GameFrame()-l.start);
    for(int i=0;i<l.n;++i) {
        const Pillar p=runeblade::beacon::PillarAt(l.rounds[i],frame);
        const Phase was=l.phase[i];
        if(p.phase==was) {
            if(p.phase==Phase::fall && l.beam[i])shapes::SetBeam(l.beam[i],p.head,p.top);
            continue;
        }
        // In order, none skipped (a long frame can pass several): wait -> aim -> fall -> burn -> done.
        if(was<Phase::aim && p.phase>=Phase::aim)Aim(l,i);
        if(was<Phase::fall && p.phase>=Phase::fall) {
            Pillar head=p;
            if(p.phase!=Phase::fall)std::memcpy(head.head,l.rounds[i].to,12);
            Fall(l,i,head);
        }
        if(was<Phase::burn && p.phase>=Phase::burn) {
            if(l.beam[i])shapes::SetBeam(l.beam[i],l.rounds[i].to,p.top);
            Strike(l,i);
        }
        if(p.phase==Phase::done) {
            shapes::Release(l.aim[i]);l.aim[i]=0;
            shapes::Release(l.beam[i]);l.beam[i]=0;
        }
        l.phase[i]=p.phase;
    }
    if(frame>=l.end)l.on=false;
}
}  // namespace

void RuneBeaconShow(const float* at,const Round* rounds,int n) noexcept {
    if(!at || !rounds || n<=0)return;
    int k=-1;
    for(int i=0;i<kShows;++i)if(!lights[i].on){k=i;break;}
    if(k<0) {
        Log("RUNE BEACON: %d beacons' light shows at once already: this one undrawn (its rounds still fall)",kShows);
        return;
    }
    Light& l=lights[k];
    l=Light{};
    l.n=n<barrage::kEtherPillars ? n : barrage::kEtherPillars;
    std::memcpy(l.rounds,rounds,sizeof(Round)*static_cast<std::size_t>(l.n));
    for(int i=0;i<l.n;++i){l.phase[i]=Phase::wait;l.aim[i]=l.beam[i]=0;}
    l.start=GameFrame();
    l.end=runeblade::beacon::ShowEnd(l.rounds,l.n);
    l.on=true;
    std::uint32_t seed=0;std::memcpy(&seed,&at[0],4);
    Circle(at,l.end,seed|1u);
}

void RuneBeaconTick() noexcept {
    for(auto& l:lights)if(l.on)Step(l);
}

void ResetRuneBeacon() noexcept {
    for(auto& l:lights)l=Light{};   // the shapes go with the mission's (gpufx shapes::Clear)
}

bool InstallRuneBeacon() noexcept {
    __try {
        bool changed=false;
        hooked=Matches(kIfcStartCall-11,kCallCode,sizeof(kCallCode)) && Matches(kIfcStart,kIfcStartSig,sizeof(kIfcStartSig)) &&
            (RedirectCall(image+kIfcStartCall,image+kIfcStart,reinterpret_cast<void*>(&BeaconIfcStart),changed) || changed);
    } __except(EXCEPTION_EXECUTE_HANDLER){hooked=false;}
    Log("HOOK rune beacon=%d (the Ether Barrage Beacon's landing%s)",hooked,hooked ? "" : ": unexpected EDF.dll code");
    return hooked;
}
}  // namespace crew
