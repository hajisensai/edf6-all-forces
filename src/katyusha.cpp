// The Katyusha's launcher pose (docs/manual 喀秋莎; tools/make_katyusha.py, pylib/katyusha_model.py; autoturret/docs/
// re-notes.md "The Katyusha's camera and pose").
//  - The camera. A Vehicle402_Rocket rider aims the launcher with the seat's aim (VehicleWeaponAim, seat+0xE0: the
//    stick turns its yaw / pitch axes, 0x5FD948 -> +0x2AA0 -> slot 2 0x5FBDA0), and the camera follows those axes: when
//    EDF6AutoTurret steered the axes onto the rockets' high arc (75..79 deg, the user's log 2026-10-05 18:36) the
//    player stared at the sky. So the axes stay the player's (EDF6AutoTurret leaves a lofted launcher the player rides
//    alone: PlayerLofted), the player looks at a ground point as in any vehicle, and only the launcher's bone is
//    lifted onto the arc that lands there (LauncherFrame works out the elevation from where the camera looks:
//    launcher.cpp LoftWant). The weapon fires along that bone (vehicle_weapon_setting Rocketcannon_main: the muzzles'
//    rows are the bone's, 0x633DD0), so the rockets and the impact cross follow it.
//  - Where. The class's slot 45 (0x5FD980) poses the launcher (0x5FDDA0: the turntable's yaw and the launcher's pitch
//    from the axes, 0x661C00 / 0x661810; the prop turned by the launcher's elevation) and then builds the model's world
//    matrices from the bones' locals (0x1100B90 -> 0x1100010: world = local x parent's world, bones in order). The
//    call at 0x5FD99C is detoured here: the stock pose runs, then the launcher's local (held elevation) and the ram's
//    two locals are written, and the world matrices are built from them as usual.
//  - The ram. The Naegling's prop is one bone turned by the launcher's elevation about the cylinder's pivot: its eye
//    leaves the launcher past ~52 deg and hangs 1.3 m off it at 80 (pylib/katyusha_model.py ram_report). The model
//    gives the rod a bone of its own (kRod, at the eye); both are turned by the angle the line from the cylinder's
//    pivot to the eye (fixed on the launcher) has turned since bind: the cylinder stays on the turntable, the eye on
//    the launcher, the rod slides in the cylinder (pylib/katyusha_model.py ram_pose / check_ram are this, offline).
//  - The rockets. Each of the rack's 16 has a bone of its own (pylib/katyusha_model.py ROCKET_BONES, under the launcher)
//    and the weapon fires rocket k's muzzle for the k-th round of a salvo; katyusha_rack.h reads from the launcher's
//    state which are on their rails (Rack): a fired one is shrunk to its bone's joint (its local's rotation rows times
//    0, as sazabi.cpp hides the rifle), one being loaded sits short of its stop along the rail. Every Katyusha posed
//    here does it, a player's or an NPC crew's. Network replay decrements the same ammunition count as local firing
//    (0x69820E); it does not count burstLeft, so rails follow the native ammunition/muzzle count instead.
//  - The cab (test site #36: 「让喀秋莎的向前射角限制一下，他不应该穿过车头设计」). The rails sit on the bed, lower than the
//    cab ahead of them, and the hinge's stops are 0..80 deg whichever way the turntable points: pointed over the cab
//    low, the rockets flew out through it. The launcher is posed no lower than the floor over the cab at the
//    turntable's azimuth (common/edf/katyusha_cab.h CabFloor, measured on the model): the stock pose too, so the
//    player's Katyusha, an NPC crew's and a remote player's all fire over the cab (the rounds leave along this bone).
//    The azimuth is the turntable's: the stock 0x661C00 (called by 0x5FDDA0 with the turntable, +0x2AC8, on the body
//    bone, +0x2AC4) has just written its world rows; its forward is read in the body bone's.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "objref.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "launchers.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "body506.h"
#include "katyusha_rack.h"
#include "layout.h"
#include "memory.h"
#include "edf/katyusha_cab.h"
#include "edf/weapon.h"
#include <cmath>
#include <cstring>
#include <cwchar>

