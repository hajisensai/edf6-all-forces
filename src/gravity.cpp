// The plugin's gravity operations (gravity.h; docs/re/gravity-re.md, static RE 2026-10-20). How each kind of thing is moved:
//  - a live insect / spider / bee / berserker / nephila: its cling controller (CharacterControl_Cling, obj+0xE00 / +0x1160 /
//    +0xDE0): Launch 0x6DAA10(ctrl, v, frames) sets its ballistic velocity and keeps it off the ground for `frames` steps,
//    the game's own blast knock-back (GiantAnt slot 47 0x40AA60 passes 2). A bee in flight (mode +0x00 set) skips that
//    velocity: its controller's body (+0x10) is given the velocity instead (L: its flight code may fight it).
//  - a live humanoid / monster / human / other walker: its walk controller (CharacterControl_Walk, obj+0xB40 / +0x1120 /
//    +0x680, the walkers' own): the velocity into +0x30 and Detach 0x11B9880 (+0x91 = 0, +0xD0 = 1: off the ground, the
//    velocity kept), the game's own jump (HumanBase 0x5669A8).
//  - a corpse (the same object, +0x2E8 set), a vehicle, an event animation object: its ragdoll's bodies, all at once
//    (Ragdoll SetLinearVelocityAll 0x6ECF20, under the world's lock); its place and speed read off one of them.
//  - anything else the physics simulates (a container, a map object, a debris piece): the rigid body the ray hit,
//    SetLinearVelocity 0x11B18F0, when its motion type (0x11B14A0) is dynamic (a static body shares motion 0: never).
// Its mass: a body's or a ragdoll's own (0x11B13D0, the bodies' sum; a CarBase's veh+0x1710), a human's with its weapons
// (soldier_mass.h SoldierKg); the other characters' estimates (gravity_logic.h FamilyKg). Setting a velocity wakes a sleeping body (docs/re/gravity-re.md §2.2).
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "gravity.h"
#include "origin_shift.h"
#include "body506.h"   // GameStep
#include "memory.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <immintrin.h>
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "bay_rounds.h"
#include "plugin_body.h"
#include "patches.h"
#include "heli.h"
#include "soldier_mass.h"
#include "edf/world_tables.h"
#include "edf/host.h"

namespace crew::gravity {
namespace {
using ::gravmath::Family;
constexpr std::size_t kHavokGlobal=0x20B2958;   // g; the world wrapper W = g+0x10, the hknp world *(g+0x68)
constexpr unsigned kGetBody=0x11AD2E0,kBodyObject=0x108260,kMotionType=0x11B14A0,kMass=0x11B13D0,kGetVel=0x11B1300,
                   kSetVel=0x11B18F0,kSetAngVel=0x11B1760,kGetPos=0x11B15B0,kClingLaunch=0x6DAA10,kWalkDetach=0x11B9880,
                   kWalkAddShove=0x11B8D90,kRagdollSetVel=0x6ECF20,kRagdollBody=0x6EA430;
const unsigned char kGetBodySig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xF9,0x8B,0xDA,0x48,0x8B,0x49,0x58,
                                   0x48,0x83,0xC1,0x20,0x48,0x8B,0x01,0xFF,0x50,0x68,0x85,0xC0,0x74};
const unsigned char kBodyObjectSig[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x05,0xED,0xA6,0xFA,0x01,0x8B,0xD1,0x48,0x8D,0x48};
// The body wrappers share their opening; each is told apart by its tail (docs/re/gravity-re.md §2.1).
const unsigned char kMotionTypeSig[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x8B,0x91,0xF0,0x00,0x00,0x00,0x48,0x8B,
                                      0x48,0x58,0x48,0x8B,0x41,0x20,0x48,0x83,0xC1,0x20,0xFF,0x90,0x80,0x00,0x00,0x00,0x8B,0x48,0x54,
                                      0xF6,0xC1,0x01};
const unsigned char kBodyLookup[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x48,0x8B,0xD9,0x48,0x8B,0x48,0x58,
                                   0x48,0x8B,0x41,0x20,0x48,0x83,0xC1,0x20,0x8B,0x93,0xF0,0x00,0x00,0x00,0xFF,0x90,0x80,0x00,0x00,0x00,
                                   0x48,0x8B,0x8B,0x00,0x01,0x00,0x00,0x48,0x8B,0x49,0x58,0x48,0x83,0xC1,0x20,0x48,0x8B,0x11,0x4C,0x8B,
                                   0x82,0xF8,0x00,0x00,0x00,0x8B,0x90,0x80,0x00,0x00,0x00,0x41,0xFF,0xD0};   // GetMass / GetLinearVelocity
const unsigned char kMassTail[]={0x0F,0x57,0xD2,0xF2,0x0F,0x10,0x40,0x40};   // ...then 1 / the inverse mass (motion+0x46)
const unsigned char kGetVelTail[]={0x48,0x83,0xC0,0x60};                     // ...then &motion+0x60
const unsigned char kSetVelSig[]={0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x4C,0x8B,0xC2,0x8B,0x91,0xF0,0x00,0x00,0x00,0x45,0x33,0xC9,0x4C,
                                  0x8B,0x50,0x58,0x49,0x8B,0x42,0x18,0x49,0x8D,0x4A,0x18,0x48,0xFF,0xA0,0xA8,0x00,0x00};  // slot 21 (+0xA8)
const unsigned char kSetAngVelSig[]={0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x4C,0x8B,0xC2,0x8B,0x91,0xF0,0x00,0x00,0x00,0x45,0x33,0xC9,0x4C,
                                     0x8B,0x50,0x58,0x49,0x8B,0x42,0x18,0x49,0x8D,0x4A,0x18,0x48,0xFF,0xA0,0xB0,0x00,0x00}; // slot 22 (+0xB0)
const unsigned char kGetPosSig[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x8B,0x91,0xF0,0x00,0x00,0x00,0x48,0x8B,0x48,
                                  0x58,0x48,0x8B,0x41,0x20,0x48,0x83,0xC1,0x20,0xFF,0x90,0x80,0x00,0x00,0x00,0x48,0x83,0xC0,0x30};
const unsigned char kClingLaunchSig[]={0xC6,0x41,0x70,0x00,0x44,0x89,0x81,0xB8,0x00,0x00,0x00,0x0F,0x10,0x02,0x0F,0x11};
const unsigned char kWalkDetachSig[]={0xC6,0x81,0x91,0x00,0x00,0x00,0x00,0xC6,0x81,0xD0,0x00,0x00,0x00,0x01,0xC3};
const unsigned char kWalkAddShoveSig[]={0x48,0x83,0xEC,0x18,0x0F,0x10,0x49,0x60,0x0F,0x58,0x0A,0xF3,0x0F,0x10,0x41,0x6C};
const unsigned char kRagdollSetVelSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x41,0x56,0x48,
                                         0x83,0xEC,0x20,0x4C,0x8B,0xF1,0x48,0x8B,0xEA,0x48,0x8B,0x89,0xC0,0x00};
const unsigned char kRagdollBodySig[]={0x4C,0x8B,0x41,0x78,0x45,0x33,0xC9,0x48,0x8B,0x81,0x88,0x00,0x00,0x00,0x4C,0x8D};

using GetBodyFn=void*(__fastcall*)(void*,std::uint32_t);
using BodyObjectFn=void*(__fastcall*)(std::uint32_t);
using BodyIntFn=int(__fastcall*)(void*);
using BodyFloatFn=float(__fastcall*)(void*);
using BodyVecFn=const float*(__fastcall*)(void*);
using BodySetFn=void(__fastcall*)(void*,const float*);
using LaunchFn=void(__fastcall*)(void*,const float*,int);
using DetachFn=void(__fastcall*)(void*);
using RagdollSetFn=void(__fastcall*)(void*,const float*);
using RagdollBodyFn=int(__fastcall*)(void*,std::uint32_t);

// The families (MSVC RTTI type descriptors, docs/re/gravity-re.md §1) and their controllers / ragdolls.
constexpr std::uint32_t kTdInsect=0x202A270,kTdHumanoid=0x203B5B0,kTdMonster=0x203E308,kTdHuman=0x2016A98,
                        kTdWalkingEnemy=0x202A678,kTdVehicle=0x2006480;
constexpr unsigned kVtNephila=0x17C84C8,kVtBoss=0x17BEC68,kVtEventAnimation=0x17D4D20;
struct Walker { unsigned vtable; std::size_t walk; };   // the other walk users, by their exact class
constexpr Walker kWalkers[]={{0x17B5370,0x1800},{0x17B6270,0x10F0},{0x17B8898,0xF90},{0x17AFEE0,0xFF0},{0x17A9650,0xAE0}};
// Cling: mode +0x00 (set: its velocity skipped), body +0x10, landed +0x70, ballistic velocity +0x80, sphere radius +0xB0.
constexpr std::size_t kClingMode=0x00,kClingBody=0x10,kClingCentre=0x20,kClingLanded=0x70,kClingVel=0x80,kClingRadius=0xB0;
// Walk: body +0x08, the launched velocity +0x30, single-frame shove +0x60, support +0x91 (2: standing), detach latch +0xD0.
constexpr std::size_t kWalkBody=0x08,kWalkVel=0x30,kWalkSupport=0x91,kWalkDetached=0xD0;
// Ragdoll: entries +0x78 (0xC0 each, the Body* at +0x50), count +0x88.
constexpr std::size_t kRagEntries=0x78,kRagCount=0x88,kRagStride=0xC0,kRagEntryBody=0x50;
constexpr std::size_t kBodyIdAt=0xF0;   // xgs::havok::Body: its hknp body id
constexpr std::size_t kVehicleRagdoll=0x1320,kCarMass=0x1710,kHumanoidRagdollPtr=0xA78;
constexpr std::uint64_t kMostRagdollBodies=128;
constexpr int kDynamic=2;               // GetMotionType: 0 static, 1 keyframed, 2 dynamic
constexpr std::uint32_t kGrabLayer=0x0F;// layer 15's filter: ragdolls, vehicles, containers, debris (docs/re/gravity-re.md §4.1)
constexpr std::uint32_t kNoBody=::gravmath::RagdollAnchor::none;
// A live HumanBase knocked down: its ragdoll drives it (+0x1180 byte; the blow handler 0x5717D0 adds its push to the
// ragdoll 0x6E6110(obj+0xD90) while it is set, 0x57231D). +0x39C != 0: attached / aboard vehicle / grabbed.
constexpr std::size_t kHumanDowned=0x1180,kHumanAttached=0x39C;
// The characters' own setters of their place: the cling's 0x6DB060(ctrl, point), the walk's transform read and written (sidecar.cpp Warp).
constexpr unsigned kClingPlace=0x6DB060,kWalkRead=0x11AF6F0,kWalkPlace=0x11B9870;
const unsigned char kClingPlaceSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x40,0x0F,0x28,0x05,0xBF,0xAA,0x08,0x01,0x48,0x8B,0xDA,0x48,0x8D,0x51,0x40};
const unsigned char kWalkReadSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xDA,0x48,0x8B,0x11,0x48,0x8B,0x4A,0x28};
const unsigned char kWalkPlaceSig[]={0x48,0x8B,0x09,0xE9,0xF8,0x6B,0x02,0x00};
// A body put at a place (float4, its turn and speed kept), and whether it is in the world: CarBase's own shift 0x667040 calls the two for
// each of its bodies. Read by their openings: object_update_mt.cpp cuts its gates into the middle of what they and the ragdoll's functions do
// (0x11B1A1D, 0x6ED6C5), never into an opening.
constexpr unsigned kSetPosition=0x11B1A00,kInWorld=0x17E720;
const unsigned char kSetPositionSig[]={0x40,0x55,0x48,0x83,0xEC,0x70,0x48,0x8D,0x6C,0x24,0x40,0x48,0x83,0xE5,0xE0,0x48};
const unsigned char kInWorldSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x48,0x8B,0xD9,0x48,0x8B,0x48,0x58,0x48,0x8B,0x41,0x20,
                                   0x48,0x83,0xC1,0x20,0x8B,0x93,0xF0,0x00,0x00,0x00,0xFF,0x50,0x70};
