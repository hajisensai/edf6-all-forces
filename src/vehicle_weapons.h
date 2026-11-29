#pragma once
// The weapon SGOs of a vehicle the plugin preloads, queued with it (vehicle_weapons_logic.h says why). Every site that
// preloads a vehicle's SGO for the mission or loads one on demand (support_spawn.cpp, support_variants.cpp,
// debug_spawn.cpp, player_vehicle.cpp, subcarrier.cpp) calls QueueVehicleWeapons after the vehicle's own preload: the
// weapons follow the vehicle, so they are in the mission's preload set (preload_set.h) exactly when the vehicle is,
// offline and online alike (online the room's set decides the vehicles; every member runs the same build: the same lists).
// Header-only: the files that preload vehicles are in several tests' builds.
#include "vehicle_weapons_logic.h"
#include "plugin_log.h"
#include "lazy_rows.h"
#include <windows.h>
#include <cstdio>
#include <cwchar>
#include <iterator>

namespace crew {
namespace vehicle_weapons::detail {
inline SRWLOCK lock=SRWLOCK_INIT;
inline Queued queued;
inline int vehicles=0,weapons=0;
inline LazyRows<unsigned char,(2u<<20)> sgo;   // a vehicle's SGO (its models are in their archives): well under 1 MB; heap from the first read
// <the game's directory>\Mods\OBJECT\NAME.SGO (the exe's directory: Mods sits beside EDF6.exe) into `path`; false when
// it does not fit.
inline bool ModsObjectPath(std::wstring_view name,wchar_t (&path)[MAX_PATH]) noexcept {
    const DWORD n=GetModuleFileNameW(nullptr,path,static_cast<DWORD>(std::size(path)));
    wchar_t* slash=n && n<std::size(path) ? wcsrchr(path,L'\\') : nullptr;
    if(!slash)return false;
    const std::size_t room=std::size(path)-static_cast<std::size_t>(slash-path);
    return swprintf_s(slash,room,L"\\Mods\\OBJECT\\%.*ls.SGO",static_cast<int>(name.size()),name.data())>=0;
}
// One weapon file queued with the game's preload; false when the call faulted.
inline bool QueueOne(void* mgr,void(*preload)(void*,const wchar_t*,std::int32_t,std::int32_t),const wchar_t* path) noexcept {
    __try { preload(mgr,path,2,-1);return true; } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}  // namespace vehicle_weapons::detail

using VehicleWeaponPreloadFn=void(*)(void*,const wchar_t*,std::int32_t,std::int32_t);

// The queued list lives as long as the scene's resource group 2 the weapons were queued in: the group's release
// (mission.cpp ReleaseGroupHook: clear, withdraw, failure, back to the title) frees them, so nothing is queued after
// it. A RETRY keeps the group, and the list with it: the weapons are still there and are not queued again. Not
// MissionStart (kMissionState): it runs from the player preload, after the mission script's own preloads
// (script_preload.cpp), so a reset there would forget what the script just queued, and a list kept until then would
// skip a weapon the last mission queued and the group's release already freed.
inline void VehicleWeaponsSceneOver() noexcept {
    using namespace vehicle_weapons::detail;
    AcquireSRWLockExclusive(&lock);
    queued.count=0;
    ReleaseSRWLockExclusive(&lock);
}
// A new mission's log count (MissionStart, kMissionState): the vehicles and weapon files LogVehicleWeapons reports
// from here on. The queued list is the scene group's (VehicleWeaponsSceneOver), not touched.
inline void ResetVehicleWeapons() noexcept {
    using namespace vehicle_weapons::detail;
    AcquireSRWLockExclusive(&lock);
    vehicles=0;weapons=0;
    ReleaseSRWLockExclusive(&lock);
}
// The weapons of the vehicle at `objectPath` (app:/object/NAME.sgo), each queued with the game's preload `preload` on
// `mgr` as the vehicle was (the game's WaitPreload, or the caller's load completion, waits for them too) unless queued
// already in the scene's group (VehicleWeaponsSceneOver). NAME's SGO in Mods/OBJECT is read; no such file: a stock vehicle, src/vehicle_weapons.inc's.
// A Mods file there but not read whole (too big, short, not openable): logged with its path and why, no stock row.
// No Mods file and no stock row: logged (its weapons are then read when it is made), unless `anyObject`: the caller
// (script_preload.cpp, the mission scripts' own preloads) passes every object a script preloads, enemies and soldiers
// too, so one that is neither in Mods/OBJECT nor a stock vehicle of the table is simply not a vehicle it knows.
// The number newly queued.
inline int QueueVehicleWeapons(void* mgr,VehicleWeaponPreloadFn preload,const wchar_t* objectPath,bool anyObject=false) noexcept {
    using namespace vehicle_weapons;
    using namespace vehicle_weapons::detail;
    if(!mgr || !preload || !objectPath)return 0;
    const std::wstring_view name=ObjectName(objectPath);
    if(name.empty())return 0;
    int added=0,faults=0;
    wchar_t file[MAX_PATH];
    if(!ModsObjectPath(name,file)) {
        Log("PRELOAD vehicle weapons: %.*ls's Mods/OBJECT path does not fit: its weapons not queued",
            static_cast<int>(name.size()),name.data());
        return 0;
    }
    if(!sgo.Allocate("PRELOAD vehicle weapons SGO buffer"))return 0;
    AcquireSRWLockExclusive(&lock);
    std::size_t size=0;
    const ModsRead read=ReadModsFile(file,&sgo[0],sgo.size(),size,std::fread);
    const int listed=WeaponsOf(name,read,&sgo[0],size,[&](std::wstring_view w) noexcept {
        if(queued.Has(w))return;
        wchar_t path[kPathMost];
        const std::size_t len=w.size()<kPathMost ? w.size() : kPathMost-1;
        for(std::size_t i=0;i<len;++i)path[i]=w[i];
        path[len]=0;
        if(!QueueOne(mgr,preload,path)){++faults;return;}
        queued.Add(w);++added;
    });
    ++vehicles;weapons+=added;
    ReleaseSRWLockExclusive(&lock);
    if(listed==-2)Log("PRELOAD vehicle weapons: %ls %s: its weapons not queued (a broken install; the stock table not taken)",
                      file,ModsReadText(read));
    if(listed==-1 && !anyObject)Log("PRELOAD vehicle weapons: %.*ls is neither in Mods/OBJECT nor a stock vehicle of src/vehicle_weapons.inc "
                    "(tools/gen_vehicle_weapons.py): its weapons are read when it is made",static_cast<int>(name.size()),name.data());
    if(faults)Log("PRELOAD vehicle weapons: %d of %.*ls's faulted when queued",faults,static_cast<int>(name.size()),name.data());
    return added;
}
// The mission scripts' own preloads (AngelScript Preload, BVM LoadResource) chained: each app:/object/ SGO a script
// preloads has its weapons queued as the plugin's own vehicles have (script_preload.cpp). At load (module_table.h).
bool InstallScriptPreload() noexcept;
// The mission's count so far, for the log (mission.cpp after the preloads).
inline void LogVehicleWeapons() noexcept {
    using namespace vehicle_weapons::detail;
    AcquireSRWLockShared(&lock);
    const int v=vehicles,w=weapons;
    ReleaseSRWLockShared(&lock);
    Log("PRELOAD vehicle weapons: %d weapon files queued with %d vehicles",w,v);
}
}  // namespace crew
