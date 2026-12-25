// Stock EDF6 physics defects the plugin corrects at load (docs/re/re-notes.md, "vanilla collision").
// EDF5 ran Havok hkp: vehicles were hkpVehicleInstance bodies and the terrain was welded, and a character
// pushed by a dynamic body was limited to maxForce. EDF6 moved to hknp with game-side wheels; the vehicle
// chassis lost the motion welding and the character's vertical contacts lost the force limit on the way.
#include "edf_layout.h"
#include "creep_probe.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "patches.h"
#include "sidecar.h"
#include "memory.h"
#include "origin_shift.h"
#include "rubble_pass.h"

#include <atomic>
#include <cstring>

namespace crew {
namespace {
// The helicopter body build (0x656E90, called from 0x64E9B6 / 0x650AA6) sets the
// hknp body quality to CHARACTER (10): `mov byte [rbp+0x86],0x0A` at 0x6571AD. NOT the car/tank chassis:
// CarBase/TankBase take [veh+0x1698] from the model's physics data (car_base_body_name, 0x663A70), so
// this patch never reaches them. In the default quality
// library (0xE13BA0) CHARACTER only asks for NEIGHBOR welding (flags 0x80), VEHICLE (9) asks for
// NEIGHBOR|MOTION (0x180); solver iterations are the same. Without motion welding a fast chassis sliding
// over the triangle seams of uneven ground meets the inner edges as ghost contacts and is thrown up.
// The fix is the quality the engine provides for exactly this body: VEHICLE.
constexpr std::size_t kChassisQualityAt=0x6571AD;
constexpr unsigned char kChassisQualityCode[]={0xC6,0x85,0x86,0x00,0x00,0x00,0x0A};
constexpr unsigned char kQualityVehicle=0x09;

// The whole instruction checked, its immediate (the last byte) written.
bool WeldVehicleChassis() noexcept {
    constexpr std::size_t kImmediate=sizeof(kChassisQualityCode)-1;
    return Matches(kChassisQualityAt,kChassisQualityCode,sizeof(kChassisQualityCode)) &&
           edf::PatchCode(image+kChassisQualityAt+kImmediate,kChassisQualityCode+kImmediate,&kQualityVehicle,1);
}

// Character proxy vertical contacts (0x11DDFD0, rdi = character, rbx = contact point): the constraint
// block at [rsp+0x40] gets {0 or 1, maxImpulse, 1}, and maxImpulse is loaded at 0x11DE049 from
// HK_REAL_HIGH (0x18474B0) unconditionally. The character's maxForce ([character+0x70], copied from
// cinfo+0x98 at 0x11DD07F, default 1000) never reaches this path, so a giant standing on (or under) a
// moving dynamic body -- a mother monster, a ragdoll, debris -- takes an unlimited impulse and is launched
// or rammed into the ground. hkp limited exactly this contact to maxForce*dt. The cap is restored for
// the bodies the engine's own character push (0xD95D38) treats as pushable: flags&7 == DYNAMIC.
// Static terrain and keyframed (animated) bodies keep the unlimited support.
constexpr std::size_t kHighRealAt=0x18474B0;
constexpr std::size_t kBodyManagerVtable=0x18BC9C0;  // [character+0x28]; bodies [+0x18], count [+0x20]
constexpr std::size_t kCheckSupportSlot=0x1AE4D50;
constexpr std::size_t kCheckSupportFn=0x11DE5B0;
constexpr std::size_t kVerticalContactAt=0x11DE042;
constexpr unsigned char kVerticalContactCode[]={0x80,0x7B,0x30,0x01,0x8B,0x43,0x24,0xF3,
                                                0x0F,0x10,0x05,0x5F,0x94,0x66,0x00,0x89};
constexpr std::size_t kMaxImpulseLoadAt=0x11DE049;  // movss xmm0,[HK_REAL_HIGH], 8 bytes
constexpr std::size_t kMaxImpulseResumeAt=0x11DE051;
static_assert(kMaxImpulseLoadAt>=kVerticalContactAt && kMaxImpulseResumeAt<=kVerticalContactAt+sizeof(kVerticalContactCode),
              "the patched load lies in the checked bytes");
constexpr std::size_t kBodyStride=0xB0;
constexpr std::uint32_t kBodyFlagsMotionMask=7;  // STATIC=1 DYNAMIC=2 KEYFRAMED=4
constexpr std::uint32_t kBodyFlagDynamic=2;

std::atomic<float> stepDt{1.0f/60.0f};

// checkSupport (slot image+0x1AE4D50) runs ahead of the contact build with the solver step: dt at +8.
using CheckSupportFn=std::uintptr_t(*)(void*,const float*,void*,void*);
CheckSupportFn checkSupport;

std::uintptr_t CheckSupportHook(void* self,const float* stepInfo,void* out,void* extra) noexcept {
    if(stepInfo && stepInfo[2]>0.0f)stepDt.store(stepInfo[2],std::memory_order_relaxed);
    return checkSupport(self,stepInfo,out,extra);
}

// The body manager is read inline (getter vt+0x80 = [mgr+0x18]+idx*0xB0) instead of called: 0x11DE0E2
// calls that slot and drops the result, so another implementation may pair it with a release.
const unsigned char* DynamicBody(const unsigned char* character,std::uint32_t id) noexcept {
    const auto* mgr=At<const unsigned char*>(character,0x28);
    if(!mgr || At<const void*>(mgr,0)!=image+kBodyManagerVtable)return nullptr;
    const std::uint32_t index=id&0xFFFFFF;
    if(index>=At<std::uint32_t>(mgr,0x20))return nullptr;
    const auto* body=At<const unsigned char*>(mgr,0x18)+std::size_t{index}*kBodyStride;
    if(At<std::uint32_t>(body,0x50)!=id)return nullptr;
    return (At<std::uint32_t>(body,0x54)&kBodyFlagsMotionMask)==kBodyFlagDynamic ? body : nullptr;
}

float VerticalContactMaxImpulse(const unsigned char* character,const unsigned char* point) noexcept {
    const float unlimited=At<float>(image,kHighRealAt);
    __try {
        if(!DynamicBody(character,At<std::uint32_t>(point,0x20)))return unlimited;
        const float maxForce=At<float>(character,0x70);
        return maxForce>0.0f ? maxForce*stepDt.load(std::memory_order_relaxed) : unlimited;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return unlimited;
    }
}

// Cave for 0x11DE049: flags (cmp at 0x11DE042, read by the jne at 0x11DE078) and eax (stored at 0x11DE051)
// are live, as are all volatile registers but xmm0. rsp is 16-aligned there (3 pushes + sub 0x170), so
// pushfq + 7 pushes + 0x80 keeps the call aligned with 0x20 shadow space below the xmm1-5 saves.
void* BuildMaxImpulseCave() noexcept {
    unsigned char cave[]={
        0x9C,0x50,0x51,0x52,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53,  // pushfq; rax rcx rdx r8-r11
        0x48,0x81,0xEC,0x80,0x00,0x00,0x00,                           // sub rsp,0x80
        0xF3,0x0F,0x7F,0x4C,0x24,0x20,0xF3,0x0F,0x7F,0x54,0x24,0x30,  // movdqu [rsp+0x20..0x60],xmm1-5
        0xF3,0x0F,0x7F,0x5C,0x24,0x40,0xF3,0x0F,0x7F,0x64,0x24,0x50,
        0xF3,0x0F,0x7F,0x6C,0x24,0x60,
        0x48,0x89,0xF9,0x48,0x89,0xDA,                                // rcx=character rdx=point
        0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xD0,                          // mov rax,helper; call rax
        0xF3,0x0F,0x6F,0x4C,0x24,0x20,0xF3,0x0F,0x6F,0x54,0x24,0x30,  // restore xmm1-5
        0xF3,0x0F,0x6F,0x5C,0x24,0x40,0xF3,0x0F,0x6F,0x64,0x24,0x50,
        0xF3,0x0F,0x6F,0x6C,0x24,0x60,
        0x48,0x81,0xC4,0x80,0x00,0x00,0x00,                           // add rsp,0x80
        0x41,0x5B,0x41,0x5A,0x41,0x59,0x41,0x58,0x5A,0x59,0x58,0x9D,  // pop r11-r8 rdx rcx rax; popfq
        0xFF,0x25,0,0,0,0,0,0,0,0,0,0,0,0};                           // jmp [rip] -> resume
    constexpr std::size_t kHelperAt=12+7+30+6+2;  // after the pushes, sub, xmm saves, args, 48 B8
    constexpr std::size_t kResumeAt=sizeof(cave)-8;
    static_assert(sizeof(cave)==kHelperAt+8+2+30+7+12+14,"cave layout");
    const auto helper=reinterpret_cast<std::uintptr_t>(&VerticalContactMaxImpulse);
    const auto resume=reinterpret_cast<std::uintptr_t>(image+kMaxImpulseResumeAt);
    std::memcpy(cave+kHelperAt,&helper,sizeof(helper));
    std::memcpy(cave+kResumeAt,&resume,sizeof(resume));
    return AllocateNearCode(image+kMaxImpulseLoadAt,cave,sizeof(cave));
}

bool CapGiantContact() noexcept {
    auto** slot=reinterpret_cast<void**>(image+kCheckSupportSlot);
    if(!Matches(kVerticalContactAt,kVerticalContactCode,sizeof(kVerticalContactCode)))return false;
    if(*slot!=image+kCheckSupportFn)return false;
    void* cave=BuildMaxImpulseCave();
    if(!cave)return false;
    checkSupport=reinterpret_cast<CheckSupportFn>(image+kCheckSupportFn);
    if(!PatchVtableSlot(slot,image+kCheckSupportFn,reinterpret_cast<void*>(&CheckSupportHook))) {
        VirtualFree(cave,0,MEM_RELEASE);
        return false;
    }
    // The load (8 bytes) becomes a jump to the cave, which jumps back to kMaxImpulseResumeAt itself.
    if(edf::RedirectToThunk(image+kMaxImpulseLoadAt,kVerticalContactCode+(kMaxImpulseLoadAt-kVerticalContactAt),
                            kMaxImpulseResumeAt-kMaxImpulseLoadAt,cave,edf::Branch::kJump))return true;
    // The dt hook alone is harmless; leave it, but the unreached cave can go.
    VirtualFree(cave,0,MEM_RELEASE);
    return false;
}

// Diagnostic (debug only). The first probe showed every launch starts inside the hknp step: the game's
// final write (setLinVel at 0x6746B5) is under 3 m/s up, then the body comes back from the step at 8-16.
// This one keeps, per chassis body, the last frames of what the game wrote (linear 0x6746B5 and angular
// 0x6746C6, setAngVel 0x11B1760) next to what the step left (getLinVel 0x11B1300, getAngVel 0x11B1060),
// the body position (0x11B15B0, hknpBody+0x30) and its up axis (rotation column 1), and dumps them at the
// launch frame: whether the game-forced spin drives the hull into the ground before Havok pushes it out.
constexpr std::size_t kSetLinVel=0x11B18F0,kGetLinVel=0x11B1300;
constexpr std::size_t kSetAngVel=0x11B1760,kGetAngVel=0x11B1060,kGetPosition=0x11B15B0;
constexpr std::size_t kFinalLinSite=0x6746B5,kFinalAngSite=0x6746C6;
constexpr float kLaunchSpeed=3.0f;   // m/s up out of the step
constexpr float kLaunchJump=3.0f;    // m/s more than the game wrote before it
constexpr int kFrames=12;

using SetVecFn=std::uintptr_t(*)(void*,const float*);
using GetVecFn=const float*(*)(void*);
using GetVecOutFn=const float*(*)(void*,float*);

struct Frame { ULONGLONG t; float pos[3],up[3],physLin[3],physAng[3],outLin[3],outAng[3]; };
struct Track { void* body; int next; ULONGLONG dumped; Frame f[kFrames]; };
Track tracks[8]{};

Track& TrackOf(void* body) noexcept {
    for(Track& t:tracks)if(t.body==body)return t;
    static unsigned victim=0;
    Track& t=tracks[victim++%8];
    t=Track{};
    t.body=body;
    return t;
}

void Copy3(float* to,const float* from) noexcept { to[0]=from[0]; to[1]=from[1]; to[2]=from[2]; }

void DumpTrack(const Track& t) noexcept {
    Log("VELPROBE2 launch w=%p (oldest first)",t.body);
    for(int i=0;i<kFrames;++i) {
        const Frame& f=t.f[(t.next+i)%kFrames];
        if(!f.t)continue;
        Log("VELPROBE2 t=%llu pos=(%.2f %.2f %.2f) up=(%.2f %.2f %.2f) phys=(%.2f %.2f %.2f) ang=(%.2f %.2f %.2f)"
            " out=(%.2f %.2f %.2f) outAng=(%.2f %.2f %.2f)",static_cast<unsigned long long>(f.t),
            f.pos[0],f.pos[1],f.pos[2],f.up[0],f.up[1],f.up[2],f.physLin[0],f.physLin[1],f.physLin[2],
            f.physAng[0],f.physAng[1],f.physAng[2],f.outLin[0],f.outLin[1],f.outLin[2],
            f.outAng[0],f.outAng[1],f.outAng[2]);
    }
}

void DumpNeighbors(void* wrapper,const float* at) noexcept;

void RecordLin(void* body,const float* v) noexcept {
    __try {
        if(body && v) {
            Track& t=TrackOf(body);
            const Frame& last=t.f[(t.next+kFrames-1)%kFrames];
            Frame& f=t.f[t.next];
            f=Frame{};
            f.t=GameMs();
            const float* pos=reinterpret_cast<GetVecFn>(image+kGetPosition)(body);
            Copy3(f.pos,pos);
            Copy3(f.up,pos-0x30/4+0x10/4);   // rotation column 1 of the body transform
            Copy3(f.physLin,reinterpret_cast<GetVecFn>(image+kGetLinVel)(body));
            alignas(16) float ang[4]{};
            Copy3(f.physAng,reinterpret_cast<GetVecOutFn>(image+kGetAngVel)(body,ang));
            Copy3(f.outLin,v);
            t.next=(t.next+1)%kFrames;
            if(last.t && f.physLin[1]>kLaunchSpeed && f.physLin[1]-last.outLin[1]>kLaunchJump
               && f.t-t.dumped>2000) {
                t.dumped=f.t;
                DumpTrack(t);
                DumpNeighbors(body,f.pos);
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

void FinalAngProbe(void* body,const float* w) noexcept {
    __try {
        if(body && w)for(Track& t:tracks)
            if(t.body==body)Copy3(t.f[(t.next+kFrames-1)%kFrames].outAng,w);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

// Car/tank chassis vs rubble. The launch probe named what throws the tank: at the launch step the hull
// (quality 7, already welded with look-ahead) sat over dynamic rubble -- debris-preset bodies (quality 1)
// lying under its sides -- and one step turned 5 m/s forward into 5 m/s up. A light body wedged between
// the static ground and a heavy hull is pushed out of both, and the solver hands the hull the push.
// hknp has the answer built in and registered by default: hknpMassChangerModifier (vtable 0x17E8B58,
// added at 0xE838E4 for body/material flag ENABLE_MASS_CHANGER 0x800000). Its Jacobian hook (0xDD4070)
// fires when one material of the pair is MASS_CHANGER_DEBRIS (category byte +0x30 == 1) and neither
// body is STATIC; with f = the other material's massChangerHeavyObjectFactor (+0x32, hkHalf = the top 16
// bits of a float) and a = (f-1)/(f+1) it scales the debris' inverse mass by 1+a and the other's by 1-a.
// Every stock material is IGNORE with f = 1 (ctor 0xDD0270), so nothing ever used it. Here: the chassis
// body carries the flag, its material is HEAVY with f = kHeavyFactor, and the rubble near it gets the
// DEBRIS category on its material -- debris against anything else keeps the other side's f = 1, i.e.
// stock behaviour.
// Materials: the body manager (world+0x20, = iface+8) returns its library from vtable slot 5
// ([mgr+0x900]); materials at [lib+0x48], 0x50 each, indexed by the body's u16 at +0x8A (0xE67C24).
constexpr std::size_t kWrapperId=0xF0,kWrapperWorld=0x100,kWorldOf=0x58,kWorldIface=0x18,kIfaceBodies=0x20;
constexpr std::size_t kBodyQuality=0x89,kBodyMaterial=0x8A,kBodyFlags=0x54;
constexpr std::size_t kMgrLibrary=0x900,kLibMaterials=0x48,kLibMaterialCount=0x50,kMaterialStride=0x50;
constexpr std::size_t kMatFlags=0x14,kMatCategory=0x30,kMatHeavyFactor=0x32;
constexpr std::uint32_t kFlagMassChanger=0x800000;
constexpr std::uint8_t kCategoryDebris=rubble::kCategoryDebris,kCategoryHeavy=2;
constexpr std::uint16_t kHeavyFactor=0x42C8;   // 100.0f: the hull keeps 1-a = 2% of a rubble push

struct ChassisWorld {
    unsigned char* iface;
    unsigned char* body;
    unsigned char* materials;
    std::int32_t materialCount;
};

bool ChassisOf(void* wrapper,ChassisWorld& out) noexcept {
    const auto* worldWrapper=At<unsigned char*>(wrapper,kWrapperWorld);
    auto* world=worldWrapper ? At<unsigned char*>(worldWrapper,kWorldOf) : nullptr;
    if(!world)return false;
    unsigned char* const iface=world+kWorldIface;
    const unsigned char* const mgr=iface+8;
    if(At<const void*>(mgr,0)!=image+kBodyManagerVtable)return false;
    const std::uint32_t id=At<std::uint32_t>(static_cast<unsigned char*>(wrapper),kWrapperId);
    if((id&0xFFFFFF)>=At<std::uint32_t>(mgr,0x20))return false;
    auto* body=At<unsigned char*>(mgr,0x18)+std::size_t{id&0xFFFFFF}*kBodyStride;
    if(At<std::uint32_t>(body,0x50)!=id)return false;
    const auto* library=At<const unsigned char*>(mgr,kMgrLibrary);
    if(!library)return false;
    out=ChassisWorld{iface,body,At<unsigned char*>(library,kLibMaterials),At<std::int32_t>(library,kLibMaterialCount)};
    return out.materials && out.materialCount>0;
}

unsigned char* MaterialOf(const ChassisWorld& w,const unsigned char* body) noexcept {
    const std::uint16_t id=At<std::uint16_t>(body,kBodyMaterial);
    return id<w.materialCount ? w.materials+std::size_t{id}*kMaterialStride : nullptr;
}

std::atomic<int> massLogs{0};

bool MassLog() noexcept { return massLogs.fetch_add(1,std::memory_order_relaxed)<32; }

void MarkHeavy(const ChassisWorld& w) noexcept {
    unsigned char* const body=w.body;
    const std::uint32_t flags=At<std::uint32_t>(body,kBodyFlags);
    if((flags&kBodyFlagsMotionMask)!=kBodyFlagDynamic)return;
    if(!(flags&kFlagMassChanger))Put<std::uint32_t>(body,kBodyFlags,flags|kFlagMassChanger);
    unsigned char* const material=MaterialOf(w,body);
    if(!material)return;
    const std::uint8_t category=At<std::uint8_t>(material,kMatCategory);
    if(category==kCategoryHeavy)return;
    if(category==kCategoryDebris) {
        if(MassLog())Log("PHYSICS chassis material %u is DEBRIS (shared with rubble): left alone",
                         At<std::uint16_t>(body,kBodyMaterial));
        return;
    }
    if(MassLog())
        Log("PHYSICS chassis body %08X material %u: HEAVY factor 100 (was category %u factor %04X flags %08X)",
            At<std::uint32_t>(body,0x50),At<std::uint16_t>(body,kBodyMaterial),category,
            At<std::uint16_t>(material,kMatHeavyFactor),At<std::uint32_t>(material,kMatFlags));
    Put<std::uint16_t>(material,kMatHeavyFactor,kHeavyFactor);
    Put<std::uint32_t>(material,kMatFlags,At<std::uint32_t>(material,kMatFlags)|kFlagMassChanger);
    Put<std::uint8_t>(material,kMatCategory,kCategoryHeavy);
}

// The probe's (creep_probe.h kHeavy): the hull and its material as the game made them (every stock material: ctor 0xDD0270).
void UnmarkHeavy(const ChassisWorld& w) noexcept {
    const std::uint32_t flags=At<std::uint32_t>(w.body,kBodyFlags);
    if(flags&kFlagMassChanger)Put<std::uint32_t>(w.body,kBodyFlags,flags&~kFlagMassChanger);
    unsigned char* const material=MaterialOf(w,w.body);
    if(!material || At<std::uint8_t>(material,kMatCategory)!=kCategoryHeavy)return;
    Put<std::uint16_t>(material,kMatHeavyFactor,0x3F80);   // 1.0f
    Put<std::uint32_t>(material,kMatFlags,At<std::uint32_t>(material,kMatFlags)&~kFlagMassChanger);
    Put<std::uint8_t>(material,kMatCategory,0);
}

// The debris-preset bodies around the chassis noted since the last pass (rubble_pass.h): their materials become
// DEBRIS, once per material; a chassis' own material is never touched by its own test. `w`: the chassis stepping now,
// whose world was read this step.
rubble::Window rubbleWindow{};

// The room's origin moved (origin_shift.h): the chassis noted for the next pass (the bodies it tests are moved already)
// and the launch log's frames.
OriginShiftHook originShift([](const float* off) noexcept {
    for(int i=0;i<rubbleWindow.n;++i)AddOffset(rubbleWindow.c[i].at,off);
    for(Track& t:tracks)if(t.body)for(Frame& f:t.f)if(f.t)AddOffset(f.pos,off);
});

void MarkRubble(const ChassisWorld& w,std::uint64_t now) noexcept {
    rubble::Pass(rubbleWindow,At<const unsigned char*>(w.iface,kIfaceBodies),At<std::int32_t>(w.iface,kIfaceBodies+8),
                 w.materials,w.materialCount,now,[](const unsigned char* b,const unsigned char* material) noexcept {
        if(MassLog())
            Log("PHYSICS rubble body %08X material %u: DEBRIS (factor %04X flags %08X)",At<std::uint32_t>(b,0x50),
                At<std::uint16_t>(b,kBodyMaterial),At<std::uint16_t>(material,kMatHeavyFactor),
                At<std::uint32_t>(material,kMatFlags));
    });
}

// This chassis noted for the next pass, the pass run when due (or now, the window being full).
void NoteRubble(const void* wrapper,const ChassisWorld& w) noexcept {
    const std::uint64_t now=GetTickCount64();
    const float* at=reinterpret_cast<const float*>(w.body+0x30);
    const std::uint16_t own=At<std::uint16_t>(w.body,kBodyMaterial);
    if(!rubble::Note(rubbleWindow,w.iface,wrapper,at,own,now)) {
        MarkRubble(w,now);
        rubble::Note(rubbleWindow,w.iface,wrapper,at,own,now);
    }
    if(rubble::Due(rubbleWindow,now))MarkRubble(w,now);
}

bool heavyChassis;
bool probeChassisVelocity;
bool probeChassisSpin;
bool qualityChassis;   // body_quality.cpp: the chassis' body quality (ini BodyQualityUpgrade)
bool sidecarLevel;

void HeavyChassis(void* wrapper) noexcept {
    __try {
        ChassisWorld w{};
        if(!wrapper || !ChassisOf(wrapper,w))return;
        if(creep::Off(creep::kHeavy)){UnmarkHeavy(w);return;}
        MarkHeavy(w);
        NoteRubble(wrapper,w);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

// At the launch frame: every body of the chassis' world within kNeighborRadius of it that is not STATIC
// (rubble, debris, another vehicle), with flags, quality and material (id, category, heavy factor).
constexpr float kNeighborRadius=12.0f;

void DumpNeighbors(void* wrapper,const float* at) noexcept {
    __try {
        ChassisWorld w{};
        if(!ChassisOf(wrapper,w))return;
        const auto* bodies=At<const unsigned char*>(w.iface,kIfaceBodies);
        const std::int32_t count=At<std::int32_t>(w.iface,kIfaceBodies+8);
        int statics=0;
        for(std::int32_t i=0;i<count && i<0x40000;++i) {
            const unsigned char* b=bodies+std::size_t(i)*kBodyStride;
            const std::uint32_t id=At<std::uint32_t>(b,0x50);
            if((id&0xFFFFFF)!=std::uint32_t(i))continue;
            const float* p=reinterpret_cast<const float*>(b+0x30);
            const float dx=p[0]-at[0],dy=p[1]-at[1],dz=p[2]-at[2];
            if(dx*dx+dy*dy+dz*dz>kNeighborRadius*kNeighborRadius)continue;
            const std::uint32_t flags=At<std::uint32_t>(b,kBodyFlags);
            if(flags&1){++statics;continue;}
            const unsigned char* material=MaterialOf(w,b);
            Log("VELPROBE2 near %08X%s flags=%08X q=%u mat=%u cat=%u f=%04X d=(%.2f %.2f %.2f)",id,
                b==w.body ? " (self)" : "",flags,At<std::uint8_t>(b,kBodyQuality),At<std::uint16_t>(b,kBodyMaterial),
                material ? unsigned{At<std::uint8_t>(material,kMatCategory)} : 255u,
                material ? unsigned{At<std::uint16_t>(material,kMatHeavyFactor)} : 0u,dx,dy,dz);
        }
        Log("VELPROBE2 near: %d static bodies within %.0f m",statics,kNeighborRadius);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

std::uintptr_t ChassisSetLinVel(void* body,const float* v) noexcept {
    if(heavyChassis)HeavyChassis(body);
    if(qualityChassis)BodyQualityChassis(body);
    if(probeChassisVelocity)RecordLin(body,v);
    return reinterpret_cast<SetVecFn>(image+kSetLinVel)(body,v);
}

bool RedirectChassisLinVel() noexcept {
    static bool redirected=false;
    bool changed=false;
    if(!redirected)redirected=RedirectCall(image+kFinalLinSite,image+kSetLinVel,
                                           reinterpret_cast<void*>(&ChassisSetLinVel),changed);
    return redirected;
}

// The car step's final spin write (0x6746C6: setAngVel(veh+0x1698 body, the spin it worked out)): a sidecar bike's
// roll part replaced (sidecar.cpp SidecarLevel, on a copy: the step's own vector is left as it was), then the debug
// probe's record, then the game's setAngVel with what it was handed.
std::uintptr_t ChassisSetAngVel(void* body,const float* w) noexcept {
    alignas(16) float spin[4]={0.0f,0.0f,0.0f,0.0f};
    const float* out=w;
    if(sidecarLevel && body && w) {
        __try { Copy3(spin,w); spin[3]=w[3]; SidecarLevel(body,spin); out=spin; } __except(EXCEPTION_EXECUTE_HANDLER){out=w;}
    }
    if(probeChassisSpin)FinalAngProbe(body,out);
    return reinterpret_cast<SetVecFn>(image+kSetAngVel)(body,out);
}

bool RedirectChassisAngVel() noexcept {
    static bool redirected=false;
    bool changed=false;
    if(!redirected)redirected=RedirectCall(image+kFinalAngSite,image+kSetAngVel,
                                           reinterpret_cast<void*>(&ChassisSetAngVel),changed);
    return redirected;
}

bool HeavyVehicleChassis() noexcept {
    if(!RedirectChassisLinVel())return false;
    heavyChassis=true;
    return true;
}

int ProbeVehicleVelocity() noexcept {
    int done=0;
    if(RedirectChassisLinVel()) {
        probeChassisVelocity=true;
        ++done;
    }
    if(RedirectChassisAngVel()) {
        probeChassisSpin=true;
        ++done;
    }
    return done;
}
}  // namespace

bool InstallPhysics() noexcept {
    const bool welded=Cfg().vehicleWelding && WeldVehicleChassis();
    const bool chassis=Cfg().vehicleWelding && HeavyVehicleChassis();
    const bool capped=Cfg().giantContactCap && CapGiantContact();
    if(Cfg().debug)Log("PHYSICS velocity probes=%d",ProbeVehicleVelocity());
    sidecarLevel=Cfg().sidecar && RedirectChassisAngVel();
    qualityChassis=InstallBodyQuality() && RedirectChassisLinVel();   // installed always: the ini switch is live
    Log("PHYSICS vehicleWelding heli=%d chassis=%d giantContactCap=%d (config %d/%d)",welded,chassis,capped,
        Cfg().vehicleWelding,Cfg().giantContactCap);
    return welded || chassis || capped || sidecarLevel || qualityChassis;
}

bool SidecarLevelHooked() noexcept { return sidecarLevel; }
}  // namespace crew