constexpr std::uint32_t kTdHelicopter=0x2051B68;   // VehicleHelicopterBase: flies by the one body at +0x1650
constexpr std::size_t kFlightBody=0x1650,kPlace=0x90;
// The vehicles a walk controller carries, by their exact class (504, 612 Nix, Begaruta, Proteus; Barga): its ctor 0x11B8B90 on it at
// 0x635763 / 0x60170E.
constexpr Walker kWalkingVehicles[]={{0x17DA960,0x1720},{0x17DD440,0x1720},{0x17DE0A8,0x1720},{0x17DEC40,0x1720},{0x17D98C8,0x1F60}};
// Vehicle502_GroundRobo (Depth Crawler): clings via 0x6DB060 on +0x1810, smoothed move velocity at +0x1AD0.
constexpr unsigned kVtGroundRobo=0x17DA028;
constexpr std::size_t kGroundRoboCling=0x1810,kGroundRoboVel=0x1AD0;
constexpr float kSameMass=0.01f;        // an ownerless body's mass within this share of its own: still the same body
constexpr float kMostJump=5.0f;         // m an ownerless body may be off its last place beyond its speed...
constexpr float kMostBodySpeed=300.0f;  // ...m/s at most (a throw is at most 90 m/s, a blast's debris less)

bool ok=false;

void* World() noexcept {
    const auto g=At<unsigned char*>(image,kHavokGlobal);
    if(!g || !Readable(g,0x70) || !At<const void*>(g,0x68))return nullptr;
    return g+0x10;
}
void* BodyOf(std::uint32_t id) noexcept {
    if((id&kNoBody)==kNoBody)return nullptr;
    void* w=World();
    return w ? reinterpret_cast<GetBodyFn>(image+kGetBody)(w,id) : nullptr;
}
bool Dynamic(void* b) noexcept { return b && reinterpret_cast<BodyIntFn>(image+kMotionType)(b)==kDynamic; }
float MassOf(void* b) noexcept { return b ? reinterpret_cast<BodyFloatFn>(image+kMass)(b) : 0.0f; }
bool Vec(void* b,std::size_t fn,float* out) noexcept {
    if(!b)return false;
    const float* v=reinterpret_cast<BodyVecFn>(image+fn)(b);
    if(!v || !Readable(v,12))return false;
    std::memcpy(out,v,12);
    return std::isfinite(out[0]+out[1]+out[2]);
}
std::uint32_t IdOf(const void* b) noexcept { return b && Readable(b,kBodyIdAt+4) ? At<std::uint32_t>(b,kBodyIdAt) : kNoBody; }

}  // namespace

static bool TableIsA(const unsigned char* vt,std::uint32_t td) noexcept {
    if(!vt || (!edf::InImage(image,vt-8,8) && !Readable(vt-8,8)))return false;
    const auto col=*reinterpret_cast<const std::uint32_t* const*>(vt-8);
    // Cloned vtables can have a different locator at the same address.
    // Cache only fully validated, image-resident class hierarchies. Read
    // the live object's vptr and locator again even on a cache hit.
    struct Result { const void* locator; std::uint32_t base; bool found; };
    static thread_local Result answers[512]{};
    const auto slot=((reinterpret_cast<std::uintptr_t>(col)>>3) ^ (td>>3))*0x9e3779b97f4a7c15ull >> 55;
    auto& cached=answers[slot];
    if(!col)return false;
    if(cached.locator==col && cached.base==td)return cached.found;
    bool stable=edf::InImage(image,col,24);
    if(!Readable(col,24) || col[0]!=1 || col[1]!=0)return false;
    const auto chd=reinterpret_cast<const std::uint32_t*>(image+col[4]);
    if(!Readable(chd,16) || chd[2]==0 || chd[2]>64)return false;
    const auto bca=reinterpret_cast<const std::uint32_t*>(image+chd[3]);
    if(!Readable(bca,chd[2]*4))return false;
    stable=stable && edf::InImage(image,chd,16) && edf::InImage(image,bca,chd[2]*4);
    bool match=false;
    for(std::uint32_t i=0;i<chd[2];++i) {
        const auto bcd=reinterpret_cast<const std::uint32_t*>(image+bca[i]);
        if(!Readable(bcd,4)){stable=false;continue;}
        stable=stable && edf::InImage(image,bcd,4);
        if(bcd[0]==td){match=true;break;}
    }
    if(stable)cached={col,td,match};
    return match;
}

bool IsA(const void* obj,std::uint32_t td) noexcept {
    return obj && Readable(obj,8) && TableIsA(At<const unsigned char*>(obj,0),td);
}

