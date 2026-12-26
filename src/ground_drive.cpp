// The ground vehicles' real speed (ground_drive_logic.h computes it; docs/plans/feature-2026-12-01-ground-custom.md §3). EDF.dll
// TimeDateStamp 0x678CCB46 (docs/re/vehicle-top-speed-re.md):
//   CarBase (the tanks, 402 / 403 / 404 / 505 / 510 / 601 / 603: TankBase): the forward gear rows {speed, up, down, k} at
//   [+0x1760] (count +0x1770), the reverse row +0x1788, the gear index +0x1B24 (-1 reverse, -2 neutral); each frame
//   0x674074 reads the body's (+0x1698) Havok velocity (0x11B1300), its speed along the heading +0x1B00, and moves it
//   toward throttle x the row's speed by c x k (c the grounded share +0x1830). The setup (slot 46) scaled the rows once.
//   502_GroundRobo (the Depth Crawler): its setup writes its speed +0x17E8 (0x613106); each frame 0x614692 sets its wanted
//   velocity +0x1AC0 = +0x17E8 x the stick (+0x15F0) and moves its velocity +0x1AD0 toward it by a fixed 0.1.
// So: a tracked hull's rows scaled once to its physical top (TrackTop), its current row's k each frame the lerp that
// gains this frame's a(v) (TrackLerp); the walker's +0x17E8 each frame the setting that gains its a(v) (LegSetting).
// Every machine computes the same from the object's file: nothing to send.
#include "ground_drive.h"
#include "ground_drive_logic.h"
#include "config.h"
#include "creep_probe.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "exhaust_nozzles.h"
#include "memory.h"
#include "objref.h"
#include "plugin_log.h"
#include "room_preview_logic.h"
#include "scene.h"
#include "stores.h"
#include "vhud.h"
#include "weapon_mount.h"
#include <cmath>
#include <cstring>
#include <cwchar>
#include <unordered_map>

