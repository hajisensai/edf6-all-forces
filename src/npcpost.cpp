// NPC tanks back to their post (docs/notes/npc-ai-design.md §8; ini TankReturnToPost, TankPostHold, TankReverseMax).
//
// The stock tank AI (CarBase action 0x661440, run from slot 7) drives only along a script's route (0x660490) or after a
// target outside its turret's traversal (0x661020 with r8b 1, turn only); otherwise it writes no move at all. A tank its own main gun's
// recoil (fix/npc-tank-recoil) or a ram pushed off its spot stays where it was pushed. So for a tank with an NPC in
// seat 0, no route and nothing to chase, the plugin writes seat 0's stick block the way 0x661020 writes it, in the
// vehicle's input slot 55 before the stock input reads it (0x67F0A9 / 0x67F14A for the tanks, 0x65A49F for the Grape):
// the stock action of this frame has written (or cleared) the block already, the next one clears it again, so the
// write holds for exactly the read it is meant for (§8.1).
// The post: a map command's guard point (NpcPostCommand), else where the stock spawn left its navigation target
// (+0x25E0, set from the spawn position by slot 6 0x6731C0, kept while it has no route), else where it was first seen.
// Online: the host alone (the NPC driver has no network identity: every machine takes itself for its authority,
// docs/re/online-re.md §3.4; the plugin adds no second opinion).
// The families (the user 2026-10-07: "所有载具都要支持ai"; docs/re/ground-ai-re.md): every one has a stock AI that only
// follows a route or turns onto a target, never back to a spot.
//  - CarBase (slot 72 0x661440): tanks, the Titan, the bikes, the Grape, the trucks, the rescue vehicle; as above.
//  - the Begaruta family (slot 4 0x644350: 504, Begaruta, the 612 Nix, the Proteus): its AI think 0x63C1C0 writes seat
//    0's stick by 0x63BDA0, the tanks' convention to the constant (steer -clamp(10 x bearing), throttle -1 / +1, the
//    reverse past 2.199) but for turning on the spot past 0.9425 (0x17A3C00); the input 0x641800 (slot 4) reads it
//    whoever sits. Written before the stock slot 4.
//  - the Barga (501_FortressRobo): its AI (slot 7, 0x60A520) fills the vehicle's own block +0x1610 and slot 4 0x60AEC0
//    copies that block when the vehicle is on the AI table, seat 0's sticks otherwise. Driven by the stock walk
//    0x604400(vehicle, block, point, speed, radius) (its signs its own: turn +0x14 = +-1, forward +8 = speed), into the
//    block and, mapped as the copy maps them, into seat 0 (forward = -LY, turn = -RX). A mission's own AI Barga
//    (mission_crew.h MissionAiVehicle) keeps no post until the player gives it one: its stock walk is the script's.
// Its own goal (npc_goal_logic.h, docs/plans/feature-2026-12-14-npc-goal.md; a CarBase's and a mech's, the Barga's walk is the
// stock AI's): with no order of the player's on it, the post is its goal's point: a hold of its post (the base: the post
// it had), a friendly squad under pressure helped, a regroup after losses. The map's order goes over it; released, the
// newest goal is taken up.
// What the plugin wrote last is remembered: a stick still holding it is the plugin's, not the stock AI driving (a
// frame without the AI pass clears nothing), and it is taken back when the drive ends.
#include "campaign_field.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "heli.h"
#include "mapcmd.h"
#include "npcai.h"
#include "fleet_escort.h"
#include "body506.h"
#include "layout.h"
#include "online_authority.h"
#include "memory.h"
#include "mission_crew.h"
#include "support_arrival.h"
#include "npc_logic.h"
#include "ground_navigation.h"
#include "npc_mark.h"
#include "ifc_model.h"
#include "tactical.h"
#include "mech_jump.h"
#include "origin_shift.h"
#include <cmath>
#include <cstring>
#include <cwchar>
#include <memory>
#include <new>

