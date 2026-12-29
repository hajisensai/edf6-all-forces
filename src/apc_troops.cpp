// The X-Morph APC's troops (apc_troops.h, apc_troops_logic.h, docs/plans/feature-apc-troops.md).
#include "apc_troops.h"
#include "apc_troops_logic.h"
#include "command_identity.h"
#include "edf_layout.h"
#include "ground_snap.h"
#include "ground_navigation.h"
#include "heli.h"
#include "memory.h"
#include "netprobe.h"
#include "objref.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "scene.h"
#include "support_aircraft.h"
#include "support_call.h"
#include "support_soldier.h"
#include <cmath>
#include <cstring>

namespace crew {
namespace {
// An APC made, waiting for the frame after (the container's own step still runs: its team, its requester event, online
// its registration, 0x5E9050..0x5E91D7) before its squad is planned around it. Each made APC is here once (the vehicle
// step runs once a container) and leaves at its next frame, made or refused.
// `requester`: the container's requester's reference (net_object_ref.h, a player's mission slot) taken when the APC was
// made, all zero offline or with none.
struct Waiting { WeakRef apc; ULONGLONG frame=0; unsigned char requester[32]{}; };
constexpr int kWaiting=8;
Waiting waiting[kWaiting]{};

void Matrix(const float* at,const float* heading,float* out) noexcept {
    const float m[16]={heading[2],0,-heading[0],0,0,1,0,0,heading[0],0,heading[2],0,at[0],at[1],at[2],1};
    std::memcpy(out,m,sizeof(m));
}

// Its squad at the first exit with ground for all four (the rear door, else a side); false: none, or a plan refused.
bool Release(const unsigned char* apc,const unsigned char (&requester)[32]) noexcept {
    const float* m=reinterpret_cast<const float*>(apc+kMatrix);
    const float pos[3]={m[12],m[13],m[14]},forward[3]={m[8],m[9],m[10]};
    for(unsigned exit=0;exit<apc_troops::kExits;++exit) {
        apc_troops::Exit e{};
        if(!apc_troops::ExitAt(pos,forward,exit,&e))break;
        SupportPlan plan{};
        plan.catalogId=static_cast<std::uint32_t>(SupportAirCallCount());   // the infantry squad's catalog
        std::memcpy(plan.requester,requester,sizeof(plan.requester));       // DeployPreparedSquad: its owner's team
        bool ground=true;
        for(unsigned i=0;i<apc_troops::kSquad && ground;++i) {
            float* at=e.at[i];
            ground=groundsnap::Find(at[0],at[2],pos[1],groundsnap::kStandHeight,npc::navigation::Profile{}.maxWaterDepth,
                                    &MapGroundNear,&SeaAt,&MapRay,&at[1]) && std::fabs(at[1]-pos[1])<=apc_troops::kRise;
            if(!ground)break;
            auto& unit=plan.units[plan.count++];
            unit.resourceId=SupportSoldierResource(SupportWeapon::xmInfantry,i==0);
            Matrix(at,e.heading,unit.matrix);
        }
        if(!ground)continue;
        std::memcpy(plan.target,e.target,sizeof(plan.target));
        plan.target[1]=e.at[0][1];
        const bool made=DeployPreparedSquad(plan);
        Log("APCTROOPS APC %p at (%.0f,%.0f,%.0f): its squad %s at its %s",apc,pos[0],pos[1],pos[2],made ? "let off" : "refused",
            exit==0 ? "rear door" : exit==1 ? "left side" : "right side");
        return made;
    }
    Log("APCTROOPS APC %p at (%.0f,%.0f,%.0f): no level ground at its door or sides for its squad",apc,pos[0],pos[1],pos[2]);
    return false;
}

void Step(Waiting& w) noexcept {
    if(!objref::Alive(w.apc)){Log("APCTROOPS APC %p gone before its squad got off",w.apc.obj);return;}
    if(!SupportKindInstalled(SupportWeapon::xmInfantry)){Log("APCTROOPS APC %p: the X-Morph soldiers are not installed, no squad",w.apc.obj);return;}
    if(!SupportSoldiersReady()){Log("APCTROOPS APC %p: support soldiers not ready (%ls), no squad",w.apc.obj,SupportSoldierFailureText());return;}
    __try {Release(w.apc.Obj(),w.requester);}
    __except(EXCEPTION_EXECUTE_HANDLER){Log("APCTROOPS APC %p: release fault",w.apc.obj);}
}
}  // namespace

void ApcTroopsVehicleMade(const unsigned char* vehicle,const wchar_t* sgo,const ObjRef& requester) noexcept {
    // Every machine's container makes its own copy; only the authority lets the squad off (online, its copies reach the
    // others through the support transaction, never from their own APC).
    if(!vehicle || !OnlineHostOnly())return;
    __try {
        if(!apc_troops::IsApcSgo(sgo))return;
    } __except(EXCEPTION_EXECUTE_HANDLER){return;}
    // In a session the squad is its requester's: their live player's reference now, while the container still holds them
    // (offline there is one side and no owner to name: team 0 as every offline plan). Gone, dead or not a player: none,
    // so PvP refuses the squad (PvpRefreshSupportOwner: no team for nobody) and co-op lets it off as anyone's.
    unsigned char owner[32]{};
    if(InSession() && requester && !(objref::Identity(requester)==objref::Life::present && PlayerRequesterOf(requester,owner)))
        Log("APCTROOPS APC %p: its container's requester %p is no live player here: the squad has no owner",vehicle,requester.obj);
    for(auto& w:waiting)if(!w.apc) {
        w.apc=ObjRef::Of(vehicle);w.frame=GameFrame();std::memcpy(w.requester,owner,sizeof(owner));return;
    }
    Log("APCTROOPS APC %p: %d APCs already waiting this frame, no squad for it",vehicle,kWaiting);
}

void ApcTroopsTick() noexcept {
    const ULONGLONG frame=GameFrame();
    for(auto& w:waiting) {
        if(!w.apc || w.frame==frame)continue;
        if(OnlineHostOnly())Step(w);
        else Log("APCTROOPS APC %p: this machine no longer the room's authority, no squad",w.apc.obj);
        w.apc.Reset();
    }
}

void ResetApcTroops() noexcept {
    for(auto& w:waiting){w.apc.Reset();w.frame=0;std::memset(w.requester,0,sizeof(w.requester));}
}
}  // namespace crew
