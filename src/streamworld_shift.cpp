// Origin shifts and the standalone autopilot probe (docs/re/streamworld-re.md
// §3.1, §9.1 step 0; streamworld_shift.h). Only the standalone experiment
// needs EDF6VehicleCrew_StreamWorldShiftV1. The live room uses MoveEverything.
//
// shiftWorld (H, docs/re/streamworld-re.md §3.1): the write interface (holder +0x18, vtable 0x18BC740) slot 76 = 0xDAF740
// (this, const hkVector4* offset; the offset read with MOVAPS: 16-byte aligned). It records command 0x380200 when a
// recorder is set (+0x868), then 0xE84BD0(holder, offset): offset.w zeroed, slot 15 (0xDA72A0) flushes the pending adds,
// ShiftWorldTask (0xE83B40) run at once (0xE84620: motions, bodies' positions and float AABBs), the broadphase's
// vfunc +0x20 (0x16075A0, a float add over the tree), then the finalize 0xE84210: the bounds +0x4F0 / +0x500 moved
// (0xE84529..41), the space splitter (+0x4D0, 0x18C19B0) slot 2 0xE7C620, 0xE4C7C0(+0x4B8), the shifted signal +0x738.
// The holders: world 0 = *(g+0x68), world 1 = *(g+0x188), g = *(EDF+0x20B2958). Called here at TP::kAfterHudPublish:
// the game thread, after both steps of the frame's System::update (0x1199359, 0x1199479), where terrain_destruct.cpp
// writes Havok too; FlushObjectUpdates first (the bone -> proxy writes the workers queued).
//
// The game side moved with it (§3.2): every GameObject on System's update list (+0x448, count +0x458) its position
// +0x90 (the matrix's last row; children are not on the list and follow their parent), the four cameras' eye +0x250
// and, for a CharacterGhostCamera (vtable 0x1768C10), its eased eye / look +0x630 / +0x640. Only the probe moves the
// move-area box. The live room also moves the rounds and calls TellOriginShifted. For converted missions the live
// path reprojects original FMEX leaves and point lookups. The standalone probe logs its own omissions.
#include "streamworld_shift.h"
#include "streamworld_shift_logic.h"
#include "streamworld_shift_exposure.h"
#include "streamworld_shift_reserve.h"
#include "streamworld_shift_recovery.h"
#include "streamworld_anchor.h"
#include "streamworld_origin_limits.h"
#include "streamworld_island_probe.h"
#include "streamworld_island_plan.h"
#include "streamworld_point.h"
#include "streamworld_round_walk.h"
#include "mission_point.h"
#include "edf/patch.h"
#include "creep_probe.h"
#include "streamworld.h"
#include "world.h"
#include "mapbounds.h"
#include "debug_spawn.h"
#include "debug_spawn_api.h"
#include "edf_layout.h"
#include "heli.h"
#include "memory.h"
#include "netprobe.h"
#include "object_update_mt.h"
#include "origin_shift.h"
#include "objref.h"
#include "plugin_log.h"
#include "config.h"
#include "host_settings.h"
#include "gravity.h"
#include "scene.h"
#include "scene_object.h"
#include <Windows.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

namespace crew {
namespace {
using swshift::Mode;
using swshift::Request;
using swshift::Tag;

// Havok (terrain_destruct.cpp, tests/autopilot/physics_probe.cpp have the same layout).
constexpr std::size_t kHavokGlobal=0x20B2958,kHolders[2]={0x68,0x188};
constexpr std::size_t kWriteIface=0x18,kWorldIface=0x20,kWriteVtbl=0x18BC740,kWorldVtbl=0x18BC9C0;
constexpr std::size_t kShiftSlot=76,kRebuildSlot=47;
constexpr unsigned kShiftWorld=0xDAF740,kShiftWorldBody=0xE84BD0,kRebuildBody=0xE4F1D0;
constexpr std::size_t kSetPositionSlot=18;
constexpr unsigned kSetBodyPosition=0xE51040;   // (iface, id, const double[4], activation): what the stock wrapper 0x11B1A00 calls
// Every round in flight (blastsound.cpp, streamworld.cpp AddShells): the list, its sentinel, the node's core, its position.
constexpr unsigned kBulletSystem=0x20B32F0;
constexpr std::size_t kSystemSentinel=8,kNodeCore=0x10,kCorePos=0xB80;
constexpr std::size_t kCoreSweep=0xBB0,kCoreMode=0xAF0;
// Require the same initial write, common post-step copy and actual
// broadphase/map-ray inputs. A different executable must not be treated
// as having the same union layout.
constexpr unsigned char kInitSweep[]={0x0F,0x10,0x83,0x80,0x0B,0x00,0x00,0x0F,0x11,0x83,0xB0,0x0B,0x00,0x00};
constexpr unsigned char kCommitSweep[]={0x80,0xBF,0xC4,0x0B,0x00,0x00,0x00,0x74,0x0E,0x0F,0x10,0x87,0x80,0x0B,0x00,0x00,0x0F,0x11,0x87,0xB0,0x0B,0x00,0x00};
constexpr unsigned char kCollectSweep[]={0x4C,0x8D,0x87,0xB0,0x0B,0x00,0x00};
constexpr unsigned char kCastSweep[]={0x48,0x8D,0x97,0xB0,0x0B,0x00,0x00,0x48,0x8B,0xCF,0xE8,0x0C,0x0E,0x00,0x00};
constexpr std::size_t kCoreDeadFlags=0xAF4,kCoreHitRadius=0x784,kCoreBurstRadius=0x788,kCoreBlastRadius=0xA20;
constexpr std::size_t kBodies=0x38,kBodyCount=0x40,kMotions=0x178,kBodySize=0xB0,kMotionSize=0x80;
constexpr std::size_t kBodyPos=0x30,kBodyId=0x50,kBodyFlags=0x54,kBodyFlags2=0x58,kBodyAabbi=0x5A,kBodyAabb=0x60,
                      kBodyMotion=0x80,kMotionVel=0x60;
constexpr std::size_t kBoundsMin=0x4F0,kBoundsMax=0x500,kSolverInfo=0x540,kHolderSpan=0x580;
constexpr std::uint32_t kMostBodies=1u<<20;
// 0xDAF740's first 0x18 bytes: mov [rsp+8],rbx / push rdi / sub rsp,40h / movaps xmm0,[rdx] / lea rdi,[rcx-18h] /
// mov rcx,[rcx+868h]; 0xE84BD0's first 0x18: the saves and pushes before its frame.
const unsigned char kShiftWorldSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x40,0x0F,0x28,0x02,0x48,0x8D,0x79,0xE8,
                                      0x48,0x8B,0x89,0x68,0x08,0x00,0x00};
const unsigned char kShiftBodySig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x48,0x89,0x7C,0x24,0x18,0x55,0x41,
                                     0x54,0x41,0x55,0x41,0x56,0x41,0x57};
const unsigned char kRebuildBodySig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x55,0x48,0x8D,0xAC,0x24,0x60,0xF8,0xFF,0xFF};
// The scene side (debug_spawn.cpp, frame_rate_objects.cpp, view.cpp, map.cpp, bigworld.cpp).
constexpr unsigned kCast=0x12DA7AA,kSceneObjectType=0x2006450,kGameObjectType=0x2006400,kVehicleType=0x2006480;
using CastFn=void*(*)(void*,std::int32_t,void*,void*,std::int32_t);
constexpr std::size_t kUpdateList=0x448,kUpdateCount=0x458;
constexpr std::uint64_t kMostObjects=1u<<16;
constexpr std::size_t kCameras=0x4D8,kCameraStride=0x188,kCamEye=0x250,kCamEasedEye=0x630,kCamEasedLook=0x640;
constexpr int kCameraCount=4;
constexpr unsigned kGhostCameraVtbl=0x1768C10;
constexpr std::size_t kMoveArea=0x20B2998,kMoveMin=0x10,kMoveMax=0x20;
constexpr unsigned kSetMoveBox=0x5AA5C0;
// hknp's dynamic AABB shape (made by 0xDA0690): its vtable, its box (min, max: 8 floats), what writes it and tells its bodies.
constexpr std::size_t kBodyShape=0x78,kBodyShift=0x40,kShapeBox=0x40;
constexpr unsigned kBoxShapeVtbl=0x18B78C0,kSetShapeBox=0xDA08E0;
const unsigned char kSetShapeBoxSig[]={0x0F,0x10,0x49,0x50,0x4C,0x8B,0xC2,0x48,0x8B,0xD1,0x41,0x0F,0x10,0x10,0x41,0x0F,0xC2,0x48,0x10,0x00};
const unsigned char kSetMoveBoxSig[]={0x48,0x83,0xEC,0x18,0x0F,0x10,0x12,0x0F,0x28,0xDA,0x0F,0xC6,0xD2,0xFF};
// The run's scene.
const char kTankRow[]="VEHICLE403_TANK_MISSION";
constexpr float kTankAhead=20.0f,kTankFound=15.0f,kTankBody=6.0f;
constexpr ULONGLONG kSettleMs=5000,kFindMs=30000,kSceneMs=60000;

// The request the export queued (any thread), taken by the tick.
SRWLOCK requestLock=SRWLOCK_INIT;
Request queued;
std::atomic<bool> pending{false},creepPending{false};   // creepPending: `probe swshift creep`

enum class Phase : std::uint8_t { kIdle,kScene,kFind,kSettle,kShift,kWait };
struct Run {
    Phase phase=Phase::kIdle;
    Request req;
    ULONGLONG since=0;            // GameMs the phase began
    float place[3]{};
    std::vector<const void*> before;   // GameObjects listed before the tank was placed
    unsigned char* tank=nullptr;
    int mode=0,k=0;
    Tag taken=Tag::kCount;
    unsigned ticks=0;             // ticks since the shift
    ULONGLONG shiftAt=0;
    float firstPre[3]{};
    bool haveFirst=false;
    float preHeight=NAN;          // the tank's height over the ground at this mode's first pre
};
Run run;

bool PrintsOk() noexcept {
    static int state=0;
    if(state)return state==1;
    state=Matches(0x231ED7,kInitSweep,sizeof kInitSweep) && Matches(0x235E64,kCommitSweep,sizeof kCommitSweep) &&
          Matches(0x234B7E,kCollectSweep,sizeof kCollectSweep) && Matches(0x234BA5,kCastSweep,sizeof kCastSweep) &&
          Matches(kShiftWorld,kShiftWorldSig,sizeof kShiftWorldSig) && Matches(kShiftWorldBody,kShiftBodySig,sizeof kShiftBodySig) &&
          Matches(kRebuildBody,kRebuildBodySig,sizeof kRebuildBodySig) && Matches(kSetMoveBox,kSetMoveBoxSig,sizeof kSetMoveBoxSig) &&
          Matches(kSetShapeBox,kSetShapeBoxSig,sizeof kSetShapeBoxSig) &&
          Readable(image+kWriteVtbl+kShiftSlot*8,8) &&
          At<const void*>(image,kWriteVtbl+kShiftSlot*8)==image+kShiftWorld &&
          At<const void*>(image,kWriteVtbl+kRebuildSlot*8)==image+kRebuildBody &&
          At<const void*>(image,kWriteVtbl+kSetPositionSlot*8)==image+kSetBodyPosition ? 1 : 2;
    if(state==2)Log("SWSHIFT refused: EDF.dll's shiftWorld / RebuildBody / move area / projectile code is not what this was written for");
    return state==1;
}

// World i's holder, null when it is not a live hknpWorld (its two interfaces' vtables).
unsigned char* Holder(int i) noexcept {
    const auto g=At<unsigned char*>(image,kHavokGlobal);
    if(!g || !Readable(g+kHolders[i],8))return nullptr;
    unsigned char* const h=At<unsigned char*>(g,kHolders[i]);
    if(!h || !Readable(h,kHolderSpan))return nullptr;
    return At<const void*>(h,kWriteIface)==image+kWriteVtbl && At<const void*>(h,kWorldIface)==image+kWorldVtbl ? h : nullptr;
}

// A live body of `h` by index, or null.
const unsigned char* BodyAt(const unsigned char* h,std::uint32_t i) noexcept {
    const auto bodies=At<const unsigned char*>(h,kBodies);
    if(!bodies)return nullptr;
    const unsigned char* const b=bodies+std::size_t{i}*kBodySize;
    if(!(At<std::uint32_t>(b,kBodyFlags)&3u) || (At<std::uint32_t>(b,kBodyId)&0xFFFFFFu)!=i)return nullptr;
    return b;
}
std::uint32_t BodyCount(const unsigned char* h) noexcept {
    const std::uint32_t n=At<std::uint32_t>(h,kBodyCount);
    const auto bodies=At<const unsigned char*>(h,kBodies);
    return n<=kMostBodies && bodies && Readable(bodies,std::size_t{n}*kBodySize) ? n : 0u;
}