namespace crew {
namespace {
constexpr std::size_t kSlotAi=72,kSlotUpdate=4;
constexpr unsigned kTankAi=0x661440;                 // CarBase's AI action: every tank, the Titan, the Grape
// Stable class identities: InstallInputs replaces each family's slot 4 with its InputHook, so the
// current slot value cannot identify the class once the plugin starts running.
constexpr unsigned kBegarutaVtables[]={0x17DA960,0x17DD440,0x17DE0A8,0x17DEC40};
constexpr unsigned kVtBarga=0x17D98C8;               // 501_FortressRobo
constexpr unsigned kBargaWalk=0x604400;
const unsigned char kBargaWalkSig[]={0x40,0x53,0x48,0x81,0xEC,0x80,0x00,0x00,0x00,0x0F,0x29,0x74,0x24,0x70,0x48,0x8B};
constexpr std::size_t kBargaBlock=0x1610,kBargaForward=0x8,kBargaTurn=0x14;
constexpr std::size_t kSeatRightX=0x2D0;
constexpr std::size_t kRoute=0x4A8;
constexpr std::size_t kTarget=0x518;                 // the stock AI's target (0x63C328, 0x661667)
constexpr std::size_t kStockGoal=0x25E0;             // the navigation target (the spawn position until a route)
constexpr std::size_t kDriveMode=0x1AD0;             // bit 0 clear: slot 55 does not read the stick (dl = 0)
constexpr std::size_t kSeatSteer=0x2C0,kSeatThrottle=0x2C4;
constexpr float kBackAngle=2.199f;                  // 0x17DEBAC: the stock reverses past this off the nose
constexpr float kReverseMoveMax=1.0e9f;             // m: a REVERSE MOVE backs onto its point however far it is
constexpr float kTurnOnSpot=0.314159f;              // 0x17A3E04: the stock turns on the spot past this
constexpr float kBackHold=1.5f;                     // m: a back-off is there this near its point (tactical.h BackOffGoal)
constexpr float kMechTurnOnSpot=0.9424778f;         // 0x17A3C00: the Begaruta family's (0x63BDA0)
constexpr float kGoalNear=30.0f;                    // m: +0x25E0 this near when first seen is its spawn point
constexpr ULONGLONG kStaleMs=2000,kLogMs=2000;
constexpr int kMaxPosts=64;
constexpr float kGoalRouteM=60.0f;                  // m: a hold's point farther than this is driven to by a route
constexpr int kGoalFriendsMost=64;

enum class Family : std::uint8_t { none, carBase, mech, barga };
// wrote/last: the plugin's last write to the two channels it drives (steer / throttle, the Barga's turn / forward).
struct Post {
    ObjRef ref; ULONGLONG seen,loggedAt; float at[3],home[3]; bool commanded; bool active; bool landing;
    fleetescort::Slot formation{};
    Command cmd; bool wrote; float last[2]; float routeArrival; ObjRef focus{},escort{};
    npcgoal::State goal{}; bool goalSet=false,goalDriving=false; float goalArrival=0.0f;   // its own goal (PostGoal)
};
Post posts[kMaxPosts]{};
std::unique_ptr<npc::navigation::RouteState> paths[kMaxPosts];
struct PendingPost { ObjRef ref; float at[3]; float routeArrival; };
PendingPost pendingPosts[kMaxPosts]{};
// The room's origin moved: the posts, their orders and goals with it (origin_shift.h); `paths` start again by themselves
// (navchanges::Changed over the whole map).
OriginShiftHook postShift([](const float* off) noexcept {
    for(auto& p:posts) {
        if(!p.ref)continue;
        AddOffset(p.at,off);AddOffset(p.home,off);
        if(mapcmd::PointOrder(p.cmd.order))AddOffset(p.cmd.at,off);
        if(p.goalSet)npcgoal::MoveOrigin(p.goal,off);
    }
    for(auto& p:pendingPosts)if(p.ref)AddOffset(p.at,off);
});
ULONGLONG fullLoggedAt=0;

Family FamilyOf(const unsigned char* v) noexcept {
    const auto vt=At<void* const*>(v,0);
    if(!Readable(vt,(kSlotUpdate+1)*8))return Family::none;
    if(vt==reinterpret_cast<void* const*>(image+kVtBarga))return Family::barga;          // 54 slots: no slot 72
    for(const unsigned rva:kBegarutaVtables)
        if(vt==reinterpret_cast<void* const*>(image+rva))return Family::mech;            // 57 slots: no slot 72
    return Readable(vt,(kSlotAi+1)*8) && vt[kSlotAi]==image+kTankAi ? Family::carBase : Family::none;
}

Post* PostOf(const unsigned char* v,ULONGLONG ms) noexcept {
    Post* slot=nullptr;
    for(auto& p:posts) {
        if(p.ref.Is(v) && p.seen && ms-p.seen<=kStaleMs)return &p;
        if(p.ref.Is(v)){slot=&p;break;}
        if(!slot && (!p.ref || p.ref.obj==v || ms-p.seen>kStaleMs))slot=&p;
    }
    if(!slot) {
        if(ms-fullLoggedAt>10000){fullLoggedAt=ms;Log("NPCPOST table full: v=%p keeps no post",v);}
        return nullptr;
    }
    // After a player or script drove it, even the old spawn goal nearby is no longer its post.
    const bool resumed=slot->ref.Is(v);
    npcmark::Assign(slot->focus,{});npcmark::Assign(slot->escort,{});paths[slot-posts].reset();*slot=Post{};
    slot->ref=ObjRef::Of(v);
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    const float* goal=reinterpret_cast<const float*>(v+kStockGoal);   // a CarBase's only
    // A paradrop already has its crew at altitude. Keep the tank
    // selectable but establish its ground post at actual touchdown.
    slot->landing=!ArrivalSettled(v);
    const bool spawn=!resumed && !slot->landing && FamilyOf(v)==Family::carBase &&
        std::isfinite(goal[0]+goal[1]+goal[2]) && npc::Horiz(pos,goal)<kGoalNear && std::fabs(pos[1]-goal[1])<kGoalNear;
    std::memcpy(slot->at,spawn ? goal : pos,12);
    std::memcpy(slot->home,slot->at,12);
    if(fleetescort::enabled && MissionAiVehicle(v) && FamilyOf(v)!=Family::barga) {
        slot->formation=fleetescort::Station(slot->home,false);
        if(slot->formation.lane>=0 && Cfg().debug)
            Log("STEEL armor v=%p lane=%d offset=(%.0f,%.0f)",v,slot->formation.lane,slot->formation.across,slot->formation.along);
    }
    Log("NPCPOST v=%p %s post (%.0f,%.0f,%.0f)",v,spawn ? "spawn" : "first-seen",slot->at[0],slot->at[1],slot->at[2]);
    return slot;
}

// The two channels the plugin drives: seat 0's steer / throttle, the Barga's block turn / forward.
float* Channel(unsigned char* v,Family f,int i) noexcept {
    if(f==Family::barga)return reinterpret_cast<float*>(v+kBargaBlock+(i==0 ? kBargaTurn : kBargaForward));
    return reinterpret_cast<float*>(SeatAt(v,0)+(i==0 ? kSeatSteer : kSeatThrottle));
}

// Slot 7 clears the seat block (0x673330..0x673349; the Begaruta family's 0x643530 every seat's, the Barga's its block),
// then runs the stock action. Respect what that action actually wrote (0x6616EB tests turret traversal, not weapon
// range, and 0x66172E turns towards an out-of-arc enemy), not what the plugin left there itself.
bool StockDriving(unsigned char* v,Family f,const Post& p) noexcept {
    const float c0=*Channel(v,f,0),c1=*Channel(v,f,1);
    if(c0==0.0f && c1==0.0f)return false;
    return !(p.wrote && c0==p.last[0] && c1==p.last[1]);
}

void Write(unsigned char* v,Family f,Post& p,float c0,float c1) noexcept {
    *Channel(v,f,0)=c0;*Channel(v,f,1)=c1;
    if(f==Family::barga) {   // off the AI table slot 4 reads seat 0 instead: forward = -LY, turn = -RX
        unsigned char* const seat=SeatAt(v,0);
        Put<float>(seat,kSeatThrottle,-c1);Put<float>(seat,kSeatRightX,-c0);
    }
    p.wrote=c0!=0.0f || c1!=0.0f;p.last[0]=c0;p.last[1]=c1;
}

// The drive ended: what the plugin left is taken back (a frame without the AI pass would keep it going).
void TakeBack(unsigned char* v,Family f,Post& p) noexcept {
    if(p.wrote && *Channel(v,f,0)==p.last[0] && *Channel(v,f,1)==p.last[1])Write(v,f,p,0.0f,0.0f);
    p.wrote=false;
}

using BargaWalkFn=bool(__fastcall*)(void*,void*,const float*,float,float);
bool BargaWalkOk() noexcept {
    static int ok=0;
    if(!ok)ok=Matches(kBargaWalk,kBargaWalkSig,sizeof(kBargaWalkSig)) ? 1 : -1;
    return ok>0;
}

bool Available(const Post& p,ULONGLONG ms) noexcept {
    const auto v=static_cast<const unsigned char*>(p.ref.obj);
    if(!Readable(v,kTeam+4))return false;
    const int team=At<int>(v,kTeam);
    return (team==0 || team==kTeamFriend || team==kTeamVehicle) && Cfg().enabled && Cfg().customNpcAi &&
        p.seen && ms-p.seen<=500 && Readable(v,kMatrix+64) && p.ref.Is(v) && !v[kDead] && FamilyOf(v)!=Family::none &&
        !At<const void*>(v,kRoute) && NpcDriver(v);
}

void DropPending(const unsigned char* v) noexcept {
    for(auto& p:pendingPosts)if(p.ref.Is(v))p=PendingPost{};
}
bool MapPost(const Post& p) noexcept {
    // Both the entry planner and map orders set commanded. Only an
    // accepted map drive owns a local path without an entry radius.
    return p.commanded && !p.routeArrival && paths[&p-posts];
}
bool HadRoutePost(const unsigned char* v) noexcept {
    for(const auto& p:posts)if(p.ref.Is(v) && p.seen && p.routeArrival>0)return true;
    return false;
}

void Relinquish(const unsigned char* v) noexcept {
    for(auto& p:posts)if(p.ref.Is(v)) {
        const ObjRef ref=p.ref;
        npcmark::Assign(p.focus,{});npcmark::Assign(p.escort,{});paths[&p-posts].reset();p=Post{};p.ref=ref;
    }
}
}  // namespace

bool NpcDrivable(const unsigned char* v) noexcept { return FamilyOf(v)!=Family::none; }

namespace {
// --- The mech's AI attack table (the user 2026-10-10: "npc操控的尼克斯依然没法开火") ---
// The Begaruta family's fire step 0x63AD50 (from the AI think 0x63C1C0 -> 0x63AC40, seat 0) pulls a weapon's trigger only
// when the vehicle's attack table holds a row {min range, max range, seat, weapon index} for that seat's weapon and the
// target is inside its range (0x63B274..0x63B30B sets [rsp+0x31]; 0x63B49D skips the trigger without it). Slot 6 0x642970
// fills the table (0x642DBC: the container at veh+0x1FE8, data +0x1FF0, capacity +0x1FF8, size +0x2000, 16-byte rows)
// from the SGO's `ai_attack_setting` only for a mech spawned as an AI (V504_BEGARUTA_AI has it; every _MISSION / call-in
// SGO and every Nix SGO lack it). A player-called mech with a real NPC soldier at the wheel therefore aims, turns and
// walks but never fires. The plugin gives such a mech the rows the stock AI version carries: one per weapon of every seat,
// from 0 to that weapon's own range. Every seat, not seat 0's alone: the Proteus's AI think 0x648F70 runs the same entry
// 0x63AC40 for seats 1..n-1 (0x649055..0x6490AA) and VEHICLE407_BIGBEGARUTA_AI's rows are seats 0, 1, 2 and 3; the
// Proteus's _MISSION / call-in seat 0 holds no weapon (its guns and launcher are seats 1-3: vehicle_weapon_setting), so
// seat-0 rows alone left an NPC-driven Proteus with an empty table, never firing (report #12, 2026-10-11). A table the
// SGO filled (size > 0) is never touched.
// The same slot 6 block also sets the fire step's aim origin, veh+0x2008 = the `spine` bone's record (0x642C1B..0x642CA8:
// 0x11002A0 finds the index, 0x1100280 the record): with it null 0x63AED9 faults every frame. Set the same way here; a
// model with no `spine` (V614_PROTEUS_MK2: body, neck; the stock never runs its AI) takes its seat-0 aim bone of the SGO's
// begaruta_pilot_class (`neck`, then `body`) instead (kAimOriginBones).
constexpr std::size_t kAttackTable=0x1FE8,kAttackData=0x1FF0,kAttackCap=0x1FF8,kAttackSize=0x2000;
constexpr unsigned kAttackRead=0x63B274,kAttackRelease=0x646300,kGameNew=0x12D85B0;
constexpr std::size_t kWeaponReach=0x224;   // npcai.cpp kArmReach
constexpr std::size_t kAimOrigin=0x2008;
constexpr std::uint64_t kAttackRows=16;     // the seat holder limit npcai.cpp uses (and the rows of all seats together)
constexpr const wchar_t* kAimOriginBones[]={L"spine",L"neck",L"body"};
const unsigned char kAttackReadSig[]={0x49,0x8B,0x9F,0xF0,0x1F,0x00,0x00,0x45,0x32,0xC0,0x49,0x8B,0x8F,0x00,0x20,0x00,0x00,
                                      0x48,0xC1,0xE1,0x04,0x48,0x03,0xCB,0x44,0x88,0x44,0x24,0x31,0x48,0x3B,0xD9,0x74,0x7A,
                                      0x48,0x63,0x43,0x08,0x49,0x3B,0xC5,0x75,0x09,0x48,0x63,0x43,0x0C};
const unsigned char kAttackReleaseSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x8B,0x49,0x08,0x48,0x85,0xC9};
struct AttackRow { float minRange,maxRange; std::int32_t seat,weapon; };
static_assert(sizeof(AttackRow)==16,"the stock row");
using GameNewFn=void*(*)(std::size_t);
using AttackReleaseFn=void(__fastcall*)(void*);

bool AttackTableOk() noexcept {
    static int ok=0;
    if(!ok) {
        ok=Matches(kAttackRead,kAttackReadSig,sizeof(kAttackReadSig)) &&
           Matches(kAttackRelease,kAttackReleaseSig,sizeof(kAttackReleaseSig)) ? 1 : -1;
        Log("NPCPOST mech attack table: %s",ok>0 ? "on" : "off (native profile mismatch)");
    }
    return ok>0;
}

// The rows for every seat's weapons (seat index, holder order = the fire step's weapon index); 0 when none has a range.
std::uint64_t AttackRows(unsigned char* v,AttackRow* rows) noexcept {
    std::uint64_t count=0;
    for(unsigned k=0;k<SeatCount(v) && k<edf::kMaxSeats;++k) {
        unsigned char* const seat=SeatAt(v,k);
        const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
        const auto n=At<std::uint64_t>(seat,kSeatWeaponCount);
        if(!n || n>kAttackRows || !Readable(holders,n*8))continue;
        for(std::uint64_t i=0;i<n && count<kAttackRows;++i) {
            if(!Readable(holders[i],kHolderWeapon+8))continue;
            const auto w=At<const unsigned char*>(holders[i],kHolderWeapon);
            if(!Readable(w,kWeaponReach+4))continue;
            const float reach=At<float>(w,kWeaponReach);
            if(std::isfinite(reach) && reach>0.0f)
                rows[count++]=AttackRow{0.0f,reach,static_cast<std::int32_t>(k),static_cast<std::int32_t>(i)};
        }
    }
    return count;
}

// The record of the bone `name` in the vehicle's model (what 0x1100280 returns for 0x11002A0's index): the layout of
// body506.h BoneRecord506, looked up here so the files compiled with this one need not link body506.cpp.
unsigned char* BoneRecordNamed(unsigned char* v,const wchar_t* name) noexcept {
    const unsigned char* const inst=v+kModelInst506;
    if(!Readable(inst,kInstBoneCount+4))return nullptr;
    const auto count=At<std::int32_t>(inst,kInstBoneCount);
    const auto bones=At<unsigned char*>(inst,kInstBones506);
    if(count<=0 || count>256 || !Readable(bones,static_cast<std::size_t>(count)*kBoneStride))return nullptr;
    for(std::int32_t i=0;i<count;++i) {
        unsigned char* const rec=bones+static_cast<std::size_t>(i)*kBoneStride;
        const auto n=At<const wchar_t*>(rec,0);
        if(n && Readable(n,32) && std::wcsncmp(n,name,16)==0)return rec;
    }
    return nullptr;
}

// Slot 6 also resolves begaruta_aiming_shape into a vector of {MAB locator, current bone} pairs.
// Nix's spine uses the model's authored bone axes, not the vehicle's forward/up axes. Its SGO locator
// supplies the rotation that the stock fire solver expects. Falling back to spine despite a declared
// locator turns a target straight ahead into a vertical target and drives the pilot's pitch to a stop.
constexpr std::size_t kMechAimShapes=0x2010;
constexpr unsigned kMechFindLocator=0x6BADD0,kMechResizeShapes=0x648D00;
const unsigned char kMechFindLocatorSig[]={0x40,0x53,0x55,0x56,0x57,0x41,0x56,0x41,0x57};
const unsigned char kMechResizeShapesSig[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x41,0x08,0x4C,0x8B,0xC9,0x4C,0x8B,0x11};
struct MechShape { const void* definition;unsigned char* bone; };
static_assert(sizeof(MechShape)==16,"native locator pair");
struct MechVariant { unsigned char value[16]{};std::uint16_t tag=ifcmodel::kValueless;unsigned char pad[6]{}; };
struct MechVariantTable { unsigned table;unsigned functions[3]; };
constexpr MechVariantTable kMechVariantTables[]={
    {0x179EBA8,{0x238F90,0x238DF0,0x239060}}, // find named member
    {0x179EAF0,{0x238FE0,0x238E50,0x2390D0}}, // get member / array entry
    {0x17A1CE0,{0x267870,0x267850,0x267880}}, // semantic type (3 = array)
    {0x179EEF0,{0x240AE0,0x240AD0,0x240AF0}}, // array count
    {0x179EAD8,{0x238FC0,0x238E00,0x239090}}, // string pointer
    {0x1765220,{0x89930,0x89920,0x89940}},   // release each native variant alternative
};
bool MechShapeNativeOk() noexcept {
    if(!Matches(kMechFindLocator,kMechFindLocatorSig,sizeof(kMechFindLocatorSig)) ||
       !Matches(kMechResizeShapes,kMechResizeShapesSig,sizeof(kMechResizeShapesSig)))return false;
    for(const auto& table:kMechVariantTables) {
        if(!Readable(image+table.table,sizeof(void*)*3))return false;
        for(unsigned i=0;i<3;++i)
            if(At<const void*>(image+table.table,i*8)!=image+table.functions[i])return false;
    }
    return true;
}
void ReleaseMechVariant(MechVariant& value) noexcept {
    if(value.tag<ifcmodel::kVariantAlternatives) {
        unsigned char ignored=0;
        ifcmodel::Visitor(image,0x1765220,value.tag)(&value,&ignored);
        value.tag=ifcmodel::kValueless;
    }
}
bool CurrentMechBone(const unsigned char* v,const void* bone) noexcept {
    const auto* inst=v+kModelInst506;
    const auto bones=At<unsigned char*>(inst,kInstBones506);
    const auto count=At<std::int32_t>(inst,kInstBoneCount);
    if(!bones || count<=0 || count>256 || !Readable(bones,static_cast<std::size_t>(count)*kBoneStride))return false;
    const auto begin=reinterpret_cast<std::uintptr_t>(bones),at=reinterpret_cast<std::uintptr_t>(bone);
    return at>=begin && at-begin<static_cast<std::size_t>(count)*kBoneStride && (at-begin)%kBoneStride==0;
}
bool MechShapeVector(unsigned char* v,MechShape** data,std::size_t* count) noexcept {
    if(!Readable(v+kMechAimShapes,24,true))return false;
    const auto begin=At<std::uintptr_t>(v,kMechAimShapes),end=At<std::uintptr_t>(v,kMechAimShapes+8),cap=At<std::uintptr_t>(v,kMechAimShapes+16);
    if(!begin) {if(end || cap)return false;*data=nullptr;*count=0;return true;}
    if(end<begin || cap<end || (end-begin)%sizeof(MechShape) || (cap-begin)%sizeof(MechShape) ||
       (cap-begin)/sizeof(MechShape)>256 || !Readable(reinterpret_cast<void*>(begin),cap-begin,true))return false;
    *data=reinterpret_cast<MechShape*>(begin);*count=(end-begin)/sizeof(MechShape);return true;
}
bool ResolveMechShape(unsigned char* v,const MechVariant& value,MechShape* out) noexcept {
    if(value.tag>=ifcmodel::kVariantAlternatives)return false;
    unsigned char type=0;
    ifcmodel::Visitor(image,0x17A1CE0,value.tag)(&value,&type);
    if(type!=1)return false; // a declared, malformed value must not silently become the spine fallback
    const wchar_t* name=nullptr;
    ifcmodel::Visitor(image,0x179EAD8,value.tag)(&value,&name);
    if(!name)return false;
    unsigned length=0;
    for(;length<256;++length) {if(!Readable(name+length,sizeof(wchar_t)))return false;if(!name[length])break;}
    if(!length || length==256)return false;
    using FindLocatorFn=bool(__fastcall*)(void*,MechShape*,int,const wchar_t*);
    *out={};
    return reinterpret_cast<FindLocatorFn>(image+kMechFindLocator)(v+0xE40,out,0,name) &&
        Readable(out->definition,0x20) && CurrentMechBone(v,out->bone);
}
bool EnsureMechAimShapes(unsigned char* v) noexcept {
    if(!Readable(v+0x100,sizeof(MechVariant)))return false;
    const auto root=ifcmodel::AlternativeOf(v+0x100);
    const auto absent=[v]() noexcept {
        MechShape* data=nullptr;std::size_t count=0;
        // No declaration can authenticate an old nonempty locator table after a model/SGO change.
        // Preserve an actually empty native fallback; never consume or reset an unproven old pair.
        return MechShapeVector(v,&data,&count) && count==0;
    };
    if(root>=ifcmodel::kVariantAlternatives || !MechShapeNativeOk())return false;
    MechVariant value{},child{};
    bool ready=false;
    __try {
      __try {
        ifcmodel::Find find{L"begaruta_aiming_shape",-1};
        ifcmodel::Visitor(image,ifcmodel::kVariantFind,root)(v+0x100,&find);
        if(find.index<0){ready=absent();__leave;} // an older Begaruta really has no locator declaration
        ifcmodel::Get get{&value,find.index};
        ifcmodel::Visitor(image,ifcmodel::kVariantGet,root)(v+0x100,&get);
        if(value.tag>=ifcmodel::kVariantAlternatives)__leave;
        unsigned char type=0;
        ifcmodel::Visitor(image,0x17A1CE0,value.tag)(&value,&type);
        std::int32_t count=1;
        if(type==3)ifcmodel::Visitor(image,0x179EEF0,value.tag)(&value,&count);
        if(count<=0 || count>static_cast<std::int32_t>(edf::kMaxSeats))__leave;
        MechShape staged[edf::kMaxSeats]{};
        for(std::int32_t i=0;i<count;++i) {
            const MechVariant* entry=&value;
            if(type==3) {
                ReleaseMechVariant(child);
                ifcmodel::Get pick{&child,i};
                ifcmodel::Visitor(image,ifcmodel::kVariantGet,value.tag)(&value,&pick);
                entry=&child;
            }
            if(!ResolveMechShape(v,*entry,staged+i))__leave;
        }
        MechShape* data=nullptr;std::size_t previous=0;
        if(!MechShapeVector(v,&data,&previous))__leave;
        if(previous==static_cast<std::size_t>(count) && !std::memcmp(data,staged,sizeof(MechShape)*count)){ready=true;__leave;}
        if(previous!=static_cast<std::size_t>(count)) {
            using ResizeFn=void(__fastcall*)(void*,std::size_t);
            reinterpret_cast<ResizeFn>(image+kMechResizeShapes)(v+kMechAimShapes,static_cast<std::size_t>(count));
            if(!MechShapeVector(v,&data,&previous) || previous!=static_cast<std::size_t>(count))__leave;
        }
        std::memcpy(data,staged,sizeof(MechShape)*count);ready=true;
      } __finally {ReleaseMechVariant(child);ReleaseMechVariant(value);}
    } __except(EXCEPTION_EXECUTE_HANDLER) {ready=false;}
    return ready;
}

bool EnsureMechAiSetup(unsigned char* v) noexcept {
    if(!Readable(v,kAimOrigin+8) || !AttackTableOk())return false;
    const auto* inst=v+kModelInst506;
    const auto bones=At<unsigned char*>(inst,kInstBones506);
    const auto boneCount=At<std::int32_t>(inst,kInstBoneCount);
    const auto validOrigin=[bones,boneCount](const void* origin) noexcept {
        if(!bones || boneCount<=0 || boneCount>256 || !Readable(bones,static_cast<std::size_t>(boneCount)*kBoneStride))return false;
        const auto begin=reinterpret_cast<std::uintptr_t>(bones),at=reinterpret_cast<std::uintptr_t>(origin);
        return at>=begin && at-begin<static_cast<std::size_t>(boneCount)*kBoneStride && (at-begin)%kBoneStride==0;
    };
    if(!validOrigin(At<const void*>(v,kAimOrigin))) {
        unsigned char* origin=nullptr;
        for(const wchar_t* name:kAimOriginBones)if(!origin && validOrigin(BoneRecordNamed(v,name)))origin=BoneRecordNamed(v,name);
        Put<unsigned char*>(v,kAimOrigin,origin);
        if(!origin)return false;
    }
    if(!EnsureMechAimShapes(v))return false;
    if(At<std::uint64_t>(v,kAttackSize))return true;
    AttackRow rows[kAttackRows];
    const std::uint64_t count=AttackRows(v,rows);
    if(!count)return false;
    auto data=At<AttackRow*>(v,kAttackData);
    if(!data || At<std::uint64_t>(v,kAttackCap)<count) {
        // Grown as 0x642970 grows it: the game's operator new (below 0x1000 bytes, as here, unaligned), so the stock
        // release 0x646300 and the vehicle's destructor free it.
        auto fresh=static_cast<AttackRow*>(reinterpret_cast<GameNewFn>(image+kGameNew)(count*sizeof(AttackRow)));
        if(!fresh)return false;
        if(data)reinterpret_cast<AttackReleaseFn>(image+kAttackRelease)(v+kAttackTable);
        data=fresh;
        Put<AttackRow*>(v,kAttackData,data);Put<std::uint64_t>(v,kAttackCap,count);
    }
    std::memcpy(data,rows,count*sizeof(AttackRow));
    Put<std::uint64_t>(v,kAttackSize,count);
    Log("NPCPOST v=%p mech attack table: %llu row(s) for its NPC driver (the SGO has no ai_attack_setting), seats %d..%d, first reach %.0f m",
        v,static_cast<unsigned long long>(count),rows[0].seat,rows[count-1].seat,rows[0].maxRange);
    return true;
}
// A rejected AI preparation must not leave its previous frame's held trigger or aiming stick alive.
// Match native 0x62C120 only for seats this machine currently owns; human/remote/empty seats are untouched.
void NeutralNpcMechInputs(unsigned char* v) noexcept {
    const auto& c=Cfg();
    if(!c.enabled || !c.customNpcAi || v[kDead] || FamilyOf(v)!=Family::mech || !NpcDriver(v) || !IsOnlineAuthority(v))return;
    for(unsigned i=0;i<SeatCount(v);++i) {
        auto* seat=SeatAt(v,i);
        if(AnyPlayerIn(seat) || (i!=0 && !AiGunner(v,seat)) || !Readable(seat+0x2C0,0x2A,true))continue;
        std::memset(seat+0x2C0,0,0x2A);
        Put<float>(seat,0x2CC,1.0f);Put<float>(seat,0x2DC,1.0f);
    }
}
}  // namespace

