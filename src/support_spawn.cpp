// Native ground support creation, EDF.dll TimeDateStamp 0x678CCB46. The independent setup path is
// the first half of RideAi(true), already used by playerjet.cpp for an empty catch aircraft.
#include "support_spawn.h"
#include "support_arrival.h"
#include "vehicle_weapons.h"
#include "preload_set.h"
#include "objref.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "memory.h"
#include "scene_object.h"
#include "online_authority.h"
#include "support_firepower.h"
#include "mod_file.h"
#include <cmath>

// Whether the installer wrote Mods/<dir>/<file> (the offline test supplies its own answer).
#ifndef EDF6_SUPPORT_SPAWN_MOD_FILE
#define EDF6_SUPPORT_SPAWN_MOD_FILE(dir,file) ModFileIn(dir,file)
#endif

namespace crew {
namespace {
constexpr unsigned kPreload=0x7A3780,kCreate=0x11945E0,kDelete=0x118A1B0,kReadSetup=0x62D6E0;
constexpr unsigned kInitVtable=0x1762068,kSetupDtors=0x1765220,kSetLevel=0x54E740;
constexpr unsigned kVehicleLevelSetup=0x633280,kLevelScale=0xD7AE0;
constexpr std::size_t kGameStatus=0x20B2890;
constexpr std::size_t kPreloadMgr=0x20B29A8,kObjectMgr=0x20B2958,kApplySetupSlot=46;
const unsigned char kPreloadSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48};
const unsigned char kCreateSig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C,0x24,0xD9};
const unsigned char kReadSetupSig[]={0x48,0x89,0x5C,0x24,0x18,0x56,0x57,0x41,0x56,0x48,0x83,0xEC,0x40,0x48,0x8B,0xDA};
const unsigned char kSetTeamSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x41};
const unsigned char kSetLevelSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x8D};
const unsigned char kVehicleLevelSetupSig[]={0x40,0x53,0x48,0x83,0xEC,0x60,0x0F,0x29,0x74,0x24,0x50,0x48,0x8B,0x05};
const unsigned char kLevelScaleSig[]={0x40,0x53,0x48,0x83,0xEC,0x30,0x80,0x79,0x44,0x00,0x48,0x8B,0xD9,0x0F,0x29,0x74,0x24,0x20};
using VehicleLevelSetupFn=void(__fastcall*)(void*,float);
using LevelScaleFn=float(__fastcall*)(void*,float);
struct alignas(16) InitParam { const void* vtable; unsigned char rest[0x28]; };
using CreateFn=unsigned char*(*)(void*,const float*,const wchar_t*,InitParam*);
using SetupFn=void(__fastcall*)(void*,void*);
bool profile=false,preloaded[kSupportVehicleCount]{},broken[kSupportVehicleCount]{};
bool drillPreloaded=false,drillBroken=false;   // the drill transport (support_spawn.h kSupportDrillTransport)
bool zwPreloaded[kZwVehicleCount]{},zwBroken[kZwVehicleCount]{};   // the Vehicler's vehicles (zw_vehicle_catalog.h)
// Only support-created objects may be rolled back; ObjRef rejects expired/reused addresses.
ObjRef created[64]{};

bool CheckProfile() noexcept {
    return image && Matches(kPreload,kPreloadSig,sizeof(kPreloadSig)) &&
        Matches(kCreate,kCreateSig,sizeof(kCreateSig)) && Matches(kDelete,scene::kDeleteObjectEntry,sizeof(scene::kDeleteObjectEntry)) &&
        Matches(kReadSetup,kReadSetupSig,sizeof(kReadSetupSig)) && Matches(kSetTeam,kSetTeamSig,sizeof(kSetTeamSig)) &&
        Matches(kVehicleLevelSetup,kVehicleLevelSetupSig,sizeof(kVehicleLevelSetupSig)) &&
        Matches(kLevelScale,kLevelScaleSig,sizeof(kLevelScaleSig)) &&
        Matches(kSetLevel,kSetLevelSig,sizeof(kSetLevelSig)) && Readable(image+kInitVtable,8);
}
bool Finite3(const float* p) noexcept {
    return p && std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
}
// An armed hull's firepower goes by the support level on its stock request curve; an unarmed one (the truck) has none.
bool MarkFirepower(unsigned char* v,const SupportVehicleSpec& row) noexcept {
    return !row.armed || MarkSupportFirepower(v,row.curve);
}
bool NativeDelete(unsigned char* v) noexcept {
    __try { reinterpret_cast<void(*)(void*)>(image+kDelete)(v);return true; }
    __except(EXCEPTION_EXECUTE_HANDLER){Log("SUPPORT ground: native rollback fault for %p",v);return false;}
}
}  // namespace

