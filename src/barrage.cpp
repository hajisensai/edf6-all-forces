// The long-range barrages (docs/plans/plan-2026-10-25-strikes.md §1.1; the user, 2026-10-25: 「攻击都做，实现方案可以随你」): a
// barrage entry of the map's support bar (tools/calls.py brings 'barrage', airstrike.cpp kStrikes; since 2026-10-26 no
// weapon) starts one at the point clicked (airstrike.cpp SupportStrikeAt); BarrageTick fires its rounds as
// src/barrage_plan.h planned them, and every round is flown along its curve by the plugin. Its area is warned of on the
// ground while it lasts (support_warning.h).
// The kind ether is no call's: the Rune Blade's Ether Barrage Beacon starts it where it lands (runeblade_beacon.cpp),
// its pillars' light drawn there on every machine that plays it.
//  - a round: its own DemoIndirectFire (jet_bay.cpp BarrageFire: EDF6VC_BARRAGE_ROUND.SGO, one RocketBullet01 with its
//    smoke trail, no gravity, no damage of its own), owned by the caller (its kills, its side's friends spared), fired from
//    its launcher toward its curve's first stretch; its size, blast and mark written into the IFC before it fires (the
//    round takes its InitParam as it leaves);
//  - its mark: AmmoHitSizeAdjust (IFC +0x104, config 0x2B6AC7) as the float whose bits are kMarkBase | its slot, about
//    1.0005 (its hit radius as good as unchanged), copied into the round's core (+0xA34, read at its birth 0x231EEF);
//  - its flight: RocketBullet01's update (vtable 0x17A38E8 slot 5, 0x287E40, wrapped: UpdateHook) steps its core (0x235D50
//    at 0x287F50: velocity +0xB90 in m/s, gravity +0xBA0); before it, a marked round's velocity is set to reach where its
//    curve is next frame from where it is (PathAt), its gravity cleared. It bursts on what it meets as the stock round
//    does (its blast, the caller's damage); a cluster's carrier is put out at its split (its age to its life: the stock
//    round expires without a blast) and its bomblets leave there as rounds of their own, a flash (BarrageBurst) with them.
// Online the caller's machine tells every peer its kind, point and heading (barrage_net_protocol.h BRGS); every machine
// plans the same rounds from them (barrage_plan.h Seed) and fires them on its copy of the caller; the damage counts on the
// caller's machine alone (ShellMake: OnlineShotCounts). The guided rockets' aims are this machine's nearest enemies to the
// mark (each machine's own view of them).
#include "objref.h"
#include "origin_shift.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "scene.h"
#include "bay_rounds.h"
#include "strikes.h"
#include "streamworld.h"
#include "world.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "barrage_net.h"
#include "barrage_net_protocol.h"
#include "barrage_plan.h"
#include "barrage_trace.h"
#include "barrage_stream.h"
#include "command_identity.h"   // SenderIsPlayer
#include "edf41classes.h"   // WeakRef
#include "heli.h"           // MapRay, VisitEnemiesOf
#include "ground_snap.h"
#include "memory.h"
#include "plugin_net.h"
#include "netprobe.h"
#include "support_soldier.h"    // ReadNativeObjectId
#include "support_warning.h"    // WarnBarrage
#include "runeblade_beacon.h"    // the ether barrage's light
#include "config.h"
#include "smokecap.h"            // SmokeProbeCapture's pictures and hide steps
#include "hud.h"                 // CameraRay (the capture's shots straight ahead of the camera)
#include "map.h"                 // MapHoldsKeys (the smoke probe's key)
#include "edf/input_source.h"
#include "edf/patch.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace crew {
int FaultLog(const char* where,const EXCEPTION_POINTERS* e) noexcept;   // jet.cpp
namespace {
using barrage::Kind;
using barrage::Round;
using barrage::kMaxRounds;

// RocketBullet01 (RTTI .?AVRocketBullet01@@): its update and what it does with its core (docs/plans/plan-2026-10-25-strikes.md §1.1).
constexpr std::size_t kVtable=0x17A38E8,kSlotUpdate=5;
constexpr unsigned kUpdate=0x287E40,kCoreStepCall=0x287F4A,kBirthHit=0x231EEF;
// MissileBullet01 computes the oriented model from its own m/frame velocity, then uses 0x235540 to pass the
// same motion to the shared core (m/s). Keep the native missile visuals and give the core the planned next point.
constexpr unsigned kMissileMotionCall=0x26AB6E,kMissileMotion=0x235540;
constexpr std::size_t kMissileOwn=0x13D0,kMissileInherited=0x13E0;
const unsigned char kMissileMotionCode[]={0x48,0x8D,0x55,0x97,0x48,0x8B,0xCF,0xE8,0xCD,0xA9,0xFC,0xFF};
const unsigned char kUpdateSig[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57,0x48,0x81,0xEC,0xE0,0x00,0x00,0x00};
// 0x287F4A: mov rdx,rsi; mov rcx,rdi (the core, +0x140); call 0x235D50 (the core's step). Checked at install, before
// trail_shrink.cpp redirects that call (module_table.h: barrage installs first), so its rel32 is still the stock one.
const unsigned char kCoreStepSig[]={0x48,0x8B,0xD6,0x48,0x8B,0xCF,0xE8,0xFB,0xDD,0xFA,0xFF};
const unsigned char kBirthHitSig[]={0xF3,0x0F,0x10,0x83,0x34,0x0A,0x00,0x00,0xF3,0x0F,0x59,0x83,0x30,0x0A,0x00,0x00};
constexpr std::size_t kCore=0x140;
constexpr std::size_t kMark=kCore+0xA34,kPos=kCore+0xB80,kVel=kCore+0xB90,kGravity=kCore+0xBA0;
constexpr std::size_t kLife=kCore+0xA08,kAge=kCore+0xAF8;
// The marks: kMarkBase | slot (slot < kSlots). Every stock AmmoHitSizeAdjust near 1.0 is exactly 1.0 (tools/calls.py
// THROW_MARK_BASE's scan); the thrown drones' and the gravity gun's weapon marks are under 0x3F801000.
using barrage::kMarkBase;
constexpr int kSlots=0x1000;
constexpr int kMaxShows=6;
constexpr float kFrame=1.0f/60.0f;

using UpdateFn=void(__fastcall*)(void*,void*,void*,void*);
UpdateFn nextUpdate=nullptr;
bool hooked=false;
bool missileHooked=false;
bool MissileKind(Kind kind) noexcept { return kind==Kind::cruise || kind==Kind::ballistic; }

struct Show {
    bool on=false;
    Kind kind=Kind::katyusha;
    WeakRef caller{};
    const unsigned char* by=nullptr;   // the caller while it lives (the rounds' owner)
    float damage=0.0f;
    ULONGLONG start=0;                 // the game frame of the call
    int n=0,next=0,end=0;
    Round rounds[kMaxRounds];
    barrage::LaunchLog launches;
    barrage::CruiseTrace trace;
    bool refused=false;                // a round could not be fired: said once
};
Show shows[kMaxShows];
// The room's origin moved: the rounds' paths move with it (a round in flight is steered to the next point of its path).
OriginShiftHook originShift([](const float* off) noexcept {
    for(Show& s:shows)if(s.on)for(int i=0;i<s.n;++i) {
        Round& r=s.rounds[i];
        AddOffset(r.from,off);AddOffset(r.to,off);
        r.cruiseY+=off[1];r.popY+=off[1];
    }
});
void Clear(Show& s) noexcept { s=Show{}; }   // out of the __try functions (C2712: Show holds a WeakRef)
// What each slot's mark stands for: the show and its round, and the game frame the round left.
struct Slot { std::int16_t show=-1,round=-1; ULONGLONG launched=0; };
Slot slots[kSlots];
int nextSlot=0;

int ClaimSlot(int show,int round) noexcept {
    for(int k=0;k<kSlots;++k) {
        const int i=(nextSlot+k)%kSlots;
        if(slots[i].show>=0)continue;
        slots[i]=Slot{static_cast<std::int16_t>(show),static_cast<std::int16_t>(round),GameFrame()};
        nextSlot=(i+1)%kSlots;
        return i;
    }
    return -1;
}

void Finish(int i,const char* why) noexcept {
    Show& s=shows[i];
    if(!s.on)return;
    for(auto& sl:slots)if(sl.show==i)sl=Slot{};
    Log("BARRAGE %s done (%s): planned=%d due=%d prepared=%d observed=%d show=%d start=%llu",
        barrage::kKindNames[static_cast<int>(s.kind)],why,s.n,s.next,s.launches.prepared,s.launches.observed,i,s.start);
    if(s.kind==Kind::cruise && Cfg().debug)
        Log("BARRAGE cruise final show=%d start=%llu last=%s step=%llu flight=%d remaining=%.2f",i,s.start,
            barrage::FlightName(s.trace.last),s.trace.tick,s.rounds[0].flight,s.trace.remaining);
    s.caller.Reset();
    s.on=false;s.by=nullptr;
}

// A placed roof or terrain wins. Beyond loaded tiles, use the pending surface.
float Top(float x,float z,float y) noexcept { return barrage::PlanHeight(x,z,y,&MapFixedRay,&StreamWorldForecastHeight); }

// The guided rockets' aims: the enemies of the caller's side within kGuidedReach of the mark, nearest it first.
struct Aims {
    float at[3];
    int n=0;
    float pts[barrage::kGuidedRounds][3];
    float d2[barrage::kGuidedRounds];
};
void SeeAim(void* ctx,const void*,const float* aim) {
    Aims& a=*static_cast<Aims*>(ctx);
    const float dx=aim[0]-a.at[0],dz=aim[2]-a.at[2],d2=dx*dx+dz*dz;
    if(d2>barrage::kGuidedReach*barrage::kGuidedReach)return;
    int i=a.n<barrage::kGuidedRounds ? a.n++ : barrage::kGuidedRounds;
    if(i==barrage::kGuidedRounds) {   // full: in place of the farthest, when nearer
        int farthest=0;
        for(int k=1;k<barrage::kGuidedRounds;++k)if(a.d2[k]>a.d2[farthest])farthest=k;
        if(d2>=a.d2[farthest])return;
        i=farthest;
    }
    std::memcpy(a.pts[i],aim,12);a.d2[i]=d2;
    for(int k=i;k>0 && a.d2[k]<a.d2[k-1];--k) {   // kept nearest first
        float t[3];std::memcpy(t,a.pts[k],12);std::memcpy(a.pts[k],a.pts[k-1],12);std::memcpy(a.pts[k-1],t,12);
        const float d=a.d2[k];a.d2[k]=a.d2[k-1];a.d2[k-1]=d;
    }
}

// Round `r` of show `i`: fired now from its launcher, marked with a slot of its own.
void Fire(int i,int r) noexcept {
    Show& s=shows[i];
    const Round& round=s.rounds[r];
    if(!s.by)return;
    const int slot=ClaimSlot(i,r);
    if(slot<0) {
        if(!s.refused)Log("BARRAGE %s: every round mark in use: rounds dropped",barrage::kKindNames[static_cast<int>(s.kind)]);
        s.refused=true;
        return;
    }
    // Its first stretch: from its launcher toward where it is a few frames on (its first frame before the plugin flies it).
    // Guard against purely vertical vectors (e.g. Kind::ether) collinear with world up (0,1,0), which can yield a
    // degenerate look-to orientation matrix inside DemoIndirectFire::FireUnit_Update.
    float ahead[3];barrage::PathAt(round,4.0f,ahead);
    float dir[3]={ahead[0]-round.from[0],ahead[1]-round.from[1],ahead[2]-round.from[2]};
    const float horiz=std::hypot(dir[0],dir[2]);
    if(horiz<1e-2f*std::fabs(dir[1]))dir[2]+=std::fmax(0.05f,0.01f*std::fabs(dir[1]));
    const float len=std::sqrt(dir[0]*dir[0]+dir[1]*dir[1]+dir[2]*dir[2]);
    const float aim[3]={round.from[0]+(len>1e-3f ? dir[0]/len : 0.0f)*500.0f,round.from[1]+(len>1e-3f ? dir[1]/len : 1.0f)*500.0f,
                        round.from[2]+(len>1e-3f ? dir[2]/len : 0.01f)*500.0f};
    std::uint32_t bits=kMarkBase|static_cast<std::uint32_t>(slot);
    float mark;std::memcpy(&mark,&bits,4);
    if(!BarrageFire(s.by,round.from,aim,s.damage*round.share,round.size,round.blast,mark,MissileKind(s.kind))) {
        slots[slot]=Slot{};
        if(!s.refused)Log("BARRAGE %s: its round SGO was unavailable or the IFC's fields failed validation",
                          barrage::kKindNames[static_cast<int>(s.kind)]);
        s.refused=true;
        return;
    }
    s.launches.Prepare(r);
    if(round.burst)BarrageBurst(s.by,round.from);
}

void CheckCaller(Show& s) noexcept {
    bool live=false;
    __try { live=objref::Exists(s.caller); } __except(EXCEPTION_EXECUTE_HANDLER){live=false;}
    if(!live && s.by) {
        Log("BARRAGE %s: its caller is gone: no more rounds",barrage::kKindNames[static_cast<int>(s.kind)]);
        s.by=nullptr;
    }
}

// A motion sample once a second and one terminal sample. The range is
// always measured against the current (possibly rebased) destination.
void TraceCruise(Show& s,const Slot& sl,const unsigned char* b,barrage::FlightEvent event,
                 std::size_t hits=0) noexcept {
    const Round& r=s.rounds[sl.round];
    const float* pos=reinterpret_cast<const float*>(b+kPos);
    const float dx=r.to[0]-pos[0],dy=r.to[1]-pos[1],dz=r.to[2]-pos[2];
    if(!s.trace.Note(GameFrame()-sl.launched,std::sqrt(dx*dx+dy*dy+dz*dz),event))return;
    Log("BARRAGE cruise trace show=%d start=%llu event=%s step=%llu flight=%d age=%d life=%d flags=%08X hits=%zu "
        "at=(%.2f,%.2f,%.2f) remaining=%.2f",sl.show,s.start,barrage::FlightName(event),s.trace.tick,r.flight,
        At<std::int32_t>(b,kAge),At<std::int32_t>(b,kLife),At<std::uint32_t>(b,kCore+0xAF4),hits,
        pos[0],pos[1],pos[2],s.trace.remaining);
}

// A marked round's flight (before the stock update steps it): its velocity onto its curve's next point, no gravity; a
// cluster's carrier put out at its split.
bool NextPoint(unsigned char* b,float* want,bool missile) noexcept {
    std::uint32_t bits;std::memcpy(&bits,b+kMark,4);
    const int slot=barrage::FlightSlot(bits,missile);
    if(slot<0)return false;
    const Slot& sl=slots[slot];
    if(sl.show<0)return false;
    Show& s=shows[sl.show];
    if(MissileKind(s.kind)!=missile)return false;
    s.launches.Observe(sl.round);
    const Round& r=s.rounds[sl.round];
    const float frame=static_cast<float>(GameFrame()-sl.launched)+1.0f;
    const bool expired=frame>static_cast<float>(r.flight+3*barrage::kFps);
    if(s.kind==Kind::cruise && Cfg().debug)
        TraceCruise(s,sl,b,expired ? barrage::FlightEvent::deadline : barrage::FlightEvent::motion);
    if((r.splitAt>=0 && frame>=static_cast<float>(r.splitAt)) || expired) {
        Put<std::int32_t>(b,kAge,At<std::int32_t>(b,kLife));   // the stock round expires without a blast
        return false;
    }
    barrage::PathAt(r,frame,want);
    return true;
}

void Steer(unsigned char* b) noexcept {
    float want[3];
    if(!NextPoint(b,want,false))return;
    const float* pos=reinterpret_cast<const float*>(b+kPos);
    float* vel=reinterpret_cast<float*>(b+kVel);
    float* gravity=reinterpret_cast<float*>(b+kGravity);
    for(int k=0;k<3;++k){vel[k]=(want[k]-pos[k])/kFrame;gravity[k]=0.0f;}
}

void __fastcall SetMissileMotion(unsigned char* core,const float* native) noexcept {
    using SetMotion=void(__fastcall*)(void*,const float*);
    const auto original=reinterpret_cast<SetMotion>(image+kMissileMotion);
    alignas(16) float velocity[4]{};
    __try {
        auto* missile=core-kCore;
        float want[3];
        if(NextPoint(missile,want,true)) {
            for(int k=0;k<3;++k)velocity[k]=want[k]-At<float>(missile,kPos+k*sizeof(float));
            std::memcpy(missile+kMissileOwn,velocity,sizeof(velocity));
            std::memset(missile+kMissileInherited,0,sizeof(velocity));
            native=velocity;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    original(core,native);
}

// ---- the smoke probe (WIP, ini SmokeProbe / SmokeProbeKey; the user: a spawned round's light gone the moment it
// bursts) ----
// Followed: RocketBullet01 (its update through UpdateHook) and GrenadeBullet01 / _MapNoDamage (the howitzer's shells,
// tools/make_artillery.py; their update 0x264AB0 chained, GrenadeProbeHook). By the stock updates a dead round (+0xC34
// bit 0) shuts its emitters and is deleted (0x118A1B0) only on the update that finds its rings empty; until then its
// rings age (0x2F6110) and its sync render (RocketBullet01 0x288210, GrenadeBullet01 0x2648F0) lays their vertices
// (0x2F5AC0: the strip's box at strip+0x1C0, centre and half size, over every live node) and hands Umbra (0x11B30C0, the
// drawable +0xE90) a box: RocketBullet01 its position (+0xCC0, radius +0xF04) with both strips' boxes, GrenadeBullet01
// its model's box with the strip's while it has live nodes. A round is followed from the first update that finds it
// dead: that frame, each of the next 10, then every 15th, a line each; the update that will delete it and a round that
// stops coming without it are said too. Each strip: on flag, live nodes, vertices, frames left of its oldest / newest
// node (the ring's head / tail), its box.
constexpr std::size_t kProbeDead=0xC34,kProbeAt=0xCC0,kProbeUmbraBits=0xE90+0x20;
constexpr std::size_t kStripOn=0x40,kStripRing=0x128,kStripCapacity=0x138,kStripNodes=0x140,kStripHead=0x148,kStripVerts=0x168,
                      kStripBox=0x1C0,kNodeBytes=0x70,kNodeLife=0x60,kNodeColour=0x10,kNodeWidth=0x24;
struct ProbeClass { const char* name;std::size_t strips[2];std::size_t drawFlag; };   // strip 0: none; drawFlag 0: always
constexpr ProbeClass kProbeRocket{"RocketBullet01",{0xF60,0x1150},0};
constexpr ProbeClass kProbeGrenade{"GrenadeBullet01",{0xF50,0},0x1178};   // +0x1178: its strip made (draw 0x264CB0 too)
constexpr int kProbeRounds=4,kProbeMostFrames=400,kProbeEvery=15,kProbeFirst=10;
struct ProbeRound { const unsigned char* b=nullptr; const ProbeClass* k=nullptr; ULONGLONG died=0,last=0; int seq=0; bool deleting=false; };
ProbeRound probes[kProbeRounds];
// What RocketBullet01's draw did for a followed round since its last line (render thread; ProbeLine takes and zeroes
// them). The draw is the drawable vtable 0x17A3990 slot 1 (0x287B70, the drawable obj+0xE90) and its strip calls the
// redirected 0x2F5940 call sites; "would submit" is 0x2F5940's own test (nodes != 0, vertices > 1) passed, "submitted"
// its call 0x2F5AA1 of 0x11544F0 reached with that strip's vertices (+0x158).
struct ProbeDraws {
    std::atomic<const unsigned char*> b{nullptr};
    std::atomic<unsigned> pass[2]{},calls[2]{},would[2]{},submitted[2]{};
    std::atomic<long long> verts[2]{};
};
ProbeDraws probeDraws[kProbeRounds];   // [i] follows probes[i]; strip 0 the smoke (+0x1150), 1 the flame (+0xF60)
void ProbeFollow(ProbeRound& p,const unsigned char* b) noexcept {
    ProbeDraws& d=probeDraws[&p-probes];
    for(int i=0;i<2;++i){d.pass[i]=0;d.calls[i]=0;d.would[i]=0;d.submitted[i]=0;d.verts[i]=-1;}
    d.b.store(b);
}
void ProbeForget(ProbeRound& p) noexcept {
    probeDraws[&p-probes].b.store(nullptr);
    p=ProbeRound{};
}
ProbeDraws* ProbeDrawsOf(const unsigned char* b) noexcept {
    if(!b)return nullptr;
    for(auto& d:probeDraws)if(d.b.load(std::memory_order_relaxed)==b)return &d;
    return nullptr;
}
int probeSeq=0;
unsigned probeDropped=0;

bool ProbeFinite(const float* v,int n) noexcept {
    for(int k=0;k<n;++k)if(!std::isfinite(v[k]))return false;
    return true;
}

long long StripNodes(const unsigned char* b,std::size_t strip) noexcept { return strip ? At<long long>(b,strip+kStripNodes) : 0; }

// One strip's part of a line.
void ProbeStrip(const unsigned char* b,std::size_t strip,char* out,std::size_t room) noexcept {
    const unsigned char* s=b+strip;
    const long long n=At<long long>(s,kStripNodes);
    const unsigned long long cap=At<unsigned long long>(s,kStripCapacity),head=At<unsigned long long>(s,kStripHead);
    const unsigned char* ring=At<const unsigned char*>(s,kStripRing);
    int oldest=0,newest=0;
    // Oldest / middle / newest node's colour (+0x10, rgba, 0x2F5AC0 copies it to the vertex as it is) and width (+0x24).
    float look[3][5]{};
    if(n>0 && ring && cap && head<cap && static_cast<unsigned long long>(n)<=cap) {
        oldest=At<int>(ring,(head%cap)*kNodeBytes+kNodeLife);
        newest=At<int>(ring,((head+static_cast<unsigned long long>(n)-1)%cap)*kNodeBytes+kNodeLife);
        const unsigned long long pick[3]={0,static_cast<unsigned long long>(n)/2,static_cast<unsigned long long>(n)-1};
        for(int j=0;j<3;++j) {
            const unsigned char* node=ring+((head+pick[j])%cap)*kNodeBytes;
            for(int c=0;c<4;++c)look[j][c]=At<float>(node,kNodeColour+4*c);
            look[j][4]=At<float>(node,kNodeWidth);
        }
    }
    char looks[200];
    std::snprintf(looks,sizeof looks," rgbaw %.2g,%.2g,%.2g,%.2g,%.2g|%.2g,%.2g,%.2g,%.2g,%.2g|%.2g,%.2g,%.2g,%.2g,%.2g",
                  look[0][0],look[0][1],look[0][2],look[0][3],look[0][4],look[1][0],look[1][1],look[1][2],look[1][3],look[1][4],
                  look[2][0],look[2][1],look[2][2],look[2][3],look[2][4]);
    const float* box=reinterpret_cast<const float*>(s+kStripBox);
    std::snprintf(out,room,"[+0x%zX on=%u nodes %lld verts %lld life %d..%d%s box c(%.1f %.1f %.1f) h(%.1f %.1f %.1f)%s]",strip,
                  At<unsigned char>(s,kStripOn),n,At<long long>(s,kStripVerts),oldest,newest,looks,static_cast<double>(box[0]),
                  static_cast<double>(box[1]),static_cast<double>(box[2]),static_cast<double>(box[4]),static_cast<double>(box[5]),
                  static_cast<double>(box[6]),ProbeFinite(box,8) ? "" : " NOT FINITE");
}

void ProbeLine(const ProbeRound& p,const unsigned char* b,ULONGLONG now,const char* what) noexcept {
    const float* at=reinterpret_cast<const float*>(b+kProbeAt);
    char strips[2][448]{};
    for(int i=0;i<2;++i)if(p.k->strips[i])ProbeStrip(b,p.k->strips[i],strips[i],sizeof strips[i]);
    char draws[200]="";
    if(p.k==&kProbeRocket) {
        ProbeDraws& d=probeDraws[&p-probes];
        std::snprintf(draws,sizeof draws," draw pass1 %u pass2 %u smoke calls %u would %u submitted %u verts %lld"
                      " flame calls %u would %u submitted %u verts %lld",d.pass[0].exchange(0),d.pass[1].exchange(0),
                      d.calls[0].exchange(0),d.would[0].exchange(0),d.submitted[0].exchange(0),d.verts[0].exchange(-1),
                      d.calls[1].exchange(0),d.would[1].exchange(0),d.submitted[1].exchange(0),d.verts[1].exchange(-1));
    }
    Log("SMOKEPROBE #%d %s %p %s frame %llu (+%llu dead): dead=%u made=%u at (%.1f %.1f %.1f)%s umbra 0x%08X %s %s%s",
        p.seq,p.k->name,static_cast<const void*>(b),what,now,now-p.died,At<std::uint32_t>(b,kProbeDead)&1u,
        p.k->drawFlag ? At<unsigned char>(b,p.k->drawFlag) : 1u,static_cast<double>(at[0]),static_cast<double>(at[1]),
        static_cast<double>(at[2]),ProbeFinite(at,3) ? "" : " NOT FINITE",At<std::uint32_t>(b,kProbeUmbraBits),strips[0],strips[1],
        draws);
}

// Round `b`'s update, before the stock one runs (it may delete the round: nothing read after it).
void ProbeUpdate(const unsigned char* b,const ProbeClass& k) noexcept {
    if(!Cfg().smokeProbe)return;
    const ULONGLONG now=GameFrame();
    __try {
        if(!(At<std::uint32_t>(b,kProbeDead)&1u))return;
        if(k.drawFlag && !At<unsigned char>(b,k.drawFlag))return;   // a grenade without a trail: nothing to see
        ProbeRound* p=nullptr;
        for(auto& q:probes)if(q.b==b){p=&q;break;}
        const bool empty=StripNodes(b,k.strips[0])==0 && StripNodes(b,k.strips[1])==0;
        if(!p) {
            for(auto& q:probes)if(!q.b){p=&q;break;}
            if(!p){++probeDropped;return;}
            *p=ProbeRound{b,&k,now,now,++probeSeq,false};
            ProbeFollow(*p,b);
            ProbeLine(*p,b,now,"DIED");
        } else {
            if(p->deleting)return;
            const ULONGLONG since=now-p->died;
            p->last=now;
            if(since<=kProbeFirst || since%kProbeEvery==0)ProbeLine(*p,b,now,"dead");
            if(since>=kProbeMostFrames && !empty){Log("SMOKEPROBE #%d: %d frames dead, rings not empty: no longer followed",p->seq,kProbeMostFrames);ProbeForget(*p);return;}
        }
        if(empty) {
            ProbeLine(*p,b,now,"DELETE (rings empty: the stock update deletes it now, 0x118A1B0)");
            p->deleting=true;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

// Once a game frame (BarrageTick): the rounds followed that did not come this frame.
void ProbeTick() noexcept {
    const ULONGLONG now=GameFrame();
    for(auto& p:probes) {
        if(!p.b || p.last+1>=now)continue;
        if(!p.deleting)Log("SMOKEPROBE #%d %p GONE: last update frame %llu (+%llu dead), not the stock delete (its rings were not empty)",
                            p.seq,static_cast<const void*>(p.b),p.last,p.last-p.died);
        else Log("SMOKEPROBE #%d: deleted by its own update, %llu frames after it died",p.seq,p.last-p.died);
        ProbeForget(p);
    }
    if(probeDropped) {
        Log("SMOKEPROBE: %u dead-round updates not followed (all %d probe slots busy)",probeDropped,kProbeRounds);
        probeDropped=0;
    }
}

// The probe's key: one barrage round (EDF6VC_BARRAGE_ROUND.SGO, its stock DEMOINDIRECTFIREE50 round's smoke unchanged)
// from 120 m up, 150 m ahead of the player, straight down onto the ground 300 m ahead (an unmarked round: not steered).
bool probeKeyDown=false;
void ProbeKey() noexcept {
    const int vk=Cfg().smokeProbeKey;
    if(vk<=0 || vk>=255)return;
    const bool down=(edf::AsyncKey(vk)&0x8000)!=0;
    const bool pressed=down && !probeKeyDown;
    probeKeyDown=down;
    if(!pressed)return;
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    if(pid!=GetCurrentProcessId() || MapHoldsKeys())return;
    const unsigned char* me=PlayerHuman();
    float from[3],aim[3];
    __try {
        if(!me || me[kDead]){Log("SMOKEPROBE key: no live player: nothing fired");return;}
        const float* pos=reinterpret_cast<const float*>(me+kPosition);
        const float* fwd=reinterpret_cast<const float*>(me+kMatrix+0x20);
        float fx=fwd[0],fz=fwd[2];
        const float len=std::hypot(fx,fz);
        if(!(len>1e-3f)){fx=0.0f;fz=1.0f;} else {fx/=len;fz/=len;}
        aim[0]=pos[0]+fx*300.0f;aim[2]=pos[2]+fz*300.0f;aim[1]=Top(aim[0],aim[2],pos[1]);
        from[0]=pos[0]+fx*150.0f;from[2]=pos[2]+fz*150.0f;from[1]=aim[1]+120.0f;
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("SMOKEPROBE key: the player could not be read: nothing fired");return;}
    const bool fired=BarrageFire(me,from,aim,0.0f,6.0f,12.0f,1.0f,false);
    Log("SMOKEPROBE key: barrage round %s from (%.0f %.0f %.0f) to the ground at (%.0f %.0f %.0f)",
        fired ? "fired" : "NOT fired (its SGO not preloaded this mission or the IFC refused)",static_cast<double>(from[0]),
        static_cast<double>(from[1]),static_cast<double>(from[2]),static_cast<double>(aim[0]),static_cast<double>(aim[1]),
        static_cast<double>(aim[2]));
}

// The capture's own shots (SmokeProbe with SmokeProbeCapture, src/smokecap.cpp ShotDue): the stock round the user saw,
// RM034A's opening artillery: the stock DemoIndirectFireE50 (jet_bay.cpp StockStrike) made on the ground straight ahead
// of the camera of a player who does not move (tests/autopilot/smokecap_run.py: nobody touches the game), as the
// mission's PointAirStrike makes it: its own wait, sky start, speed, gravity, size and flame (its SGO's IFC), so the
// fall, the impact and the flame and smoke after it are the mission's. The round comes down from a sky point hundreds
// of m off the point it is made on (0x2B43A0: the IFC's angles, not the object's matrix), so the first shot goes
// kFirstShot m ahead and the later ones, its start offset learnt (smokecap::SkyOffset), at the nearest distance from
// kShotNear to kShotFar whose whole flight is on the screen (smokecap::ShotFits).
constexpr float kFirstShot=500.0f,kShotNear=400.0f,kShotFar=2400.0f,kShotStep=50.0f;
void ProbeAuto() noexcept {
    if(!Cfg().smokeProbe || !Cfg().smokeProbeCapture)return;
    const unsigned char* me=PlayerHuman();
    bool alive=false;
    __try { alive=me && !me[kDead]; } __except(EXCEPTION_EXECUTE_HANDLER){alive=false;}
    float eye[3],dir[3];
    if(!alive || !CameraRay(eye,dir))return;   // no live player or no view yet (the mission still starting): no shot
    float fx=dir[0],fz=dir[2];
    const float len=std::hypot(fx,fz);
    if(!(len>1e-3f))return;                     // the camera straight up or down: no forward on the ground
    fx/=len;fz/=len;
    // The first shot 5 s after this player is first seen: the mission's start (its fade, the camera coming round) over.
    static const unsigned char* shooter=nullptr;
    static ULONGLONG shooterSince=0;
    if(me!=shooter){shooter=me;shooterSince=GameFrame();}
    if(GameFrame()-shooterSince<300 || !smokecap::ShotDue())return;
    const auto at=[&](float d,float* p) noexcept { p[0]=eye[0]+fx*d;p[2]=eye[2]+fz*d;p[1]=Top(p[0],p[2],eye[1]); };
    float aim[3],offset[3];
    float d=kFirstShot;
    const bool known=smokecap::SkyOffset(offset);
    bool fits=false;
    if(known) {
        for(float t=kShotNear;t<=kShotFar && !fits;t+=kShotStep){at(t,aim);fits=smokecap::ShotFits(aim,offset);if(fits)d=t;}
        if(!fits)Log("SMOKECAP no distance from %.0f to %.0f m ahead keeps the stock round's flight (start offset %.0f %.0f %.0f) on "
                     "the screen: made %.0f m ahead",static_cast<double>(kShotNear),static_cast<double>(kShotFar),
                     static_cast<double>(offset[0]),static_cast<double>(offset[1]),static_cast<double>(offset[2]),
                     static_cast<double>(kFirstShot));
    }
    at(d,aim);
    const bool fired=StockStrike(aim);
    smokecap::Fired(fired,nullptr,aim);
    Log("SMOKECAP shot: stock DemoIndirectFireE50 %s on the ground at (%.0f %.0f %.0f), %.0f m ahead of the eye (%.0f %.0f %.0f)%s, "
        "game frame %llu",fired ? "made" : "NOT made (not preloaded this mission or not a DemoIndirectFire)",
        static_cast<double>(aim[0]),static_cast<double>(aim[1]),static_cast<double>(aim[2]),static_cast<double>(d),
        static_cast<double>(eye[0]),static_cast<double>(eye[1]),static_cast<double>(eye[2]),
        !known ? " (its sky start not known yet)" : fits ? " (its whole flight on the screen)" : "",
        static_cast<unsigned long long>(GameFrame()));
}

// The probe's hide switch (ini SmokeProbeHide, hot-reloaded, bits): what RocketBullet01's draw (drawable vtable
// 0x17A3990 slot 1, 0x287B70) leaves out, so the user can tell in one run which of its parts is the light he sees go.
// Its pass 1 draws, while the round lives (+0xC34 bit 0 clear), a point light (0x112C860: radius +0xF08 x +0xF04,
// colour +0xB80); its pass 2 draws the smoke strip (+0x1150) and the flame strip (+0xF60) through 0x2F5940, then,
// while it lives, one camera-facing sprite (0x1155810: four corners of one point, the round's position +0x1340 under an
// identity matrix, size +0xF04, rotation 0, colour +0xB80; texture +0xF18 "Particle3_k.dds", material +0xF48, blend 2;
// nothing in it reads the velocity, so it is not stretched). Each bit skips one of those calls at its own call site:
// 1 the flame strip, 2 the head sprite, 4 the smoke strip, 8 the point light.
constexpr std::size_t kDrawSmokeCall=0x287C4E,kDrawFlameCall=0x287C64,kDrawSpriteCall=0x287DA9,kDrawLightCall=0x287C2C;
constexpr std::size_t kStripDraw=0x2F5940,kSpriteDraw=0x1155810,kLightDraw=0x112C860;
using StripDrawFn=void(__fastcall*)(void*,void*,void*);
using SpriteDrawFn=void(__fastcall*)(void*,void*,void*,void*,unsigned,unsigned);
using LightDrawFn=void(__fastcall*)(void*,float,void*,float,void*,float,float);
constexpr std::size_t kRocketSmoke=0x1150,kRocketFlame=0xF60,kStripVertices=0x158,kRocketDrawable=0xE90;
// The RocketBullet01 whose strip 0x2F5940 is drawing (its call site hooks below), and which strip (0 smoke, 1 flame).
thread_local const unsigned char* drawingRocket=nullptr;
thread_local int drawingStrip=-1;
// The strip hidden by SmokeProbeHide while followed: 0x2F5940 still lays its vertices (the probes and the capture's
// screen points read them) but the submit hook hands nothing to the renderer, so nothing of it is drawn.
thread_local bool hiddenStrip=false;
int HideBits() noexcept { return smokecap::Hide(Cfg().smokeProbeHide); }
// Counts a followed round's strip call (strip 0 smoke, 1 flame) and whether 0x2F5940 would submit it.
void ProbeStripCall(const unsigned char* strip,std::size_t off,int i) noexcept {
    if(!Cfg().smokeProbe)return;
    ProbeDraws* d=ProbeDrawsOf(strip-off);
    if(!d)return;
    ++d->calls[i];
    __try {
        const long long verts=At<long long>(strip,kStripVerts);
        d->verts[i]=verts;
        if(At<long long>(strip,kStripNodes)!=0 && verts>1)++d->would[i];
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
const unsigned char* drawingRocketOf(void* strip,std::size_t off) noexcept {
    return Cfg().smokeProbe ? static_cast<const unsigned char*>(strip)-off : nullptr;
}
void __fastcall HideSmokeStrip(void* strip,void* ctx,void* pass) noexcept {
    ProbeStripCall(static_cast<const unsigned char*>(strip),kRocketSmoke,0);
    drawingRocket=drawingRocketOf(strip,kRocketSmoke);drawingStrip=0;
    hiddenStrip=(HideBits()&4)!=0;
    if(!hiddenStrip || drawingRocket)reinterpret_cast<StripDrawFn>(image+kStripDraw)(strip,ctx,pass);
    drawingRocket=nullptr;hiddenStrip=false;
}
void __fastcall HideFlameStrip(void* strip,void* ctx,void* pass) noexcept {
    ProbeStripCall(static_cast<const unsigned char*>(strip),kRocketFlame,1);
    drawingRocket=drawingRocketOf(strip,kRocketFlame);drawingStrip=1;
    hiddenStrip=(HideBits()&1)!=0;
    if(!hiddenStrip || drawingRocket)reinterpret_cast<StripDrawFn>(image+kStripDraw)(strip,ctx,pass);
    drawingRocket=nullptr;hiddenStrip=false;
}

// The vertex dump (SMOKEPROBE): what RocketBullet01's strips hand the submit (0x2F5AA1: 0x11544F0, strip+0x158, 0x30 a
// vertex: position xyzw, colour rgba, +0x20 v, +0x24 width, +0x28 / +0x2C, as 0x2F5AC0 laid them and 0x2F5940 cleared
// their ends for +0xC0 / +0xC1), for the first two rounds that die while followed: each strip's last two frames alive
// and first three dead, into Mods\Plugins\smokeprobe_verts.txt, with the strip's +0xC0 / +0xC1, +0x108 (v mode) /
// +0x10C / +0x110 / +0x114, +0x1E8 (v start) and +0x168. Render thread only (the draw's): no locks.
constexpr std::size_t kStripEndsOff=0xC0,kStripVMode=0x108,kStripVStart=0x1E8,kVertexBytes=0x30;
constexpr int kDumpRounds=2,kDumpDeadFrames=3,kDumpTracks=16;
constexpr long long kDumpMostVerts=1024;
struct VertSnap {
    ULONGLONG frame=0; bool have=false,dead=false; unsigned char ends[2]{}; int vmode=0; float v[3]{},vstart=0.0f;
    long long n=0,count=0; std::vector<unsigned char> data;
};
struct VertTrack {
    const unsigned char* b=nullptr; ULONGLONG last=0,died=0; VertSnap alive[2][2]; ULONGLONG written[2]{};
    bool dumping=false; int round=0;
    std::string notes[2]; ULONGLONG noteFrame[2]{},drawableFrame=0;   // the last two frames alive: draw / submit lines
};
VertTrack vertTracks[kDumpTracks];
int vertRounds=0;
std::FILE* vertFile=nullptr;

void TakeVerts(VertSnap& v,const unsigned char* strip,const void* verts,unsigned long long n,ULONGLONG frame,bool dead) noexcept {
    v.frame=frame;v.dead=dead;v.have=true;
    v.ends[0]=At<unsigned char>(strip,kStripEndsOff);v.ends[1]=At<unsigned char>(strip,kStripEndsOff+1);
    v.vmode=At<int>(strip,kStripVMode);
    for(int k=0;k<3;++k)v.v[k]=At<float>(strip,kStripVMode+4+4*k);
    v.vstart=At<float>(strip,kStripVStart);
    v.count=At<long long>(strip,kStripVerts);
    v.n=static_cast<long long>(n);
    const long long keep=v.n<kDumpMostVerts ? v.n : kDumpMostVerts;
    try{v.data.assign(static_cast<const unsigned char*>(verts),static_cast<const unsigned char*>(verts)+keep*static_cast<long long>(kVertexBytes));}
    catch(...){v.data.clear();}
}

void WriteVerts(const VertTrack& t,int strip,const VertSnap& v) noexcept {
    if(!vertFile || !v.have)return;
    std::fprintf(vertFile,"#%d %p %s frame %llu %s ends c0=%u c1=%u vmode %d v10C %g v110 %g v114 %g v1E8 %g count168 %lld submitted %lld\n",
                 t.round,static_cast<const void*>(t.b),strip ? "flame+0xF60" : "smoke+0x1150",v.frame,v.dead ? "DEAD" : "alive",
                 v.ends[0],v.ends[1],v.vmode,static_cast<double>(v.v[0]),static_cast<double>(v.v[1]),static_cast<double>(v.v[2]),
                 static_cast<double>(v.vstart),v.count,v.n);
    const std::size_t verts=v.data.size()/kVertexBytes;
    for(std::size_t i=0;i<verts;++i) {
        float f[12];
        std::memcpy(f,v.data.data()+i*kVertexBytes,sizeof f);
        std::fprintf(vertFile,"  %3zu pos %.2f %.2f %.2f %g col %g %g %g %g v %g w %g x %g %g\n",i,static_cast<double>(f[0]),
                     static_cast<double>(f[1]),static_cast<double>(f[2]),static_cast<double>(f[3]),static_cast<double>(f[4]),
                     static_cast<double>(f[5]),static_cast<double>(f[6]),static_cast<double>(f[7]),static_cast<double>(f[8]),
                     static_cast<double>(f[9]),static_cast<double>(f[10]),static_cast<double>(f[11]));
    }
    std::fflush(vertFile);
}

bool OpenVertFile() noexcept {
    if(vertFile)return true;
    wchar_t path[MAX_PATH];
    const DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
    wchar_t* slash=n && n<MAX_PATH ? wcsrchr(path,L'\\') : nullptr;
    if(!slash)return false;
    *slash=0;
    if(wcscat_s(path,L"\\Mods\\Plugins\\smokeprobe_verts.txt")!=0 || _wfopen_s(&vertFile,path,L"w")!=0)vertFile=nullptr;
    if(!vertFile)Log("SMOKEPROBE verts: Mods\\Plugins\\smokeprobe_verts.txt could not be opened");
    return vertFile!=nullptr;
}

// The track of RocketBullet01 `b` this frame (nullptr: not to be written): made while it is alive (the least recently
// seen not dumping one replaced when all are taken); on its first dead frame, while fewer than two rounds were dumped,
// the file opened and its last two frames alive (notes, then vertices) written; past its third dead frame, nullptr
// (and the file closed once the second round is through).
VertTrack* VertTrackOf(const unsigned char* b,ULONGLONG frame,bool dead) noexcept {
    if(vertRounds>=kDumpRounds && !vertFile)return nullptr;
    VertTrack* t=nullptr;
    for(auto& q:vertTracks)if(q.b==b){t=&q;break;}
    if(!t) {
        if(dead)return nullptr;   // never seen alive: nothing to compare
        t=&vertTracks[0];
        for(auto& q:vertTracks){if(!q.b){t=&q;break;} if(q.last<t->last && !q.dumping)t=&q;}
        if(t->dumping)return nullptr;
        *t=VertTrack{};
        t->b=b;
    }
    t->last=frame;
    if(!dead)return t;
    if(!t->dumping) {
        if(vertRounds>=kDumpRounds || !OpenVertFile())return nullptr;
        t->dumping=true;t->died=frame;t->round=++vertRounds;
        for(int j=0;j<2;++j)if(!t->notes[j].empty())std::fputs(t->notes[j].c_str(),vertFile);
        for(int k=0;k<2;++k)for(int j=0;j<2;++j)WriteVerts(*t,k,t->alive[k][j]);
        Log("SMOKEPROBE verts: round #%d %p dumped to smokeprobe_verts.txt (its last frames alive, then %d dead)",t->round,
            static_cast<const void*>(b),kDumpDeadFrames);
    }
    if(frame-t->died>=static_cast<ULONGLONG>(kDumpDeadFrames)) {
        if(vertRounds>=kDumpRounds) {
            bool busy=false;
            for(auto& q:vertTracks)if(q.dumping && frame-q.died<static_cast<ULONGLONG>(kDumpDeadFrames))busy=true;
            if(!busy && vertFile){std::fclose(vertFile);vertFile=nullptr;}
        }
        return nullptr;
    }
    return t;
}
// One line for `t`: kept with its frame while alive (the last two frames'), written at once when dead.
void VertNote(VertTrack& t,ULONGLONG frame,bool dead,const char* line) noexcept {
    if(dead){if(vertFile){std::fputs(line,vertFile);std::fflush(vertFile);} return;}
    try {
        if(t.noteFrame[1]!=frame){t.notes[0]=std::move(t.notes[1]);t.noteFrame[0]=t.noteFrame[1];t.notes[1].clear();t.noteFrame[1]=frame;}
        t.notes[1]+=line;
    } catch(...) {}
}

// From the submit hook, for a RocketBullet01 strip (drawingRocket / drawingStrip set by its call site's hook): the
// renderer's state going in (+0x20 the target kind it last saw, *(+8)+0xFF8 the current one, +0xFD4 the variant
// +0x20 picks, +0xFA8 the dirty bits; ctx+0x18 -2: 11541C0 skipped when nothing is dirty), then the vertices.
void ProbeVerts(void* r,void* ctx,const void* matrix,const unsigned char* b,int strip,const void* verts,unsigned long long n,
                unsigned long long flag) noexcept {
    const ULONGLONG frame=GameFrame();
    const unsigned char* s=b+(strip ? kRocketFlame : kRocketSmoke);
    const bool dead=(At<std::uint32_t>(b,kProbeDead)&1u)!=0;
    VertTrack* t=VertTrackOf(b,frame,dead);
    if(!t)return;
    const auto* R=static_cast<const unsigned char*>(r);
    char line[320];
    std::snprintf(line,sizeof line,"#%d %p submit frame %llu %s %s ctx %p matrix %p R+20 %d now %d fd4 %d fa8 0x%X fb4 %d fd0 %d ctx+18 %d mode+0xC %d +0x118 %llu n %llu\n",
                  t->round,static_cast<const void*>(b),frame,dead ? "DEAD" : "alive",strip ? "flame" : "smoke",ctx,matrix,
                  At<int>(R,0x20),At<int>(At<const unsigned char*>(R,8),0xFF8),At<int>(R,0xFD4),At<unsigned>(R,0xFA8),
                  At<int>(R,0xFB4),At<int>(R,0xFD0),At<int>(ctx,0x18),At<int>(s,0xC),flag&0xFF,n);
    VertNote(*t,frame,dead,line);
    if(!dead) {
        VertSnap* a=t->alive[strip];
        if(!(a[1].have && a[1].frame==frame)){a[0]=std::move(a[1]);a[1]=VertSnap{};}
        TakeVerts(a[1],s,verts,n,frame,false);
        return;
    }
    if(t->written[strip]==frame+1)return;   // one dump a frame (a second view's submit the same)
    t->written[strip]=frame+1;
    VertSnap v;
    TakeVerts(v,s,verts,n,frame,true);
    WriteVerts(*t,strip,v);
}
// From RocketBullet01's draw (drawable slot 1): who called it (EDF.dll offsets of the five frames above), with which
// ctx and pass, and once a frame the drawable's first 0x100 bytes (+0x10 the Umbra object, +0x20 its bits, +0x50 the
// box centre, +0x64 its radius 0x11B30C0 wrote).
void ProbeDrawCaller(const unsigned char* drawable,void* ctx,unsigned long long pass) noexcept {
    const unsigned char* b=drawable-kRocketDrawable;
    const ULONGLONG frame=GameFrame();
    const bool dead=(At<std::uint32_t>(b,kProbeDead)&1u)!=0;
    VertTrack* t=VertTrackOf(b,frame,dead);
    if(!t)return;
    void* frames[6]{};
    const USHORT got=RtlCaptureStackBackTrace(2,6,frames,nullptr);
    char line[512];
    int at=std::snprintf(line,sizeof line,"#%d %p draw frame %llu %s pass %llu ctx %p callers",t->round,static_cast<const void*>(b),
                         frame,dead ? "DEAD" : "alive",pass,ctx);
    for(USHORT i=0;i<got && at>0 && at<static_cast<int>(sizeof line)-40;++i) {
        const auto* f=static_cast<const unsigned char*>(frames[i]);
        at+=f>=image && f<image+0x4000000 ? std::snprintf(line+at,sizeof line-at," +0x%zX",static_cast<std::size_t>(f-image))
                                          : std::snprintf(line+at,sizeof line-at," %p",frames[i]);
    }
    if(at>0 && at<static_cast<int>(sizeof line)-2){line[at]='\n';line[at+1]=0;}
    VertNote(*t,frame,dead,line);
    if(t->drawableFrame==frame+1)return;
    t->drawableFrame=frame+1;
    for(int row=0;row<8;++row) {
        at=std::snprintf(line,sizeof line,"#%d %p drawable frame %llu %s +%02X:",t->round,static_cast<const void*>(b),frame,
                         dead ? "DEAD" : "alive",row*0x20);
        for(int k=0;k<8 && at>0 && at<static_cast<int>(sizeof line)-12;++k)
            at+=std::snprintf(line+at,sizeof line-at," %08X",At<std::uint32_t>(drawable,static_cast<std::size_t>(row*0x20+k*4)));
        if(at>0 && at<static_cast<int>(sizeof line)-2){line[at]='\n';line[at+1]=0;}
        VertNote(*t,frame,dead,line);
    }
}
void ProbeVertsGuarded(void* r,void* ctx,const void* matrix,const unsigned char* b,int strip,const void* verts,
                       unsigned long long n,unsigned long long flag) noexcept { ProbeVerts(r,ctx,matrix,b,strip,verts,n,flag); }
void ProbeDrawCallerGuarded(const unsigned char* drawable,void* ctx,unsigned long long pass) noexcept { ProbeDrawCaller(drawable,ctx,pass); }
// 0x2F5940's submit (0x2F5AA1: 0x11544F0(renderer, ctx, matrix, strip+0x158 vertices, strip+0x168 count, strip+0x118,
// 0, 0)), every strip's: a followed round's strip is told by its vertex array.
constexpr std::size_t kStripSubmitCall=0x2F5AA1,kStripSubmit=0x11544F0;
using SubmitFn=void(__fastcall*)(void*,void*,void*,void*,unsigned long long,unsigned long long,unsigned long long,
                                 unsigned long long);
void __fastcall ProbeSubmit(void* r,void* ctx,void* matrix,void* verts,unsigned long long n,unsigned long long a,
                            unsigned long long c,unsigned long long e) noexcept {
    if(Cfg().smokeProbe && verts) {
        for(auto& d:probeDraws) {
            const unsigned char* b=d.b.load(std::memory_order_relaxed);
            if(!b)continue;
            __try {
                if(At<void*>(b,kRocketSmoke+kStripVertices)==verts)++d.submitted[0];
                else if(At<void*>(b,kRocketFlame+kStripVertices)==verts)++d.submitted[1];
            } __except(EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    if(drawingRocket && verts) {
        __try { ProbeVertsGuarded(r,ctx,matrix,drawingRocket,drawingStrip,verts,n,a); } __except(EXCEPTION_EXECUTE_HANDLER) {}
        __try {
            smokecap::Strip(drawingRocket,drawingStrip,verts,n,(At<std::uint32_t>(drawingRocket,kProbeDead)&1u)!=0);
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
        if(hiddenStrip)return;
    }
    reinterpret_cast<SubmitFn>(image+kStripSubmit)(r,ctx,matrix,verts,n,a,c,e);
}
// RocketBullet01's draw (drawable vtable 0x17A3990 slot 1), chained: a followed round's passes counted.
constexpr std::size_t kRocketDrawVtable=0x17A3990,kSlotDraw=1;
using DrawFn=void(__fastcall*)(void*,void*,unsigned long long);
void* nextRocketDraw=nullptr;
void __fastcall ProbeRocketDraw(void* drawable,void* ctx,unsigned long long pass) noexcept {
    if(Cfg().smokeProbe) {
        if(ProbeDraws* d=ProbeDrawsOf(static_cast<const unsigned char*>(drawable)-kRocketDrawable)) {
            const unsigned p=static_cast<unsigned>(pass);
            if(p==1 || p==2)++d->pass[p-1];
        }
        __try { ProbeDrawCallerGuarded(static_cast<const unsigned char*>(drawable),ctx,pass); } __except(EXCEPTION_EXECUTE_HANDLER) {}
    }
    reinterpret_cast<DrawFn>(nextRocketDraw)(drawable,ctx,pass);
}
void __fastcall HideHeadSprite(void* draw,void* ctx,void* matrix,void* sprite,unsigned count,unsigned flags) noexcept {
    if(HideBits()&2)return;
    reinterpret_cast<SpriteDrawFn>(image+kSpriteDraw)(draw,ctx,matrix,sprite,count,flags);
}
void __fastcall HidePointLight(void* lights,float a,void* at,float radius,void* colour,float b,float c) noexcept {
    if(HideBits()&8)return;
    reinterpret_cast<LightDrawFn>(image+kLightDraw)(lights,a,at,radius,colour,b,c);
}
int InstallProbeHide() noexcept {
    struct Site { std::size_t at,target; void* hook; };
    const Site sites[]={{kDrawFlameCall,kStripDraw,reinterpret_cast<void*>(&HideFlameStrip)},
                        {kDrawSpriteCall,kSpriteDraw,reinterpret_cast<void*>(&HideHeadSprite)},
                        {kDrawSmokeCall,kStripDraw,reinterpret_cast<void*>(&HideSmokeStrip)},
                        {kDrawLightCall,kLightDraw,reinterpret_cast<void*>(&HidePointLight)},
                        {kStripSubmitCall,kStripSubmit,reinterpret_cast<void*>(&ProbeSubmit)}};
    int done=0;
    for(const Site& s:sites) {
        bool changed=false;
        if(RedirectCall(image+s.at,image+s.target,s.hook,changed) || changed)++done;
        else Log("SMOKEPROBE hide: the call at EDF.dll+0x%zX was not redirected",s.at);
    }
    if(edf::ChainVtableSlot(reinterpret_cast<void**>(image+kRocketDrawVtable)+kSlotDraw,reinterpret_cast<void*>(&ProbeRocketDraw),
                            &nextRocketDraw))++done;
    else Log("SMOKEPROBE: RocketBullet01's draw (vtable 0x%zX slot %zu) not chained",kRocketDrawVtable,kSlotDraw);
    return done;
}

void __fastcall UpdateHook(void* b,void* a2,void* a3,void* a4) noexcept {
    ProbeUpdate(static_cast<const unsigned char*>(b),kProbeRocket);
    __try { Steer(static_cast<unsigned char*>(b)); } __except(EXCEPTION_EXECUTE_HANDLER){}
    nextUpdate(b,a2,a3,a4);
}

// GrenadeBullet01's update (vtable 0x17A17E0, and _MapNoDamage's 0x17A16E8: the same 0x264AB0), chained over
// andryusha.cpp's and EDF6AutoTurret's: the probe only.
constexpr std::size_t kGrenadeVtables[]={0x17A17E0,0x17A16E8};
void* nextGrenade[2]{};
template<int I> void __fastcall GrenadeProbeHook(void* b,void* a2,void* a3,void* a4) noexcept {
    ProbeUpdate(static_cast<const unsigned char*>(b),kProbeGrenade);
    reinterpret_cast<UpdateFn>(nextGrenade[I])(b,a2,a3,a4);
}

// ---- online (barrage_net_protocol.h) ----
std::uint32_t origin=0,serial=0;   // this machine's barrages: its run, the last one's number in it
barrage_net::Heard heard;          // the peers' barrages played here
// This machine's player's barrage told to every peer that has the channel, its caller by its mission slot
// (net_object_ref.h, a fallen caller's too; a caller that is no player of this mission's: nobody else can find it, nothing
// sent).
void Tell(int kind,const unsigned char* caller,const float* at,const float* heading,float damage,bool steel) noexcept {
    if(!plugin_net::Ready())return;
    if(!origin)origin=plugin_net::NewOrigin();
    barrage_net::Msg m;
    m.steel=steel;m.kind=kind;m.origin=origin;m.serial=++serial;m.damage=damage;
    std::memcpy(m.at,at,12);std::memcpy(m.heading,heading,12);
    bool id=false;
    __try {
        id=EncodeNetRef(caller,m.caller) && netref::IsPlayer(m.caller);
        m.team=At<std::int32_t>(caller,kTeam);
    } __except(EXCEPTION_EXECUTE_HANDLER){id=false;}
    unsigned char bytes[barrage_net::kWire];
    if(!id || !barrage_net::Encode(m,bytes,sizeof(bytes))) {
        Log("BARRAGE NET %s: not told to the peers (%s)",barrage::kKindNames[kind],id ? "it does not encode" : "the caller is no player of this mission's");
        return;
    }
    const std::uint32_t sent=plugin_net::Broadcast(bytes,sizeof(bytes));
    Log("BARRAGE NET %s %08X:%u told to %u peer(s)",barrage::kKindNames[kind],m.origin,m.serial,sent);
}
}  // namespace

namespace {
// A barrage of `kind` at `at` along `heading` for side `team` (its guided rounds' enemies), its rounds fired by `caller`
// (their owner; nullptr: the warning alone, no rounds: a peer's barrage whose caller and side have no object here).
// `tell`: this machine's player's own, told to every peer.
BarrageResult Start(int kind,const unsigned char* caller,std::int32_t team,const float* at,const float* heading,float damage,
                    bool tell,bool steel) noexcept {
    if(kind<0 || kind>=barrage::kKinds || !at || !heading || !std::isfinite(at[0]+at[1]+at[2]+heading[0]+heading[2])) {
        Log("BARRAGE not started: no kind / caller / target");
        return BarrageResult::noTarget;
    }
    if(!hooked || (MissileKind(static_cast<Kind>(kind)) && !missileHooked)) {
        Log("BARRAGE not started: the rockets' flight hook is not in (unexpected EDF.dll code)");
        return BarrageResult::noHook;
    }
    int i=-1;
    for(int k=0;k<kMaxShows;++k)if(!shows[k].on){i=k;break;}
    if(i<0) {
        Log("BARRAGE not started: %d barrages fly already (the most at once)",kMaxShows);
        return BarrageResult::full;
    }
    Show& s=shows[i];
    Clear(s);
    s.kind=static_cast<Kind>(kind);
    if(caller)s.caller=ObjRef::Of(caller);
    if(caller && !objref::Exists(s.caller)) {
        s.caller.Reset();
        Log("BARRAGE not started: its caller is gone");
        return BarrageResult::noCaller;
    }
    s.by=caller;
    s.damage=std::isfinite(damage) && damage>0.0f ? damage : 0.0f;
    barrage::Setup setup;
    std::memcpy(setup.target,at,12);
    setup.target[1]=Top(at[0],at[2],at[1]);
    std::memcpy(setup.heading,heading,12);
    setup.steel=steel;
    setup.seed=barrage::Seed(at,heading,kind);
    setup.worldHalf=HavokHalf();
    // What the plan is made from (online every machine plans its own copy from the call it heard: these must agree from
    // machine to machine for the rounds to). The guided rockets' aims are each machine's own view of the enemies: each is
    // logged below, and the round count in the line after the plan.
    Log("BARRAGE %s plan from: seed %016llX at (%.3f, %.3f, %.3f) ground %.3f heading (%.4f, %.4f, %.4f) world half %.1f "
        "damage %.1f",barrage::kKindNames[kind],static_cast<unsigned long long>(setup.seed),at[0],at[1],at[2],setup.target[1],
        heading[0],heading[1],heading[2],setup.worldHalf,s.damage);
    Aims aims;
    if(s.kind==Kind::guided) {
        std::memcpy(aims.at,setup.target,12);
        __try { VisitEnemiesOf(team,&SeeAim,&aims); } __except(EXCEPTION_EXECUTE_HANDLER){aims.n=0;}
        setup.aims=aims.n;setup.aim=aims.pts;
        for(int a=0;a<aims.n;++a)Log("BARRAGE guided aim %d: (%.1f, %.1f, %.1f)",a,aims.pts[a][0],aims.pts[a][1],aims.pts[a][2]);
    }
    s.n=barrage::Plan(s.kind,setup,[](float x,float z,float y){return Top(x,z,y);},s.rounds,kMaxRounds);
    // In launch order (the creeping barrage's and the MRSI's are planned by where they land).
    for(int a=1;a<s.n;++a)for(int b=a;b>0 && s.rounds[b].launch<s.rounds[b-1].launch;--b) {
        const Round t=s.rounds[b];s.rounds[b]=s.rounds[b-1];s.rounds[b-1]=t;
    }
    s.end=barrage::EndFrame(s.rounds,s.n);
    s.start=GameFrame();
    s.on=s.n>0 && caller;
    if(!s.on){if(caller)s.caller.Reset();s.by=nullptr;}
    Log("BARRAGE %s at (%.0f, %.0f, %.0f): %d rounds over %.1f s, damage %.0f a round%s",barrage::kKindNames[kind],setup.target[0],
        setup.target[1],setup.target[2],s.n,static_cast<float>(s.end)/60.0f,s.damage,
        s.kind==Kind::guided ? (aims.n ? ", aimed at enemies" : ", no enemy near: round the mark") : "");
    if(!s.n)return BarrageResult::noRounds;
    // Replayed calls use the same path as the caller. No occupancy is
    // booked by a request that failed validation or made no rounds.
    StreamWorldHoldLocal(setup.target,barrage::Footprint(setup.target,s.rounds,s.n),60000);
    WarnBarrage(kind,setup.target,heading,s.end,steel);
    if(s.kind==Kind::ether)RuneBeaconShow(setup.target,s.rounds,s.n);   // its pillars' light, every machine
    if(!caller)return BarrageResult::noCaller;   // the warning alone (a peer's barrage with nothing here to fire it)
    if(tell)Tell(kind,caller,at,heading,s.damage,steel);   // this machine's player's: every peer plays it too
    return BarrageResult::started;
}
}  // namespace

BarrageResult BarrageStart(int kind,const unsigned char* caller,const float* at,const float* heading,float damage,bool steel) noexcept {
    if(!caller) {
        Log("BARRAGE not started: no kind / caller / target");
        return BarrageResult::noTarget;
    }
    std::int32_t team=0;
    __try { team=At<std::int32_t>(caller,kTeam); } __except(EXCEPTION_EXECUTE_HANDLER){return BarrageResult::noCaller;}
    return Start(kind,caller,team,at,heading,damage,IsPlayer(caller),steel);
}

#ifdef EDF6VehicleCrew_EXPORTS
// Offline diagnostic on the ordinary launch path. No custom round or
// collision override: compare approaches along both axes on one map.
extern "C" __declspec(dllexport) unsigned EDF6VehicleCrew_CruiseSampleV1() noexcept {
    if(!GetModuleHandleW(L"EDF6Autopilot.dll") || !Cfg().debug || !ConfirmedOfflineSession())return 0;
    auto* const human=PlayerHuman();
    if(!human || human[kDead])return 0;
    const auto* p=reinterpret_cast<const float*>(human+kPosition);
    const float headings[4][3]={{1,0,0},{-1,0,0},{0,0,1},{0,0,-1}};
    unsigned count=0;
    for(const auto& h:headings) {
        const float at[3]={p[0]+400.f*h[0],p[1],p[2]+400.f*h[2]};
        if(BarrageStart(static_cast<int>(Kind::cruise),human,at,h,6000.f,false)==BarrageResult::started)++count;
    }
    return count;
}
#endif

// MissileBullet01 consumes its recorded hit before calling the motion
// setter (0x26A8AC before 0x26AB6E). A normal impact therefore cannot be
// inferred from the last steering update. Called while the round is live.
void BarrageMissileTerminal(const unsigned char* b,std::size_t hits,bool dead) noexcept {
    const auto bits=At<std::uint32_t>(b,kMark);
    const int slot=barrage::FlightSlot(bits,true);
    if(slot<0)return;
    const Slot& sl=slots[slot];
    if(sl.show<0)return;
    auto& s=shows[sl.show];
    if(s.kind!=Kind::cruise || !s.on)return;
    const auto event=barrage::Terminal(hits,dead,At<std::int32_t>(b,kAge),At<std::int32_t>(b,kLife));
    if(event==barrage::FlightEvent::unseen)return;
    s.launches.Observe(sl.round);
    if(Cfg().debug)TraceCruise(s,sl,b,event,hits);
}

void BarrageTick() noexcept {
    for(int i=0;i<kMaxShows;++i) {
        Show& s=shows[i];
        if(!s.on)continue;
        CheckCaller(s);
        const int frame=static_cast<int>(GameFrame()-s.start);
        while(s.next<s.n && s.rounds[s.next].launch<=frame)Fire(i,s.next++);   // in launch order (BarrageStart)
        if(frame>=s.end)Finish(i,"its time");
    }
    ProbeTick();
    ProbeKey();
    ProbeAuto();
    RuneBeaconTick();
}

void ResetBarrages() noexcept {
    for(auto& s:shows)s=Show{};   // its caller's weak goes with it
    for(auto& sl:slots)sl=Slot{};
    nextSlot=0;
    origin=plugin_net::NewOrigin();serial=0;heard.Clear();
    ResetRuneBeacon();
}

// ---- the channel (plugin_net.h: BRGS) ----
namespace {
int netLogs=0;
bool ReceiveBarrageNetwork(std::uint32_t peer,const char* puid,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    barrage_net::Msg m;
    if(!barrage_net::Decode(bytes,size,m)) {
        if(netLogs++<16)Log("BARRAGE NET peer %u: a message that does not read (%zu bytes): dropped",peer,size);
        return true;
    }
    // The caller must be the sender's own player (a peer never starts a barrage for another machine's): found here, fallen
    // too, by its PUID; not here, by its slot's member (SenderOwns).
    NetResolved who{};
    bool sender=false;
    __try { sender=ResolveNetRef(m.caller,NetLife::present,&who) && SenderOwns(who,puid); } __except(EXCEPTION_EXECUTE_HANDLER){sender=false;}
    if(!sender) {
        if(netLogs++<16)Log("BARRAGE NET peer %u: barrage %08X:%u names a caller that is not its sender's player: dropped",peer,
                            m.origin,m.serial);
        return true;
    }
    if(!heard.First(m.origin,m.serial))return true;
    // Its rounds are fired by its caller's copy here (their damage zeroed: jet_bay.cpp ShellMake, the caller is another
    // machine's), the guided aims the sender's side's (m.team). Without that copy (left, deleted) a stand-in of its side fires
    // them: this machine's player when it is of that side and alive, the rounds' damage zero outright (the stand-in is this
    // machine's, whose shots would count: the hit is the caller's machine's alone). No stand-in: the warning alone, as an
    // ultimate whose caller is not here plays its effects only.
    const unsigned char* by=static_cast<const unsigned char*>(who.obj.obj);
    float damage=m.damage;
    const char* how="its caller";
    if(!who.found) {
        by=nullptr;damage=0.0f;how="the warning alone (its caller is not here, no player of its side here)";
        __try {
            const unsigned char* me=PlayerHuman();
            if(me && Readable(me,kDead+1) && !me[kDead] && At<std::int32_t>(me,kTeam)==m.team) {
                by=me;how="a stand-in (its caller is not here: this machine's player, no damage)";
            }
        } __except(EXCEPTION_EXECUTE_HANDLER){by=nullptr;}
    }
    const BarrageResult got=Start(m.kind,by,m.team,m.at,m.heading,damage,false,m.steel);
    Log("BARRAGE NET peer %u's barrage %08X:%u (%s): %s here, by %s",peer,m.origin,m.serial,barrage::kKindNames[m.kind],
        got==BarrageResult::started ? "played" : got==BarrageResult::noCaller && !by ? "warned" : "not played",how);
    return true;
}
void ResetBarrageNetwork() noexcept {}
}  // namespace

plugin_net::Channel BarrageNetChannel() noexcept {
    plugin_net::Channel c;
    c.local=true;c.name="barrage";c.magic=barrage_net::kMagic;c.version=barrage_net::kVersion;
    c.minSize=c.maxSize=barrage_net::kWire;
    c.receive=&ReceiveBarrageNetwork;c.reset=&ResetBarrageNetwork;
    return c;
}

BarrageDrawState BarrageDrawObserver() noexcept {
    return {reinterpret_cast<const void*>(&ProbeRocketDraw),nextRocketDraw,{
        {kDrawLightCall,kLightDraw,reinterpret_cast<const void*>(&HidePointLight)},
        {kDrawSmokeCall,kStripDraw,reinterpret_cast<const void*>(&HideSmokeStrip)},
        {kDrawFlameCall,kStripDraw,reinterpret_cast<const void*>(&HideFlameStrip)},
        {kDrawSpriteCall,kSpriteDraw,reinterpret_cast<const void*>(&HideHeadSprite)},
        {kStripSubmitCall,kStripSubmit,reinterpret_cast<const void*>(&ProbeSubmit)}
    }};
}

bool InstallBarrages() noexcept {
    __try {
        if(!Matches(kUpdate,kUpdateSig,sizeof(kUpdateSig)) || !Matches(kCoreStepCall,kCoreStepSig,sizeof(kCoreStepSig)) ||
           !Matches(kBirthHit,kBirthHitSig,sizeof(kBirthHitSig))) {
            Log("HOOK barrages=0 (unexpected EDF.dll code: the barrage calls stay stock bombers)");
            return false;
        }
        const auto slot=reinterpret_cast<void**>(image+kVtable)+kSlotUpdate;
        void* const current=*slot;
        if(current!=image+kUpdate)Log("BARRAGE rocket update: chaining onto %p (another plugin)",current);
        nextUpdate=reinterpret_cast<UpdateFn>(current);
        hooked=PatchVtableSlot(slot,current,reinterpret_cast<void*>(&UpdateHook));
        bool changed=false;
        missileHooked=Matches(kMissileMotionCall-7,kMissileMotionCode,sizeof(kMissileMotionCode)) &&
            (RedirectCall(image+kMissileMotionCall,image+kMissileMotion,reinterpret_cast<void*>(&SetMissileMotion),changed) || changed);
        Log("HOOK barrages=%d (the long-range barrages' rounds flown by the plugin)",hooked);
        Log("HOOK barrage missile curves=%d",missileHooked);
        const bool grenades=edf::ChainVtableSlot(reinterpret_cast<void**>(image+kGrenadeVtables[0])+kSlotUpdate,
                                                 reinterpret_cast<void*>(&GrenadeProbeHook<0>),&nextGrenade[0]) &&
                            edf::ChainVtableSlot(reinterpret_cast<void**>(image+kGrenadeVtables[1])+kSlotUpdate,
                                                 reinterpret_cast<void*>(&GrenadeProbeHook<1>),&nextGrenade[1]);
        Log("HOOK barrage smoke probe grenades=%d (SMOKEPROBE on GrenadeBullet01's update, off unless SmokeProbe=1)",grenades);
        Log("HOOK barrage smoke probe hide=%d/6 (RocketBullet01 draw calls skipped by SmokeProbeHide bits, none unless set; its draws counted for SMOKEPROBE)",InstallProbeHide());
        if(Cfg().smokeProbeCapture)smokecap::Install();
        if(hooked)InstallRuneBeacon();   // the Rune Blade's beacon starts the kind ether (runeblade_beacon.h)
        return hooked;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}  // namespace crew