namespace {
// The goal's point taken up (a new goal, or the player's order released): the post moved onto it; a route to it but for a
// hold close by (the post drive as it always was); a hold's arrival the post's (TankPostHold), the others' their radius.
void ArmGoal(unsigned char* v,Post& p) noexcept {
    const npcgoal::Goal& g=p.goal.current;
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    std::memcpy(p.at,g.at,12);
    p.goalArrival=g.kind==npcgoal::Kind::hold ? 0.0f : g.radius;
    paths[&p-posts].reset();
    if(g.kind!=npcgoal::Kind::hold || npc::Horiz(pos,g.at)>kGoalRouteM)
        paths[&p-posts].reset(new(std::nothrow) npc::navigation::RouteState{});
    p.active=false;
}
// Once a frame: a Step every npcgoal::kThinkMs (its power the hull's hp, the enemy groups and the friendly squads'
// pressure from npcai.cpp), under the player's order too (the goal kept up to date, driving nothing); with none on it
// (`drive`), the goal taken up when it changes or it starts driving.
void PostGoal(unsigned char* v,Post& p,ULONGLONG ms,bool drive) noexcept {
    if(!p.goalSet){
        auto base=npcgoal::HoldBase(p.home);
        campaign::DefaultGoal(v,p.home,base);
        npcgoal::SetBase(p.goal,base);p.goalSet=true;
    }
    bool changed=false;
    if(npcgoal::Due(p.goal,ms)) {
        const bool firstThink=p.goal.thought==0;
        const float* pos=reinterpret_cast<const float*>(v+kPosition);
        npcgoal::Group groups[npcgoal::kGroupsMost];
        npcgoal::Friend friends[kGoalFriendsMost];
        npcgoal::Context c;
        c.ms=ms;std::memcpy(c.at,pos,12);c.leash=Cfg().npcGoalLeash;
        const float hp=At<float>(v,kHp);c.power=std::isfinite(hp) && hp>0.0f ? hp : 0.0f;
        c.groupCount=NpcGoalGroups(pos,groups,static_cast<int>(npcgoal::kGroupsMost),&c.engaged);c.groups=groups;
        c.friendCount=NpcGoalFriends(friends,kGoalFriendsMost);c.friends=friends;
        changed=npcgoal::Step(p.goal,c);
        // Stagger subsequent 1 Hz thinks across vehicle slots so spawned formations do not spike in lockstep.
        if(firstThink) {
            const ULONGLONG stagger=(static_cast<ULONGLONG>(&p-posts)*53ull)%npcgoal::kThinkMs;
            if(ms>stagger)p.goal.thought=ms-stagger;
        }
        if(changed && Cfg().debug)Log("NPCPOST v=%p goal %s (%.0f,%.0f,%.0f), strength %.2f",v,npcgoal::Name(p.goal.current.kind),
                                      p.goal.current.at[0],p.goal.current.at[1],p.goal.current.at[2],npcgoal::Strength(p.goal,c.power));
    }
    if(!drive){p.goalDriving=false;return;}
    if(p.goal.current.kind==npcgoal::Kind::none)return;
    if(changed || !p.goalDriving)ArmGoal(v,p);
    p.goalDriving=true;
}
}  // namespace