namespace {
bool VtIs(const void* obj,unsigned vt) noexcept { return obj && Readable(obj,8) && At<const unsigned char*>(obj,0)==image+vt; }

// The ragdoll at `rg`: its bodies (Body*), up to `most`; how many.
int RagdollBodies(const unsigned char* rg,void** out,int most) noexcept {
    if(!rg || !Readable(rg,kRagCount+8))return 0;
    const auto entries=At<const unsigned char*>(rg,kRagEntries);
    const auto count=At<std::uint64_t>(rg,kRagCount);
    if(!entries || count==0 || count>kMostRagdollBodies || !Readable(entries,static_cast<std::size_t>(count)*kRagStride))return 0;
    int n=0;
    for(std::uint64_t i=0;i<count && n<most;++i) {
        void* b=At<void*>(entries,static_cast<std::size_t>(i)*kRagStride+kRagEntryBody);
        if(b && Readable(b,0x110))out[n++]=b;
    }
    return n;
}
const unsigned char* RagdollOf(const Target& t) noexcept {
    const auto* o=static_cast<const unsigned char*>(t.obj.obj);
    if(!o)return nullptr;
    return t.ragdollPtr ? At<const unsigned char*>(o,t.ctrl) : o+t.ctrl;
}

float SizeOf(float kg) noexcept { return ::gravmath::Clamp(0.5f*std::cbrt(kg/250.0f),0.5f,12.0f); }

// The debug pose watcher needs only the heaviest dynamic body. The
// stock motion type and mass wrappers both first fetch the body, then
// the latter fetches its motion. Batch only their pure arithmetic, and
// only for the verified stock world. Gravity operations retain the full
// scalar path including mass accumulation, hit selection and radius.
constexpr unsigned kPoseReader=0x18BC9C0,kPoseBody=0xDAB170,kPoseState=0xDABA20;
bool poseMassReady=false;

bool PoseMassCode() noexcept {
    constexpr struct {unsigned start,end;std::uint64_t hash;} ranges[]{
        {0x11B13D0,0x11B1456,0x028552D6AD24DF63ull},
        {0x11B14A0,0x11B14E1,0x7167B244A280BD66ull},
        {0xDAB170,0xDAB183,0x40943DA61589FBF8ull},
        {0xDABA20,0xDABA2F,0x39C1DC6138194098ull},
    };
    for(const auto& r:ranges) {
        if(!Readable(image+r.start,r.end-r.start))return false;
        std::uint64_t value=14695981039346656037ull;
        for(unsigned at=r.start;at<r.end;++at)value=(value^image[at])*1099511628211ull;
        if(value!=r.hash)return false;
    }
    // 0x11B143D loads the Newton refinement constant through RIP.
    constexpr std::uint32_t two[]{0x40000000,0x40000000,0x40000000,0x40000000};
    return Readable(image+0x18245D0,sizeof(two)) && !std::memcmp(image+0x18245D0,two,sizeof(two));
}

inline __m128 PoseMass4(__m128 inverse) noexcept {
    // 0x11B142D..0x11B1450. Keep rcpps and its exact refinement,
    // including the zero mask. Four different bodies occupy the lanes.
    const auto estimate=_mm_rcp_ps(inverse);
    const auto factor=_mm_sub_ps(_mm_set1_ps(2.f),_mm_mul_ps(estimate,inverse));
    return _mm_andnot_ps(_mm_cmpeq_ps(inverse,_mm_setzero_ps()),_mm_mul_ps(factor,estimate));
}

bool PoseAnchor(void* const* bodies,int n,std::uint32_t& body) noexcept {
    if(!poseMassReady || n<4 || n>32 || (_mm_getcsr()&0x1F80)!=0x1F80)return false;
    const auto* holder=At<const unsigned char*>(bodies[0],0x100);
    if(!holder)return false;
    const auto* world=At<const unsigned char*>(holder,0x58);
    if(!world)return false;
    const auto* reader=world+0x20;
    const auto* table=At<const unsigned char*>(reader,0);
    if(table!=image+kPoseReader || At<const unsigned char*>(table,0x80)!=image+kPoseBody ||
       At<const unsigned char*>(table,0xF8)!=image+kPoseState)return false;
    const auto* records=At<const unsigned char*>(reader,0x18);
    const auto* motions=At<const unsigned char*>(reader,0x158);
    const int length=At<int>(reader,0x20),states=At<int>(reader,0x160);
    if(!records || !motions || length<=0 || states<=0)return false;
    alignas(16) std::uint32_t inverse[32],ids[32];
    int used=0;
    for(int i=0;i<n;++i) {
        const void* b=bodies[i];
        if(At<const unsigned char*>(b,0x100)!=holder)return false;
        const auto id=At<std::uint32_t>(b,kBodyIdAt);
        const auto index=id&0xFFFFFFu;
        if(index==0xFFFFFFu || static_cast<int>(index)>=length)return false;
        const auto* record=records+std::size_t{index}*0xB0;
        const unsigned flags=record[0x54];
        // Only the array offset drops the generation. Compare the
        // complete id before using a row and keep it through BodyOf.
        if(At<std::uint32_t>(record,0x50)!=id || !(flags&3))return false;
        if(flags&5)continue;  // stock static and keyframed bodies
        const int motion=At<int>(record,0x80);
        if(motion<0 || motion>=states)return false;
        const auto* state=motions+static_cast<std::size_t>(motion)*0x80;
        inverse[used]=static_cast<std::uint32_t>(At<std::uint16_t>(state,0x46))<<16;
        ids[used++]=id;
    }
    for(int i=used;i%4;++i)inverse[i]=0x3F800000u;
    ::gravmath::RagdollAnchor anchor(kNoBody);
    for(int i=0;i<used;i+=4) {
        alignas(16) float kg[4];
        _mm_store_ps(kg,PoseMass4(_mm_castsi128_ps(_mm_load_si128(reinterpret_cast<const __m128i*>(inverse+i)))));
        // Keep encounter order for exact ties, NaNs and invalid masses.
        for(int lane=0;lane<4 && i+lane<used;++lane)anchor.Consider(ids[i+lane],kg[lane]);
    }
    body=anchor.body;
    return true;
}

// A ragdoll target (a corpse, a vehicle, an event animation object): its dynamic bodies' mass (their sum, or `kg` when
// given), the body read for its place (`hit` when it is one of them, else its heaviest). False: none of its bodies moves.
bool RagdollTarget(const unsigned char* o,std::size_t at,bool ptr,std::uint32_t hit,float kg,Target* out,bool poseOnly=false) noexcept {
    Target t;
    t.obj=ObjRef::Of(o);t.ctrl=at;t.ragdollPtr=ptr;t.kind=Kind::ragdoll;
    const unsigned char* rg=RagdollOf(t);
    void* bodies[32];
    const int n=RagdollBodies(rg,bodies,32);
    if(poseOnly && hit==kNoBody && PoseAnchor(bodies,n,t.body)) {
        if(t.body==kNoBody)return false;
        *out=t;
        return true;
    }
    float sum=0.0f;
    ::gravmath::RagdollAnchor anchor(hit);
    for(int i=0;i<n;++i) {
        if(!Dynamic(bodies[i]))continue;
        const float m=MassOf(bodies[i]);
        if(!(m>0.0f) || !std::isfinite(m))continue;
        sum+=m;
        anchor.Consider(IdOf(bodies[i]),m);
    }
    if(anchor.body==kNoBody || !(sum>0.0f))return false;
    t.body=anchor.body;
    t.kg=kg>0.0f ? kg : sum;
    t.radius=SizeOf(t.kg);
    *out=t;
    return true;
}

// A live character's controller target.
Target Controller(const unsigned char* o,Kind kind,std::size_t ctrl,Family f,bool poseOnly) noexcept {
    Target t;
    t.obj=ObjRef::Of(o);t.kind=kind;t.ctrl=ctrl;t.family=f;
    if(poseOnly)return t;   // RawBody needs the current controller, never its throw mass or radius
    float r=0.0f;
    if(kind==Kind::cling && Readable(o+ctrl,kClingRadius+4))r=At<float>(o,ctrl+kClingRadius);
    t.kg=f==Family::human ? SoldierKg(o) : ::gravmath::FamilyKg(f,r);
    switch(f) {
    case Family::insect:case Family::berserker:t.radius=::gravmath::Clamp(r>0.0f ? r : 1.5f,0.5f,20.0f);break;
    case Family::humanoid:t.radius=2.5f;break;
    case Family::humanoidBoss:t.radius=3.0f;break;
    case Family::monster:t.radius=20.0f;break;
    case Family::human:t.radius=0.6f;break;
    case Family::walker:t.radius=2.0f;break;
    }
    return t;
}

// The ragdoll a dead character of each family keeps (docs/re/gravity-re.md §5).
bool CorpseTarget(const unsigned char* o,std::uint32_t hit,Target* out,bool poseOnly=false) noexcept {
    if(IsA(o,kTdInsect))return RagdollTarget(o,0xB10,false,hit,0.0f,out,poseOnly);
    if(VtIs(o,kVtNephila))return RagdollTarget(o,0xB00,false,hit,0.0f,out,poseOnly);
    if(IsA(o,kTdHumanoid))return RagdollTarget(o,kHumanoidRagdollPtr,true,hit,0.0f,out,poseOnly);
    if(IsA(o,kTdMonster))return RagdollTarget(o,0xDA0,false,hit,0.0f,out,poseOnly);
    if(IsA(o,kTdHuman))return RagdollTarget(o,0xD90,false,hit,poseOnly ? 0.0f : SoldierKg(o),out,poseOnly);   // as when it stood (0: its bodies' sum)
    return false;
}

// ResolveTarget has validated the header and read the current vtable for this call.
bool LiveTarget(const unsigned char* o,const unsigned char* vt,Target* out,bool poseOnly) noexcept {
    if(TableIsA(vt,kTdInsect)){*out=Controller(o,Kind::cling,0xE00,Family::insect,poseOnly);return true;}
    if(vt==image+kVtNephila){*out=Controller(o,Kind::cling,0xDE0,Family::insect,poseOnly);return true;}
    if(TableIsA(vt,kTdWalkingEnemy)){*out=Controller(o,Kind::cling,0x1160,Family::berserker,poseOnly);return true;}
    if(TableIsA(vt,kTdHumanoid)){*out=Controller(o,Kind::walk,0xB40,vt==image+kVtBoss ? Family::humanoidBoss : Family::humanoid,poseOnly);return true;}
    if(TableIsA(vt,kTdMonster)){*out=Controller(o,Kind::walk,0x1120,Family::monster,poseOnly);return true;}
    if(TableIsA(vt,kTdHuman)){*out=Controller(o,Kind::walk,0x680,Family::human,poseOnly);return true;}
    for(const Walker& w:kWalkers)
        if(vt==image+w.vtable){*out=Controller(o,Kind::walk,w.walk,Family::walker,poseOnly);return true;}
    return false;
}

bool RidesIn(const unsigned char* v,const void* who) noexcept {
    if(!who)return false;
    const unsigned n=SeatCount(v);
    for(unsigned i=0;i<n && i<16;++i)
        if(At<const void*>(SeatAt(const_cast<unsigned char*>(v),i),edf::kSeatRider)==who)return true;
    return false;
}

// ---- following what is thrown (Frame) ----
constexpr int kMostFollowed=32,kMostNear=24;
constexpr float kContactPad=2.0f;        // m past its own size an enemy's lock point is touched (vehicleram.cpp's kBodyPad)
constexpr float kLeastClosing=4.0f;      // m/s: slower is a push
constexpr float kLeastBlast=4.0f;        // m: a blow's charge at least this big (the impact charges: 2 / 4 / 8 ... m)
constexpr ULONGLONG kContactGapMs=500;   // a thing's blows (its charges) at most this often
constexpr float kLeastDamage=1.0f;
struct Followed {
    Target t;
    ObjRef by;
    ::gravmath::Flight flight;
    bool held=false;
    float scale=1.0f;
    ULONGLONG lastMs=0,lastBlow=0;
};
Followed followed[kMostFollowed];

Followed* Find(const Target& t) noexcept {
    for(auto& f:followed)
        if(f.t && f.t.kind==t.kind && f.t.obj.obj==t.obj.obj && f.t.obj.ctrl==t.obj.ctrl && (t.obj.obj || f.t.body==t.body))return &f;
    return nullptr;
}

struct Near { const void* object; float at[3]; };
struct NearScan { const float* centre; float reach; Near found[kMostNear]; int count; };
void SeeNear(void* ctx,const void* object,const float* lock) noexcept {
    auto& s=*static_cast<NearScan*>(ctx);
    if(s.count>=kMostNear || !lock)return;
    const float d[3]={lock[0]-s.centre[0],lock[1]-s.centre[1],lock[2]-s.centre[2]};
    if(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]>s.reach*s.reach)return;
    for(int i=0;i<s.count;++i)if(s.found[i].object==object)return;   // one lock point an enemy
    Near& n=s.found[s.count++];
    n.object=object;std::memcpy(n.at,lock,12);
}

void Deal(const unsigned char* by,const float* at,float kg,float dv,float radius,float scale,const char* what,const void* object) noexcept {
    const float damage=::gravmath::ImpactDamage(kg,dv,Cfg().gravityDamage*scale);
    if(damage<kLeastDamage)return;
    const bool dealt=ImpactDamage(by,at,damage,radius);
    if(Cfg().debug)Log("GRAVITY %s %p at (%.0f,%.0f,%.0f): %.1f t at %.1f m/s: %.0f damage, %.1f m%s",what,object,at[0],at[1],at[2],kg*0.001f,dv,
                       damage,radius,dealt ? "" : " (not dealt: no impact charge this mission)");
}