// Applies setup and destroys its temporary variant even if apply fails. An unreadable destructor
// disables this resource; it is never silently treated as a ready unarmed/unconfigured vehicle.
// Shared with the debug spawn (debug_spawn.cpp), which checks the same native code first.
bool ApplyMissionSetup(unsigned char* v) noexcept {
    alignas(16) unsigned char setup[0x40]{},scratch[0x40]{};
    Put<std::uint16_t>(setup,0x10,0xFFFF);
    bool applied=false,disposed=false;
    __try {
        reinterpret_cast<SetupFn>(image+kReadSetup)(v,setup);
        const auto vt=At<SetupFn const*>(v,0);
        if(Readable(vt,(kApplySetupSlot+1)*sizeof(void*)) && vt[kApplySetupSlot]) {
            vt[kApplySetupSlot](v,setup);applied=true;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("SUPPORT ground: native mission setup fault for %p",v);}
    __try {
        const auto type=At<std::uint16_t>(setup,0x10);
        if(type==0xFFFF)disposed=true;
        else {
            const auto table=reinterpret_cast<SetupFn const*>(image+kSetupDtors);
            if(Readable(table+type,sizeof(void*)) && table[type]) {
                table[type](setup,scratch);disposed=true;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("SUPPORT ground: setup disposal fault for %p",v);}
    // A support vehicle's firepower by level after each setup (support_firepower.h); any other's is the game's.
    return applied && disposed && ApplySupportFirepower(v);
}

void PreloadSupportVehicles() noexcept {
    for(auto& p:preloaded)p=false;
    drillPreloaded=false;
    for(auto& p:zwPreloaded)p=false;
    for(auto& ref:created)ref=ObjRef{};
    PreloadHeavyChute(false);   // last mission's canopy forgotten (taken again below when this one wants it)
    // This machine's players' Vehicler vehicle this mission (the request's kind: vehicler_start, M3).
    SnapshotZwVehicles();
    profile=CheckProfile();
    if(!profile){Log("SUPPORT ground: native spawn profile mismatch, disabled");return;}
    __try {
        const auto mgr=At<void*>(image,kPreloadMgr);
        if(!mgr)return;
        for(int i=0;i<kSupportVehicleCount;++i) {
            if(broken[i] || !preload::Want(preload::Item::groundHulls))continue;
            // Stock Root.cpk resources, not optional mod files. The preload takes the hull's own resources, not the
            // weapon SGOs its vehicle_setup / mission_setup name (the SYNC LOAD probe saw those read on the game thread
            // when the vehicle was made): QueueVehicleWeapons queues them (vehicle_weapons.h).
            reinterpret_cast<void(*)(void*,const wchar_t*,std::int32_t,std::int32_t)>(image+kPreload)(mgr,kSupportVehicles[i].sgo,2,-1);
            QueueVehicleWeapons(mgr,reinterpret_cast<VehicleWeaponPreloadFn>(image+kPreload),kSupportVehicles[i].sgo);
            preloaded[i]=true;
        }
        // The drill transport is the installer's file (tools/make_drill.py), not Root.cpk's: not there, a broken install
        // (logged; underground the infantry calls are then refused, support_dispatch.cpp).
        if(!preload::Want(preload::Item::drillTransport)){}
        else if(!drillBroken && EDF6_SUPPORT_SPAWN_MOD_FILE(L"OBJECT",kSupportDrillTransportFile)) {
            reinterpret_cast<void(*)(void*,const wchar_t*,std::int32_t,std::int32_t)>(image+kPreload)(mgr,kSupportDrillTransport.sgo,2,-1);
            QueueVehicleWeapons(mgr,reinterpret_cast<VehicleWeaponPreloadFn>(image+kPreload),kSupportDrillTransport.sgo);
            drillPreloaded=true;
        } else if(!drillBroken)Log("SUPPORT ground: Mods/OBJECT/%ls not installed: no drill transport underground (reinstall)",kSupportDrillTransportFile);
        // The Vehicler's vehicles: the installer's files too (tools/make_zw_vehicles.py). Not there: a broken install,
        // logged; that vehicle then does not come (the player walks in), nothing stands in for it.
        for(int k=0;k<kZwVehicleCount;++k) {
            if(zwBroken[k] || !preload::Want(preload::ZwVehicle(k)))continue;
            if(!EDF6_SUPPORT_SPAWN_MOD_FILE(L"OBJECT",kZwVehicles[k].file)) {
                Log("SUPPORT ground: Mods/OBJECT/%ls not installed: no %ls this mission (reinstall)",kZwVehicles[k].file,kZwVehicles[k].row);
                continue;
            }
            reinterpret_cast<void(*)(void*,const wchar_t*,std::int32_t,std::int32_t)>(image+kPreload)(mgr,kZwVehicles[k].sgo,2,-1);
            QueueVehicleWeapons(mgr,reinterpret_cast<VehicleWeaponPreloadFn>(image+kPreload),kZwVehicles[k].sgo);
            zwPreloaded[k]=true;
        }
        // The ground vehicles' canopies (support_arrival.cpp): a mission that may call a ground hull or a Vehicler's vehicle.
        bool hulls=preload::Want(preload::Item::groundHulls);
        for(int k=0;k<kZwVehicleCount && !hulls;++k)hulls=preload::Want(preload::ZwVehicle(k));
        PreloadHeavyChute(hulls);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        for(auto& p:preloaded)p=false;
        drillPreloaded=false;
        for(auto& p:zwPreloaded)p=false;
        Log("SUPPORT ground: mission preload fault, all ground calls disabled for this mission");
    }
}

bool SupportVehicleReady(SupportVehicleKind kind,SupportCrewMode mode) noexcept {
    const auto row=SupportVehicleInfo(kind);
    return row && profile && SupportVehicleModeAvailable(mode) && preloaded[static_cast<unsigned>(kind)] &&
           !broken[static_cast<unsigned>(kind)] && (!row->armed || SupportFirepowerReady());
}

bool SupportDrillTransportReady() noexcept {return profile && drillPreloaded && !drillBroken;}
bool ZwVehicleReady(int kind) noexcept {
    return kind>=0 && kind<kZwVehicleCount && profile && zwPreloaded[kind] && !zwBroken[kind] && SupportFirepowerReady();
}

namespace {
enum class HullSetup { support, vehicler };

// #118: SetLevel enrolls the hull itself in the AI list. CarBase slot 7 (0x673300)
// then clears the driver's controls every frame. A Vehicler hull can pass from
// a courier to the player, so use the empty CreateVehicle2 path throughout (as
// in debug_spawn.cpp). The real NPC driver has its own pass in npcai.cpp.
bool PrepareHull(unsigned char* v,HullSetup setup) {
    using TeamFn=void(__fastcall*)(void*,std::int32_t,bool);
    const auto team=reinterpret_cast<TeamFn>(image+kSetTeam);
    if(setup==HullSetup::support) {
        if(!ApplyMissionSetup(v))return false;
        team(v,2,true);
        reinterpret_cast<void(__fastcall*)(void*,float)>(image+kSetLevel)(v,1.0f);
        return true;
    }
    void* const status=At<void*>(image,kGameStatus);
    if(!status)return false;
    team(v,kTeamVehicle,true);
    const float scaled=reinterpret_cast<LevelScaleFn>(image+kLevelScale)(status,1.0f)/10.0f;
    // Reads and applies mission_setup itself. Never call slot 46 a second time.
    reinterpret_cast<VehicleLevelSetupFn>(image+kVehicleLevelSetup)(v,scaled>1.0f ? scaled : 1.0f);
    if(At<unsigned char>(v,0x1A)&8) {
        Log("SUPPORT ground: Vehicler hull %p on the native AI list after empty setup",v);
        return false;
    }
    return ApplySupportFirepower(v);
}

// One hull of `row`: created at the entry, checked against the expected class and seats,
// its firepower marked before setup. A failure of the resource itself (not
// of a loaded variant or of the firepower mark) sets `rowBroken` and clears `rowReady`: it stays off until restart.
unsigned char* MakeHull(const SupportVehicleSpec& row,bool& rowReady,bool& rowBroken,const float* entry,const float* heading,
                        const void* owner,const wchar_t* variant,HullSetup setup) noexcept {
    if(!Finite3(entry) || !Finite3(heading))return nullptr;
    const float length=std::hypot(heading[0],heading[2]);
    if(!std::isfinite(length) || length<0.001f)return nullptr;
    ObjRef* slot=nullptr;
    for(auto& ref:created)if(!ref){slot=&ref;break;}
    if(!slot)return nullptr;
    const wchar_t* const sgo=variant ? variant : row.sgo;
    const float x=heading[0]/length,z=heading[2]/length;
    alignas(16) const float matrix[]={z,0,-x,0, 0,1,0,0, x,0,z,0, entry[0],entry[1],entry[2],1};
    InitParam param{image+kInitVtable,{}};
    unsigned char* v=nullptr;
    bool initialized=false,unmarked=false;
    __try {
        const auto mgr=At<void*>(image,kObjectMgr);
        if(!mgr)return nullptr;
        v=reinterpret_cast<CreateFn>(image+kCreate)(mgr,matrix,sgo,&param);
        if(!v)return nullptr;
        // Its firepower by level (support_firepower.h): marked before the setup, which writes it.
        const bool same=At<const void*>(v,0)==image+row.vtable && SeatCount(v)==row.seats;
        unmarked=same && !MarkFirepower(v,row);
        if(same && !unmarked && PrepareHull(v,setup)) {
            NoteLocalCopy(v,owner);
            *slot=ObjRef::Of(v);
            initialized=slot->ctrl && slot->Is(v);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("SUPPORT ground: native creation fault for %ls, disabled until restart",sgo);
    }
    if(!initialized) {
        // A generated loaded hull that does not come up as the stock one does is refused alone: the stock stays callable.
        // One whose firepower was not marked (support_firepower.cpp logged why: no level, no room) is refused alone too:
        // the resource is not broken.
        if(unmarked)Log("SUPPORT ground: %ls its firepower not marked: refused",sgo);
        else if(variant)Log("SUPPORT ground: %ls is not the stock hull's class / seats / setup: refused",sgo);
        else {rowBroken=true;rowReady=false;}
        if(v)NativeDelete(v);
        *slot=ObjRef{};
        return nullptr;
    }
    Log("SUPPORT ground: %ls hull=%p seats=%u at verified entry (%.1f,%.1f,%.1f), awaiting real crew",
        sgo,v,row.seats,entry[0],entry[1],entry[2]);
    return v;
}
}  // namespace

unsigned char* SpawnSupportVehicle(SupportVehicleKind kind,SupportCrewMode mode,const float* entry,
                                   const float* heading,const void* owner,const wchar_t* variant) noexcept {
    if(!SupportVehicleReady(kind,mode))return nullptr;
    const auto index=static_cast<unsigned>(kind);
    return MakeHull(*SupportVehicleInfo(kind),preloaded[index],broken[index],entry,heading,owner,variant,HullSetup::support);
}

unsigned char* SpawnSupportDrillTransport(const float* entry,const float* heading,const void* owner) noexcept {
    if(!SupportDrillTransportReady())return nullptr;
    return MakeHull(kSupportDrillTransport,drillPreloaded,drillBroken,entry,heading,owner,nullptr,HullSetup::support);
}

unsigned char* SpawnZwVehicle(int kind,const float* entry,const float* heading,const void* owner) noexcept {
    if(!ZwVehicleReady(kind))return nullptr;
    return MakeHull(ZwHullSpec(kZwVehicles[kind]),zwPreloaded[kind],zwBroken[kind],entry,heading,owner,nullptr,HullSetup::vehicler);
}

// airdrop.cpp: a vehicle the game's container made for the plugin's transport plane gets the same setup step.
bool ApplySupportVehicleSetup(unsigned char* vehicle,SupportVehicleKind kind) noexcept {
    const auto row=SupportVehicleInfo(kind);
    return profile && vehicle && row && MarkFirepower(vehicle,*row) && ApplyMissionSetup(vehicle);
}

bool DeleteSupportVehicle(unsigned char* v) noexcept {
    if(!v || !profile)return false;
    __try {
    for(auto& ref:created)if(ref.Is(v)) {
        // A transaction must remove its real crew first. Never destroy a player's occupied vehicle.
        for(unsigned seat=0;seat<SeatCount(v);++seat)if(SeatRider(SeatAt(v,seat))!=Rider::none)return false;
        // Its arrival (support_arrival.h) ended first, while it still exists: its protection flags given back, its draw
        // offset and canopies gone with it on every delete path of the plugin's.
        ArrivalForget(v);
        if(!NativeDelete(v))return false;
        ref=ObjRef{};return true;
    }
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("SUPPORT ground: expired rollback reference %p",v);}
    return false;
}
}  // namespace crew