void NpcPostInput(unsigned char* v) noexcept {
    if(!Cfg().customNpcAi || v[kDead])return;
    const Family f=FamilyOf(v);
    if(f==Family::mech && NpcDriver(v) && IsOnlineAuthority(v) && !EnsureMechAiSetup(v))
        NeutralNpcMechInputs(v); // navigation may still supply its legitimate left-stick command below
    if(f==Family::none || (f==Family::barga && !BargaWalkOk()))return;
    if(!NpcDriver(v)) {
        // Not NPC-driven (the player took the wheel, or nobody): its post is forgotten; an NPC later starts from where it is.
        const auto* driver=SeatCount(v)>0 ? SeatAt(v,0) : nullptr;
        if(HadRoutePost(v) || (driver && AnyPlayerIn(driver)))DropPending(v);
        Relinquish(v);
        return;
    }
    if(At<const void*>(v,kRoute)){DropPending(v);Relinquish(v);return;} // even a short script route invalidates the old post
    const ULONGLONG ms=GameMs();
    Post* const p=PostOf(v,ms);
    if(!p)return;
    p->seen=ms;
    if(p->landing) {
        if(!ArrivalSettled(v))return;   // no drive, route checks or goal seeded in midair
        p->landing=false;
        std::memcpy(p->home,v+kPosition,12);
        if(!p->commanded || p->escort)std::memcpy(p->at,p->home,12);
    }
    if(!IsOnlineAuthority(v)){p->active=false;p->wrote=false;return;} // clients publish read-only map rows
    for(auto& request:pendingPosts)if(request.ref.Is(v)) {
        std::memcpy(p->at,request.at,12);p->commanded=true;p->routeArrival=request.routeArrival;
        npcmark::Assign(p->escort,{});paths[p-posts].reset();
        p->cmd=Command{Order::guard,{request.at[0],request.at[1],request.at[2]}};
        request=PendingPost{};break;
    }
    // Once the scenario route ends the unit is commandable. Player orders,
    // focus and support navigation always supersede its moving default post.
    const bool screening=!p->commanded && p->cmd.order==Order::none && !p->routeArrival &&
                         !p->focus && !p->escort && fleetescort::Goal(p->formation,p->at);
    // BACKING OFF (tactical.h BackOffGoal): an enemy so close none of its guns lays on it (vehicle_target.cpp TacticalPick,
    // under the lowest stop or inside the barrel) has it reverse straight away to the stand-off its guns need, its front
    // kept to the enemy (backAngle 0: tail onto the point). Before the post and the stock-driving checks: it holds with
    // or without a post, for at most kBackMs, and gives up stuck (tactical_team.h StepBackOff).
    if(f==Family::carBase && (At<std::uint32_t>(v,kDriveMode)&1)) {
        const float* pos=reinterpret_cast<const float*>(v+kPosition);
        float back[3];
        if(tactical::BackOffGoal(v,pos,ms,back)) {
            const float* m=reinterpret_cast<const float*>(v+kMatrix);
            const npc::Steer s=npc::ReturnToPost(pos,m,m+8,back,kBackHold,kReverseMoveMax,0.0f,kTurnOnSpot);
            if(s.active) {
                p->active=false;   // the post drive resumes from where the back-off leaves it
                Write(v,f,*p,npc::SteerStick(s),npc::ThrottleStick(s));
                if(Cfg().debug && ms-p->loggedAt>kLogMs) {
                    p->loggedAt=ms;
                    Log("NPCPOST v=%p backing off a close enemy (%.1f m to go, reverse=%d)",v,s.dist,s.reverse);
                }
                return;
            }
        }
    }
    // A mission's own AI Barga (RideAi by its script or its transporter formation: mission_crew.h MissionAiVehicle) walks
    // after its targets as the script means it to (EDF4.1 MP004 drops a dozen Balams to fight the Erginus herd). The
    // leash below is for the player's side: kept here, it took a landed Balam's walk over once 40 m off the point where
    // its crew first sat, and walked it back there with its back to the Erginus (the player 2026-10-17). It keeps a post
    // only when the player gives it one on the map.
    if(f==Family::barga && !p->commanded && !p->routeArrival && MissionAiVehicle(v)){p->active=false;TakeBack(v,f,*p);return;}
    // Its own goal while no order of the player's (nor a support route, nor a landship escort) is on it; an order taken:
    // the goal waits under it.
    if(Cfg().npcGoals && f!=Family::barga && !p->routeArrival && !screening)PostGoal(v,*p,ms,!p->commanded && p->cmd.order==Order::none);
    else p->goalDriving=false;
    // TankReturnToPost=0: no drive back to a post, its own hold's included; a goal that takes it elsewhere still drives.
    const bool goalMoves=p->goalDriving && p->goal.current.kind!=npcgoal::Kind::hold;
    if(!screening && !Cfg().tankReturnToPost && !p->commanded && !p->routeArrival && !goalMoves){TakeBack(v,f,*p);return;}
    const bool reads=f!=Family::carBase || (At<std::uint32_t>(v,kDriveMode)&1);   // a CarBase's slot 55 reads the stick
    // The Barga's stock AI walks after its target (the tanks' and the mechs' only turn): an NPC-driven Barga fights where
    // it stands, up to NpcLeash from its post (the soldiers' own leash round their anchor), and past it the plugin takes
    // its walk over back to the post (its attacks stay the AI's: the walk writes only the turn and forward channels),
    // giving it back once within TankPostHold (the user 2026-10-10: NPC Barga should not leave its post chasing).
    const bool leashed=f==Family::barga && (p->active ||
        npc::Horiz(reinterpret_cast<const float*>(v+kPosition),p->at)>Cfg().npcLeash);
    // Inside the leash with a target (+0x518, the stock AI's) it is fighting, standing still to punch included: the stock
    // AI's, not a stray from its post to bring back.
    const bool fighting=f==Family::barga && At<const void*>(v,kTarget)!=nullptr;
    // An ordered tank drives its checked path even when stock AI
    // alternates turret alignment with idle frames. Stock turns still
    // own uncommanded frames and are left intact on arrival or blockage.
    const bool ordered=f==Family::carBase && MapPost(*p);
    if(!reads || (!screening && !leashed && !ordered && (fighting || StockDriving(v,f,*p)))){p->active=false;p->wrote=false;return;}
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    // A navigation waypoint is not an area guard post. The route planner supplies its arrival
    // contract; using the ordinary 6 m guard radius would swallow a 4 m grid edge without driving.
    float arrival=p->routeArrival>0 ? p->routeArrival : p->goalDriving && p->goalArrival>0 ? p->goalArrival : Cfg().tankPostHold;
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    const float* goal=p->at;
    float waypoint[3];
    if(auto* path=paths[p-posts].get()) {
        if(p->escort && !npcmark::Alive(p->escort)) {
            npcmark::Assign(p->escort,{});
            std::memcpy(p->at,pos,12);
            p->cmd=Command{Order::guard,{pos[0],pos[1],pos[2]}};
        }
        if(p->escort) {
            goal=reinterpret_cast<const float*>(static_cast<const unsigned char*>(p->escort.obj)+kPosition);
            arrival=Cfg().groundFollow;
        }
        const auto profile=GroundVehicleProfile();
        const int budget=(p->commanded || p->routeArrival>0 || screening) ? 4 : 2;
        if(GroundNavigate(*path,pos,goal,arrival,ms,waypoint,profile,budget)!=npc::navigation::Result::moving) {
            if(p->cmd.order==Order::reverseMove)p->cmd.order=Order::guard;   // there: it guards the point it backed onto
            p->active=false;TakeBack(v,f,*p);return;
        }
        goal=waypoint;
        arrival=profile.waypointRadius;
    }
    // REVERSE MOVE (the map's R, Broken Arrow's): its tail onto every leg however far, its front kept to the enemy it
    // backs away from (TankCommand); else TankReverseMax and kBackAngle choose.
    const bool backing=p->cmd.order==Order::reverseMove;
    const npc::Steer s=npc::ReturnToPost(pos,m,m+8,goal,arrival,backing ? kReverseMoveMax : Cfg().tankReverseMax,
                                         backing ? 0.0f : kBackAngle,f==Family::mech ? kMechTurnOnSpot : kTurnOnSpot);
    if(s.active!=p->active)Log("NPCPOST v=%p %s (%.1f m off its post)",v,s.active ? (backing ? "reversing" : "driving back") : "back at its post",s.dist);
    p->active=s.active;
    if(!s.active){if(backing)p->cmd.order=Order::guard;TakeBack(v,f,*p);return;}
    float c0=npc::SteerStick(s),c1=npc::ThrottleStick(s);
    // The paced march (mapcmd.cpp MapPaceScale): the throttle a share of full, to keep with the slowest (the turn as
    // it is: it still faces its way while it waits).
    const float pace=MapPaceScale(v);
    if(f==Family::barga) {   // the stock walk's own turn and pace (it stops inside the hold itself)
        alignas(16) float block[8]{};
        alignas(16) const float point[4]={p->at[0],p->at[1],p->at[2],1.0f};
        reinterpret_cast<BargaWalkFn>(image+kBargaWalk)(v,block,point,1.0f,arrival);
        c0=block[kBargaTurn/4];c1=block[kBargaForward/4];
    }
    c1*=pace;
    Write(v,f,*p,c0,c1);
    if(f==Family::mech)MechJumpNpcDrive(v,goal,c1);   // a ledge, a drop or an obstacle on its way: jumped (mech_jump.cpp)
    if(Cfg().debug && ms-p->loggedAt>kLogMs) {
        p->loggedAt=ms;
        Log("NPCPOST v=%p dist=%.1f bearing=%.2f reverse=%d ch=(%.2f,%.2f) family=%d",v,s.dist,s.bearing,s.reverse,c0,c1,static_cast<int>(f));
    }
}