namespace crew {
namespace {
constexpr unsigned kPoseCall=0x5FD99C,kPose=0x5FDDA0;
const unsigned char kPoseCallCode[]={0xE8,0xFF,0x03,0x00,0x00};   // call 0x5FDDA0 (rel32 0x3FF from 0x5FD9A1)
// The model's skeleton (*(veh+0xEE0)): bone records at +0x58 (stride 0xD0), the last index at +0x68, a record's bind
// local matrix at +0x20 (0x661865..0x66189F reads the launcher's there).
constexpr std::size_t kSkeleton=0x0,kSkeletonBones=0x58,kSkeletonLast=0x68,kSkeletonStride=0xD0,kSkeletonLocal=0x20;
// pylib/katyusha_model.py RAM_ROD; the stock bones the pose touches.
const wchar_t kRod[]=L"edf6vc_ram_rod";
const wchar_t kMain[]=L"Rocketcannon_main";
const wchar_t kBase[]=L"Rocketcannon_base";   // the turntable (0x5FDDA0: +0x2AC8)
const wchar_t kBody[]=L"body";                // what it turns on (+0x2AC4)
const wchar_t kProp[]=L"Rocketcannon_prop";
// pylib/katyusha_model.py ROCKET_BONES: edf6vc_rkt_01..16, rocket k fired by the salvo's k-th round.
const wchar_t kRocketBone[]=L"edf6vc_rkt_";
// The launcher weapon's state katyusha_rack.h reads (its file comment: where each is written).
constexpr std::size_t kWeaponCapacity=0x248,kWeaponWait=0xE0C,kWeaponInterval=0x36C,
                      kWeaponReloadTime=0x20C,kWeaponReloadLeft=0xE68;
// How fast the launcher is lifted to the elevation LauncherFrame asks for, rad/s: the stock turret's own pitch rate
// (about 1.1 rad/s, autoturret/docs/re-notes.md). A request older than kWantMs is gone (the player got out).
constexpr float kLoftRate=1.1f;
constexpr ULONGLONG kWantMs=200;
constexpr ULONGLONG kStaleMs=2000;   // a launcher not posed this long is gone: its slot is free
constexpr int kMaxRacks=16;

using PoseFn=void(__fastcall*)(void*);
PoseFn stockPose=nullptr;
bool poseOk=false;

struct Rack {
    ObjRef ref;
    ULONGLONG seen;
    const void* bones;             // the bone array the records are in (looked up again when it changes)
    unsigned char *main,*prop,*rod;   // nullptr rod: its bones unreadable: left stock
    unsigned char *base,*body;        // the turntable and the bone it turns on (the azimuth)
    float mainBind[16],propBind[16],rodBind[16];
    unsigned char* rocket[rack::kRockets];   // the rockets' records (rockets false: a model without them, left stock)
    float rocketBind[rack::kRockets][16];
    bool rockets;
    bool aim;                      // LauncherFrame's request: hold the launcher at `want`
    float want;
    ULONGLONG wantAt;
    bool held;                     // the launcher is held off its stock pose, at `elev`
    float elev,stock,ramTurn,ramLength;
    float azimuth,floor;           // the turntable's azimuth on the body and the launcher's floor there (CabFloor)
};
Rack racks[kMaxRacks]{};
SRWLOCK rackLock=SRWLOCK_INIT;

float Clamp1(float v) noexcept { return v<-1.0f ? -1.0f : v>1.0f ? 1.0f : v; }

// Rack `v` is in: a new one in a free slot (or a gone vehicle's at the same address, or a stale one's). Under rackLock.
Rack* RackOf(const void* v,ULONGLONG ms,bool make) noexcept {
    Rack* slot=nullptr;
    for(auto& r:racks) {
        if(r.ref.Is(v))return &r;
        if(!slot && (!r.ref || r.ref.obj==v || ms-r.seen>kStaleMs))slot=&r;
    }
    if(!make || !slot)return nullptr;
    *slot=Rack{};slot->ref=ObjRef::Of(v);slot->seen=ms;
    return slot;
}

// Bone record `rec`'s bind local matrix from the model's skeleton (the stock writes the launcher's and the prop's
// locals every frame, so the instance's own are posed ones).
bool SkeletonBind(const unsigned char* inst,const unsigned char* bones,const unsigned char* rec,float* out) noexcept {
    const auto skeleton=At<const unsigned char*>(inst,kSkeleton);
    if(!Readable(skeleton,kSkeletonLast+4))return false;
    const auto index=static_cast<std::int32_t>((rec-bones)/static_cast<std::ptrdiff_t>(kBoneStride));
    const auto records=At<const unsigned char*>(skeleton,kSkeletonBones);
    if(index<0 || index>At<std::int32_t>(skeleton,kSkeletonLast))return false;
    const unsigned char* at=records+static_cast<std::size_t>(index)*kSkeletonStride+kSkeletonLocal;
    if(!Readable(at,64))return false;
    std::memcpy(out,at,64);
    for(int i=0;i<16;++i)if(!std::isfinite(out[i]))return false;
    return true;
}

// The records and binds of v's launcher, prop and rod, looked up when its bone array is new. False: not ours.
bool Resolve(Rack& r,const unsigned char* v) noexcept {
    const unsigned char* inst=v+kModelInst506;
    const auto bones=At<const unsigned char*>(inst,kInstBones506);
    if(!bones)return false;
    if(bones==r.bones)return r.rod!=nullptr;
    r.bones=bones;r.held=false;r.rockets=false;
    r.rod=BoneRecord506(inst,kRod);
    r.main=BoneRecord506(inst,kMain);
    r.prop=BoneRecord506(inst,kProp);
    r.base=BoneRecord506(inst,kBase);
    r.body=BoneRecord506(inst,kBody);
    if(!r.rod || !r.main || !r.prop || !r.base || !r.body || !SkeletonBind(inst,bones,r.main,r.mainBind) || !SkeletonBind(inst,bones,r.prop,r.propBind)
       || !SkeletonBind(inst,bones,r.rod,r.rodBind)) {
        if(r.rod)Log("KATYUSHA v=%p: its bones or their binds unreadable (main=%p prop=%p base=%p body=%p): the stock pose",v,r.main,
                     r.prop,r.base,r.body);
        r.rod=nullptr;
        return false;
    }
    r.rockets=true;
    for(int k=0;k<rack::kRockets && r.rockets;++k) {
        wchar_t name[16];
        swprintf_s(name,L"%ls%02d",kRocketBone,k+1);
        r.rocket[k]=BoneRecord506(inst,name);
        r.rockets=r.rocket[k] && SkeletonBind(inst,bones,r.rocket[k],r.rocketBind[k]);
    }
    Log("KATYUSHA v=%p: launcher, cylinder and rod bones found; %s",v,r.rockets ? "16 rockets" : "no rocket bones (an older model): the rack stays as it is");
    return true;
}

// The launcher weapon of `v` (its holder marked kMarkKatyusha: the Katyusha's own, common/edf/weapon.h), or nullptr.
const unsigned char* LoftedWeapon(const unsigned char* v) noexcept {
    const auto holders=At<const unsigned char*>(v,kHolders);
    const auto count=At<std::uint64_t>(v,kHolderCount);
    if(!holders || !count || count>16 || !Readable(holders,count*kHolderStride))return nullptr;
    for(std::uint64_t i=0;i<count;++i) {
        const auto w=At<const unsigned char*>(holders+i*kHolderStride,kHolderWeapon);
        if(Readable(w,kWeaponReloadLeft+4) && At<std::int32_t>(w,edf::kWeaponMark)==edf::kMarkKatyusha)return w;
    }
    return nullptr;
}

// Each rocket's local from its bind: shrunk to its joint off the rack, short of its stop along the rail being loaded
// (the bone's axes are the launcher's: its local z is the rail). No launcher weapon: the rack full.
void Rockets(Rack& r,const unsigned char* v) noexcept {
    float on[rack::kRockets];
    const unsigned char* w=LoftedWeapon(v);
    if(w) {
        const rack::Launcher state{At<std::int32_t>(w,kWeaponAmmo),At<std::int32_t>(w,kWeaponCapacity),
                                   At<float>(w,kWeaponWait),At<std::int32_t>(w,kWeaponInterval),
                                   At<std::int32_t>(w,kWeaponReloadTime),At<std::int32_t>(w,kWeaponReloadLeft)};
        rack::Rockets(state,on);
    } else {
        for(float& x:on)x=1.0f;
    }
    for(int k=0;k<rack::kRockets;++k) {
        float local[16];
        std::memcpy(local,r.rocketBind[k],sizeof local);
        if(on[k]<=0.0f)for(int i=0;i<12;++i)local[i]=0.0f;
        else local[14]-=(1.0f-on[k])*rack::kLoad;
        std::memcpy(r.rocket[k]+kBoneLocal506,local,sizeof local);
    }
}

// `rows` (a 4x4's three rotation rows, row vectors) times the turn `d` rad about the parent's X, the far (backward)
// end rising: x -> x, y -> (0, cos, sin), z -> (0, -sin, cos) (pylib/katyusha_model.py ram_turn). The launcher's nose
// rising by e is RamTurn(-e).
void RamTurn(const float* rows,float d,float* out) noexcept {
    const float c=std::cos(d),s=std::sin(d);
    for(int i=0;i<3;++i) {
        const float* r=rows+i*4;
        out[i*4+0]=r[0];out[i*4+1]=r[1]*c-r[2]*s;out[i*4+2]=r[1]*s+r[2]*c;out[i*4+3]=r[3];
    }
}

// The rod's eye where the launcher's local `main` puts it (in the turntable's frame): its bind offset from the
// launcher's pivot taken into the launcher's bind frame, then out through `main`.
void EyeNow(const Rack& r,const float* main,float* eye) noexcept {
    const float* b=r.mainBind;
    const float d[3]={r.rodBind[12]-b[12],r.rodBind[13]-b[13],r.rodBind[14]-b[14]};
    float q[3];
    for(int i=0;i<3;++i)q[i]=d[0]*b[i*4]+d[1]*b[i*4+1]+d[2]*b[i*4+2];   // x bind rotation's transpose
    for(int c=0;c<3;++c)eye[c]=q[0]*main[c]+q[1]*main[4+c]+q[2]*main[8+c]+main[12+c];
}

// The ram's angle from the cylinder's pivot to `eye`, rad up from the turntable's backward (ram_angle).
float RamAngle(const float* pivot,const float* eye) noexcept { return std::atan2(eye[1]-pivot[1],-(eye[2]-pivot[2])); }

// The turntable's azimuth on the body (rad, atan2(across, ahead): 0 over the cab, positive towards the model's +x): its
// world forward (row 2) in the body bone's world rows, both as the stock pose just left them (the file comment).
float Azimuth(const Rack& r) noexcept {
    const float* f=reinterpret_cast<const float*>(r.base+kBoneWorld506)+8;
    const float* b=reinterpret_cast<const float*>(r.body+kBoneWorld506);
    return std::atan2(f[0]*b[0]+f[1]*b[1]+f[2]*b[2],f[0]*b[8]+f[1]*b[9]+f[2]*b[10]);
}

// The launcher held at r.elev, eased toward what LauncherFrame wants (or back to the stock pose when nothing is wanted;
// once there it is left to the stock pose again), and never under the floor over the cab at the turntable's azimuth
// (held there, the stock pose too, whenever it would go lower: at once, not eased, as the turntable turns over the
// cab). Its local is written when held.
void Launcher(Rack& r,ULONGLONG ms) noexcept {
    float* local=reinterpret_cast<float*>(r.main+kBoneLocal506);
    r.stock=std::asin(Clamp1(local[9]));   // the stock pose's forward (row 2), its rise on the turntable
    r.azimuth=Azimuth(r);
    r.floor=edf::katyusha::CabFloor(r.azimuth);
    const bool aim=r.aim && ms-r.wantAt<=kWantMs;
    if(!aim && !r.held && r.stock>=r.floor)return;
    if(!r.held){r.held=true;r.elev=r.stock;}
    const float step=kLoftRate/60.0f,target=aim ? r.want : r.stock;
    r.elev=edf::katyusha::StepElevation(r.elev,target,step,r.floor);
    if(!aim && r.stock>=r.floor && std::fabs(r.elev-r.stock)<1e-4f){r.held=false;return;}
    float set[16];
    RamTurn(r.mainBind,-r.elev,set);
    std::memcpy(set+12,local+12,16);   // the stock's translation: the hinge's pivot
    std::memcpy(local,set,sizeof(set));
}

// The ram's two bones aimed at each other's pivot from the launcher's local as it is now.
void Ram(Rack& r) noexcept {
    const float* main=reinterpret_cast<const float*>(r.main+kBoneLocal506);
    const float* pivot=r.propBind+12;
    float eye[3];
    EyeNow(r,main,eye);
    const float turn=RamAngle(pivot,eye)-RamAngle(pivot,r.rodBind+12);
    if(!std::isfinite(turn))return;
    float prop[16],rod[16];
    RamTurn(r.propBind,turn,prop);std::memcpy(prop+12,r.propBind+12,16);
    RamTurn(r.rodBind,turn,rod);std::memcpy(rod+12,eye,12);rod[15]=1.0f;
    std::memcpy(r.prop+kBoneLocal506,prop,sizeof(prop));
    std::memcpy(r.rod+kBoneLocal506,rod,sizeof(rod));
    r.ramTurn=turn;
    r.ramLength=std::sqrt((eye[1]-pivot[1])*(eye[1]-pivot[1])+(eye[2]-pivot[2])*(eye[2]-pivot[2]));
}

void Pose(unsigned char* v) noexcept {
    const ULONGLONG ms=GameMs();
    AcquireSRWLockExclusive(&rackLock);
    Rack* r=RackOf(v,ms,false);
    // A slot only for the Katyusha's model (the rod bone): a stock Naegling is probed each frame and left stock.
    if(!r && BoneRecord506(v+kModelInst506,kRod))r=RackOf(v,ms,true);
    if(r) {
        r->seen=ms;
        if(Resolve(*r,v)){Launcher(*r,ms);Ram(*r);if(r->rockets)Rockets(*r,v);}
    }
    ReleaseSRWLockExclusive(&rackLock);
}

// The stock pose skips a dead vehicle (0x5FDDAB): so does this (the wreck's bones are the physics').
void __fastcall PoseHook(void* v) {
    stockPose(v);
    if(!Cfg().enabled)return;
    __try { if(!static_cast<unsigned char*>(v)[kDead])Pose(static_cast<unsigned char*>(v)); } __except(EXCEPTION_EXECUTE_HANDLER){}
}
}  // namespace

bool InstallKatyusha() noexcept {
    if(!Matches(kPoseCall,kPoseCallCode,sizeof(kPoseCallCode))) {
        Log("KATYUSHA pose call at %#x changed (another plugin?): the launcher keeps its stock pose (no loft, stock ram)",kPoseCall);
        return false;
    }
    unsigned char stub[14]={0xFF,0x25,0,0,0,0};   // jmp [rip] -> PoseHook
    const auto hook=reinterpret_cast<std::uintptr_t>(&PoseHook);
    std::memcpy(stub+6,&hook,8);
    unsigned char* const at=image+kPoseCall;
    void* const page=AllocateNearCode(at,stub,sizeof(stub));
    if(!page){Log("KATYUSHA no code page near EDF.dll: the stock pose");return false;}
    stockPose=reinterpret_cast<PoseFn>(image+kPose);
    const auto rel=static_cast<std::int32_t>(static_cast<unsigned char*>(page)-(at+5));
    unsigned char call[5]={0xE8,0,0,0,0};
    std::memcpy(call+1,&rel,4);
    poseOk=edf::PatchCode(at,kPoseCallCode,call,sizeof(call));
    if(!poseOk)VirtualFree(page,0,MEM_RELEASE);
    Log("KATYUSHA launcher pose hook=%d",poseOk);
    return poseOk;
}

void SetLauncherLoft(const void* vehicle,bool aim,float elevation) noexcept {
    const ULONGLONG ms=GameMs();
    AcquireSRWLockExclusive(&rackLock);
    if(Rack* r=RackOf(vehicle,ms,false)) {
        r->aim=aim && std::isfinite(elevation);
        r->want=elevation;r->wantAt=ms;
    }
    ReleaseSRWLockExclusive(&rackLock);
}

bool LauncherLoft(const void* vehicle,LoftReadout* out) noexcept {
    bool ok=false;
    AcquireSRWLockShared(&rackLock);
    for(const auto& r:racks) {
        if(!r.ref.Is(vehicle) || !r.rod)continue;
        *out=LoftReadout{r.held,r.held ? r.elev : r.stock,r.stock,r.ramTurn,r.ramLength,r.azimuth,r.floor};
        ok=true;
        break;
    }
    ReleaseSRWLockShared(&rackLock);
    return ok;
}

void ResetKatyushas() noexcept {
    AcquireSRWLockExclusive(&rackLock);
    for(auto& r:racks)r=Rack{};
    ReleaseSRWLockExclusive(&rackLock);
}
}  // namespace crew