namespace crew {
namespace {
using grounddrive::Machine;
constexpr std::size_t kGearRows=0x1760,kGearCount=0x1770,kReverseRow=0x1788,kGearIndex=0x1B24,kRow=0x10;
constexpr std::size_t kBody=0x1698,kHeading=0x1B00;
constexpr std::size_t kLegSpeed=0x17E8,kLegVelocity=0x1AD0;
constexpr unsigned kGetLinVel=0x11B1300;
// CarBase::slot5 (0x674B00, called by all tracked hulls via 0x680180): 0x674B65 mov rdx,rbx; mov rcx,rdi; call 0x630250.
// Running composite turret sync/hide right after 0x630250 guarantees 0x1100B90 has built current-frame worlds and all
// weapon holders / ragdoll physics have already read the real turret bone, while zeroing the stock turret subtree sticks
// through slot 3 rendering (0x680130).
constexpr unsigned kPostPoseSite=0x674B65,kPostPoseCall=0x674B6B,kVehicleBaseSlot5=0x630250;
constexpr unsigned char kPostPoseCode[]={0x48,0x8B,0xD3,0x48,0x8B,0xCF,0xE8,0xE0,0xB6,0xFB,0xFF};
constexpr std::size_t kMostRows=32;
using GetVecFn=const float*(*)(void*);
using VehicleSlot5Fn=void(__fastcall*)(void*,void*);

enum class Kind : std::uint8_t { none, tracked, legged };
struct Seen {
    ObjRef ref;
    Kind kind=Kind::none;   // none: not one of ours (remembered so it is asked once)
    float dryMass=0.0f;
    float top=0.0f;
    ULONGLONG frame=~0ULL;
    // Runtime composite turret (Hector EAO pattern): spawned when slot 0 weapon belongs to another stock tank turret.
    const wchar_t* turretBone=nullptr;
    wchar_t turretPath[96]{};
    ObjRef turret;
    bool turretTried=false;
    float crewKg=0.0f;   // its riders with their kit (stores.h SeatedCrewMass), and the machine carrying them
    Machine loaded;
    float stockK[kMostRows+1]{};   // each row's own k as the game made it, the reverse row's last
};
std::unordered_map<const void*,Seen> seen;
SRWLOCK seenLock=SRWLOCK_INIT;
ULONGLONG lastSweep=0;
bool postPoseInstalled=false;
void ReleaseTurret(Seen& s) noexcept;

bool Named(const char* name,std::initializer_list<const char*> names) noexcept {
    if(!name)return false;
    for(const char* n:names)if(!std::strcmp(name,n))return true;
    return false;
}
Kind KindOf(const unsigned char* v) noexcept {
    const char* cls=VehicleClassName(v);
    if(Named(cls,{"502_GroundRobo"}))return Kind::legged;
    if(Named(cls,{"402_Rocket","403_Tank","404_Tank","505_Tank","510_Maser","601_Tank","603_Flak"}))return Kind::tracked;
    return Kind::none;
}

// The rows scaled once to the physical top (each row's speed and its shift speeds by top / the stock top; the reverse
// row the same share: its stock ratio to the forward top kept). False: the table does not read.
bool ScaleRows(unsigned char* v,float top) noexcept {
    if(!Readable(v+kGearRows,kReverseRow+kRow-kGearRows))return false;
    auto* const rows=At<unsigned char*>(v,kGearRows);
    const std::size_t count=At<std::size_t>(v,kGearCount);
    if(!count || count>kMostRows || !Readable(rows,count*kRow))return false;
    const float stock=At<float>(rows+(count-1)*kRow,0);
    if(!std::isfinite(stock) || stock<=0.0f)return false;
    const float f=top/stock;
    const auto scale=[f](unsigned char* row) noexcept { for(int i=0;i<3;++i)Put<float>(row,4*i,At<float>(row,4*i)*f); };
    for(std::size_t i=0;i<count;++i)scale(rows+i*kRow);
    scale(v+kReverseRow);
    return true;
}

Seen* Take(unsigned char* v) noexcept {
    // Never evict a live vehicle: its gear table has already been scaled
    // and its composite turret must retain one owner for its lifetime.
    const auto frame=GameFrame();
    if(frame-lastSweep>=120) {
        lastSweep=frame;
        for(auto it=seen.begin();it!=seen.end();) {
            if(objref::Exists(it->second.ref)){++it;continue;}
            ReleaseTurret(it->second);
            it=seen.erase(it);
        }
    }
    auto& entry=seen[v];
    if(entry.ref.Is(v))return &entry;
    if(entry.ref){ReleaseTurret(entry);entry=Seen{};}
    Seen* free=&entry;
    free->ref=ObjRef::Of(v);
    const Kind kind=KindOf(v);
    std::size_t n=0;
    const wchar_t* file=kind==Kind::none ? nullptr : WeaponFile(v,&n);
    int hull=-1,engine=-1,weapon0=-1;
    if(!file || !grounddrive::IdentityOfFile(file,n,&hull,&engine,&weapon0))return free;   // kind none: not ours
    const Machine m=grounddrive::MachineOf(hull,engine);
    if(!grounddrive::Usable(m) || m.legged!=(kind==Kind::legged)) {
        Log("GROUNDDRIVE v=%p %.*ls: hull %ls on a %s class: left to its stock drive",static_cast<void*>(v),static_cast<int>(n),file,
            kGroundHulls[hull].token,VehicleClassName(v));
        return free;
    }
    free->dryMass=m.massKg;free->loaded=m;
    if(kind==Kind::tracked) {
        free->top=grounddrive::TrackTop(m);
        if(!ScaleRows(v,free->top)) {
            Log("GROUNDDRIVE v=%p %.*ls: its gear table (+0x%zX) does not read: left to its stock drive",static_cast<void*>(v),
                static_cast<int>(n),file,kGearRows);
            return free;
        }
        const wchar_t* const hullKey=roompreview::TurretKeyOfHull(hull);
        const wchar_t* const wantKey=roompreview::TurretKeyOfWeapon(weapon0);
        if(hullKey && wantKey && !roompreview::StartsWithI(hullKey,wantKey)) {
            free->turretBone=roompreview::HullTurretBone(hull);
            roompreview::detail::Join(free->turretPath,std::size(free->turretPath),
                                      {L"app:/object/edf6vc_turret_",wantKey,L".sgo"},true);
            Log("GROUNDDRIVE v=%p %ls: runtime composite turret %ls on bone %ls",static_cast<void*>(v),
                kGroundHulls[hull].token,wantKey,free->turretBone);
        }
    } else free->top=grounddrive::LegTop(m);
    if(kind==Kind::tracked) {
        const std::size_t count=At<std::size_t>(v,kGearCount);   // read by ScaleRows
        for(std::size_t i=0;i<count;++i)free->stockK[i]=At<float>(At<unsigned char*>(v,kGearRows)+i*kRow,0xC);
        free->stockK[kMostRows]=At<float>(v+kReverseRow,0xC);
    }
    free->kind=kind;
    Log("GROUNDDRIVE v=%p %.*ls: %ls + %ls, %.1f t, %.0f kW: top %.1f m/s (%.0f km/h)",static_cast<void*>(v),static_cast<int>(n),
        file,kGroundHulls[hull].token,kGroundEngines[engine].token,m.massKg*0.001f,m.powerW*0.001f,free->top,free->top*3.6f);
    return free;
}

void ReleaseTurret(Seen& s) noexcept {
    if(objref::Exists(s.turret)) {
        edf41c::DeleteObject(const_cast<void*>(s.turret.obj));
    }
    s.turret=ObjRef{};
}

// Main-thread turret spawn (GroundDriveInput): creates the EAO once so PostVehicleUpdate (which may run on an MT
// object-update worker) only poses an existing EAO and hides the hull's stock turret bone subtree.
void EnsureTurret(unsigned char* v,Seen& s) noexcept {
    if(!s.turretBone || !s.turretPath[0] || s.turretTried)return;
    const auto* const skel=v+weaponmount::kVehicleModel;
    if(!Readable(skel,0x28))return;
    auto* const bones=At<unsigned char*>(skel,0x10);
    const auto count64=At<std::int64_t>(skel,0x20);
    if(!bones || count64<=0 || count64>4096)return;
    const int count=static_cast<int>(count64);
    const auto nameOk=[](const wchar_t* nm) noexcept { return nm && Readable(nm,32); };
    const int bi=exhaust::BoneIndex(bones,count,s.turretBone,nameOk);
    if(bi<0)return;
    float m[16];
    std::memcpy(m,bones+static_cast<std::size_t>(bi)*exhaust::kRecStride+exhaust::kRecWorld,sizeof(m));
    for(float f:m)if(!std::isfinite(f))return;
    s.turretTried=true;
    if(void* obj=edf41c::CreateFromPath(m,s.turretPath))s.turret=ObjRef::Of(obj);
}

// Post-0x630250 (after slot 45 -> 0x1100B90 has built current-frame worlds and weapon muzzles have read the real bone):
// poses the replacement turret EAO onto the fresh ring bone world and zeros the stock turret subtree's world axes.
void SyncTurretPose(unsigned char* v,const Seen& s) noexcept {
    if(!s.turretBone || !objref::Exists(s.turret))return;
    const auto* const skel=v+weaponmount::kVehicleModel;
    if(!Readable(skel,0x28))return;
    auto* const bones=At<unsigned char*>(skel,0x10);
    const auto count64=At<std::int64_t>(skel,0x20);
    if(!bones || count64<=0 || count64>4096)return;
    const int count=static_cast<int>(count64);
    const auto nameOk=[](const wchar_t* nm) noexcept { return nm && Readable(nm,32); };
    const int bi=exhaust::BoneIndex(bones,count,s.turretBone,nameOk);
    if(bi<0)return;
    float m[16];
    std::memcpy(m,bones+static_cast<std::size_t>(bi)*exhaust::kRecStride+exhaust::kRecWorld,sizeof(m));
    for(float f:m)if(!std::isfinite(f))return;
    char* const obj=static_cast<char*>(const_cast<void*>(s.turret.obj));
    edf41c::DisableRagdoll(obj+edf41c::kEaoRagdoll);
    std::memcpy(obj+edf41c::kMatrixAt,m,sizeof(m));
    edf41c::ModelMatrix(obj,m);
    static constexpr float kZero[12]{};
    for(int b=0;b<count;++b) {
        int cur=b;
        bool inSub=false;
        for(int depth=0;cur>=0 && cur<count && depth<64;++depth) {
            if(cur==bi){inSub=true;break;}
            cur=At<std::int32_t>(bones+static_cast<std::size_t>(cur)*exhaust::kRecStride,exhaust::kRecParent);
        }
        if(inSub)std::memcpy(bones+static_cast<std::size_t>(b)*exhaust::kRecStride+exhaust::kRecWorld,kZero,sizeof(kZero));
    }
}

void __fastcall PostVehicleUpdate(void* vehicle,void* dt) {
    reinterpret_cast<VehicleSlot5Fn>(image+kVehicleBaseSlot5)(vehicle,dt);
    if(!postPoseInstalled || !vehicle || !Cfg().enabled)return;
    auto* const v=static_cast<unsigned char*>(vehicle);
    Seen copy{};
    bool sync=false;
    AcquireSRWLockShared(&seenLock);
    const auto it=seen.find(v);
    if(it!=seen.end() && it->second.ref.Is(v) && it->second.kind==Kind::tracked && it->second.turretBone && it->second.turret) {
        copy=it->second;
        sync=true;
    }
    ReleaseSRWLockShared(&seenLock);
    if(!sync)return;
    __try {
        if(!v[kDead])SyncTurretPose(v,copy);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

void Tracked(unsigned char* v,const Machine& m,const float* stockK) noexcept {
    const int gear=At<std::int32_t>(v,kGearIndex);
    if(gear==-2)return;   // neutral: the stock coast
    unsigned char* row=nullptr;
    if(gear==-1)row=v+kReverseRow;
    else {
        const std::size_t count=At<std::size_t>(v,kGearCount);
        if(gear<0 || static_cast<std::size_t>(gear)>=count)return;
        row=At<unsigned char*>(v,kGearRows)+static_cast<std::size_t>(gear)*kRow;
    }
    void* const body=At<void*>(v,kBody);
    if(!body || !Readable(row,kRow))return;
    if(creep::Off(creep::kDrive)){Put<float>(row,0xC,stockK[gear==-1 ? kMostRows : static_cast<std::size_t>(gear)]);return;}   // the probe's (creep_probe.h)
    const float* lin=reinterpret_cast<GetVecFn>(image+kGetLinVel)(body);
    const float* h=reinterpret_cast<const float*>(v+kHeading);
    const float speed=lin[0]*h[0]+lin[1]*h[1]+lin[2]*h[2];
    const float* nose=reinterpret_cast<const float*>(v+kMatrix);
    const float k=grounddrive::TrackLerp(m,speed,At<float>(row,0),nose[9]);
    if(std::isfinite(k))Put<float>(row,0xC,k);
}

void Legged(unsigned char* v,const Machine& m) noexcept {
    const float* vel=reinterpret_cast<const float*>(v+kLegVelocity);
    const float speed=std::sqrt(vel[0]*vel[0]+vel[2]*vel[2]);
    const float setting=grounddrive::LegSetting(m,speed);
    if(std::isfinite(setting))Put<float>(v,kLegSpeed,setting);
}
}  // namespace

bool InstallGroundDrive() noexcept {
    if(postPoseInstalled)return true;
    if(!Matches(kPostPoseSite,kPostPoseCode,sizeof(kPostPoseCode))) {
        Log("GROUNDDRIVE post-pose call site 0x%X differs: composite turret post-pose sync off",kPostPoseCall);
        return false;
    }
    bool changed=false;
    postPoseInstalled=RedirectCall(image+kPostPoseCall,image+kVehicleBaseSlot5,reinterpret_cast<void*>(&PostVehicleUpdate),changed);
    Log("GROUNDDRIVE composite turret post-pose hook=%d",postPoseInstalled ? 1 : 0);
    return postPoseInstalled;
}

void GroundDriveInputLocked(unsigned char* v) noexcept {
    __try {
        if(v[kDead]) {
            const auto it=seen.find(v);
            if(it!=seen.end() && it->second.ref.Is(v))ReleaseTurret(it->second);
            return;
        }
        Seen* s=Take(v);
        if(!s || s->kind==Kind::none || s->frame==GameFrame())return;
        s->frame=GameFrame();
        const float crewKg=SeatedCrewMass(v);
        if(crewKg!=s->crewKg) {
            s->loaded.massKg=s->dryMass+crewKg;
            if(s->kind==Kind::tracked)ScaleRows(v,grounddrive::TrackTop(s->loaded));
            s->crewKg=crewKg;
        }
        if(s->kind==Kind::tracked) {
            Tracked(v,s->loaded,s->stockK);
            EnsureTurret(v,*s);
        } else Legged(v,s->loaded);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

void GroundDriveInput(unsigned char* v) noexcept {
    if(!v)return;
    AcquireSRWLockExclusive(&seenLock);
    GroundDriveInputLocked(v);
    ReleaseSRWLockExclusive(&seenLock);
}

void ResetGroundDrive() noexcept {
    AcquireSRWLockExclusive(&seenLock);
    for(auto& entry:seen)ReleaseTurret(entry.second);
    seen.clear();lastSweep=0;
    ReleaseSRWLockExclusive(&seenLock);
}
}  // namespace crew