namespace {
bool PrepareVehiclePost(unsigned char* v,const float* at,float routeArrival) noexcept {
    if(!v || !at || !Readable(v,kMatrix+64) || v[kDead] || FamilyOf(v)==Family::none ||
       !std::isfinite(at[0]+at[1]+at[2]) || At<const void*>(v,kRoute) || !IsOnlineAuthority(v))return false;
    if(routeArrival>0 && SeatCount(v)>0 && AnyPlayerIn(SeatAt(v,0)))return false;
    PendingPost* free=nullptr;
    for(auto& request:pendingPosts) {
        if(request.ref.Is(v)){free=&request;break;}
        if(!free && (!request.ref || !Readable(request.ref.obj,kSelfCtrl+8) || !request.ref.Is(request.ref.obj)))free=&request;
    }
    if(!free)return false;
    free->ref=ObjRef::Of(v);std::memcpy(free->at,at,12);free->routeArrival=routeArrival;
    return true;
}

} // namespace
bool NpcPrepareVehiclePost(unsigned char* v,const float* at) noexcept {
    return PrepareVehiclePost(v,at,0.0f);
}
bool NpcPrepareVehicleRoutePost(unsigned char* v,const float* at,float arrivalRadius) noexcept {
    return std::isfinite(arrivalRadius) && arrivalRadius>0 && PrepareVehiclePost(v,at,arrivalRadius);
}