// What waits to be launched: a dying character thrown (or told thrown by a peer) before its ragdoll is on (Launch).
constexpr int kMostPending=16;
struct PendingLaunch { Target t; float vel[3]{}; };
PendingLaunch pending[kMostPending];
// The room's origin moved: where an ownerless body was last seen, or it is taken for another one in its slot (Update).
OriginShiftHook originShift([](const float* off) noexcept {
    for(auto& f:followed)if(f.t.lastAtMs)AddOffset(f.t.lastAt,off);
    for(auto& p:pending)if(p.t.lastAtMs)AddOffset(p.t.lastAt,off);
});

void Step(Followed& f,ULONGLONG ms) noexcept {
    const Liveness l=Update(f.t);
    if(l==Liveness::gone){f=Followed{};return;}
    if(l==Liveness::settling)return;   // its corpse not on yet: kept, nothing read

    const auto* by=static_cast<const unsigned char*>(f.by.obj);
    if(!f.by.Is(by)){f=Followed{};return;}   // the thrower is gone: nobody's to deal
    const float dt=GameStep(f.lastMs ? ms-f.lastMs : 0);
    f.lastMs=ms;
    float at[3],vel[3];
    if(!Position(f.t,at) || !Velocity(f.t,vel)){f=Followed{};return;}   // nothing left to read: no longer followed
    // What it passes through: the enemies of the thrower's side round it; the fastest closing speed onto one of them.
    NearScan s{at,f.t.radius+kContactPad,{},0};
    VisitEnemiesOf(At<std::int32_t>(by,kTeam),&SeeNear,&s);
    float closing=0.0f;
    const void* onto=nullptr;
    // The blow's centre: the thing's own lock point when it is an enemy (a colonist's is high in its body, its root at its
    // feet: a blast there missed most of it, the 2026-10-20 run), else its centre; at least kLeastBlast across.
    float centre[3]={at[0],at[1],at[2]};
    for(int i=0;i<s.count;++i) {
        const Near& n=s.found[i];
        if(n.object==f.t.obj.obj){std::memcpy(centre,n.at,12);continue;}
        const float c=ram::Closing(at,vel,n.at);
        if(c>closing){closing=c;onto=n.object;}
    }
    float dv=0.0f;
    bool done=false;
    if(!f.held) {
        const bool landed=Landed(f.t);
        dv=f.flight.Step(vel,landed,dt,&done);
        // A thrown character that has landed is on its own feet again: its walking is no impact.
        if(landed && f.flight.age>0.1f)done=true;
    }
    // One blow a frame, at most one a kContactGapMs: the impact, or else the contact (the charge reaches every enemy round
    // it either way, the thing itself too when it is one).
    if(ms-f.lastBlow>=kContactGapMs || !f.lastBlow) {
        const float blast=f.t.radius>kLeastBlast ? f.t.radius : kLeastBlast;
        if(dv>0.0f){Deal(by,centre,f.t.kg,dv,blast,f.scale,"impact",f.t.obj.obj);f.lastBlow=ms;}
        else if(closing>=kLeastClosing){Deal(by,centre,f.t.kg,closing,blast,f.scale,"contact",onto);f.lastBlow=ms;f.flight.sinceHit=0.0f;}
    }
    if(done)f=Followed{};
}
}  // namespace

bool Install() noexcept {
    ok=Matches(kGetBody,kGetBodySig,sizeof(kGetBodySig)) && Matches(kBodyObject,kBodyObjectSig,sizeof(kBodyObjectSig)) &&
       Matches(kMotionType,kMotionTypeSig,sizeof(kMotionTypeSig)) &&
       Matches(kMass,kBodyLookup,sizeof(kBodyLookup)) && Matches(kMass+sizeof(kBodyLookup),kMassTail,sizeof(kMassTail)) &&
       Matches(kGetVel,kBodyLookup,sizeof(kBodyLookup)) && Matches(kGetVel+sizeof(kBodyLookup),kGetVelTail,sizeof(kGetVelTail)) &&
       Matches(kSetVel,kSetVelSig,sizeof(kSetVelSig)) && Matches(kGetPos,kGetPosSig,sizeof(kGetPosSig)) &&
       Matches(kClingLaunch,kClingLaunchSig,sizeof(kClingLaunchSig)) && Matches(kWalkDetach,kWalkDetachSig,sizeof(kWalkDetachSig)) &&
       Matches(kWalkAddShove,kWalkAddShoveSig,sizeof(kWalkAddShoveSig)) &&
       Matches(kRagdollSetVel,kRagdollSetVelSig,sizeof(kRagdollSetVelSig)) && Matches(kRagdollBody,kRagdollBodySig,sizeof(kRagdollBodySig));
    poseMassReady=ok && PoseMassCode();
    Log("HOOK gravity: %s",ok ? "on (bodies, ragdolls, cling and walk controllers)" : "the physics code is not as expected: off");
    return ok;
}

bool Ready() noexcept { return ok && World(); }

void Reset() noexcept {
    for(auto& f:followed)f=Followed{};
    for(auto& p:pending)p=PendingLaunch{};
}

static bool ResolveTarget(const void* object,std::uint32_t body,Target* out,bool poseOnly) noexcept {
    *out=Target{};
    if(!Ready())return false;
    __try {
        const auto* o=static_cast<const unsigned char*>(object);
        if(!o) {   // an ownerless body: a debris piece
            void* b=BodyOf(body);
            if(!Dynamic(b))return false;
            Target t;
            t.body=body;t.kind=Kind::body;t.kg=MassOf(b);
            if(!(t.kg>0.0f) || !std::isfinite(t.kg))return false;
            t.radius=SizeOf(t.kg);
            *out=t;
            return true;
        }
        if(!(poseOnly ? stepobj::Reads(o,0x320) : Readable(o,0x320)))return false;
        const auto vt=At<const unsigned char*>(o,0);
        if(TableIsA(vt,kTdVehicle)) {
            float kg=At<float>(o,kCarMass);
            if(!std::isfinite(kg) || kg<50.0f || kg>1.0e7f)kg=0.0f;   // not a CarBase's: the bodies' sum
            return RagdollTarget(o,kVehicleRagdoll,false,body,kg,out,poseOnly);
        }
        if(vt==image+kVtEventAnimation)return RagdollTarget(o,0xAA0,false,body,0.0f,out,poseOnly);
        if(o[kDead]) {
            if(CorpseTarget(o,body,out,poseOnly))return true;
        } else if(LiveTarget(o,vt,out,poseOnly)) {
            out->body=body;
            return true;
        }
        // Anything else: the body the ray hit, if the physics moves it (a container, a map object).
        void* b=BodyOf(body);
        if(!Dynamic(b))return false;
        Target t;
        t.obj=ObjRef::Of(o);t.body=body;t.kind=Kind::body;t.kg=MassOf(b);
        if(!(t.kg>0.0f) || !std::isfinite(t.kg))return false;
        t.radius=SizeOf(t.kg);
        *out=t;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){*out=Target{};return false;}
}

bool TargetOf(const void* object,std::uint32_t body,Target* out) noexcept {
    return ResolveTarget(object,body,out,false);
}

bool DownedTarget(const void* object,Target* out) noexcept {
    *out=Target{};
    if(!Ready())return false;
    __try {
        const auto* o=static_cast<const unsigned char*>(object);
        if(!o || !Readable(o,kHumanDowned+1) || o[kDead] || !IsA(o,kTdHuman) || !o[kHumanDowned])return false;
        return RagdollTarget(o,0xD90,false,kNoBody,SoldierKg(o),out);
    } __except(EXCEPTION_EXECUTE_HANDLER){*out=Target{};return false;}
}

