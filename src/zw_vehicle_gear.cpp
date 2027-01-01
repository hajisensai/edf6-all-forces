// The Vehicler's V4..V9 at run time (zw_vehicle_gear.h; docs/re/newclass/vehicler-v4v9-plan.md).
#include "campaign_field.h"
#include "zw_vehicle_gear.h"
#include "zw_heat_logic.h"
#include "zw_hover.h"
#include "zw_ringgun.h"
#include "zw_unlock_logic.h"
#include "zw_vehicle_catalog.h"
#include "zw_vehicle_dispatch.h"
#include "campaign.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "firstperson.h"
#include "gpufx/gpufx_shapes.h"
#include "memory.h"
#include "mission_packs.h"
#include "netprobe.h"
#include "objref.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "ride_native.h"
#include "scene.h"
#include "soldier_classes_logic.h"
#include "soldier_factory.h"
#include "unlock_ported.h"
#include "weapon_equip.h"
#include "weapon_records.h"
#include "campaign_strategy_save.h"
#include "support_entry.h"
#include "origin_shift.h"
#include <cmath>
#include <cstdint>

namespace crew {
namespace {
constexpr unsigned kGameStatus=0x20B2890;
constexpr std::size_t kGameStatusRow=0x48;   // GS+0x48: the current mission's row (worldmap.cpp kCurrent)
constexpr std::size_t kRecordSize=12;
// Vehicle weapon holders (support_firepower.cpp): +0x638 the array, +0x648 its count, 0x48 apart; a holder's weapon at +0x10,
// its damage multiplier at +0x40. The weapon: +0xBE8 rounds left (int), +0xE0C cooldown frames (float; katyusha_rack.h).
constexpr std::size_t kHolders=0x638,kHolderCount=0x648,kHolderStride=0x48,kHolderWeapon=0x10,kHolderDamage=0x40;
constexpr std::size_t kWeaponRounds=0xBE8,kWeaponCooldown=0xE0C;
constexpr int kLocalMost=2,kHullsMost=16,kZonesMost=8;

bool ok=false;

// ---- unlocks ----
// Own row `id`'s record of `gs`; true when it was not owned before.
bool OwnRow(unsigned char* gs,const wchar_t* id) noexcept {
    const int row=wequip::FindRow(id);
    if(row<0 || static_cast<std::uint32_t>(row)>=WeaponRecordCapacity())return false;
    unsigned char* const record=WeaponRecord(gs,static_cast<std::uint32_t>(row));
    if(!record || !Readable(record,kRecordSize,true))return false;
    return ported::Own(record);
}
unsigned char* LiveStatus() noexcept {
    return image && Readable(image+kGameStatus,8) ? At<unsigned char*>(image,kGameStatus) : nullptr;
}

// ---- the mission's end (docs/re/mission-cycle-re.md §2) ----
// MissionMgr *(EDF+0x20B28A8): IsRunning 0x1F68B0 (impl +0x40 set and not ended); End 0x1F67F0 writes the result to +0x54
// and the impl's +0x12C as it ends it; Update 0x1F6F40, the impl stopped, copies the impl's result to +0x50 / +0x54
// (0x1F6FED) and releases it in the same call. Result 0x1F6820 (the script's Mission() return) reads the impl's (vt[0x38])
// while it is there, else +0x50: the frame IsRunning goes false it is this mission's MissionResult (CLEAR 1). +0x50 keeps
// the last mission's until then: only the edge counts.
constexpr unsigned kMissionMgr=0x20B28A8,kIsRunning=0x1F68B0,kResult=0x1F6820;
constexpr std::size_t kMgrImpl=0x40,kMgrResult=0x54;
constexpr int kResultClear=1;
const unsigned char kIsRunningSig[]={0x48,0x8B,0x49,0x40,0x48,0x85,0xC9,0x75,0x03,0x32,0xC0,0xC3,0xE9};
const unsigned char kResultSig[]={0x48,0x8B,0x51,0x40,0x48,0x85,0xD2,0x74,0x0A,0x48,0x8B,0x02,0x48,0x8B,0xCA,0x48,0xFF,0x60,0x38,
                                  0x8B,0x41,0x50,0xC3};
bool endOk=false,wasRunning=false;
// -1 still running / not read, else the result of the mission that ended this frame (0 none ended).
int MissionEnded() noexcept {
    if(!endOk)return -1;
    __try {
        void* const mgr=Readable(image+kMissionMgr,8) ? At<void*>(image,kMissionMgr) : nullptr;
        if(!mgr || !Readable(mgr,kMgrResult+4) || !Readable(mgr,kMgrImpl+8))return -1;
        const bool running=reinterpret_cast<bool(__fastcall*)(void*)>(image+kIsRunning)(mgr);
        const bool ended=wasRunning && !running;
        if(running && !wasRunning){
            campaign::StartBattle();
            if(campaign::CurrentOrders().token)campaign::ProbeStarted();
        }
        wasRunning=running;
        return ended ? reinterpret_cast<int(__fastcall*)(void*)>(image+kResult)(mgr) : 0;
    } __except(EXCEPTION_EXECUTE_HANDLER){endOk=false;Log("ZW gear: the mission's end read faulted: off");return -1;}
}

// ---- capture ----
bool captureLogged[kZwVehicleMost]{};
WeakRef boardedBy[kLocalMost]{};   // the ruin hull each local Vehicler rode this mission (zw_unlock_logic.h CaptureFacts::boarded)

void CaptureBy(int slot,unsigned char* human,bool cleared) noexcept {
    if(slot<0 || slot>=kLocalMost || !human || soldier::ZwType(human)!=zwclass::kVehicler)return;
    int kind=-1;float extract[3]{};
    unsigned char* const hull=ZwCaptureHull(&kind,extract);
    if(!hull)return;
    const void* riding=At<const void*>(human,ride_native::kHumanRiding);
    zwunlock::CaptureFacts f;
    f.kind=kind;
    f.vehicler=true;
    f.alive=!hull[kDead];
    f.aboard=!human[kDead] && riding==hull;
    if(f.aboard && !boardedBy[slot].Is(hull)) {
        boardedBy[slot]=ObjRef::Of(hull);
        Log("ZW gear: %ls boarded (slot %d): drive it %.0f m back to the extraction point, or keep it intact to the clear",
            kZwVehicles[kind].row,slot,support::FlatDistance(reinterpret_cast<const float*>(hull+kPosition),extract));
    }
    f.boarded=boardedBy[slot].Is(hull);
    f.extract=support::FlatDistance(reinterpret_cast<const float*>(hull+kPosition),extract);
    f.cleared=cleared;
    f.owned=ZwUnlockedKinds(slot);
    const auto way=zwunlock::Captures(f);
    if(way==zwunlock::CaptureWay::none)return;
    unsigned char* const gs=LiveStatus();
    const bool fresh=gs && OwnRow(gs,kZwVehicles[f.kind].row);
    NoteZwUnlocked(f.kind);
    if(!captureLogged[f.kind]) {
        captureLogged[f.kind]=true;
        Log("ZW gear: %ls captured (%s): %s",kZwVehicles[f.kind].row,
            way==zwunlock::CaptureWay::extracted ? "driven back to the extraction point" : "kept intact to the mission's clear",
            fresh ? "owned now" : gs ? "its record owned already / not found" : "no game status");
    }
}

// ---- V7 heat ----
struct HeatRec { WeakRef hull{}; zwheat::Heat heat{}; std::int32_t rounds=-1; float base[8]{}; int holders=0; };
HeatRec heats[kLocalMost]{};

HeatRec* HeatFor(unsigned char* v) noexcept {
    for(auto& h:heats)if(h.hull && h.hull.Is(v))return &h;
    for(auto& h:heats)if(!h.hull || !objref::Exists(h.hull)){h=HeatRec{};h.hull=ObjRef::Of(v);return &h;}
    return nullptr;
}

void HeatStep(unsigned char* v) noexcept {
    HeatRec* r=HeatFor(v);
    if(!r)return;
    __try {
        auto* const holders=At<unsigned char*>(v,kHolders);
        const auto count=At<std::size_t>(v,kHolderCount);
        if(!holders || !count || count>8 || !Readable(holders,count*kHolderStride))return;
        if(!r->holders) {   // the first frame: the holders' multipliers as the setup / firepower left them
            r->holders=static_cast<int>(count);
            for(std::size_t i=0;i<count;++i)r->base[i]=At<float>(holders+i*kHolderStride,kHolderDamage);
        }
        unsigned char* const weapon=At<unsigned char*>(holders,kHolderWeapon);
        if(!weapon || !Readable(weapon+kWeaponCooldown,4,true))return;
        const std::int32_t rounds=At<std::int32_t>(weapon,kWeaponRounds);
        const bool firing=r->rounds>=0 && rounds<r->rounds;
        r->rounds=rounds;
        const bool wasOver=r->heat.overheated;
        zwheat::Step(r->heat,firing);
        if(r->heat.overheated && At<float>(weapon,kWeaponCooldown)<zwheat::kHoldCooldown)
            Put<float>(weapon,kWeaponCooldown,zwheat::kHoldCooldown);
        const float k=zwheat::Damage(r->heat);
        for(int i=0;i<r->holders && i<static_cast<int>(count);++i)Put<float>(holders+i*kHolderStride,kHolderDamage,r->base[i]*k);
        if(r->heat.overheated!=wasOver)Log("ZW gear: 1K17 %p %s",static_cast<void*>(v),r->heat.overheated ? "overheated" : "cooled, fires again");
    } __except(EXCEPTION_EXECUTE_HANDLER){r->hull=ObjRef{};}
}

void HeatBy(unsigned char* human) noexcept {
    if(!human)return;
    auto* const v=At<unsigned char*>(human,ride_native::kHumanRiding);
    if(!v)return;
    const ZwVehicleSpec* s=ZwVehicleInfo(ZwVehicleKind(v));
    if(s && s->behavior==ZwBehavior::heat)HeatStep(v);
}

// ---- V8 fallout ----
struct Watch { WeakRef hull{}; bool zoned=false; };
Watch watches[kHullsMost]{};
// A zone: its pulses (the damage on the host / offline, the flash everywhere) and its picture (gpufx shapes, every machine).
struct ZoneRec { WeakRef wreck{}; zwheat::Zone zone{}; gpufx::shapes::Handle haze[zwheat::kHazeSpheres]{}; gpufx::shapes::Handle crack=0; };
ZoneRec zones[kZonesMost]{};
// The room's origin moved: the positions kept here over a frame move with it.
OriginShiftHook originShift([](const float* off) noexcept {
    for(ZoneRec& z:zones)if(z.zone.left>0)AddOffset(z.zone.pos,off);
});

void ZonePicture(ZoneRec& z) noexcept {
    namespace sh=gpufx::shapes;
    const float life=zwheat::ZoneSeconds();
    int made=0;
    for(int i=0;i<zwheat::kHazeSpheres;++i) {
        const zwheat::HazeBall b=zwheat::HazeAt(i);
        sh::GlowSphere g;
        g.center[0]=z.zone.pos[0]+b.dx;g.center[1]=z.zone.pos[1]+b.dy;g.center[2]=z.zone.pos[2]+b.dz;
        g.radius=b.radius;
        for(int c=0;c<3;++c){g.color[c]=zwheat::kHazeColor[c];g.core[c]=zwheat::kHazeCore[c];}
        g.intensity=zwheat::kHazeIntensity;
        g.hardness=zwheat::kHazeHardness;
        g.soft=2.0f;
        g.env=sh::Envelope{life,1.5f,3.0f};
        z.haze[i]=sh::Spawn(g);
        made+=z.haze[i]!=0;
    }
    sh::GroundCrack k;
    for(int c=0;c<3;++c)k.center[c]=z.zone.pos[c];
    k.radius=zwheat::kZoneRadius;
    k.thickness=2.5f;
    k.cells=7.0f;
    k.crackWidth=0.05f;
    for(int c=0;c<3;++c){k.color[c]=zwheat::kHazeColor[c];k.core[c]=zwheat::kHazeCore[c];}
    k.intensity=zwheat::kCrackIntensity;
    k.scorch=0.5f;
    k.seed=static_cast<std::uint32_t>(std::fabs(z.zone.pos[0])*7.0f+std::fabs(z.zone.pos[2])*13.0f)|1u;
    k.env=sh::Envelope{life,0.5f,3.0f};
    z.crack=sh::Spawn(k);
    made+=z.crack!=0;
    if(!made)Log("ZW gear: the radiation zone's picture was not made (GpuFx off)");
}
void ZoneFlash(const ZoneRec& z) noexcept {
    gpufx::shapes::GlowSphere g;
    for(int c=0;c<3;++c)g.center[c]=z.zone.pos[c];
    g.center[1]+=1.5f;
    g.radius=zwheat::kZoneRadius;
    for(int c=0;c<3;++c){g.color[c]=zwheat::kHazeColor[c];g.core[c]=zwheat::kHazeCore[c];}
    g.intensity=zwheat::kPulseIntensity;
    g.hardness=0.2f;
    g.soft=2.0f;
    g.env=gpufx::shapes::Envelope{zwheat::kPulseLife,0.08f,0.45f};
    gpufx::shapes::Spawn(g);
}
void ZoneEnd(ZoneRec& z) noexcept {
    z.zone.left=0;
    for(auto& h:z.haze)if(h){gpufx::shapes::Release(h);h=0;}
    if(z.crack){gpufx::shapes::Release(z.crack);z.crack=0;}
}

// Every machine: each sees its fallout hulls die (ZwMadeHulls records every machine's copies) and keeps the zone's clock and
// picture itself. The damage (`deal`: offline, or the host) stays one machine's: the host's blast is owned by the wreck, a
// registered vehicle whose seat 0 is empty, so the room's hit rule judges it on the host and sends each guest player's hit
// to that guest's machine (edf-coop-stable:docs/net-re/damage.md 9.2 #7): the guests are hurt by it, not by a copy of it.
void Fallout(bool deal) noexcept {
    unsigned char* hulls[kHullsMost]{};int kinds[kHullsMost]{};
    const int n=ZwMadeHulls(hulls,kinds,kHullsMost);
    for(int i=0;i<n;++i) {
        const ZwVehicleSpec* s=ZwVehicleInfo(kinds[i]);
        if(!s || s->behavior!=ZwBehavior::fallout)continue;
        Watch* w=nullptr;
        for(auto& x:watches)if(x.hull && x.hull.Is(hulls[i])){w=&x;break;}
        if(!w)for(auto& x:watches)if(!x.hull || !objref::Exists(x.hull)){x=Watch{};x.hull=ObjRef::Of(hulls[i]);w=&x;break;}
        if(!w || w->zoned || !hulls[i][kDead])continue;
        w->zoned=true;
        ZoneRec* z=nullptr;
        for(auto& x:zones)if(x.zone.left<=0){z=&x;break;}
        if(!z){Log("ZW gear: TV-8 %p destroyed: %d zones already, none here",static_cast<void*>(hulls[i]),kZonesMost);continue;}
        *z=ZoneRec{};
        z->wreck=ObjRef::Of(hulls[i]);
        z->zone=zwheat::StartZone(reinterpret_cast<const float*>(hulls[i]+kPosition));
        ZonePicture(*z);
        Log("ZW gear: TV-8 %p destroyed: radiation zone at (%.1f, %.1f, %.1f), %.0f m, %d s",static_cast<void*>(hulls[i]),
            z->zone.pos[0],z->zone.pos[1],z->zone.pos[2],zwheat::kZoneRadius,zwheat::kZoneFrames/60);
    }
    for(auto& z:zones) {
        if(z.zone.left<=0)continue;
        if(!objref::Exists(z.wreck)){ZoneEnd(z);Log("ZW gear: radiation zone over (its wreck left the scene)");continue;}
        if(!zwheat::Tick(z.zone))continue;
        ZoneFlash(z);
        if(deal && !edf41c::Blast(z.wreck.Obj(),z.zone.pos,zwheat::kZoneRadius,zwheat::kZoneDamage)){ZoneEnd(z);Log("ZW gear: radiation zone over (its blast was refused)");}
        else if(z.zone.left<=0){ZoneEnd(z);Log("ZW gear: radiation zone over");}
    }
}
}  // namespace

bool InstallZwVehicleGear() noexcept {
    ok=true;
    endOk=image && Matches(kIsRunning,kIsRunningSig,sizeof(kIsRunningSig)) && Matches(kResult,kResultSig,sizeof(kResultSig));
    if(!endOk)Log("ZW gear: MissionMgr::IsRunning 0x%X / Result 0x%X do not match: no grant / capture at the mission's clear",kIsRunning,kResult);
    Log("ZW gear on: %d vehicles (V4..V9 unlocks, 1K17 heat, TV-8 fallout)",kZwVehicleCount);
    return true;
}

int GrantZwProgress(unsigned char* gs,int alsoCleared) noexcept {
    if(!gs)gs=LiveStatus();
    if(!gs || !wequip::Ready())return -1;
    __try {
        if(GameContentId()!=zwunlock::kStoryContent)return -1;
        const unsigned char* const save=gs+packs::kModeSave;
        if(!Readable(save,packs::kModeSaveSize))return -1;
        const auto* clear=save+packs::kClear;
        const int rows=zwunlock::kStoryMissions;
        const auto progress=zwunlock::ProgressOf(clear,packs::kClearClasses,packs::kMaxRows,rows,alsoCleared);
        const int cleared=progress.cleared;
        const bool last=progress.last;
        const std::uint32_t kinds=zwunlock::ProgressKinds(cleared,rows,last);
        int owned=0;
        for(int k=0;k<kZwVehicleCount;++k)
            if(kinds>>k&1u && OwnRow(gs,kZwVehicles[k].row)) {
                ++owned;
                if(alsoCleared>=0)NoteZwUnlocked(k);   // within the mission: into its set at once
                Log("ZW gear: %ls unlocked (EDF6 story %d / %d cleared%s%s)",kZwVehicles[k].row,cleared,rows,last ? ", the last one" : "",
                    alsoCleared>=0 ? ", this mission's clear counted" : "");
            }
        return owned;
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("ZW gear: the progress grant faulted");return -1;}
}

void ZwVehicleGearTick() noexcept {
    const int ended=MissionEnded();
    if(ended>0){campaign::CloseField();campaign::EndBattle(ended==kResultClear);}
    else if(wasRunning)campaign::FieldTick();
    if(!ok || !soldier::FactoriesReady())return;
    unsigned char* humans[kLocalMost]{};
    int n=0;
    if(InSession()){humans[0]=PlayerHuman();n=humans[0] ? 1 : 0;}
    else n=LocalPlayers(humans,kLocalMost);
    if(!n && PlayerHuman()){humans[0]=PlayerHuman();n=1;}
    __try {
        const bool cleared=ended==kResultClear;
        for(int i=0;i<n;++i){CaptureBy(i,humans[i],cleared);HeatBy(humans[i]);}
        Fallout(OnlineHostOnly());
        if(cleared) {
            // This mission's clear: the stages it reaches granted now (ApplyResult writes its row after; its Save keeps
            // the records), not at the next mission's snapshot.
            unsigned char* const gs=LiveStatus();
            const int row=gs && Readable(gs+kGameStatusRow,4) ? At<int>(gs,kGameStatusRow) : -1;
            const int granted=GrantZwProgress(gs,row);
            Log("ZW gear: the mission cleared (row %d): %d vehicle%s granted by its progress",row,granted<0 ? 0 : granted,granted==1 ? "" : "s");
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    ZwHoverTick();
    ZwRingGunTick();
}

// Withdrawal may stop the HUD ticks before the running -> ended edge. Group 2
// release and the next preload (retry) are terminal boundaries for the old token.
void FinishCampaignBattle() noexcept {
    if(!campaign::CurrentOrders().token)return;
    const int result=MissionEnded();
    Log("CAMPAIGN lifecycle end result=%d",result);
    campaign::CloseField();
    campaign::EndBattle(result==kResultClear);
    wasRunning=false;
}
void ResetZwVehicleGear() noexcept {
    FinishCampaignBattle();
    for(auto& h:heats)h=HeatRec{};
    for(auto& w:watches)w=Watch{};
    for(auto& z:zones){ZoneEnd(z);z=ZoneRec{};}
    for(auto& c:captureLogged)c=false;
    ResetZwHover();
    ResetZwRingGun();
    for(auto& b:boardedBy)b=WeakRef{};
    wasRunning=false;
}
}  // namespace crew