bool NpcPostCommand(const void* v,const float* at) noexcept {
    for(auto& p:posts) {
        if(!p.ref.Is(v) || !Available(p,GameMs()))continue;
        std::memcpy(p.at,at ? at : p.home,12);p.commanded=at!=nullptr;p.routeArrival=0.0f;DropPending(static_cast<const unsigned char*>(v));
        npcmark::Assign(p.escort,{});paths[&p-posts].reset();
        Log("NPCPOST v=%p post %s (%.0f,%.0f,%.0f) by a command",v,at ? "moved to" : "back on its spawn",p.at[0],p.at[1],p.at[2]);
        return true;
    }
    return false;
}

bool NpcVehicleHasMapPost(const void* v) noexcept {
    if(!v || !IsOnlineAuthority(v))return false;
    for(const auto& p:posts)if(p.ref.obj==v && MapPost(p) && Available(p,GameMs()))return true;
    return false;
}

// The map's tanks (mapcmd.cpp): those keeping a post now (seen within kCommandSeenMs).
int TankCommandUnits(CommandUnit* out,int most) noexcept {
    const ULONGLONG ms=GameMs();
    int n=0;
    for(const auto& p:posts)
        if(n<most && Available(p,ms) && ReadCommandUnit(p.ref,FamilyOf(static_cast<const unsigned char*>(p.ref.obj))==Family::carBase ?
                                                          "TANK" : "MECH",p.cmd,false,&out[n])) {
            out[n].status=!IsOnlineAuthority(p.ref.obj) ? "REMOTE" : p.escort ? "FOLLOW" : p.active ? "RETURNING" : "AT POST";
            if(Cfg().npcGoals && p.goalSet && p.goal.current.kind!=npcgoal::Kind::none) {   // its own goal (mapcmd.h CommandUnit::goal)
                out[n].goal=static_cast<std::uint8_t>(p.goal.current.kind);out[n].goalDrives=p.goalDriving;
                std::memcpy(out[n].goalAt,p.goal.current.at,12);
            }
            ++n;
        }
    return n;
}
namespace {
struct FocusCheck { ObjRef ref;bool seen=false; };
void SeePostFocus(void* context,const void* object,const float*) noexcept {
    auto& f=*static_cast<FocusCheck*>(context);if(f.ref.Is(object))f.seen=true;
}
}
bool TankCommand(const void* v,const Command& c,const ObjRef& focus,const ObjRef& requester) noexcept {
    if(!IsOnlineAuthority(v))return false;
    if(c.order!=Order::guard && c.order!=Order::none && c.order!=Order::focus && c.order!=Order::follow &&
       c.order!=Order::reverseMove)return false;
    if(c.order==Order::follow && !npcmark::Alive(requester))return false;
    for(auto& p:posts)if(p.ref.Is(v) && Available(p,GameMs())) {
        if(c.order==Order::focus) {
            FocusCheck checked{focus};
            if(!npcmark::Alive(focus) || !VisitEnemies(static_cast<const unsigned char*>(v),&SeePostFocus,&checked) || !checked.seen)return false;
            npcmark::Assign(p.focus,focus);p.cmd=c;return true;
        }
        // REVERSE MOVE: a guard's point and route, driven tail first (the drive above).
        const bool point=c.order==Order::guard || c.order==Order::reverseMove;
        const bool routed=point || c.order==Order::follow;
        std::unique_ptr<npc::navigation::RouteState> path;
        if(routed) {
            path.reset(new(std::nothrow) npc::navigation::RouteState{});
            if(!path)return false;
        }
        const auto* here=reinterpret_cast<const float*>(static_cast<const unsigned char*>(v)+kPosition);
        if(!NpcPostCommand(v,point ? c.at : c.order==Order::follow ? here : nullptr))return false;
        npcmark::Assign(p.focus,{});
        if(c.order==Order::follow)npcmark::Assign(p.escort,requester);
        paths[&p-posts]=std::move(path);
        p.cmd=c;return true;
    }
    return false;
}
bool PrepareNpcVehicleAi(unsigned char* v) noexcept {
    const Family family=FamilyOf(v);
    if(family==Family::none || !NpcDriver(v) || !IsOnlineAuthority(v))return false;
    if(family==Family::mech && !EnsureMechAiSetup(v)){NeutralNpcMechInputs(v);return false;}
    for(auto& p:posts)if(p.ref.Is(v) && p.focus) {
        FocusCheck checked{p.focus};
        if(!npcmark::Alive(p.focus) || !VisitEnemies(v,&SeePostFocus,&checked) || !checked.seen) {
            npcmark::Assign(p.focus,{});p.cmd=Command{};break;
        }
        ObjRef native{At<const void*>(v,kTarget),At<const void*>(v,kTarget+8)};
        npcmark::Assign(native,p.focus);
        Put<const void*>(v,kTarget,native.obj);Put<const void*>(v,kTarget+8,native.ctrl);
        break;
    }
    return true;
}

void ResetNpcPosts() noexcept {
    for(auto& p:pendingPosts)p=PendingPost{};
    for(auto& path:paths)path.reset();
    for(auto& p:posts){npcmark::Assign(p.focus,{});npcmark::Assign(p.escort,{});p=Post{};}
    fullLoggedAt=0;
}
}  // namespace crew