bool IsAttachedHuman(const void* object) noexcept {
    if(!object)return false;
    __try {
        const auto* o=static_cast<const unsigned char*>(object);
        if(!Readable(o,kHumanAttached+4) || !IsA(o,kTdHuman))return false;
        return At<std::int32_t>(o,kHumanAttached)!=0;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool Live(const Target& t) noexcept {
    if(!t || !ok)return false;
    __try {
        if(t.obj.obj && !t.obj.Is(t.obj.obj))return false;
        if(t.kind!=Kind::body)return true;
        // A body: still dynamic, and (an owned one) still its owner's (a freed id may be another's by now).
        void* b=BodyOf(t.body);
        if(!Dynamic(b))return false;
        if(t.obj.obj)return reinterpret_cast<BodyObjectFn>(image+kBodyObject)(t.body)==t.obj.obj;
        // The native lookup checked the complete id. For debris with no
        // owner, also keep the mass and position continuity checks in
        // case the generation eventually wraps.
        const float kg=MassOf(b);
        return std::isfinite(kg) && std::fabs(kg-t.kg)<=t.kg*kSameMass;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

Liveness Update(Target& t) noexcept {
    if(!Live(t))return Liveness::gone;
    __try {
        if(t.kind==Kind::body && !t.obj.obj) {
            float at[3];
            if(!Vec(BodyOf(t.body),kGetPos,at))return Liveness::gone;
            const ULONGLONG ms=GameMs();
            if(t.lastAtMs) {
                const float dt=static_cast<float>(ms>t.lastAtMs ? ms-t.lastAtMs : 0)*0.001f;
                const float d[3]={at[0]-t.lastAt[0],at[1]-t.lastAt[1],at[2]-t.lastAt[2]};
                if(::gravmath::Len(d)>kMostJump+kMostBodySpeed*dt)return Liveness::gone;   // another body in its slot
            }
            std::memcpy(t.lastAt,at,12);t.lastAtMs=ms;
            return Liveness::live;
        }
        if(t.kind==Kind::ragdoll && t.obj.obj) {
            const auto* o=static_cast<const unsigned char*>(t.obj.obj);
            if(!o[kDead] && Readable(o,kHumanDowned+1) && IsA(o,kTdHuman) && !o[kHumanDowned]) {
                Target stood;
                if(TargetOf(o,kNoBody,&stood)){t=stood;return Liveness::live;}
            }
            return Liveness::live;
        }
        if(t.kind!=Kind::cling && t.kind!=Kind::walk)return Liveness::live;
        const auto* o=static_cast<const unsigned char*>(t.obj.obj);
        if(!o[kDead]) {
            t.settlingSince=0;
            if(t.kind==Kind::walk && t.family==Family::human && Readable(o,kHumanDowned+1) && o[kHumanDowned]) {
                Target downed;
                if(DownedTarget(o,&downed)){t=downed;return Liveness::live;}
            }
            return Liveness::live;
        }
        Target corpse;
        if(CorpseTarget(o,t.body,&corpse)){t=corpse;return Liveness::live;}
        // Dead, its ragdoll not on yet (its ground body already out of the world): kept a while, moved by nobody.
        const ULONGLONG ms=GameMs();
        if(!t.settlingSince)t.settlingSince=ms ? ms : 1;
        return ms-t.settlingSince<=kSettleMs ? Liveness::settling : Liveness::gone;
    } __except(EXCEPTION_EXECUTE_HANDLER){return Liveness::gone;}
}

bool IsPlayerOrRidden(const Target& t) noexcept {
    const auto* o=static_cast<const unsigned char*>(t.obj.obj);
    if(!o)return false;
    __try {
        if(IsA(o,kTdHuman) && edf::IsAnyPlayer(o))return true;
        if(IsA(o,kTdVehicle)) {
            const unsigned n=SeatCount(o);
            for(unsigned i=0;i<n && i<16;++i)if(AnyPlayerIn(SeatAt(const_cast<unsigned char*>(o),i)))return true;
        }
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return true;}   // unreadable: not taken
}

bool Position(const Target& t,float* at) noexcept {
    if(!Live(t))return false;
    __try {
        const auto* o=static_cast<const unsigned char*>(t.obj.obj);
        switch(t.kind) {
        case Kind::body:case Kind::ragdoll:return Vec(BodyOf(t.body),kGetPos,at);
        case Kind::cling:
            if(Vec(At<void*>(o,t.ctrl+kClingBody),kGetPos,at))return true;
            break;
        case Kind::walk:
            if(Vec(At<void*>(o,t.ctrl+kWalkBody),kGetPos,at))return true;
            break;
        case Kind::none:return false;
        }
        std::memcpy(at,o+kPosition,12);
        return std::isfinite(at[0]+at[1]+at[2]);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool Velocity(const Target& t,float* vel) noexcept {
    if(!Live(t))return false;
    __try {
        const auto* o=static_cast<const unsigned char*>(t.obj.obj);
        switch(t.kind) {
        case Kind::body:case Kind::ragdoll:return Vec(BodyOf(t.body),kGetVel,vel);
        case Kind::cling:
            // Airborne its ballistic velocity is what moves it (the body gets it each step); on the ground the body's own.
            if(!o[t.ctrl+kClingLanded] && At<std::int32_t>(o,t.ctrl+kClingMode)==0) {
                std::memcpy(vel,o+t.ctrl+kClingVel,12);
                return std::isfinite(vel[0]+vel[1]+vel[2]);
            }
            return Vec(At<void*>(o,t.ctrl+kClingBody),kGetVel,vel);
        case Kind::walk:return Vec(At<void*>(o,t.ctrl+kWalkBody),kGetVel,vel);
        case Kind::none:return false;
        }
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

static bool RawVec(void* b,std::size_t fn,float* out) noexcept {
    if(!b)return false;
    const float* v=reinterpret_cast<BodyVecFn>(image+fn)(b);
    if(!v || !Readable(v,12))return false;
    std::memcpy(out,v,12);
    return true;
}

// Fast direct read of stock hknpBody position (+0x30) and hknpMotion velocity (+0x60) under caller's __try,
// mirroring PoseAnchor's verified stock-reader layout. Avoids 3,000+ Readable(v, 12) syscalls/step from
// nanwatch::Tick without changing semantics; returns false to fall back to RawVec on any non-stock reader.
static bool RawBodyStock(void* b,bool needVel,RawState* out) noexcept {
    if(!b || !poseMassReady)return false;
    const auto* holder=At<const unsigned char*>(b,0x100);
    if(!holder)return false;
    const auto* world=At<const unsigned char*>(holder,0x58);
    if(!world)return false;
    const auto* reader=world+0x20;
    const auto* table=At<const unsigned char*>(reader,0);
    if(table!=image+kPoseReader || At<const unsigned char*>(table,0x80)!=image+kPoseBody ||
       At<const unsigned char*>(table,0xF8)!=image+kPoseState)return false;
    const auto* records=At<const unsigned char*>(reader,0x18);
    const int length=At<int>(reader,0x20);
    const auto id=At<std::uint32_t>(b,kBodyIdAt);
    const auto index=id&0xFFFFFFu;
    if(!records || length<=0 || index==0xFFFFFFu || static_cast<int>(index)>=length)return false;
    const auto* record=records+std::size_t{index}*0xB0;
    if(At<std::uint32_t>(record,0x50)!=id || !(record[0x54]&3))return false;
    std::memcpy(out->pos,record+0x30,12);
    out->havePos=true;
    if(needVel) {
        const auto* motions=At<const unsigned char*>(reader,0x158);
        const int states=At<int>(reader,0x160);
        const int motion=At<int>(record,0x80);
        if(!motions || motion<0 || motion>=states)return false;
        std::memcpy(out->vel,motions+static_cast<std::size_t>(motion)*0x80+0x60,12);
        out->haveVel=true;
    }
    return true;
}

bool RawBody(const void* object,RawState* out) noexcept {
    *out=RawState{};
    Target t;
    if(!ResolveTarget(object,kNoBody,&t,true))return false;
    __try {
        const auto* o=static_cast<const unsigned char*>(t.obj.obj);
        void* b=nullptr;
        switch(t.kind) {
        case Kind::body:case Kind::ragdoll:b=BodyOf(t.body);break;
        case Kind::cling:b=At<void*>(o,t.ctrl+kClingBody);break;
        case Kind::walk:b=At<void*>(o,t.ctrl+kWalkBody);break;
        case Kind::none:return false;
        }
        const bool clingVel=t.kind==Kind::cling && !o[t.ctrl+kClingLanded] && At<std::int32_t>(o,t.ctrl+kClingMode)==0;
        if(RawBodyStock(b,!clingVel,out)) {
            if(clingVel){std::memcpy(out->vel,o+t.ctrl+kClingVel,12);out->haveVel=true;}
            return out->havePos || out->haveVel;
        }
        out->havePos=RawVec(b,kGetPos,out->pos);
        if(clingVel) {
            std::memcpy(out->vel,o+t.ctrl+kClingVel,12);out->haveVel=true;
        } else {
            out->haveVel=RawVec(b,kGetVel,out->vel);
        }
        return out->havePos || out->haveVel;
    } __except(EXCEPTION_EXECUTE_HANDLER){*out=RawState{};return false;}
}

unsigned Holding(const void* object) noexcept {
    unsigned bits=0;
    for(const auto& f:followed)
        if(f.t && f.t.obj.obj==object)bits|=kHoldFollowed|(f.held ? kHoldCarried : 0u);
    for(const auto& p:pending)
        if(p.t && p.t.obj.obj==object)bits|=kHoldPending;
    return bits;
}

bool Landed(const Target& t) noexcept {
    if(!Live(t))return false;
    __try {
        const auto* o=static_cast<const unsigned char*>(t.obj.obj);
        if(t.kind==Kind::cling)return o[t.ctrl+kClingLanded]!=0;
        if(t.kind==Kind::walk)return o[t.ctrl+kWalkSupport]==2;
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// A walk controller put at `to`, or moved by it, its turn kept.
static bool WalkTo(unsigned char* ctrl,const float* to,bool by) noexcept {
    if(!Matches(kWalkPlace,kWalkPlaceSig,sizeof(kWalkPlaceSig)) || !Matches(kWalkRead,kWalkReadSig,sizeof(kWalkReadSig)) || !Readable(ctrl,8) || !At<void*>(ctrl,0))
        return false;
    alignas(16) float m[16]{};
    reinterpret_cast<void(__fastcall*)(void*,float*)>(image+kWalkRead)(ctrl,m);
    for(int i=0;i<3;++i)m[12+i]=by ? m[12+i]+to[i] : to[i];
    m[15]=1.0f;
    reinterpret_cast<BodySetFn>(image+kWalkPlace)(ctrl,m);
    return true;
}
constexpr float kMostVehicleHalf=100.0f;   // m

bool PutAt(const Target& t,const float* feet) noexcept {
    if(!Ready() || !t.obj.obj || !std::isfinite(feet[0]+feet[1]+feet[2]) || !Live(t))return false;
    auto* const ctrl=static_cast<unsigned char*>(const_cast<void*>(t.obj.obj))+t.ctrl;
    if(t.kind==Kind::cling) {
        // From a surface's point: the centre comes the ball's radius off it along its own up, which is a wall's or a ceiling's for one that
        // clings to it. On the ground it is to stand over the point, so what that up put it off by is taken back.
        if(!Matches(kClingPlace,kClingPlaceSig,sizeof(kClingPlaceSig)) || !Readable(ctrl,kClingRadius+4,true) || !At<void*>(ctrl,kClingBody))return false;
        float at[4]={feet[0],feet[1],feet[2],0.0f};
        reinterpret_cast<BodySetFn>(image+kClingPlace)(ctrl,at);
        float off=0.0f;
        for(std::size_t i=0;i<3;++i) {
            const float d=feet[i]+(i==1 ? At<float>(ctrl,kClingRadius) : 0.0f)-At<float>(ctrl,kClingCentre+4*i);
            at[i]+=d;off+=std::fabs(d);
        }
        if(off>0.01f)reinterpret_cast<BodySetFn>(image+kClingPlace)(ctrl,at);
        return true;
    }
    return t.kind==Kind::walk && WalkTo(ctrl,feet,false);
}
bool Round(const Target& t,float* middle,float* radius,float* tall) noexcept {
    if(!Ready() || !t.obj.obj || !Live(t))return false;
    __try {
        const auto* const c=static_cast<const unsigned char*>(t.obj.obj)+t.ctrl;
        if(t.kind==Kind::cling) {
            if(!Readable(c,kClingRadius+4) || !Vec(At<void*>(c,kClingBody),kGetPos,middle))return false;
            *radius=*tall=At<float>(c,kClingRadius);
        } else {
            float box[6];
            if(t.kind!=Kind::walk || !BodyWorldBox(At<void*>(c,kWalkBody),box))return false;
            for(int i=0;i<3;++i)middle[i]=(box[i]+box[3+i])*0.5f;
            *radius=(std::max)(box[3]-box[0],box[5]-box[2])*0.5f;
            *tall=(box[4]-box[1])*0.5f;
        }
        return std::isfinite(middle[0]+middle[1]+middle[2]) && *radius>0.0f && *radius<=kMostVehicleHalf && *tall>0.0f && *tall<=kMostVehicleHalf;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Refused(const char** why,const char* what) noexcept { if(why)*why=what;return false; }
// The vehicle's bodies in the world (its ragdoll's records', a helicopter's flight body with them); `moving`: those it is moved by, as
// 0x667040 takes them: all but the ones its bones drive (keyframed); a helicopter's all, its parts beside its body.
static int VehicleBodies(unsigned char* o,bool moving,void** out,int most,const char** why) noexcept {
    const auto entries=At<const unsigned char*>(o,kVehicleRagdoll+kRagEntries);
    const auto count=At<std::uint64_t>(o,kVehicleRagdoll+kRagCount);
    if(!entries || !count || count>kMostRagdollBodies || !Readable(entries,static_cast<std::size_t>(count)*kRagStride)) {
        Refused(why,"its ragdoll's records cannot be read");
        return 0;
    }
    const bool heli=IsA(o,kTdHelicopter);
    int n=0,with=0,in=0;
    const auto take=[&](void* b) {
        if(!b || !Readable(b,0x110))return;
        ++with;
        if(!reinterpret_cast<bool(__fastcall*)(void*)>(image+kInWorld)(b))return;
        ++in;
        if((!moving || heli || Dynamic(b)) && n<most)out[n++]=b;
    };
    for(std::uint64_t i=0;i<count;++i)take(At<void*>(entries,static_cast<std::size_t>(i)*kRagStride+kRagEntryBody));
    if(heli && Readable(o+kFlightBody,8))take(At<void*>(o,kFlightBody));
    if(!n)Refused(why,!with ? "no record of its ragdoll has a body" : !in ? "none of its bodies is in the world" : "its bones move all of its bodies");
    return n;
}
static bool VehicleCode() noexcept {
    return Matches(kSetPosition,kSetPositionSig,sizeof(kSetPositionSig)) && Matches(kInWorld,kInWorldSig,sizeof(kInWorldSig));
}
bool ShiftVehicle(const void* vehicle,const float* by,const char** why) noexcept {
    if(!Ready())return Refused(why,"the gravity operations are not in");
    if(!vehicle || !std::isfinite(by[0]+by[1]+by[2]))return Refused(why,"no vehicle, or nowhere to put it");
    __try {
        auto* const o=static_cast<unsigned char*>(const_cast<void*>(vehicle));
        if(!Readable(o,0x320) || !IsA(o,kTdVehicle))return Refused(why,"not a vehicle");
        if(o[kDead])return Refused(why,"a wreck");
        for(const Walker& w:kWalkingVehicles)if(VtIs(o,w.vtable))return WalkTo(o+w.walk,by,true) || Refused(why,"its walk controller cannot be put");
        if(crew::BodyOf(vehicle)!=PluginBody::none)return Refused(why,"a plugin's aircraft: flown by its own place");
        if(!VehicleCode())return Refused(why,"unexpected EDF.dll code at 0x11B1A00 or 0x17E720");
        void* bodies[kMostRagdollBodies+1];
        const int n=VehicleBodies(o,true,bodies,static_cast<int>(kMostRagdollBodies)+1,why);
        if(!n)return false;
        // All of their places first: none is moved unless all can be.
        float at[kMostRagdollBodies+1][4]{};
        for(int i=0;i<n;++i)if(!Vec(bodies[i],kGetPos,at[i]))return Refused(why,"a body of it is nowhere (not a number)");
        for(int i=0;i<n;++i) {
            alignas(16) const float to[4]={at[i][0]+by[0],at[i][1]+by[1],at[i][2]+by[2],1.0f};
            reinterpret_cast<BodySetFn>(image+kSetPosition)(bodies[i],to);
        }
        if(IsA(o,kTdHelicopter))for(int i=0;i<3;++i)Put<float>(o,kPlace+4*static_cast<std::size_t>(i),At<float>(o,kPlace+4*static_cast<std::size_t>(i))+by[i]);   // as its own clamp does (0x65449B)
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return Refused(why,"a fault as it was read or moved");}
}
bool RecoverVehicle(const void* vehicle,const float* by,const char** why) noexcept {
    if(!Ready())return Refused(why,"the gravity operations are not in");
    if(!vehicle || !by || !std::isfinite(by[0]+by[1]+by[2]))return Refused(why,"no vehicle, or nowhere to put it");
    __try {
        auto* const o=static_cast<unsigned char*>(const_cast<void*>(vehicle));
        if(!Readable(o,0x320) || !IsA(o,kTdVehicle))return Refused(why,"not a vehicle");
        if(o[kDead])return Refused(why,"a wreck");
        alignas(16) static constexpr float kZero[4]{0.0f,0.0f,0.0f,0.0f};
        const bool canStopAng=Matches(kSetAngVel,kSetAngVelSig,sizeof(kSetAngVelSig));
        // Depth Crawler (502_GroundRobo): cling controller at +0x1810 (0x614510 -> 0x6DB060).
        if(VtIs(o,kVtGroundRobo)) {
            if(!Matches(kClingPlace,kClingPlaceSig,sizeof(kClingPlaceSig)) || !Readable(o+kGroundRoboCling,kClingRadius+4,true))
                return Refused(why,"its cling controller cannot be moved");
            auto* const ctrl=o+kGroundRoboCling;
            alignas(16) float to[4]={At<float>(o,kPlace)+by[0],At<float>(o,kPlace+4)+by[1],At<float>(o,kPlace+8)+by[2],0.0f};
            if(!std::isfinite(to[0]+to[1]+to[2]))return Refused(why,"cling position is not finite");
            reinterpret_cast<BodySetFn>(image+kClingPlace)(ctrl,to);
            std::memset(ctrl+kClingVel,0,12);
            if(Readable(o+kGroundRoboVel,12,true))std::memset(o+kGroundRoboVel,0,12);
            if(void* b=At<void*>(ctrl,kClingBody); b && Readable(b,0x110))
                reinterpret_cast<BodySetFn>(image+kSetVel)(b,kZero);
            for(int i=0;i<3;++i)Put<float>(o,kPlace+4*static_cast<std::size_t>(i),to[i]);
            return true;
        }
        // Walking mechs (504, 612 Nix, Begaruta, Proteus, Barga): walk controller + zeroed fall speed.
        for(const Walker& w:kWalkingVehicles) {
            if(!VtIs(o,w.vtable))continue;
            auto* const ctrl=o+w.walk;
            if(!WalkTo(ctrl,by,true))return Refused(why,"its walk controller cannot be put");
            if(Readable(ctrl+kWalkVel,16,true))std::memset(ctrl+kWalkVel,0,16);
            if(void* b=At<void*>(ctrl,kWalkBody); b && Readable(b,0x110))
                reinterpret_cast<BodySetFn>(image+kSetVel)(b,kZero);
            return true;
        }
        if(!VehicleCode())return Refused(why,"unexpected EDF.dll code at 0x11B1A00 or 0x17E720");
        void* bodies[kMostRagdollBodies+1];
        const int n=VehicleBodies(o,true,bodies,static_cast<int>(kMostRagdollBodies)+1,why);
        if(!n)return false;
        float at[kMostRagdollBodies+1][4]{};
        for(int i=0;i<n;++i)if(!Vec(bodies[i],kGetPos,at[i]))return Refused(why,"a body of it is nowhere (not a number)");
        for(int i=0;i<n;++i) {
            alignas(16) const float to[4]={at[i][0]+by[0],at[i][1]+by[1],at[i][2]+by[2],1.0f};
            reinterpret_cast<BodySetFn>(image+kSetPosition)(bodies[i],to);
            reinterpret_cast<BodySetFn>(image+kSetVel)(bodies[i],kZero);
            if(canStopAng)reinterpret_cast<BodySetFn>(image+kSetAngVel)(bodies[i],kZero);
        }
        if(IsA(o,kTdHelicopter))for(int i=0;i<3;++i)Put<float>(o,kPlace+4*static_cast<std::size_t>(i),At<float>(o,kPlace+4*static_cast<std::size_t>(i))+by[i]);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return Refused(why,"a fault as it was read or moved");}
}
bool VehicleBox(const void* vehicle,float* middle,float* half,const char** why) noexcept {
    if(!Ready())return Refused(why,"the gravity operations are not in");
    if(!vehicle || !Matches(kInWorld,kInWorldSig,sizeof(kInWorldSig)))return Refused(why,"no vehicle, or unexpected EDF.dll code at 0x17E720");
    __try {
        auto* const o=static_cast<unsigned char*>(const_cast<void*>(vehicle));
        if(!Readable(o,0x320) || !IsA(o,kTdVehicle))return Refused(why,"not a vehicle");
        void* bodies[kMostRagdollBodies+1];
        const int n=VehicleBodies(o,false,bodies,static_cast<int>(kMostRagdollBodies)+1,why);
        if(!n)return false;
        float lo[3]={},hi[3]={};
        bool any=false;
        for(int i=0;i<n;++i) {
            float box[6];
            if(!BodyWorldBox(bodies[i],box))continue;
            for(int k=0;k<3;++k) {
                lo[k]=any ? (std::min)(lo[k],box[k]) : box[k];
                hi[k]=any ? (std::max)(hi[k],box[3+k]) : box[3+k];
            }
            any=true;
        }
        if(!any)return Refused(why,"none of its bodies' shapes has a box");
        for(int k=0;k<3;++k){middle[k]=(lo[k]+hi[k])*0.5f;half[k]=(hi[k]-lo[k])*0.5f;}
        for(int k=0;k<3;++k)if(!(half[k]>0.0f) || half[k]>kMostVehicleHalf)return Refused(why,"its box is empty, or no vehicle's size");
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return Refused(why,"a fault as it was read");}
}
bool VehicleGirth(const void* vehicle,float* half,float* tall) noexcept {
    if(!Ready() || !vehicle || !Matches(kInWorld,kInWorldSig,sizeof(kInWorldSig)))return false;
    __try {
        auto* const o=static_cast<unsigned char*>(const_cast<void*>(vehicle));
        if(!Readable(o,0x320) || !IsA(o,kTdVehicle))return false;
        void* bodies[kMostRagdollBodies+1];
        const char* why=nullptr;
        const int n=VehicleBodies(o,false,bodies,static_cast<int>(kMostRagdollBodies)+1,&why);
        float axis[2],lo[3]={},hi[3]={};
        bool any=false;
        if(!n || !BodyLevelAxis(bodies[0],axis))return false;
        for(int i=0;i<n;++i) {
            float box[6];
            if(!BodyBoxAlong(bodies[i],axis,box))continue;
            for(int k=0;k<3;++k) {
                lo[k]=any ? (std::min)(lo[k],box[k]) : box[k];
                hi[k]=any ? (std::max)(hi[k],box[3+k]) : box[3+k];
            }
            any=true;
        }
        *half=(std::min)(hi[0]-lo[0],hi[2]-lo[2])*0.5f;*tall=hi[1]-lo[1];
        return any && *half>0.0f && *half<=kMostVehicleHalf && *tall>0.0f && *tall<=2*kMostVehicleHalf;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool SetVelocity(const Target& t,const float* vel) noexcept {
    if(!vel || !std::isfinite(vel[0]+vel[1]+vel[2]) || !Live(t))return false;
    alignas(16) const float v[4]={vel[0],vel[1],vel[2],0.0f};
    __try {
        auto* o=static_cast<unsigned char*>(const_cast<void*>(t.obj.obj));
        switch(t.kind) {
        case Kind::body: {
            void* b=BodyOf(t.body);
            if(!Dynamic(b))return false;
            reinterpret_cast<BodySetFn>(image+kSetVel)(b,v);
            return true;
        }
        case Kind::ragdoll: {
            auto* rg=const_cast<unsigned char*>(RagdollOf(t));
            void* bodies[kMostRagdollBodies];
            const int n=RagdollBodies(rg,bodies,static_cast<int>(kMostRagdollBodies));
            // 0x6ECF20 walks every entry under the world's lock, reading its body without a check: each must have one.
            if(n<=0 || static_cast<std::uint64_t>(n)!=At<std::uint64_t>(rg,kRagCount))return false;
            reinterpret_cast<RagdollSetFn>(image+kRagdollSetVel)(rg,v);
            return true;
        }
        case Kind::cling: {
            unsigned char* c=o+t.ctrl;
            if(At<std::int32_t>(c,kClingMode)!=0) {   // a bee in flight: its controller skips the ballistic velocity
                void* b=At<void*>(c,kClingBody);
                if(!b)return false;
                reinterpret_cast<BodySetFn>(image+kSetVel)(b,v);
                return true;
            }
            alignas(16) const float w[4]={vel[0],vel[1],vel[2],1.0f};
            reinterpret_cast<LaunchFn>(image+kClingLaunch)(c,w,2);   // two steps off the ground, as the game's blast gives
            return true;
        }
        case Kind::walk: {
            unsigned char* w=o+t.ctrl;
            alignas(16) float wv[4]={v[0],v[1],v[2],0.0f};
            // WalkStep (0x11B9890) only clears +0xD0 when +0x34 < 0 strictly; a grounded horizontal push with vy == 0
            // latches +0xD0 == 1 forever (frictionless skating). Nudge grounded non-lifting vy slightly negative so
            // +0xD0 clears on the very next step.
            if(w[kWalkSupport]==2 && wv[1]<=0.0f && wv[1]>-0.05f)wv[1]=-0.05f;
            std::memcpy(w+kWalkVel,wv,16);
            reinterpret_cast<DetachFn>(image+kWalkDetach)(w);
            return true;
        }
        case Kind::none:return false;
        }
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool Launch(const Target& t,const float* vel) noexcept {
    if(!vel || !std::isfinite(vel[0]+vel[1]+vel[2]))return false;
    Target now=t;
    const Liveness l=Update(now);
    if(l==Liveness::live)return SetVelocity(now,vel);
    if(l==Liveness::gone)return false;
    PendingLaunch* slot=nullptr;
    for(auto& p:pending)if(!p.t || (p.t.obj.obj==t.obj.obj && p.t.obj.ctrl==t.obj.ctrl)){slot=&p;break;}
    if(!slot)slot=&pending[0];   // full: the first gives way
    slot->t=now;std::memcpy(slot->vel,vel,12);
    return true;
}

bool AddVelocity(const Target& t,const float* dv) noexcept {
    if(!dv || !std::isfinite(dv[0]+dv[1]+dv[2]) || !Live(t))return false;
    if(t.kind==Kind::walk) {
        // WalkStep adds +0x30 (external velocity) to +0x20 (walk/dash/flight velocity) every frame to produce the body
        // velocity (+0x40). Adding onto the body velocity double-counts +0x20 into +0x30 on every tick. Read only +0x30.
        float v[3]={0.0f,0.0f,0.0f};
        __try {
            const auto* const w=static_cast<const unsigned char*>(t.obj.obj)+t.ctrl;
            if(w[kWalkSupport]!=2 || w[kWalkDetached]!=0) {
                std::memcpy(v,w+kWalkVel,12);
                if(!std::isfinite(v[0]+v[1]+v[2]))v[0]=v[1]=v[2]=0.0f;
            }
        } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
        for(int k=0;k<3;++k)v[k]+=dv[k];
        return SetVelocity(t,v);
    }
    float v[3];
    if(!Velocity(t,v))return false;
    for(int k=0;k<3;++k)v[k]+=dv[k];
    return SetVelocity(t,v);
}

bool ShoveWalk(const Target& t,const float* vel) noexcept {
    if(!vel || !std::isfinite(vel[0]+vel[1]+vel[2]) || t.kind!=Kind::walk || !Live(t))return false;
    alignas(16) const float v[4]={vel[0],vel[1],vel[2],0.0f};
    __try {
        auto* const w=static_cast<unsigned char*>(const_cast<void*>(t.obj.obj))+t.ctrl;
        reinterpret_cast<BodySetFn>(image+kWalkAddShove)(w,v);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool Impulse(const Target& t,const float* impulse) noexcept {
    if(!impulse || !(t.kg>0.0f))return false;
    const float dv[3]={impulse[0]/t.kg,impulse[1]/t.kg,impulse[2]/t.kg};
    return AddVelocity(t,dv);
}

bool HoldAt(const Target& t,const float* goal,const float* goalVel) noexcept {
    float at[3],v[3];
    if(!goal || !Position(t,at) || !::gravmath::HoldVelocity(at,goal,goalVel,t.kg,v))return false;
    return SetVelocity(t,v);
}

bool Throw(const Target& t,const float* dir,float baseSpeed,const float* carry,const unsigned char* by,float scale,float* vel) noexcept {
    if(!dir)return false;
    const float len=::gravmath::Len(dir);
    const float speed=::gravmath::ThrowSpeed(t.kg,baseSpeed);
    if(!(len>1e-4f) || !(speed>0.0f) || t.kg>::gravmath::kMostLiftKg)return false;
    float v[3];
    for(int k=0;k<3;++k)v[k]=dir[k]/len*speed+(carry ? carry[k] : 0.0f);
    if(!Launch(t,v))return false;   // a dying one: once its corpse is on
    if(vel)std::memcpy(vel,v,12);
    Track(t,by,false,scale);
    if(Cfg().debug)Log("GRAVITY throw %p (kind %d, %.1f t) at %.1f m/s",t.obj.obj,static_cast<int>(t.kind),t.kg*0.001f,::gravmath::Len(v));
    return true;
}

void Track(const Target& t,const unsigned char* by,bool held,float scale) noexcept {
    if(!t || !by || !(::gravmath::HoldCap(t.kg)>0.0f))return;   // too heavy: never moved, hits nothing
    Followed* f=Find(t);
    if(!f) {
        for(auto& slot:followed)if(!slot.t){f=&slot;break;}
        if(!f) {   // full: the oldest throw gives way
            f=&followed[0];
            for(auto& slot:followed)if(slot.flight.age>f->flight.age)f=&slot;
        }
        *f=Followed{};
    }
    const bool wasHeld=f->held;
    f->t=t;f->by=ObjRef::Of(by);f->held=held;f->scale=scale>0.0f && std::isfinite(scale) ? scale : 1.0f;
    if(!held && (wasHeld || !f->lastMs))f->flight=::gravmath::Flight{};   // a new flight: its readings start over
}

void Untrack(const Target& t) noexcept {
    if(Followed* f=Find(t))*f=Followed{};
}

namespace {
// ---- what a radial moves (Radial; gravity_logic.h kRadial*) ----
// The candidates, the nearest kMostRadial (gravity_logic.h RadialSlot), one entry an object (an enemy's nearest lock point).
struct RadialScan { const float* centre; float reach; const void* found[kMostRadial]; float dist[kMostRadial]; int count; };
float RadialDist(const RadialScan& s,const float* at) noexcept {
    const float d[3]={at[0]-s.centre[0],at[1]-s.centre[1],at[2]-s.centre[2]};
    return ::gravmath::Len(d);
}
void RadialAdd(RadialScan& s,const void* object,float len) noexcept {
    for(int i=0;i<s.count;++i)if(s.found[i]==object){if(len<s.dist[i])s.dist[i]=len;return;}
    const int slot=::gravmath::RadialSlot(s.dist,s.count,kMostRadial,len);
    if(slot<0)return;
    s.found[slot]=object;s.dist[slot]=len;
    if(slot==s.count)++s.count;
}
void SeeRadial(void* ctx,const void* object,const float* lock) noexcept {
    auto& s=*static_cast<RadialScan*>(ctx);
    if(!lock)return;
    const float len=RadialDist(s,lock);
    if(len<=s.reach)RadialAdd(s,object,len);
}

// The team manager (*(EDF+0x20B2978), docs/re/gravity-re.md §13): its rows (+0x38, 0x38 a team), each an MSVC std::set of the
// team's objects (head at +0, node: left +0, parent +8, right +0x10, isnil +0x19, the object +0x20), the team count at
// row+0x28, under the CRITICAL_SECTION at manager+8 (EnterCriticalSection, as the game's own walks 0x5E11D0 / 0x5E13E0
// take it). A dead object stays in its set until it is deleted (0x5E13E0 skips +0x2E8 to count the living).
constexpr std::size_t kTeamLock=0x8,kTeamCount=0x28,kSetLeft=0x0,kSetParent=0x8,kSetRight=0x10,kSetIsNil=0x19,kSetObject=0x20;
constexpr unsigned kMostSetNodes=1u<<16;   // nodes a set's walk follows at most (a set changed under it would not end)
constexpr float kWalkPad=30.0f;  // m past the reach an object's origin (+0x90) may be and still be a candidate (its bodies decide)

// A live rider aboard vehicle `v` who is not an enemy of the side whose row `relation` is (a friend, the caller himself).
bool FriendAboard(const unsigned char* v,const std::int32_t* relation) noexcept {
    const unsigned n=SeatCount(v);
    for(unsigned i=0;i<n && i<16;++i) {
        const auto r=At<const unsigned char*>(SeatAt(const_cast<unsigned char*>(v),i),edf::kSeatRider);
        if(!r || !Readable(r,kTeam+4) || r[kDead])continue;
        const std::int32_t t=At<std::int32_t>(r,kTeam);
        if(t<0 || t>=::enemypoints::kMaxTeam || relation[t]!=::enemypoints::kEnemyRelation)return true;
    }
    return false;
}
void RadialWalkObject(RadialScan& s,const unsigned char* o,unsigned char mask,const std::int32_t* relation) noexcept {
    if(!o || !Readable(o,0x320))return;
    const float len=RadialDist(s,reinterpret_cast<const float*>(o+kPosition));
    if(!(len<=s.reach+kWalkPad))return;
    for(int i=0;i<s.count;++i)if(s.found[i]==o)return;   // an enemy already, by its lock point
    ::gravmath::RadialSeen seen;
    seen.vehicle=IsA(o,kTdVehicle);
    seen.dead=o[kDead]!=0;
    seen.player=!seen.vehicle && IsA(o,kTdHuman) && edf::IsAnyPlayer(o);
    seen.friendAboard=seen.vehicle && FriendAboard(o,relation);
    if(!::gravmath::RadialWalkTakes(mask,seen))return;
    RadialAdd(s,o,len<s.reach ? len : s.reach);   // ranked by its origin (one past the reach within the pad: at the edge)
}
bool RadialWalkSets(RadialScan& s,const unsigned char* manager,std::int32_t team,unsigned char mask,
                    const std::int32_t* relation) noexcept {
    __try {
        const auto rows=At<const unsigned char*>(manager,edf::kTeamRows);
        if(!rows)return false;
        const std::uint64_t teams=At<std::uint64_t>(rows+static_cast<std::size_t>(team)*edf::kTeamStride,kTeamCount);
        for(std::uint64_t t=0;t<teams && t<static_cast<std::uint64_t>(::enemypoints::kMaxTeam);++t) {
            const auto head=At<const unsigned char*>(rows+static_cast<std::size_t>(t)*edf::kTeamStride,0);
            if(!head)continue;
            const unsigned char* n=At<const unsigned char*>(head,kSetLeft);
            for(unsigned k=0;n && n!=head && k<kMostSetNodes;++k) {
                RadialWalkObject(s,At<const unsigned char*>(n,kSetObject),mask,relation);
                // the in-order successor (0x5E1464..0x5E14AD)
                const auto right=At<const unsigned char*>(n,kSetRight);
                if(!At<std::uint8_t>(right,kSetIsNil)) {
                    n=right;
                    for(auto l=At<const unsigned char*>(n,kSetLeft);!At<std::uint8_t>(l,kSetIsNil);l=At<const unsigned char*>(n,kSetLeft))n=l;
                } else {
                    auto p=At<const unsigned char*>(n,kSetParent);
                    while(!At<std::uint8_t>(p,kSetIsNil) && n==At<const unsigned char*>(p,kSetRight)){n=p;p=At<const unsigned char*>(p,kSetParent);}
                    n=p;
                }
            }
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// The corpses and vehicles `mask` asks for, every team's, into `s`: the team manager's lock held for the walk alone (the
// targets are made after it, their bodies read outside it).
bool RadialWalk(RadialScan& s,std::int32_t team,unsigned char mask) noexcept {
    const std::int32_t* relation=nullptr;
    unsigned char* manager=nullptr;
    __try {
        relation=edf::Relations(image,team);
        manager=At<unsigned char*>(image,edf::kTeamManager);
        if(!relation || !manager || !Readable(manager,edf::kTeamRows+8))return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    auto* const lock=reinterpret_cast<CRITICAL_SECTION*>(manager+kTeamLock);
    EnterCriticalSection(lock);
    const bool walked=RadialWalkSets(s,manager,team,mask,relation);
    LeaveCriticalSection(lock);
    return walked;
}
}  // namespace

int Radial(const float* centre,float radius,float speed,const unsigned char* by,float scale,bool track,unsigned char mask) noexcept {
    if(!centre || !by || !(radius>0.0f) || !::gravmath::RadialMaskOk(mask) || !Ready())return 0;
    RadialScan s{centre,radius,{},{},0};
    std::int32_t team=0;
    __try { team=At<std::int32_t>(by,kTeam); } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
    if((mask&::gravmath::kRadialEnemies)!=0) {
        __try { VisitEnemiesOf(team,&SeeRadial,&s); } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
    }
    if(::gravmath::RadialWalksTeams(mask) && !RadialWalk(s,team,mask) && Cfg().debug)
        Log("GRAVITY radial: the team sets not readable (its corpses and vehicles not moved)");
    int moved=0;
    for(int i=0;i<s.count;++i) {
        Target t;
        if(!TargetOf(s.found[i],kNoBody,&t) || !(::gravmath::HoldCap(t.kg)>0.0f))continue;
        float at[3];
        if(!Position(t,at))continue;
        const float rel[3]={at[0]-centre[0],at[1]-centre[1],at[2]-centre[2]};
        float vel[3],next[3];
        if(!Velocity(t,vel) || !::gravmath::RadialVelocity(rel,vel,radius,speed,t.kg,next))continue;
        if(SetVelocity(t,next)){if(track)Track(t,by,false,scale);++moved;}
    }
    return moved;
}

bool Pick(const float* a,const float* b,const void* self,Target* out,float* hit) noexcept {
    *out=Target{};
    if(!a || !b || !Ready())return false;
    float end[3]={b[0],b[1],b[2]};
    // Not through the map: the ray stops at the first wall or ground.
    float wall[3];
    const float mapAt=MapRay(a,b,wall);
    if(mapAt>=0.0f)std::memcpy(end,wall,12);
    float from[3]={a[0],a[1],a[2]};
    for(int tries=0;tries<4;++tries) {
        float at[3];std::uint32_t body=kNoBody;
        if(LayerRay(from,end,kGrabLayer,at,&body)<0.0f)break;
        void* owner=nullptr;
        __try { owner=reinterpret_cast<BodyObjectFn>(image+kBodyObject)(body); } __except(EXCEPTION_EXECUTE_HANDLER){owner=nullptr;}
        bool own=owner && owner==self;
        __try { if(!own && owner && self && IsA(owner,kTdVehicle))own=RidesIn(static_cast<const unsigned char*>(owner),self); }
        __except(EXCEPTION_EXECUTE_HANDLER){own=true;}
        if(!own && TargetOf(owner,body,out)) {
            if(hit)std::memcpy(hit,at,12);
            return true;
        }
        // Past it and on along the ray (the thrower's own body, or a fixed one).
        float d[3]={end[0]-at[0],end[1]-at[1],end[2]-at[2]};
        const float left=::gravmath::Len(d);
        if(left<0.5f)break;
        for(int k=0;k<3;++k)from[k]=at[k]+d[k]/left*0.3f;
    }
    // The aim's help: an enemy's lock point near the ray (a character's own body is not always on the grab layer).
    struct Best { const float* a; float dir[3]; float len; const void* self; const void* object; float at[3]; float score; };
    Best best{a,{end[0]-a[0],end[1]-a[1],end[2]-a[2]},0.0f,self,nullptr,{},0.0f};
    best.len=::gravmath::Len(best.dir);
    if(!(best.len>0.5f))return false;
    for(float& c:best.dir)c/=best.len;
    auto see=[](void* ctx,const void* object,const float* lock) noexcept {
        auto& s=*static_cast<Best*>(ctx);
        if(!lock || object==s.self)return;
        const float d[3]={lock[0]-s.a[0],lock[1]-s.a[1],lock[2]-s.a[2]};
        const float along=d[0]*s.dir[0]+d[1]*s.dir[1]+d[2]*s.dir[2];
        if(along<1.0f || along>s.len)return;
        const float off[3]={d[0]-s.dir[0]*along,d[1]-s.dir[1]*along,d[2]-s.dir[2]*along};
        const float miss=::gravmath::Len(off);
        const float reach=along*0.04f>2.0f ? along*0.04f : 2.0f;
        if(miss>reach)return;
        const float score=miss/reach+along/s.len*0.25f;
        if(s.object && score>=s.score)return;
        s.object=object;s.score=score;std::memcpy(s.at,lock,12);
    };
    __try { VisitLockPoints(see,&best); } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    if(!best.object || !TargetOf(best.object,kNoBody,out))return false;
    if(hit)std::memcpy(hit,best.at,12);
    return true;
}

void Frame() noexcept {
    if(!Ready())return;
    const ULONGLONG ms=GameMs();
    // The launches waiting for a corpse first: a followed throw's first reading is then its flight's.
    for(auto& p:pending) {
        if(!p.t)continue;
        __try {
            const Liveness l=Update(p.t);
            if(l==Liveness::live)SetVelocity(p.t,p.vel);
            if(l!=Liveness::settling)p=PendingLaunch{};
        } __except(EXCEPTION_EXECUTE_HANDLER){p=PendingLaunch{};}
    }
    for(auto& f:followed) {
        if(!f.t)continue;
        __try { Step(f,ms); } __except(EXCEPTION_EXECUTE_HANDLER){f=Followed{};}
    }
}
}  // namespace crew::gravity
