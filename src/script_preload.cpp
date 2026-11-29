// The mission scripts' own preloads, chained so each vehicle a script preloads has its weapon SGOs queued with it
// (vehicle_weapons.h). The game's resource preload 0x7A3780 of a vehicle's SGO does not take the app:/weapon/ files
// it names: a vehicle a mission script placed (the test range's plan.vehicles, testrange/gen.py; a stock mission's
// own vehicles) read them on the game thread when it was made (#385: about 37 reads, 1.1 s, in the test range).
//
// Both script engines preload through 0x7A3780 on the resource manager [0x20B29A8], group 2 (the scene's):
//  - AngelScript `void Preload(const string& in,int)` (registrations 0x1E6C54 -> 0x1B87E0): the string's buffer
//    (SSO under 8 wchar_t), then `jmp 0x7A3780` at 0x1B87FA (a tail call: the hook returns to the script itself);
//  - BVM native 13 (LoadResource(path,int), bvm-native signatures: 2 slots, 3330 script calls) at 0x21096F:
//    `call 0x7A3780` at 0x210988.
// The hook calls the stock preload first, then, for an app:/object/NAME.sgo, QueueVehicleWeapons on the same manager
// with anyObject (scripts preload enemies and soldiers too: one that is neither in Mods/OBJECT nor a stock vehicle of
// src/vehicle_weapons.inc is no vehicle of the table, and is skipped silently). PreloadMap and the player resources
// (0x1B8800 / 0x225930, 0x1B8CC0) preload no placed vehicle and are not chained.
//
// A script's preloads come before its PreloadPlayerResource, so before MissionStart (module_table.h kMissionState):
// the queued list is therefore not reset there but at the scene group's release (vehicle_weapons.h
// VehicleWeaponsSceneOver), so what the script queues stays queued for the plugin's own vehicles after it, and a
// weapon the last mission queued (freed with its group) is queued again. A RETRY keeps the group and the list: the
// script's preloads there queue no weapon again.
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include "vehicle_weapons.h"
#include <cstdint>

namespace crew {
namespace {
constexpr unsigned kPreload=0x7A3780;
constexpr unsigned kAsPreload=0x1B87E0,kAsPreloadJump=0x1B87FA;
constexpr unsigned kBvmLoadResource=0x21096F,kBvmLoadResourceCall=0x210988;
// cmp qword [rdx+18h],8; jb +3; mov rdx,[rdx]; mov rcx,[rip+1EFA1B7h] (0x20B29A8); mov r9d,r8d; mov r8d,2; jmp 0x7A3780
const unsigned char kAsPreloadSig[]={0x48,0x83,0x7A,0x18,0x08,0x72,0x03,0x48,0x8B,0x12,0x48,0x8B,0x0D,0xB7,0xA1,0xEF,0x01,
                                     0x45,0x8B,0xC8,0x41,0xB8,0x02,0x00,0x00,0x00,0xE9,0x81,0xAF,0x5E,0x00};
// sub rsi,10h; mov r9d,[rsi+10h]; mov r8d,2; mov rdx,[rsi+8]; mov rcx,[rip+1EA2020h] (0x20B29A8); call 0x7A3780
const unsigned char kBvmLoadResourceSig[]={0x48,0x83,0xEE,0x10,0x44,0x8B,0x4E,0x10,0x41,0xB8,0x02,0x00,0x00,0x00,0x48,0x8B,
                                           0x56,0x08,0x48,0x8B,0x0D,0x20,0x20,0xEA,0x01,0xE8,0xF3,0x2D,0x59,0x00};

void ScriptObjectWeapons(void* mgr,const wchar_t* path) noexcept {
    if(!path || vehicle_weapons::ObjectName(path).empty())return;
    const int added=QueueVehicleWeapons(mgr,reinterpret_cast<VehicleWeaponPreloadFn>(image+kPreload),path,true);
    if(added>0)Log("PRELOAD vehicle weapons: %d weapon files queued with the script's %ls",added,path);
}

void __fastcall ScriptPreloadHook(void* mgr,const wchar_t* path,std::int32_t group,std::int32_t arg) {
    reinterpret_cast<VehicleWeaponPreloadFn>(image+kPreload)(mgr,path,group,arg);
    ScriptObjectWeapons(mgr,path);
}

bool Chain(unsigned stub,const unsigned char* sig,std::size_t size,unsigned site,const char* what) noexcept {
    if(!Matches(stub,sig,size)) {
        Log("HOOK script preload %s NOT installed: the bytes at %#x are not the supported build's",what,stub);
        return false;
    }
    bool changed=false;
    if(RedirectCall(image+site,image+kPreload,reinterpret_cast<void*>(&ScriptPreloadHook),changed))return true;
    Log("HOOK script preload %s NOT installed at %#x%s",what,site,changed ? " (half patched)" : "");
    return false;
}
}  // namespace

bool InstallScriptPreload() noexcept {
    const bool as=Chain(kAsPreload,kAsPreloadSig,sizeof(kAsPreloadSig),kAsPreloadJump,"AngelScript Preload");
    const bool bvm=Chain(kBvmLoadResource,kBvmLoadResourceSig,sizeof(kBvmLoadResourceSig),kBvmLoadResourceCall,"BVM LoadResource");
    Log("HOOK script preload vehicle weapons: AngelScript=%d BVM=%d",as ? 1 : 0,bvm ? 1 : 0);
    return as && bvm;
}
}  // namespace crew