struct Bounds { float lo[4],hi[4]; };
Bounds BoundsOf(const unsigned char* h) noexcept {
    Bounds b{};
    if(h){std::memcpy(b.lo,h+kBoundsMin,16);std::memcpy(b.hi,h+kBoundsMax,16);}
    return b;
}

// A body whose shape is a box in world coordinates (swshift::ShiftWorldBox): the shape, or null.
unsigned char* WorldBoxOf(const unsigned char* body) noexcept {
    unsigned char* const shape=At<unsigned char*>(body,kBodyShape);
    return shape && Readable(shape,kShapeBox+32,true) && At<const void*>(shape,0)==image+kBoxShapeVtbl ? shape : nullptr;
}

// Bodies out of the world (their expanded AABB not overlapping the bounds: swshift::Inside), the first of them, the bodies
// with +0x58 bit 0x10 (an AABB rewritten for the broadphase: not judged) and the OR of every live body's +0x58.
struct Oob { unsigned out=0,f10=0,live=0; std::uint16_t flagsOr=0; int first=-1; std::uint32_t firstFlags=0; bool firstBox=false; float firstLo[3]{},firstHi[3]{}; };
Oob OobOf(const unsigned char* h) noexcept {
    Oob o;
    if(!h)return o;
    __try {
        const float* const boundLo=reinterpret_cast<const float*>(h+kBoundsMin);
        const float* const boundHi=reinterpret_cast<const float*>(h+kBoundsMax);
        const std::uint32_t n=BodyCount(h);
        for(std::uint32_t i=0;i<n;++i) {
            const unsigned char* const b=BodyAt(h,i);
            if(!b)continue;
            ++o.live;
            const std::uint16_t f=At<std::uint16_t>(b,kBodyFlags2);
            o.flagsOr=static_cast<std::uint16_t>(o.flagsOr|f);
            if(f&swshift::kAabbRewritten)++o.f10;
            float lo[3],hi[3];
            swshift::AabbOf(reinterpret_cast<const float*>(b+kBodyAabb),lo,hi);
            if(swshift::Empty(lo,hi) || swshift::Inside(lo,hi,boundLo,boundHi))continue;
            if(!o.out++) {
                o.first=static_cast<int>(i);
                o.firstFlags=At<std::uint32_t>(b,kBodyFlags);
                o.firstBox=WorldBoxOf(b)!=nullptr;
                std::memcpy(o.firstLo,lo,sizeof lo);
                std::memcpy(o.firstHi,hi,sizeof hi);
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) { o.out=~0u; }
    return o;
}

// The moving body nearest `at` within kTankBody (the tank's own), or null.
const unsigned char* NearestMoving(const unsigned char* h,const float* at) noexcept {
    const unsigned char* best=nullptr;
    float bestD=kTankBody*kTankBody;
    __try {
        const std::uint32_t n=BodyCount(h);
        for(std::uint32_t i=0;i<n;++i) {
            const unsigned char* const b=BodyAt(h,i);
            if(!b || (At<std::uint32_t>(b,kBodyFlags)&1u))continue;
            const float* p=reinterpret_cast<const float*>(b+kBodyPos);
            const float dx=p[0]-at[0],dy=p[1]-at[1],dz=p[2]-at[2],d=dx*dx+dy*dy+dz*dz;
            if(d<bestD){bestD=d;best=b;}
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    return best;
}

// The update list's GameObjects (the vehicle cast when `vehicles`), each once.
template<class F> bool ForEachGameObject(bool vehicles,F&& f) noexcept {
    const auto sys=static_cast<const unsigned char*>(scene::ObjectManager());
    if(!sys || !Readable(sys+kUpdateList,0x18))return false;
    const auto list=At<unsigned char* const*>(sys,kUpdateList);
    const auto count=At<std::uint64_t>(sys,kUpdateCount);
    if(!count || count>kMostObjects || !list || !Readable(list,static_cast<std::size_t>(count)*8))return false;
    bool complete=true;
    for(std::uint64_t i=0;i<count;++i) {
        unsigned char* const o=list[i];
        if(!o)continue;
        if(!Readable(o,kPosition+12,true)){complete=false;continue;}
        if(At<unsigned char>(o,scene::kObjFlags)&scene::kObjDeleted)continue;
        void* cast=nullptr;
        __try { cast=reinterpret_cast<CastFn>(image+kCast)(o,0,image+kSceneObjectType,image+(vehicles?kVehicleType:kGameObjectType),0); }
        __except(EXCEPTION_EXECUTE_HANDLER) { cast=nullptr;complete=false; }
        f(o,cast==o);
    }
    return complete;
}

bool VehicleLive(const unsigned char* tank) noexcept {
    bool live=false;
    if(tank)ForEachGameObject(true,[&](unsigned char* o,bool is) noexcept { if(is && o==tank)live=true; });
    return live;
}
bool TankLive() noexcept { return VehicleLive(run.tank); }

// Height of `p` over the fixed world under it (MapFixedRay: past moving bodies); NAN with no ground.
float HeightOver(const float* p) noexcept {
    if(!MapRayReady())return NAN;
    const float a[3]={p[0],p[1]+30.0f,p[2]},b[3]={p[0],p[1]-3000.0f,p[2]};
    float hit[3];
    return MapFixedRay(a,b,hit)>=0.0f ? p[1]-hit[1] : NAN;
}

unsigned char* Camera(int i) noexcept {
    const auto g=At<unsigned char*>(image,kHavokGlobal);
    if(!g || !Readable(g+kCameras+static_cast<std::size_t>(kCameraCount)*kCameraStride,8))return nullptr;
    unsigned char* const cam=At<unsigned char*>(g,kCameras+static_cast<std::size_t>(i)*kCameraStride);
    return cam && Readable(cam,kCamEasedLook+16,true) ? cam : nullptr;
}

// --- the log ---
struct Line {
    char text[3072];
    std::size_t used=0;
    void Add(const char* format,...) noexcept {
        if(used>=sizeof text-1)return;
        va_list args;
        va_start(args,format);
        const int n=std::vsnprintf(text+used,sizeof text-used,format,args);
        va_end(args);
        if(n>0)used+=static_cast<std::size_t>(n)<sizeof text-used ? static_cast<std::size_t>(n) : sizeof text-used-1;
    }
    void Vec(const char* name,const float* v) noexcept { Add(" %s=(%.3f,%.3f,%.3f)",name,v[0],v[1],v[2]); }
    void Height(const char* name,float h) noexcept { if(std::isfinite(h))Add(" %s=%.3f",name,h); else Add(" %s=none",name); }
};

void AddPoint(Line& l,const char* name,const float* p) noexcept {
    char key[24];
    l.Vec(name,p);
    std::snprintf(key,sizeof key,"%s_h",name);
    l.Height(key,HeightOver(p));
}

void AddWorlds(Line& l) noexcept {
    for(int w=0;w<2;++w) {
        const unsigned char* const h=Holder(w);
        if(!h){l.Add(" w%d=none",w);continue;}
        const Bounds b=BoundsOf(h);
        const Oob o=OobOf(h);
        l.Add(" w%dmin=(%.1f,%.1f,%.1f) w%dmax=(%.1f,%.1f,%.1f) w%dlive=%u w%dout=%u w%df10=%u w%dor=0x%04X",w,b.lo[0],b.lo[1],b.lo[2],w,
              b.hi[0],b.hi[1],b.hi[2],w,o.live,w,o.out,w,o.f10,w,static_cast<unsigned>(o.flagsOr));
        if(o.first>=0)
            l.Add(" w%dfirstout=%d:(%.1f,%.1f,%.1f..%.1f,%.1f,%.1f) w%dfirstflags=0x%X w%dfirstbox=%d",w,o.first,o.firstLo[0],o.firstLo[1],o.firstLo[2],o.firstHi[0],
                  o.firstHi[1],o.firstHi[2],w,static_cast<unsigned>(o.firstFlags),w,o.firstBox ? 1 : 0);
    }
    if(const unsigned char* h=Holder(0)) {
        l.Add(" isu=");
        for(std::size_t i=0;i<0x40;++i)l.Add("%02X",h[kSolverInfo+i]);
    }
}

void Sample(Tag tag) noexcept {
    const Mode mode=run.req.modes[run.mode];
    Line l;
    l.Add("SWSHIFT tag=%s mode=%c k=%d d=%.0f",swshift::TagName(tag),swshift::ModeLetter(mode),run.k,run.req.d);
    float tank[3]{};
    std::memcpy(tank,run.tank+kPosition,12);
    AddPoint(l,"tank",tank);
    const unsigned char* const h=Holder(0);
    const unsigned char* const body=h ? NearestMoving(h,tank) : nullptr;
    if(body && h) {
        const std::uint32_t motion=At<std::uint32_t>(body,kBodyMotion);
        const auto motions=At<const unsigned char*>(h,kMotions);
        const float vy=motions && motion<kMostBodies && Readable(motions+std::size_t{motion}*kMotionSize+kMotionVel,16)
                       ? At<float>(motions,std::size_t{motion}*kMotionSize+kMotionVel+4) : NAN;
        float lo[3],hi[3];
        swshift::AabbOf(reinterpret_cast<const float*>(body+kBodyAabb),lo,hi);
        l.Add(" vy=%.4f bflags=0x%04X aabbi=(%u,%u,%u) aabb=(%.2f,%.2f,%.2f..%.2f,%.2f,%.2f)",vy,
              static_cast<unsigned>(At<std::uint16_t>(body,kBodyFlags2)),static_cast<unsigned>(At<std::uint16_t>(body,kBodyAabbi)),
              static_cast<unsigned>(At<std::uint16_t>(body,kBodyAabbi+2)),static_cast<unsigned>(At<std::uint16_t>(body,kBodyAabbi+4)),
              lo[0],lo[1],lo[2],hi[0],hi[1],hi[2]);
    } else l.Add(" vy=none bflags=none");
    if(unsigned char* const human=PlayerHuman()) {
        float p[3];
        std::memcpy(p,human+kPosition,12);
        AddPoint(l,"player",p);
    } else l.Add(" player=none");
    if(const unsigned char* cam=Camera(0)) {
        float p[3];
        std::memcpy(p,cam+kCamEye,12);
        AddPoint(l,"cam",p);
    } else l.Add(" cam=none");
    AddWorlds(l);
    Log("%s",l.text);
    run.taken=tag;
}

// --- the shift ---
// A real, still-flying damaging projectile. Its age is in native
// simulation steps (ammo_ballistics.cpp). Only the explicit offline
// observation requests this evidence. Do not extend the round's life.
constexpr std::size_t kBulletCore=0x140,kRoundDamage=0x780,kRoundTeam=0xA00,kRoundLife=0xA08,kRoundAge=0xAF8;
bool ReadFlying(const unsigned char* core,ShiftRound& out) noexcept {
    if(reinterpret_cast<std::uintptr_t>(core)<kBulletCore)return false;
    const auto* object=core-kBulletCore;
    if(!Readable(object,kBulletCore+kCorePos+0x20) || (object[scene::kObjFlags]&(scene::kObjDeleted|0x10u)) ||
       (At<std::uint32_t>(core,kCoreDeadFlags)&1u))return false;
    const int age=At<int>(core,kRoundAge),life=At<int>(core,kRoundLife);
    const double damage=At<float>(core,kRoundDamage);
    if(age<0 || age>=life || !(damage>0. && std::isfinite(damage)))return false;
    const auto* p=reinterpret_cast<const float*>(core+kCorePos);
    const auto* v=p+4;
    const double speed=std::hypot(double(v[0]),double(v[1]),double(v[2]));
    if(!(speed>1. && std::isfinite(speed) && std::isfinite(p[0]+p[1]+p[2])))return false;
    out={object,age,life,At<int>(core,kRoundTeam),damage,speed,p[0],p[2]};
    out.mode=At<std::uint32_t>(core,kCoreMode);
    if(swshift::SweepMode(out.mode) && Readable(core+kCoreSweep,12)) {
        const auto* old=reinterpret_cast<const float*>(core+kCoreSweep);
        out.sweep=std::hypot(double(p[0])-old[0],double(p[1])-old[1],double(p[2])-old[2]);
    }
    return true;
}
struct Moved { unsigned roots=0,others=0,ghostCams=0,eyeCams=0,rebuilt=0,rounds=0,kept=0,boxes=0; bool area=false; };

// Collect after the pending object writes have been flushed, while
// both worlds are still in the old epoch. The game thread owns this
// list until the next scene step. No allocation or second list walk
// is needed after the first world has moved.
namespace exposure=swshift::exposure;
static_assert(kBulletCore==exposure::kCore && kCoreMode==exposure::kMode && kCoreDeadFlags==exposure::kFlags);
bool ExposureVersion() noexcept {
    static const bool ok=[]() noexcept {
        for(const auto& s:exposure::kSites)if(!Readable(image+s.start,s.stop-s.start))return false;
        return exposure::Version(image);
    }();
    return ok;
}
bool ExposureCandidate(const unsigned char* core) noexcept {
    return exposure::Detached(At<std::uint32_t>(core,kCoreMode),At<std::uint32_t>(core,kCoreDeadFlags));
}
bool ExposureStorage(float* cache) noexcept {
    return cache && !(reinterpret_cast<std::uintptr_t>(cache)&15u) && Readable(cache,exposure::kCacheBytes) &&
           Readable(cache+12,12,true);
}
struct ExposureTargets {
    struct Item {
        WeakRef identity;
        float* cache=nullptr;
        const void* source=nullptr;
        int age=0;
    };
    exposure::Roster roster;
    std::vector<Item> selected;
    unsigned candidates=0;
    void Collect(const std::vector<unsigned char*>& cores) {
        for(const auto* core:cores)candidates+=ExposureCandidate(core);
        if(!candidates || !ExposureVersion())return;
        for(const auto* core:cores) {
            if(reinterpret_cast<std::uintptr_t>(core)<kBulletCore ||
               !Readable(core+exposure::kEmitter,8) || !Readable(core+exposure::kStorage,8))return;
            const auto* object=core-kBulletCore;
            const auto* source=At<const void*>(core,exposure::kEmitter);
            auto* cache=At<float*>(core,exposure::kStorage);
            // Include the attached sources and caches of all OTHER
            // rounds, even if the corresponding round is not moving.
            if(!Readable(object,edf::kSelfCtrl+8))return;
            const bool exact=At<const void*>(object,0)==image+exposure::kTable;
            roster.Register(core,object,source,cache,exact);
            if(!exact || !ExposureCandidate(core) || !ExposureStorage(cache) || At<const void*>(object,edf::kSelf)!=object)
                continue;
            WeakRef identity{ObjRef::Of(object)};
            if(!objref::ExistsHeld(identity))continue;
            selected.push_back({std::move(identity),cache,source,At<int>(core,kRoundAge)});
        }
        roster.Seal();
    }
    void Move(const float* by,ShiftDone* done) const noexcept {
        if(done)done->detached=candidates;
        for(const auto& item:selected) {
            const auto* object=item.identity.Obj();
            if(!objref::ExistsHeld(item.identity) || At<const void*>(object,0)!=image+exposure::kTable ||
               At<const void*>(object,edf::kSelf)!=object)continue;
            const auto* core=object+kBulletCore;
            // All of this is in the same main-thread shift. Require the
            // same owner, age, emitter and storage after Havok's signals.
            if(At<int>(core,kRoundAge)!=item.age || At<const void*>(core,exposure::kEmitter)!=item.source ||
               At<float*>(core,exposure::kStorage)!=item.cache || !ExposureStorage(item.cache))continue;
            const auto result=exposure::Translate(roster,core,At<std::uint32_t>(core,kCoreMode),
                At<std::uint32_t>(core,kCoreDeadFlags),true,item.cache,by);
            if(done) {
                done->detachedMoved+=result==exposure::Result::Moved;
                done->shared+=result==exposure::Result::Shared;
            }
        }
    }
};
struct RoundTargets {
    ExposureTargets beams;
    std::vector<unsigned char*> cores;
    unsigned repeated=0;
    bool Collect() {
        const auto* sys=At<const unsigned char*>(image,kBulletSystem);
        if(!sys)return true;
        if(!Readable(sys+kSystemSentinel,streamworld::kRoundListSize+8-kSystemSentinel))return false;
        const auto count=At<std::uint64_t>(sys,streamworld::kRoundListSize);
        if(!count)return true;
        const auto* stop=At<const unsigned char*>(sys,kSystemSentinel);
        if(!stop || !Readable(stop,16))return false;
        streamworld::RoundWalk walk(count);
        auto* n=At<const unsigned char*>(stop,0);
        for(;n && n!=stop && walk.Next(n);n=At<const unsigned char*>(n,0)) {
            if(!Readable(n,kNodeCore+8))return false;
            auto* core=At<unsigned char*>(n,kNodeCore);
            if(!core || !Readable(core+kCoreMode,kCorePos+12-kCoreMode) || !Readable(core+kCorePos,12,true))return false;
            if(swshift::SweepMode(At<std::uint32_t>(core,kCoreMode)) && !Readable(core+kCoreSweep,12,true))return false;
            cores.push_back(core);
        }
        if(n!=stop || walk.Truncated() || cores.size()!=count)return false;
        swshift::UniqueCores(cores);
        repeated=static_cast<unsigned>(count-cores.size());
        beams.Collect(cores);
        return true;
    }
};
// `withArea`: the move area too (the probe's: its scene comes back). The runtime's stays: it is the box's, not the ground's.
void MoveGameSide(const float* off,Moved& m,bool withArea,const RoundTargets& rounds,
                  ShiftDone* done=nullptr,double half=0.) noexcept {
    ForEachGameObject(false,[&](unsigned char* o,bool isGameObject) noexcept {
        if(!isGameObject){++m.others;return;}
        float* const p=reinterpret_cast<float*>(o+kPosition);
        p[0]+=off[0];p[1]+=off[1];p[2]+=off[2];
        ++m.roots;
    });
    // The lock points' aims: the game makes each anew from its object at that object's update, later this tick. Until then they are
    // read as they stand (streamworld.cpp AddUnits laid a block 8 km off for each move of the origin, 15 ms a time).
    VisitLockPoints([](void* by,const void*,const float* aim) {
        const float* const d=static_cast<const float*>(by);
        float* const q=const_cast<float*>(aim);
        q[0]+=d[0];q[1]+=d[1];q[2]+=d[2];
    },const_cast<float*>(off));
    for(int i=0;i<kCameraCount;++i) {
        unsigned char* const cam=Camera(i);
        if(!cam)continue;
        float* const eye=reinterpret_cast<float*>(cam+kCamEye);
        eye[0]+=off[0];eye[1]+=off[1];eye[2]+=off[2];
        if(At<const void*>(cam,0)==image+kGhostCameraVtbl) {
            for(const std::size_t f:{kCamEasedEye,kCamEasedLook}) {
                float* const q=reinterpret_cast<float*>(cam+f);
                q[0]+=off[0];q[1]+=off[1];q[2]+=off[2];
            }
            ++m.ghostCams;
        } else ++m.eyeCams;
    }
    // Type 0 integrates from +B80 but both sweep calls use +BB0.
    // Types 1 and 2 have their own paths, with the same endpoint copy
    // after the common dispatch. Leave their private data untouched.
    if(done)done->repeated=rounds.repeated;
    for(auto* const core:rounds.cores) {
        auto* const q=reinterpret_cast<float*>(core+kCorePos);
        const auto mode=At<std::uint32_t>(core,kCoreMode);
        auto* const previous=swshift::SweepMode(mode) ? reinterpret_cast<float*>(core+kCoreSweep) : nullptr;
        const double x=q[0],z=q[2];
        const auto change=swshift::MoveRound(q,previous,mode,off);
        ++m.rounds;
        if(!done || std::abs(x)>half || std::abs(z)>half || (At<std::uint32_t>(core,kCoreDeadFlags)&1u))continue;
        ++done->flightChecked;
        ++done->historyModes[mode<3u ? mode : 3u];
        done->historyMoved+=change.history;
        done->flightOutside+=std::abs(q[0])>half || std::abs(q[2])>half;
        done->historyError=(std::max)(done->historyError,change.historyError);
        done->spanError=(std::max)(done->spanError,change.spanError);
        const double drift=(std::max)(change.currentError,change.historyError);
        done->flightError=(std::max)(done->flightError,drift);
        if(done->watched.object && done->watched.object+kBulletCore==core && change.history &&
           std::abs(q[0])<=half && std::abs(q[2])<=half && ReadFlying(core,done->watched))
            done->watchedError=drift;
    }
    rounds.beams.Move(off,done);
    if(!withArea)return;
    const auto p=At<unsigned char*>(image,kMoveArea);
    unsigned char* const area=p ? p-8 : nullptr;
    if(area && Readable(area,kMoveMax+16,true)) {
        const float* lo=reinterpret_cast<const float*>(area+kMoveMin);
        const float* hi=reinterpret_cast<const float*>(area+kMoveMax);
        const float nlo[3]={lo[0]+off[0],lo[1]+off[1],lo[2]+off[2]},nhi[3]={hi[0]+off[0],hi[1]+off[1],hi[2]+off[2]};
        SetMoveBox(area,nlo,nhi);
        m.area=true;
    }
}

unsigned RebuildMoving(unsigned char* h) noexcept {
    unsigned n=0;
    const std::uint32_t count=BodyCount(h);
    const auto rebuild=reinterpret_cast<void(__fastcall*)(void*,std::uint32_t,int)>(image+kRebuildBody);
    for(std::uint32_t i=0;i<count;++i) {
        const unsigned char* const b=BodyAt(h,i);
        if(!b || (At<std::uint32_t>(b,kBodyFlags)&1u))continue;
        rebuild(h+kWriteIface,At<std::uint32_t>(b,kBodyId),0);
        ++n;
    }
    return n;
}

double UsSince(LARGE_INTEGER from) noexcept {
    LARGE_INTEGER now,freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    return static_cast<double>(now.QuadPart-from.QuadPart)*1.0e6/static_cast<double>(freq.QuadPart);
}

// The fixed bodies a shift would carry out of the box (the pool's parked blocks, the base map's sunk pieces: nothing stands on
// them; a live block out there is parked by its owner after this), with where they are now: put back after it. A body outside
// the bounds keeps a stale broadphase entry (docs/re/streamworld-re.md §3.1), so none is ever left there.
struct Kept { std::uint32_t id;double at[4]; };
namespace anchor=streamworld::anchor;
struct Anchors {
    const void* holder=nullptr;
    std::vector<anchor::Fixed> items;
};
struct PlacedField {
    unsigned char* fmex;
    std::vector<anchor::Draw> draws;
};
Anchors anchors[2];
std::vector<PlacedField> placedFields;
namespace point=streamworld::point;
std::atomic<std::uint64_t> pointOrigin{0};
std::atomic<std::uint64_t> tracedOrigin{0};
std::atomic<bool> pointsReady{false};
void* pointStock[2]{};
unsigned __fastcall MissionDistance(const unsigned char* factor) {
    const auto evaluate=reinterpret_cast<unsigned(__fastcall*)(const unsigned char*)>(image+point::kDistanceEntry);
    return point::Distance(pointOrigin.load(std::memory_order_acquire),factor,evaluate);
}
template<unsigned Entry>
bool __fastcall ScriptPoint(const void* list,float* matrix,const void* name) {
    const auto stock=reinterpret_cast<bool(__fastcall*)(const void*,float*,const void*)>(pointStock[Entry]);
    if(!stock(list,matrix,name))return false;
    const auto origin=pointOrigin.load(std::memory_order_acquire);
    auto actor=point::Actor::none;
    if constexpr(Entry==1) {
        if(pointsReady.load(std::memory_order_acquire))actor=point::Caller(image,_ReturnAddress());
    }
    if(origin || actor!=point::Actor::none) {
        auto* mgr=At<const unsigned char*>(image,missionpoint::kMissionMgr);
        if(mgr && matrix && mgr+missionpoint::kPoints==list) {
            const float x=matrix[12],z=matrix[14];
            point::Local(origin,mgr+missionpoint::kPoints,list,matrix);
            if constexpr(Entry==1) {
                if(actor!=point::Actor::none)StreamWorldSeatCreation(matrix,static_cast<unsigned>(actor),origin);
            }
            if(origin && tracedOrigin.load(std::memory_order_relaxed)!=origin &&
               tracedOrigin.exchange(origin,std::memory_order_relaxed)!=origin)
                Log("SWPOINT entry=%u world_x=%.3f world_z=%.3f local_x=%.3f local_z=%.3f",Entry,x,z,matrix[12],matrix[14]);
        }
    }
    return true;
}

// The old KeepInside freezes a body in its old local coordinates. That
// works for a disposable pool slot; on a city map it leaves a second city
// behind, and does not put it back at the original location on the return.
// Record only fixed shapes. New id, shape, or position means a new placement.
// The lists are ordered by the low 24 bits of the Havok id (the slot).
void KeepMission(const unsigned char* h,const streamworld::OriginEpoch& from,const float* off,const Bounds& b,
                 const Anchors& previous,Anchors& next,std::vector<Kept>& out) {
    next.holder=h;
    const auto& old=previous.items;
    std::size_t j=previous.holder==h ? 0 : old.size();
    next.items.reserve(old.size());
    const std::uint32_t n=BodyCount(h);
    for(std::uint32_t i=0;i<n;++i) {
        const unsigned char* const body=BodyAt(h,i);
        if(!body || !(At<std::uint32_t>(body,kBodyFlags)&1u) || WorldBoxOf(body))continue;
        const auto shape=At<const void*>(body,kBodyShape);
        if(!shape)continue;
        const auto id=At<std::uint32_t>(body,kBodyId);
        const float* p=reinterpret_cast<const float*>(body+kBodyPos);
        const float* q=reinterpret_cast<const float*>(body+kBodyShift);
        const double at[]={double(p[0])+q[0],double(p[1])+q[1],double(p[2])+q[2]};
        if(!std::isfinite(at[0]+at[1]+at[2]))continue;
        while(j<old.size() && (old[j].id&0xFFFFFFu)<i)++j;
        auto& rec=next.items.emplace_back();
        if(anchor::Project(rec,j<old.size() ? &old[j] : nullptr,id,shape,at,from,off,b.lo,b.hi))
            out.push_back({id,{rec.local[0],rec.local[1],rec.local[2],0.}});
    }
}

// Same layout checked by streamworld.cpp's Resolve and terrain_destruct.
// Leave the original FMEX transform in mission coordinates for placement
// lookup. Only its own world row, current cull box and Umbra object move.
// +0xF8 may belong to a shared donor or a replacement draw for a crater.
// Never change the geometry pointer or any of the donor's matrices.
constexpr unsigned kPlacedUmbra=0x11B30C0,kPlacedW=0x1765B90;
const unsigned char kPlacedSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x55,0x48,0x8D,0x68,0xA1,0x48,0x81,0xEC,0x90,0x00,0x00,0x00};
constexpr std::size_t kFieldRender=0x10D8,kChunkSize=0x190,kBox=0x10,kRender=0x30,kObb=0xB0,kWorld=0x100;
bool FieldRows(const PlacedField& f,unsigned char*& rows,std::size_t& count) noexcept {
    unsigned char* const fr=f.fmex+kFieldRender;
    if(!Readable(fr,0x20))return false;
    rows=At<unsigned char*>(fr,8);
    count=At<std::size_t>(fr,0x18);
    return rows && count && count<=0x100000 && Readable(rows,count*16);
}
void PreparePlaced() {
    for(auto& f:placedFields) {
        unsigned char* rows=nullptr;
        std::size_t count=0;
        if(FieldRows(f,rows,count))f.draws.resize(count);
    }
}
void RebasePlaced(const streamworld::OriginEpoch& from,const float* by,const Bounds& b) noexcept {
    if(placedFields.empty())return;
    const auto w=reinterpret_cast<const float*>(image+kPlacedW);
    if(!Matches(kPlacedUmbra,kPlacedSig,sizeof kPlacedSig) || !Readable(w,16))return;
    unsigned moved=0,skipped=0;
    for(auto& f:placedFields) {
        unsigned char* rows=nullptr;
        std::size_t count=0;
        if(!FieldRows(f,rows,count) || f.draws.size()!=count){++skipped;continue;}
        for(std::size_t i=0;i<count;++i) {
            auto* chunk=At<unsigned char*>(rows,16*i);
            if(!chunk || !Readable(chunk,kChunkSize,true)){++skipped;continue;}
            const int type=At<int>(chunk,0);
            if(type!=1 && type!=2)continue;
            const float* box=reinterpret_cast<const float*>(chunk+kBox);
            float* matrix=reinterpret_cast<float*>(chunk+kWorld);
            float* obb=reinterpret_cast<float*>(chunk+kObb);
            float dest[16],shape[16];
            if(!anchor::ProjectDraw(f.draws[i],chunk,box,matrix,obb,w,from.x-by[0],from.z-by[2],b.lo,b.hi,dest,shape)) {
                ++skipped;continue;
            }
            std::memcpy(matrix+12,dest+12,3*sizeof(float));
            std::memcpy(obb,shape,sizeof shape);
            if(At<const void*>(chunk,kRender+0x10))
                reinterpret_cast<void(__fastcall*)(void*,const float*)>(image+kPlacedUmbra)(chunk+kRender,obb);
            ++moved;
        }
    }
    Log("SWORIGIN placed fields=%zu moved=%u skipped=%u",placedFields.size(),moved,skipped);
}
void KeepInside(const unsigned char* h,const float* off,const Bounds& b,std::vector<Kept>& out) {
    constexpr float kRoom=2048.0f;
    const std::uint32_t n=BodyCount(h);
    for(std::uint32_t i=0;i<n;++i) {
        const unsigned char* const body=BodyAt(h,i);
        if(!body || !(At<std::uint32_t>(body,kBodyFlags)&1u) || WorldBoxOf(body))continue;
        const float* const p=reinterpret_cast<const float*>(body+kBodyPos);
        const float x=p[0]+off[0],z=p[2]+off[2];
        if(x>=b.lo[0]+kRoom && x<=b.hi[0]-kRoom && z>=b.lo[2]+kRoom && z<=b.hi[2]-kRoom)continue;
        out.push_back(Kept{At<std::uint32_t>(body,kBodyId),{p[0],p[1],p[2],0.0}});
    }
}
void PutBack(unsigned char* h,const std::vector<Kept>& kept) noexcept {
    const auto set=reinterpret_cast<void(__fastcall*)(void*,std::uint32_t,const double*,int)>(image+kSetBodyPosition);
    const auto rebuild=reinterpret_cast<void(__fastcall*)(void*,std::uint32_t,int)>(image+kRebuildBody);
    for(const Kept& k:kept) {
        alignas(32) double at[4];
        std::memcpy(at,k.at,sizeof at);
        set(h+kWriteIface,k.id,at,0);
        rebuild(h+kWriteIface,k.id,0);
    }
}

// The bodies whose shape is a box in world coordinates, with where they are now: after shiftWorld the body goes back there and
// its box is moved instead (swshift::ShiftWorldBox).
struct WorldBox { std::uint32_t id;unsigned char* shape;double at[4];float box[8]; };
void FindWorldBoxes(const unsigned char* h,std::vector<WorldBox>& out) {
    const std::uint32_t n=BodyCount(h);
    for(std::uint32_t i=0;i<n;++i) {
        const unsigned char* const body=BodyAt(h,i);
        unsigned char* const shape=body ? WorldBoxOf(body) : nullptr;
        if(!shape)continue;
        const float* const p=reinterpret_cast<const float*>(body+kBodyPos);
        const float* const q=reinterpret_cast<const float*>(body+kBodyShift);
        WorldBox b{At<std::uint32_t>(body,kBodyId),shape,{double{p[0]}+q[0],double{p[1]}+q[1],double{p[2]}+q[2],0.0},{}};
        std::memcpy(b.box,shape+kShapeBox,sizeof b.box);
        out.push_back(b);
    }
}
void MoveWorldBoxes(unsigned char* h,const float* off,const std::vector<WorldBox>& boxes) noexcept {
    const auto set=reinterpret_cast<void(__fastcall*)(void*,std::uint32_t,const double*,int)>(image+kSetBodyPosition);
    const auto setBox=reinterpret_cast<void(__fastcall*)(void*,const float*)>(image+kSetShapeBox);
    for(const WorldBox& b:boxes) {
        alignas(32) double at[4];
        std::memcpy(at,b.at,sizeof at);
        set(h+kWriteIface,b.id,at,0);
        alignas(16) float box[8];
        if(swshift::ShiftWorldBox(b.box,off,box))setBox(b.shape,box);
    }
}

bool ShiftPrepared(const std::vector<WorldBox>* boxes,const RoundTargets& rounds) noexcept;
bool Shift(const std::vector<WorldBox>* boxes) noexcept {
    RoundTargets rounds;
    try {if(!rounds.Collect())return false;}
    catch(...){return false;}
    return ShiftPrepared(boxes,rounds);
}
// One shift of both worlds and the game side; false (logged) when a world is not there.
bool ShiftPrepared(const std::vector<WorldBox>* boxes,const RoundTargets& rounds) noexcept {
    const Mode mode=run.req.modes[run.mode];
    unsigned char* holders[2]={Holder(0),Holder(1)};
    if(!holders[0]){Log("SWSHIFT stop: world 0 is not a live hknpWorld");return false;}
    alignas(16) float off[4];
    swshift::Offset(run.req.d,run.k,off);
    Bounds before[2]{},after[2]{},final_[2]{};
    for(int w=0;w<2;++w)if(holders[w])before[w]=BoundsOf(holders[w]);
    Moved m;
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    double usHavok=0.0,usGame=0.0,usRebuild=0.0;
    __try {
        const auto shift=reinterpret_cast<void(__fastcall*)(void*,const float*)>(image+kShiftWorld);
        for(int w=0;w<2;++w)if(holders[w])shift(holders[w]+kWriteIface,off);
        usHavok=UsSince(t0);
        for(int w=0;w<2;++w) {
            if(!holders[w])continue;
            after[w]=BoundsOf(holders[w]);
            if(swshift::RestoresBounds(mode)) {
                std::memcpy(holders[w]+kBoundsMin,before[w].lo,16);
                std::memcpy(holders[w]+kBoundsMax,before[w].hi,16);
            }
            final_[w]=BoundsOf(holders[w]);
            MoveWorldBoxes(holders[w],off,boxes[w]);
            m.boxes+=static_cast<unsigned>(boxes[w].size());
        }
        LARGE_INTEGER t1;
        QueryPerformanceCounter(&t1);
        MoveGameSide(off,m,true,rounds);
        usGame=UsSince(t1);
        if(swshift::RebuildsCaches(mode)) {
            LARGE_INTEGER t2;
            QueryPerformanceCounter(&t2);
            for(unsigned char* h:holders)if(h)m.rebuilt+=RebuildMoving(h);
            usRebuild=UsSince(t2);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("SWSHIFT stop: the shift faulted (mode %c k=%d)",swshift::ModeLetter(mode),run.k);
        return false;
    }
    const double us=UsSince(t0);
    Line l;
    l.Add("SWSHIFT tag=shift mode=%c k=%d d=%.0f off=(%.1f,%.1f,%.1f) us=%.0f us_havok=%.0f us_game=%.0f us_rebuild=%.0f",
          swshift::ModeLetter(mode),run.k,run.req.d,off[0],off[1],off[2],us,usHavok,usGame,usRebuild);
    for(int w=0;w<2;++w) {
        if(!holders[w]){l.Add(" w%d=none",w);continue;}
        l.Add(" w%dbefore=(%.1f,%.1f,%.1f..%.1f,%.1f,%.1f) w%dafter=(%.1f,%.1f,%.1f..%.1f,%.1f,%.1f) w%dfinal=(%.1f,%.1f,%.1f..%.1f,%.1f,%.1f)",
              w,before[w].lo[0],before[w].lo[1],before[w].lo[2],before[w].hi[0],before[w].hi[1],before[w].hi[2],
              w,after[w].lo[0],after[w].lo[1],after[w].lo[2],after[w].hi[0],after[w].hi[1],after[w].hi[2],
              w,final_[w].lo[0],final_[w].lo[1],final_[w].lo[2],final_[w].hi[0],final_[w].hi[1],final_[w].hi[2]);
    }
    l.Add(" rounds=%u roots=%u others=%u ghostcams=%u eyecams=%u movearea=%d rebuilt=%u boxes=%u",m.rounds,m.roots,m.others,m.ghostCams,m.eyeCams,m.area?1:0,m.rebuilt,m.boxes);
    Log("%s",l.text);
    return true;
}

void LogSkipped() noexcept {
    Log("SWSHIFT skip mission points: the isolated probe does not change the room origin");
    Log("SWSHIFT skip original FMEX draw matrices and Umbra boxes: evaluated separately on extended missions");
    Log("SWSHIFT skip sounds playing, particles, fog / shadow centres: no field found (L)");
    Log("SWSHIFT skip navmesh: not movable (H); camera +0x3B0 interpolation block: M, unconfirmed");
    Log("SWSHIFT skip children of listed objects: not on the update list, they follow their parent's matrix");
}

void Stop(const char* why) noexcept {
    if(why)Log("SWSHIFT stop: %s",why);
    run=Run{};
}

// The phases (game thread).
void Begin() noexcept {
    AcquireSRWLockExclusive(&requestLock);
    run=Run{};
    run.req=queued;
    pending.store(false,std::memory_order_release);
    ReleaseSRWLockExclusive(&requestLock);
    run.phase=Phase::kScene;
    run.since=GameMs();
    Log("SWSHIFT start: %d mode(s), d=%.0f m, n=%d, wait %d ms",run.req.modeCount,run.req.d,run.req.n,run.req.waitMs);
}

int TankRow() noexcept {
    for(int i=0;i<debugspawn::kEntryCount;++i)
        if(std::strcmp(debugspawn::kEntries[i].id,kTankRow)==0)return i;
    return -1;
}

void PlaceStep() noexcept {
    if(InSession()){Stop("a session is on (the probe runs alone)");return;}
    unsigned char* const human=PlayerHuman();
    if(!RangePlaceOn() || !human || !MapRayReady()) {
        if(GameMs()-run.since>kSceneMs)Stop("no test range mission with a player and map rays within 60 s");
        return;
    }
    if(!PrintsOk()){Stop(nullptr);return;}
    if(!Holder(0)){Stop("world 0 is not a live hknpWorld");return;}
    const int row=TankRow();
    if(row<0){Stop("the tank row is not in the catalog");return;}
    float p[3];
    std::memcpy(p,human+kPosition,12);
    const float a[3]={p[0]+kTankAhead,p[1]+50.0f,p[2]},b[3]={p[0]+kTankAhead,p[1]-200.0f,p[2]};
    float hit[3];
    if(MapFixedRay(a,b,hit)<0.0f) {   // a block laid this tick is hit from the next physics step on
        if(GameMs()-run.since>kSceneMs)Stop("no ground 20 m beside the player within 60 s");
        return;
    }
    std::memcpy(run.place,hit,12);
    run.before.clear();
    ForEachGameObject(false,[&](unsigned char* o,bool is) noexcept { if(is)run.before.push_back(o); });
    wchar_t note[96]{};
    const int status=PlaceRow(row,hit,note,96);
    if(status!=kDebugSpawnDone && status!=kDebugSpawnLoading){Stop("the tank could not be placed (see DEBUGSPAWN)");return;}
    LogSkipped();
    run.phase=Phase::kFind;
    run.since=GameMs();
}

// The vehicle nearest `place` that was not there before the tank was put in; null when none is within kTankFound.
unsigned char* NewTank(const std::vector<const void*>& before,const float* place,float& bestD) noexcept {
    unsigned char* best=nullptr;
    bestD=kTankFound*kTankFound;
    ForEachGameObject(true,[&](unsigned char* o,bool is) noexcept {
        if(!is)return;
        for(const void* known:before)if(known==o)return;
        const float* p=reinterpret_cast<const float*>(o+kPosition);
        const float dx=p[0]-place[0],dz=p[2]-place[2],d=dx*dx+dz*dz;
        if(d<bestD){bestD=d;best=o;}
    });
    return best;
}

void FindStep() noexcept {
    float bestD=0.0f;
    unsigned char* const best=NewTank(run.before,run.place,bestD);
    if(!best) {
        if(GameMs()-run.since>kFindMs)Stop("the tank did not appear within 30 s");
        return;
    }
    run.tank=best;
    run.phase=Phase::kSettle;
    run.since=GameMs();
    Log("SWSHIFT tank found %.1f m from where it was placed",std::sqrt(bestD));
}

void ShiftStep() noexcept {
    if(!run.haveFirst){std::memcpy(run.firstPre,run.tank+kPosition,12);run.haveFirst=true;}
    if(run.k==0)run.preHeight=HeightOver(reinterpret_cast<const float*>(run.tank+kPosition));
    Sample(Tag::kPre);
    FlushObjectUpdates();   // the boxes as the last update left them
    std::vector<WorldBox> boxes[2];
    try { for(int w=0;w<2;++w)if(unsigned char* const h=Holder(w))FindWorldBoxes(h,boxes[w]); }
    catch(...) { Stop("no memory");return; }
    if(!Shift(boxes)){Stop(nullptr);return;}
    Sample(Tag::kPost0);
    run.phase=Phase::kWait;
    run.ticks=0;
    run.shiftAt=GameMs();
}

void WaitStep() noexcept {
    ++run.ticks;
    const Tag due=swshift::DueAfter(run.taken,run.ticks,static_cast<unsigned>(GameMs()-run.shiftAt),static_cast<unsigned>(run.req.waitMs));
    if(due==Tag::kCount)return;
    Sample(due);
    if(due!=Tag::kPost600)return;
    if(++run.k<run.req.n){run.phase=Phase::kShift;return;}
    const Mode mode=run.req.modes[run.mode];
    Log("SWSHIFT mode done mode=%c n=%d",swshift::ModeLetter(mode),run.req.n);
    run.k=0;
    if(++run.mode<run.req.modeCount){run.phase=Phase::kShift;return;}
    Log("SWSHIFT done");
    Stop(nullptr);
}
}  // namespace

// Whose the first body outside the box is: the object nearest its box's middle, by its vtable, and how far off it is.
static void SayOutside(const Oob& o) noexcept {
    if(!o.out || o.first<0)return;
    float mid[3];
    for(int k=0;k<3;++k)mid[k]=0.5f*(o.firstLo[k]+o.firstHi[k]);
    const unsigned char* best=nullptr;
    float bestD=INFINITY;
    ForEachGameObject(false,[&](unsigned char* g,bool is) noexcept {
        if(!is)return;
        const float* const p=reinterpret_cast<const float*>(g+kPosition);
        const float d=std::hypot(p[0]-mid[0],p[1]-mid[1],p[2]-mid[2]);
        if(d<bestD){bestD=d;best=g;}
    });
    Log("SWORIGIN outside: %u bodies, the first %d flags=0x%X box=(%.1f,%.1f,%.1f..%.1f,%.1f,%.1f) nearest object=0x%llX %.1f m off",o.out,o.first,
        o.firstFlags,o.firstLo[0],o.firstLo[1],o.firstLo[2],o.firstHi[0],o.firstHi[1],o.firstHi[2],
        best ? static_cast<unsigned long long>(At<std::uintptr_t>(best,0)-reinterpret_cast<std::uintptr_t>(image)) : 0ull,bestD);
}

bool StreamWorldShiftReady() noexcept { return StreamWorldMissionPointsReady() && PrintsOk() && Holder(0)!=nullptr; }

bool StreamWorldMissionPointsReady() noexcept { return pointsReady.load(std::memory_order_acquire); }
bool InstallStreamWorldMissionPoints() noexcept {
    if(StreamWorldMissionPointsReady())return true;
    void* hooks[]={reinterpret_cast<void*>(&ScriptPoint<0>),reinterpret_cast<void*>(&ScriptPoint<1>)};
    void** const distance=reinterpret_cast<void**>(image+point::kDistanceTable)+2;
    if(!Matches(point::kDistanceEntry,point::kDistanceHead,sizeof point::kDistanceHead) ||
       *distance!=image+point::kDistanceEntry) {
        Log("SWORIGIN distance factor differs, keeping native mission origin");
        return false;
    }
    for(unsigned i=0;i<2;++i)if(!Matches(point::kEntry[i],point::kHead[i],sizeof point::kHead[i])) {
        Log("SWORIGIN script point signatures differ, keeping native mission origin");
        return false;
    }
    for(unsigned i=0;i<2;++i)
        if(!edf::DetourEntry(image+point::kEntry[i],point::kHead[i],point::kCopy,hooks[i],&pointStock[i])) {
            Log("SWORIGIN script point hook %u unavailable, keeping native mission origin",i);
            return false;
        }
    if(!edf::PatchVtableSlot(distance,image+point::kDistanceEntry,reinterpret_cast<void*>(&MissionDistance))) {
        Log("SWORIGIN distance factor unavailable, keeping native mission origin");
        return false;
    }
    pointsReady.store(true,std::memory_order_release);
    Log("SWORIGIN script point transforms ready");
    return true;
}

void StreamWorldTrackPlaced(unsigned char* fmex,bool attached) noexcept {
    if(!fmex)return;
    const auto it=std::find_if(placedFields.begin(),placedFields.end(),[fmex](const auto& f){return f.fmex==fmex;});
    if(!attached) {
        if(it!=placedFields.end())placedFields.erase(it);
        return;
    }
    if(it!=placedFields.end())return;
    try {placedFields.push_back({fmex,{}});}
    catch(...) {Log("SWORIGIN placed registration out of memory");}
}
void StreamWorldClearPlaced() noexcept {
    pointOrigin.store(0,std::memory_order_release);
    tracedOrigin.store(0,std::memory_order_relaxed);
    placedFields.clear();
    for(auto& world:anchors)world={};
}

// 0xE8484B..0xE848AE adds a shift to each body's high and residual
// floats in double, then splits the result at +0x30/+0x40. For extended
// shifts compare the actual result, before restoring any parked shapes.
// Match the complete native generation, including on the second world.
struct ShiftSample {std::uint32_t id;double expected[3];};
void ReadShiftSamples(const unsigned char* world,const float* delta,std::vector<ShiftSample>& samples) {
    const auto count=BodyCount(world);
    for(std::uint32_t i=0;i<count;++i) {
        const auto* b=BodyAt(world,i);
        if(!b || !b[0x88] || (At<std::uint32_t>(b,kBodyFlags)&1u))continue;
        ShiftSample sample{At<std::uint32_t>(b,kBodyId),{}};
        for(int a=0;a<3;++a)sample.expected[a]=double(At<float>(b,kBodyPos+4*a))+At<float>(b,kBodyShift+4*a)+delta[a];
        samples.push_back(sample);
    }
}
void CheckShiftSamples(const unsigned char* world,const std::vector<ShiftSample>& samples,ShiftDone& done) noexcept {
    for(const auto& sample:samples) {
        const auto* b=BodyAt(world,sample.id&0xFFFFFFu);
        if(!b || !b[0x88] || At<std::uint32_t>(b,kBodyId)!=sample.id){++done.lost;continue;}
        ++done.measured;
        for(int a=0;a<3;++a) {
            const double hi=At<float>(b,kBodyPos+4*a),lo=At<float>(b,kBodyShift+4*a),expected=sample.expected[a];
            if(!std::isfinite(hi+lo+expected)){++done.lost;break;}
            done.nativeError=(std::max)(done.nativeError,std::fabs(hi+lo-expected));
            done.projectedError=(std::max)(done.projectedError,std::fabs(hi-expected));
        }
    }
}

// 0x108260 resolves property 0 through the wrapper returned by
// 0x11AD2E0 (0x8001). Its global entry assumes world 0. Use the same
// read-only property slot on the actual world, rechecking the full id
// and wrapper holder. No object pointers survive the observation.
using MotionLink=swshift::MotionLink;
constexpr std::size_t kPropertySlot=29,kBodyProperty=0xDAB360,kWrapperId=0xF0,kWrapperOwner=0x100,kOwnerWorld=0x58;
constexpr unsigned char kPropertyHead[]={0x48,0x89,0x5C,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x8B,0xDA,0x66,0x44,0x89,0x44,0x24,0x40};
using Property=const unsigned char*(__fastcall*)(const unsigned char*,std::uint32_t,std::uint16_t,std::size_t);
static MotionLink ObserveLink(const unsigned char* world,const unsigned char* body,std::uint32_t id,
                              const std::vector<std::uintptr_t>& roots,bool attached=true,const void** matched=nullptr,
                              std::uintptr_t* ownerTag=nullptr) noexcept {
    __try {
        const auto read=reinterpret_cast<Property>(image+kBodyProperty);
        const auto* slot=read(world+kWorldIface,id,0x8001,8);
        if(!slot)return MotionLink::NoWrapper;
        if(!Readable(slot,8))return MotionLink::Unknown;
        const auto* wrapper=At<const unsigned char*>(slot,0);
        if(!wrapper)return MotionLink::NoWrapper;
        if(!Readable(wrapper,kWrapperOwner+8))return MotionLink::Stale;
        const auto* owner=At<const unsigned char*>(wrapper,kWrapperOwner);
        if(!owner || !Readable(owner+kOwnerWorld,8))return MotionLink::Stale;
        const auto* property=read(world+kWorldIface,id,0,8);
        if(property && !Readable(property,8))return MotionLink::Unknown;
        const void* object=property ? At<const void*>(property,0) : nullptr;
        const bool listed=object && std::binary_search(roots.begin(),roots.end(),reinterpret_cast<std::uintptr_t>(object));
        if((body[0x88]!=0)!=attached || !(At<std::uint32_t>(body,kBodyFlags)&3u))return MotionLink::Stale;
        const auto state=swshift::BodyLink(world,id,At<const void*>(owner,kOwnerWorld),At<std::uint32_t>(wrapper,kWrapperId),
                                           At<std::uint32_t>(body,kBodyId),object,listed);
        if(matched && state==MotionLink::Listed)*matched=object;
        if(ownerTag && (state==MotionLink::Listed || state==MotionLink::Unlisted))
            *ownerTag=reinterpret_cast<std::uintptr_t>(object);
        return state;
    } __except(EXCEPTION_EXECUTE_HANDLER){return MotionLink::Unknown;}
}

// Motion property ids are local to one native world. A fresh sorted
// scene root roster is also used to identify fixed sub-shapes of a
// live GameObject. Do not keep unowned map placements as combatants.
static bool MotionRoots(std::vector<std::uintptr_t>& roots) {
    const auto* system=static_cast<const unsigned char*>(scene::ObjectManager());
    const auto count=system && Readable(system+kUpdateCount,8) ? At<std::uint64_t>(system,kUpdateCount) : 0;
    if(!count || count>kMostObjects)return false;
    roots.reserve(static_cast<std::size_t>(count));
    bool complete=true;
    const bool valid=ForEachGameObject(false,[&](unsigned char* o,bool gameObject) noexcept {
        if(!gameObject)return;
        if(roots.size()<roots.capacity())roots.push_back(reinterpret_cast<std::uintptr_t>(o));
        else complete=false;
    });
    std::sort(roots.begin(),roots.end());
    return complete && valid && !roots.empty() && Matches(kBodyProperty,kPropertyHead,sizeof kPropertyHead) &&
        Readable(image+kWorldVtbl+kPropertySlot*8,8) &&
        At<const void*>(image,kWorldVtbl+kPropertySlot*8)==image+kBodyProperty;
}

#include "streamworld_shift_dormant.inc"
#include "streamworld_shift_standby.inc"
#include "streamworld_shift_island.inc"

// Diagnostic only. Count the active bodies independently of the scene
// object count. Knowing that a shape has no listed parent does not make
// it debris, nor should a sleeping fragment automatically pin a sector.
static void ObserveMotions(islandaudit::Pending& handover,unsigned char* const* holders,const float* by,
                           const streamworld::OriginEpoch& dest) noexcept {
    const auto epoch=dest.epoch;
    LARGE_INTEGER start;QueryPerformanceCounter(&start);
    try {
        std::vector<std::uintptr_t> roots;
        const bool property=MotionRoots(roots);
        islandaudit::Observe(handover,holders,by,dest,roots,property);
        for(int w=0;w<2;++w) {
            const auto* world=holders[w];
            if(!world)continue;
            const auto bounds=BoundsOf(world);
            const auto n=BodyCount(world);
            unsigned moving=0,tagged=0,boxes=0,empty=0,bad=0,oldOut=0,exits=0,tight=0,live=0;
            unsigned links[static_cast<unsigned>(MotionLink::Count)]{};
            double closest=INFINITY,loose=INFINITY,boxRoom=INFINITY,residual=0.;
            std::uint32_t nearest=streamworld::kNoBodyId;
            for(std::uint32_t i=0;i<n;++i) {
                const auto* b=BodyAt(world,i);
                if(!b || !b[0x88] || (At<std::uint32_t>(b,kBodyFlags)&1u))continue;
                const auto id=At<std::uint32_t>(b,kBodyId);
                ++moving;
                tagged+=id!=i;
                live+=(At<std::uint32_t>(b,kBodyFlags)&8u)!=0;
                const auto link=property ? ObserveLink(world,b,id,roots) : MotionLink::Unknown;
                ++links[static_cast<unsigned>(link)];
                if(WorldBoxOf(b)){++boxes;continue;}
                if(!At<const void*>(b,kBodyShape)){++empty;continue;}
                swshift::Coverage result;
                if(!swshift::MotionCoverage(reinterpret_cast<const float*>(b+kBodyPos),
                        reinterpret_cast<const float*>(b+kBodyShift),reinterpret_cast<const float*>(b+kBodyAabb),
                        by,bounds.lo,bounds.hi,result)){++bad;continue;}
                if(!result.before){++oldOut;continue;}
                exits+=!result.after;
                tight+=result.room<streamworld::kContactMargin;
                if(result.room<closest){closest=result.room;nearest=id;}
                if(link!=MotionLink::Listed)loose=(std::min)(loose,result.room);
                boxRoom=(std::min)(boxRoom,result.boxRoom);
                residual=(std::max)(residual,result.residual);
            }
            const auto amount=[&](MotionLink link){return links[static_cast<unsigned>(link)];};
            Log("SWMOTION epoch=%u world=%d slots=%u roots=%zu moving=%u tagged=%u flag8=%u listed=%u unlisted=%u "
                "no_owner=%u no_wrapper=%u stale=%u unknown=%u boxes=%u empty=%u bad=%u old_out=%u exits=%u tight=%u "
                "nearest=%u room=%.4f loose_room=%.4f box_room=%.4f residual_mm=%.6f elapsed_us=%.0f",
                epoch,w,n,roots.size(),moving,tagged,live,amount(MotionLink::Listed),amount(MotionLink::Unlisted),
                amount(MotionLink::NoOwner),amount(MotionLink::NoWrapper),amount(MotionLink::Stale),amount(MotionLink::Unknown),
                boxes,empty,bad,oldOut,exits,tight,nearest,closest,loose,boxRoom,residual*1000.,UsSince(start));
        }
    } catch(...) {Log("SWMOTION epoch=%u incomplete allocation",epoch);}
}

// `keepBox`: the worlds' boxes stay round the new origin (the runtime's); false: they go with everything, the move area too (the
// probe's, on a map whose box is no wider than its ground).
static bool MoveEverything(const float* off,ShiftDone* done,bool keepBox,const streamworld::OriginEpoch* from=nullptr,
                           const streamworld::OriginEpoch* destination=nullptr) noexcept {
    unsigned char* const holders[2]={Holder(0),Holder(1)};
    if(!PrintsOk() || !holders[0])return false;
    alignas(16) const float by[4]={off[0],off[1],off[2],0.0f};
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    FlushObjectUpdates();
    islandaudit::Pending handover;
    if(done && done->observeMotions && destination)ObserveMotions(handover,holders,by,*destination);
    Bounds bounds[2]{};
    std::vector<Kept> kept[2];
    std::vector<ShiftSample> samples[2];
    std::vector<dormant::Sample> inactive[2];
    std::vector<WorldBox> boxes[2];
    Anchors next[2];
    RoundTargets rounds;
    try {
        if(!rounds.Collect())return false;
        for(int w=0;w<2;++w)if(holders[w]) {
            bounds[w]=BoundsOf(holders[w]);
            if(done && destination && (done->observeJourney || destination->battleBlocks>bigworld::kBattleInner))
                ReadShiftSamples(holders[w],by,samples[w]);
            if(from)KeepMission(holders[w],*from,by,bounds[w],anchors[w],next[w],kept[w]);
            else if(keepBox)KeepInside(holders[w],by,bounds[w],kept[w]);
            FindWorldBoxes(holders[w],boxes[w]);
        }
        if(from)PreparePlaced();
    } catch(...) { return false; }   // no memory: nothing moved yet
    standby::Transaction reserved;
    if(keepBox && destination && done)reserved.Begin(holders[0],by,bounds[0],done->observeJourney);
    if(done && done->observeJourney && destination) {
        try {
            for(int w=0;w<2;++w)if(holders[w])
                dormant::Before(holders[w],w,by,destination->epoch,inactive[w]);
        } catch(...) {
            inactive[0].clear();inactive[1].clear();
            Log("SWDORM incomplete observation epoch=%u",destination->epoch);
        }
    }
    handover.Prepare(by,rounds);
    const auto shift=reinterpret_cast<void(__fastcall*)(void*,const float*)>(image+kShiftWorld);
    Moved m;
    for(int w=0;w<2;++w) {
        if(!holders[w])continue;
        shift(holders[w]+kWriteIface,by);
        if(done && !samples[w].empty())CheckShiftSamples(holders[w],samples[w],*done);
        if(keepBox) {
            std::memcpy(holders[w]+kBoundsMin,bounds[w].lo,16);   // the box stays round the new origin
            std::memcpy(holders[w]+kBoundsMax,bounds[w].hi,16);
        }
        PutBack(holders[w],kept[w]);
        m.kept+=static_cast<unsigned>(kept[w].size());
        MoveWorldBoxes(holders[w],by,boxes[w]);
        if(destination && !inactive[w].empty())dormant::After(holders[w],w,by,destination->epoch,inactive[w]);
        if(w==0 && reserved.requested && destination)reserved.End(holders[w],by,destination->epoch);
        m.boxes+=static_cast<unsigned>(boxes[w].size());
    }
    if(from) {
        for(int w=0;w<2;++w)anchors[w]=std::move(next[w]);
        RebasePlaced(*from,by,bounds[0]);
    }
    // Even a wholly geographic map spawns later waves from RMPA.
    // Publish the destination once, independently of FMEX anchoring.
    // Never subtract a delta from an already shifted script pose.
    if(destination)pointOrigin.store(point::Origin(destination->x,destination->z),std::memory_order_release);
    MoveGameSide(by,m,!keepBox,rounds,done,bounds[0].hi[0]);
    TellOriginShifted(by);
    handover.Publish(by,rounds);
    if(done) {
        done->us=UsSince(t0);done->objects=m.roots;done->rounds=m.rounds;done->kept=m.kept;done->boxes=m.boxes;
        const Oob o=OobOf(holders[0]);
        done->out=o.out;
        if(destination && (done->observeJourney || destination->battleBlocks>bigworld::kBattleInner))
            done->otherOut=OobOf(holders[1]).out;
        SayOutside(o);
    }
    return true;
}

bool StreamWorldMoveLocal(const float* off,ShiftDone* done,const streamworld::OriginEpoch& destination,
                          const streamworld::OriginEpoch* nativeFrom) noexcept {
    return StreamWorldMissionPointsReady() && streamworld::ValidOrigin(destination) &&
           MoveEverything(off,done,true,nativeFrom,&destination);
}

// --- the creeping tank probe (creep_probe_logic.h, docs/re/streamworld-re.md §14.9) ---
// The car's own fields (0x673A40; docs/re/streamworld-re.md §14.9): its body's wrapper (+0xF0 the body's id, +0x100 -> +0x58 its world), the
// wheels (0xE0 each, +0x80 whether the cast met ground), the grounded share, the gear, the spin its step left, the stick, and slot
// 0x210: a turret under way keeps it from being put to rest.
namespace {
constexpr std::size_t kCarBody=0x1698,kWrapperId=0xF0,kWrapperWorld=0x100,kWrapperHolder=0x58,kCarWheels=0x1720,kCarWheelCount=0x1730,kWheelSize=0xE0,
                      kWheelHit=0x80,kCarTraction=0x182C,kCarGear=0x1B24,kCarLin=0x1BC0,kCarSpin=0x1BD0,kCarStick=0x1BE0,kCarTurretSlot=0x210;
// Its hinges (0x669630, 0x5EC9C0): the constraints 0x70 apart, two a seat, yaw then pitch; +0 the constraint data's kind, +8 the data, two
// limited axes at +0x10 / +0x20 (+4 the motor's type, +8 the motor, +0x10 the angle measured), +0x30 whether it is off its target. The
// target: a speed motor's +0x30 is 60 x what is left, a place motor's stands in the data.
constexpr std::size_t kCarHinges=0x1880,kCarHingeCount=0x1890,kHingeSize=0x70,kHingeConstraint=0x20,kHingeAxes=0x10,kHingeMoving=0x30,
                      kAxisRate=0xC;
using TurretFn=bool(__fastcall*)(void*);
TurretFn nextTurret=nullptr;             // the tank's own slot 0x210 once the probe is on it
void* const* turretOn=nullptr;           // the vtable that is on
constexpr unsigned kSetLinVel=0x11B18F0;
constexpr std::uint32_t kBodyActive=8u;
constexpr int kCreepTanks=2;
const char* const kCreepName[kCreepTanks]={"level","slope"};
enum class CreepPhase : std::uint8_t { kIdle,kScene,kFind,kSettle,kMeasure };
struct CreepRun {
    CreepPhase phase=CreepPhase::kIdle;
    ULONGLONG since=0;
    int tank=0,condition=0;       // tank: the one being put in
    bool streamed=false;
    float place[kCreepTanks][3]{};
    creep::Spot spot[kCreepTanks];
    bool have[kCreepTanks]{};     // a spot of its kind found
    std::vector<const void*> before;
    unsigned char* tanks[kCreepTanks]{};
    creep::Sum sum[kCreepTanks];
};
CreepRun creepRun;

void CreepStop(const char* why) noexcept {
    if(why)Log("SWCREEP stop: %s",why);
    creep::off.store(0,std::memory_order_relaxed);
    creepRun=CreepRun{};
}

// The nearest level spot and the nearest sloping one round the player, 16 m from each other and from the player at least.
void CreepSpots(const float* p) noexcept {
    const auto ground=[](float x,float y,float z) noexcept {
        const float a[3]={x,y+400.0f,z},b[3]={x,y-400.0f,z};
        float hit[3];
        return MapFixedRay(a,b,hit)>=0.0f ? hit[1] : NAN;
    };
    float best[kCreepTanks]={INFINITY,INFINITY};
    const auto look=[&](float x,float z) noexcept {
        const float d=std::hypot(x-p[0],z-p[2]);
        if(d<16.0f || d>=std::fmax(best[0],best[1]))return;
        const float y=ground(x,p[1],z);
        const creep::Spot s=creep::SpotOf(y,ground(x+creep::kArm,p[1],z),ground(x-creep::kArm,p[1],z),ground(x,p[1],z+creep::kArm),ground(x,p[1],z-creep::kArm));
        const int k=creep::Level(s) ? 0 : creep::Slope(s) ? 1 : -1;
        if(k<0 || d>=best[k])return;
        const int o=1-k;
        if(creepRun.have[o] && std::hypot(x-creepRun.place[o][0],z-creepRun.place[o][2])<16.0f)return;
        best[k]=d;creepRun.have[k]=true;creepRun.spot[k]=s;
        creepRun.place[k][0]=x;creepRun.place[k][1]=y;creepRun.place[k][2]=z;
    };
    for(int i=-20;i<=20;++i)for(int j=-20;j<=20;++j)look(p[0]+static_cast<float>(i)*4.0f,p[2]+static_cast<float>(j)*4.0f);
    for(int i=-30;i<=30;++i)for(int j=-30;j<=30;++j)look(p[0]+static_cast<float>(i)*30.0f,p[2]+static_cast<float>(j)*30.0f);
}

// The turret's say in the car's test for rest, for the probe's own tanks alone: "still" while a condition asks (creep::kRest).
bool __fastcall TurretHook(void* car) noexcept {
    if(creep::Off(creep::kRest))for(const unsigned char* t:creepRun.tanks)if(t==car)return false;
    return nextTurret(car);
}
bool CreepHook(const unsigned char* tank) noexcept {
    void** const table=At<void**>(tank,0);
    if(turretOn)return turretOn==table;
    void* next=nullptr;
    if(!edf::ChainVtableSlot(table+kCarTurretSlot/sizeof(void*),reinterpret_cast<void*>(&TurretHook),&next))return false;
    nextTurret=reinterpret_cast<TurretFn>(next);turretOn=table;
    return true;
}

int CreepHinges(unsigned char* tank,creep::Hinge* out,bool say,const char* name) noexcept {
    const auto* const list=At<const unsigned char*>(tank,kCarHinges);
    const std::uint64_t n=At<std::uint64_t>(tank,kCarHingeCount);
    if(!list || n>64 || !Readable(list,static_cast<std::size_t>(n)*kHingeSize))return 0;
    const int count=static_cast<int>((std::min)(n,std::uint64_t{creep::kHinges}));
    for(int i=0;i<count;++i) {
        creep::Hinge& h=out[i];
        h=creep::Hinge{};
        const auto* const c=At<const unsigned char*>(list,static_cast<std::size_t>(i)*kHingeSize+kHingeConstraint);
        if(!c || !Readable(c,kHingeMoving+1))continue;
        h.moving=c[kHingeMoving]!=0;
        const std::size_t seat=static_cast<std::size_t>(i)/2;
        if(seat<At<std::uint64_t>(tank,kSeatCount))h.rate=At<float>(edf::SeatAt(tank,static_cast<unsigned>(seat)),kSeatAim+kAimAxes+static_cast<std::size_t>(i%2)*kAxisStride+kAxisRate);
        const unsigned char* motor=nullptr;
        for(std::size_t k=0;k<2;++k) {
            const auto* const a=At<const unsigned char*>(c,kHingeAxes+k*0x10);
            if(!a || !Readable(a,0x14))continue;
            const int type=At<std::int32_t>(a,4);
            if(type!=1 && type!=2)continue;
            h.type=type;h.measured=At<float>(a,0x10);motor=At<const unsigned char*>(a,8);
            if(type==1 && motor && Readable(motor,0x34)){h.off=At<float>(motor,0x30)/60.0f;h.target=h.measured+h.off;}
            if(type==2) {
                const int kind=At<std::int32_t>(c,0);
                const auto* const data=At<const unsigned char*>(c,8);
                const std::size_t at=kind==2 ? 0xE0 : kind==1 ? 0xD0 : 0;
                if(at && data && Readable(data,at+4)){h.target=At<float>(data,at);h.off=std::remainder(h.target-h.measured,6.2831853f);}
            }
            break;
        }
        if(say) {
            float m[12]{};
            if(motor && Readable(motor+0x10,sizeof(m)))std::memcpy(m,motor+0x10,sizeof(m));
            Log("SWCREEP motor tank=%s hinge=%d type=%d kind=%d target=%.5f measured=%.5f motor+0x10=(%g %g %g %g | %g %g %g %g | %g %g %g %g)",name,i,h.type,
                At<std::int32_t>(c,0),h.target,h.measured,m[0],m[1],m[2],m[3],m[4],m[5],m[6],m[7],m[8],m[9],m[10],m[11]);
        }
    }
    return count;
}

void CreepPut() noexcept {
    const int k=creepRun.tank;
    creepRun.before.clear();
    ForEachGameObject(false,[](unsigned char* o,bool is) noexcept { if(is)creepRun.before.push_back(o); });
    wchar_t note[96]{};
    const int status=PlaceRow(TankRow(),creepRun.place[k],note,96);
    if(status!=kDebugSpawnDone && status!=kDebugSpawnLoading){CreepStop("a tank could not be placed (see DEBUGSPAWN)");return;}
    creepRun.phase=CreepPhase::kFind;creepRun.since=GameMs();
}

// The tank's hull in world 0, or null; `wrapper`: what the game's own calls on it take.
const unsigned char* CreepBody(const unsigned char* tank,void** wrapper) noexcept {
    *wrapper=nullptr;
    const unsigned char* const h=Holder(0);
    unsigned char* const w=At<unsigned char*>(tank,kCarBody);
    if(!h || !w || !Readable(w,kWrapperWorld+8))return nullptr;
    const auto* const of=At<const unsigned char*>(w,kWrapperWorld);
    if(!of || !Readable(of,kWrapperHolder+8) || At<const unsigned char*>(of,kWrapperHolder)!=h)return nullptr;
    const std::uint32_t i=At<std::uint32_t>(w,kWrapperId)&0xFFFFFFu;
    if(i>=BodyCount(h))return nullptr;
    *wrapper=w;
    return BodyAt(h,i);
}

void PoseOf(const unsigned char* body,double* pos,float* yaw) noexcept {
    for(std::size_t i=0;i<3;++i)pos[i]=double{At<float>(body,kBodyPos+4*i)}+At<float>(body,kBodyShift+4*i);
    *yaw=std::atan2(At<float>(body,0x20),At<float>(body,0x28));
}

bool CreepRead(unsigned char* tank,creep::Tick& t) noexcept {
    __try {
        void* wrapper=nullptr;
        const unsigned char* const body=CreepBody(tank,&wrapper);
        if(!body)return false;
        PoseOf(body,t.pos,&t.yaw);
        std::memcpy(t.lin,reinterpret_cast<const float*(__fastcall*)(void*)>(image+0x11B1300)(wrapper),12);
        alignas(16) float ang[4]{};
        std::memcpy(t.ang,reinterpret_cast<const float*(__fastcall*)(void*,float*)>(image+0x11B1060)(wrapper,ang),12);
        std::memcpy(t.set,tank+kCarSpin,12);std::memcpy(t.setLin,tank+kCarLin,12);
        t.awake=(At<std::uint32_t>(body,kBodyFlags)&kBodyActive)!=0;
        t.turret=nextTurret(tank);   // the game's own answer, whatever the car was told
        t.hinges=CreepHinges(tank,t.hinge,false,"");
        for(std::size_t i=0;i<3;++i)t.input=t.input || At<float>(tank,kCarStick+4*i)!=0.0f;
        const auto* const wheels=At<const unsigned char*>(tank,kCarWheels);
        const std::uint64_t n=At<std::uint64_t>(tank,kCarWheelCount);
        if(wheels && n<64 && Readable(wheels,static_cast<std::size_t>(n)*kWheelSize))
            for(std::size_t i=0;i<n;++i)t.wheels+=wheels[i*kWheelSize+kWheelHit]!=0;
        t.gear=At<std::int32_t>(tank,kCarGear);t.traction=At<float>(tank,kCarTraction);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void CreepNudge(unsigned char* tank) noexcept {
    __try {
        void* wrapper=nullptr;
        if(!CreepBody(tank,&wrapper))return;
        alignas(16) const float up[4]={0.0f,creep::kNudge,0.0f,0.0f};
        reinterpret_cast<std::uintptr_t(__fastcall*)(void*,const float*)>(image+kSetLinVel)(wrapper,up);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

// The worlds moved so that the tanks stand `to` m along x and z from where they were put, `from` m now.
bool CreepMove(double from,double to) noexcept {
    if(creepRun.streamed)return StreamWorldProbeOrigin(from-to,from-to,true);
    const float d=static_cast<float>(to-from);
    const float by[4]={d,0.0f,d,0.0f};
    ShiftDone done;
    if(!MoveEverything(by,&done,false))return false;
    Log("SWCREEP moved off=(%.0f,0,%.0f) objects=%u boxes=%u out=%u us=%.0f",d,d,done.objects,done.boxes,done.out,done.us);
    return true;
}

void CreepBegin() noexcept {
    const creep::Condition& c=creep::kConditions[creepRun.condition];
    const double was=creep::AwayBefore(creepRun.condition);
    if(c.away!=was && !CreepMove(was,c.away)){CreepStop("the worlds could not be moved");return;}
    creep::off.store(c.off,std::memory_order_relaxed);
    for(unsigned char* t:creepRun.tanks)if(t)CreepNudge(t);
    creepRun.phase=CreepPhase::kSettle;creepRun.since=GameMs();
}

void CreepScene() noexcept {
    if(InSession()){CreepStop("a session is on (the probe runs alone)");return;}
    unsigned char* const human=PlayerHuman();
    const bool waiting=StreamWorldStreams() && !StreamWorldProbeOrigin(0,0,false);
    if(!RangePlaceOn() || !human || !MapRayReady() || waiting) {
        if(GameMs()-creepRun.since>kSceneMs)CreepStop(waiting ? "the streamed ground was not laid within 60 s" : "no test range mission with a player and map rays within 60 s");
        return;
    }
    if(!PrintsOk() || !Holder(0)){CreepStop("world 0 is not a live hknpWorld");return;}
    if(TankRow()<0){CreepStop("the tank row is not in the catalog");return;}
    if(GameMs()-creepRun.since<kSettleMs)return;   // the player on the ground
    creepRun.streamed=StreamWorldStreams();
    float p[3];
    std::memcpy(p,human+kPosition,12);
    CreepSpots(p);
    Log("SWCREEP ground=%s player=(%.1f,%.2f,%.1f)",creepRun.streamed ? "streamed" : "stock",p[0],p[1],p[2]);
    for(int k=0;k<kCreepTanks;++k) {
        if(creepRun.have[k])
            Log("SWCREEP spot=%s at=(%.1f,%.2f,%.1f) slope=%.2f rough=%.3f",kCreepName[k],creepRun.place[k][0],creepRun.place[k][1],creepRun.place[k][2],
                creepRun.spot[k].slope,creepRun.spot[k].rough);
        else Log("SWCREEP spot=%s none",kCreepName[k]);
    }
    creepRun.tank=creepRun.have[0] ? 0 : 1;
    if(!creepRun.have[creepRun.tank]){CreepStop("no spot for a tank round the player");return;}
    CreepPut();
}

void CreepFind() noexcept {
    float d=0.0f;
    unsigned char* const t=NewTank(creepRun.before,creepRun.place[creepRun.tank],d);
    if(!t) {
        if(GameMs()-creepRun.since>kFindMs)CreepStop("a tank did not appear within 30 s");
        return;
    }
    creepRun.tanks[creepRun.tank]=t;
    if(creepRun.tank==0 && creepRun.have[1]){creepRun.tank=1;CreepPut();return;}
    for(int k=0;k<kCreepTanks;++k)if(creepRun.tanks[k]) {
        if(!CreepHook(creepRun.tanks[k])){CreepStop("the tank's turret test (slot 0x210) could not be chained");return;}
        __try { creep::Hinge h[creep::kHinges];CreepHinges(creepRun.tanks[k],h,true,kCreepName[k]); } __except(EXCEPTION_EXECUTE_HANDLER) {}
    }
    CreepBegin();
}

void CreepTrace(int k,const creep::Tick& t) noexcept {
    const auto len=[](const float* v) noexcept { return std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]); };
    Log("SWCREEP trace tank=%s tick=%d x=%.5f y=%.5f z=%.5f yaw=%.6f set_lin=%.5f set_ang=%.5f lin=%.5f ang=%.5f awake=%d turret=%d off=(%.6f %.6f %.6f %.6f)",
        kCreepName[k],creepRun.sum[k].n,t.pos[0],t.pos[1],t.pos[2],t.yaw,len(t.setLin),len(t.set),len(t.lin),len(t.ang),t.awake,t.turret,t.hinge[0].off,
        t.hinge[1].off,t.hinge[2].off,t.hinge[3].off);
}

void CreepRow(int k) noexcept {
    const creep::Condition& c=creep::kConditions[creepRun.condition];
    const creep::Sum& s=creepRun.sum[k];
    if(s.n<2){Log("SWCREEP n=%d cond=%s tank=%s unread",creepRun.condition,c.name,kCreepName[k]);return;}
    const double n=s.n;
    Log("SWCREEP n=%d cond=%s tank=%s off=0x%X away=%.0f ticks=%d ms=%u x=%.4f y=%.4f z=%.4f moved=%.5f rose=%.5f path=%.5f turned=%.4f lin=%.5f ang=%.5f "
        "physics=%.6f step=%.6f awake=%d turret=%d fast=%d spinning=%d blocked=%d input=%d wheels=%d..%d gear=%d traction=%.3f",creepRun.condition,c.name,kCreepName[k],c.off,c.away,s.n,
        creep::kMeasureMs,s.first.pos[0],s.first.pos[1],s.first.pos[2],s.Moved(),s.Rose(),s.path,s.turned*57.295779513,s.lin,s.ang,s.physics/n,
        s.step/(n-1),s.awake,s.turret,s.fast,s.spinning,s.blocked,s.input,s.leastWheels,s.mostWheels,s.gear,s.traction/n);
    for(int i=0;i<creep::kHinges;++i)if(const creep::HingeSum& h=s.hinge[i];h.n)
        Log("SWCREEP hinge cond=%s of=%s hinge=%d type=%d moving=%d/%d off_mean=%.6f off_most=%.6f rate_most=%.6f target=%.5f measured=%.5f",c.name,kCreepName[k],i,
            s.last.hinge[i].type,h.moving,h.n,h.off/h.n,h.most,h.rate,s.last.hinge[i].target,s.last.hinge[i].measured);
}

void CreepTick() noexcept {
    if(creepRun.phase>=CreepPhase::kSettle)
        for(const unsigned char* t:creepRun.tanks)if(t && !VehicleLive(t)){CreepStop("a tank is gone");return;}
    switch(creepRun.phase) {
    case CreepPhase::kScene: CreepScene();break;
    case CreepPhase::kFind: CreepFind();break;
    case CreepPhase::kSettle:
        if(GameMs()-creepRun.since<(creepRun.condition ? creep::kSettleMs : creep::kFirstMs))break;
        for(creep::Sum& s:creepRun.sum)s=creep::Sum{};
        creepRun.phase=CreepPhase::kMeasure;creepRun.since=GameMs();
        break;
    case CreepPhase::kMeasure:
        for(int k=0;k<kCreepTanks;++k) {
            creep::Tick t;
            if(creepRun.tanks[k] && CreepRead(creepRun.tanks[k],t)) {
                if(!creepRun.condition && creepRun.sum[k].n<static_cast<int>(creep::kTraceTicks))CreepTrace(k,t);
                creepRun.sum[k].Add(t);
            }
        }
        if(GameMs()-creepRun.since<creep::kMeasureMs)break;
        for(int k=0;k<kCreepTanks;++k)if(creepRun.tanks[k])CreepRow(k);
        if(++creepRun.condition<creep::kConditionCount){CreepBegin();break;}
        Log("SWCREEP done conditions=%d",creep::kConditionCount);
        CreepStop(nullptr);
        break;
    default: break;
    }
}
}  // namespace

bool StreamWorldReadFlying(const unsigned char* object,ShiftRound& out) noexcept {
    return object && ReadFlying(object+kBulletCore,out);
}

bool StreamWorldFlightBounds(const streamworld::OriginEpoch& now,double half,streamworld::FlightBounds& out,
                            ShiftRound* witness) noexcept {
    const auto* system=At<const unsigned char*>(image,kBulletSystem);
    if(!system || !Readable(system,streamworld::kRoundListSize+8))return false;
    const auto* stop=At<const unsigned char*>(system,kSystemSentinel);
    if(!stop || !Readable(stop,16))return false;
    const auto count=At<std::uint64_t>(system,streamworld::kRoundListSize);
    streamworld::RoundWalk walk(count);
    std::uint64_t visits=0;
    auto* n=At<const unsigned char*>(stop,0);
    for(;n && n!=stop && walk.Next(n);n=At<const unsigned char*>(n,0)) {
        ++visits;
        if(!Readable(n,kNodeCore+8))return false;
        const auto* core=At<const unsigned char*>(n,kNodeCore);
        if(!core || !Readable(core,kCorePos+0x30) || !Readable(core+kCorePos,12,true))return false;
        const auto mode=At<std::uint32_t>(core,kCoreMode);
        if(swshift::SweepMode(mode) && !Readable(core+kCoreSweep,12,true))return false;
        if(At<std::uint32_t>(core,kCoreDeadFlags)&1u)continue;
        const auto* p=reinterpret_cast<const float*>(core+kCorePos);
        // GDI contact size and both runtime explosion radii. Keep the
        // full area that was previously reachable by the native round.
        float reach=std::abs(At<float>(core,kCoreHitRadius));
        for(const auto offset:{kCoreBurstRadius,kCoreBlastRadius}) {
            const float blast=At<float>(core,offset);
            if(std::isfinite(blast) && blast>reach)reach=blast;
        }
        const auto* previous=mode==0u ? reinterpret_cast<const float*>(core+kCoreSweep) : nullptr;
        float tail[3];
        if(mode==1u && ExposureCandidate(core) && ExposureVersion() &&
           reinterpret_cast<std::uintptr_t>(core)>=kBulletCore &&
           Readable(core-kBulletCore,kBulletCore+exposure::kStorage+8) &&
           At<const void*>(core-kBulletCore,0)==image+exposure::kTable) {
            auto* const cache=At<float*>(core,exposure::kStorage);
            if(ExposureStorage(cache) && exposure::Start(cache,tail))previous=tail;
        }
        if(!out.Add(now,half,p,p+4,p+8,reach,previous))return false;
        if(witness && std::abs(p[0])<=half && std::abs(p[2])<=half) {
            ShiftRound current;
            if(ReadFlying(core,current) && current.age<current.life-1 &&
               (!witness->object || current.age<witness->age))*witness=current;
        }
    }
    return n==stop && !walk.Truncated() && visits==count;
}

unsigned StreamWorldEachObject(void* ctx,void(*see)(void*,const float*),bool* complete) noexcept {
    unsigned n=0;
    const bool good=ForEachGameObject(false,[&](unsigned char* o,bool is) noexcept {
        if(is){see(ctx,reinterpret_cast<const float*>(o+kPosition));++n;}
    });
    if(complete)*complete=good;
    return n;
}

bool StreamWorldBodyBounds(const streamworld::OriginEpoch& now,streamworld::limits::Bodies& out) noexcept {
    const double half=HavokHalf();
    if(!streamworld::ValidOrigin(now) ||
       (now.battleBlocks ? half!=bigworld::BattleHalf(now.battleBlocks) :
        (half!=bigworld::kStreamHalf && half!=bigworld::kPlaceHalf)))return false;
    FlushObjectUpdates();
    std::vector<std::uintptr_t> roots;
    try {if(!MotionRoots(roots))return false;}
    catch(...){return false;}
    for(int w=0;w<2;++w) {
        const auto* world=Holder(w);
        if(!world)return false;
        const auto count=BodyCount(world);
        if(count!=At<std::uint32_t>(world,kBodyCount))return false;
        const auto bounds=BoundsOf(world);
        for(const int j:{0,2})if(bounds.lo[j]!=-half || bounds.hi[j]!=half)return false;
        ++out.worlds;
        const auto* base=At<const unsigned char*>(world,kBodies);
        for(std::uint32_t i=0;i<count;++i) {
            const auto* b=base+std::size_t{i}*kBodySize;
            const auto flags=At<std::uint32_t>(b,kBodyFlags);
            if(!(flags&3u) || !b[0x88])continue;
            const auto id=streamworld::ActiveBodyId(i,At<std::uint32_t>(b,kBodyId),flags,true);
            if(id==streamworld::kNoBodyId)return false;
            ++out.added;
            const bool worldBox=WorldBoxOf(b)!=nullptr;
            // Ordinary fixed ground is anchored per held tile, including
            // reserve residents. Compound world boxes move their shape
            // rather than their carrier, so cover their expanded AABB.
            const bool fixed=(flags&1u)!=0;
            if(fixed && !worldBox) {
                const auto link=ObserveLink(world,b,id,roots);
                if(link==MotionLink::Unknown || link==MotionLink::Stale)return false;
                if(link!=MotionLink::Listed)continue;
            }
            float lo[3],hi[3];
            swshift::AabbOf(reinterpret_cast<const float*>(b+kBodyAabb),lo,hi);
            if(!out.Include(now,reinterpret_cast<const float*>(b+kBodyPos),
                            reinterpret_cast<const float*>(b+kBodyShift),lo,hi,worldBox,fixed) ||
               At<std::uint32_t>(b,kBodyId)!=id || !b[0x88])return false;
        }
        if(world!=Holder(w) || base!=At<const unsigned char*>(world,kBodies) ||
           count!=At<std::uint32_t>(world,kBodyCount))return false;
    }
    return out.worlds==2 && out.moving>0 && out.bounds.any;
}

bool StreamWorldCarPose(unsigned char* car,double* local,float* yaw) noexcept {
    __try {
        void* wrapper=nullptr;
        const unsigned char* const body=CreepBody(car,&wrapper);
        if(body)PoseOf(body,local,yaw);
        return body!=nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

namespace {
#include "streamworld_shift_recovery.inc"
}
void StreamWorldShiftTick() noexcept {
    recover::Poll();
    if(run.phase==Phase::kIdle && creepRun.phase==CreepPhase::kIdle && creepPending.load(std::memory_order_acquire)) {
        creepPending.store(false,std::memory_order_release);
        creepRun.phase=CreepPhase::kScene;creepRun.since=GameMs();
        Log("SWCREEP start: %d conditions, %u s",creep::kConditionCount,creep::Milliseconds()/1000u);
    }
    if(creepRun.phase!=CreepPhase::kIdle){CreepTick();return;}
    if(run.phase==Phase::kIdle) {
        if(!pending.load(std::memory_order_acquire))return;
        Begin();
    }
    if(run.phase>=Phase::kSettle && !TankLive()){Stop("the tank is gone");return;}
    switch(run.phase) {
    case Phase::kScene: PlaceStep();break;
    case Phase::kFind: FindStep();break;
    case Phase::kSettle:
        if(GameMs()-run.since>=kSettleMs)run.phase=Phase::kShift;
        break;
    case Phase::kShift: ShiftStep();break;
    case Phase::kWait: WaitStep();break;
    default: break;
    }
}

void ResetStreamWorldShift() noexcept {
    if(recover::watch.active)recover::Finish("scene_ended");
    else recover::Finish(nullptr);
    pointOrigin.store(0,std::memory_order_release);
    tracedOrigin.store(0,std::memory_order_relaxed);
    if(run.phase!=Phase::kIdle)Log("SWSHIFT stop: the mission ended during the run");
    run=Run{};
    CreepStop(creepRun.phase!=CreepPhase::kIdle ? "the mission ended during the run" : nullptr);
}
// DeckPoint calls the existing lookup through a different return site,
// so the original direct caller and this path are mutually exclusive.
extern "C" __declspec(dllexport) void __cdecl EDF6VehicleCrew_EarthFriendPointV1(const void* list,float* pose) noexcept {
    if(!list || !pose || !pointsReady.load(std::memory_order_acquire))return;
    const auto* mgr=At<const unsigned char*>(image,missionpoint::kMissionMgr);
    if(!mgr || mgr+missionpoint::kPoints!=list)return;
    StreamWorldSeatCreation(pose,static_cast<unsigned>(point::Actor::friendUnit),
                            pointOrigin.load(std::memory_order_acquire));
}
}  // namespace crew

// The autopilot's `probe swshift <args>` (tests/autopilot/autopilot.cpp): any thread. False when the arguments do not
// parse (logged); a request already queued is replaced.
extern "C" __declspec(dllexport) bool __cdecl EDF6VehicleCrew_ProbeGunnersOffV1() { return creep::Off(creep::kAutoTurret); }   // aimlink.h kGunnersOff

extern "C" __declspec(dllexport) bool __cdecl EDF6VehicleCrew_StreamWorldShiftV1(const char* args) {
    if(args && !std::strcmp(args,"recovery")) {
        crew::recover::requested.store(true,std::memory_order_release);
        crew::Log("SWRECOVER requested read_only=1");
        return true;
    }
    if(args && !std::strcmp(args,"creep")) {   // the creeping tank probe
        crew::creepPending.store(true,std::memory_order_release);
        crew::Log("SWCREEP request queued");
        return true;
    }
    swshift::Request r;
    const char* why="";
    if(!swshift::ParseRequest(args,r,&why)) {
        crew::Log("SWSHIFT request refused: %s (\"%s\")",why,args ? args : "");
        return false;
    }
    AcquireSRWLockExclusive(&crew::requestLock);
    crew::queued=r;
    crew::pending.store(true,std::memory_order_release);
    ReleaseSRWLockExclusive(&crew::requestLock);
    crew::Log("SWSHIFT request queued: %s",args);
    return true;
}
