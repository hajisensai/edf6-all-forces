// The plugin's own AI for the friendly NPC soldiers (docs/notes/npc-ai-design.md §3, §4; ini CustomNpcAi and the Npc* keys).
//
// The stock soldier AI is a state machine inside the human (SoldierBase, h+0x1BF0) run from vtable slot 7 (Think,
// 0x596B50 for the Ranger and the Air Raider, 0x567080 the Fencer, 0x580460 the Wing Diver): it clears the intent block
// h+0xD50..+0xD84 (0x596BAE) and writes it the way a pad would (move, look, triggers, jump, weapon picks); slots 4 and
// 5 consume it later the same frame. So the plugin wraps slot 7: the stock Think runs first, then the plugin rewrites
// the block for the soldiers it drives. Its writes live exactly as long as the stock AI's own (§3.2).
//
// Per soldier, per frame (Decide):
//  - the script's units (§4.2: a route, an NPC root leader with a route, a fixed position, a direction order): their
//    moves and targets stay the stock AI's (§4.3); the plugin only takes the trigger off a shot that would cross a friend
//    or blast one (ShotClear) and picks the weapon for the stock AI's own target;
//  - every other one: a target within its leash plus its engage range round its anchor (the player it follows, its NPC
//    leader, the spot it was free at), the weapon for that range and kind (PickArm), the look onto it, the trigger only
//    with the round's line and blast clear of friends and the map ray open; it moves only when it must: crowded (back
//    off, side-step, roll), hurt (behind the player), in the player's lane (out of it), engaged (to a combat spot beside
//    the player, never between them and the target); else the stock follow / formation move stands;
//  - a support soldier made with a backpack weapon (docs/re/npc-backpack-re.md): its grenade at a group in its throw's reach,
//    its saber / spear at a target in its reach (Backpack, npc_backpack.h), through the game's own use of a backpack tap
//    (npc_backpack.cpp NpcPackUse) and its message to the other machines.
// Online: only the soldiers this machine runs (online_authority.h IsOnlineAuthority: its own registered ones, the host for
// one with no identity), as the stock AI writes only theirs; the block goes to the other machines the way the stock AI's
// does (§2.1).
#include "campaign_field.h"
#include "boarding_motion.h"
#include "host_settings.h"
#include "commander.h"
#include "soldier_factory.h"
#include "edf/input_source.h"
#include "step_fresh.h"
#include "edf_layout.h"
#include "aircraft_class.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "dreadnought.h"
#include "heli.h"
#include "hud.h"
#include "map.h"
#include "netprobe.h"
#include "seats.h"
#include "payload.h"
#include "damagestats.h"
#include "mapcmd.h"
#include "npcai.h"
#include "sim_lod.h"
#include "fleet_escort.h"
#include "qmark.h"
#include "playarea.h"
#include "scopereticle.h"
#include "npc_command.h"
#include "npc_native_hooks.h"
#include "command_net.h"
#include "layout.h"
#include "memory.h"
#include "edf/step_objects.h"
#include "edf/host.h"
#include "formation.h"
#include "ground_navigation.h"
#include "npc_navmesh.h"
#include "nav_changes.h"
#include "pickup.h"
#include "npc_logic.h"
#include "npc_goal_logic.h"
#include "origin_shift.h"
#include "npc_grid.h"
#include "npc_backpack.h"
#include "ifc_model.h"
#include "npc_mark.h"
#include "qmark_ray.h"
#include "turretaim.h"
#include "online_authority.h"
#include "real_driver_native.h"
#include "tactical.h"
#include "ride_native.h"
#include "zw_vehicle_dispatch.h"
#include "vehicler_start_logic.h"
#include "seat_turret.h"
#include "seat_events.h"
#include "support_soldier.h"
#include "support_policy.h"
#include "stores.h"
#include "transport.h"
#include "commander.h"
#include "ride_along.h"
#include "loadout_store.h"
#include "runeblade.h"
#include "runeblade_ether.h"
#include "runeblade_npc_logic.h"
#include "soldier_classes_logic.h"
#include "vhud.h"
#include "edf/hash_index.h"
#include "edf/walk_trail.h"
#include "crash_dump.h"
#include "worker_pool.h"
#include "unit_step.h"
#include "unit_stats.h"
#include "step_ab.h"
#include "vehicle_target.h"
#include "soldier_identity.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <unordered_map>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <vector>
#include <unordered_map>

namespace crew {
bool InstallVehicleTargetSearch() noexcept;   // vehicle_target.cpp
tactical::GunLay SeatLays(const unsigned char* v,unsigned seat,const float* p,bool worldReady) noexcept;   // vehicle_target.cpp
bool IsJet(const void* vehicle) noexcept;      // jet.cpp: a fighter (BOARD never seats a squad in one: Boardable)
namespace {
void ResetGunnerInputs() noexcept;
void ResetSeats() noexcept;
void InstallSeats() noexcept;
bool InstallDriverPayload() noexcept;
void ResetDriverPayload() noexcept;
// --- The human (docs/notes/npc-ai-design.md §3.1) ---
constexpr std::size_t kMoveX=0xD50,kMoveY=0xD54,kMoveZ=0xD58,kMoveW=0xD5C;   // the move stick, local (x, 0, z, 1)
constexpr std::size_t kLookPitch=0xD60,kLookYaw=0xD64;                       // the look's change this frame (rad)
constexpr std::size_t kTrigger=0xD70;                                         // WeaponSet i's trigger (held) at +i
constexpr std::size_t kJumpPress=0xD76;                                       // jump / evade pressed
constexpr std::size_t kPickWeapon=0xD82;                                      // pick weapon 0..2 (+i)
constexpr std::size_t kActionLimits=0x5D0;                                    // bit 1: the native action owns look
constexpr std::size_t kAimPitch=0x1230,kAimYaw=0x1234;                        // the look's target (0x573BA8 adds d60 to it)
constexpr std::size_t kViewPitch=0x1240,kViewYaw=0x1244;                      // the look as it is (eased onto the target)
constexpr std::size_t kListFlags=0x1A;constexpr unsigned char kInAiList=8;  // slot 4 leaves the block of these alone
constexpr std::size_t kControlMask=0x158C;                                    // bit 0 move, 1 look, 4 trigger 0, 11 roll
constexpr unsigned kMaskMove=0x1,kMaskLook=0x2,kMaskTrigger=0x10,kMaskRoll=0x800;
constexpr std::size_t kWeapons=0x1950,kWeaponCount=0x1960,kSets=0x1970,kSetCount=0x1980,kSetWeapon=0x40;
// The WeaponSets are an array of kSetStride each; set i holds **(set+kSetWeapon) and fires on kTrigger+i (0x59ACE2 walks
// it, 0x59ADE9 tests d70+i, 0x59B15E steps 0x150, H). Two hands: the Fencer's second weapon is set 1 (d71).
constexpr std::size_t kSetStride=0x150;
constexpr int kHands=2;
constexpr std::size_t kStockTarget=0x1CD0,kStockTargetCtrl=0x1CD8;
constexpr std::size_t kHumanHpMax=0x2F4,kHumanHp=0x2F8;
// --- Script control (§4.1) ---
constexpr std::size_t kRoute=0x4A8,kLeader=0x548,kDirectionFrames=0x4E0;
constexpr std::uint32_t kFixPosition=0x8000;
constexpr unsigned kNavigationExplorer=0x17D6940;
// --- A weapon (§3.5) ---
constexpr std::size_t kArmReach=0x224,kArmDamage=0x89C,kArmBlast=0x8B0;
// --- The friends' walk (as sidecar.cpp's): 0x5E11D0(manager, team, functor) visits every object of every team friendly
// to `team` through functor slot 1.
constexpr unsigned kTeamWalk=0x5E11D0,kTeamManager=0x20B2978;
// Nobody's vehicles (team 5: the stock vehicle update puts an empty one there, docs/re/camera-re.md "team 5 另走一遍"): the
// friends' walk never visits them, so a squad's BOARD found no empty truck or tank (2026-10-10: "步兵不乘啊"). The stock
// board prompt walks team 5 on its own through 0x5E0D60(manager, team, functor), as map.cpp does for its marks.
constexpr unsigned kOneTeamWalk=0x5E0D60;
const unsigned char kOneTeamWalkSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x48,0x89,0x7C,0x24,0x18,0x41,0x56};

// How a class gets out of a crowd and over the ground (§3.6, docs/re/npc-mobility-re.md): slot 68 of the Ranger and the Air
// Raider rolls sideways on the evade press (d76); the Wing Diver dashes (d7B, Mobility; her d76 is a take-off, used only
// with her dash off); the Fencer dashes / boosts with its weapons' secondary press (d72+k, Mobility), else backs off.
enum class Agility : std::uint8_t { roll, wingDash, fencer };
struct SoldierClass { unsigned vtable,think; Agility agility; const char* name; };
constexpr int kClasses=4;
const SoldierClass kSoldiers[kClasses]={{0x17CDF28,0x596B50,Agility::roll,"Ranger"},{0x17D0FF8,0x580460,Agility::wingDash,"WingDiver"},
                                         {0x17CF5B8,0x567080,Agility::fencer,"Fencer"},{0x17CF100,0x596B50,Agility::roll,"AirRaider"}};
struct Signature { std::size_t rva; unsigned char bytes[16]; std::size_t size; };
const Signature kSignatures[]={
    {0x596B50,{0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56},16},   // Think
    {0x596BAE,{0xE8,0x4D,0x67,0xFD,0xFF,0x49,0x8B,0xD4,0x48,0x8B,0xCB,0xE8,0x42,0x34,0xFB,0xFF},16},   // block cleared, base AI
    {0x573BA8,{0xF3,0x0F,0x10,0x86,0x3C,0x12,0x00,0x00,0x0F,0x10,0x8E,0x30,0x12,0x00,0x00,0x0F},16},   // look target += d60
    {0x573B9F,{0xF6,0x86,0xD0,0x05,0,0,0x02,0x75,0x2E},9},   // native action owns look: no integration
    {0x59FE5F,{0x83,0xE5,0x02},3},                                 // same action bit: no replicated look
    {0x5741E7,{0xF3,0x0F,0x10,0xB6,0x64,0x0D,0,0},8},             // CAS still consumes the turn intent
    {0x59ADE9,{0x41,0x80,0xBC,0x1E,0x70,0x0D,0x00,0x00,0x00,0x74,0x24,0x48,0x8B,0x46,0x40,0x48},16},   // trigger d70 + set
    {0x596C30,{0x48,0x8B,0xC8,0x48,0x8B,0x80,0x48,0x05,0x00,0x00,0x48,0x85,0xC0,0x75,0xF1,0xEB},16},   // up +0x548 to the root
    {0x567080,{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0xE8,0xC2,0xFA,0x02,0x00,0x48,0x8D},16},   // Fencer: stock Think first
    {0x580460,{0xE9,0xEB,0x66,0x01,0x00},5},                                                           // Wing Diver: jmp Think
};
using ThinkFn=void(__fastcall*)(void*,const float*);
ThinkFn nextThink[kClasses]{};
bool ok=false;

constexpr float kEye=1.5f;              // m over the feet the soldier looks and shoots from
constexpr float kSoldierRadius=0.8f,kVehicleRadius=4.0f,kOtherRadius=1.5f;
constexpr float kSpread=0.6f;           // m a round's line is kept off a friend besides their radius
constexpr float kAirAbove=15.0f;        // m over the soldier: a flyer
constexpr int kLargePoints=3;           // lock points of one enemy: a large one
constexpr float kFriendNearTarget=10.0f;
constexpr float kFireConeMin=0.05f,kHitRadius=1.5f;
constexpr float kLookMost=0.35f;        // rad a frame
constexpr float kSpotStop=3.0f;         // m from its combat spot it stops
constexpr float kBehindPlayer=8.0f;     // m behind the player a hurt soldier falls back to
constexpr ULONGLONG kSpotMs=4000,kBlockedSpotMs=500,kLosFrames=6,kStaleMs=2000,kLogMs=2000,kPlayerFixMs=2000;
// A soldier's pick ends once this many targets nearer than any it took were ones its fire is wasted on (npc_grid.h
// PickTarget's mostRejects; the targets wasted on every shooter are not among them: World::pickRow). Its own held fire
// (wasted_fire.h: its hits on a target all hurting nothing) or a plan's verdict (a ship's shut hatch from where it
// stands) on that many: it takes none of the farther ones this frame (the stock AI's target stays), and asks again.
constexpr int kPickRejects=64;
constexpr int kArmMissFrames=90;        // a pick not taken this long (1.5 s: a heavy weapon's switch takes a while): picking off for it
constexpr int kMaxArms=16,kMaxRoot=16;
// The soldiers', the frame's enemies' and friends' tables grow with the battle (perfrun stress:30: 662 soldiers, 1508
// enemies; fixed 256 / 1024 / 512 left the rest without the plugin's AI or out of target choice). Their first sizes:
// the old caps, room enough for a stock mission without growing.
constexpr int kFirstEnemies=1024,kFirstFriends=512,kFirstNobodys=128;
// The frame grids' cells (m, npc_grid.h). The enemies': about a crowd's threat reach (Evade: 2 x NpcDangerRange), a
// query looks at a few cells. The friends': near the width of a shot's capsule (ShotClearOf: frRadius + kSpread, 1.4 m
// to 4.6 m each side). Its main ask is that capsule, once a step for every soldier that fires, over a crowd of them:
// 16 m cells handed it every friend in a band 32-48 m wide along the shot (stress:100 2026-11-24: ShotOk 13 ms a frame,
// npc::ShotClear's own tests 9.7 of it); 4 m cells, one about 13 m wide. The grid makes the cells coarser by itself
// when the friends spread far (at most ~4 cells a friend).
constexpr float kEnemyCell=16.0f,kFriendCell=4.0f;

// The memory ArmsOf asked Readable of for a soldier, as it stood when the asks were made: its weapon list (address,
// count, the weapons in it, which of them answered readable) and its WeaponSets (address, count, each hand's entry,
// null when that entry did not answer). While the live soldier still holds the same list and sets with the same
// pointers in them, the memory is the same memory: the soldier owns it, and a buffer or weapon freed would be one the
// game itself goes on reading. So ArmsOf asks again only when one of them changes (a weapon picked up, a new soldier).
struct ArmsSeen {
    bool known;
    bool raiderBeacon;
    const void* list;
    std::uint64_t count;
    const unsigned char* sets;
    std::uint64_t setCount;
    const unsigned char* weapon[kMaxArms];
    std::uint32_t readable;   // bit i: weapon[i]
    const unsigned char* const* entry[kHands];
};
struct Soldier {
    ObjRef ref;
    ArmsSeen arms;           // ArmsOf's asks, kept while its weapons stand as they were
    ULONGLONG seen,loggedAt,rollAt,spotAt,losFrame;
    npc::Control control;
    bool controlSet,homeSet,spotSet,spotAdvance,los,noSwitch;
    bool unarmedSaid;        // "weapons unreadable" logged for this stretch (once, not every kLogMs: it does not change)
    float home[3],spot[3],spotStop;
    int arm,wantArm,armMiss;
    ObjRef target;
    const void* losObject;   // what the cached map ray was cast at
    const void* spotTarget;  // what the cached combat spot was planned against
    ObjRef boardV;           // a board order (§7): the vehicle, the seat it was given, when it last got nearer
    int boardSeat;
    ULONGLONG boardAt;
    float boardBest;         // the nearest it has been to its seat's riding point under this order (npc::BoardWalk)
    float fallTo[3];         // the fall-back's point (re-picked every kFallMs)
    ULONGLONG fallAt;
    npc::navigation::State navigation;   // connected ground route, tied to this ObjRef lifetime
    npc::navmesh::Track navmeshWalk;     // its walk on the stock navmesh (npc_navmesh.h), the grid route where that has none
    void* pickUnit;          // the box it goes for (the sweep: DropItemManager::Unit*), this frame's (pickFrame)
    float pickPos[3];
    int pickKind;
    ULONGLONG pickFrame;
    // Its backpack weapon (Backpack): the last use, the look held on it until packHoldUntil (a frame), each sub slot's
    // empty stretch and when its reload was last asked for.
    bool packUsed;
    ULONGLONG packAt,packHoldUntil;
    float packDir[3];
    bool packEmpty[2];
    ULONGLONG packReloadAt[2];
    ULONGLONG climbSince;    // its action limits have read as the climb's (kClimbLimits) since then; 0: not
    bool climbSaid;          // that stretch logged (StuckClimb)
    // Its own dashes (Mobility, docs/re/npc-mobility-re.md): this frame's crowd response (Evade) and walk (MoveTo: the goal
    // and where the walk stops short of it, the route's next corner, the way to it, the route straight ahead and its way:
    // npc_mobility.h StraightRun; its pace, the paced march's share); the press in flight, the uses before it, its stick;
    // consecutive misses (kMissOff: off for this soldier); the last one's time; the last "no dash" line (WingDash, Debug); the walk's progress (stuck); the
    // hands last logged.
    ULONGLONG evadeFrame;
    npc::Move evadeMove;
    float evadeDir[3];
    ULONGLONG moveFrame;
    float moveGoal[3],moveWay[3],moveDir[3],moveStop,moveRun,moveRunDir[3],movePace;
    // The goal its last grid route asked the floor under (MoveTo's RouteStart(to)), routeAsked: it did last time (not
    // the navmesh walk, not a deferred coast), in frame routeFrame: the next fork's Decide asks the floors it will ask
    // (mt::FloorQ) only when that was the frame before (a soldier riding, boarding or whose Think stopped short of Drive
    // routes nowhere: its stale routeAsked asks nothing).
    float routeTo[3];
    ObjRef routeToObj;    // when MoveTo's goal was an object's Pos(obj), Fork() resolves its current frame position
    bool routeAsked;
    bool routeToStable;   // goal unchanged between two consecutive grid routes: safe for Decide() to precompute
    ULONGLONG routeFrame;
    npc::mobility::Combo mob;
    int mobDashBefore,mobBoostBefore,mobMiss,mobHands;
    float mobDir[3];
    bool mobOff;
    ULONGLONG mobAt,mobLogAt,mobWhyAt,mobPosAt;
    ULONGLONG sprintRollAt;  // SPRINT's last roll (SprintRoll), the side it took
    crew::runeblade::npchop::Hop runeHop;   // a Rune Blade's hop (RuneHop)
    bool sprintRollRight;
    float mobPos[3];
    // The Wing Diver's walk dash watched for how far it carried (npc_mobility.h CarryTick: logged only), and the last
    // look for vehicles along a dash's way (VehicleNear: not cast every frame).
    npc::mobility::Carry mobCarry;
    npc::mobility::VehicleLook mobLook;
    // Its keeping up in the march (formation.h Keep: its eased slot, the goal its route was given, stranded since).
    npc::formation::Keep keep;
    float hpSeen;            // its health last frame: hurt since, its squad's HOLD FIRE returns fire (mapcmd.h UnitStruck)
};
// Every soldier the plugin has driven this mission (a deque: Soldier* stays valid as it grows) and their index by object.
std::deque<Soldier> soldiers;

// The game thread's boarding and control records share a vehicle hash.
// A bucket is only a filter. Check the live object and owner on every hit.
constexpr unsigned kCrewBucketBits=5;
constexpr std::size_t kCrewBuckets=1u<<kCrewBucketBits;
std::size_t CrewBucket(const void* vehicle) noexcept {
    const auto key=reinterpret_cast<std::uintptr_t>(vehicle)>>4;
    return (key*0x9E3779B97F4A7C15ull)>>(64-kCrewBucketBits);
}

// Most soldiers have no boarding order. Collect candidates on the first
// reservation question of a step, then append each new assignment. The
// deque keeps addresses stable until reset. Rows left over after cancellation
// or a slot reuse never decide the result: test reads the current order.
struct BoardingOrders {
    static constexpr unsigned kCapacity=128;
    struct Row { const Soldier* soldier; const Row* next; };
    Row rows[kCapacity]{};
    const Row* heads[kCrewBuckets]{};
    unsigned count=0;
    ULONGLONG frame=~0ull;

    void Add(const Soldier& s) noexcept {
        if(count>=kCapacity){count=kCapacity+1;return;}
        auto& chain=heads[CrewBucket(s.boardV.obj)];
        rows[count]={&s,chain};
        chain=&rows[count++];
    }
    void Assign(Soldier& s,const void* v,int seat,ULONGLONG ms) noexcept {
        s.seen=ms;s.boardV=ObjRef::Of(v);s.boardSeat=seat;s.boardAt=ms;s.boardBest=FLT_MAX;
        Add(s);
    }
    template<class Test> bool Any(const void* v,Test test) noexcept {
        const auto step=GameFrame();
        if(step!=frame) {
            count=0;
            for(auto& chain:heads)chain=nullptr;
            for(const Soldier& s:soldiers)if(s.boardV)Add(s);
            frame=step;
        }
        if(count>kCapacity) { // no order limit: full roster beyond the scratch space
            for(const Soldier& s:soldiers)if(test(s))return true;
        } else {
            for(auto r=heads[CrewBucket(v)];r;r=r->next)if(test(*r->soldier))return true;
        }
        return false;
    }
};
BoardingOrders boardingOrders;
edf::PtrIndex soldierIndex;
ULONGLONG listLoggedAt=0;

// --- The frame's world, gathered once a frame by the first soldier's Think ---
struct Enemy { const void* object; float aim[3]; int points; };
struct World {
    ULONGLONG frame;
    std::int32_t team;
    int enemies=0,friends=0;
    // Sized up front and grown (never shrunk) by Gather alone: an Enemy* into it holds for the frame.
    std::vector<Enemy> enemy=std::vector<Enemy>(kFirstEnemies);
    std::vector<npc::Friend> fr=std::vector<npc::Friend>(kFirstFriends);
    std::vector<const void*> frObject=std::vector<const void*>(kFirstFriends);
    int nobodys=0;                     // nobody's (team 5) ground vehicles: BOARD's candidates only (no shot lanes)
    std::vector<const void*> nobody=std::vector<const void*>(kFirstNobodys);
    edf::PtrIndex enemyIndex;          // object -> its row in enemy[] (a lock point each: one object, several points)
    // enemy[] by its aim and fr[] by its position over the ground (npc_grid.h), built with them in Gather: a soldier's
    // target, threats and friends near a shot are looked for in the cells round it, not over the whole side (stress:100,
    // 2026-11-07: those scans were ~22 ms of a 132 ms frame, growing with soldiers x enemies). frRadius: the widest
    // friend's radius (a shot's line is looked along that far off it).
    npc::grid::Grid enemyGrid,friendGrid;
    // The rows a soldier's pick may take (ascending) and their grid: the frame's enemies less those every shooter's
    // fire is wasted on (WastedOnEveryShooter: the invincible flag), left out once a frame (Gather: IndexPicks), not
    // asked of by every soldier's pick (bench:4000, 2026-11-28: 4000 invincible enemies, every pick asked WastedFire of
    // each of them in its scope, ~26 ms a frame). pickAll: none left out (the pick goes over enemyGrid itself).
    npc::grid::Grid pickGrid;
    std::vector<int> pickRow=std::vector<int>(kFirstEnemies);
    int picks=0;
    bool pickAll=true;
    float frRadius=0.0f;
    bool player=false,lane=false,lookOk=false;
    float playerAt[3]{},look[3]{},eye[3]{};   // eye: the camera's (lookOk), where the player's view is from
    npc::Lane laneOf{};
    // What the side's tactical layer makes of each row this frame (tactical.h WeighRows: its weight, a help call, the
    // fire board's cover), read once in Gather: every soldier's pick (Decide off the game thread, PickTarget on it) sees
    // the same rows, so a kept pick is the pick made now (CachePulls and HeldPull).
    std::vector<tactical::RowWeigh> weigh=std::vector<tactical::RowWeigh>(kFirstEnemies);
    // All soldiers but a row's holder see the same pull. Keep this frame's value and its absolute bound.
    std::vector<float> pull=std::vector<float>(kFirstEnemies);
    float maxPull=0.0f;
    std::vector<float> hp=std::vector<float>(kFirstEnemies);   // each row's HP (TargetHp), read before the lock
    std::vector<unsigned char> key=std::vector<unsigned char>(kFirstEnemies);   // a spawner (KeyTarget), the same
};
World world{};
// Room for row `n` of `v` (doubling: a battle's growth costs a few copies in a mission, not one a frame).
template<class T> void Room(std::vector<T>& v,int n) {
    if(static_cast<std::size_t>(n)>=v.size())v.resize(v.size()*2>static_cast<std::size_t>(n) ? v.size()*2 : static_cast<std::size_t>(n)+1);
}

const float* Pos(const unsigned char* o) noexcept { return reinterpret_cast<const float*>(o+kPosition); }

// enemyIndex is made here, as the rows are (one row an object: its first point's): IndexWorld does not make it again.
void SeeEnemy(void* ctx,const void* object,const float* aim) {
    auto& w=*static_cast<World*>(ctx);
    if(const int i=w.enemyIndex.Find(object);i>=0){++w.enemy[i].points;return;}
    float at[3];
    std::memcpy(at,aim,12);   // the game's point read before the row is made: a fault on it leaves no half-made row
    Room(w.enemy,w.enemies);
    w.enemyIndex.Set(object,w.enemies);
    Enemy& e=w.enemy[w.enemies++];
    e.object=object;std::memcpy(e.aim,at,12);e.points=1;
}

struct FriendWalk { void** vtable; World* w; };
void __fastcall FriendVisit(void* self,void* object) noexcept {
    __try {
        auto& f=*static_cast<FriendWalk*>(self);
        auto o=static_cast<const unsigned char*>(object);
        World& w=*f.w;
        if(!o || o[kDead] || (w.friends>0 && w.frObject[0]==o))return;
        // The object the game's own team walk hands over (live, its +0x2E8 read just above): its class read off its
        // vtable, not asked of Readable first (stress:100 2026-11-08: 1.4 ms a frame, a working-set call a friend).
        // A player of any machine is a soldier class (the player flag +0x354 / pad +0x340 are bound by 0x54ED40, called
        // only where a player is made: CreatePlayer 0x1DC450 -> 0x591410, online 0x22AB90), so IsSoldierClassLive has
        // them all: IsAnyPlayer, which asks Readable, adds no one.
        const auto vtable=At<const void*>(o,0);
        const float r=IsSoldierClassLive(o) ? kSoldierRadius : KnownVehicleVtable(vtable) ? kVehicleRadius : kOtherRadius;
        const float* p=Pos(o);
        if(!std::isfinite(p[0]+p[1]+p[2]))return;
        Room(w.fr,w.friends);Room(w.frObject,w.friends);
        npc::Friend& fr=w.fr[w.friends];
        fr.pos[0]=p[0];fr.pos[1]=p[1]+(r==kVehicleRadius ? 1.5f : 1.0f);fr.pos[2]=p[2];fr.radius=r;
        w.frObject[w.friends++]=o;
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
void __fastcall FriendDtor(void*,unsigned) noexcept {}
void* kFriendVtable[]={reinterpret_cast<void*>(&FriendDtor),reinterpret_cast<void*>(&FriendVisit)};
// Team 5's walk: its ground vehicles a soldier can drive (NpcDrivable: car, mech, Barga families) -- no aircraft (a
// delivered or parked jet / a rescue helicopter waits there for the player, not for a squad).
void __fastcall NobodyVisit(void* self,void* object) noexcept {
    __try {
        World& w=*static_cast<FriendWalk*>(self)->w;
        auto o=static_cast<const unsigned char*>(object);
        if(!o || o[kDead] || !KnownVehicle(o) || !NpcDrivable(o))return;
        Room(w.nobody,w.nobodys);
        w.nobody[w.nobodys++]=o;
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
void* kNobodyVtable[]={reinterpret_cast<void*>(&FriendDtor),reinterpret_cast<void*>(&NobodyVisit)};
using WalkFn=void(__fastcall*)(void*,std::int32_t,void*);

// The player's lane (§3.4): from their chest along the camera's centre to the first map hit, or NpcLaneLength.
void PlayerLane(World& w) noexcept {
    w.lane=false;
    float eye[3],dir[3];
    w.lookOk=w.player && CameraRay(eye,dir);   // the look (the fall-back's "behind the player") whether or not the lane is on
    if(w.lookOk){std::memcpy(w.look,dir,12);std::memcpy(w.eye,eye,12);}
    if(!w.lookOk || !Cfg().npcFireLane)return;
    npc::Lane& l=w.laneOf;
    l.from[0]=w.playerAt[0];l.from[1]=w.playerAt[1]+kEye;l.from[2]=w.playerAt[2];
    for(int i=0;i<3;++i)l.to[i]=l.from[i]+dir[i]*Cfg().npcLaneLength;
    float hit[3];
    if(MapRay(l.from,l.to,hit)>=0.0f && std::isfinite(hit[0]+hit[1]+hit[2]))std::memcpy(l.to,hit,12);
    l.radius=Cfg().npcLaneWidth;
    w.lane=true;
}

// --- The mark (§6.3): the custom Q (qmark.h) ---
// On foot or riding, the map shut, the game in front: NpcMarkKey marks the enemy lock point nearest the aim within
// NpcMarkCone degrees (the same one again: the mark let go; another: the mark moves to it). The aim is the mouse's where
// the player's mode keeps it apart from the view (a heli's or a jet's mouse-aim flight), else the screen's centre
// (QMarkRay; the user, 2026-10-10: "这个q应该在鼠标位置"). With no enemy within kPointClear times that cone it is a point
// instead: marked on the ground for QMarkPointSec (QMarkSetPoint: the teammates see it too) and the units selected on the
// map (mapcmd.cpp) sent to guard there (MapCommandGuardAt), the enemy mark kept; between the two (a near miss) nothing
// is done but a word that the key marks what it is aimed at. In the map the key marks the enemy under the pointer
// (mapcmd.cpp NpcMarkEnemy). It replaces the stock spot (VanillaSpot=0, turretaim.cpp), so it is on whenever the plugin
// and the key are (npcmark::MarkOn), the custom NPC AI or not; the NPCs' priority on it is the AI's (npcmark::Enabled).
// The key is read on the player's own frame (map.cpp MapHumanFrame -> NpcMarkFrame), not in a soldier's Think: the point
// order is for any unit the map commands (helis, jets, tanks), with or without a friendly soldier in the mission.
// The mark is kept until that enemy dies or is gone (the user, 2026-10-07: "标记效果应该先打死才换吧"): not only while its
// lock point is lockable (the frame's enemy list holds the lockable ones alone: an enemy out of sight or out of lock range
// for a moment dropped the mark). Gone: its control block's strong count spent, another object at its address, or the
// object deleted (removed without dying: a script's despawn); jet.cpp Alive's test. The squads told to focus fire all
// take it while it is in the enemy list; every other soldier takes it first when it is within its longest reach plus how
// far its order lets it move (npc::MarkInReach). This machine's alone (§2.3).
struct MarkState { ObjRef obj; float at[3]; qmark::MarkKey key; const void* pressFrom; };
MarkState mark{};
const void* followedLock=nullptr;   // the turret lock the mark last followed (FollowTurretLock)
// A mark key press at an aircraft's stick waiting for its lock (JetMarkFrame).
struct JetMark { bool pending; const void* from; ULONGLONG until; };
JetMark jetMark{};
// step: the scene step KeepMark published it in (step_fresh.h; every step, and it clears `on` itself when the mark goes):
// the count only covers a frame that stopped running KeepMark while the scene runs (no player); at the scene's end the
// count stands still and crew::SceneOver makes the stamp stale (step_fresh.h).
struct MarkPub { bool on; float at[3]; stepfresh::Step step; NpcPing ping; };
MarkPub markPub{};
NpcPing ping{};
SRWLOCK markLock=SRWLOCK_INIT;
constexpr float kMarkFar=2000.0f;   // m: no mark past this, no point past this
constexpr float kPointClear=3.0f;   // the point needs no enemy within this many times NpcMarkCone of the centre
constexpr ULONGLONG kPingMs=3000;   // wall ms a point's ring and its result are shown

// The marked enemy an NPC at `from` goes for (§6.3): of this machine's mark and the teammates' (qmark.cpp
// QMarkTeamEnemies: their marks reach the machine that runs the NPCs, the host or whichever is the authority), the one
// nearest it, in this frame's enemy list. One rule for every mark, whoever made it (the user, 2026-10-10: "npc不是统一的
// 吗，都去打"); a tie: this machine's. Null: none marked or none of them in the list.
const Enemy* NearestMark(const float* from) noexcept {
    const void* marks[1+kQMarkViews];
    int n=0;
    if(npcmark::Alive(mark.obj))marks[n++]=mark.obj.obj;
    n+=QMarkTeamEnemies(marks+n,kQMarkViews);
    const Enemy* best=nullptr;
    float bestD=0.0f;
    for(int k=0;k<n;++k) {
        const int i=marks[k] ? world.enemyIndex.Find(marks[k]) : -1;   // its row (one an object)
        if(i<0)continue;
        const float d=npc::Dist(from,world.enemy[static_cast<std::size_t>(i)].aim);
        if(!best || d<bestD){best=&world.enemy[static_cast<std::size_t>(i)];bestD=d;}
    }
    return best;
}

// The nearest live help call in this frame's enemy list (tactical.h: a vehicle whose guns cannot be laid on a close
// enemy, under the pitch stops or inside the barrel; the user, 2026-11-29: 「特别靠近的时候应该是别的npc去帮忙」).
// `self`: calls it raised left out (null: none). Null: no call, or its enemy not in the list.
const Enemy* NearestHelp(const void* self,const float* from) noexcept {
    const void* enemy[tactic::kHelps];float at[tactic::kHelps][3];
    const int n=tactical::Helps(self,GameMs(),enemy,at,tactic::kHelps);
    const Enemy* best=nullptr;
    float bestD=0.0f;
    for(int k=0;k<n;++k) {
        const int i=enemy[k] ? world.enemyIndex.Find(enemy[k]) : -1;
        if(i<0)continue;
        const float d=npc::Dist(from,world.enemy[static_cast<std::size_t>(i)].aim);
        if(!best || d<bestD){best=&world.enemy[static_cast<std::size_t>(i)];bestD=d;}
    }
    return best;
}

// The marked object still the one marked and in the game (jet.cpp Alive) and alive.
bool MarkAlive() noexcept {
    return npcmark::Alive(mark.obj);
}

// Where the marked enemy's lock point is now (lockable or not); where it was when it has none.
struct LastSeen { const ObjRef* ref; float* at; };
void SeeMarked(void* ctx,const void* object,const float* aim) {
    auto& l=*static_cast<LastSeen*>(ctx);
    if(object==l.ref->obj)std::memcpy(l.at,aim,12);
}

void Mark(const void* object,const float* at) noexcept {
    npcmark::Assign(mark.obj,npcmark::Capture(object));
    if(at)std::memcpy(mark.at,at,12);
}

void Ping(const float* at,int given) noexcept { ping=NpcPing{true,{at[0],at[1],at[2]},given,GetTickCount64()}; }

// The point under the aim, marked; the selected units sent to it (no enemy near the aim).
void SendToPoint(const float* eye,const float* dir) noexcept {
    const float end[3]={eye[0]+dir[0]*kMarkFar,eye[1]+dir[1]*kMarkFar,eye[2]+dir[2]*kMarkFar};
    float hit[3];
    if(!(MapFloorRay(eye,end,hit)>=0.0f) || !std::isfinite(hit[0]+hit[1]+hit[2])) {
        Log("NPCAI mark: nothing near the aim to mark, no ground under it");
        return;
    }
    QMarkSetPoint(hit);QMarkPlay(QMarkCue::own);
    const int given=MapCommandGuardAt(hit);
    Ping(hit,given);
    Log("NPCAI mark: no enemy near the aim: the point (%.0f,%.0f,%.0f) marked -> %d unit(s) sent",hit[0],hit[1],hit[2],given);
}

// The enemy lock point nearest the centre's ray (the lock registry's lockable ones of the player's side's enemies).
struct Aimed { const float* eye; const float* dir; const void* best; float off; float at[3]; };
void SeeAimed(void* ctx,const void* object,const float* aim) {
    auto& a=*static_cast<Aimed*>(ctx);
    const float to[3]={aim[0]-a.eye[0],aim[1]-a.eye[1],aim[2]-a.eye[2]};
    const float d=npc::Len(to);
    if(d<1.0f || d>kMarkFar)return;
    const float off=std::acos(npc::Clamp(npc::Dot(to,a.dir)/d,-1.0f,1.0f));
    if(off<a.off){a.off=off;a.best=object;std::memcpy(a.at,aim,12);}
}

void ToggleMark(const unsigned char* human,std::int32_t team) noexcept {
    float eye[3],dir[3];
    if(!QMarkRay(human,eye,dir))return;
    const float cone=Cfg().npcMarkCone*npc::kPi/180.0f;
    Aimed a{eye,dir,nullptr,cone*kPointClear,{}};
    VisitEnemiesOf(team,&SeeAimed,&a);
    if(!a.best){SendToPoint(eye,dir);return;}   // a miss never lets the mark go: only the same enemy again does
    if(a.off>cone) {                             // near an enemy, not on it: neither a mark nor a point
        Ping(a.at,kPingNearEnemy);
        Log("NPCAI mark: an enemy %.1f deg off the centre (the mark takes %.1f): nothing done",a.off*180.0f/npc::kPi,Cfg().npcMarkCone);
        return;
    }
    const bool same=mark.obj.Is(a.best);
    if(same)npcmark::Assign(mark.obj,{});
    else Mark(a.best,a.at);
    QMarkPlay(same ? QMarkCue::off : QMarkCue::own);
    Log("NPCAI mark: %s",same ? "let go" : "an enemy marked");
}

// The mark kept while its enemy is in the game, at its lock point; published for the HUD.
void KeepMark() noexcept {
    if(MarkAlive()){LastSeen l{&mark.obj,mark.at};VisitLockPoints(&SeeMarked,&l);}
    else if(mark.obj){npcmark::Assign(mark.obj,{});Log("NPCAI mark: the marked enemy is dead or gone");}
    AcquireSRWLockExclusive(&markLock);
    markPub.on=npcmark::MarkOn() && static_cast<bool>(mark.obj);std::memcpy(markPub.at,mark.at,12);markPub.step=stepfresh::Now();
    markPub.ping=ping;
    if(!npcmark::MarkOn())markPub.ping.on=false;
    ReleaseSRWLockExclusive(&markLock);
}

void SweepFrame() noexcept;   // the box sweep (below): its key and who goes for which box, once a frame
void ResetSweep() noexcept;   // ...over, a new mission
void ResetCommandSnapshots() noexcept;
void InstallBoxes() noexcept;   // ...at load: the item boxes' code checked

// --- Formations (formation.h; the user, 2026-10-08) ---
// The march: the player's recruited squads as one formation round the player (FormationKey cycles it, the map's T
// too); a guard: each squad told to guard its own (NpcGuardFormation, the map's T on it).
struct March {
    npc::formation::Shape shape;
    bool shapeSet,held;
    ULONGLONG changedAt;          // wall clock: the HUD's banner
    npc::formation::Heading heading;
    npc::formation::Bound bound;
    ULONGLONG frame;              // the roster's frame
    int n;
    const void* member[32];
    int movers,pending,moversLast,pendingLast;   // bounding: this frame's and the last frame's
    npc::formation::Motion motion;   // the anchor's velocity (the slots led by it)
    npc::formation::Rest rest;       // ...and its standing still (the soldiers spread round it)
};
March march{};
SRWLOCK marchLock=SRWLOCK_INIT;
// The other players' marches (online, on the squads' authority: the host runs every member's recruited squads, so the
// march of a guest's squads round that guest is kept here; 2026-10-20, the user: 「所有功能都要支持联机」). Each by its
// player's identity; a slot whose player is gone (dead, left, another object at its address) is taken again. The shape
// starts at this machine's ini (NpcFormation) until that player's map sets it (Order::formation).
struct PeerMarch { ObjRef player; March m; };
constexpr int kPeerMarches=8;
PeerMarch peerMarches[kPeerMarches]{};

npc::formation::Shape MarchShape() noexcept {
    if(!march.shapeSet){march.shape=npc::formation::MarchFromInt(Cfg().npcFormation);march.shapeSet=true;}
    return march.shape;
}
bool PeerLive(const ObjRef& p) noexcept {
    return objref::Alive(p);
}
// The march round player `root`: this machine's player's (`march`), or another player's (`make`: a slot taken for it).
March* MarchOf(const unsigned char* root,bool make) noexcept {
    if(!root)return nullptr;
    if(root==PlayerHuman())return &march;
    PeerMarch* free=nullptr;
    for(auto& p:peerMarches) {
        if(p.player.obj==root && PeerLive(p.player))return &p.m;
        if(!free && !PeerLive(p.player))free=&p;
    }
    if(!make || !free)return nullptr;
    *free=PeerMarch{ObjRef::Of(root),March{}};
    return &free->m;
}
npc::formation::Shape ShapeOf(March& m) noexcept {
    if(&m==&march)return MarchShape();
    if(!m.shapeSet){m.shape=npc::formation::MarchFromInt(Cfg().npcFormation);m.shapeSet=true;}
    return m.shape;
}
void SetMarchShape(npc::formation::Shape s,const char* by) noexcept;
// Another player's march set (its map's formation order, on this machine: its squads' authority).
bool SetPeerMarchShape(const unsigned char* who,npc::formation::Shape s) noexcept {
    March* const m=MarchOf(who,true);
    if(!m)return false;
    if(m==&march){SetMarchShape(s,"the map");return true;}
    m->shape=s;m->shapeSet=true;m->bound=npc::formation::Bound{};
    Log("NPCAI formation of player %p's squads: %s (its map)",who,npc::formation::Name(s));
    return true;
}
void SetMarchShape(npc::formation::Shape s,const char* by) noexcept {
    AcquireSRWLockExclusive(&marchLock);
    march.shape=s;march.shapeSet=true;march.changedAt=GetTickCount64();
    march.bound=npc::formation::Bound{};
    ReleaseSRWLockExclusive(&marchLock);
    Log("NPCAI formation: %s (%s)",npc::formation::Name(s),by);
}

bool KeyHeld(int vk) noexcept {
    if(vk<=0)return false;
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId() && (edf::AsyncKey(vk)&0x8000)!=0;
}

void FormationTick() noexcept {
    unsigned char* const me=PlayerHuman();
    const bool down=Cfg().npcFormationKey>0 && me && HumanOnFoot(me) && KeyHeld(Cfg().npcFormationKey);
    if(down && !march.held && !MapHoldsKeys())SetMarchShape(npc::formation::Next(MarchShape(),false),"the key");
    march.held=down;
}

// The frame's grids over its lists, made from the lists as they stand: the enemy and friend grids, frRadius (enemyIndex
// is SeeEnemy's, made with the rows). Run when Gather's walks end, however they end (Gather's __finally): every ask of
// the frame finds the grids and the lists alike (an offline fixture filling the lists calls it too).
void IndexWorld(World& w) noexcept {
    w.enemyGrid.Build(w.enemies,[&w](int i) noexcept { return w.enemy[static_cast<std::size_t>(i)].aim; },kEnemyCell);
    w.friendGrid.Build(w.friends,[&w](int i) noexcept { return w.fr[static_cast<std::size_t>(i)].pos; },kFriendCell);
    w.frRadius=0.0f;
    for(int i=0;i<w.friends;++i)if(w.fr[static_cast<std::size_t>(i)].radius>w.frRadius)w.frRadius=w.fr[static_cast<std::size_t>(i)].radius;
    w.pickAll=true;w.picks=w.enemies;
    // Every row weighed as the layer's "nothing known" (weight 1, uncovered, no call) until WeighWorld reads the layer
    // (Gather, after the player's look): a row is never read past what this frame wrote.
    Room(w.weigh,w.enemies);Room(w.hp,w.enemies);Room(w.key,w.enemies);
    Room(w.pull,w.enemies);w.maxPull=0.0f;
    for(int i=0;i<w.enemies;++i) {
        w.weigh[static_cast<std::size_t>(i)]=tactical::RowWeigh{1.0f,0.0f,0.0f,false};
        w.pull[static_cast<std::size_t>(i)]=0.0f;
    }
}
// The rows the picks may take (World::pickRow): every row but those `out(k)` leaves out, and their grid (none left out:
// pickAll, no grid made). After IndexWorld.
template<class Out> void IndexPicks(World& w,Out out) {
    Room(w.pickRow,w.enemies);
    int n=0;
    for(int k=0;k<w.enemies;++k)if(!out(k))w.pickRow[static_cast<std::size_t>(n++)]=k;
    w.picks=n;w.pickAll=n==w.enemies;
    if(!w.pickAll)w.pickGrid.Build(n,[&w](int j) noexcept { return w.enemy[static_cast<std::size_t>(w.pickRow[static_cast<std::size_t>(j)])].aim; },kEnemyCell);
}
float PullAtCover(const tactical::RowWeigh& r,float covered) noexcept {
    const float weight=tactic::TeamWeight(r.weight,1.0f,tactic::CrowdFactor(covered,r.help));
    const bool help=r.help && covered<tactic::kHelpCover;
    return weight==1.0f && !help ? 0.0f : tactic::PullMetres(weight,help);
}
void CachePulls(World& w) noexcept {
    w.maxPull=0.0f;
    for(int i=0;i<w.enemies;++i) {
        const auto k=static_cast<std::size_t>(i);
        const auto& r=w.weigh[k];
        w.pull[k]=PullAtCover(r,r.with);
        w.maxPull=(std::max)(w.maxPull,std::fabs(w.pull[k]));
    }
}
// The side's layer for the frame's rows (tactical_team.h), after the player's look is read (PlayerLane):
//  - every tactic::kRebuildMs the weights: guarding the player (the enemy's bites on a player of any machine, behind
//    the local one), the key targets (a spawner while fewer than KeyQuota of the side fire on it), a help call on it;
//  - every frame each row's weight and cover (WeighRows), the snapshot the picks pull by (CachePulls).
// No game object is read under the tactical lock (a fault there would leave it held): the HP and the key classes first.
void WeighWorld(World& w) noexcept {
    const std::uint64_t now=GameMs();
    for(int k=0;k<w.enemies;++k)w.hp[static_cast<std::size_t>(k)]=TargetHp(w.enemy[static_cast<std::size_t>(k)].object);
    if(tactical::WeightsDue(now)) {
        for(int k=0;k<w.enemies;++k)w.key[static_cast<std::size_t>(k)]=KeyTarget(w.enemy[static_cast<std::size_t>(k)].object) ? 1 : 0;
        tactical::BuildWeights(now,[&w,now](tactic::WeightMap& m,const tactic::FireBoard& b,const tactic::Ledger& bites,
                                            const tactic::HelpBoard& helps) noexcept {
            const int quota=tactic::KeyQuota(b.shooters);
            const float* const look=w.lookOk ? w.look : nullptr;
            for(int k=0;k<w.enemies;++k) {
                const Enemy& e=w.enemy[static_cast<std::size_t>(k)];
                const float guard=tactic::GuardFactor(tactic::Hurting(bites,e.object,now),
                                                      w.player && tactic::Behind(w.playerAt,look,e.aim));
                const tactic::Sum* u=tactic::SumOf(b,e.object);
                const float key=tactic::KeyFactor(w.key[static_cast<std::size_t>(k)]!=0,u ? u->count : 0,quota);
                tactic::Put(m,e.object,guard*key,tactic::Wanted(helps,e.object,nullptr,now));
            }
        });
    }
    tactical::WeighRows(w.enemies,[&w](int k) noexcept { return w.enemy[static_cast<std::size_t>(k)].object; },
        [&w](int k) noexcept { return w.hp[static_cast<std::size_t>(k)]; },w.weigh.data());
    CachePulls(w);
}
// The frame's lists. A fault in the walks (the game's tables, its objects) is the caller's handler's (ThinkHook's Fault),
// as before; the lists then hold what was walked until it, and __finally makes the grids from them on the way out (a
// soldier after it this frame asks grids of this frame's lists, never the last frame's over rows since rewritten).
void Gather(std::int32_t team) noexcept {
    World& w=world;
    w.frame=GameFrame();w.team=team;w.enemies=w.friends=w.nobodys=0;w.enemyIndex.Clear();
    __try {
        w.player=player.at && GameMs()-player.at<kPlayerFixMs;
        if(w.player)std::memcpy(w.playerAt,player.pos,12);
        VisitEnemiesOf(team,&SeeEnemy,&w);
        // The local player first: whatever the walk's order, no shot crosses them (B1).
        if(unsigned char* const me=PlayerHuman(); me && HumanOnFoot(me)) {
            const float* p=Pos(me);
            w.fr[0]=npc::Friend{{p[0],p[1]+1.0f,p[2]},kSoldierRadius};w.frObject[0]=me;w.friends=1;
        }
        if(const auto manager=At<void*>(image,kTeamManager)) {
            FriendWalk f{kFriendVtable,&w};
            reinterpret_cast<WalkFn>(image+kTeamWalk)(manager,team,&f);
            // On team 5 itself the friends' walk had them already (BoardTarget reads the friends first).
            if(team!=kTeamVehicle && Matches(kOneTeamWalk,kOneTeamWalkSig,sizeof(kOneTeamWalkSig))) {
                FriendWalk n{kNobodyVtable,&w};
                reinterpret_cast<WalkFn>(image+kOneTeamWalk)(manager,kTeamVehicle,&n);
            }
        }
    } __finally {
        IndexWorld(w);
    }
    constexpr std::size_t kTargetFlags=0x380;   // the invincible flag (wastedfire.cpp kObjFlags)
    // The passes below read three places of every enemy's object, each far from the last: all of them asked for at once,
    // where one after another each would wait for its own (bench:4000, 2026-12-31: most of what the passes cost).
    for(int i=0;i<w.enemies;++i) {
        const void* const o=w.enemy[static_cast<std::size_t>(i)].object;
        edf::Fetch(o);edf::Fetch(o,kHumanHp);edf::Fetch(o,kTargetFlags);
    }
    // Every enemy's window and motion watched this frame (damagestats.h WatchTarget), not only those a soldier asks of:
    // PickTarget asks WastedFire of a would-be best alone (npc_logic.h).
    for(int i=0;i<w.enemies;++i)WatchTarget(w.enemy[static_cast<std::size_t>(i)].object);
    // The targets no soldier's fire would hurt this frame (WastedFire's verdict for every shooter): out of the picks.
    IndexPicks(w,[&w](int k) noexcept { return WastedOnEveryShooter(w.enemy[static_cast<std::size_t>(k)].object); });
    PlayerLane(w);
    WeighWorld(w);
    FormationTick();
    SweepFrame();
}

// The soldier's entry, by its object (the same one: ObjRef::Is), or null.
Soldier* FindSoldier(const void* h) noexcept {
    const int i=soldierIndex.Find(h);
    return i>=0 && soldiers[static_cast<std::size_t>(i)].ref.Is(h) ? &soldiers[static_cast<std::size_t>(i)] : nullptr;
}
// Its entry, a new one for a soldier not driven yet: the first slot of a gone object (stale, or another object at its
// address), else a new slot at the end. The scan runs only for a new soldier; a known one is found by the index.
Soldier* Entry(const unsigned char* h,ULONGLONG ms) noexcept {
    if(Soldier* s=FindSoldier(h))return s;
    std::size_t at=soldiers.size();
    for(std::size_t i=0;i<soldiers.size();++i) {
        const Soldier& s=soldiers[i];
        if(!s.ref || s.ref.obj==h || ms-s.seen>kStaleMs){at=i;break;}
    }
    if(at==soldiers.size())soldiers.emplace_back();
    Soldier* slot=&soldiers[at];
    if(slot->ref && soldierIndex.Find(slot->ref.obj)==static_cast<int>(at))soldierIndex.Erase(slot->ref.obj);
    *slot=Soldier{};
    slot->ref=ObjRef::Of(h);slot->arm=slot->wantArm=-1;
    soldierIndex.Set(h,static_cast<int>(at));
    return slot;
}

// --- What the stock fields say (§4.2) ---
const unsigned char* RootLeader(const unsigned char* h) noexcept {
    const unsigned char* root=nullptr;
    const unsigned char* at=At<const unsigned char*>(h,kLeader);
    for(int i=0;at && i<kMaxRoot;++i) {
        if(!stepobj::Reads(at,kLeader+8))break;
        root=at;at=At<const unsigned char*>(at,kLeader);
    }
    return root;
}
bool Routed(const unsigned char* o) noexcept { return At<const void*>(o,kRoute)!=nullptr; }
bool Escort(const unsigned char* o) noexcept {
    const auto e=At<const unsigned char*>(o,kRoute);
    return e && Readable(e,8) && At<const unsigned char*>(e,0)==image+kNavigationExplorer;
}
npc::Control ControlOf(const unsigned char* h,const unsigned char* root) noexcept {
    npc::ScriptFacts f{};
    f.route=Routed(h);
    f.npcLeader=root!=nullptr;
    f.rootPlayer=root && IsAnyPlayer(root);   // a player of any machine leads it: recruited
    f.rootRouted=root && !f.rootPlayer && Routed(root);
    f.escort=(f.route && Escort(h)) || (f.rootRouted && Escort(root));
    f.fixed=(At<std::uint32_t>(h,kObjectFlags)&kFixPosition)!=0;
    f.directionFrames=At<std::int32_t>(h,kDirectionFrames);
    return npc::Classify(f);
}
const char* ControlName(npc::Control c) noexcept {
    switch(c) {
    case npc::Control::free: return "free";
    case npc::Control::squad: return "squad";
    case npc::Control::recruited: return "recruited";
    case npc::Control::script: return "script";
    case npc::Control::hold: return "hold";
    case npc::Control::escort: return "escort";
    }
    return "?";
}

// --- Its weapons (§3.5) ---
// held[k]: the index in arm[] of the weapon WeaponSet k holds (its trigger kTrigger+k), -1 when not known. held[0] is
// the one the plugin picks and aims; held[1] is the Fencer's second hand, which only the stock pulls.
struct Arms { int n=0; int held[kHands]{-1,-1}; npc::Arm arm[kMaxArms]{}; float speed[kMaxArms]{},gravity[kMaxArms]{}; };
// WeaponSet k's weapon, nullptr when it has none or is not readable.
const unsigned char* SetWeapon(const unsigned char* h,int k) noexcept {
    if(At<std::uint64_t>(h,kSetCount)<=static_cast<std::uint64_t>(k))return nullptr;
    const auto set=At<const unsigned char*>(h,kSets)+k*kSetStride;
    if(!Readable(set,kSetWeapon+8))return nullptr;
    const auto entry=At<unsigned char* const*>(set,kSetWeapon);
    return Readable(entry,8) ? *entry : nullptr;
}
// Whether `seen` still describes h's weapons: the same list, sets and pointers in them (ArmsSeen). Read straight: each
// is memory the asks answered for and the live soldier still holds under the same pointer.
bool SameArms(const ArmsSeen& seen,const unsigned char* const* list,std::uint64_t count,const unsigned char* sets,
              std::uint64_t setCount) noexcept {
    if(!seen.known || list!=seen.list || count!=seen.count || sets!=seen.sets || setCount!=seen.setCount)return false;
    if(std::memcmp(list,seen.weapon,count*8)!=0)return false;
    for(int k=0;k<kHands;++k)if(setCount>static_cast<std::uint64_t>(k) && seen.entry[k] &&
                                At<const unsigned char* const*>(sets+k*kSetStride,kSetWeapon)!=seen.entry[k])return false;
    return true;
}
// The asks (Readable) for h's weapon list, weapons and WeaponSet entries, their answers into `seen`; false when the list
// itself does not answer.
// The pages are asked of the working set in two calls (edf::PrefetchReadableSpans: the answers Readable gives, found in
// its cache): the list and the WeaponSets, then the weapons and the sets' entries, read through the sets. One call each
// was 4 a soldier (stress:100 2026-11-08, ArmsOf's asks 3.7 ms a step, ~0.23 us of each call its own whatever its pages).
// Once a soldier, and again when its weapons change (SameArms): asked every step, the page cache's tick (~16 ms) ran
// out within each long step and every soldier's pages were asked anew (stress:100 2026-11-24: 11.5 ms a frame).
bool AskArms(ArmsSeen& seen,const unsigned char* const* list,std::uint64_t count,const unsigned char* sets,
             std::uint64_t setCount) noexcept {
    seen=ArmsSeen{};
    edf::ReadSpan spans[kMaxArms+kHands];
    int spanCount=0;
    spans[spanCount++]={list,count*8};
    for(int k=0;k<kHands;++k)if(setCount>static_cast<std::uint64_t>(k))spans[spanCount++]={sets+k*kSetStride,kSetWeapon+8};
    edf::PrefetchReadableSpans(spans,spanCount);
    if(!Readable(list,count*8))return false;
    spanCount=0;
    for(std::uint64_t i=0;i<count;++i)spans[spanCount++]={list[i],kWeaponAmmo+4};
    for(int k=0;k<kHands;++k)if(setCount>static_cast<std::uint64_t>(k)) {
        const auto set=sets+k*kSetStride;
        if(Readable(set,kSetWeapon+8))spans[spanCount++]={At<const void*>(set,kSetWeapon),8};
    }
    edf::PrefetchReadableSpans(spans,spanCount);
    for(std::uint64_t i=0;i<count;++i) {
        seen.weapon[i]=list[i];
        if(Readable(list[i],kWeaponAmmo+4))seen.readable|=1u<<i;
    }
    if(count==2 && seen.readable==3) {
        const auto named=[](const unsigned char* w,const wchar_t* name) noexcept {
            std::size_t length=0;
            const wchar_t* file=WeaponFile(w,&length);
            return file && length==std::wcslen(name) && !_wcsnicmp(file,name,length);
        };
        seen.raiderBeacon=named(list[1],L"EWEAPON023.SGO") && named(list[0],L"EWEAPON134.SGO");
    }
    for(int k=0;k<kHands;++k)if(setCount>static_cast<std::uint64_t>(k)) {
        const auto set=sets+k*kSetStride;
        if(!Readable(set,kSetWeapon+8))continue;
        const auto entry=At<const unsigned char* const*>(set,kSetWeapon);
        if(Readable(entry,8))seen.entry[k]=entry;
    }
    seen.list=list;seen.count=count;seen.sets=sets;seen.setCount=setCount;
    // Kept only when every ask said yes: a weapon or entry that did not answer (one being set up) is asked again.
    bool all=seen.readable==(1u<<count)-1;   // count <= kMaxArms (16)
    for(int k=0;k<kHands;++k)all=all && (setCount<=static_cast<std::uint64_t>(k) || seen.entry[k]);
    seen.known=all;
    return true;
}
// h: Think's own object (live). `seen`: its soldier's (Soldier::arms).
Arms ArmsOf(const unsigned char* h,ArmsSeen& seen) noexcept {
    Arms a{};
    const auto list=At<unsigned char* const*>(h,kWeapons);
    const auto count=At<std::uint64_t>(h,kWeaponCount);
    if(!count || count>kMaxArms)return a;
    const auto sets=At<const unsigned char*>(h,kSets);
    const auto setCount=At<std::uint64_t>(h,kSetCount);
    if(!SameArms(seen,list,count,sets,setCount) && !AskArms(seen,list,count,sets,setCount))return a;
    const unsigned char* held[kHands];
    for(int k=0;k<kHands;++k)held[k]=seen.entry[k] ? *seen.entry[k] : nullptr;
    a.n=static_cast<int>(count);
    for(int i=0;i<a.n;++i) {
        const unsigned char* w=list[i];
        npc::Arm& m=a.arm[i];m=npc::Arm{};
        // A backpack weapon (a sub slot's: npc_backpack.cpp) is in no WeaponSet: never picked through d82+i, fired by the
        // trigger, nor counted in the reach it fights at or the blast its shots are vetoed for (Backpack uses it).
        if(!(seen.readable&(1u<<i)) || NpcPackIndex(h,i))continue;
        const float speed=At<float>(w,0x894)*60.0f,factor=At<float>(w,0x8E0);
        a.speed[i]=std::isfinite(speed) && speed>0.0f ? speed : 0.0f;
        a.gravity[i]=std::isfinite(factor) && factor>0.0f ? factor*14.7f : 0.0f;
        for(int k=0;k<kHands;++k)if(w==held[k])a.held[k]=i;
        const float reach=At<float>(w,kArmReach),damage=At<float>(w,kArmDamage),blast=At<float>(w,kArmBlast);
        m.reach=std::isfinite(reach) && reach>0.0f ? reach : 0.0f;
        m.blast=std::isfinite(blast) && blast>0.0f ? blast : 0.0f;
        m.dps=std::isfinite(damage) && damage>0.0f ? damage : 1.0f;
        m.homing=At<std::int32_t>(w,kWeaponLockon)==kHoming;
        m.antiAir=m.homing;
        m.ready=At<std::int32_t>(w,kWeaponAmmo)>0;
    }
    return a;
}

// --- The parallel Decide (NpcParallelThink; docs/notes/npc-ai-design.md「并行决策与串行提交」) ---
// The soldiers' Think runs one by one inside the stock AI pass (ai_update, the list +0x488's slot 7), between the stock
// nextThink calls: it cannot move off the game thread as a whole (the stock Think, every write to a soldier's block,
// the weapon pick through d82+i, the routes' shared budget, the squads, the native calls are all the game thread's).
// What costs its time are its read-only asks of the frame: the target pick over the enemy grid, the line-of-sight map
// ray, the friends-in-the-shot capsules, the friends round the target (stress:100 2026-11-24: ShotOk 12-13 ms of a
// 17.8 ms step). So at the frame's first Think (the world just gathered; nothing writes the scene until the pass ends:
// Havok steps after it, the objects move after it, the wastedfire book changes only in the damage hook), every soldier
// Drive saw lately has those asks made for it on the pool (Decide: worker_pool.h, the game thread working too) from what
// it asked with last time (Guess: its anchor, its pick's scope and reach, its arms) and where it stands now. Each answer
// is kept with its question's exact inputs (Intent). Then each soldier's Think runs as before, in the pass's order, and
// every ask its Drive makes (Apply) takes the kept answer only when the inputs are the same bit for bit; any other ask is
// made then, on the game thread (a miss: a new soldier, its arms or anchor changed, the stock Think turned it to another
// target, a target whose fire the game decides with a plan of its own, a fault in its Decide). Each answer is a pure
// function of its inputs and of a world that does not change in the pass, so a kept answer is the one the ask would get
// now: the frame comes out the same as with every ask made on the game thread (NpcParallelThink=0), for any pool size.
namespace mt {
// The asks Drive makes, and why one was made at Apply (the PERF NPCMT row's counts).
enum Ask : int { kAskPick,kAskHold,kAskClose,kAskRay,kAskClear,kAskFloor,kAsks };
enum Cause : int {
    kNoAnswer,   // the Decide made no answer of the kind (not guessed: a new target, a ray not due, the hand not firing)
    kOther,      // answers of the kind, for other objects (the stock Think turned the target, a mark, the stock target)
    kWeapon,     // the same object, another weapon's question (its blast / speed / gravity; the pick's scope / reach)
    kHeld,       // the pick asked with another held target
    kDrift,      // the same object and weapon, from or to farther than kNear (a lock point's aim, a moved anchor)
    kPlan,       // its verdict a plan's and none made yet (WastedFirePeekFor -1: the game thread's ask makes one)
    kLine,       // a question of no object (a stock trigger along the look)
    kCauses
};
// A kept answer stands for an ask of the same object and weapon from within this of where the Decide asked from (and
// to): a step's motion at most. Nothing moves in the pass (physics steps after it), but the anchors are copied at the
// fork and a target's lock point comes from the pair's last plan (a step late, as the plan itself holds 150 ms).
constexpr float kNear=0.5f;
// unknown: the rows the pick took as wasted whose verdict was a plan's with none made yet (WastedFirePeek -1), in the
// order asked: the kept row stands when each of them is wasted at Apply (asked then), as the game thread's pick would
// have found them; one not wasted, more than kUnknowns: the pick made at Apply.
constexpr int kUnknowns=4;
struct PickQ { float eye[3],anchor[3],scope,reach; int held,row,unknowns,unknown[kUnknowns]; };
struct ClearQ { const void* target; float from[3],to[3],blast; bool clear; };
struct RayQ { const void* target; float a[3],b[3],hit[3],dist; };
struct CloseQ { const void* target; float at[3],r; bool yes; };
// wasted / hold: WastedFire's and HoldFire's answers (-1 not known: a plan's verdict with none made yet); aim: the
// point HoldFire aims at (the plan's lock point) when aimSet.
struct HoldQ { const void* target; float speed,gravity; signed char wasted,hold; bool aimSet; float aim[3]; };
// RouteStart's answer (the floor under `at`, MoveTo's grid route ends): kept for the same point bit for bit only, so
// the route searched from it is the one the game thread's ask gives (no kNear: a route's start is not a tolerance).
struct FloorQ { float at[3],floor[3]; };
constexpr int kClears=4,kRays=1,kCloses=1,kHolds=3,kFloors=2;
struct Intent {
    const unsigned char* h;
    ObjRef ref;
    ULONGLONG frame;
    std::uint64_t version;      // WastedFireVersion at the Decide: the pick and the holds stand only under it
    bool done;                  // its Decide ran to its end (a fault: false, every ask made at Apply)
    bool wantPick;              // the pick guessed (Drive picked last time, its anchor read by the fork)
    bool pickOk;                // the pick known (every candidate's verdict peeked)
    unsigned char hands;        // the hands Veto tests besides the target's shot (bit k: hand k; the fork's guess)
    int stockRow;               // the stock AI's target's row at the fork (-1 none)
    PickQ pick;
    int clears,rays,closes,holds;
    ClearQ clear[kClears];
    RayQ ray[kRays];
    CloseQ close[kCloses];
    HoldQ hold[kHolds];
    int floors;
    FloorQ floor[kFloors];
    bool wantRouteGoal;
    float routeGoal[3];
};
// The kept answers its Drive used (bit per answer: kUsedPick, then each kind's entries from its base).
constexpr unsigned kUsedPick=1u,kUsedHold=2u,kUsedClose=kUsedHold<<kHolds,kUsedRay=kUsedClose<<kCloses,kUsedClear=kUsedRay<<kRays,
                   kUsedFloor=kUsedClear<<kClears;
// What Drive last asked with (Remember): the Decide's guess at this frame's questions.
struct Guess {
    ObjRef ref;                 // the soldier it is of (its slot may go to another)
    bool set,pick;              // pick: Drive picked (some weapon has an engage range)
    // Drive's anchor, kept by its owner, never as the raw pointer (read a frame later it may be a freed squad's, a
    // dead stack frame's or a reused object's): an object's position (anchorOf: the object and the control block the
    // System held it by, re-read at the fork while the System still holds it by that block, stepobj) or, anything
    // else (a squad's point, the world's, a local), its value as Drive read it (anchorAt). A guess only: the pick it
    // makes is used when Drive asks again from within mt::kNear of it (PickTarget), else asked anew.
    ObjRef anchorOf;
    float anchorAt[3];
    float scope,reach;
    Arms arms;
    unsigned char hands;        // the hands Veto found pulled last time (bit k)
    ULONGLONG intentFrame;      // the fork its intent is of, and its index there
    int intentAt;
};
std::vector<Guess> guesses;     // by the soldier's slot in soldiers[]
std::vector<Intent> intents;    // by the fork's index
std::vector<int> forkSlots;     // the fork's index -> the soldier's slot
std::vector<const void*> primeTargets;
const Intent* applying=nullptr; // the soldier whose Drive runs now: its intent (game thread)
unsigned used=0;                // the kept answers of `applying` its Drive used (kUsed*)
unsigned char vetoed=0;         // the hands Veto found pulled in the Drive running now (game thread)
int remembered=-1;              // the slot Remember wrote in the Drive running now
ULONGLONG forkFrame=~0ull;
struct Stats {
    unsigned frames,decided,faults,applied,noIntent,hits,misses,stale,shadowed,differs;
    unsigned asked[kAsks],cause[kCauses],unused[kAsks];
    LONGLONG gather,decide,stock,think,sync;   // QPC ticks (PerfProbe>=1)
};
Stats stats{};
unsigned shadowTick=0;
ULONGLONG differLogAt=0,faultLogAt=0;
bool Same1(float a,float b) noexcept { return std::memcmp(&a,&b,4)==0; }
bool Near3(const float* a,const float* b) noexcept {
    const float x=a[0]-b[0],y=a[1]-b[1],z=a[2]-b[2];
    return x*x+y*y+z*z<=kNear*kNear;   // NaN: not near
}
// The intent for `self`'s ask now, or null.
const Intent* For(const void* self) noexcept {
    const Intent* i=applying;
    return i && i->h==self ? i : nullptr;
}
bool Fresh(const Intent& i) noexcept {
    if(i.version==WastedFireVersion())return true;
    ++stats.stale;
    return false;
}
// A kept answer used (counted, its bit set).
void Kept(unsigned bit) noexcept { ++stats.hits;used|=bit; }
// Debug=1: one kept answer in 32 asked again on the game thread and compared. The kept one is used either way (the
// behaviour does not depend on Debug); a difference is counted (the shadow's differ rate: how often the step-late
// answer is not the one the game thread would give now) and logged at most every 2 s.
bool Shadow() noexcept {
    if(!Cfg().debug || (++shadowTick&31)!=0)return false;
    ++stats.shadowed;
    return true;
}
void Differs(const char* what,const void* self) noexcept {
    ++stats.differs;
    const ULONGLONG ms=GetTickCount64();
    if(differLogAt && ms-differLogAt<2000)return;
    differLogAt=ms;
    Log("NPCMT SHADOW %s: soldier %p's kept answer differs from the game thread's now (%u of %u shadowed)",what,self,
        stats.differs,stats.shadowed);
}
LONGLONG Ticks() noexcept { LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart; }
// An ask made at Apply (a miss when the soldier had an intent: counted by its kind and cause), timed under PerfProbe.
struct Sync {
    LONGLONG at;
    Sync(const Intent* in,Ask ask,Cause cause) noexcept : at(Cfg().perfProbe ? Ticks() : 0) {
        if(!in)return;
        ++stats.misses;++stats.asked[ask];
        if(cause<kCauses)++stats.cause[cause];   // kCauses: stale (counted by Fresh)
    }
    ~Sync() { if(at)stats.sync+=Ticks()-at; }
    Sync(const Sync&)=delete;
    Sync& operator=(const Sync&)=delete;
};
constexpr Cause kStaleCause=kCauses;
// The better of two causes for a kind's entries (the nearest to a hit: drift, then weapon, then another object).
Cause Closer(Cause a,Cause b) noexcept {
    const auto rank=[](Cause c) noexcept { return c==kDrift ? 0 : c==kPlan ? 1 : c==kWeapon ? 2 : c==kOther ? 3 : 4; };
    return rank(a)<=rank(b) ? a : b;
}
}  // namespace mt

// --- The target ---
// The row of the object `r` holds in this frame's enemies (the same object: ObjRef::Is), -1 when it is not among them.
// One row an object (SeeEnemy), so it is the row the scans over enemy[] for r.Is(object) found.
int EnemyRow(const ObjRef& r) noexcept {
    const int i=r.obj ? world.enemyIndex.Find(r.obj) : -1;
    return i>=0 && r.Is(world.enemy[static_cast<std::size_t>(i)].object) ? i : -1;
}
struct Pick { const Enemy* e; float dist; };
// The target in its scope (npc_logic.h PickTarget): the nearest it can reach with `reach` (its longest weapon's).
// One its fire is wasted on (WastedFire: a teleportation ship's hatch shut, its last hits on it all hurting nothing) is
// passed over.
// Through the frame's grid (npc_grid.h PickTarget: the scan's pick, nearest cells first). The held target is its row,
// looked up once by the index (one row an object): isCurrent is then an int compare for each enemy visited. (ObjRef::Is
// compares the pointer first and reads memory only for the row that is the held object, so the scan's isCurrent read
// once a frame too: what the row saves is the compares, not reads.)
// The pick's row (-1 none) over the frame's enemies, `usable(k)` the fire-is-not-wasted ask of row k. The rows every
// shooter's fire is wasted on are not asked of (World::pickRow: their answer is no for every soldier, so the pick is
// the same); at most kPickRejects noes.
// The side's pull on row `k` for soldier `self` holding row `held` (metres off its score, tactical_team.h PullMetres):
// the row's weight times the crowding its cover makes (the others' fire on it, a help call's at half), off the frame's
// snapshot (World::weigh) alone, so Decide's pick and the game thread's are one. The holder of an overcovered row stays
// on it by its lot (HolderCovered: about as many as kill it in the horizon stay, the same ones every frame).
float HeldPull(const void* self,int k) noexcept {
    if(k<0 || k>=world.enemies)return 0.0f;
    const tactical::RowWeigh& r=world.weigh[static_cast<std::size_t>(k)];
    const float covered=tactic::HolderCovered(r.with,r.others,tactic::Lot(self,world.enemy[static_cast<std::size_t>(k)].object));
    return PullAtCover(r,covered);
}
template<class Usable>
int PickRow(const void* self,int held,const float* eye,const float* anchor,float scope,float reach,Usable usable) noexcept {
    const float own=HeldPull(self,held);
    const float maxPull=(std::max)(world.maxPull,std::fabs(own));
    const auto pull=[held,own](int k) noexcept { return k==held ? own : world.pull[static_cast<std::size_t>(k)]; };
    if(world.pickAll)
        return npc::grid::PickTarget(world.enemyGrid,world.enemies,[](int k) noexcept { return world.enemy[k].aim; },
                                     [held](int k) noexcept { return k==held; },usable,eye,anchor,scope,reach,kPickRejects,
                                     pull,maxPull);
    const int* const rows=&world.pickRow[0];   // (never empty: kFirstEnemies rows at least)
    const int j=npc::grid::PickTarget(world.pickGrid,world.picks,[rows](int i) noexcept { return world.enemy[rows[i]].aim; },
                                      [rows,held](int i) noexcept { return rows[i]==held; },
                                      [rows,&usable](int i) noexcept { return usable(rows[i]); },eye,anchor,scope,reach,kPickRejects,
                                      [rows,&pull](int i) noexcept { return pull(rows[i]); },maxPull);
    return j<0 ? -1 : rows[j];
}
int PickRowNow(const void* self,int held,const float* eye,const float* anchor,float scope,float reach) noexcept {
    return PickRow(self,held,eye,anchor,scope,reach,[self](int k) noexcept { return !WastedFire(self,world.enemy[k].object); });
}
Pick PickTarget(const Soldier& s,const void* self,const float* eye,const float* anchor,float scope,float reach) noexcept {
    const int held=EnemyRow(s.target);
    int i=-1;
    const mt::Intent* in=mt::For(self);
    // The kept pick: asked with the same held target, scope and reach (its weapons and orders as they were), from about
    // where Drive asks from (mt::kNear), under the wastedfire book it was made under.
    mt::Cause cause=mt::kNoAnswer;
    bool kept=false;
    if(in && in->wantPick) {
        if(!in->pickOk)cause=mt::kPlan;
        else if(in->pick.held!=held)cause=mt::kHeld;
        else if(!mt::Same1(in->pick.scope,scope) || !mt::Same1(in->pick.reach,reach))cause=mt::kWeapon;
        else if(!mt::Near3(in->pick.eye,eye) || !mt::Near3(in->pick.anchor,anchor))cause=mt::kDrift;
        else if(!mt::Fresh(*in))cause=mt::kStaleCause;
        else kept=true;
    }
    // The rows the Decide took as wasted on a plan's verdict it could not read: asked now (a plan made, as the game
    // thread's pick would make it); one not wasted after all, the pick made now.
    for(int k=0;kept && k<in->pick.unknowns;++k)
        if(!WastedFire(self,world.enemy[static_cast<std::size_t>(in->pick.unknown[k])].object)){kept=false;cause=mt::kPlan;}
    if(kept) {
        mt::Kept(mt::kUsedPick);
        i=in->pick.row;
        if(mt::Shadow() && PickRowNow(self,held,eye,anchor,scope,reach)!=i)mt::Differs("target pick",self);
    } else {
        const mt::Sync sync(in,mt::kAskPick,cause);
        i=PickRowNow(self,held,eye,anchor,scope,reach);
    }
    return i<0 ? Pick{nullptr,0.0f} : Pick{&world.enemy[i],npc::Dist(eye,world.enemy[i].aim)};
}
const Enemy* StockTarget(const unsigned char* h) noexcept {
    const auto o=At<const void*>(h,kStockTarget);
    const auto ctrl=At<const unsigned char*>(h,kStockTargetCtrl);
    // The target's control block the one this frame's System holds it by (stepobj): readable without asking.
    if(!o || !ctrl || (stepobj::ControlOf(o)!=ctrl && !Readable(ctrl,0x10)) || At<std::int32_t>(ctrl,8)==0)return nullptr;
    const int i=world.enemyIndex.Find(o);   // its row (one an object), as the scan for the first row of it found
    return i>=0 ? &world.enemy[static_cast<std::size_t>(i)] : nullptr;
}
npc::TargetKind KindOf(const Enemy& e,const float* pos) noexcept {
    if(e.aim[1]-pos[1]>kAirAbove)return npc::TargetKind::air;
    return e.points>=kLargePoints ? npc::TargetKind::large : npc::TargetKind::light;
}
// Veto a shot at the first blocker in the relevant cells.
bool ShotClearNow(const void* self,const float* from,const float* to,float blast) noexcept {
    return npc::grid::ShotClear(world.friendGrid,npc::Shot(from,to,kSpread,blast),world.frRadius,
        [](int i) noexcept -> const npc::Friend& { return world.fr[static_cast<std::size_t>(i)]; },
        [self](int i) noexcept { return world.frObject[static_cast<std::size_t>(i)]==self; });
}
template<class Blocked>
bool PackArcClearOf(const void* self,const npcpack::Weapon& pack,const float* from,const float* to,
                    float pitch,Blocked blocked) noexcept {
    const auto at=[](int i) noexcept -> const npc::Friend& { return world.fr[static_cast<std::size_t>(i)]; };
    const auto isSelf=[self](int i) noexcept { return world.frObject[static_cast<std::size_t>(i)]==self; };
    return npcpack::ArcClear(pack,from,to,pitch,kSpread,
        [&](const npc::Shot* chords,int count) noexcept {
            return npc::grid::ArcChordsClear(world.friendGrid,chords,count,world.frRadius,at,isSelf);
        },[&](const float* landing,float radius) noexcept {
            return npc::grid::BlastClear(world.friendGrid,npc::Shot(landing,landing,0.0f,radius),world.frRadius,at,isSelf);
        },blocked);
}
bool FriendNearNow(const void* self,const float* at,float r) noexcept {
    return world.friendGrid.AnyAround(at,r,[&](int i) noexcept {
        const auto k=static_cast<std::size_t>(i);
        return world.frObject[k]!=self && npc::Dist(world.fr[k].pos,at)<r;
    });
}
// tactical.h friendNear (the vehicles' blast rule, vehicle_target.cpp and payload.cpp): this frame's friends of `team`
// (a vehicle's 5 read as the player's side, as NpcRequestCrew does), the lists made now when this frame has none yet.
// Lists of another side this frame: it cannot tell, and says yes (the round that hurts friends is held).
std::int32_t SideOf(std::int32_t team) noexcept { return team==kTeamVehicle ? player.team : team; }
bool NpcFriendNear(const void* self,std::int32_t team,const float* at,float r) noexcept {
    const std::int32_t side=SideOf(team);
    if(world.frame!=GameFrame())Gather(side);
    if(world.team!=side)return true;
    return FriendNearNow(self,at,r);
}

// tactical.h friendLine (the vehicles' straight shots, vehicle_target.cpp): a friend on the line, this frame's friends of
// the player's side (the lists made now when this frame has none; another side's this frame: not judged).
bool NpcFriendLine(const void* self,const float* from,const float* to) noexcept {
    if(world.frame!=GameFrame())Gather(player.team);
    if(world.team!=player.team)return false;
    return !ShotClearNow(self,from,to,0.0f);
}

// The asks as Drive makes them: the soldier's kept answer (its intent: the same object and weapon, from about the same
// place: mt::kNear), else made now. `target`: the object the question is about (null: none, a line along the look).
bool ShotClearOf(const void* self,const void* target,const float* from,const float* to,float blast) noexcept {
    const mt::Intent* in=mt::For(self);
    mt::Cause cause=target ? mt::kNoAnswer : mt::kLine;
    if(in && target)for(int k=0;k<in->clears;++k) {
        const mt::ClearQ& c=in->clear[k];
        if(c.target!=target){cause=mt::Closer(cause,mt::kOther);continue;}
        if(!mt::Same1(c.blast,blast)){cause=mt::Closer(cause,mt::kWeapon);continue;}
        if(!mt::Near3(c.from,from) || !mt::Near3(c.to,to)){cause=mt::Closer(cause,mt::kDrift);continue;}
        mt::Kept(mt::kUsedClear<<k);
        if(mt::Shadow() && ShotClearNow(self,from,to,blast)!=c.clear)mt::Differs("shot clear",self);
        return c.clear;
    }
    const mt::Sync sync(in,mt::kAskClear,cause);
    return ShotClearNow(self,from,to,blast);
}
bool FriendNear(const void* self,const void* target,const float* at,float r) noexcept {
    const mt::Intent* in=mt::For(self);
    mt::Cause cause=mt::kNoAnswer;
    if(in)for(int k=0;k<in->closes;++k) {
        const mt::CloseQ& c=in->close[k];
        if(c.target!=target){cause=mt::Closer(cause,mt::kOther);continue;}
        if(!mt::Same1(c.r,r)){cause=mt::Closer(cause,mt::kWeapon);continue;}
        if(!mt::Near3(c.at,at)){cause=mt::Closer(cause,mt::kDrift);continue;}
        mt::Kept(mt::kUsedClose<<k);
        if(mt::Shadow() && FriendNearNow(self,at,r)!=c.yes)mt::Differs("friend near",self);
        return c.yes;
    }
    const mt::Sync sync(in,mt::kAskClose,cause);
    return FriendNearNow(self,at,r);
}
// The map ray a->b at `target` (heli.h MapRay: metres to the hit, -1 none; `hit` written on a hit only).
float MapRayQ(const void* self,const void* target,const float* a,const float* b,float* hit) noexcept {
    const mt::Intent* in=mt::For(self);
    mt::Cause cause=mt::kNoAnswer;
    if(in)for(int k=0;k<in->rays;++k) {
        const mt::RayQ& r=in->ray[k];
        if(r.target!=target){cause=mt::Closer(cause,mt::kOther);continue;}
        if(!mt::Near3(r.a,a) || !mt::Near3(r.b,b)){cause=mt::Closer(cause,mt::kDrift);continue;}
        mt::Kept(mt::kUsedRay<<k);
        if(mt::Shadow()) {
            float now[3];
            const float d=MapRay(a,b,now);
            if((d>=0.0f)!=(r.dist>=0.0f) || (d>=0.0f && std::fabs(d-r.dist)>mt::kNear))mt::Differs("map ray",self);
        }
        if(r.dist>=0.0f)std::memcpy(hit,r.hit,12);
        return r.dist;
    }
    const mt::Sync sync(in,mt::kAskRay,cause);
    return MapRay(a,b,hit);
}
// WastedFire / HoldFire of `target` (HoldFire's for a round of `speed` / `gravity`: the weapon's), kept while the
// wastedfire book stands as it was at the Decide. Null with *cause set: none kept.
const mt::HoldQ* KeptHold(const void* self,const void* target,bool wasted,float speed,float gravity,mt::Cause* cause,
                          unsigned* bit) noexcept {
    const mt::Intent* in=mt::For(self);
    *cause=mt::kNoAnswer;
    if(!in || !target)return nullptr;
    for(int k=0;k<in->holds;++k) {
        const mt::HoldQ& q=in->hold[k];
        if(q.target!=target){*cause=mt::Closer(*cause,mt::kOther);continue;}
        if(!wasted && (!mt::Same1(q.speed,speed) || !mt::Same1(q.gravity,gravity))){*cause=mt::Closer(*cause,mt::kWeapon);continue;}
        if((wasted ? q.wasted : q.hold)<0){*cause=mt::Closer(*cause,mt::kPlan);continue;}
        if(!mt::Fresh(*in)){*cause=mt::kStaleCause;return nullptr;}
        *bit=mt::kUsedHold<<k;
        return &q;
    }
    return nullptr;
}
bool WastedFireQ(const void* self,const void* target) noexcept {
    mt::Cause cause;unsigned bit=0;
    if(const mt::HoldQ* q=KeptHold(self,target,true,0.0f,0.0f,&cause,&bit)) {
        mt::Kept(bit);
        if(mt::Shadow() && WastedFire(self,target)!=(q->wasted>0))mt::Differs("wasted fire",self);
        return q->wasted>0;
    }
    const mt::Sync sync(mt::For(self),mt::kAskHold,cause);
    return WastedFire(self,target);
}
bool HoldFireQ(const void* self,const void* target,const float* from,float speed,float gravity,float* aim=nullptr) noexcept {
    mt::Cause cause;unsigned bit=0;
    if(const mt::HoldQ* q=KeptHold(self,target,false,speed,gravity,&cause,&bit)) {
        mt::Kept(bit);
        if(mt::Shadow()) {
            float now[3];
            if(aim)std::memcpy(now,aim,12);
            if(HoldFire(self,target,from,speed,gravity,aim ? now : nullptr)!=(q->hold>0))mt::Differs("hold fire",self);
        }
        if(aim && q->aimSet)std::memcpy(aim,q->aim,12);
        return q->hold>0;
    }
    const mt::Sync sync(mt::For(self),mt::kAskHold,cause);
    return HoldFire(self,target,from,speed,gravity,aim);
}

// --- The block's writes ---
void Move(unsigned char* h,const float* dir,float magnitude) noexcept {
    float x,z;
    npc::LocalMove(At<float>(h,kViewYaw),dir,npc::Clamp(magnitude,0.0f,1.0f),&x,&z);
    Put<float>(h,kMoveX,x);Put<float>(h,kMoveY,0.0f);Put<float>(h,kMoveZ,z);Put<float>(h,kMoveW,1.0f);
}
void Stand(unsigned char* h) noexcept { Put<float>(h,kMoveX,0.0f);Put<float>(h,kMoveY,0.0f);Put<float>(h,kMoveZ,0.0f);Put<float>(h,kMoveW,1.0f); }
// A soldier's route (the user, 2026-10-09: under a move order a squad stood still for 40 s):
//  - in legs of kRouteHorizon m (ground_navigation.h Profile::horizon): it walks the first leg while the next is searched
//    from its end, instead of standing until the whole route (a few edges a frame under the shared budget) is found;
//  - from the floor under it: a soldier in the air (a Wing Diver flying, anyone mid-jump) has no ground at its own
//    height for a route's first edge, so every search from there failed (the log's Wing Divers, 20-30 m up, never moved).
constexpr float kRouteHorizon=48.0f;
constexpr float kAirborneProbe=80.0f;   // m under the soldier the floor its route starts from is looked for
//  - with the next leg (and the route on to a goal that moved) searched from the end of the one it walks while it walks
//    it (Profile::ahead; testhub #41 / #47: followers stood at every leg's end and whenever their point moved 16 m).
npc::navigation::Profile SoldierRoute() noexcept { npc::navigation::Profile p;p.horizon=kRouteHorizon;p.ahead=true;return p; }
void RouteStart(const float* pos,float* from) noexcept {
    from[0]=pos[0];from[1]=pos[1];from[2]=pos[2];
    const float above[3]={pos[0],pos[1]+0.3f,pos[2]},below[3]={pos[0],pos[1]-kAirborneProbe,pos[2]};
    float floor[3];
    if(MapFloorRay(above,below,floor)>=0.0f && std::isfinite(floor[1]) && floor[1]<pos[1])from[1]=floor[1];
}
// RouteStart for the soldier whose Drive runs now (game thread): its Decide's answer for the same point bit for bit
// (the map ray of the same ends against the world at the Fork, possibly half a frame older: a building collapsing, a
// layer-17 body moving or the terrain broken in the same slot-5 loop may have changed the collision since; the floor
// then is the Fork's), else asked now. Debug=1 shadows one in 32 as the other kept answers.
const mt::Intent* routeIntent=nullptr;   // MoveTo's soldier's intent while it routes (null: none, every floor asked)
// Exact-point per-frame floor memo on the game thread: eliminates duplicate Havok MapFloorRay calls
// when navmesh::Walk falls through to grid route on the same goal or multiple squad members route
// to the same leader/waypoint/target within the same simulation step.
struct FloorMemoEntry { ULONGLONG frame; float at[3]; float floor[3]; };
constexpr std::size_t kFloorMemoSize=512;
FloorMemoEntry floorMemo[kFloorMemoSize]{};
std::size_t FloorMemoSlot(const float* pos) noexcept {
    std::uint32_t x,y,z;
    std::memcpy(&x,pos,4);std::memcpy(&y,pos+1,4);std::memcpy(&z,pos+2,4);
    std::uint64_t h=(static_cast<std::uint64_t>(x)*0x9E3779B97F4A7C15ull)^
                    (static_cast<std::uint64_t>(y)*0xBF58476D1CE4E5B9ull)^
                    (static_cast<std::uint64_t>(z)*0x94D049BB133111EBull);
    return static_cast<std::size_t>(h>>55)&(kFloorMemoSize-1);
}
void RouteStartKept(const float* pos,float* from) noexcept {
    const ULONGLONG gf=GameFrame();
    const std::size_t slot=FloorMemoSlot(pos);
    FloorMemoEntry& memo=floorMemo[slot];
    if(const mt::Intent* in=routeIntent)for(int k=0;k<in->floors;++k) {
        const mt::FloorQ& q=in->floor[k];
        if(std::memcmp(q.at,pos,12)!=0)continue;
        mt::Kept(mt::kUsedFloor<<k);
        if(mt::Shadow()) {
            float now[3];
            RouteStart(pos,now);
            if(std::memcmp(now,q.floor,12)!=0)mt::Differs("route floor",in->h);
        }
        std::memcpy(from,q.floor,12);
        memo.frame=gf;std::memcpy(memo.at,pos,12);std::memcpy(memo.floor,from,12);
        return;
    }
    if(memo.frame==gf && std::memcmp(memo.at,pos,12)==0) {
        std::memcpy(from,memo.floor,12);
        return;
    }
    const mt::Sync sync(routeIntent,mt::kAskFloor,mt::kNoAnswer);
    RouteStart(pos,from);
    memo.frame=gf;
    std::memcpy(memo.at,pos,12);
    std::memcpy(memo.floor,from,12);
}
// Both ends on the floor under them (RouteStart): a route is the ground's. A goal left in the air (a flying top followed,
// a Wing Diver held where she hovers) is never reached from the floor: every search ran out its nodes, failed, and
// began again a second later, for each such soldier, out of the budget all of them share.
// `pace`: the share of its full walk (the paced march: mapcmd.cpp MapPaceScale), 0 it stands.
// `ms`: the caller's game clock (its Think's, read once there: GameMs asks the pause state of System, a Readable each).
// `hull`: the vehicle boarded and its room by the seat (Board: BoardHull). Every route goes round the vehicles' bodies,
// which the map ray the routes use does not see (HullClear; 2026-11-21: 「npc 寻路好像不会绕开载具」).
Hull RouteHull(Hull hull) noexcept;
// The stick: full along the route, eased only on its last edge to the goal by what is left of that edge (kEaseMetres
// short of `stop`, never under kEaseLeast; npc::navigation::FinalLeft). Not by the straight distance to the goal: one 3 m
// behind a wall, 40 m round it, was walked to at 0.3 stick the whole way (review 2026-11-21). The walk is the stick times the class's speed, no floor or cap on it (0x56D350: +0xD50 x +0x11C4 x +0x126C,
// its length capped at +0x11C0, which the human's constructor sets FLT_MAX at 0x56A7C6). The ease was the distance to the
// next waypoint before (c21f4992), and the waypoints are the route's 2 m cells: every soldier walked its routes at 37-77 %
// of its speed, slowing at every corner (testhub #41 / #47: "很难让他们跟着玩家"; docs/feedback/feedback-2026-10-12-npc-fire.md had
// measured 2.0-2.3 m/s, a Ranger's full walk being 0.1 m a frame, 6 m/s).
constexpr float kEaseMetres=6.0f,kEaseLeast=0.3f;
// `least`: the ease's floor (the march's: formation.h EaseLeast, the pace of the player it keeps up with).
void MoveTo(unsigned char* h,const float* pos,const float* to,float stop,ULONGLONG ms,float pace=1.0f,Hull hull={},
            float least=kEaseLeast) noexcept {
    Soldier* const soldier=Entry(h,ms);
    if(!soldier){Stand(h);return;}
    hull=RouteHull(hull);
    routeIntent=mt::For(h);
    float waypoint[3],dir[3],from[3],goal[3];
    const float floorEase=least>kEaseLeast ? (least<1.0f ? least : 1.0f) : kEaseLeast;
    // The stock navmesh first (npc_navmesh.h, docs/re/npc-navmesh-re.md; testhub #61): the soldier's own navigation agent
    // finds the way up the stairs, through the narrow doors, under the bridges and floor by floor, where the 2 m grid and
    // its floor rays went wrong. The grid route below walks where the navmesh has no path (a roof, a vehicle's deck, no
    // navmesh), a leg a vehicle's body blocks, a stalled walk, and every boarding.
    if(pace>0.0f) {
        navmesh::Step step{};
        npc::navmesh::Track& walk=soldier->navmeshWalk;
        const navmesh::Outcome walked=navmesh::Walk(h,walk,pos,to,stop,ms,hull,&RouteStartKept,step);
        if(walked!=navmesh::Outcome::grid){soldier->routeAsked=false;soldier->routeToStable=false;soldier->routeToObj=ObjRef{};}
        if(walked==navmesh::Outcome::stand){walk.usedLast=true;Stand(h);return;}
        if(walked==navmesh::Outcome::walk) {
            walk.usedLast=true;
            std::memcpy(dir,step.dir,12);
            bool jump=false;
            navmesh::Slide(h,pos,dir,&jump);   // the stock's wall slide / step jump, once a frame on this heading
            const float ease=(std::min)(1.0f,(std::max)(floorEase,(step.left-stop)/kEaseMetres+kEaseLeast));
            Move(h,dir,ease*(pace<1.0f ? pace : 1.0f));
            if(jump)h[kJumpPress]=1;
            soldier->moveFrame=GameFrame();
            std::memcpy(soldier->moveGoal,to,12);std::memcpy(soldier->moveWay,step.way,12);std::memcpy(soldier->moveDir,dir,12);
            soldier->moveStop=std::isfinite(stop) ? stop : 0.0f;
            soldier->movePace=pace;
            soldier->moveRun=npc::mobility::StraightRun(pos,step.corners,step.count,npc::mobility::kRunLook,
                                                        npc::mobility::kRunSlack,soldier->moveRunDir);
            if(!(soldier->moveRun>0.0f))std::memcpy(soldier->moveRunDir,dir,12);
            return;
        }
        // Back to the grid route from a navmesh walk: searched afresh from here (its last path is from where it left it).
        if(walk.usedLast){walk.usedLast=false;soldier->navigation.initialized=false;}
    }
    npc::navigation::Result route;
    // Its turn first: one waiting behind the caller the route budget denied last frame walks on along the path it has,
    // checked a moment ago, without a query (ground_navigation.h Coast), else stands; without the two floor rays of its
    // ends the call would look at (stress:100 2026-11-08: RouteStart 1.6 ms a frame). It stood every such frame before,
    // however good its path: the soldiers ahead of the denied one in the update order, every frame the budget ran out.
    // It walks on only for the route the last call was for (the same hull, stop, goal): a soldier just sent to board,
    // an attack-move's stand or a new order waits its turn standing.
    if(GroundNavigateDeferred(soldier->navigation)){soldier->routeAsked=false;soldier->routeToStable=false;soldier->routeToObj=ObjRef{};route=GroundCoast(soldier->navigation,pos,to,stop,ms,waypoint,hull);}
    else {
        RouteStartKept(pos,from);RouteStartKept(to,goal);
        soldier->routeToStable=soldier->routeAsked && std::memcmp(soldier->routeTo,to,12)==0;
        std::memcpy(soldier->routeTo,to,12);
        const auto* const goalOwner=reinterpret_cast<const unsigned char*>(to)-kPosition;
        if(const void* ctrl=stepobj::ControlOf(goalOwner))soldier->routeToObj=ObjRef{goalOwner,ctrl};
        else soldier->routeToObj=ObjRef{};
        soldier->routeAsked=true;soldier->routeFrame=GameFrame();
        route=GroundNavigate(soldier->navigation,from,goal,stop,ms,waypoint,SoldierRoute(),hull);
    }
    if(route!=npc::navigation::Result::moving || !npc::HorizDir(pos,waypoint,dir)){Stand(h);return;}
    if(!(pace>0.0f)){Stand(h);return;}
    const float left=npc::navigation::FinalLeft(soldier->navigation,{pos[0],pos[1],pos[2]});
    const float ease=left<0.0f ? 1.0f : (std::min)(1.0f,(std::max)(floorEase,(left-stop)/kEaseMetres+kEaseLeast));
    bool jump=false;
    // On a newly broken floor the grid has validated this edge only. The baked
    // slide can turn it back into the hole or jump over the next untested edge.
    if(!navchanges::Affected(pos[0],pos[2],waypoint[0],waypoint[2],SoldierRoute().radius))
        navmesh::Slide(h,pos,dir,&jump);
    Move(h,dir,ease*(pace<1.0f ? pace : 1.0f));
    if(jump)h[kJumpPress]=1;
    // The walk this frame, for its own dashes (Mobility): along the route, never straight at the goal. The route's next
    // waypoint is the next 2 m cell; the run (the path from it on, as far as it goes straight) is what a dash may follow.
    soldier->moveFrame=GameFrame();
    std::memcpy(soldier->moveGoal,to,12);std::memcpy(soldier->moveWay,waypoint,12);std::memcpy(soldier->moveDir,dir,12);
    soldier->moveStop=std::isfinite(stop) ? stop : 0.0f;
    soldier->movePace=pace;
    const npc::navigation::State& walkRoute=soldier->navigation;
    const int ahead=walkRoute.cursor>=0 && walkRoute.cursor<walkRoute.length ? walkRoute.length-walkRoute.cursor : 0;
    soldier->moveRun=npc::mobility::StraightRun(pos,walkRoute.path+(ahead ? walkRoute.cursor : 0),ahead,npc::mobility::kRunLook,
                                                npc::mobility::kRunSlack,soldier->moveRunDir);
    if(!(soldier->moveRun>0.0f))std::memcpy(soldier->moveRunDir,dir,12);
}
void Look(unsigned char* h,const float* dir) noexcept {
    // The native action may freeze look even while the script's control mask permits it.
    // 0x573B9F skips integration and 0x59FF65 sends zero in this state, but 0x5741E7
    // still feeds d64 into CAS. Never add our repeated turn intent to a frozen pose.
    if(At<std::uint32_t>(h,kActionLimits)&2)return;
    float d[2];
    if(!npc::AimDelta(At<float>(h,kAimPitch),At<float>(h,kAimYaw),dir,1.0f,kLookMost,d))return;
    Put<float>(h,kLookPitch,d[0]);Put<float>(h,kLookYaw,d[1]);
}

struct Plan { const char* move; bool fire; int arm; };

// The weapon for the target: picked through d82+i (only the first three can be: §3.5), the trigger off while the
// pick goes through; a pick the soldier never takes turns the picking off for it (the RE's M claim proven wrong there).
int ChooseArm(Soldier& s,unsigned char* h,const Arms& a,const Enemy* t,const float* eye,const float* pos) noexcept {
    if(!t || a.n==0)return a.held[0];
    const float dist=npc::Dist(eye,t->aim);
    const auto kind=KindOf(*t,pos);
    const bool friendNear=FriendNear(h,t->object,t->aim,kFriendNearTarget);
    const int pick=s.arms.raiderBeacon ?
        npc::RaiderArm(a.arm[1],dist,support::Allowed(SupportMissionPolicy(),support::Capability::air),friendNear) :
        npc::PickArm(a.arm,a.n<3 ? a.n : 3,a.held[0],dist,kind,friendNear);
    // Only d82..d84 exist. An inaccessible fourth weapon must not hide a usable second one, but an already held
    // fourth weapon can still win the same hysteresis comparison and be fired without selecting it again.
    if(a.held[0]>=3 && a.held[0]<a.n) {
        const float held=npc::ArmScore(a.arm[a.held[0]],dist,kind,friendNear);
        if(held>0.0f && (pick<0 || held*1.25f>=npc::ArmScore(a.arm[pick],dist,kind,friendNear)))return a.held[0];
    }
    if(s.wantArm>=0) {
        if(a.held[0]==s.wantArm){s.wantArm=-1;s.armMiss=0;}
        else if(++s.armMiss>kArmMissFrames) {
            s.noSwitch=true;
            Log("NPCAI soldier %p: weapon %d picked for %d frames, still holding %d: weapon picking off for it",h,s.wantArm,kArmMissFrames,a.held[0]);
            s.wantArm=-1;
        }
    }
    if(s.noSwitch || !Cfg().npcWeaponSwitch)
        return s.arms.raiderBeacon && a.held[0]==1 && pick!=1 ? -1 : a.held[0];
    if(pick<0 || pick==a.held[0] || pick>=3)return a.held[0];
    h[kPickWeapon+pick]=1;
    if(s.wantArm!=pick){s.wantArm=pick;s.armMiss=0;}
    return -1;   // switching: no shot this frame
}

// Line of sight from `eye` to `aim` on `targetObj`, cached for kLosFrames (shared by ShotOk and combat movement).
bool TargetLos(Soldier& s,const void* h,const float* eye,const void* targetObj,const float* aim) noexcept {
    if(GameFrame()-s.losFrame>=kLosFrames || s.losObject!=targetObj) {
        const float dist=npc::Dist(eye,aim);
        float hit[3];
        const float wall=MapRayQ(h,targetObj,eye,aim,hit);
        s.los=wall<0.0f || wall>dist-2.0f;s.losFrame=GameFrame();s.losObject=targetObj;
    }
    return s.los;
}

// The trigger for target `t` with arm `i`: ready, in its true reach, the look on it, the map open, the round's line and
// blast clear of friends.
bool ShotOk(Soldier& s,unsigned char* h,const Arms& a,int i,const Enemy& t,const float* eye) noexcept {
    if(i<0 || i>=a.n || !a.arm[i].ready)return false;
    const float dist=npc::Dist(eye,t.aim);
    if(dist>a.arm[i].reach || dist<npc::MinRange(a.arm[i]))return false;
    const float dir[3]={t.aim[0]-eye[0],t.aim[1]-eye[1],t.aim[2]-eye[2]};
    const float cone=std::atan(kHitRadius/(dist>1.0f ? dist : 1.0f));
    if(npc::AimError(At<float>(h,kViewPitch),At<float>(h,kViewYaw),dir)>(cone>kFireConeMin ? cone : kFireConeMin))return false;
    if(!TargetLos(s,h,eye,t.object,t.aim))return false;
    return ShotClearOf(h,t.object,eye,t.aim,a.arm[i].blast);
}

// A pulled trigger taken off a shot at `t` that would hit a friend. Each hand is tested with the weapon its own WeaponSet
// holds (d70: set 0, d71: the Fencer's set 1): a rifle in one hand is never vetoed for the rocket launcher carried in the
// list. Only a hand whose weapon is not known is tested with the largest blast and the longest reach it carries.
float LargestBlast(const Arms& a) noexcept {
    float b=0.0f;
    for(int i=0;i<a.n;++i)if(a.arm[i].blast>b)b=a.arm[i].blast;
    return b;
}
float LongestReach(const Arms& a) noexcept {
    float reach=0.0f;
    for(int i=0;i<a.n;++i)if(a.arm[i].reach>reach)reach=a.arm[i].reach;
    return reach;
}
// Whether a round of `blast` at `t` (none: along the look, as far as `reach` or the ground) keeps off every friend.
bool ShotSafe(const unsigned char* h,const Enemy* t,const float* eye,float blast,float reach) noexcept {
    if(t)return ShotClearOf(h,t->object,eye,t->aim,blast);
    if(reach<=0.0f)return false;
    float dir[3];
    const float pitch=At<float>(h,kViewPitch),yaw=At<float>(h,kViewYaw);
    dir[0]=std::sin(yaw)*std::cos(pitch);dir[1]=-std::sin(pitch);dir[2]=std::cos(yaw)*std::cos(pitch);
    float to[3]={eye[0]+dir[0]*reach,eye[1]+dir[1]*reach,eye[2]+dir[2]*reach},hit[3];
    if(MapRay(eye,to,hit)>=0.0f)std::memcpy(to,hit,12);
    return ShotClearOf(h,nullptr,eye,to,blast);
}
// Every trigger is taken off a shot at a target its fire is wasted on (WastedFire): the stock AI's own target included.
void Veto(unsigned char* h,const Enemy* t,const float* eye,const Arms& a,int firstHand=0) noexcept {
    for(int k=firstHand;k<kHands;++k) {
        if(!h[kTrigger+k])continue;
        mt::vetoed|=static_cast<unsigned char>(1u<<k);   // the next fork's guess at the hands Veto tests
        const int w=a.held[k];
        const bool known=w>=0 && w<a.n;
        if(t && HoldFireQ(h,t->object,eye,known ? a.speed[w] : 0.0f,known ? a.gravity[w] : 0.0f))h[kTrigger+k]=0;
        if(!ShotSafe(h,t,eye,known ? a.arm[w].blast : LargestBlast(a),known ? a.arm[w].reach : LongestReach(a)))h[kTrigger+k]=0;
    }
}

// A script's unit (§4.3): its moves and target the stock AI's; the trigger taken off a shot that would hit a friend,
// the weapon picked for the stock target (not while the held one is unknown).
Plan Scripted(Soldier& s,unsigned char* h,const Arms& a,const float* eye,const float* pos) noexcept {
    Plan p{"stock",false,a.held[0]};
    const Enemy* t=StockTarget(h);
    if(t && a.held[0]>=0)p.arm=ChooseArm(s,h,a,t,eye,pos);
    if(p.arm<0 && a.held[0]>=0)h[kTrigger]=h[kTrigger+1]=0;   // switching
    // Each hand against its own WeaponSet's weapon: d71 is the Fencer's independently held second one.
    Veto(h,t,eye,a);
    p.fire=h[kTrigger]!=0;
    return p;
}

// The player a soldier fights for: the one who recruited its squad (this machine's or another's: IsPlayer holds for a
// remote player too), else this machine's player. `look` is known for this machine's player alone (its camera); for
// another machine's it is nullptr and "behind them" is taken from the threat instead.
struct Served { const float* at; const float* look; };
Served ServedBy(npc::Control control,const unsigned char* root,const unsigned char* soldier=nullptr) noexcept {
    if(control==npc::Control::recruited && root) {
        const auto* avatar=CommanderAvatar(root);
        if(avatar && avatar!=soldier)return Served{Pos(avatar),nullptr};
        if(root!=PlayerHuman())return Served{Pos(root),nullptr};
    }
    if(!world.player)return Served{nullptr,nullptr};
    return Served{world.playerAt,world.lookOk ? world.look : nullptr};
}

// Where it fights from: LOS-aware combat spot (npc_logic.h PlanCombatMove). When LOS to `aim` is blocked (e.g. a wall
// or street corner), steps out of local cover or advances toward `aim` (within `leash`) so navmesh/grid routing walks
// round the corner until LOS opens. When LOS is clear, refuses to retreat into an occluded CombatSpot.
void Spot(Soldier& s,const void* targetObj,const float* eye,const float* pos,const float* aim,const float* anchor,
          const float* servedAt,float engage,float reach,float minRange,float leash,bool hasLos,ULONGLONG ms) noexcept {
    const ULONGLONG period=s.spotAdvance ? kBlockedSpotMs : kSpotMs;
    const bool losFlipped=(!hasLos && !s.spotAdvance) || (hasLos && s.spotAdvance);
    if(s.spotSet && s.spotTarget==targetObj && !losFlipped && ms-s.spotAt<period)return;
    const auto hasSight=[aim](const float* cand) noexcept {
        const float from[3]={cand[0],cand[1]+kEye,cand[2]};
        const float d=npc::Dist(from,aim);
        float hit[3];
        const float wall=MapRay(from,aim,hit);
        return wall<0.0f || wall>d-2.0f;
    };
    const auto stepClear=[eye](const float* cand) noexcept {
        const float to[3]={cand[0],cand[1]+kEye,cand[2]};
        float hit[3];
        return MapRay(eye,to,hit)<0.0f;
    };
    const npc::CombatMove m=npc::PlanCombatMove(pos,aim,anchor,servedAt,engage,reach,minRange,leash,
                                                Cfg().npcFlankDeg*npc::kPi/180.0f,kSpotStop,hasLos,hasSight,stepClear);
    std::memcpy(s.spot,m.goal,12);
    s.spotStop=m.stop;
    s.spotAdvance=m.advance;
    s.spotTarget=targetObj;
    s.spotSet=true;
    s.spotAt=ms;
}

// The threats pressing on `pos`: the enemies within `reach` of it over the ground, the first kMaxThreats in the list's
// order (as the scan over every enemy took them), a large one weighing 3. Through the grid (npc_grid.h FirstAround).
constexpr int kMaxThreats=64;
int ThreatsNear(const float* pos,float reach,npc::Threat* out) noexcept {
    static std::vector<int> rows;
    world.enemyGrid.FirstAround(pos,reach,kMaxThreats,
                           [pos,reach](int i) noexcept { return npc::Horiz(pos,world.enemy[static_cast<std::size_t>(i)].aim)<reach; },rows);
    int n=0;
    for(const int i:rows) {
        const Enemy& e=world.enemy[static_cast<std::size_t>(i)];
        out[n++]=npc::Threat{{e.aim[0],e.aim[1],e.aim[2]},e.points>=kLargePoints ? 3.0f : 1.0f};
    }
    return n;
}
// The enemy nearest `pos` over the ground (the scan's: the first of a tie), null with none. Through the grid.
const Enemy* NearestEnemy(const float* pos) noexcept {
    const int i=npc::grid::NearestHoriz(world.enemyGrid,world.enemies,[](int k) noexcept { return world.enemy[k].aim; },pos);
    return i>=0 ? &world.enemy[static_cast<std::size_t>(i)] : nullptr;
}
// Crowded (§3.6): back off, side-step or roll; true when it moved. The response is kept for Mobility (a dash out of it).
bool WingDashOn() noexcept;
bool Evade(Soldier& s,unsigned char* h,const SoldierClass& c,const float* pos,ULONGLONG ms,const char** what) noexcept {
    if(!Cfg().npcEvade)return false;
    npc::Threat threats[kMaxThreats];
    const float reach=Cfg().npcDangerRange*2.0f;
    const int n=ThreatsNear(pos,reach,threats);
    // A Wing Diver whose own dashes are off (all of them, or hers after kMissOff misses) keeps the stock roll.
    const bool rolls=c.agility==Agility::roll || (c.agility==Agility::wingDash && (!WingDashOn() || s.mobOff));
    const bool rollReady=rolls && (At<std::uint32_t>(h,kControlMask)&kMaskRoll) && ms-s.rollAt>=static_cast<ULONGLONG>(Cfg().npcRollSec*1000.0f);
    const npc::Evade e=npc::CrowdResponse(pos,threats,n,Cfg().npcDangerRange,Cfg().npcCrowd,Cfg().npcGrabRange,rollReady);
    if(e.move==npc::Move::hold)return false;
    s.evadeFrame=GameFrame();s.evadeMove=e.move;std::memcpy(s.evadeDir,e.dir,sizeof(s.evadeDir));
    if(e.move==npc::Move::roll) {
        float x,z,rx,rz;
        npc::LocalMove(At<float>(h,kViewYaw),e.dir,1.0f,&x,&z);
        npc::RollStick(x,z,0.6f,&rx,&rz);
        Put<float>(h,kMoveX,rx);Put<float>(h,kMoveY,0.0f);Put<float>(h,kMoveZ,rz);Put<float>(h,kMoveW,1.0f);
        h[kJumpPress]=1;
        s.rollAt=ms;*what="roll";
        return true;
    }
    Move(h,e.dir,1.0f);
    *what=e.move==npc::Move::back ? "back off" : "side-step";
    return true;
}

// Surrounded (tactical_team.h Surrounded: the swarm close round it on three quarters): to its friends (HuddlePoint: the
// centre of the nearest few), not backing off into the ring. Through the grids (the threats round it, the friends round
// it): no scan over the side.
constexpr int kHuddleRows=32;
bool Huddle(unsigned char* h,const float* pos,ULONGLONG ms,const char** what) noexcept {
    if(!Cfg().npcEvade)return false;
    npc::Threat threats[kMaxThreats];
    const int n=ThreatsNear(pos,tactic::kSurroundR,threats);
    if(!tactic::Surrounded(pos,n,[&threats](int i) noexcept { return threats[i].pos; }))return false;
    static std::vector<int> rows;
    world.friendGrid.FirstAround(pos,tactic::kHuddleRange,kHuddleRows,[h,pos](int i) noexcept {
        const auto k=static_cast<std::size_t>(i);
        return world.frObject[k]!=h && npc::Horiz(pos,world.fr[k].pos)<=tactic::kHuddleRange;
    },rows);
    float to[3];
    if(!tactic::HuddlePoint(pos,static_cast<int>(rows.size()),[](int i) noexcept {
        return static_cast<const float*>(world.fr[static_cast<std::size_t>(rows[static_cast<std::size_t>(i)])].pos);
    },to))return false;
    MoveTo(h,pos,to,tactic::kHuddleNear,ms);
    *what="to its friends (surrounded)";
    return true;
}

// Hurt (§3.6, §3.7): behind the player it fights for (out of their lane, a wall between it and the nearest threat when
// one of a few points has one). Behind: against their look, or, their look not known (another machine's player), on
// their side away from the nearest threat; neither known: at the player.
constexpr ULONGLONG kFallMs=1000;
bool FallBack(Soldier& sol,unsigned char* h,const float* pos,const Served& served,ULONGLONG ms) noexcept {
    const float hpMax=At<float>(h,kHumanHpMax),hp=At<float>(h,kHumanHp);
    if(!(hpMax>0.0f) || !(hp/hpMax<Cfg().npcRetreatHp) || !served.at)return false;
    if(sol.fallAt && ms-sol.fallAt<kFallMs){MoveTo(h,pos,sol.fallTo,kSpotStop,ms);return true;}
    const Enemy* const nearest=NearestEnemy(pos);
    float back[3]={0.0f,0.0f,0.0f};
    if(served.look){back[0]=-served.look[0];back[2]=-served.look[2];}
    else if(nearest){back[0]=served.at[0]-nearest->aim[0];back[2]=served.at[2]-nearest->aim[2];}
    const float l=std::sqrt(back[0]*back[0]+back[2]*back[2]);
    if(l<1e-3f)back[0]=back[2]=0.0f;else{back[0]/=l;back[2]/=l;}
    const float* const at=served.at;
    float to[3]={at[0]+back[0]*kBehindPlayer,at[1],at[2]+back[2]*kBehindPlayer};
    if(nearest && l>=1e-3f) {
        // A few points on the half circle behind the player: the first one the nearest threat cannot see.
        for(int k=-2;k<=2;++k) {
            const float a=static_cast<float>(k)*0.5f,c=std::cos(a),s=std::sin(a);
            const float p[3]={at[0]+(back[0]*c-back[2]*s)*kBehindPlayer,at[1]+kEye,
                              at[2]+(back[0]*s+back[2]*c)*kBehindPlayer};
            float hit[3];
            if(MapRay(nearest->aim,p,hit)>=0.0f){to[0]=p[0];to[2]=p[2];break;}
        }
    }
    std::memcpy(sol.fallTo,to,12);sol.fallAt=ms;
    MoveTo(h,pos,to,kSpotStop,ms);
    return true;
}

// --- The squads (§5, §6) ---
// One entry a squad, keyed by its top NPC (the soldier at the top of the +0x548 chain below the player, or with no
// leader at all): its order from the map, how many members its soldiers' Think counted last frame, its control, its
// dismissal's cooldown. The members are never stored: the stock chain is read again each frame.
// Dismissal cooldowns remembered at once (the soonest done goes): squads the player dismissed within NpcDismissCooldown,
// a player's doing, not the battle's size.
constexpr int kCooldowns=64;
constexpr ULONGLONG kSquadSeenMs=500;
constexpr ULONGLONG kDismissedGoneMs=60000;
constexpr ULONGLONG kOrderSeenMs=kSquadSeenMs; // same freshness interval as visible/selectable squad rows
constexpr std::size_t kAutoFollow=0x540;
struct Squad {
    ObjRef top;
    std::uint32_t number=0;   // the map's "Squad 012" (SquadNumberOf); goes with the squad through Retop
    fleetescort::Slot formation{};
    float fleetGoal[3]{};
    bool screening=false,wasRouted=false;
    ULONGLONG seen,frame;
    int alive,counting,cls;
    // Its members' health summed as `alive` is counted (the map roster's bars): the last frame's, and this frame's so far.
    float hp,hpMax,hpCounting,hpMaxCounting;
    npc::Control control;
    Command cmd;
    npc::Lead cmdLead;         // the lead `cmd` was given under; another lead drops it (npc::LeadOf)
    std::uint8_t autoFollow;   // +0x540 before a dismissal (put back when its cooldown ends)
    bool dismissed;
    npc::ScriptWatch script;   // the end of a script's control over it (§4.4)
    npc::formation::Shape guardShape;   // its defence on a guard point (formation.h; the ini's NpcGuardFormation)
    float guardFwd[2];         // the way the guard faces: from where the player gave it towards the point
    bool routeActive=false,routeCancelled=false;
    float routePoint[3]{},routeArrival=1.0f;
    npc::Lead routeLead{};
    ObjRef commandFocus{}; // one squad's explicit attack target; never another player's global marker
    // An attack-move's stand (mapcmd_logic.h AttackMoveHolds): the last frame a member had a target, when the stand
    // began, when a member last fired. Reset by every new point order (GuardOrder).
    ULONGLONG attackSeenFrame=0,attackHoldAt=0,attackShotAt=0;
    // A move's own pace (mapcmd_logic.h MoveRushes): when it was last weighed and how, when a member was last hurt.
    ULONGLONG moveJudgedAt=0,hurtAt=0;
    bool moveRushes=true;
    // Riding along with the player it follows (ride_along.h; test site #45): the vehicle that player rides, the one the
    // squad was sent into with them, whether a map order has taken the ride over.
    ridealong::Follow along{};
    // SPRINT (the map's Z, mapcmd_logic.h kSprintMs): until then its Wing Divers' and Fencers' dashes rest
    // kSprintRestShare of their gap (Mobility).
    ULONGLONG sprintUntil=0;
    // Its own goal (npc_goal_logic.h, docs/plans/feature-2026-12-14-npc-goal.md): the goal state; the lead its base was set
    // under (another lead: the new lead's default base); the goal's command, which Exec gives while the player's `cmd`
    // is none (Order::none: none of its own); the unit an escort base keeps with; whether the goal drove it last frame.
    npcgoal::State goal{};
    npc::Lead goalLead{};
    bool goalLeadSet=false,goalDriving=false;
    Command goalCmd{Order::none,{0.0f,0.0f,0.0f}};
    ObjRef goalEscort{};
};
// Every squad counted this mission, growing with the battle (a deque: Squad* stays valid), and their index by top.
std::deque<Squad> squads;
// The order a squad carries out now (npc_goal_logic.h Effective): the player's (any map order, a transport's, a
// support call's, a dismissal's guard) while it has one, else its goal's; on a support route neither (the route's).
// An arrival's change (Pursue: a move become a guard) lands on whichever it is. A goal made under another lead (the
// squad recruited, dismissed or taken by a script since its last goal frame: GoalFrame resets the base on its next) is
// none of its own now: the squad's order. Escorting a landship (screening) its moving station stands in for the goal.
bool GoalRuns(const Squad& q) noexcept {
    return q.cmd.order==Order::none && !q.routeActive && !q.screening && q.goalLeadSet && q.goalLead==npc::LeadOf(q.control);
}
Command& Exec(Squad& q) noexcept { return GoalRuns(q) ? q.goalCmd : q.cmd; }
const Command& Exec(const Squad& q) noexcept { return GoalRuns(q) ? q.goalCmd : q.cmd; }
edf::PtrIndex squadIndex;
npc::Cooldowns<kCooldowns> cooldowns;
std::uint32_t lastSquadNumber=0;   // this machine's count of squads seen this mission (Squad::number)
int dismissedCount=0;   // squads cooling down now (their +0x540 to give back)
std::uint32_t SquadKey(const void* top) noexcept {
    const auto a=reinterpret_cast<std::uintptr_t>(top);
    return static_cast<std::uint32_t>(a^(a>>32));
}

// The top NPC of `h`'s squad: up +0x548 as far as an NPC leads (the player above it ends the walk).
unsigned char* TopNpc(unsigned char* h) noexcept {
    unsigned char* top=h;
    for(int i=0;i<kMaxRoot;++i) {
        const auto up=At<unsigned char*>(top,kLeader);
        if(!up || !stepobj::Reads(up,kLeader+8) || IsAnyPlayer(up) || up[kDead] || !IsSoldierClass(up))break;
        top=up;
    }
    return top;
}

Squad* FindSquad(const void* top) noexcept {
    const int i=squadIndex.Find(top);
    return i>=0 && squads[static_cast<std::size_t>(i)].top.Is(top) ? &squads[static_cast<std::size_t>(i)] : nullptr;
}
// `q`'s top changed to `top` (a hand-over, or none): the index follows.
void Retop(Squad& q,const ObjRef& top) noexcept {
    if(q.top && top && !top.Is(q.top.obj) && UnitHoldFire(q.top.obj)){SetUnitHoldFire(q.top.obj,false);SetUnitHoldFire(top.obj,true);}
    std::size_t at=squads.size();
    if(q.top) {
        const int i=squadIndex.Find(q.top.obj);
        if(i>=0 && &squads[static_cast<std::size_t>(i)]==&q){at=static_cast<std::size_t>(i);squadIndex.Erase(q.top.obj);}
    }
    q.top=top;
    if(!top)return;
    if(at==squads.size())for(std::size_t i=0;i<squads.size();++i)if(&squads[i]==&q){at=i;break;}
    if(at<squads.size())squadIndex.Set(top.obj,static_cast<int>(at));
}

// --- The squads' own goals (npc_goal_logic.h, docs/plans/feature-2026-12-14-npc-goal.md) ---
// GoalFrame once a frame a squad (SeeSquad's frame turn: the game thread, after the frame's fork, so nothing the
// parallel Decide reads changes under it: §12.2), a Step every npcgoal::kThinkMs: its power (its members' health), the
// enemy groups round its top, the other friendly squads' pressure (one table for all, made at most every kGoalFriendsMs).
constexpr ULONGLONG kGoalFriendsMs=500,kGoalHurtMs=5000;
constexpr int kGoalFriendsMost=64;
struct GoalFriend { const Squad* q; npcgoal::Friend f; };
std::vector<GoalFriend> goalFriends;
ULONGLONG goalFriendsAt=0;
std::uint32_t GoalKey(const Squad& q) noexcept { const std::uint32_t k=SquadKey(q.top.obj);return k ? k : 1u; }
void GoalFriends(ULONGLONG ms) noexcept {
    if(goalFriendsAt && ms>=goalFriendsAt && ms-goalFriendsAt<kGoalFriendsMs)return;
    goalFriendsAt=ms;goalFriends.clear();
    if(goalFriends.capacity()<static_cast<std::size_t>(kGoalFriendsMost))goalFriends.reserve(kGoalFriendsMost);
    for(const Squad& q:squads) {
        if(goalFriends.size()>=static_cast<std::size_t>(kGoalFriendsMost))break;
        const auto* top=static_cast<const unsigned char*>(q.top.obj);
        if(!q.top || !q.seen || ms-q.seen>kSquadSeenMs || !stepobj::Reads(top,kHumanVehicleCtrl+8) || !q.top.Is(top) || top[kDead])continue;
        npc::Threat threats[kMaxThreats];
        const int n=ThreatsNear(Pos(top),npcgoal::kPressureRange,threats);
        float weight=0.0f;
        for(int i=0;i<n;++i)weight+=threats[i].radius;
        GoalFriend e{&q,{}};
        e.f.key=GoalKey(q);std::memcpy(e.f.at,Pos(top),12);
        e.f.pressure=npcgoal::Pressure(weight,q.alive,q.hurtAt && ms-q.hurtAt<kGoalHurtMs);
        e.f.follows=q.control==npc::Control::recruited;   // its player's to look after (Pick rule 3: an anchored helper's reach only)
        goalFriends.push_back(e);
    }
}
// The goal's command taken up afresh (a new goal, or the player's order released): an attack-move's stand and a move's
// pace judged anew, the squad's defence kept (its own shape, SeeSquad), facing from the top towards the point.
void GoalArm(Squad& q,const unsigned char* top) noexcept {
    q.attackSeenFrame=q.attackHoldAt=q.attackShotAt=0;
    q.moveJudgedAt=0;q.moveRushes=true;
    if(q.goalCmd.order==Order::none)return;
    float dir[3];
    if(npc::HorizDir(Pos(top),q.goalCmd.at,dir)){q.guardFwd[0]=dir[0];q.guardFwd[1]=dir[2];}
    else if(!q.guardFwd[0] && !q.guardFwd[1]){q.guardFwd[0]=0.0f;q.guardFwd[1]=1.0f;}
}
void GoalThink(Squad& q,const unsigned char* top,ULONGLONG ms) noexcept {
    GoalFriends(ms);
    const float* at=Pos(top);
    npc::Threat threats[kMaxThreats];
    const int n=ThreatsNear(at,npcgoal::kHuntRange,threats);
    float pos[kMaxThreats][3],weight[kMaxThreats];
    for(int i=0;i<n;++i){std::memcpy(pos[i],threats[i].pos,12);weight[i]=threats[i].radius;}
    npcgoal::Group groups[npcgoal::kGroupsMost];
    npcgoal::Friend friends[kGoalFriendsMost];
    npcgoal::Context c;
    c.ms=ms;std::memcpy(c.at,at,12);c.power=q.hp;c.leash=Cfg().npcGoalLeash;
    c.groupCount=npcgoal::Groups(pos,weight,n,at,groups,static_cast<int>(npcgoal::kGroupsMost));c.groups=groups;
    // ThreatsNear lists the first kMaxThreats in range, not the nearest: the nearest enemy asked of as well.
    const Enemy* nearest=NearestEnemy(at);
    c.engaged=npcgoal::Engaged(groups,c.groupCount) || (nearest && npc::Horiz(at,nearest->aim)<=npcgoal::kEngageRange);
    for(const auto& e:goalFriends)if(e.q!=&q && c.friendCount<kGoalFriendsMost)friends[c.friendCount++]=e.f;
    c.friends=friends;
    if(npcmark::Alive(q.goalEscort)){c.escortAlive=true;std::memcpy(c.escortAt,Pos(static_cast<const unsigned char*>(q.goalEscort.obj)),12);}
    if(!npcgoal::Step(q.goal,c))return;
    q.goalCmd=npcgoal::CommandOf(q.goal.current);
    if(q.cmd.order==Order::none && !q.routeActive)GoalArm(q,top);
    if(Cfg().debug)Log("NPCAI squad %p: goal %s (%.0f,%.0f,%.0f), strength %.2f%s",top,npcgoal::Name(q.goal.current.kind),
                       q.goal.current.at[0],q.goal.current.at[1],q.goal.current.at[2],npcgoal::Strength(q.goal,q.hp),
                       q.cmd.order!=Order::none ? " (under the player's order)" : "");
}
void GoalFrame(Squad& q,const unsigned char* top,ULONGLONG ms) noexcept {
    // A new lead, its default base: the player's squad follows that player (exactly as before goals); its own none.
    const npc::Lead lead=npc::LeadOf(q.control);
    if(!q.goalLeadSet || lead!=q.goalLead) {
        q.goalLeadSet=true;q.goalLead=lead;
        auto base=lead==npc::Lead::player ? npcgoal::FollowBase() : npcgoal::Base{};
        if(top && lead!=npc::Lead::player)campaign::DefaultGoal(top,reinterpret_cast<const float*>(top+kPosition),base);
        npcgoal::SetBase(q.goal,base);
        npcmark::Assign(q.goalEscort,{});q.goalCmd=Command{Order::none,{0.0f,0.0f,0.0f}};
    }
    // Driven by nothing of its own: off, a script's, on a support route, another machine's (its authority's goal).
    if(!Cfg().npcGoals || npc::Scripted(q.control) || q.routeActive || !IsOnlineAuthority(top)) {
        q.goalCmd=Command{Order::none,{0.0f,0.0f,0.0f}};q.goalDriving=false;
        q.goal.current=npcgoal::Goal{};q.goal.thought=0;   // picked afresh once it is back
        return;
    }
    if(npcgoal::Due(q.goal,ms))GoalThink(q,top,ms);
    // The player's order released (STOP), or the goal's first frame: the newest goal, taken up afresh.
    const bool driving=q.cmd.order==Order::none;
    if(driving && !q.goalDriving){q.goalCmd=npcgoal::CommandOf(q.goal.current);GoalArm(q,top);}
    q.goalDriving=driving;
}

// Counted by every member's Think; the top's own Think sets its class and control.
Squad* SeeSquad(unsigned char* top,const unsigned char* h,int cls,npc::Control control,ULONGLONG ms) noexcept {
    Squad* q=FindSquad(top);
    if(!q) {
        // A slot no squad has been counted in lately; never a dismissed one's whose cooldown has yet to put its +0x540
        // back (its soldiers may only be out of this machine's update for a while).
        // The scan runs for a new squad only; a known one is found by the index.
        std::size_t at=squads.size();
        for(std::size_t i=0;i<squads.size();++i) {
            const Squad& e=squads[i];
            if(!e.top || (ms-e.seen>kSquadSeenMs*4 && (!e.dismissed || ms-e.seen>kDismissedGoneMs))){at=i;break;}
        }
        if(at==squads.size())squads.emplace_back();
        q=&squads[at];
        if(q->dismissed)--dismissedCount;
        Retop(*q,ObjRef{});
        npcmark::Assign(q->commandFocus,{});npcmark::Assign(q->goalEscort,{});*q=Squad{};
        q->top=ObjRef::Of(top);squadIndex.Set(top,static_cast<int>(at));q->cls=cls;
        q->number=++lastSquadNumber;
        const auto shape=npc::formation::FromInt(Cfg().npcGuardFormation);   // its defence until the player picks one
        if(npc::formation::GuardShape(shape))q->guardShape=shape;
    }
    if(h==top)q->cls=cls;
    const float hp=At<float>(h,kHumanHp),hpMax=At<float>(h,kHumanHpMax);
    ++q->counting;q->hpCounting+=hp;q->hpMaxCounting+=hpMax;
    q->seen=ms;
    if(q->frame!=GameFrame()) {
        q->alive=q->counting-1;q->counting=1;q->frame=GameFrame();
        q->hp=q->hpCounting-hp;q->hpMax=q->hpMaxCounting-hpMax;q->hpCounting=hp;q->hpMaxCounting=hpMax;
        // Its control from its top's own fields (the top may be another machine's soldier, whose Think does not get here).
        const unsigned char* const root=RootLeader(top);
        q->control=h==top ? control : ControlOf(top,root);
        if(q->routeActive && (npc::Scripted(q->control) || npc::LeadOf(q->control)!=q->routeLead)) {
            q->routeActive=false;q->routeCancelled=true;
        }
        if(q->cmd.order!=Order::none && npc::LeadOf(q->control)!=q->cmdLead) {
            Log("NPCAI squad %p: led by %s now, its order dropped",top,ControlName(q->control));
            q->cmd=Command{Order::none,{0.0f,0.0f,0.0f}};
            npcmark::Assign(q->commandFocus,{});
        }
        GoalFrame(*q,top,ms);   // its own goal (the new lead's default base too)
        // The script let it go (its route ended, it was unfollowed, its position freed) and has not taken it back
        // within ScriptNpcSettleSec: a squad of the plugin's now; with ScriptNpcRecruit the player may recruit it.
        const bool held=Routed(top) || (root && !IsAnyPlayer(root) && Routed(root)) || (At<std::uint32_t>(top,kObjectFlags)&kFixPosition);
        if(fleetescort::enabled && !held && q->wasRouted && !root) {
            q->formation=fleetescort::Station(Pos(top),true);
            if(Cfg().debug && q->formation.lane>=0)
                Log("STEEL squad %p lane=%d offset=(%.0f,%.0f)",top,q->formation.lane,q->formation.across,q->formation.along);
        }
        q->wasRouted=held;
        q->screening=false;
        if(fleetescort::enabled && !held && !root && !q->dismissed && !q->routeActive && q->cmd.order==Order::none) {
            q->fleetGoal[1]=Pos(top)[1];
            q->screening=fleetescort::Goal(q->formation,q->fleetGoal);
        }
        if(npc::Step(q->script,held,ms,static_cast<std::uint64_t>(Cfg().scriptNpcSettleSec*1000.0f))) {
            const bool open=!InSession() && IsOnlineAuthority(top) &&
                            Cfg().scriptNpcRecruit && !q->dismissed && !top[kAutoFollow];
            if(open)top[kAutoFollow]=1;
            Log("NPCAI squad %p: the script let it go (%s): the plugin's now%s",top,ControlName(q->control),open ? ", recruitable" : "");
        }
    }
    // The dismissal's cooldown over: the stock "joins a player who comes near" back (§5.4).
    if(q->dismissed && cooldowns.Ready(SquadKey(top),ms)) {
        top[kAutoFollow]=q->autoFollow;q->dismissed=false;--dismissedCount;
        Log("NPCAI squad %p: its cooldown is over, it may be recruited again",top);
    }
    return q;
}

// What the squad's order makes of a member's anchor and reach (§6.2): guard holds it within NpcGuardRadius of the point,
// engage lets it fight NpcFreeRange round the point it was given at.
struct Orders { const float* anchor; float leash; bool hold; };
Orders OrdersOf(const Squad* q,const float* anchor) noexcept {
    Orders o{anchor,Cfg().npcLeash,false};
    if(!q)return o;
    if(q->routeActive){o.anchor=Pos(static_cast<const unsigned char*>(q->top.obj));return o;}
    if(q->screening && Exec(*q).order==Order::none)return {q->fleetGoal,28.f,true};
    const Command& c=Exec(*q);   // the player's order, else its goal's
    if(mapcmd::PointOrder(c.order)){o.anchor=c.at;o.leash=Cfg().npcGuardRadius;o.hold=true;}
    else if(c.order==Order::engage || c.order==Order::focus){o.anchor=c.at;o.leash=Cfg().npcFreeRange;}
    return o;
}

// --- Boarding (§7) ---
// The stock has no way for a soldier to board (the scripts' RideVehicle seats a DummyVehicleRider). The human side's
// RideVehicle 0x5765E0(human, shared_ptr<vehicle>* by value, seat) does all of it (off the old vehicle, +0x1540/+0x1548/
// +0x1550, SeatRide with force 0, the ride state) and releases one strong reference at its end (0x57690D), so the caller
// takes one first. It checks neither team, nor class mask, nor reach: the plugin does (a free seat whose masks take the
// soldier's class, the seat's riding point within reach). Driver input is preserved by the narrow native
// seat-clear hook; real soldiers occupy driver seats as well as gunner and passenger seats.
using ride_native::kRideVehicle;using ride_native::kRideRelease;using ride_native::kRideSig;using ride_native::kRideReleaseSig;
constexpr std::size_t kHumanMask=0x31C,kSeatClass=0x30,kSeatEnable=0x34,kHumanSeat=0x1540,kHumanRiding=0x1548;
// A board order that has not brought the soldier kBoardProgress m nearer its seat in this long is dropped (the user's
// report #12, 2026-10-11: no NPC ever got into the Proteus's driver seat or the Barga). Not a deadline for the whole walk:
// the seats are offered up to kBoardFar (150 m) away and a soldier walks them at ~2.3 m/s (measured: 95 m to the
// Proteus's driver seat in 48 s), so a fixed 20 s dropped every far order half way and the squad walked them back.
constexpr ULONGLONG kBoardMs=20000;
constexpr float kBoardProgress=1.0f;
bool rideOk=false;
// The vehicle's seat events (seat_events.h): the boarding-sound site 0x632AC6 (mov ecx,[rsi+0x620]; shl al,cl;
// test [rsi+0x628],al) and the seat scan's 0x62F1AA (mov [rsi+0x628],dx; mov ecx,[rsi+0x620]; shl ax,cl). Not as read:
// a crew created aboard is seated as before, with the stock boarding sound.
const unsigned char kSeatSoundSig[]={0x8B,0x8E,0x20,0x06,0x00,0x00,0xD2,0xE0,0x84,0x86,0x28,0x06,0x00,0x00};
const unsigned char kSeatScanSig[]={0x66,0x89,0x96,0x28,0x06,0x00,0x00,0x8B,0x8E,0x20,0x06,0x00,0x00,0x66,0xD3,0xE0};
static_assert(seatevt::kMask==0x628 && seatevt::kShift==0x620,"the offsets the signatures read");
bool seatEventsOk=false;
using ride_native::SharedRef;using ride_native::RideFn;
// Silent boardings (npcai.h SetNpcMissionCrew; 测试站 #41): the stock SeatRide 0x633C10 marks a new rider's seat taken
// and changed itself (0x633D90 -> 0x633FE0: or [+0x628], bit; or [+0x628], bit << [+0x620]), so the vehicle's next
// update (0x674B60 -> 0x632A60) plays the boarding preset unless the change bit is gone first: Quiet right after the ride.
NpcMissionCrewFn missionCrewJudge=nullptr;
// A peer's ride message (HUMAN_EVENT_VEHICLE_RIDE, HumanBase slot 15 0x5774C0): `lea rcx,[rsi-0x120]; call 0x5765E0`.
using ride_native::kRemoteRideCall;using ride_native::kRemoteRideSig;
bool remoteRideHooked=false;
// The vehicle takes `human`'s seat as held from the start: no boarding sound for it (seat_events.h Quiet).
void QuietRide(unsigned char* v,const unsigned char* human) noexcept {
    if(!seatEventsOk || !v || !human || !stepobj::Reads(v,kSeatCount+8) || !Readable(v+seatevt::kShift,12))return;
    for(unsigned k=0;k<SeatCount(v);++k)if(At<const void*>(SeatAt(v,k),kSeatRider)==human) {
        auto& mask=*reinterpret_cast<std::uint16_t*>(v+seatevt::kMask);
        mask=seatevt::Quiet(mask,At<std::uint32_t>(v,seatevt::kShift),k);
        return;
    }
}
bool MissionCrewAboard(const unsigned char* v,const unsigned char* human) noexcept {
    return missionCrewJudge && missionCrewJudge(v,human);
}
// The native receive's ride, then (a mission crew's copy seated in its own vehicle here) the same Quiet as the authority
// wrote after its own ride. The by-value shared_ptr is the callee's (RideVehicle releases it): passed on untouched.
void __fastcall RemoteRide(void* human,SharedRef* vehicle,int seat) noexcept {
    reinterpret_cast<RideFn>(image+kRideVehicle)(human,vehicle,seat);
    auto* h=static_cast<unsigned char*>(human);
    auto* v=stepobj::Reads(h,kHumanRiding+8) ? At<unsigned char*>(h,kHumanRiding) : nullptr;
    if(v && MissionCrewAboard(v,h))QuietRide(v,h);
}

// A soldier's route goes round the vehicles (ground_navigation.h crew::Hull; testhub #31: a boarding one's riding point on
// the far side, the route through the hull, the soldier pressed against it until the order was dropped and given again;
// 2026-11-21: every route ran into the vehicles in its way, parked, driven, empty or not).
// The routes' map ray (layer 22) meets no unit; the bullets' object layer 11 (heli.cpp ObjectRay) meets the vehicles'
// bodies, and 0x108260(body id) gives a vehicle's body its vehicle (docs/re/bullet-pass-re.md, docs/re/boarding-re.md).
constexpr unsigned kBodyObject=0x108260;
const unsigned char kBodyObjectSig[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x05};
const unsigned char kBodyObjectSig2[]={0x8B,0xD1,0x48,0x8D,0x48,0x10,0xE8};   // at +11
using BodyObjectFn=const void*(__fastcall*)(std::uint32_t);
bool hullOk=false;
constexpr float kHullPast=0.05f;   // m past another object's body (a soldier, the walker's own) the ray goes on from
// Whether a-b misses every vehicle's bodies: the nearest object hit each ray, past the others' (a soldier, the walker's
// own; at most kHullHits: a crowd beyond that along half a metre is left to the next check, the route's every 100 ms).
// The vehicle boarded is one of them (crew::Hull::object: the route's identity, not a filter).
bool HullClear(const void*,const float* a,const float* b) noexcept {
    const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
    const float length=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    if(!(length>1e-3f) || !std::isfinite(length))return true;
    const float unit[3]={d[0]/length,d[1]/length,d[2]/length};
    float from[3]={a[0],a[1],a[2]};
    for(int n=0;n<npc::navigation::kHullHits;++n) {
        float at[3]{};std::uint32_t body=0;
        if(ObjectRay(from,b,at,&body)<0.0f || !std::isfinite(at[0]+at[1]+at[2]))return true;
        const void* owner=nullptr;
        __try { owner=reinterpret_cast<BodyObjectFn>(image+kBodyObject)(body); } __except(EXCEPTION_EXECUTE_HANDLER){owner=nullptr;}
        if(owner && FindSoldier(owner))owner=nullptr;
        if(owner && VehicleClassOf(owner)>=0)return false;
        for(int k=0;k<3;++k)from[k]=at[k]+unit[k]*kHullPast;
        if((b[0]-from[0])*unit[0]+(b[1]-from[1])*unit[1]+(b[2]-from[2])*unit[2]<=0.0f)return true;
    }
    return true;
}
// Whether an object-layer body is a vehicle's (parked, driven, nobody's; aircraft too: KnownVehicle is every class). A
// soldier the plugin drives (the dasher itself, its squad: the bodies a walking squad's rays meet first) is told by the
// soldiers' index, without KnownVehicle's Readable (a working-set call each).
bool BodyIsVehicle(std::uint32_t body) noexcept {
    const void* owner=nullptr;
    __try { owner=reinterpret_cast<BodyObjectFn>(image+kBodyObject)(body); } __except(EXCEPTION_EXECUTE_HANDLER){owner=nullptr;}
    return owner && !FindSoldier(owner) && KnownVehicle(owner);
}
// m to the first vehicle body along horizontal `dir` from `pos` at the knees and the chest, `most` with none that near.
// The map ray the dashes' clear way was read with (layer 22) sees no vehicle: 2026-11-21 r2b, a Wing Diver dashed again
// and again into the parked helicopter 7 m off her, clear=19 each time (npc_mobility.h VehicleAlong).
constexpr float kBodyRayUp[]={0.5f,1.4f};
float VehicleAhead(const float* pos,const float* dir,float most) noexcept {
    if(!hullOk || !(most>0.0f))return most;
    float nearest=most;
    for(const float up:kBodyRayUp) {
        const float from[3]={pos[0],pos[1]+up,pos[2]};
        const float d=npc::mobility::VehicleAlong(from,dir,nearest,npc::navigation::kHullHits,ObjectRay,BodyIsVehicle);
        if(d<nearest)nearest=d;
    }
    return nearest;
}
// VehicleAhead for a dash being weighed, the soldier's last look reused while fresh (npc_mobility.h LookFresh).
float VehicleNear(Soldier& s,const float* pos,const float* dir,float most,ULONGLONG ms) noexcept {
    if(npc::mobility::LookFresh(s.mobLook,pos,dir,most,ms))return s.mobLook.m;
    const float m=VehicleAhead(pos,dir,most);
    npc::mobility::LookKeep(s.mobLook,pos,dir,most,m,ms);
    return m;
}
// `floor`, `room`: the boarding circle (npc_logic.h BoardRoom), where the route need not go round the vehicle.
Hull BoardHull(const void* vehicle,const float* floor,float room) noexcept {
    if(!hullOk)return Hull{};
    Hull hull{&HullClear,vehicle};
    hull.inside[0]=floor[0];hull.inside[1]=floor[1];hull.inside[2]=floor[2];hull.room=room;
    return hull;
}
// Every soldier's route (MoveTo) round the vehicles' bodies; `hull` the boarding's (BoardHull) or none.
Hull RouteHull(Hull hull) noexcept {
    if(hullOk && !hull.clear)hull.clear=&HullClear;
    return hull;
}

// Whose a seat's input is: the plugin's real NPC driver (npc), or why not (the diagnosis names it: NpcVehicleAi below).
enum class SeatInputOwner : std::uint8_t { npc, off, notOther, notSoldier, player, dead, remote, seatMismatch, vehicle, notSeat0 };
const char* SeatInputOwnerName(SeatInputOwner o) noexcept {
    switch(o) {
    case SeatInputOwner::npc: return "the NPC's";
    case SeatInputOwner::off: return "the plugin's NPC driving off";
    case SeatInputOwner::notOther: return "no real rider";
    case SeatInputOwner::notSoldier: return "rider not a soldier";
    case SeatInputOwner::player: return "a player's";
    case SeatInputOwner::dead: return "rider dead";
    case SeatInputOwner::remote: return "rider another machine's";
    case SeatInputOwner::seatMismatch: return "rider's seat is another";
    case SeatInputOwner::vehicle: return "vehicle dead, empty or another machine's";
    case SeatInputOwner::notSeat0: return "not seat 0";
    }
    return "?";
}
SeatInputOwner NpcSeatInputOwner(unsigned char* seat) noexcept {
    if(!Cfg().enabled || !Cfg().customNpcAi || !Cfg().npcBoarding)return SeatInputOwner::off;
    if(!Readable(seat,kSeatRiderCtrl+8) || SeatRider(seat)!=Rider::other)return SeatInputOwner::notOther;
    auto* h=At<unsigned char*>(seat,kSeatRider);
    if(!IsSoldierClass(h))return SeatInputOwner::notSoldier;
    if(IsAnyPlayer(h))return SeatInputOwner::player;
    if(h[kDead])return SeatInputOwner::dead;
    if(!IsOnlineAuthority(h))return SeatInputOwner::remote;
    if(At<const void*>(h,kHumanSeat)!=seat)return SeatInputOwner::seatMismatch;
    auto* v=At<unsigned char*>(h,kHumanRiding);
    if(!stepobj::Reads(v,kSeatCount+8) || v[kDead] || SeatCount(v)==0 || !IsOnlineAuthority(v))return SeatInputOwner::vehicle;
    return SeatAt(v,0)==seat ? SeatInputOwner::npc : SeatInputOwner::notSeat0;
}
bool OwnsNpcSeatInput(unsigned char* seat) noexcept { return NpcSeatInputOwner(seat)==SeatInputOwner::npc; }

bool SeatTakes(const unsigned char* v,unsigned i,const unsigned char* h) noexcept {
    const unsigned char* seat=SeatAt(const_cast<unsigned char*>(v),i);
    if(accessmotion::Taken(seat,h))return false;
    if(SeatRider(seat)!=Rider::none || (i==0 && !RealDriverNativeReady()))return false;
    // A Vehicler's own vehicle (zw_vehicle_dispatch.h): its driver seat is its owner's alone (vehicler-plan.md §2.3); the
    // gunner and passenger seats are offered as any vehicle's.
    if(vstart::DriverSeatBarred(i,ZwVehicleOwner(v),h))return false;
    return (At<std::uint32_t>(h,kHumanMask)&At<std::uint32_t>(seat,kSeatClass)&At<std::uint32_t>(seat,kSeatEnable))!=0;
}

// Walks to its seat's riding point and boards there; false once the order is over (done, gone, timed out).
bool Board(Soldier& s,unsigned char* h,const float* pos,ULONGLONG ms) noexcept {
    auto v=static_cast<unsigned char*>(const_cast<void*>(s.boardV.obj));
    if(!v || !stepobj::Reads(v,kSeatCount+8) || !s.boardV.Is(v) || v[kDead] || ms-s.boardAt>kBoardMs || s.boardSeat<0 || static_cast<unsigned>(s.boardSeat)>=SeatCount(v) ||
       !IsOnlineAuthority(h) || !OnlineMaySeatNpc(v) || !SeatTakes(v,static_cast<unsigned>(s.boardSeat),h)) {
        float at[3]{},reach=0.0f;
        const bool seen=v && s.boardV.Is(v) && stepobj::Reads(v,kSeatCount+8) && s.boardSeat>=0 &&
            SeatPoint(v,static_cast<unsigned>(s.boardSeat),at,&reach);
        Log("NPCAI soldier %p: board order dropped (%s) seat %d point (%.1f,%.1f,%.1f) reach %.1f soldier (%.1f,%.1f,%.1f) %.1f m off",
            h,ms-s.boardAt>kBoardMs ? "too long" : "the seat or the vehicle is gone",s.boardSeat,at[0],at[1],at[2],reach,
            pos[0],pos[1],pos[2],seen ? npc::Dist(pos,at) : -1.0f);
        s.boardV=ObjRef{};
        return false;
    }
    float at[3],reach=0.0f;
    if(!SeatPoint(v,static_cast<unsigned>(s.boardSeat),at,&reach) || !std::isfinite(reach) || reach<=0.0f) {
        s.boardV=ObjRef{};
        return false;
    }
    // RideVehicle does not check distance itself. Match the seat's real spherical reach, including height;
    // horizontal distance alone would seat a soldier standing on a different floor.
    const float off=npc::Dist(pos,at);
    npc::BoardWalk walk{s.boardBest,s.boardAt};
    npc::BoardWalking(walk,off,ms,kBoardMs,kBoardProgress);   // getting nearer renews it (the check above drops a stale one)
    s.boardBest=walk.best;s.boardAt=walk.since;
    if(off>=reach) {
        // The native riding point is a trigger centre, not necessarily a walkable foot position.
        // Project only within that trigger's vertical reach, never onto a roof or another floor.
        // Stop near enough that arriving anywhere in the stop circle is inside the trigger (npc_logic.h BoardStop).
        float walkAt[3];
        const float room=npc::BoardingFloor(at,reach,walkAt,[](const float* a,const float* b,float* hit){
            return MapFloorRay(a,b,hit);
        });
        const float stop=(std::min)(room,npc::kBoardStopMost);
        if(stop<=0.0f) {
            Stand(h); // nextThink already wrote native movement; a rejected entrance must hold, not reuse that intent.
            return true;
        }
        MoveTo(h,pos,walkAt,stop,ms,1.0f,BoardHull(v,walkAt,room));
        return true;
    }
    auto ctrl=At<unsigned char*>(v,kSelfCtrl);
    if(!rideOk || !ctrl || At<std::int32_t>(ctrl,8)==0){s.boardV=ObjRef{};return false;}
    // The by-value shared_ptr's reference: RideVehicle (callee-destroyed argument) lets go of it on every return, the
    // seated or refused path at 0x57690D and the already-in-that-seat one through 0x8DF40 (0x576723), so none leaks.
    if(s.boardSeat==0 && !PrepareNpcVehicle(v,false)){s.boardV=ObjRef{};return false;}
    _InterlockedIncrement(reinterpret_cast<volatile long*>(ctrl+8));
    SharedRef ref{v,ctrl};
    reinterpret_cast<RideFn>(image+kRideVehicle)(h,&ref,s.boardSeat);
    if(!HumanOnFoot(h) && MissionCrewAboard(v,h))QuietRide(v,h);   // a mission AI vehicle's own crew: no boarding sound
    if(!HumanOnFoot(h))AnnounceNpcBoarding(h);
    Log("NPCAI soldier %p boards v=%p seat %d: %s",h,v,s.boardSeat,HumanOnFoot(h) ? "refused by the stock ride" : "seated");
    s.boardV=ObjRef{};
    return true;
}

bool FormationMove(Soldier& s,unsigned char* h,const float* pos,const Squad* q,const unsigned char* root,ULONGLONG ms,
                   const char** move,float* left=nullptr) noexcept;
bool PickUp(Soldier& s,unsigned char* h,const float* pos,ULONGLONG ms) noexcept;

// A move / attack-move (the user, 2026-10-09: "如果npc在打怪，就没办法移动了"): the soldier walks to its place by the
// order's point (its formation slot, else the point itself) -- the player's command, over its own dodging, falling
// back and combat spot (Drive takes this first; its look and trigger stay on its target). Its squad's top there: the
// order is a guard of the point from then on (mapcmd_logic.h Arrive), the squad holds it and fights what comes.
// On the way the members keep with their top while it is still kPointFollow m from the point (one long route searched a
// squad, not one a soldier: the shared per-frame search budget is what kept them standing), and take their places by
// the point once it is near.
constexpr float kPointArrive=6.0f;   // m: the top this near its place has reached the order's point
constexpr float kPointFollow=30.0f,kTopKeep=5.0f;
float PointArrive(npc::formation::Shape s) noexcept {
    return kPointArrive+(s==npc::formation::Shape::stock ? Cfg().npcGuardRadius*0.5f : 0.0f);
}
bool Pursue(Soldier& s,unsigned char* h,const float* pos,Squad* q,const unsigned char* root,ULONGLONG ms,const char** move) noexcept {
    float left=0.0f;
    const auto* top=static_cast<const unsigned char*>(q->top.obj);
    Command& c=Exec(*q);   // the player's move, else its goal's (an advance, a hunt, a support, a regroup)
    // The paced march (mapcmd.cpp MapPaceScale): the whole squad at its top's share, so its members keep with it.
    const float pace=MapPaceScale(q->top.obj);
    if(!q->top.Is(h) && top && !top[kDead] && HumanOnFoot(top) && npc::Horiz(Pos(top),c.at)>kPointFollow) {
        left=npc::Horiz(pos,c.at);
        MoveTo(h,pos,Pos(top),kTopKeep,ms,pace);
    } else if(!FormationMove(s,h,pos,q,root,ms,move,&left)) {
        left=npc::Horiz(pos,c.at);
        MoveTo(h,pos,c.at,Cfg().npcGuardRadius*0.5f,ms,pace);
    }
    *move=c.order==Order::move ? "move order" : "attack-move";
    if(q->top.Is(h)) {
        const Order was=c.order;
        c.order=mapcmd::Arrive(c.order,left,PointArrive(q->guardShape));
        if(c.order!=was)Log("NPCAI squad %p: at its %s point (%.0f,%.0f,%.0f): guarding it%s",h,was==Order::move ? "move" : "attack-move",
                            c.at[0],c.at[1],c.at[2],&c==&q->goalCmd ? " (its own goal)" : "");
    }
    return true;
}

// A move's own pace (mapcmd_logic.h MoveRushes: the rules in their order there), weighed from its top every
// kMoveJudgeMs and the same for every member: true pushes on (forced), false stops to fight what it meets (as an
// attack-move). Any other order: true (PursuitOf reads it only for a move).
bool MoveJudged(Squad& q,ULONGLONG ms) noexcept {
    const Command& c=Exec(q);
    if(!mapcmd::JudgedMove(c.order))return true;
    if(q.moveJudgedAt && ms-q.moveJudgedAt<mapcmd::kMoveJudgeMs)return q.moveRushes;
    q.moveJudgedAt=ms;
    const auto* top=static_cast<const unsigned char*>(q.top.obj);
    if(!top || top[kDead])return q.moveRushes;
    const float* at=Pos(top);
    float ahead[3]{};
    const bool way=npc::HorizDir(at,c.at,ahead);
    mapcmd::MoveSense m{npc::Horiz(at,c.at),false,q.hurtAt ? ms-q.hurtAt : ~0ull,0.0f};
    npc::Threat threats[kMaxThreats];
    const int n=ThreatsNear(at,mapcmd::kMoveThreatM,threats);
    for(int i=0;i<n;++i) {
        float to[3];
        const float d=npc::Horiz(at,threats[i].pos);
        // On the way: ahead of the top (or round it with no way left) and short of the point's far side.
        const bool front=!way || (npc::HorizDir(at,threats[i].pos,to) && to[0]*ahead[0]+to[2]*ahead[2]>mapcmd::kMoveAheadCos);
        if(!front || d>m.left+mapcmd::kMoveBlockM)continue;
        m.threatAhead+=threats[i].radius;   // ThreatsNear's weight: a large one 3
        if(d<mapcmd::kMoveBlockM)m.blocked=true;
    }
    const bool rushes=mapcmd::MoveRushes(m);
    if(rushes!=q.moveRushes && Cfg().debug)
        Log("NPCAI squad %p: its move %s (%.0f m left, threat ahead %.1f%s%s)",top,rushes ? "pushes on" : "stops to fight",m.left,
            m.threatAhead,m.blocked ? ", blocked" : "",m.sinceHurt<mapcmd::kMoveRushHurtMs ? ", under fire" : "");
    q.moveRushes=rushes;
    return rushes;
}

// One member's frame under an attack-move (its target, its shot) folded into its squad's stand; whether the squad holds
// (mapcmd_logic.h AttackMoveHolds): a target this frame or the last one seen by any member, the stand's start when the
// squad saw none the frame before.
bool AttackMoveSee(Squad& q,bool target,bool fired,ULONGLONG ms) noexcept {
    const ULONGLONG frame=GameFrame();
    if(target) {
        if(!q.attackSeenFrame || q.attackSeenFrame+1<frame)q.attackHoldAt=ms;
        q.attackSeenFrame=frame;
    }
    if(fired)q.attackShotAt=ms;
    const bool seen=q.attackSeenFrame && q.attackSeenFrame+1>=frame;
    return mapcmd::AttackMoveHolds(seen,ms-q.attackHoldAt,q.attackShotAt ? ms-q.attackShotAt : ~0ull);
}

// --- Its backpack weapon (docs/re/npc-backpack-re.md; npc_backpack.h) ---
// The enemies within `radius` of target `t`'s lock point, `t` among them.
bool PackGroupExists(const Enemy& t,float radius) noexcept {
    int found=0;
    return world.enemyGrid.AnyAround(t.aim,radius,[&](int i) noexcept {
        return npc::Dist(world.enemy[static_cast<std::size_t>(i)].aim,t.aim)<=radius && ++found>=npcpack::kGroupLeast;
    });
}
ULONGLONG packLoggedAt=0;
// After the main weapon's look and trigger: a throw or a swing at `t` when its backpack weapon is for it (npc_backpack.h
// Fits, the friends clear, the map open along its way), the look turned onto it first and the main trigger off meanwhile;
// while the use goes on (the game's WeaponSet 0 sub weapon, then kHoldFrames) the look stays on it and the main trigger and
// the weapon picks stay off (a switch or a shot must not cut the throw). A hand-reloaded one (the sabers) empty: the long
// press's reload, once each time it runs dry (again after kReloadGapMs).
void Backpack(Soldier& s,unsigned char* h,const Enemy* t,const float* eye,unsigned mask,ULONGLONG ms) noexcept {
    if(!Cfg().npcBackpack || !NpcBackpackReady())return;
    NpcPackSlot slots[2];
    const int n=NpcPackSlots(h,slots,2);
    if(!n)return;
    for(int i=0;i<n;++i) {
        const int k=slots[i].slot&1;
        if(At<std::int32_t>(slots[i].weapon,kWeaponAmmo)>0){s.packEmpty[k]=false;continue;}
        if(s.packEmpty[k] && ms-s.packReloadAt[k]<npcpack::kReloadGapMs)continue;
        s.packEmpty[k]=true;s.packReloadAt[k]=ms;
        NpcPackReload(slots[i].weapon);
    }
    const ULONGLONG frame=GameFrame();
    if(NpcPackBusy(h) || frame<s.packHoldUntil) {
        if(mask&kMaskLook)Look(h,s.packDir);
        h[kTrigger]=0;h[kPickWeapon]=h[kPickWeapon+1]=h[kPickWeapon+2]=0;
        return;
    }
    if(!t)return;
    const float dist=npc::Dist(eye,t->aim);
    for(int i=0;i<n;++i) {
        const PackWeapon& row=*slots[i].row;
        const unsigned char* w=slots[i].weapon;
        if(!NpcPackCanUse(h,slots[i].slot))continue;
        const float reach=At<float>(w,kArmReach),blast=At<float>(w,kArmBlast),speed=At<float>(w,kWeaponSpeed)*60.0f,
                    factor=At<float>(w,kWeaponGravity);
        npcpack::Weapon pack{row.use,std::isfinite(reach) && reach>0.0f ? reach : 0.0f,std::isfinite(blast) && blast>0.0f ? blast : 0.0f,
                             row.area,std::isfinite(speed) && speed>0.0f ? speed : 0.0f,
                             std::isfinite(factor) && factor>0.0f ? factor*npcpack::kGravity : 0.0f,row.lift,
                             At<std::int32_t>(w,kWeaponAmmo)>0};
        if(!npcpack::Rested(row.use,s.packUsed,ms-s.packAt))continue;
        const npcpack::Target target{dist,npc::Horiz(eye,t->aim),t->aim[1]-eye[1],t->points>=kLargePoints};
        float pitch=0.0f,dir[3],hit[3];
        if(!npcpack::Fits(pack,target,&pitch,[&]() noexcept { return PackGroupExists(*t,npcpack::GroupRadius(pack)); }))continue;
        if(row.use==PackUse::thrown) {
            npcpack::ThrowLook(eye,t->aim,pitch,row.lift,dir);
            if(!PackArcClearOf(h,pack,eye,t->aim,pitch,[](const float* from,const float* to) noexcept {
                float collision[3];return MapRay(from,to,collision)>=0.0f;
            }))continue;
        } else {
            dir[0]=t->aim[0]-eye[0];dir[1]=t->aim[1]-eye[1];dir[2]=t->aim[2]-eye[2];
            const float wall=MapRayQ(h,t->object,eye,t->aim,hit);
            if(!ShotClearOf(h,t->object,eye,t->aim,0.0f) || (wall>=0.0f && wall<dist-2.0f))continue;
        }
        if(!(mask&kMaskLook))return;
        Look(h,dir);
        h[kTrigger]=0;
        if(!npcpack::AimOn(row.use,At<float>(h,kViewPitch),At<float>(h,kViewYaw),dir,dist))return;   // turning onto it
        if(!NpcPackUse(h,slots[i].slot))return;
        s.packUsed=true;s.packAt=ms;s.packHoldUntil=frame+npcpack::kHoldFrames;
        std::memcpy(s.packDir,dir,sizeof(dir));
        if(ms-packLoggedAt>=kLogMs) {
            packLoggedAt=ms;
            Log("NPCAI soldier %p: backpack %ls (slot %d, %s) at %.0f m",h,row.label,slots[i].slot,
                row.use==PackUse::thrown ? "thrown" : "direct",dist);
        }
        return;
    }
}

// --- Their own dashes (docs/re/npc-mobility-re.md; npc_mobility.h) ---
// After Drive (its move written, the walk recorded by MoveTo, the crowd response by Evade), on the soldiers this machine
// runs and never a script's unit: one press a frame into the block the stock clears at the next Think (0x596BAE), taken by
// that frame's slot 5 (0x59ABB0 / PaleWing 0x5808B0), after slot 4 has turned this frame's stick into +0x11E0, the
// direction both dashes launch along.
constexpr std::size_t kSecondary=0xD72;       // WeaponSet k's secondary action pressed at +k (Fencer: dash / boost)
constexpr std::size_t kDashPress=0xD7B;       // dash pressed (the Wing Diver's: PaleWing slot 5 reads it, 0x580B06)
constexpr unsigned kMaskSecondary=0x100,kMaskDash=0x400;   // +0x158C bits 8 / 9 keep d72 / d73, bit 10 d7B (0x573B46..)
constexpr std::size_t kSupport=0x711;         // CharacterControl_Walk support: 2 on the ground (0x573F7C)
constexpr std::size_t kAirFrames=0x1264;      // frames off the ground in a row (0x573F85; 0 on the ground)
constexpr std::size_t kHumanState=0x39C;      // anything but bit 1: downed, grabbed, aboard (0x580B30)
constexpr std::size_t kActionHolder=0x1A28;   // the action lock's holder: a weapon reloading / switching (0x590A43)
constexpr std::size_t kActionLevel=0x1A30;    // the lock's level: 0x590D70(h,2) refuses the dash at >= 2, holder or not
// The Wing Diver: energy +0x308 of +0x304 (0x54A2E0), overheated +0x2FC, the dash's cost +0x2380 (0x580BA3), both dash
// states' action limits 0xE39 (0x58387B, 0x583DBB).
constexpr std::size_t kEnergyMax=0x304,kEnergy=0x308,kOverheat=0x2FC,kDashCost=0x2380;
constexpr std::uint32_t kWingDashLimits=0xE39;
// The Fencer: a weapon's SecondaryFire_Type +0x690 (0x6985A4); the swaps +0x2082 (dash -> boost) / +0x2083 (boost ->
// dash, 0x5672B1); the action cancel window +0x2041 (a press there is that, 0x5672DA); dashes left / most +0x207C /
// +0x2078, free to chain +0x2080 (0x567365); boosts left / most +0x2068 / +0x2064; the dash state's limits 0xA38 (0x569DD7).
constexpr std::size_t kSecondaryType=0x690;
constexpr std::size_t kDashToBoost=0x2082,kBoostToDash=0x2083,kCancelWindow=0x2041,kDashChain=0x2080;
constexpr std::size_t kDashLeft=0x207C,kDashMost=0x2078,kBoostLeft=0x2068,kBoostMost=0x2064;
constexpr std::uint32_t kFencerDashLimits=0xA38;
constexpr ULONGLONG kFencerGapMs=500;   // between two of a Fencer's own moves (the stock chain interval +0x2074: 0.5 s)
const Signature kWingDashSigs[]={
    {0x580B06,{0x44,0x38,0xBF,0x7B,0x0D,0x00,0x00,0x0F,0x84,0xEF,0x00,0x00,0x00,0xF6,0x87,0xD0},16},   // d7B, then +0x5D0 & 4
    {0x580B20,{0xF7,0x87,0x8C,0x15,0x00,0x00,0x00,0x04,0x00,0x00,0x0F,0x84,0xD2,0x00,0x00,0x00},16},   // mask bit 10
    {0x580B30,{0xF7,0x87,0x9C,0x03,0x00,0x00,0xFD,0xFF,0xFF,0xFF},10},                                 // +0x39C & ~2
    {0x580B40,{0x44,0x39,0xBF,0xFC,0x02,0x00,0x00},7},                                                 // not overheated
    {0x580BA3,{0xF3,0x0F,0x10,0x8F,0x80,0x23,0x00,0x00},8},                                            // the cost +0x2380
    {0x54A2E0,{0xF3,0x0F,0x10,0x81,0x08,0x03,0x00,0x00,0x0F,0x2F,0xC8,0x72,0x0B,0xC7,0x81,0x08},16},   // cost >= energy: 0
    {0x54A2F8,{0xF3,0x0F,0x10,0x91,0x04,0x03,0x00,0x00},8},                                            // the tank +0x304
    {0x5804B6,{0x83,0xB9,0xFC,0x02,0x00,0x00,0x01},7},                                                 // overheated: free
    {0x58387B,{0xC7,0x87,0xD0,0x05,0x00,0x00,0x39,0x0E,0x00,0x00},10},                                 // 0x583820: 0xE39
    {0x583DBB,{0xC7,0x87,0xD0,0x05,0x00,0x00,0x39,0x0E,0x00,0x00},10},                                 // 0x583D60: 0xE39
    {0x573B60,{0x0F,0xBA,0xE0,0x0A,0x72,0x09,0x66,0xC7,0x86,0x7B,0x0D,0x00,0x00,0x00,0x00},15},        // bit 10 keeps d7B
    {0x590A43,{0x48,0x8B,0x89,0x28,0x1A,0x00,0x00,0x48,0x3B,0xCE},10},                                 // lock holder +0x1A28
    {0x590D79,{0x39,0x91,0x30,0x1A,0x00,0x00,0x7D,0x03},8},                                            // level +0x1A30 < 2
    {0x573F7C,{0x80,0xBE,0x11,0x07,0x00,0x00,0x02},7},                                                 // +0x711 == 2
};
const Signature kFencerMoveSigs[]={
    {0x59AE21,{0x41,0x8B,0x90,0x90,0x06,0x00,0x00,0x83,0xFA,0x06},10},                                 // type 6: the shield
    {0x59AE42,{0x41,0x80,0xBC,0x1E,0x72,0x0D,0x00,0x00,0x00},9},                                       // d72 + set
    {0x573B46,{0x0F,0xBA,0xE0,0x08,0x72,0x07,0xC6,0x86,0x72,0x0D,0x00,0x00,0x00},13},                  // bit 8 keeps d72
    {0x573B53,{0x0F,0xBA,0xE0,0x09,0x72,0x07,0xC6,0x86,0x73,0x0D,0x00,0x00,0x00},13},                  // bit 9 keeps d73
    {0x6985A4,{0x48,0x63,0x81,0x90,0x06,0x00,0x00},7},                                                 // SecondaryFire_Type
    {0x5672B1,{0x41,0x8B,0x08,0x33,0xF6,0x8B,0xC1,0x40,0x38,0xB3,0x82,0x20,0x00,0x00,0x74,0x06},16},   // dash -> boost
    {0x5672C7,{0x40,0x38,0xB3,0x83,0x20,0x00,0x00},7},                                                 // boost -> dash
    {0x5672DA,{0x40,0x38,0xB3,0x41,0x20,0x00,0x00},7},                                                 // the cancel window
    {0x56732E,{0x39,0xB3,0x7C,0x20,0x00,0x00},6},                                                      // dashes left
    {0x567365,{0x40,0x38,0xB3,0x80,0x20,0x00,0x00},7},                                                 // free to chain
    {0x569DD7,{0xC7,0x83,0xD0,0x05,0x00,0x00,0x38,0x0A,0x00,0x00},10},                                 // the dash: 0xA38
    {0x569F52,{0x8B,0x83,0x7C,0x20,0x00,0x00},6},                                                      // a dash used
    {0x566C39,{0x39,0xAB,0x68,0x20,0x00,0x00},6},                                                      // boosts left
    {0x566C62,{0xFF,0x8B,0x68,0x20,0x00,0x00},6},                                                      // a boost used
    {0x590A43,{0x48,0x8B,0x89,0x28,0x1A,0x00,0x00,0x48,0x3B,0xCE},10},                                 // lock holder +0x1A28
    {0x573F7C,{0x80,0xBE,0x11,0x07,0x00,0x00,0x02},7},                                                 // +0x711 == 2
};
bool wingDashOk=false,fencerMoveOk=false;
bool WingDashOn() noexcept { return wingDashOk && Cfg().npcWingDash; }
// Each checked on its own: a mismatch turns that one off (a line logged), never the rest of the AI.
bool MobilitySigs(const Signature* sigs,std::size_t n,const char* what) noexcept {
    for(std::size_t i=0;i<n;++i) {
        bool same=false;
        __try { same=Matches(sigs[i].rva,sigs[i].bytes,sigs[i].size); } __except(EXCEPTION_EXECUTE_HANDLER){same=false;}
        if(!same){Log("NPCAI %s off: signature %#zx not as docs/re/npc-mobility-re.md reads it",what,sigs[i].rva);return false;}
    }
    return true;
}
void InstallMobility() noexcept {
    wingDashOk=MobilitySigs(kWingDashSigs,sizeof(kWingDashSigs)/sizeof(kWingDashSigs[0]),"wing dash");
    fencerMoveOk=MobilitySigs(kFencerMoveSigs,sizeof(kFencerMoveSigs)/sizeof(kFencerMoveSigs[0]),"fencer dash / boost");
    Log("NPCAI own dashes: Wing Diver %s, Fencer %s",wingDashOk ? "on" : "off",fencerMoveOk ? "on" : "off");
}

// This frame's walk (MoveTo), when it walked: how far its goal and where the walk stops short of it, the route's next
// corner and its rise, the way to it; the route straight ahead (StraightRun) and the way along it; its pace (under 1: a
// paced march's, MapPaceScale).
struct Way { bool walking; float goalDist,stop,wayDist,rise,run,pace; float dir[3],runDir[3]; };
Way WayOf(const Soldier& s,const float* pos) noexcept {
    Way w{};
    if(s.moveFrame!=GameFrame() || s.moveFrame==0)return w;
    w.walking=true;
    w.goalDist=npc::Horiz(pos,s.moveGoal);w.stop=s.moveStop;w.wayDist=npc::Horiz(pos,s.moveWay);w.rise=s.moveWay[1]-pos[1];
    w.run=s.moveRun;w.pace=s.movePace;
    std::memcpy(w.dir,s.moveDir,12);std::memcpy(w.runDir,s.moveRunDir,12);
    return w;
}
// The walks no dash is for: to a box, its seat, the support route's quiet walk.
bool DashFree(const Plan& p) noexcept {
    static const char* const kQuiet[]={"to a box","to its seat","support route","support follow","attack-move stand"};
    for(const char* m:kQuiet)if(std::strcmp(p.move,m)==0)return false;
    return true;
}
// What a walk is for (npc_mobility.h Need): falling back; the player's move / attack-move order; a fight's (a target:
// its combat spot); else keeping up (a formation, its post).
npc::mobility::Need NeedOf(const Soldier& s,const Plan& p) noexcept {
    if(std::strcmp(p.move,"fall back")==0)return npc::mobility::Need::retreat;
    if(std::strcmp(p.move,"move order")==0 || std::strcmp(p.move,"attack-move")==0)return npc::mobility::Need::order;
    return s.target.obj ? npc::mobility::Need::fight : npc::mobility::Need::keepUp;
}
// A clear waist ray cannot tell whether there is still a floor to land on.
// Walk the live grid there instead of starting a long, unsteerable dash.
bool ChangedRun(const float* pos,const float* dir,float span) noexcept {
    return navchanges::Affected(pos[0],pos[2],pos[0]+dir[0]*span,pos[2]+dir[2]*span,SoldierRoute().radius);
}
// The m free along horizontal `dir` at the waist on the map (terrain, buildings: no vehicles, VehicleNear), up to `most`.
float ClearAhead(const float* pos,const float* dir,float most) noexcept {
    const float from[3]={pos[0],pos[1]+1.0f,pos[2]},to[3]={from[0]+dir[0]*most,from[1],from[2]+dir[2]*most};
    float hit[3];
    const float wall=MapRay(from,to,hit);
    return wall<0.0f || !std::isfinite(wall) ? most : wall;
}
// The nearest enemy within twice the danger reach, and the cosine between `dir` and the way to it.
bool ThreatAhead(const float* pos,const float* dir,float* dot) noexcept {
    const Enemy* e=NearestEnemy(pos);
    *dot=-1.0f;
    if(!e || npc::Horiz(pos,e->aim)>=Cfg().npcDangerRange*2.0f)return false;
    float to[3];
    if(npc::HorizDir(pos,e->aim,to))*dot=to[0]*dir[0]+to[2]*dir[2];
    return true;
}
// The press in flight ended: misses counted (kMissOff in a row: off for this soldier, one line).
void MobilityOutcome(Soldier& s,const unsigned char* h,npc::mobility::Outcome o,const char* what) noexcept {
    if(o==npc::mobility::Outcome::pending)return;
    if(npc::mobility::CountMiss(s.mobMiss,o) && !s.mobOff) {
        s.mobOff=true;
        Log("NPCAI %s %p: %d presses in a row not taken (limits 0x%X mask 0x%X state 0x%X lock %p): its own dashes off for it",what,h,
            s.mobMiss,At<std::uint32_t>(h,kActionLimits),At<std::uint32_t>(h,kControlMask),At<std::uint32_t>(h,kHumanState),
            At<const void*>(h,kActionHolder));
    }
}

// The Wing Diver's dash (d7B): its gates and budget read first (never pressed to be refused, never the stock's
// overheat), out of a crowd, else along the straight run of the route of a long walk (npc_mobility.h WingDecide);
// NpcWingDashSec between two, taken or not. Debug: a walk long enough for a dash that is not dashed says why, once in
// kLogMs for each soldier (WDDASH skip).
void WingDash(Soldier& s,unsigned char* h,const float* pos,const Plan& p,ULONGLONG ms,float restShare) noexcept {
    using namespace npc::mobility;
    const Config& c=Cfg();
    const ULONGLONG frame=GameFrame();
    const bool dashing=At<std::uint32_t>(h,kActionLimits)==kWingDashLimits;
    // How far the last walk dash carried, once its state ended (npc_mobility.h CarryTick): logged, nothing held on it.
    const auto carried=[&](const Carry& was) noexcept {
        if(!c.debug)return;
        const float moved=npc::Horiz(pos,was.from);
        const bool blocked=CarryBlocked(moved,kWingCarry);
        Log("WDDASH %s %p moved=%.1f expected=%.0f in %llu ms from=(%.0f,%.0f,%.0f)",blocked ? "blocked" : "carry",h,moved,kWingCarry,
            ms-was.atMs,was.from[0],was.from[1],was.from[2]);
    };
    const bool busy=Busy(s.mob);
    const Step step=busy ? Advance(s.mob,frame,dashing,false) : Step{};
    {
        const Carry was=s.mobCarry;
        if(CarryTick(s.mobCarry,dashing,step.outcome==Outcome::missed,ms)==CarryNow::measure)carried(was);
    }
    if(busy) {
        if(step.outcome==Outcome::missed && c.debug && ms-s.mobLogAt>=kLogMs) {
            s.mobLogAt=ms;
            Log("WDDASH refused %p: limits 0x%X mask 0x%X state 0x%X overheat %d lock %p air frames %d",h,At<std::uint32_t>(h,kActionLimits),
                At<std::uint32_t>(h,kControlMask),At<std::uint32_t>(h,kHumanState),At<std::int32_t>(h,kOverheat),
                At<const void*>(h,kActionHolder),At<std::int32_t>(h,kAirFrames));
        }
        MobilityOutcome(s,h,step.outcome,"WingDiver");
        return;
    }
    if(!WingDashOn() || s.mobOff || h[kJumpPress])return;
    const unsigned mask=At<std::uint32_t>(h,kControlMask);
    if(!(mask&kMaskMove) || !Rested(ms-s.mobAt,c.npcWingDashSec*restShare))return;
    const WingState st{(mask&kMaskDash)!=0,(At<std::uint32_t>(h,kActionLimits)&4)!=0,(At<std::uint32_t>(h,kHumanState)&~2u)!=0,
                       At<std::int32_t>(h,kOverheat)!=0,
                       WingLocked(At<const void*>(h,kActionHolder)!=nullptr,At<std::int32_t>(h,kActionLevel)),h[kSupport]!=2,
                       At<float>(h,kEnergy),At<float>(h,kEnergyMax),At<float>(h,kDashCost)};
    const char* const gate=WingGate(st,c.npcWingDashReserve);
    const bool evading=s.evadeFrame==frame && (s.evadeMove==npc::Move::back || s.evadeMove==npc::Move::roll);
    WingGoal g{evading,NeedOf(s,p),false,p.fire,false,0.0f,0.0f,-1.0f,-1.0f};
    float dir[3];
    if(evading) {
        if(gate)return;   // backs off on foot (Evade's stick stays)
        std::memcpy(dir,s.evadeDir,12);
    } else {
        // Only the plugin's own walk this frame (MoveTo); the stock's moves and a stand are not known here.
        const Way w=WayOf(s,pos);
        if(!w.walking || !DashFree(p))return;
        g.left=w.goalDist-w.stop;g.run=w.run;g.paced=w.pace<1.0f;
        if(!(g.left>WingFar(g.need,c.npcWingDashFar)))return;   // a walk too short to dash: nothing to say
        std::memcpy(dir,w.runDir,12);
        // The ray and the nearest enemy only when the rest would let it dash (or a line is due).
        const bool say=c.debug && ms-s.mobWhyAt>=kLogMs;
        WingGoal open=g;open.clear=kWingClear;open.threat=false;
        const WingVerdict first=WingDecide(open,c.npcWingDashFar);
        if((!gate && first.why!=Why::none) || say) {
            g.threat=ThreatAhead(pos,dir,&g.threatDot);
            // The map's wall, then (when the map leaves the dash its way) the vehicles' bodies the map has none of.
            g.clear=ClearAhead(pos,dir,kWingClear+1.0f);
            if(g.clear>=kWingClear)g.clear=std::fmin(g.clear,VehicleNear(s,pos,dir,kWingClear+1.0f,ms));
        }
        const WingVerdict v=first.why==Why::none ? first : WingDecide(g,c.npcWingDashFar);
        if(gate || v.why==Why::none) {
            if(say) {
                s.mobWhyAt=ms;
                Log("WDDASH skip %p move=%s need=%s because=%s left=%.0f run=%.0f clear=%.0f fire=%d enemy=%.2f e=%.0f/%.0f C=%.1f air=%d",h,
                    p.move,NeedName(g.need),gate ? gate : BlockName(v.block),g.left,g.run,g.clear,g.firing,g.threat ? g.threatDot : -1.0f,
                    st.energy,st.energyMax,st.cost,st.air);
            }
            return;
        }
    }
    const WingVerdict v=WingDecide(g,c.npcWingDashFar);
    if(v.why==Why::none)return;
    if(ChangedRun(pos,dir,kWingCarry))return;
    if(Begin(s.mob,Act::dash,Ability{0,-1},frame)<0)return;
    Move(h,dir,1.0f);   // a full stick: +0x11E0 past 0.5 (0x583947), else the dash goes straight ahead
    h[kDashPress]=1;
    s.mobAt=ms;
    {   // the walk's dash watched for its carry (a crowd's is not: it goes wherever the crowd lets it); the last first
        Carry was;
        if(CarryPress(s.mobCarry,v.why!=Why::evade,pos,ms,was)==CarryNow::measure)carried(was);
    }
    // `stick` is the view-local stick Move wrote (LocalMove off the view yaw), `dir` the dash's way over the ground.
    if(c.debug)Log("WDDASH %p why=%s move=%s need=%s e=%.0f/%.0f C=%.1f left=%.0f run=%.0f clear=%.0f fire=%d air=%d stick=(%.2f,%.2f) dir=(%.2f,%.2f) at=(%.0f,%.0f,%.0f)",h,
                   WhyName(v.why),p.move,NeedName(g.need),st.energy,st.energyMax,st.cost,g.left,g.run,g.clear,g.firing,st.air,
                   At<float>(h,kMoveX),At<float>(h,kMoveZ),dir[0],dir[2],pos[0],pos[1],pos[2]);
}

// The Fencer's dash / boost (d72+k, the hand whose weapon does it): the stock's own presses on those hands taken off (it
// presses every other frame while far from its target, 0x566699 / 0x56706C, spending the uses wherever the plugin's
// stick points), then one of dash-jump / dash / boost chosen for the way (npc_mobility.h Choose) and pressed, the
// dash-jump's boost in the dash's carry window. Nothing pressed while a weapon holds the action lock (a reload), in the
// action cancel window, or on a hand whose trigger is held.
void FencerMove(Soldier& s,unsigned char* h,const float* pos,const Plan& p,ULONGLONG ms,float restShare) noexcept {
    using namespace npc::mobility;
    const Config& c=Cfg();
    if(!fencerMoveOk || !c.npcFencerMobility || s.mobOff)return;   // left stock
    const unsigned mask=At<std::uint32_t>(h,kControlMask);
    if(!(mask&kMaskMove))return;
    Kind kinds[kHands]{};
    for(int k=0;k<kHands;++k) {
        const unsigned char* w=SetWeapon(h,k);
        if(!w || !Readable(w,kSecondaryType+4) || !(mask&(kMaskSecondary<<k)))continue;
        kinds[k]=Effective(At<std::int32_t>(w,kSecondaryType),h[kDashToBoost]!=0,h[kBoostToDash]!=0);
    }
    const Ability a=AbilityOf(kinds[0],kinds[1]);
    const int hands=(a.dashSet+1)|((a.boostSet+1)<<2)|(h[kDashToBoost] ? 16 : 0)|(h[kBoostToDash] ? 32 : 0);
    if(c.debug && hands!=s.mobHands)Log("FENCERMOVE %p hands: dash=set %d %d/%d boost=set %d %d/%d convert=%d/%d",h,a.dashSet,
                                        At<std::int32_t>(h,kDashLeft),At<std::int32_t>(h,kDashMost),a.boostSet,At<std::int32_t>(h,kBoostLeft),
                                        At<std::int32_t>(h,kBoostMost),h[kDashToBoost],h[kBoostToDash]);
    s.mobHands=hands;
    if(!Any(a))return;
    if(a.dashSet>=0)h[kSecondary+a.dashSet]=0;
    if(a.boostSet>=0)h[kSecondary+a.boostSet]=0;
    const ULONGLONG frame=GameFrame();
    const int dashLeft=At<std::int32_t>(h,kDashLeft),boostLeft=At<std::int32_t>(h,kBoostLeft);
    if(Busy(s.mob)) {
        const Step st=Advance(s.mob,frame,dashLeft<s.mobDashBefore,boostLeft<s.mobBoostBefore);
        if(st.press>=0){Move(h,s.mobDir,1.0f);h[kSecondary+st.press]=1;}
        if(st.outcome!=Outcome::pending)s.mobAt=ms;
        if(st.outcome==Outcome::missed && c.debug)Log("FENCERMOVE %p: press not taken (limits 0x%X dash %d boost %d cancel %d)",h,
                                                      At<std::uint32_t>(h,kActionLimits),dashLeft,boostLeft,h[kCancelWindow]);
        MobilityOutcome(s,h,st.outcome,"Fencer");
        return;
    }
    const std::uint32_t limits=At<std::uint32_t>(h,kActionLimits);
    if(h[kCancelWindow] || (limits&4) || At<const void*>(h,kActionHolder) || (At<std::uint32_t>(h,kHumanState)&~2u))return;
    // Stuck: it has wanted to walk kStuckMs and got under kStuckLeast m from where it was.
    const Way w=WayOf(s,pos);
    bool stuck=false;
    if(!w.walking)s.mobPosAt=0;
    else if(!s.mobPosAt || npc::Horiz(pos,s.mobPos)>=kStuckLeast){std::memcpy(s.mobPos,pos,12);s.mobPosAt=ms;}
    else stuck=Stuck(npc::Horiz(pos,s.mobPos),ms-s.mobPosAt);
    if(!Rested(ms-s.mobAt,static_cast<float>(kFencerGapMs)/1000.0f*restShare))return;
    Situation sit{};
    sit.evade=s.evadeFrame==frame && s.evadeMove==npc::Move::back && Rested(ms-s.rollAt,c.npcRollSec);
    sit.landed=h[kSupport]==2;
    sit.dashBusy=limits==kFencerDashLimits && !h[kDashChain];
    sit.dashLeft=dashLeft;sit.boostLeft=boostLeft;
    float dir[3]={0.0f,0.0f,0.0f},dot=-1.0f;
    if(sit.evade)std::memcpy(dir,s.evadeDir,12);
    else if(w.walking && DashFree(p)) {
        std::memcpy(dir,w.dir,12);
        sit.goalDist=w.goalDist;sit.wayDist=w.wayDist;sit.rise=w.rise;sit.stuck=stuck;
        sit.clear=ClearAhead(pos,dir,kDashJumpClear);
    }
    sit.threatNear=ThreatAhead(pos,dir,&dot);
    Ability use=a;   // a hand whose trigger is held (a charge, a swing) is left to it
    if(use.dashSet>=0 && h[kTrigger+use.dashSet])use.dashSet=-1;
    if(use.boostSet>=0 && h[kTrigger+use.boostSet])use.boostSet=-1;
    const Ranges ranges{c.npcFencerDashJumpRange,c.npcFencerDashRange,c.npcFencerDashReserve};
    Act act=Choose(use,sit,ranges);
    // A walk's dash / dash-jump only: the vehicles' bodies along the way (the map ray has none), looked for once it would
    // go (they stop the dashes, never make a boost: Situation::vehicle).
    if(!sit.evade && (act==Act::dash || act==Act::dashJump)){sit.vehicle=VehicleNear(s,pos,dir,kDashJumpClear,ms);act=Choose(use,sit,ranges);}
    if(act==Act::none)return;
    if(ChangedRun(pos,dir,act==Act::dashJump ? 35.0f : 20.0f))return;
    const int set=Begin(s.mob,act,use,frame);
    if(set<0)return;
    s.mobDashBefore=dashLeft;s.mobBoostBefore=boostLeft;
    // Up a ledge right ahead: the stick at rest, the boost straight up (0x566C97: (0, 25.2, 0)); else along the way.
    const bool up=act==Act::boost && sit.rise>kBoostRise && sit.wayDist<kBoostStraightUp;
    if(up){Stand(h);s.mobDir[0]=s.mobDir[1]=s.mobDir[2]=0.0f;}
    else{Move(h,dir,1.0f);std::memcpy(s.mobDir,dir,12);}
    h[kSecondary+set]=1;
    if(sit.evade)s.rollAt=ms;
    if(c.debug)Log("FENCERMOVE %p %s why=%s set=%d dash=%d boost=%d goal=%.0f way=%.0f rise=%.1f clear=%.0f vehicle=%.0f stuck=%d near=%d",h,ActName(act),
                   sit.evade ? "dodge" : up ? "boost-up" : act==Act::boost ? (stuck ? "boost-stuck" : "boost-ledge") : "way",set,dashLeft,boostLeft,sit.goalDist,
                   sit.wayDist,sit.rise,sit.clear,std::isfinite(sit.vehicle) ? sit.vehicle : -1.0f,stuck,sit.threatNear);
}

// SPRINT's rolls (npc_mobility.h SprintRollBlock): a Ranger's / Air Raider's walk under its squad's SPRINT rolled with the
// stock side roll (d76 with the stick's x over 0.35: Evade's press), diagonally ahead along the route's straight run,
// the side alternating. Debug: a sprinting walk not rolled says why, once in kLogMs for each soldier (SPRINTROLL skip).
void SprintRoll(Soldier& s,unsigned char* h,const float* pos,const Plan& p,ULONGLONG ms,bool sprinting) noexcept {
    using namespace npc::mobility;
    const Config& c=Cfg();
    const Way w=WayOf(s,pos);
    const unsigned mask=At<std::uint32_t>(h,kControlMask);
    const ULONGLONG last=s.rollAt>s.sprintRollAt ? s.rollAt : s.sprintRollAt;
    RollGoal g{sprinting,w.walking,!DashFree(p),p.fire,(mask&kMaskRoll) && (mask&kMaskMove),h[kJumpPress]!=0,
               w.walking ? w.goalDist-w.stop : 0.0f,ms-last,0.0f};
    if(!sprinting)return;
    float x=0.0f,z=0.0f,rx=0.0f,rz=0.0f,way[3]{};
    bool right=s.sprintRollRight;
    if(w.walking) {
        npc::LocalMove(At<float>(h,kViewYaw),w.runDir,1.0f,&x,&z);
        if(!SprintRollStick(x,z,!s.sprintRollRight,&rx,&rz,&right))g.walking=false;
    }
    g.clear=kSprintRollClear;   // the rays only once the rest would let it roll
    RollBlock why=SprintRollBlock(g);
    if(why==RollBlock::none) {
        npc::WorldMove(At<float>(h,kViewYaw),rx,rz,way);
        float clear=ClearAhead(pos,way,kSprintRollClear+1.0f);
        if(clear>=kSprintRollClear)clear=std::fmin(clear,VehicleNear(s,pos,way,kSprintRollClear+1.0f,ms));
        g.clear=std::fmin(clear,w.run);   // and the route runs on straight that far
        why=SprintRollBlock(g);
    }
    if(why!=RollBlock::none) {
        if(c.debug && why!=RollBlock::rest && why!=RollBlock::pressed && ms-s.mobWhyAt>=kLogMs) {
            s.mobWhyAt=ms;
            Log("SPRINTROLL skip %p move=%s because=%s left=%.0f run=%.0f clear=%.0f mask 0x%X",h,p.move,RollBlockName(why),g.left,
                w.run,g.clear,mask);
        }
        return;
    }
    if(ChangedRun(pos,way,kSprintRollClear))return;
    Put<float>(h,kMoveX,rx);Put<float>(h,kMoveY,0.0f);Put<float>(h,kMoveZ,rz);Put<float>(h,kMoveW,1.0f);
    h[kJumpPress]=1;
    s.sprintRollAt=ms;s.sprintRollRight=right;
    if(c.debug)Log("SPRINTROLL %p %s move=%s left=%.0f run=%.0f stick=(%.2f,%.2f) way=(%.2f,%.2f) at=(%.0f,%.0f,%.0f)",h,right ? "right" : "left",
                   p.move,g.left,w.run,rx,rz,way[0],way[2],pos[0],pos[1],pos[2]);
}

// A Rune Blade's (class 5, soldier_factory.h: an AssultSoldier underneath, so kSoldiers[0]) rune steps along a long walk
// (runeblade_npc_logic.h Decide): the takeoff asked of runeblade.cpp (the body's own jump press is the roll), the steps the
// jump press with the stick on the way, which runeblade.cpp's frame turns into a step and pays. Only this machine's NPCs
// (the caller's), the plugin's own walk; it never rolls (SprintRoll is the Ranger's).
void RuneHop(Soldier& s,unsigned char* h,const float* pos,const Plan& p,ULONGLONG ms) noexcept {
    namespace hop=crew::runeblade::npchop;
    const Config& c=Cfg();
    const Way w=WayOf(s,pos);
    hop::In in;
    in.walking=w.walking;in.free=DashFree(p) && (At<std::uint32_t>(h,kControlMask)&kMaskMove)!=0 &&
        w.walking && !ChangedRun(pos,w.runDir,hop::kStepFar);
    in.left=w.walking ? w.goalDist-w.stop : 0.0f;
    in.ground=h[kSupport]==2;in.airFrames=At<std::int32_t>(h,kAirFrames);
    in.ether=crew::runeblade::EtherLevel(h);in.depleted=crew::runeblade::EtherDepleted(h);
    in.pressed=h[kJumpPress]!=0;
    const hop::Act act=hop::Decide(s.runeHop,in,ms);
    if(act==hop::Act::none)return;
    if(act==hop::Act::takeoff) {
        if(!crew::RuneBladeNpcTakeoff(h)){s.runeHop=hop::Hop{};s.runeHop.at=ms;return;}
    } else {
        Move(h,w.runDir,1.0f);   // the step's push along the stick (runeblade_ether_logic.h WorldPush)
        h[kJumpPress]=1;
    }
    if(c.debug)Log("RUNEHOP %p %s left=%.0f ether=%.0f air=%d at=(%.0f,%.0f,%.0f)",h,hop::ActName(act),in.left,in.ether,in.airFrames,
                   pos[0],pos[1],pos[2]);
}

// `sprinting`: its squad under SPRINT (mapcmd_logic.h kSprintMs): the dashes rest kSprintRestShare of their gap, the
// rollers roll their walk (SprintRoll).
void Mobility(Soldier& s,unsigned char* h,const SoldierClass& c,const float* pos,const Plan& p,ULONGLONG ms,bool sprinting) noexcept {
    const float restShare=sprinting ? mapcmd::kSprintRestShare : 1.0f;
    if(soldier::ZwTypeSelf(h)==zwclass::kRuneBlade){RuneHop(s,h,pos,p,ms);return;}
    if(c.agility==Agility::wingDash)WingDash(s,h,pos,p,ms,restShare);
    else if(c.agility==Agility::fencer)FencerMove(s,h,pos,p,ms,restShare);
    else if(c.agility==Agility::roll)SprintRoll(s,h,pos,p,ms,sprinting);
}

// --- The parallel Decide: its guess, the fork, the soldier's intent at its Think (mt above) ---
namespace mt {
// What Drive asked with this frame (game thread): the next fork asks the same from where the soldier stands then.
void Remember(const Soldier& s,const unsigned char* h,const float* anchor,float scope,float reach,bool pick,const Arms& a) noexcept {
    const int i=soldierIndex.Find(h);
    remembered=i;
    if(i<0)return;
    if(guesses.size()<soldiers.size())guesses.resize(soldiers.size());
    Guess& g=guesses[static_cast<std::size_t>(i)];
    if(g.ref.obj!=s.ref.obj || g.ref.ctrl!=s.ref.ctrl){g=Guess{};g.intentFrame=~0ull;g.intentAt=-1;}
    g.ref=s.ref;g.set=true;g.pick=pick && anchor;g.scope=scope;g.reach=reach;g.arms=a;
    g.anchorOf=ObjRef{};
    if(!g.pick)return;
    // Drive's pick just read `anchor` (PickTarget): readable now. An object's position when the address less kPosition
    // is an object the System holds this period (an address compared, nothing read).
    const auto* owner=reinterpret_cast<const unsigned char*>(anchor)-kPosition;
    if(const void* ctrl=stepobj::ControlOf(owner))g.anchorOf=ObjRef{owner,ctrl};
    else std::memcpy(g.anchorAt,anchor,12);
}
// The guess's anchor now (fork, game thread): the object's position while the System holds it by the same block, the
// value kept otherwise; false: the object is gone (or no period to know it by), the pick made at its Think.
bool AnchorNow(const Guess& g,float* to) noexcept {
    if(!g.anchorOf.obj){std::memcpy(to,g.anchorAt,12);return true;}
    if(stepobj::ControlOf(g.anchorOf.obj)!=g.anchorOf.ctrl)return false;
    std::memcpy(to,Pos(static_cast<const unsigned char*>(g.anchorOf.obj)),12);
    return true;
}
void AddClear(Intent& in,const void* target,const float* from,const float* to,float blast) noexcept {
    for(int k=0;k<in.clears;++k)
        if(in.clear[k].target==target && Same1(in.clear[k].blast,blast) && std::memcmp(in.clear[k].to,to,12)==0)return;
    if(in.clears>=kClears)return;
    ClearQ& c=in.clear[in.clears];
    c.target=target;std::memcpy(c.from,from,12);std::memcpy(c.to,to,12);c.blast=blast;
    c.clear=ShotClearNow(in.h,from,to,blast);
    ++in.clears;
}
// HoldFire's (and WastedFire's) answers for `target` with a round of `speed` / `gravity`, kept (once a weapon).
const HoldQ* AddHold(Intent& in,const void* target,float speed,float gravity) noexcept {
    for(int k=0;k<in.holds;++k)
        if(in.hold[k].target==target && Same1(in.hold[k].speed,speed) && Same1(in.hold[k].gravity,gravity))return &in.hold[k];
    if(in.holds>=kHolds)return nullptr;
    const FirePeek p=WastedFirePeekFor(in.h,target,speed,gravity);
    HoldQ& q=in.hold[in.holds++];
    q.target=target;q.speed=speed;q.gravity=gravity;
    q.wasted=static_cast<signed char>(p.wasted);q.hold=static_cast<signed char>(p.hold);
    q.aimSet=p.aimSet;std::memcpy(q.aim,p.aim,12);
    return &q;
}
// Veto's asks of the hands in `hands` at `t` (each hand with its own weapon, an unknown one with the largest blast).
void VetoAsks(Intent& in,const Enemy& t,const float* eye,const Arms& a,unsigned hands) noexcept {
    for(int k=0;k<kHands;++k) {
        if(!(hands&(1u<<k)))continue;
        const int w=a.held[k];
        const bool known=w>=0 && w<a.n;
        AddHold(in,t.object,known ? a.speed[w] : 0.0f,known ? a.gravity[w] : 0.0f);
        AddClear(in,t.object,eye,t.aim,known ? a.arm[w].blast : LargestBlast(a));
    }
}
struct ForkCtx { ULONGLONG frame; };
// One soldier's Decide (a pool thread or the game thread, inside Run): the asks its Drive will make, from what it asked
// last time (its guess: anchor, scope, reach, arms, the hands Veto tests) at the target this frame's pick gives (or the
// one it holds, when the pick needs the game thread), each kept with its question. Only the asks Drive makes: the
// target's hold, friends round it, and, when its held weapon is ready, in reach and the look near enough on it to fire
// within the step, the shot's map ray (when the kept one is due) and line; Veto's hands; with no target, Veto's at the
// stock AI's target. Reads the frame's world (written by Gather alone, before the fork), the soldier's entry and guess
// (written by its Think alone: none runs during Run), the soldier's and the targets' memory (the pass moves nothing:
// physics steps after it), the wastedfire memo and plans (primed before the fork, WastedFirePeekFor: no write) and the
// map (MapRay: a query of the Havok world, not stepping in the pass). Writes its own intent only. No clock, config,
// log, random number or native object's virtual call.
void Decide(void* ctx,int index) noexcept {
    const ULONGLONG frame=static_cast<const ForkCtx*>(ctx)->frame;
    Intent& in=intents[static_cast<std::size_t>(index)];
    const std::size_t slot=static_cast<std::size_t>(forkSlots[static_cast<std::size_t>(index)]);
    const Soldier& s=soldiers[slot];
    const Guess& g=guesses[slot];
    const Arms& a=g.arms;
    const float* pos=Pos(in.h);
    const float eye[3]={pos[0],pos[1]+kEye,pos[2]};
    // Its grid route's floors (MoveTo: RouteStart from where it stands, plus its goal when either
    // stationary or resolved from its live target/leader object at Fork()).
    if(s.routeAsked && s.routeFrame+1==frame) {
        FloorQ& f=in.floor[in.floors++];
        std::memcpy(f.at,pos,12);RouteStart(f.at,f.floor);
        if(in.wantRouteGoal) {
            FloorQ& g2=in.floor[in.floors++];
            std::memcpy(g2.at,in.routeGoal,12);RouteStart(g2.at,g2.floor);
        }
    }
    if(a.held[0]<0) {   // the held weapon not known: Drive's Veto at the stock target, every hand pulled
        if(in.stockRow>=0)VetoAsks(in,world.enemy[static_cast<std::size_t>(in.stockRow)],eye,a,in.hands);
        in.done=true;
        return;
    }
    const int held=EnemyRow(s.target);
    int row=held;   // the target Drive will fight: the pick's, else (its verdicts the game thread's) the one it holds
    if(in.wantPick) {   // its anchor copied by the fork (in.pick.anchor)
        std::memcpy(in.pick.eye,eye,12);in.pick.scope=g.scope;in.pick.reach=g.reach;in.pick.held=held;
        bool known=true;
        const void* const self=in.h;
        PickQ& q=in.pick;
        q.unknowns=0;
        q.row=PickRow(self,held,eye,q.anchor,g.scope,g.reach,[self,&known,&q](int k) noexcept {
            const int w=WastedFirePeek(self,world.enemy[static_cast<std::size_t>(k)].object);
            // A plan's verdict with none made yet (the game thread's): taken as wasted here, asked at Apply.
            if(w<0){if(q.unknowns<kUnknowns)q.unknown[q.unknowns++]=k;else known=false;}
            return w==0;
        });
        in.pickOk=known;
        if(known)row=in.pick.row;
    }
    if(row<0) {   // no target: Drive's Veto at the stock target, its first hand let go
        if(in.stockRow>=0)VetoAsks(in,world.enemy[static_cast<std::size_t>(in.stockRow)],eye,a,in.hands&~1u);
        in.done=true;
        return;
    }
    const Enemy& t=world.enemy[static_cast<std::size_t>(row)];
    const int w0=a.held[0];
    const bool armed=w0<a.n;
    const HoldQ* hold=AddHold(in,t.object,armed ? a.speed[w0] : 0.0f,armed ? a.gravity[w0] : 0.0f);
    {   // ChooseArm's friends round the target
        CloseQ& c=in.close[in.closes++];
        c.target=t.object;std::memcpy(c.at,t.aim,12);c.r=kFriendNearTarget;c.yes=FriendNearNow(in.h,t.aim,kFriendNearTarget);
    }
    // Target LOS ray is needed both by ShotOk and by combat movement (advancing round corners when occluded).
    const float* aim=hold && hold->aimSet ? hold->aim : t.aim;
    if((frame-s.losFrame>=kLosFrames || s.losObject!=t.object) && in.rays<kRays) {
        RayQ& q=in.ray[in.rays];
        q.target=t.object;std::memcpy(q.a,eye,12);std::memcpy(q.b,aim,12);
        q.dist=MapRay(eye,aim,q.hit);
        ++in.rays;
    }
    // ShotOk with the held weapon at the point HoldFire aims it at, unless HoldFire holds it.
    if(armed && (!hold || hold->hold<=0) && a.arm[w0].ready) {
        const float dist=npc::Dist(eye,aim);
        const float dir[3]={aim[0]-eye[0],aim[1]-eye[1],aim[2]-eye[2]};
        const float cone=std::atan(kHitRadius/(dist>1.0f ? dist : 1.0f));
        // ShotOk's aim test: the look (kViewPitch / kViewYaw, the game's, eased by its step: Drive writes the aim, not
        // the look) is the same at Drive; the margin is the angle a kept answer's drift (kNear) makes at the target.
        const bool onIt=npc::AimError(At<float>(in.h,kViewPitch),At<float>(in.h,kViewYaw),dir)<=
                        (cone>kFireConeMin ? cone : kFireConeMin)+std::atan(kNear/(dist>1.0f ? dist : 1.0f));
        if(onIt && dist<=a.arm[w0].reach && dist>=npc::MinRange(a.arm[w0]))
            AddClear(in,t.object,eye,aim,a.arm[w0].blast);
    }
    VetoAsks(in,t,eye,a,in.hands&~1u);   // Veto from hand 1, at the target itself
    in.done=true;   // last: a fault before it leaves every ask to the game thread
}
// The frame's fork (the first soldier's Think after the world is gathered, game thread): every soldier Drive saw
// lately (kStaleMs) and still the same object gets its Decide; the rest ask at their Think.
void Fork(ULONGLONG frame,ULONGLONG ms) noexcept {
    forkFrame=frame;applying=nullptr;
    intents.clear();forkSlots.clear();
    if(!Cfg().npcParallelThink)return;
    const LONGLONG t0=Cfg().perfProbe ? Ticks() : 0;
    const std::size_t n=guesses.size()<soldiers.size() ? guesses.size() : soldiers.size();
    for(std::size_t i=0;i<n;++i) {
        Guess& g=guesses[i];
        const Soldier& s=soldiers[i];
        if(!g.set || g.ref.obj!=s.ref.obj || g.ref.ctrl!=s.ref.ctrl || ms-s.seen>kStaleMs)continue;
        const auto h=static_cast<const unsigned char*>(s.ref.obj);
        if(!stepobj::Reads(h,kPosition+12) || !s.ref.Is(h))continue;
        float anchor[3]{};
        const bool pick=g.pick && AnchorNow(g,anchor);
        g.intentFrame=frame;g.intentAt=static_cast<int>(forkSlots.size());
        forkSlots.push_back(static_cast<int>(i));
        intents.emplace_back();
        Intent& in=intents.back();
        in.h=h;in.ref=s.ref;in.frame=frame;
        if(pick)std::memcpy(in.pick.anchor,anchor,12);
        in.wantPick=pick;   // an anchor not readable now: the pick made at its Think
        // The hands Veto will test: those it found pulled last time or pulled now (the stock AI pulls them in its Think).
        in.hands=static_cast<unsigned char>(g.hands|(h[kTrigger] ? 1u : 0u)|(h[kTrigger+1] ? 2u : 0u));
        const Enemy* stock=StockTarget(h);
        in.stockRow=stock ? static_cast<int>(stock-world.enemy.data()) : -1;
        if(s.routeAsked && s.routeFrame+1==frame) {
            if(s.routeToObj.obj && stepobj::ControlOf(s.routeToObj.obj)==s.routeToObj.ctrl) {
                std::memcpy(in.routeGoal,Pos(static_cast<const unsigned char*>(s.routeToObj.obj)),12);
                in.wantRouteGoal=true;
            } else if(s.routeToStable) {
                std::memcpy(in.routeGoal,s.routeTo,12);
                in.wantRouteGoal=true;
            }
        }
    }
    if(intents.empty()){if(t0)stats.decide+=Ticks()-t0;return;}
    primeTargets.clear();
    for(int i=0;i<world.enemies;++i)primeTargets.push_back(world.enemy[static_cast<std::size_t>(i)].object);
    WastedFirePrime(primeTargets.data(),static_cast<int>(primeTargets.size()));
    const std::uint64_t version=WastedFireVersion();
    for(auto& in:intents)in.version=version;
    ForkCtx ctx{frame};
    workers::Fault fault;
    workers::Run(&Decide,&ctx,static_cast<int>(intents.size()),&fault);
    ++stats.frames;stats.decided+=static_cast<unsigned>(intents.size());
    if(fault.count) {
        stats.faults+=static_cast<unsigned>(fault.count);
        if(!faultLogAt || ms-faultLogAt>=10000) {
            faultLogAt=ms;
            Log("NPCMT fault %08lX at %p in soldier %p's Decide (%d this frame%s): its asks made on the game thread",
                fault.code,fault.address,fault.index>=0 ? intents[static_cast<std::size_t>(fault.index)].h : nullptr,
                fault.count,fault.dumped ? ", minidump written" : "");
        }
    }
    if(t0)stats.decide+=Ticks()-t0;
}
// The soldier's intent for its Drive now (game thread, its Think), or none.
void Begin(const unsigned char* h) noexcept {
    applying=nullptr;used=0;vetoed=0;remembered=-1;
    if(intents.empty())return;
    const int i=soldierIndex.Find(h);
    const Guess* g=i>=0 && static_cast<std::size_t>(i)<guesses.size() ? &guesses[static_cast<std::size_t>(i)] : nullptr;
    if(!g || g->intentFrame!=forkFrame || forkFrame!=GameFrame() || g->intentAt<0 ||
       static_cast<std::size_t>(g->intentAt)>=intents.size()){++stats.noIntent;return;}
    const Intent& in=intents[static_cast<std::size_t>(g->intentAt)];
    if(!in.done || in.h!=h || in.frame!=forkFrame || !in.ref.Is(h)){++stats.noIntent;return;}
    applying=&in;++stats.applied;
}
// After its Drive (game thread): the hands Veto found pulled kept for the next fork, the kept answers it did not use
// counted (the Decide's work for nothing).
void End() noexcept {
    if(remembered>=0 && static_cast<std::size_t>(remembered)<guesses.size())guesses[static_cast<std::size_t>(remembered)].hands=vetoed;
    if(const Intent* in=applying) {
        if(in->wantPick && in->pickOk && !(used&kUsedPick))++stats.unused[kAskPick];
        for(int k=0;k<in->holds;++k)if(!(used&(kUsedHold<<k)))++stats.unused[kAskHold];
        for(int k=0;k<in->closes;++k)if(!(used&(kUsedClose<<k)))++stats.unused[kAskClose];
        for(int k=0;k<in->rays;++k)if(!(used&(kUsedRay<<k)))++stats.unused[kAskRay];
        for(int k=0;k<in->clears;++k)if(!(used&(kUsedClear<<k)))++stats.unused[kAskClear];
        for(int k=0;k<in->floors;++k)if(!(used&(kUsedFloor<<k)))++stats.unused[kAskFloor];
    }
    applying=nullptr;remembered=-1;
}
}  // namespace mt

Plan Drive(Soldier& s,unsigned char* h,const SoldierClass& c,const Arms& a,const unsigned char* root,const float* eye,
           const float* pos,Squad* q,ULONGLONG ms) noexcept {
    Plan p{"stock",false,a.held[0]};
    // Its anchor: the player it follows (the one who recruited it, whichever machine's), its NPC leader, the spot it
    // was free at; a map order's point over them.
    const Served served=ServedBy(s.control,root,h);
    Orders o=OrdersOf(q,s.control==npc::Control::recruited && served.at ? served.at :
                         s.control==npc::Control::squad && root ? Pos(root) : s.home);
    // On the way under a move / attack-move it looks for targets round itself (its leash), not round the point ahead.
    // A move pushes on or stops to fight by its squad's own judgement (MoveJudged); an attack-move always fights first.
    const mapcmd::Pursuit pursuit=mapcmd::PursuitOf(q ? Exec(*q).order : Order::none,q ? MoveJudged(*q,ms) : true);
    if(pursuit.forced || pursuit.fightFirst){o.anchor=pos;o.leash=Cfg().npcLeash;o.hold=false;}
    // Nothing leaves it (it aims as ever): its squad under HOLD FIRE (mapcmd.h UnitHoldsFire: till it is hurt).
    const bool silent=q && UnitHoldsFire(q->top.obj);
    const float* anchor=o.anchor;
    const float engage=npc::EngageRange(a.arm,a.n,Cfg().npcEngageShare);
    Pick t=engage>0.0f ? PickTarget(s,h,eye,anchor,o.leash+engage,LongestReach(a)) : Pick{nullptr,0.0f};
    mt::Remember(s,h,anchor,o.leash+engage,LongestReach(a),engage>0.0f,a);   // the next frame's Decide asks the same
    // The mark first (§6.3): always for a squad told to focus on it, else when within its reach plus its leash.
    const Enemy* commandTarget=nullptr;
    if(q && q->cmd.order==Order::focus && npcmark::Alive(q->commandFocus)) {
        if(const int i=EnemyRow(q->commandFocus);i>=0)commandTarget=&world.enemy[static_cast<std::size_t>(i)];
    }
    // A mark its fire is wasted on waits (the shut ship's hatch opens, it moves under it): the others fought meanwhile.
    const Enemy* const marked=commandTarget ? commandTarget : NearestMark(eye);
    bool markTaken=false;
    if(const Enemy* m=marked && !WastedFireQ(h,marked->object) ? marked : nullptr) {
        float reach=0.0f;
        for(int i=0;i<a.n;++i)if(a.arm[i].reach>reach)reach=a.arm[i].reach;
        const bool focus=commandTarget!=nullptr;
        if(focus || npc::MarkInReach(eye,m->aim,reach,o.leash)){t=Pick{m,npc::Dist(eye,m->aim)};markTaken=true;}
    }
    // A vehicle's call for help (tactical.h: a close enemy its guns cannot be laid on) is the pick's own (PullAtCover: a
    // help call pulls kHelpPull m while the side's fire does not cover it twice over), not every soldier's in reach: the
    // calls' share goes first and the rest fight on (the side's fire board, tactical_team.h).
    s.target=t.e ? ObjRef::Of(t.e->object) : ObjRef{};
    tactical::StakeFire(h,h,t.e ? t.e->object : nullptr,ms);
    const unsigned mask=At<std::uint32_t>(h,kControlMask);
    float targetAim[3]{};
    if(t.e)std::memcpy(targetAim,t.e->aim,12);
    if(a.held[0]<0) {
        // The held weapon not known (§3.5's M claim does not hold for this soldier): its look and trigger stay the stock
        // AI's, vetoed against friends (an unknown hand with its largest blast); the plugin only moves it.
        Veto(h,StockTarget(h),eye,a);
        p.fire=h[kTrigger]!=0;
    } else if(t.e) {
        p.arm=ChooseArm(s,h,a,t.e,eye,pos);
        // Aimed at the lock point whose predicted hit the target would take (its weak spot: HoldFire), held while it
        // would take none (its window shut or due to open: aimed at all the same, ready).
        Enemy at=*t.e;
        const bool armed=p.arm>=0 && p.arm<a.n;
        const bool hold=HoldFireQ(h,t.e->object,eye,armed ? a.speed[p.arm] : 0.0f,armed ? a.gravity[p.arm] : 0.0f,at.aim);
        std::memcpy(targetAim,at.aim,12);
        const float dir[3]={at.aim[0]-eye[0],at.aim[1]-eye[1],at.aim[2]-eye[2]};
        if(mask&kMaskLook)Look(h,dir);
        p.fire=!hold && ShotOk(s,h,a,p.arm,at,eye) && (mask&kMaskTrigger);
        h[kTrigger]=p.fire ? 1 : 0;
        // ShotOk already checked the primary weapon at its predicted impact. The stock offhand can still be firing
        // directly at the target's current position and needs its own check.
        Veto(h,t.e,eye,a,1);
    } else {
        s.spotSet=false;s.spotAdvance=false;s.spotTarget=nullptr;
        h[kTrigger]=0;
        Veto(h,StockTarget(h),eye,a);
    }
    if(a.held[0]>=0 && !silent){Backpack(s,h,t.e,eye,mask,ms);p.fire=p.fire && h[kTrigger]!=0;}
    if(silent){for(int k=0;k<kHands;++k)h[kTrigger+k]=0;p.fire=false;}
    const bool holds=pursuit.fightFirst && AttackMoveSee(*q,t.e!=nullptr,p.fire,ms);
    if(!(mask&kMaskMove))return p;
    // Its moves, the first that applies: the player's move order before anything of its own; an attack-move's while its
    // squad meets no enemy (mapcmd_logic.h Pursues). A member with nothing of its own to shoot while the squad holds
    // stands with it (it would walk on alone to the point under the formation's move).
    if(mapcmd::Pursues(pursuit,holds) && Pursue(s,h,pos,q,root,ms,&p.move))return p;
    if(holds && !t.e){MoveTo(h,pos,pos,1e9f,ms);p.move="attack-move stand";return p;}
    if(Huddle(h,pos,ms,&p.move))return p;
    if(Evade(s,h,c,pos,ms,&p.move))return p;
    if(s.boardV && Board(s,h,pos,ms)){p.move="to its seat";return p;}
    if(FallBack(s,h,pos,served,ms)){p.move="fall back";return p;}
    float out[3];
    if(world.lane && npc::LaneEscape(world.laneOf,pos,out)){Move(h,out,1.0f);p.move="out of the lane";return p;}
    if(s.pickUnit && s.pickFrame==GameFrame() && PickUp(s,h,pos,ms)){p.move="to a box";return p;}
    if(!t.e && q && q->routeActive) {
        // The route is only the leader's quiet movement. Never apply guard-radius/formation offsets
        // to its short waypoint, or rewrite followers' native leader links and follow inputs.
        if(q->top.Is(h)){MoveTo(h,pos,q->routePoint,q->routeArrival,ms);p.move="support route";}
        else p.move="support follow";
        return p;
    }
    if(!t.e && FormationMove(s,h,pos,q,root,ms,&p.move))return p;
    if(t.e) {
        const bool hasLos=TargetLos(s,h,eye,t.e->object,targetAim);
        const int activeArm=p.arm>=0 && p.arm<a.n ? p.arm : (a.held[0]>=0 && a.held[0]<a.n ? a.held[0] : -1);
        const float armReach=activeArm>=0 ? a.arm[activeArm].reach : LongestReach(a);
        const float armMin=activeArm>=0 ? npc::MinRange(a.arm[activeArm]) : 0.0f;
        Spot(s,t.e->object,eye,pos,targetAim,anchor,served.at,engage,armReach,armMin,o.leash,hasLos,ms);
        MoveTo(h,pos,s.spot,s.spotStop,ms);
        p.move=s.spotAdvance ? "advance for los" : "combat spot";
    } else if(o.hold) {   // within its post's radius it stands (the stock follow of a recruited squad would pull it away)
        MoveTo(h,pos,anchor,npc::Horiz(pos,anchor)>o.leash ? o.leash*0.5f : 1e9f,ms);
        p.move="at its post";
    }
    return p;
}

// A soldier held in EDF6's climb over a ledge (the soldier classes' slot 72, 0x5790A0: the only writer of action limits
// 0x62D, 0x5791DA). The state leaves only when the climb clip it played on the main player is done (0x5798DF), so a CAS
// without the climb states (their indices at +0x1530..+0x153C resolved -1 at 0x5784D4..0x578543, the play refused) never
// lets it go: the soldier stands frozen, its moves and fire ignored (2026-10-19: 「NPC有的会立正」; tools/make_edf41_objects.py
// drop_climb keeps 4.1's soldiers, whose CAS has none, from climbing at all). Logged once a stretch, after kClimbStuckMs:
// a real climb takes about a second. Diagnostic only: nothing of the soldier is changed.
constexpr std::uint32_t kClimbLimits=0x62D;
constexpr std::size_t kClimbStates=0x1530;   // 4 x int: common_elude_large_up, middle_over, middle_up, small_up
constexpr ULONGLONG kClimbStuckMs=4000;
constexpr std::size_t kClimbPlayer=0xB90,kClimbTrack=0x1420;   // the main CAS player and the track the state waits on
void StuckClimb(Soldier& s,const unsigned char* h,int cls,ULONGLONG ms) noexcept {
    if(At<std::uint32_t>(h,kActionLimits)!=kClimbLimits){s.climbSince=0;s.climbSaid=false;return;}
    if(!s.climbSince){s.climbSince=ms;return;}
    if(s.climbSaid || ms-s.climbSince<kClimbStuckMs)return;
    s.climbSaid=true;
    const float* pos=Pos(h);
    // What the state waits on (0x5798D2..0x5798E6: 0x116BBE0(human+0xB90, track [human+0x1420])): that track's record
    // (player +0x60 + track*0x160) state +0x104 (-1: done at once), end +0xF0 (below 0: a loop, never done), done once
    // +0x100 + +0xE8 reaches it (0x116BC0C). A soldier whose CAS has every climb
    // state (EDF6's own, the 2026-10-19 town screenshot's) and still hangs shows here what holds the track instead.
    std::int32_t track=-1,state=-2;float end=0,start=0,now=0;
    __try {
        const unsigned char* cas=h+kClimbPlayer;
        track=At<std::int32_t>(h,kClimbTrack);
        const unsigned char* records=At<const unsigned char*>(cas,0x60);
        if(track>=0 && track<16 && records && Readable(records+static_cast<std::size_t>(track)*0x160,0x110)) {
            const unsigned char* r=records+static_cast<std::size_t>(track)*0x160;
            state=At<std::int32_t>(r,0x104);end=At<float>(r,0xF0);start=At<float>(r,0xE8);now=At<float>(r,0x100);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){state=-2;}
    Log("NPCAI %s %p: held in the climb state %.0f s at (%.0f,%.0f,%.0f); its CAS's climb states %d %d %d %d (-1: none, "
        "the climb never ends); main track %d plays state %d, +0x100 %.2f +0xE8 %.2f end %.2f (below 0: a loop, the "
        "climb never ends)",kSoldiers[cls].name,h,static_cast<double>(ms-s.climbSince)/1000.0,pos[0],pos[1],pos[2],
        At<std::int32_t>(h,kClimbStates),At<std::int32_t>(h,kClimbStates+4),At<std::int32_t>(h,kClimbStates+8),
        At<std::int32_t>(h,kClimbStates+12),track,state,static_cast<double>(now),static_cast<double>(start),static_cast<double>(end));
}

// h: the Think's own object (live: ThinkHook's `human`), read as PreThink reads it (IsAnyPlayerSelf).
void Think(unsigned char* h,int cls) noexcept {
    if(IsAnyPlayerSelf(h) || h[kDead] || !IsOnlineAuthority(h))return;   // only the NPCs whose AI this machine runs (online_authority.h)
    const std::int32_t team=At<std::int32_t>(h,kTeam);
    if(team!=0 && team!=kTeamFriend) {
        // An explicitly assigned mission crew may follow its vehicle's scripted faction change.
        // Only complete that already-authorized boarding; do not take over ordinary enemy AI.
        if(Soldier* s=FindSoldier(h); s && s->boardV)Board(*s,h,Pos(h),GameMs());
        return;
    }
    const ULONGLONG ms=GameMs();
    SeeFrame(h);   // first: the step's frame moved before h is listed in it (listed under the last step, the next Add drops it)
    if(world.frame!=GameFrame()) {   // 0 and 2 have the same enemies (TeamManager's table, docs/re/swarm-team-re.md)
        const LONGLONG g0=Cfg().perfProbe ? mt::Ticks() : 0;
        Gather(team);
        if(g0)mt::stats.gather+=mt::Ticks()-g0;
    }
    // The frame's parallel Decide, once, over the world just gathered (by this Think, PreThink or a vehicle's AI).
    if(mt::forkFrame!=GameFrame())mt::Fork(GameFrame(),ms);
    const unsigned char* root=RootLeader(h);
    const npc::Control control=ControlOf(h,root);
    // Counted in its squad whether it walks or rides (a squad in a vehicle is listed and takes dismount, §7).
    Squad* const q=SeeSquad(TopNpc(h),h,cls,control,ms);
    if(!HumanOnFoot(h)) {   // riding: its vehicle's (a gunner seat: NpcGunnersInput); a board order done
        if(Soldier* r=Entry(h,ms)){r->seen=ms;r->boardV=ObjRef{};}
        return;
    }
    if(!(h[kListFlags]&kInAiList)) {
        if(ms-listLoggedAt>10000){listLoggedAt=ms;Log("NPCAI soldier %p: not in the AI list (+0x1A bit 3): its block is cleared before use, left stock",h);}
        return;
    }
    Soldier* const s=Entry(h,ms);
    if(!s)return;
    s->seen=ms;
    StuckClimb(*s,h,cls,ms);
    const float* pos=Pos(h);
    const float eye[3]={pos[0],pos[1]+kEye,pos[2]};
    if(!s->controlSet || control!=s->control) {
        if(s->controlSet && Cfg().debug)Log("NPCAI soldier %p: %s -> %s",h,ControlName(s->control),ControlName(control));
        s->control=control;s->controlSet=true;
        std::memcpy(s->home,pos,12);s->homeSet=true;s->spotSet=false;
    }
    if(npc::Scripted(control))s->boardV={}; // the stock Think can itself change the lead
    if(s->boardV && Board(*s,h,pos,ms))return; // boarding does not depend on readable hand weapons
    const Arms a=ArmsOf(h,s->arms);
    if(a.n==0) {   // its weapons cannot be read: nothing to fight with that the plugin knows of, so all of it stays stock
        if(Cfg().debug && !s->unarmedSaid && ms-s->loggedAt>kLogMs) {
            s->loggedAt=ms;s->unarmedSaid=true;
            Log("NPCAI %s %p: weapons unreadable, left stock",kSoldiers[cls].name,h);
        } else if(Cfg().verbose && ms-s->loggedAt>kLogMs) {
            s->loggedAt=ms;
            Log("NPCAI %s %p %s pos=(%.0f,%.0f,%.0f) arms=0 move=stock",kSoldiers[cls].name,h,ControlName(control),pos[0],pos[1],pos[2]);
        }
        return;
    }
    s->unarmedSaid=false;
    // A member hurt: its squad under HOLD FIRE returns fire (mapcmd.h UnitStruck; the table asks only the top's own health).
    const float hpNow=At<float>(h,kHumanHp);
    if(q && mapcmd::Hurt(s->hpSeen,hpNow)){UnitStruck(q->top.obj);q->hurtAt=ms;}   // ...and a move pushes on (MoveJudged)
    s->hpSeen=hpNow;
    if(!npc::Scripted(control))mt::Begin(h);
    const Plan p=npc::Scripted(control) ? Scripted(*s,h,a,eye,pos) : Drive(*s,h,kSoldiers[cls],a,root,eye,pos,q,ms);
    if(!npc::Scripted(control))mt::End();
    mt::applying=nullptr;
    if(!npc::Scripted(control))   // a script's unit keeps its stock moves
        Mobility(*s,h,kSoldiers[cls],pos,p,ms,q && ms<q->sprintUntil);
    if(Cfg().verbose && ms-s->loggedAt>kLogMs) {   // every soldier every 2 s: the bulk of a Debug=1 log, so Debug=2
        s->loggedAt=ms;
        Log("NPCAI %s %p %s pos=(%.0f,%.0f,%.0f) arms=%d held=%d arm=%d reach=%.0f target=%p move=%s fire=%d",kSoldiers[cls].name,h,
            ControlName(control),pos[0],pos[1],pos[2],a.n,a.held[0],p.arm,p.arm>=0 && p.arm<a.n ? a.arm[p.arm].reach : 0.0f,s->target.obj,
            p.move,p.fire);
    }
}

constexpr ULONGLONG kFaultLogMs=10000;
unsigned faults=0;ULONGLONG faultAt=0;
int Fault(const EXCEPTION_POINTERS* e) noexcept {
    ++faults;
    const ULONGLONG now=GetTickCount64();
    if(!faultAt || now-faultAt>=kFaultLogMs) {
        faultAt=now;
        const auto at=static_cast<const unsigned char*>(e->ExceptionRecord->ExceptionAddress);
        Log("FAULT npc ai: %08lX at %p (%u so far; that soldier's frame is left stock)",e->ExceptionRecord->ExceptionCode,at,faults);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// --- The leader's death (§5.3) ---
// The stock (0x596C1B..0x596D91): a follower whose leader is dead (and comes back by no auto-resurrection) unfollows,
// each one alone. Before that code runs for any of them (the first follower's Think of the frame), the plugin picks
// the next leader among the live followers (PickLeader), puts it under the dead one's own leader (the player for a
// recruited squad) and the others under it; a squad down to fewer than NpcSquadMin joins the nearest squad within
// NpcSquadJoinRange with room (JoinSquad). Every change through the stock SetFollow and its replication (vslot 39).
constexpr std::size_t kFollowers=0x550,kListNodeNext=0x0,kListNodeObject=0x10,kFollowerCount=0x558;
constexpr std::uint32_t kAutoResurrect=0x20000;
constexpr unsigned kSetFollow=0x54EC50;
constexpr std::size_t kSlotNetFollow=39;
constexpr unsigned kNetFollow=0x59C3D0;
const unsigned char kSetFollowSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,
                                     0x89,0x7C,0x24,0x20,0x41,0x56,0x48,0x83,0xEC,0x30,0x45,0x0F,0xB6,0xF0,0x48,0x8B,0xFA,0x48,0x8B,0xD9,
                                     0xE8,0xC7,0xF0,0xFF,0xFF};   // ...movzx r14d,r8b; mov rdi,rdx; mov rbx,rcx; call Unfollow 0x54DD40
using SetFollowFn=void(__fastcall*)(void*,void*,bool);
bool followOk=false;
constexpr int kMaxSquad=16;

// Follow `leader` (nullptr: none) the stock way, and tell the other machines (the soldier's vslot 39, 0x59C3D0).
void Follow(unsigned char* h,unsigned char* leader) noexcept {
    reinterpret_cast<SetFollowFn>(image+kSetFollow)(h,leader,false);
    const auto vt=At<void* const*>(h,0);
    if(vt[kSlotNetFollow]==image+kNetFollow)reinterpret_cast<SetFollowFn>(vt[kSlotNetFollow])(h,leader,false);
}

// The live NPC soldiers following `leader` (its +0x550 list), at most `most`.
int Followers(const unsigned char* leader,unsigned char** out,int most) noexcept {
    const auto head=At<const unsigned char*>(leader,kFollowers);
    if(!Readable(head,0x18))return 0;
    int n=0,guard=0;
    for(auto node=At<const unsigned char*>(head,kListNodeNext);node && node!=head && n<most && guard<64;
        node=At<const unsigned char*>(node,kListNodeNext),++guard) {
        if(!Readable(node,0x18))break;
        const auto o=At<unsigned char*>(node,kListNodeObject);
        if(o && stepobj::Reads(o,kDead+1) && !o[kDead] && IsSoldierClass(o) && !IsAnyPlayer(o))out[n++]=o;
    }
    return n;
}

// The squads a leaderless remnant may join: live, unscripted NPC soldiers leading followers (or recruited by the
// player), but `except`; their places and sizes.
int OtherSquads(const unsigned char* except,bool playersOnly,unsigned char** leaders,float (*at)[3],int* sizes,int most) noexcept {
    int n=0;
    for(int i=0;i<world.friends && n<most;++i) {
        const auto o=static_cast<unsigned char*>(const_cast<void*>(world.frObject[i]));
        if(o==except || !IsSoldierClass(o) || IsAnyPlayer(o) || o[kDead] ||
           npc::Scripted(ControlOf(o,RootLeader(o))))continue;
        if(const Squad* q=FindSquad(o); q && q->dismissed)continue;
        const auto up=At<const unsigned char*>(o,kLeader);
        const auto count=At<std::uint64_t>(o,kFollowerCount);
        if((up && !IsAnyPlayer(up)) || (count==0 && !up))continue;   // a follower, or alone and not recruited
        if(playersOnly && !up)continue;                            // a recruited remnant stays with the player
        leaders[n]=o;std::memcpy(at[n],Pos(o),12);sizes[n]=static_cast<int>(count<64 ? count : 64)+1;++n;
    }
    return n;
}

// The hand-overs Succeed made lately (NpcSquadSuccessor): the dead top's identity and the squad's top after it (its new
// leader, or the squad its remnant joined), so that what the map holds by the top's identity (its selection, its RTS
// groups) goes on with the squad instead of losing it with its leader.
// Every one of the last kHandoverMs (a battle's leaders die faster than any fixed ring holds), oldest first, numbered from
// handoverFirst; the index has the newest of each dead top.
struct Handover { ObjRef old,now; ULONGLONG at; };
constexpr ULONGLONG kHandoverMs=300000;
std::deque<Handover> handovers;
int handoverFirst=0;
edf::PtrIndex handoverIndex;
void AddHandover(const Handover& h) {
    while(!handovers.empty() && h.at-handovers.front().at>kHandoverMs) {
        if(handoverIndex.Find(handovers.front().old.obj)==handoverFirst)handoverIndex.Erase(handovers.front().old.obj);
        handovers.pop_front();++handoverFirst;
    }
    handovers.push_back(h);
    handoverIndex.Set(h.old.obj,handoverFirst+static_cast<int>(handovers.size())-1);
}

void Succeed(unsigned char* dead) noexcept {
    unsigned char* m[kMaxSquad];
    const int n=Followers(dead,m,kMaxSquad);
    if(!n)return;
    // Reparenting any one of these changes the native tree for all of them. Keep the whole transition native if
    // the leader or any affected member is under mission control, even when the Think caller itself is free.
    if(npc::Scripted(ControlOf(dead,RootLeader(dead))))return;
    for(int i=0;i<n;++i)if(npc::Scripted(ControlOf(m[i],RootLeader(m[i]))))return;
    npc::Member members[kMaxSquad];
    for(int i=0;i<n;++i) {
        members[i]=npc::Member{static_cast<std::uint32_t>(i),true,false,At<float>(m[i],kHumanHp),0,{}};
        std::memcpy(members[i].pos,Pos(m[i]),12);
    }
    const int pick=npc::PickLeader(members,n);
    if(pick<0)return;
    unsigned char* const lead=m[pick];
    auto up=At<unsigned char*>(dead,kLeader);
    if(up && (!stepobj::Reads(up,kDead+1) || up[kDead]))up=nullptr;
    // Too few left: join another squad instead (the nearest with room).
    // Every squad of the frame's friends a candidate (not the first 32 of the walk: in a big battle the nearest is further on).
    static std::vector<unsigned char*> others;static std::unique_ptr<float[][3]> at;static std::vector<int> sizes;
    if(others.size()<static_cast<std::size_t>(world.friends)) {
        others.resize(static_cast<std::size_t>(world.friends));sizes.resize(others.size());at.reset(new float[others.size()][3]);
    }
    const Squad* const oldSquad=FindSquad(dead);
    const int k=n<Cfg().npcSquadMin && !(oldSquad && oldSquad->dismissed) ?
                OtherSquads(dead,up && IsAnyPlayer(up),others.data(),at.get(),sizes.data(),world.friends) : 0;
    const int join=k ? npc::JoinSquad(n,Cfg().npcSquadMin,Pos(lead),at.get(),sizes.data(),k,Cfg().npcSquadMax,Cfg().npcSquadJoinRange) : -1;
    unsigned char* const top=join>=0 ? others[join] : lead;
    if(join<0)Follow(lead,up);
    for(int i=0;i<n;++i)if(m[i]!=top)Follow(m[i],top);
    AddHandover(Handover{ObjRef::Of(dead),ObjRef::Of(top),GameMs()});
    TransportSucceed(dead,join>=0 ? nullptr : lead);   // its transport goes with the squad (transport.cpp)
    if(Squad* const old=FindSquad(dead)) {
        if(join>=0){if(old->dismissed){old->dismissed=false;--dismissedCount;}Retop(*old,ObjRef{});}
        else {
            Retop(*old,ObjRef::Of(lead));
            if(old->dismissed) {   // still cooling down: the new leader may not be recruited either until it ends
                const ULONGLONG ms=GameMs();
                cooldowns.Start(SquadKey(lead),ms,cooldowns.Left(SquadKey(dead),ms));
                lead[kAutoFollow]=0;
            }
        }
    }
    if(join>=0)Log("NPCAI squad of dead leader %p: %d left, joined squad %p (%d)",dead,n,top,sizes[join]);
    else Log("NPCAI squad of dead leader %p: %p leads the %d left%s",dead,lead,n,up ? (IsAnyPlayer(up) ? " (still the player's)" : " (under its leader)") : "");
}

// h: the Think's own object (ThinkHook's `human`, live: the game is calling its Think), so whether it is a player is
// read off it (IsAnyPlayerSelf), not asked of Readable first (stress:100, 2026-11-07: IsAnyPlayer here was 2.4% of the
// frame, nearly all the working-set ask of each soldier's page).
void PreThink(unsigned char* h) noexcept {
    if(IsAnyPlayerSelf(h) || h[kDead] || !IsOnlineAuthority(h))return;
    const auto team=At<std::int32_t>(h,kTeam);
    if(team!=0 && team!=kTeamFriend)return;
    // #128: Think() runs AFTER the native Think. By then the first script goal at
    // 0x584F6D may already have been dropped by the previous walk's two-frame claim.
    // Release before that call, also for members following a newly scripted leader.
    if(Soldier* s=FindSoldier(h);s && (s->navmeshWalk.agent || s->boardV || s->navigation.initialized) &&
       npc::Scripted(ControlOf(h,RootLeader(h)))) {
        if(s->navmeshWalk.agent)navmesh::ReleaseGoal(h);
        s->navmeshWalk={};
        s->navigation.initialized=false;
        s->boardV={};
    }
    if(!followOk || !Cfg().npcSquadSuccession)return;
    const auto leader=At<unsigned char*>(h,kLeader);
    if(!leader || !stepobj::Reads(leader,kObjectFlags+4) || !leader[kDead] || IsAnyPlayer(leader))return;
    if(At<std::uint32_t>(leader,kObjectFlags)&kAutoResurrect)return;   // it comes back: the stock keeps following it
    if(!OnlineHostOnly())return;                                       // the host decides squads (§2.2; online_authority.h)
    if(world.frame!=GameFrame())Gather(At<std::int32_t>(h,kTeam));
    Succeed(leader);
}

// --- The stock walk-up recruit, off (VanillaRecruit=0; the user 2026-10-11: "删了原版的率领npc机制，和指挥跟随重复了") ---
// The soldier's Think 0x596B50 joins a player itself: at 0x596BD8 dl = (+0x548 == 0) ? +0x540 : 0, the one gate
// (0x596E5F test dl,dl; je 0x59717D) of the branch that walks the team (visitor 0x598D10, a player within
// [0x1765A44] = 10 m), then SetFollow(self, player) at 0x596FF7 and its replication (vslot 39) at 0x597009. The map's
// FOLLOW / RECRUIT does the same join (Follow), so the stock's is dropped: +0x540 is read as 0 by that one Think and
// put back right after it, so the script's intent (CreateFriendSquad / SetAiAutoFollow) and the plugin's own bookkeeping
// of it (a dismissal, its cooldown, ScriptNpcRecruit) stay as they were; the map reads it (NativeJoinable). Only while
// the plugin's AI is on and SetFollow is as read: else the stock walk-up is the only way in, and it stays.
bool WalkUpOff() noexcept {
    return ok && followOk && Cfg().enabled && Cfg().customNpcAi && !VanillaRecruitInEffect();   // online: the host's (host_settings.h)
}
// Before the stock Think: +0x540 that the walk-up gate would read, cleared (returned, to be put back); 0 when none.
// h: ThinkHook's `human`, the object the game is calling Think on (live): read as PreThink reads it (IsAnyPlayerSelf),
// not asked of Readable (stress:100 2026-11-08: IsAnyPlayer here was 2.4 ms a frame, a working-set call a soldier).
std::uint8_t HideWalkUp(unsigned char* h) noexcept {
    if(!WalkUpOff() || IsAnyPlayerSelf(h) || At<const void*>(h,kLeader))return 0;
    const std::uint8_t was=h[kAutoFollow];
    h[kAutoFollow]=0;
    return was;
}
// A squad the stock would let a player walk up to and join: no leader, +0x540 set. A script's squad so (a mission
// waiting for the player to take it) is recruited from the map instead while the walk-up is off.
bool NativeJoinable(const unsigned char* top) noexcept {
    return WalkUpOff() && top && stepobj::Reads(top,kLeader+8) && !At<const void*>(top,kLeader) && top[kAutoFollow];
}
// A script's squad the map takes FOLLOW / RECRUIT for alone (mapcmd.h CommandUnit::joinOnly): not locked on the map.
bool JoinOnly(npc::Control control,const void* top) noexcept {
    return npc::Scripted(control) && NativeJoinable(static_cast<const unsigned char*>(top));
}

// --- The stock's join mark and free-squad cover (the user 2026-10-19: "同时删除npc顶上的未招募红标（因为已经改成m里面
// 招募了）和删除玩家招募npc以后npc的减伤消失问题"; docs/notes/npc-ai-design.md §5.2) ---
// The join mark: the HUD object built at 0xF5200 (vtable 0x1768BC8, its texture "合流マーク.dds") is handed every soldier;
// its slot 1 (0xF7280) keeps the head (+0x90, y + 2.25 m) of each one with +0x540 set and no leader (+0x548) and draws
// the mark there. It is the stock walk-up's invitation, so it goes with it: while WalkUpOff the slot draws nothing
// (the map's RECRUIT is the way in); with VanillaRecruit=1 or the AI off it is the stock's.
// The cover: the soldier's update (vslot 5, 0x59ABB0) walks +0x548 from the soldier to the end of the chain
// (0x59B4B4..0x59B4CD) and, when that one has +0x540 set and is on the AI list (+0x1A bit 3), gives the soldier the
// stock's cover of a free squad: +0x478 = 3 (0x59B4DE; every observer's sight +0x470 is divided by it, 0x54A343: it is
// seen at a third of the range) and, while its budget +0x1D40 lasts (1800 frames at spawn 0x596ADD, at most 600 after
// a leader change 0x596D91 / 0x59D42D, spent only while covered), damage taken x0.01 (+0x384, 0x59B51A) and its guns'
// damage factor x0.1 (+0x788, 0x59B502); else +0x478 = 1 (0x59B524). A recruited squad's chain ends at the player,
// whose +0x540 is 0: the cover ended the moment the squad joined, by the stock walk-up or by the map alike. With the
// plugin's AI on the walk is CoverRoot's, by NpcFreeSquadCover: 0 (the default; the user 2026-10-19: "暂时取消这个掩护
// 设定吧") hands the read kNoCover, a soldier with no +0x540, so no squad has the cover at all (recruited or free, led
// from the start, a support soldier); 1 stops the walk below a player, so a squad's cover is its top NPC's, before and
// after it is recruited (a squad under no player ends where the stock's does). Each machine computes it from its own
// objects, as the stock does (the leader is replicated by vslot 39; +0x540 is not, §2.3).
constexpr unsigned kJoinMarkSlot=0x1768BD0,kJoinMarkVisit=0xF7280;
const unsigned char kJoinMarkSig[]={0x48,0x83,0xEC,0x38,0x80,0xBA,0x40,0x05,0x00,0x00,0x00,0x74,0x72,0x48,0x83,0xBA,
                                    0x48,0x05,0x00,0x00,0x00,0x75,0x68};   // sub rsp,38h; cmp [rdx+540h],0; je; cmp [rdx+548h],0; jne
constexpr unsigned kCoverWalk=0x59B4B4;
// mov rax,rbx; nop; @: lea rcx,[rax]; mov rax,[rax+548h]; test rax,rax; jne @ -- then cmp [rcx+540h],r15b (0x59B4CF)
const unsigned char kCoverWalkSig[]={0x48,0x8B,0xC3,0x66,0x0F,0x1F,0x84,0x00,0x00,0x00,0x00,0x00,0x48,0x8D,0x08,0x48,
                                     0x8B,0x80,0x48,0x05,0x00,0x00,0x48,0x85,0xC0,0x75,0xF1};
const unsigned char kCoverReadSig[]={0x44,0x38,0xB9,0x40,0x05,0x00,0x00,0x74,0x4C,0xF6,0x41,0x1A,0x08,0x74,0x46,
                                     0xC7,0x83,0x78,0x04,0x00,0x00,0x00,0x00,0x40,0x40};   // ... mov [rbx+478h],3.0
using JoinMarkFn=void(__fastcall*)(void*,const unsigned char*);
JoinMarkFn nextJoinMark=nullptr;
bool coverOk=false;
// What the cover's read sees with NpcFreeSquadCover=0: +0x540 0 (0x59B4CF -> 0x59B524, +0x478 = 1, no budget spent).
alignas(16) const unsigned char kNoCover[kAutoFollow+0x10]{};
// A mission AI vehicle's own crew (测试站 #41): no mark over it while it sits in that vehicle, whatever VanillaRecruit
// (its driver is a squad top with +0x540 set: the stock would draw the mark at its head, over the vehicle). Off the
// vehicle it is any soldier's again: the judge reads the soldier's +0x1548 each frame, nothing to give back. Asked only
// of the few the stock would mark (its own gate first: +0x540 set, no +0x548 leader), so the walk of every soldier
// pays no Readable (the 2026-11-08 stress lesson, HideWalkUp above).
bool AboardMissionVehicle(const unsigned char* h) noexcept {
    if(!h[kAutoFollow] || At<const void*>(h,kLeader) || !stepobj::Reads(h,kHumanRiding+8))return false;
    const auto* v=At<const unsigned char*>(h,kHumanRiding);
    return v && MissionCrewAboard(v,h);
}
void __fastcall JoinMarkHook(void* marks,const unsigned char* human) noexcept {
    if(WalkUpOff() || AboardMissionVehicle(human))return;
    nextJoinMark(marks,human);
}
// The one whose +0x540 / +0x1A the stock's cover reads for `h` (rcx at 0x59B4CF): up +0x548 to the end of the chain;
// with the plugin's AI on, kNoCover (NpcFreeSquadCover=0) or the walk stopping below a player (its squad's top NPC).
const unsigned char* __fastcall CoverRoot(const unsigned char* h) noexcept {
    __try {
        const bool own=ok && Cfg().enabled && Cfg().customNpcAi;
        if(own && !NpcFreeSquadCoverInEffect())return kNoCover;   // online: the host's (host_settings.h)
        const bool belowPlayer=own;
        const unsigned char* top=h;
        for(int i=0;i<kMaxRoot*4;++i) {
            const auto up=At<const unsigned char*>(top,kLeader);
            if(!up || !stepobj::Reads(up,kLeader+8) || (belowPlayer && IsAnyPlayer(up)))return top;
            top=up;
        }
        return top;
    } __except(EXCEPTION_EXECUTE_HANDLER){return h;}
}
// Both once, from InstallNpcAi. The walk's 27 bytes become: mov rcx,rbx; call CoverRoot (a near thunk); mov rcx,rax;
// 16 bytes of nop. Every register the rest of 0x59ABB0 reads after them is non-volatile or written first (rax, rdx,
// xmm1 at 0x59B4E8 / 0x59B53E / 0x59B4FA or 0x59B52E), and rsp is 16-aligned there (seven pushes, sub rsp,260h).
void InstallFreeSquadCover() noexcept {
    __try {
        auto slot=reinterpret_cast<void**>(image+kJoinMarkSlot);
        void* const current=Readable(slot,8) ? *slot : nullptr;
        if(current==image+kJoinMarkVisit && Matches(kJoinMarkVisit,kJoinMarkSig,sizeof(kJoinMarkSig))) {
            nextJoinMark=reinterpret_cast<JoinMarkFn>(current);
            if(!PatchVtableSlot(slot,current,reinterpret_cast<void*>(&JoinMarkHook)))nextJoinMark=nullptr;
        }
        Log("NPCAI join mark (合流マーク) %s",nextJoinMark ? "hooked: hidden while the map recruits" : "not as read: stays stock");
        if(Matches(kCoverWalk,kCoverWalkSig,sizeof(kCoverWalkSig)) &&
           Matches(kCoverWalk+sizeof(kCoverWalkSig),kCoverReadSig,sizeof(kCoverReadSig))) {
            unsigned char* const at=image+kCoverWalk;
            void* const thunk=AllocateNearThunk(at,reinterpret_cast<void*>(&CoverRoot));
            const auto rel=thunk ? static_cast<unsigned char*>(thunk)-(at+8) : 0;
            if(thunk && rel>-0x7FFFFFF0 && rel<0x7FFFFFF0) {
                unsigned char code[sizeof(kCoverWalkSig)]={0x48,0x8B,0xCB,0xE8,0,0,0,0,0x48,0x8B,0xC8,
                    0x0F,0x1F,0x84,0x00,0x00,0x00,0x00,0x00,0x0F,0x1F,0x84,0x00,0x00,0x00,0x00,0x00};
                const auto rel32=static_cast<std::int32_t>(rel);
                std::memcpy(code+4,&rel32,4);
                coverOk=edf::PatchCode(at,kCoverWalkSig,code,sizeof(code));
            }
            if(thunk && !coverOk)VirtualFree(thunk,0,MEM_RELEASE);
        }
        Log("NPCAI free-squad cover %s",coverOk ? "patched (NpcFreeSquadCover: 0 none, 1 kept on recruiting)" : "not as read: stays stock");
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

// The plugin (or its AI) turned off while a dismissed squad cools down: its +0x540 back as it was (stock again).
void GiveBackDismissed(unsigned char* h) noexcept {
    for(auto& q:squads)
        if(q.dismissed && q.top.Is(h)){h[kAutoFollow]=q.autoFollow;q.dismissed=false;--dismissedCount;Log("NPCAI squad %p: the AI is off, given back to the stock",h);}
}

// --- The vehicle's AI pass under a real NPC driver (the user 2026-10-10: "驾驶位的npc根本就不开火") ---
// The object manager runs an object's Think (vtable slot 7) only while it is on the AI list (+0x1A bit 3). A vehicle the
// stock RideAi crews, or a script spawns as an AI, is on it: its slot 7 clears every seat block and runs the class's AI
// (CarBase 0x673300 -> the ActionTable -> 0x661440, which aims and fires seat 0 through slot 70; the mechs' 0x643530 ->
// 0x63C1C0). A vehicle a real soldier walked into (a player's call-in, a dropped one) is not (measured: +0x1A 0x17 against
// 0x1F, the AI pass hit 0 times in 3000 for the boarded Titan and Nix): its NPC driver drives (npcpost.cpp writes the
// stick) but never aims or fires. So the driver's own Think, in the same AI phase and with the same frame step, runs its
// vehicle's pass once: the seats are cleared before any player's human writes its own seat later in the frame, as the
// stock pass clears them for a vehicle the stock AI drives. Never for a vehicle on the AI list (it has its own pass).
// The pass runs the class's AI through an action registered by slot 6 (CarBase 0x6731C0: veh+0x2508, the thunk to slot
// 72 0x661440; the mechs' 0x642970: veh+0x1F08, the thunk 0x638310 to slot 55 0x63C1C0), and slot 6 runs only when the
// object joins the AI list (0x118A4B0 setting bit 3). It cannot be run for these: the mechs' reads `ai_attack_setting`,
// which no call-in or Nix SGO has, and throws (bad_variant_access at 0x6434A9: the game ends, measured with a script-
// spawned Nix). So with no action registered the plugin calls that same action itself (edx 1, the "in action" byte
// set around it as the pass sets it), right after the pass, whose own tail (0x660C00 / 0x63BAA0) only follows a route.
constexpr unsigned kCarAiPass=0x673300,kMechAiPass=0x643530,kBargaAiPass=0x60A520;
constexpr unsigned kCarAi=0x661440,kMechAi=0x63C1C0,kProteusAi=0x648F70;
constexpr std::size_t kSlotCarAi=72,kSlotMechAi=55;
constexpr std::size_t kCarAction=0x2508,kCarInAction=0x2590,kMechAction=0x1F08,kMechInAction=0x1F90;
using AiActionFn=void(__fastcall*)(void*,int,const float*,void*);
const unsigned char kCarAiPassSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xF2,
                                    0x48,0x8B,0xD9,0xE8,0xE6,0x6C,0xED,0xFF};   // ...call 0x54A000
const unsigned char kMechAiPassSig[]={0x48,0x89,0x6C,0x24,0x20,0x57,0x48,0x83,0xEC,0x30,0x48,0x89,0x74,0x24,0x50,0x48,0x8B,0xEA,
                                     0x33,0xF6,0x48,0x8B,0xF9,0x40,0x38,0xB1,0x29,0x20,0x00,0x00};
const unsigned char kBargaAiPassSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xF2,
                                      0x48,0x8B,0xD9,0xE8,0xC6,0xFA,0xF3,0xFF,0x33,0xFF};   // ...call 0x54A000; xor edi,edi
constexpr std::size_t kSlotAiPass=7;
using AiPassFn=void(__fastcall*)(void*,const float*);

// The Barga (501_FortressRobo): its pass 0x60A520 clears its own AI block +0x1610..+0x1636 (never a seat) and runs the
// current action of a state machine (veh+0x1648, the "in action" byte +0x16D0) that its slot 6 0x609D70 builds (the
// ActionTable at +0x16E0, the stand-by action 0x6049B0, the punch combos of `ai_attack_setting`, which every Barga SGO
// has: the call-in V605_BARGA_CANNON too). So with no action yet its own slot 6 is run, once. Its slot 4 0x60AEC0 reads
// that block only when 0x62D850(veh, 0) says AI (2: the AI list bit), its seat 0's sticks otherwise: that one call site
// 0x60AF03 is redirected (BargaControlKind) to answer AI for a Barga a real NPC soldier drives.
constexpr unsigned kBargaSix=0x609D70,kControlKind=0x62D850,kBargaKindCall=0x60AF03;
constexpr std::size_t kSlotSix=6,kBargaAction=0x1648;
const unsigned char kBargaSixSig[]={0x48,0x89,0x5C,0x24,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
const unsigned char kBargaKindContext[]={0x33,0xD2,0x48,0x8B,0xCB};   // xor edx,edx; mov rcx,rbx (seat 0, the vehicle)
using SixFn=bool(__fastcall*)(void*);
using ControlKindFn=int(__fastcall*)(const void*,std::uint64_t);
enum class AiPass : std::uint8_t { none, car, mech, barga };
bool bargaKindOk=false;

// The vehicles whose own slot 6 the plugin ran for an NPC driver (the Barga's below, the trucks' in CarAimReady), each
// with what came of it: run at most once per vehicle, and a failure stays a failure. A slot 6 can register the AI action
// (+0x1648 / +0x2508) and then throw (the trucks: 0x6731C0 first, then the aim table; the throws at 0x6267B5 ...), so the
// action alone never says it was built: this record is read before it. Kept per object, never overwritten while the
// object lives (as many vehicles as a mission has): an entry pins its object's weak-pointer control block (npc_mark.h
// Assign), so neither that block's address nor, with it, the {object, block} pair can come back for another object while
// the entry is held; an entry whose object is gone (no strong use left) is dropped and its pin released.
struct SixRun { ObjRef ref; bool built=false; };
std::vector<SixRun> sixRuns;
bool ObjectGone(const ObjRef& r) noexcept {
    return !r.ctrl || (stepobj::ControlOf(r.obj)!=r.ctrl && !Readable(r.ctrl,edf::kCtrlUses+4)) ||
           At<std::int32_t>(r.ctrl,edf::kCtrlUses)<=0;
}
const SixRun* SixRunOf(const unsigned char* v) noexcept {
    const void* const ctrl=At<const void*>(v,kSelfCtrl);
    for(const auto& r:sixRuns)if(r.ref.obj==v && r.ref.ctrl==ctrl)return &r;
    return nullptr;
}
// False (nothing recorded: the slot 6 is then not run) for an object with no control block to pin.
bool CanRecordSixRun(const unsigned char* v) noexcept { return At<const void*>(v,kSelfCtrl)!=nullptr; }
void RecordSixRun(const unsigned char* v,bool built) noexcept {
    for(std::size_t i=0;i<sixRuns.size();) {
        if(!ObjectGone(sixRuns[i].ref)){++i;continue;}
        npcmark::Assign(sixRuns[i].ref,ObjRef{});
        sixRuns[i]=sixRuns.back();sixRuns.pop_back();
    }
    SixRun r;
    npcmark::Assign(r.ref,ObjRef::Of(v));
    r.built=built;
    sixRuns.push_back(r);
}

AiPass AiPassOf(const void* fn) noexcept {
    static int car=0,mech=0,barga=0;
    if(!car)car=Matches(kCarAiPass,kCarAiPassSig,sizeof(kCarAiPassSig)) ? 1 : -1;
    if(!mech)mech=Matches(kMechAiPass,kMechAiPassSig,sizeof(kMechAiPassSig)) ? 1 : -1;
    if(!barga)barga=Matches(kBargaAiPass,kBargaAiPassSig,sizeof(kBargaAiPassSig)) &&
                    Matches(kBargaSix,kBargaSixSig,sizeof(kBargaSixSig)) ? 1 : -1;
    if(car>0 && fn==image+kCarAiPass)return AiPass::car;
    if(mech>0 && fn==image+kMechAiPass)return AiPass::mech;
    if(barga>0 && bargaKindOk && fn==image+kBargaAiPass)return AiPass::barga;
    return AiPass::none;
}

// A Barga driven by a real NPC soldier this machine runs, its state machine built.
bool NpcDrivenBarga(const unsigned char* v) noexcept {
    if(!stepobj::Reads(v,kBargaAction+8) || (v[kListFlags]&kInAiList) || !At<const void*>(v,kBargaAction) || SeatCount(v)==0)return false;
    const auto vt=At<void* const*>(v,0);
    return (edf::InImage(image,vt,(kSlotAiPass+1)*8) || Readable(vt,(kSlotAiPass+1)*8)) && vt[kSlotAiPass]==image+kBargaAiPass &&
        OwnsNpcSeatInput(SeatAt(const_cast<unsigned char*>(v),0));
}
int __fastcall BargaControlKind(const void* v,std::uint64_t seat) noexcept {
    __try { if(seat==0 && NpcDrivenBarga(static_cast<const unsigned char*>(v)))return 2; } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return reinterpret_cast<ControlKindFn>(image+kControlKind)(v,seat);
}
void InstallBargaControlKind() noexcept {
    bool changed=false;
    __try {
        bargaKindOk=Matches(kBargaKindCall-5,kBargaKindContext,sizeof(kBargaKindContext)) &&
            RedirectCall(image+kBargaKindCall,image+kControlKind,reinterpret_cast<void*>(&BargaControlKind),changed) && changed;
    } __except(EXCEPTION_EXECUTE_HANDLER){bargaKindOk=false;}
    Log("NPCAI Barga NPC driver input=%d (slot 4 reads its AI block)",bargaKindOk);
}

bool RunBargaSix(unsigned char* v,void* const* vt) noexcept {
    __try { return reinterpret_cast<SixFn>(vt[kSlotSix])(v) && At<const void*>(v,kBargaAction); }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// The Barga's state machine, built once by its own slot 6 (a vehicle it failed for is not tried again: SixRun).
bool BargaReady(unsigned char* v,void* const* vt) noexcept {
    if(const SixRun* r=SixRunOf(v))return r->built;   // before the action: a failed slot 6 may have left one
    if(At<const void*>(v,kBargaAction))return true;   // its stock slot 6 ran (it was on the AI list)
    if(!CanRecordSixRun(v) || !(edf::InImage(image,vt,(kSlotSix+1)*8) || Readable(vt,(kSlotSix+1)*8)) || vt[kSlotSix]!=image+kBargaSix)return false;
    const bool built=RunBargaSix(v,vt);
    RecordSixRun(v,built);
    Log("NPCAI Barga v=%p: its AI %s for the NPC driver",v,built ? "built (slot 6)" : "could not be built: left driving only");
    return built;
}

// The CarBase classes with a slot 6 of their own: the 60X truck (0x6266B0) and the 607 RoboTruck (0x6234E0) call CarBase's
// 0x6731C0 (the AI action at veh+0x2508), then build their turret aim table from the SGO (`v60X_aim_info` 0x62671C /
// `v607_aim_info` 0x62354C; 0x70 per seat-0 weapon, the 60X's vector at veh+0x2AF0: data +0x2AF8, count +0x2B08), and
// their own slot 70 (0x6256E0 / 0x622530), which the AI action 0x661440 aims through, reads it unchecked once it has a
// target (0x625A17: the null table, faulting every frame: a player's 60X a soldier then drove, testhub #16, 2026-10-17).
// So their slot 6 is run once before the pass, as the stock does when such a vehicle joins the AI list; only when the SGO
// has the key, since a missing one is no table to build. The action is registered before the key is read, so a slot 6
// that then throws (its variant checks 0x6267B5 / 0x626931 / 0x62697E ... -> 0x12DA768; the 607's the same) leaves the
// action and a half-built table: the vehicle is recorded as failed (SixRun, read before the action) and driven, not fired.
// A class with another slot 6 of its own is not known to be safe: driven only.
// The key is looked up as the slot 6 looks it up (0x62670D / 0x62353D: lea r8,[r13+0x100]; r9 = the key; call 0x66F040):
// the object's SGO root, an sgs::ut variant at +0x100 (its alternative at +0x110), through the variant's find visitor
// (table 0x179EBA8, request {name, index}: 0x66F05C..0x66F09D, the one ifc_model.h uses). Alternative 0 is a pointer to
// an SGO handle (0x238F90: 0x52790 on it), 1 finds nothing (0x238DF0), 2 a node reference (0x239060: 0x55A30); a
// valueless root makes 0x66F040 throw (0x283F90 -> 0x283FE2). Not 0x528A0 on +0xA0: that is the alternative 0 lookup on
// one fixed handle, which says nothing of a root of the other alternatives.
constexpr unsigned kCarSix=0x6731C0,kTruckSix=0x6266B0,kRoboTruckSix=0x6234E0,kSgoFind=0x66F040,kSgoFindDispatch=0x66F05C;
constexpr std::size_t kObjectSgoRoot=0x100;   // the object's SGO root (a variant; its alternative at +0x110)
constexpr std::size_t kSixKeySite=0x5D,kSixKeyCall=0x7D;   // in both trucks' slot 6: the key's lookup, its call 0x66F040
const unsigned char kOwnSixSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x10,0x48,0x89,0x70,0x18,0x48,0x89,0x78,0x20,0x55};
const unsigned char kSixKeySiteSig[]={0x4D,0x8D,0x85,0x00,0x01,0x00,0x00,               // lea r8,[r13+0x100]
                                      0xC7,0x44,0x24,0x20,0xFF,0xFF,0xFF,0xFF,0x4C,0x8D,0x0D}; // mov [rsp+20],-1; lea r9,[key]
const unsigned char kSgoFindDispatchSig[]={
    0x49,0x8B,0xF8,0x48,0x8B,0xDA,0x48,0x89,0x54,0x24,0x28,0x41,0x0F,0xB7,0x40,0x10,   // rdi = root; ax = its alternative
    0xBE,0xFF,0xFF,0x00,0x00,0x4C,0x8D,0x35,0x88,0x0F,0x99,0xFF,0x66,0x3B,0xC6,0x75,   // r14 = the image; valueless?
    0x08,0x41,0xB8,0xFF,0xFF,0xFF,0xFF,0xEB,0x1D,0x4C,0x89,0x4C,0x24,0x28,0x4D,0x8B,   // request.name = the key
    0x84,0xC6,0xA8,0xEB,0x79,0x01,0x48,0x8D,0x54,0x24,0x28,0x48,0x8B,0xCF,0x41,0xFF,   // the find visitor of 0x179EBA8
    0xD0,0x44,0x8B,0x44};                                                              // ... index = request +8
constexpr unsigned kSgoFindVisitors[ifcmodel::kVariantAlternatives]={0x238F90,0x238DF0,0x239060};

// Whether the truck slot 6 at `six` reads its key through 0x66F040 on +0x100, and that lookup is the one CarAimKey makes.
bool TruckKeyLookupKnown(const unsigned char* six) noexcept {
    const std::size_t at=static_cast<std::size_t>(six-image);
    if(!Matches(at,kOwnSixSig,sizeof(kOwnSixSig)) || !Matches(at+kSixKeySite,kSixKeySiteSig,sizeof(kSixKeySiteSig)) ||
       !Matches(kSgoFindDispatch,kSgoFindDispatchSig,sizeof(kSgoFindDispatchSig)) || !Readable(six+kSixKeyCall,5) || six[kSixKeyCall]!=0xE8)
        return false;
    std::int32_t rel;std::memcpy(&rel,six+kSixKeyCall+1,4);
    if(six+kSixKeyCall+5+rel!=image+kSgoFind)return false;
    for(unsigned i=0;i<ifcmodel::kVariantAlternatives;++i)
        if(reinterpret_cast<const void*>(ifcmodel::Visitor(image,ifcmodel::kVariantFind,static_cast<std::uint16_t>(i)))!=image+kSgoFindVisitors[i])
            return false;
    return true;
}
enum class AimKey { found, missing, noRoot };
AimKey CarAimKey(const unsigned char* v,const wchar_t* key) noexcept {
    const unsigned char* const root=v+kObjectSgoRoot;
    const std::uint16_t alternative=ifcmodel::AlternativeOf(root);
    if(alternative>=ifcmodel::kVariantAlternatives)return AimKey::noRoot;   // valueless (0xFFFF): 0x66F040 throws
    ifcmodel::Find find{key,-1};
    __try { ifcmodel::Visitor(image,ifcmodel::kVariantFind,alternative)(root,&find); }
    __except(EXCEPTION_EXECUTE_HANDLER){return AimKey::noRoot;}
    return find.index>=0 ? AimKey::found : AimKey::missing;
}
// False when the slot 6 threw; `returned` its own answer (false: 0x6731C0 failed, 0x6266FF / 0x62352F, nothing built).
bool RunCarSix(unsigned char* v,void* const* vt,bool& returned) noexcept {
    __try { returned=reinterpret_cast<SixFn>(vt[kSlotSix])(v); return true; }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool CarAimReady(unsigned char* v,void* const* vt) noexcept {
    if(!(edf::InImage(image,vt,(kSlotSix+1)*8) || Readable(vt,(kSlotSix+1)*8)) || vt[kSlotSix]==image+kCarSix)return true;   // CarBase's own: nothing of its own
    if(const SixRun* r=SixRunOf(v))return r->built;   // before the action: a slot 6 that threw left one
    if(At<const void*>(v,kCarAction))return true;     // its stock slot 6 ran (it was on the AI list)
    if(!CanRecordSixRun(v))return false;
    const wchar_t* key=vt[kSlotSix]==image+kTruckSix ? L"v60X_aim_info" : vt[kSlotSix]==image+kRoboTruckSix ? L"v607_aim_info" : nullptr;
    bool built=false;const char* why="its slot 6 is not one the plugin knows";
    if(key && TruckKeyLookupKnown(static_cast<const unsigned char*>(vt[kSlotSix]))) {
        switch(CarAimKey(v,key)) {
            case AimKey::noRoot: why="its SGO root is not one its slot 6 can read"; break;
            case AimKey::missing: why="its SGO has no aim table"; break;
            case AimKey::found: {
                bool returned=false;
                if(!RunCarSix(v,vt,returned))why="its slot 6 threw (its action may be registered, its aim table not whole)";
                else if(!returned)why="its slot 6 answered false";
                else if(!At<const void*>(v,kCarAction))why="its slot 6 registered no action";
                else built=true;
                break;
            }
        }
    }
    RecordSixRun(v,built);
    if(built)Log("NPCAI car v=%p: its AI and turret aim built (slot 6) for the NPC driver",v);
    else Log("NPCAI car v=%p: %s: left driving only",v,why);
    return built;
}

// --- Per vehicle: what its NPC driver's AI pass and its NPC gunners did (the user 2026-10-31 #3: with several vehicles
// only one NPC crew fights, docs/feedback/feedback-2026-10-31-idle-vehicle-npc.md). One record per vehicle an NPC drives or
// gunners in: the once-a-frame rule of the driver's pass (it was one static {vehicle, frame} for every vehicle), the
// step each driver Think ended at, and each gunner seat's last decision. Debug=1 logs it per vehicle every
// kVehicleAiLogMs, and at once (kVehicleAiChangeMs at most) when a driver's step changes, so a log of several vehicles
// says which one's chain stops, and where.
enum class DriveStep : std::uint8_t { ran, vehicleGone, onAiList, seatInput, noDriver, noPass, notPrepared, sameFrame,
                                      bargaNotBuilt, carNotBuilt, notActive, count };
constexpr const char* kDriveStepNames[]={"ran its AI pass","vehicle gone","on the AI list (its own pass)","seat input not the NPC's",
                                         "seat 0 not an NPC driver","no AI pass of a known kind","AI not prepared (npcpost)",
                                         "already run this frame","Barga AI not built","car aim not built",
                                         "ran its AI pass inactive (0x548D50 refused or not as read: no turn, aim or fire)"};
static_assert(sizeof(kDriveStepNames)/sizeof(kDriveStepNames[0])==static_cast<std::size_t>(DriveStep::count),"a name per step");
enum class GunnerStep : std::uint8_t { none, notAi, noWeapons, noReach, noTarget, holdFire, noShot, trigger };
constexpr const char* kGunnerStepNames[]={"-","not an AI gunner","no weapons","no reach","no target","hold fire","aimed, no trigger",
                                          "trigger"};
constexpr unsigned kVehicleAiSeats=edf::kMaxSeats;
struct NpcVehicleAi {
    ObjRef v,driver;
    ULONGLONG seen=0,loggedAt=0,changedAt=0;
    ULONGLONG thinkAt=0,driverSince=0;   // its driver's last Think; since when the vehicle frame saw an NPC driver
    ULONGLONG passFrame=0;bool passed=false;   // the frame its pass last ran (once a frame, per vehicle)
    bool refusalLogged=false;                  // its activation refused: said once
    DriveStep last=DriveStep::count;SeatInputOwner owner=SeatInputOwner::npc;
    unsigned steps[static_cast<std::size_t>(DriveStep::count)]{};unsigned actions=0;   // since the last log
    GunnerStep gunner[kVehicleAiSeats]{};unsigned gunnerFrames[kVehicleAiSeats]{},gunnerTriggers[kVehicleAiSeats]{};
};
constexpr ULONGLONG kVehicleAiLogMs=5000,kVehicleAiChangeMs=1000,kVehicleAiThinkMs=1000;
// Vehicle passFrame and the driver's last transition belong to that live
// object. Evicting them when another crew spawns repeats the AI pass.
std::unordered_map<const void*,NpcVehicleAi> vehicleAi;
ULONGLONG vehicleSweep=0;
void ResetVehicleAi() noexcept { vehicleAi.clear();vehicleSweep=0; }
NpcVehicleAi* VehicleAiOf(const unsigned char* v,bool make) noexcept {
    const auto frame=GameFrame();
    if(frame-vehicleSweep>=120) {
        vehicleSweep=frame;
        for(auto it=vehicleAi.begin();it!=vehicleAi.end();) {
            if(!objref::Exists(it->second.v))it=vehicleAi.erase(it);
            else ++it;
        }
    }
    auto it=vehicleAi.find(v);
    if(it!=vehicleAi.end() && it->second.v.Is(v))return &it->second;
    if(!make)return nullptr;
    auto& entry=vehicleAi[v];
    entry=NpcVehicleAi{};
    entry.v=ObjRef::Of(v);
    return &entry;
}

std::size_t SeatRounds(const unsigned char* v,char* out,std::size_t size) noexcept {
    std::size_t used=0;out[0]=0;
    for(unsigned k=0;k<SeatCount(v) && k<edf::kMaxSeats;++k) {
        const unsigned char* seat=SeatAt(const_cast<unsigned char*>(v),k);
        const auto n=At<std::uint64_t>(seat,kSeatWeaponCount);
        const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
        for(std::uint64_t i=0;i<n && i<4 && Readable(holders,(i+1)*8);++i) {
            const auto w=Readable(holders[i],kHolderWeapon+8) ? At<const unsigned char*>(holders[i],kHolderWeapon) : nullptr;
            const int left=Readable(w,kWeaponAmmo+4) ? At<std::int32_t>(w,kWeaponAmmo) : -1;
            const int wrote=std::snprintf(out+used,size-used,"%s%u:%d",used ? " " : "",k,left);
            if(wrote<0 || static_cast<std::size_t>(wrote)>=size-used)return used;
            used+=static_cast<std::size_t>(wrote);
        }
    }
    return used;
}

// The vehicle AI's native gates (0x661440, docs/re/ground-ai-re.md): +0x4A0 its activation (0x548D50 sets it: the fire
// branch 0x6616C0 needs it), +0x470 its sight (0x54C242: no activation by sight at 0), +0xE04 / +0xE08 / +0xE09 the
// target / fire switches 0x6616AA..0x6616CD read, +0x518 its target (and that target's +0x4A0, read when +0xE08 is set).
constexpr std::size_t kVehicleTarget=0x518;   // the vehicle AI's target (npcpost.cpp kTarget: the native target ObjRef)
constexpr std::size_t kActiveFlag=0x4A0,kSightRange=0x470,kTargetCheck=0xE04,kTargetActive=0xE08,kFireSwitch=0xE09;
void LogVehicleAi(NpcVehicleAi& r,unsigned char* v,const char* why) noexcept {
    const ULONGLONG ms=GameMs();
    const float elapsed=r.loggedAt ? static_cast<float>(ms-r.loggedAt)/1000.0f : 0.0f;
    r.loggedAt=ms;
    char skips[200]{};std::size_t used=0;
    for(std::size_t i=1;i<static_cast<std::size_t>(DriveStep::count);++i)if(r.steps[i] && i!=static_cast<std::size_t>(DriveStep::notActive)) {
        const int wrote=std::snprintf(skips+used,sizeof(skips)-used,"%s%s %u",used ? ", " : "",kDriveStepNames[i],r.steps[i]);
        if(wrote<0 || static_cast<std::size_t>(wrote)>=sizeof(skips)-used)break;
        used+=static_cast<std::size_t>(wrote);
    }
    char gunners[240]{};used=0;
    for(unsigned i=1;i<kVehicleAiSeats && i<SeatCount(v);++i)if(r.gunner[i]!=GunnerStep::none || r.gunnerFrames[i]) {
        const int wrote=std::snprintf(gunners+used,sizeof(gunners)-used,"%s%u:%s (trigger %u/%u)",used ? " " : "",i,
                                      kGunnerStepNames[static_cast<int>(r.gunner[i])],r.gunnerTriggers[i],r.gunnerFrames[i]);
        if(wrote<0 || static_cast<std::size_t>(wrote)>=sizeof(gunners)-used)break;
        used+=static_cast<std::size_t>(wrote);
    }
    char rounds[160]{};SeatRounds(v,rounds,sizeof(rounds));
    const auto* target=At<const unsigned char*>(v,kVehicleTarget);
    const bool seen=stepobj::Reads(target,kActiveFlag+1);
    const float targetAt=seen && stepobj::Reads(target,kPosition+12) ? npc::Dist(Pos(v),Pos(target)) : -1.0f;
    const auto* driver=static_cast<const unsigned char*>(r.driver.obj);
    Log("NPCAI vehicle v=%p (%s) driver %p: %s%s%s; %.0f s: pass %u, action %u%s%s; active=%d sight=%.0f e04/e08/e09=%d/%d/%d "
        "list=%#x target %p at %.0f m (active %d); gunners [%s]; rounds seat:n [%s]",
        v,why,driver,r.last==DriveStep::count ? "no driver Think" : kDriveStepNames[static_cast<int>(r.last)],
        r.last==DriveStep::seatInput ? ": " : "",r.last==DriveStep::seatInput ? SeatInputOwnerName(r.owner) : "",elapsed,
        r.steps[static_cast<int>(DriveStep::ran)]+r.steps[static_cast<int>(DriveStep::notActive)],r.actions,skips[0] ? "; skipped: " : "",skips,v[kActiveFlag],
        At<float>(v,kSightRange),v[kTargetCheck],v[kTargetActive],v[kFireSwitch],v[kListFlags],target,targetAt,
        seen ? target[kActiveFlag] : -1,gunners,rounds);
    for(auto& n:r.steps)n=0;
    r.actions=0;
    for(unsigned i=0;i<kVehicleAiSeats;++i){r.gunnerFrames[i]=0;r.gunnerTriggers[i]=0;}
}
// A driver Think's step for `v` (its seat 0's NPC), with the log it is due.
void SeeDriveStep(unsigned char* v,const unsigned char* h,DriveStep step,SeatInputOwner owner=SeatInputOwner::npc) noexcept {
    NpcVehicleAi* const r=VehicleAiOf(v,true);
    if(!r)return;
    const ULONGLONG ms=GameMs();
    r->seen=ms;r->thinkAt=ms;
    if(!r->driver.Is(h))r->driver=ObjRef::Of(h);
    ++r->steps[static_cast<int>(step)];
    const bool changed=step!=r->last || (step==DriveStep::seatInput && owner!=r->owner);
    r->last=step;r->owner=owner;
    if(!Cfg().debug)return;
    // A frame's second Think is not news (sameFrame follows ran every such frame).
    if(changed && step!=DriveStep::sameFrame && ms-r->changedAt>=kVehicleAiChangeMs){r->changedAt=ms;LogVehicleAi(*r,v,"changed");}
    else if(ms-r->loggedAt>=kVehicleAiLogMs)LogVehicleAi(*r,v,"every 5 s");
}

// The object's activation (GameObjectBase 0x548D50): +0x4A0 = 1, its slot 26, then 0x54D180; nothing when it is active
// already or its +0x380 bit 21 forbids it. Every vehicle AI action reads +0x4A0 before it turns to, aims at or fires on
// its target (CarBase 0x661440 at 0x6616C0, the mechs' 0x63C1C0 at 0x63C381, Proteus' 0x648F70 at 0x649067, the Barga's
// stand-by 0x6049B0 at 0x604A1A): off, the action leaves its target alone. A stock AI vehicle is activated when it is
// made (the script's CreateFriend / CreateEnemy `active` 0x1D8AAB), when its sight +0x470 sees a target (0x54C26A) or
// on some hits (0x5483E3); a vehicle a real soldier boards (a player's call-in, a range's CreateVehicle2 one) is made
// inactive with sight 0. Measured (the user 2026-10-31 #3, the range with three NPC-driven tanks): the one already
// active when its driver sat (+0x4A0 = 1; what woke it was not read, it stood empty while the ants came) fired its
// main gun, the two inactive ones kept all 25 rounds for 100 s with the stock AI's target 80-150 m off. So the plugin,
// taking such a vehicle's AI over for its NPC driver, activates it as the stock activates an AI vehicle it makes,
// before its first pass. Refused (or 0x548D50 not as read) the pass and the action still run: the gate keeps only the
// turn, the aim and the fire, and the pass is what drives it (the command panel's moves among them); one line says so.
constexpr unsigned kActivate=0x548D50;
const unsigned char kActivateSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x80,0xB9,0xA0,0x04,0x00,0x00,0x00,0x48,0x8B,0xD9};
using ActivateFn=void(__fastcall*)(void*);
bool ActivateDrivenVehicle(unsigned char* v,NpcVehicleAi* r) noexcept {
    static int sig=0;
    if(!sig) {
        sig=Matches(kActivate,kActivateSig,sizeof(kActivateSig)) ? 1 : -1;
        if(sig<0)Log("NPCAI activation 0x548D50 not as read: NPC drivers' vehicles are left inactive (their AI does not fire)");
    }
    if(v[kActiveFlag])return true;
    if(sig<0)return false;
    reinterpret_cast<ActivateFn>(image+kActivate)(v);
    if(v[kActiveFlag]) {
        if(Cfg().debug)Log("NPCAI vehicle v=%p activated for its NPC driver: active",v);
        return true;
    }
    if(r && !r->refusalLogged) {
        r->refusalLogged=true;
        Log("NPCAI vehicle v=%p refused activation (+0x380 bit 21): its NPC driver moves it, its AI does not turn, aim or fire",v);
    }
    return false;
}

// The step a Think of seat 0's rider ends at for `v`. Each return is one cause the diagnosis names.
DriveStep DriveVehicleAiStep(unsigned char* v,unsigned char* seat,const float* dt,SeatInputOwner& owner) noexcept {
    if(!stepobj::Reads(v,kSeatCount+8) || v[kDead])return DriveStep::vehicleGone;
    if(v[kListFlags]&kInAiList)return DriveStep::onAiList;
    owner=NpcSeatInputOwner(seat);
    if(owner!=SeatInputOwner::npc)return DriveStep::seatInput;
    if(seat!=SeatAt(v,0) || !NpcDriver(v))return DriveStep::noDriver; // passengers must not run seat-0 AI or take over a human driver
    const auto vt=At<void* const*>(v,0);
    if(!(edf::InImage(image,vt,(kSlotAiPass+1)*8) || Readable(vt,(kSlotAiPass+1)*8)))return DriveStep::noPass;
    const AiPass kind=AiPassOf(vt[kSlotAiPass]);
    if(kind==AiPass::none)return DriveStep::noPass;
    if(!PrepareNpcVehicleAi(v))return DriveStep::notPrepared;
    NpcVehicleAi* const r=VehicleAiOf(v,true);
    const ULONGLONG frame=GameFrame();
    if(r && r->passed && r->passFrame==frame)return DriveStep::sameFrame;   // once a frame, per vehicle
    if(r){r->passed=true;r->passFrame=frame;}
    if(kind==AiPass::barga && !BargaReady(v,vt))return DriveStep::bargaNotBuilt;
    if(kind==AiPass::car && !CarAimReady(v,vt))return DriveStep::carNotBuilt;
    const DriveStep done=ActivateDrivenVehicle(v,r) ? DriveStep::ran : DriveStep::notActive;
    reinterpret_cast<AiPassFn>(vt[kSlotAiPass])(v,dt);
    if(kind==AiPass::barga)return done;   // its action runs inside its pass
    // The class's AI action when no slot 6 registered one (see above).
    const bool car=kind==AiPass::car;
    const std::size_t action=car ? kCarAction : kMechAction,inAction=car ? kCarInAction : kMechInAction;
    const std::size_t slot=car ? kSlotCarAi : kSlotMechAi;
    if(At<const void*>(v,action) || !(edf::InImage(image,vt,(slot+1)*8) || Readable(vt,(slot+1)*8)))return done;
    const void* fn=vt[slot];
    if(car ? fn!=image+kCarAi : (fn!=image+kMechAi && fn!=image+kProteusAi))return done;
    if(!PrepareNpcVehicleAi(v))return done; // the native pass may replace the target; refresh before firing
    if(r)++r->actions;
    const unsigned char previous=v[inAction];v[inAction]=1;
    __try {reinterpret_cast<AiActionFn>(const_cast<void*>(fn))(v,1,dt,nullptr);}
    __finally {v[inAction]=previous;}
    return done;
}

void DriveVehicleAi(unsigned char* h,const float* dt) noexcept {
    if(!dt || !Cfg().npcBoarding || h[kDead])return;
    auto* seat=At<unsigned char*>(h,kHumanSeat);
    auto* v=At<unsigned char*>(h,kHumanRiding);
    if(!seat || !v)return;   // on foot
    // Only seat 0's rider is the vehicle's driver: a gunner's Think ends here unrecorded (its seat: NpcGunnersInput).
    if(!stepobj::Reads(v,kSeatCount+8) || SeatCount(v)==0 || seat!=SeatAt(v,0))return;
    SeatInputOwner owner=SeatInputOwner::npc;
    const DriveStep step=DriveVehicleAiStep(v,seat,dt,owner);
    SeeDriveStep(v,h,step,owner);
}

// After SeatRider has classified a non-dummy rider. The driver diagnostic
// and NpcInSeat share the same live soldier test without reading twice.
bool LiveNpcRider(const unsigned char* seat) noexcept {
    const auto* h=At<const unsigned char*>(seat,kSeatRider);
    return IsSoldierClass(h) && !IsAnyPlayer(h) && !h[kDead];
}

// Each frame of each vehicle (NpcGunnersInput): an NPC driver whose Think has not come for kVehicleAiThinkMs is named
// (the soldier's own Think did not run: nothing above ran for its vehicle), and the periodic log of a vehicle whose
// only NPCs are gunners.
void SeeVehicleAiFrame(unsigned char* v,unsigned seats) noexcept {
    if(!Cfg().debug || !seats)return;
    const ULONGLONG ms=GameMs();
    const auto* driver=SeatAt(v,0);
    const bool npcDriver=SeatRider(driver)==Rider::other && LiveNpcRider(driver);
    NpcVehicleAi* const r=VehicleAiOf(v,npcDriver);
    if(!r)return;
    if(npcDriver) {
        r->seen=ms;
        if(!r->driverSince)r->driverSince=ms;
        const ULONGLONG quiet=ms-(r->thinkAt ? r->thinkAt : r->driverSince);
        if(quiet>=kVehicleAiThinkMs && ms-r->changedAt>=kVehicleAiLogMs) {
            r->changedAt=ms;
            Log("NPCAI vehicle v=%p: its NPC driver %p has run no Think for %llu ms (%s)",v,At<const void*>(SeatAt(v,0),kSeatRider),
                quiet,r->thinkAt ? "it ran before" : "never since it sat");
        }
        return;
    }
    r->driverSince=0;
    if(ms-r->loggedAt>=kVehicleAiLogMs) {
        bool any=false;
        for(unsigned i=1;i<kVehicleAiSeats;++i)any=any || r->gunnerFrames[i];
        if(any)LogVehicleAi(*r,v,"gunners");
    }
}
// Gunner seat `i` of `v`'s decision this frame (NpcGunnersInput).
void SeeGunnerStep(unsigned char* v,unsigned i,GunnerStep step) noexcept {
    if(i>=kVehicleAiSeats)return;
    NpcVehicleAi* const r=VehicleAiOf(v,step!=GunnerStep::notAi);
    if(!r)return;
    if(step!=GunnerStep::notAi)r->seen=GameMs();
    r->gunner[i]=step;++r->gunnerFrames[i];
    if(step==GunnerStep::trigger)++r->gunnerTriggers[i];
}

// CustomNpcAi=0 with Debug=2: the stock-run baseline for the plugin AI's NPCAI lines (#154: a script's soldier stopped
// on its route; the same scene with the plugin AI off says whether the stock stops it too). Read only, every 2 s.
struct StockTraceSlot { const void* h; ULONGLONG at; };
StockTraceSlot stockTrace[64];
void StockTrace(unsigned char* h,int cls) noexcept {
    if(IsAnyPlayerSelf(h) || h[kDead])return;
    const std::int32_t team=At<std::int32_t>(h,kTeam);
    if(team!=0 && team!=kTeamFriend)return;
    const ULONGLONG ms=GameMs();
    StockTraceSlot* slot=nullptr;
    for(auto& e:stockTrace) {
        if(e.h==h){slot=&e;break;}
        if(!slot && (!e.h || ms-e.at>10000))slot=&e;
    }
    if(!slot || (slot->h==h && ms-slot->at<kLogMs))return;
    slot->h=h;slot->at=ms;
    const float* pos=Pos(h);
    Log("NPCAI stock %s %p %s pos=(%.0f,%.0f,%.0f) route=%p",kSoldiers[cls].name,h,ControlName(ControlOf(h,RootLeader(h))),
        pos[0],pos[1],pos[2],At<const void*>(h,kRoute));
}

template<int I> void __fastcall ThinkHook(void* human,const float* dt) {
    if(SupportSoldierHeld(human)) {
        // The actor exists on this peer, but native movement/fire/boarding must wait until every
        // peer acknowledges creation. Clear intent only; native physics and transforms remain intact.
        auto* h=static_cast<unsigned char*>(human);
        std::memset(h+kMoveX,0,0x35);Put<float>(h,kMoveW,1.0f);
        return;
    }
    if(ok && dismissedCount && !(Cfg().enabled && Cfg().customNpcAi)) {
        __try { GiveBackDismissed(static_cast<unsigned char*>(human)); } __except(Fault(GetExceptionInformation())) {}
    }
    if(ok && Cfg().enabled && Cfg().customNpcAi) {
        __try { PreThink(static_cast<unsigned char*>(human)); } __except(Fault(GetExceptionInformation())) {}
    }
    std::uint8_t walkUp=0;   // +0x540 hidden from the stock walk-up for this Think (HideWalkUp)
    __try { walkUp=HideWalkUp(static_cast<unsigned char*>(human)); } __except(Fault(GetExceptionInformation())) {walkUp=0;}
    mt::applying=nullptr;
    const bool timed=Cfg().perfProbe!=0;
    const LONGLONG s0=timed ? mt::Ticks() : 0;
    nextThink[I](human,dt);
    if(timed)mt::stats.stock+=mt::Ticks()-s0;
    if(walkUp) {
        auto* h=static_cast<unsigned char*>(human);
        if(!h[kAutoFollow])h[kAutoFollow]=walkUp;   // put back, unless the Think itself set it meanwhile
    }
    if(!ok || !Cfg().enabled || !Cfg().customNpcAi) {
        if(ok && Cfg().enabled && Cfg().verbose)
            __try { StockTrace(static_cast<unsigned char*>(human),I); } __except(Fault(GetExceptionInformation())) {}
        return;
    }
    const LONGLONG t0=timed ? mt::Ticks() : 0;
    __try { Think(static_cast<unsigned char*>(human),I); } __except(Fault(GetExceptionInformation())) {}
    mt::applying=nullptr;   // a fault in its Drive: the next soldier's asks are not this one's
    if(timed)mt::stats.think+=mt::Ticks()-t0;
    // A jumper's own descent (transport.cpp: a Wing Diver's jets), over whatever the AI wrote this frame.
    __try { TransportJumperIntent(static_cast<unsigned char*>(human)); } __except(Fault(GetExceptionInformation())) {}
    __try { DriveVehicleAi(static_cast<unsigned char*>(human),dt); } __except(Fault(GetExceptionInformation())) {}
}
constexpr ThinkFn kHooks[kClasses]={&ThinkHook<0>,&ThinkHook<1>,&ThinkHook<2>,&ThinkHook<3>};
constexpr std::size_t kSlotThink=7;
}  // namespace

bool NpcOwnsNativeThink(const void* nativeTable,const void* function) noexcept {
    if(!image || !nativeTable || !function)return false;
    for(int i=0;i<kClasses;++i)if(nativeTable==image+kSoldiers[i].vtable)
        return function==reinterpret_cast<const void*>(kHooks[i]) &&
            nextThink[i]==reinterpret_cast<ThinkFn>(image+kSoldiers[i].think);
    return false;
}

// A soldier of the stock four (kSoldiers) or of classes 4 / 5 (src/soldier_factory.h: their own vtables, AssultSoldier
// underneath; their Think is AssultSoldier's live slot 7, inherited, so ThinkHook<0>). SoldierClassIndex stays the stock four's.
bool IsSoldierClassLive(const void* human) noexcept {
    const auto vt=At<const unsigned char*>(human,0);
    for(const auto& c:kSoldiers)if(vt==image+c.vtable)return true;
    return soldier::IsZwVtable(vt);
}
bool IsSoldierClass(const void* human) noexcept { return stepobj::Reads(human,8) && IsSoldierClassLive(human); }
namespace {
// Its class's index in kSoldiers (0 Ranger, 1 Wing Diver, 2 Fencer, 3 Air Raider: mapcmd_logic.h kDismountRanger ...), -1 none.
int SoldierClassIndex(const void* human) noexcept {
    if(!stepobj::Reads(human,8))return -1;
    const auto vt=At<const unsigned char*>(human,0);
    for(int i=0;i<kClasses;++i)if(vt==image+kSoldiers[i].vtable)return i;
    return -1;
}
}  // namespace

bool InstallNpcAi() noexcept {
    __try {
        for(const auto& s:kSignatures)if(!Matches(s.rva,s.bytes,s.size)){Log("NPCAI profile mismatch at %#zx: the soldiers' AI stays stock",s.rva);return false;}
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    __try { followOk=Matches(kSetFollow,kSetFollowSig,sizeof(kSetFollowSig)); } __except(EXCEPTION_EXECUTE_HANDLER){followOk=false;}
    __try { rideOk=Matches(kRideVehicle,kRideSig,sizeof(kRideSig)) && Matches(kRideRelease,kRideReleaseSig,sizeof(kRideReleaseSig)); }
    __except(EXCEPTION_EXECUTE_HANDLER){rideOk=false;}
    if(!rideOk)Log("NPCAI RideVehicle not as read: squads do not board vehicles");
    __try { hullOk=Matches(kBodyObject,kBodyObjectSig,sizeof(kBodyObjectSig)) && Matches(kBodyObject+11,kBodyObjectSig2,sizeof(kBodyObjectSig2)); }
    __except(EXCEPTION_EXECUTE_HANDLER){hullOk=false;}
    if(!hullOk)Log("NPCAI body->object 0x108260 not as read: a boarding soldier's route does not see its vehicle, nor a dash's clear way the vehicles");
    __try { seatEventsOk=Matches(0x632AC6,kSeatSoundSig,sizeof(kSeatSoundSig)) && Matches(0x62F1AA,kSeatScanSig,sizeof(kSeatScanSig)); }
    __except(EXCEPTION_EXECUTE_HANDLER){seatEventsOk=false;}
    if(!seatEventsOk)Log("NPCAI vehicle seat events not as read: a crew created aboard plays the boarding sound");
    if(rideOk && seatEventsOk && !remoteRideHooked) {
        bool matches=false,changed=false;
        __try { matches=Matches(kRemoteRideCall-7,kRemoteRideSig,sizeof(kRemoteRideSig)); } __except(EXCEPTION_EXECUTE_HANDLER){matches=false;}
        remoteRideHooked=matches && RedirectCall(image+kRemoteRideCall,image+kRideVehicle,reinterpret_cast<void*>(&RemoteRide),changed) && changed;
        if(!remoteRideHooked)Log("NPCAI peer ride message not as read: a mission crew's boarding sounds on the peers");
    }
    if(!followOk)Log("NPCAI SetFollow not as read: squads are not reorganized when a leader dies");
    InstallRealDriverNative(&OwnsNpcSeatInput);
    InstallCrewedRouteWatch();
    InstallNpcBackpack();
    InstallBargaControlKind();
    InstallBoxes();
    InstallMobility();
    navmesh::Install();   // the soldiers' walk on the stock navmesh (npc_navmesh.cpp)
    workers::SetDumpWriter(MiniDumpWriter(),kDumpType);   // a Decide's fault: its minidump (worker_pool.h)
    int hooked=0;
    for(int i=0;i<kClasses;++i) {
        auto slot=reinterpret_cast<void**>(image+kSoldiers[i].vtable)+kSlotThink;
        void* current=*slot;
        if(current!=image+kSoldiers[i].think)Log("NPCAI %s Think: chaining onto %p (another plugin)",kSoldiers[i].name,current);
        nextThink[i]=reinterpret_cast<ThinkFn>(current);
        if(PatchVtableSlot(slot,current,reinterpret_cast<void*>(kHooks[i])))++hooked;
        else nextThink[i]=nullptr;
    }
    ok=hooked==kClasses;
    Log("NPCAI soldiers' Think hooked %d/%d%s",hooked,kClasses,ok ? "" : ": the custom AI stays off");
    if(ok){InstallSeats();InstallDriverPayload();InstallFreeSquadCover();}
    tactical::friendNear=&NpcFriendNear;   // the vehicles' blast rule (tactical.h)
    tactical::friendLine=&NpcFriendLine;   // the vehicles' straight shots (tactical.h)
    InstallVehicleTargetSearch();   // every CarBase AI driver, the stock's dummies too: not tied to the soldiers' Think
    ConfigureNpcCommandNetwork(ok ? &NpcMapCommandForRequester : nullptr);
    return ok;
}

void ResetNpcParallel() noexcept {
    ResetSeats();
    mt::guesses.clear();mt::intents.clear();mt::forkSlots.clear();mt::primeTargets.clear();
    mt::applying=nullptr;mt::forkFrame=~0ull;
    mt::stats=mt::Stats{};mt::shadowTick=0;mt::differLogAt=mt::faultLogAt=0;mt::used=0;mt::vetoed=0;mt::remembered=-1;
}
void NpcParallelReport(unsigned steps) noexcept {
    const mt::Stats st=mt::stats;
    mt::stats=mt::Stats{};
    if(!steps || !Cfg().perfProbe)return;
    LARGE_INTEGER hz;QueryPerformanceFrequency(&hz);
    const double f=static_cast<double>(steps),ms=1000.0/static_cast<double>(hz.QuadPart)/f;
    const LONGLONG apply=st.think-st.gather-st.decide;
    Log("PERF NPCMT %s, %d threads: %.1f soldiers decided a step, %u faults; a step: gather %.3f ms, decide %.3f ms, "
        "stock think %.3f ms, apply %.3f ms (asks made at apply %.3f ms); kept answers %u, asked at apply %u, "
        "no intent %u, stale %u, shadow differs %u of %u; asked at apply: pick %u, hold %u, close %u, ray %u, clear %u; "
        "why: no answer %u, other object %u, weapon %u, held %u, drift %u, plan %u, line %u; "
        "kept unused: pick %u, hold %u, close %u, ray %u, clear %u; route floors: asked at apply %u, kept unused %u",
        Cfg().npcParallelThink ? "on" : "off",workers::Threads(),
        static_cast<double>(st.decided)/f,st.faults,static_cast<double>(st.gather)*ms,static_cast<double>(st.decide)*ms,
        static_cast<double>(st.stock)*ms,static_cast<double>(apply>0 ? apply : 0)*ms,static_cast<double>(st.sync)*ms,
        st.hits,st.misses,st.noIntent,st.stale,st.differs,st.shadowed,
        st.asked[mt::kAskPick],st.asked[mt::kAskHold],st.asked[mt::kAskClose],st.asked[mt::kAskRay],st.asked[mt::kAskClear],
        st.cause[mt::kNoAnswer],st.cause[mt::kOther],st.cause[mt::kWeapon],st.cause[mt::kHeld],st.cause[mt::kDrift],
        st.cause[mt::kPlan],st.cause[mt::kLine],
        st.unused[mt::kAskPick],st.unused[mt::kAskHold],st.unused[mt::kAskClose],st.unused[mt::kAskRay],st.unused[mt::kAskClear],
        st.asked[mt::kAskFloor],st.unused[mt::kAskFloor]);
}

namespace {
// The first-time hint's state (NpcCommandHintFrame below) and what the HUD reads of it (game thread both).
ridealong::Hint hint{};
CommandHint hintOut{};bool hintOn=false;

// The room's origin moved (origin_shift.h): every position kept over a frame here, in the soldiers, the squads, the marches
// and the marks, with it. Their grid routes start again by themselves (navchanges::Changed over the whole map); the frame's
// own (World, the fork's intents) are made again.
void MoveMarch(March& m,const float* off) noexcept {
    if(m.heading.set)AddOffset(m.heading.last,off);
    if(m.motion.set)AddOffset(m.motion.last,off);
    if(m.rest.set)AddOffset(m.rest.at,off);
}
void MoveSoldier(Soldier& s,const float* off) noexcept {
    if(s.homeSet)AddOffset(s.home,off);
    if(s.spotSet)AddOffset(s.spot,off);
    if(s.fallAt)AddOffset(s.fallTo,off);
    if(s.pickUnit)AddOffset(s.pickPos,off);
    if(s.routeAsked)AddOffset(s.routeTo,off);
    if(s.mobPosAt)AddOffset(s.mobPos,off);
    if(s.mobCarry.on)AddOffset(s.mobCarry.from,off);
    if(s.mobLook.on)AddOffset(s.mobLook.pos,off);
    if(s.keep.goal.set)AddOffset(s.keep.goal.at,off);
    if(s.keep.sent.set)AddOffset(s.keep.sent.at,off);
    auto& w=s.navmeshWalk;
    if(w.hasSent){AddOffset(w.asked,off);AddOffset(w.sent,off);}
    if(w.hasPrior)AddOffset(w.prior,off);
    if(w.progress.since)AddOffset(w.progress.at,off);
    if(w.blockedLeg.active) {
        AddOffset(w.blockedLeg.at,off);
        auto& c=w.blockedLeg.corner;
        c.x+=off[0];c.y+=off[1];c.z+=off[2];
    }
}
OriginShiftHook originShift([](const float* off) noexcept {
    ResetSeats();
    for(auto& memo:floorMemo)memo.frame=~ULONGLONG{0};  // coordinates and hash both changed
    for(auto& s:soldiers)if(s.ref)MoveSoldier(s,off);
    for(auto& q:squads) {
        if(q.routeActive)AddOffset(q.routePoint,off);
        if(q.screening)AddOffset(q.fleetGoal,off);
        if(mapcmd::PointOrder(q.cmd.order))AddOffset(q.cmd.at,off);
        if(mapcmd::PointOrder(q.goalCmd.order))AddOffset(q.goalCmd.at,off);
        npcgoal::MoveOrigin(q.goal,off);
    }
    goalFriendsAt=0;   // the friends' table: made again
    MoveMarch(march,off);
    for(auto& p:peerMarches)MoveMarch(p.m,off);
    if(mark.obj)AddOffset(mark.at,off);
    if(ping.on)AddOffset(ping.at,off);
    for(auto& g:mt::guesses)if(g.set && g.pick && !g.anchorOf.obj)AddOffset(g.anchorAt,off);
    mt::forkFrame=~0ull;world.frame=~0ull;
    tactical::MoveOrigin(off);
});
}  // namespace
void ResetNpcAi() noexcept {
    ResetCommandSnapshots();
    ResetGunnerInputs();ResetDriverPayload();ResetVehicleAi();
    boardingOrders=BoardingOrders{};
    soldiers.clear();soldierIndex.Clear();
    for(auto& q:squads){npcmark::Assign(q.commandFocus,{});npcmark::Assign(q.goalEscort,{});}
    squads.clear();squadIndex.Clear();goalFriends.clear();goalFriendsAt=0;lastSquadNumber=0;
    cooldowns=npc::Cooldowns<kCooldowns>{};
    dismissedCount=0;
    npcmark::Assign(mark.obj,{});mark=MarkState{};ping=NpcPing{};followedLock=nullptr;jetMark=JetMark{};
    AcquireSRWLockExclusive(&markLock);markPub=MarkPub{};ReleaseSRWLockExclusive(&markLock);
    // The last mission's slot 6 records: their objects are gone with it, so their control-block pins (RecordSixRun)
    // are let go now rather than at the next record, which may be missions away.
    for(auto& r:sixRuns)npcmark::Assign(r.ref,ObjRef{});
    sixRuns.clear();
    world=World{};   // world.enemy emptied, its index (enemyIndex) with it
    march.heading=npc::formation::Heading{};march.bound=npc::formation::Bound{};march.frame=0;march.n=0;
    march.motion=npc::formation::Motion{};march.rest=npc::formation::Rest{};
    march.movers=march.pending=march.moversLast=march.pendingLast=0;
    for(auto& p:peerMarches)p=PeerMarch{};
    ResetSweep();
    if(hint.showing)hint=ridealong::Hint{};   // shown in the last mission but not to its end: the next one shows it again
    hintOn=false;
    listLoggedAt=0;
}

// --- The squads on the map (§6) ---
namespace {
// The command units' names and states (CommandUnit points into them until the next call): a row each, grown to the most
// rows asked for.
struct UnitText { char name[24],status[16]; };
std::vector<UnitText> unitText;
const char* kClassWords[kClasses]={"RANGER","WING DIVER","FENCER","AIR RAIDER"};
// Counted by its soldiers' Think within kSquadSeenMs: alive then (the map reads no object it has not seen lately).
bool Live(const Squad& q,ULONGLONG ms) noexcept {
    __try {
        const auto* top=static_cast<const unsigned char*>(q.top.obj);
        return q.top && q.seen && ms-q.seen<=kSquadSeenMs && stepobj::Reads(top,kHumanVehicleCtrl+8) &&
            q.top.Is(top) && !top[kDead] && !(top[kObjectFlags]&4) && IsSoldierClass(top) && !IsAnyPlayer(top);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
struct RemoteSquad {
    ObjRef top{};int cls=0,alive=0;npc::Control control=npc::Control::free;float pos[3]{};
    float hp=0.0f,hpMax=0.0f;   // its members' health summed (the replica's own fields)
};
// The other machines' squads this frame, as many as there are, and their index by top.
std::vector<RemoteSquad> remoteSquads;int remoteSquadCount=0;ULONGLONG remoteSquadFrame=~ULONGLONG{0};
edf::PtrIndex remoteSquadIndex;
void ResetCommandSnapshots() noexcept {remoteSquadCount=0;remoteSquadIndex.Clear();remoteSquadFrame=~ULONGLONG{0};}
// The number a squad shows: offline and on the host this machine's own, on a client the host's (a client counts squads
// in an order of its own, so its count would name another squad than the other players' maps do).
std::uint32_t SquadNumberOf(const ObjRef& top,std::uint32_t own) noexcept {
    return !InSession() || OnlineHostOnly() ? own : ReadMapCommandSquadNumber(top);
}
struct CommandSquadVisitor { const void* const* vtable; };
void __fastcall CommandSquadIgnore(void*) noexcept {}
void __fastcall CommandSquadVisit(CommandSquadVisitor*,unsigned char* human) noexcept {
    __try {
        if(!IsSoldierClass(human) || !stepobj::Reads(human,kHumanVehicleCtrl+8) || IsAnyPlayer(human) || human[kDead] || (human[kObjectFlags]&4))return;
        auto* top=TopNpc(human);
        if(!top || !stepobj::Reads(top,kHumanVehicleCtrl+8) || top[kDead] || IsOnlineAuthority(top))return;
        const auto identity=ObjRef::Of(top);
        unsigned char nativeId[32];if(!identity.ctrl || !ReadNativeObjectId(top,nativeId))return;
        const float hp=At<float>(human,kHumanHp),hpMax=At<float>(human,kHumanHpMax);
        if(const int i=remoteSquadIndex.Find(top);i>=0 && remoteSquads[static_cast<std::size_t>(i)].top.ctrl==identity.ctrl) {
            auto& known=remoteSquads[static_cast<std::size_t>(i)];++known.alive;known.hp+=hp;known.hpMax+=hpMax;return;
        }
        if(static_cast<std::size_t>(remoteSquadCount)>=remoteSquads.size())remoteSquads.resize(remoteSquads.empty() ? 64 : remoteSquads.size()*2);
        remoteSquadIndex.Set(top,remoteSquadCount);
        auto& row=remoteSquads[static_cast<std::size_t>(remoteSquadCount++)];row={};row.top=identity;row.alive=1;row.hp=hp;row.hpMax=hpMax;
        const auto vt=At<const unsigned char*>(top,0);
        for(int i=0;i<kClasses;++i)if(vt==image+kSoldiers[i].vtable)row.cls=i;
        row.control=ControlOf(top,RootLeader(top));std::memcpy(row.pos,Pos(top),12);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
void RefreshCommandSnapshots() noexcept {
    if(!InSession() || !ok || !Cfg().enabled || !Cfg().customNpcAi){remoteSquadCount=0;remoteSquadIndex.Clear();return;}
    if(remoteSquadFrame==GameFrame())return;
    remoteSquadFrame=GameFrame();remoteSquadCount=0;remoteSquadIndex.Clear();
    // This read-only scene walk must not call SeeSquad/Think/Gather on replicas. They have no local
    // AI table entry, but their actual native identity is sufficient to select and request authority.
    constexpr unsigned char sig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57};
    __try {
        if(!Matches(kTeamWalk,sig,sizeof(sig)))return;
        auto* manager=At<void*>(image,kTeamManager);if(!Readable(manager,0x50))return;
        static const void* const table[]={reinterpret_cast<const void*>(&CommandSquadIgnore),reinterpret_cast<const void*>(&CommandSquadVisit)};
        CommandSquadVisitor visitor{table};reinterpret_cast<WalkFn>(image+kTeamWalk)(manager,player.team,&visitor);
    } __except(EXCEPTION_EXECUTE_HANDLER){remoteSquadCount=0;remoteSquadIndex.Clear();}
}
// A squad whose top sits in a vehicle (the plugin's real crews, a support's soldiers): its vehicle's crew.
bool SquadRiding(const Squad& q) noexcept { return !HumanOnFoot(static_cast<const unsigned char*>(q.top.obj)); }
// Whether the map offers RECRUIT for it (mapcmd_logic.h OffersRecruit): nobody's, on foot, not cooling down; a
// script's only when the stock would have let a player walk up to it (NativeJoinable, the walk-up off).
bool SquadRecruitable(const Squad& q) noexcept {
    return mapcmd::OffersRecruit(q.control==npc::Control::recruited,npc::Scripted(q.control),q.dismissed,SquadRiding(q),
                                 NativeJoinable(static_cast<const unsigned char*>(q.top.obj)));
}
const char* StatusOf(const Squad& q,ULONGLONG ms,char* buf,std::size_t size) noexcept {
    if(q.dismissed){std::snprintf(buf,size,"WAIT %llus",static_cast<unsigned long long>((cooldowns.Left(SquadKey(q.top.obj),ms)+999)/1000));return buf;}
    if(SquadRiding(q) && !npc::Scripted(q.control))return "RIDING";
    switch(q.control) {
    case npc::Control::recruited: return "RECRUITED";
    case npc::Control::free: return "FREE";
    case npc::Control::squad: return "SQUAD";
    case npc::Control::script: return "SCRIPT";
    case npc::Control::hold: return "HOLD";
    case npc::Control::escort: return "ESCORT";
    }
    return "?";
}
}  // namespace

namespace {
// The map's mark of a squad's own goal (mapcmd.h CommandUnit::goal): none for the follow it was always on (its line to
// the player is drawn as it was) and while a script or a support route has it.
std::uint8_t GoalMark(const Squad& q,bool* drives,float* at) noexcept {
    const npcgoal::Goal& g=q.goal.current;
    *drives=false;
    if(!Cfg().npcGoals || npc::Scripted(q.control) || q.routeActive || g.kind==npcgoal::Kind::none || g.kind==npcgoal::Kind::follow)return 0;
    *drives=q.cmd.order==Order::none;std::memcpy(at,g.at,12);
    return static_cast<std::uint8_t>(g.kind);
}
}  // namespace
int SquadCommandUnits(CommandUnit* out,int most) noexcept {
    if(!ok || !Cfg().customNpcAi)return 0;
    const ULONGLONG ms=GameMs();
    int n=0;
    RefreshCommandSnapshots();
    if(most>0 && unitText.size()<static_cast<std::size_t>(most))unitText.resize(static_cast<std::size_t>(most));
    for(std::size_t i=0;i<squads.size() && n<most;++i) {
        const Squad& q=squads[i];
        if(!Live(q,ms) || (InSession() && !IsOnlineAuthority(q.top.obj)))continue;
        UnitText& text=unitText[static_cast<std::size_t>(n)];
        std::snprintf(text.name,sizeof(text.name),"%s x%d",kClassWords[q.cls],q.alive>0 ? q.alive : 1);
        const bool joinOnly=JoinOnly(q.control,q.top.obj);
        out[n]=CommandUnit{q.top.obj,text.name,q.cmd,false,{},npc::Scripted(q.control) && !joinOnly,StatusOf(q,ms,text.status,sizeof(text.status)),
                           SquadRiding(q),SquadRecruitable(q),q.control==npc::Control::recruited,TransportOf(q.top.obj)!=nullptr,
                           SquadRiding(q) ? At<const void*>(q.top.obj,kHumanRiding) : nullptr};
        out[n].joinOnly=joinOnly;
        out[n].squadNumber=SquadNumberOf(q.top,q.number);
        out[n].withdraws=TransportWithdrawable(q.top.obj);   // WITHDRAW sends its transport off (else it dismisses a recruited one)
        out[n].sprints=true;   // every class: the dashes unrested, the rollers' walk rolled (Mobility)
        out[n].goal=GoalMark(q,&out[n].goalDrives,out[n].goalAt);
        std::memcpy(out[n++].pos,static_cast<const unsigned char*>(q.top.obj)+kPosition,12);
    }
    for(int i=0;i<remoteSquadCount && n<most;++i) {
        const auto& q=remoteSquads[static_cast<std::size_t>(i)];
        UnitText& text=unitText[static_cast<std::size_t>(n)];
        std::snprintf(text.name,sizeof(text.name),"%s x%d",kClassWords[q.cls],q.alive);
        const bool riding=!HumanOnFoot(static_cast<const unsigned char*>(q.top.obj));
        const bool joinOnly=JoinOnly(q.control,q.top.obj);
        out[n]={q.top.obj,text.name,{},false,{},npc::Scripted(q.control) && !joinOnly,"REMOTE",riding,
                mapcmd::OffersRecruit(q.control==npc::Control::recruited,npc::Scripted(q.control),false,riding,joinOnly),
                q.control==npc::Control::recruited};
        out[n].joinOnly=joinOnly;
        out[n].squadNumber=SquadNumberOf(q.top,0);
        out[n].sprints=true;   // its authority's squad sprints there (the order sent: command_net)
        std::memcpy(out[n++].pos,q.pos,12);
    }
    return n;
}

// The panel's rows, every squad listed, sorted by mapcmd::SquadRank (stable: the slots' order within a rank), the first
// `most` copied out. Sorted here, once, so the number keys (mapcmd.cpp) and the panel (hud.cpp) agree on the order.
int SquadRows(SquadRow* out,int most,SquadTally* tally) noexcept {
    if(tally)*tally=SquadTally{};
    if(!ok || !Cfg().customNpcAi)return 0;
    const ULONGLONG ms=GameMs();
    static std::vector<SquadRow> all;   // the game thread's, kept: a row for every squad, local and remote
    int n=0;
    RefreshCommandSnapshots();
    if(all.size()<squads.size()+static_cast<std::size_t>(remoteSquadCount))all.resize(squads.size()+static_cast<std::size_t>(remoteSquadCount));
    for(std::size_t i=0;i<squads.size();++i) {
        const Squad& q=squads[i];
        if(!Live(q,ms) || (InSession() && !IsOnlineAuthority(q.top.obj)))continue;
        SquadRow& r=all[n++];r={};
        r.leader=q.top.obj;
        r.identity=q.top;r.number=SquadNumberOf(q.top,q.number);
        std::snprintf(r.name,sizeof(r.name),"%s",kClassWords[q.cls]);
        char buf[16];
        std::snprintf(r.status,sizeof(r.status),"%s",StatusOf(q,ms,buf,sizeof(buf)));
        r.alive=q.alive>0 ? q.alive : 1;
        r.cooldown=q.dismissed ? static_cast<int>((cooldowns.Left(SquadKey(q.top.obj),ms)+999)/1000) : 0;
        r.now=q.cmd;r.locked=npc::Scripted(q.control) && !JoinOnly(q.control,q.top.obj);r.riding=SquadRiding(q);
        r.hp=q.hp;r.hpMax=q.hpMax;
        {float at[3];r.goal=GoalMark(q,&r.goalDrives,at);}
        r.rank=mapcmd::SquadRank(q.control==npc::Control::recruited,r.locked,r.riding);
    }
    for(int i=0;i<remoteSquadCount;++i) {
        const auto& q=remoteSquads[static_cast<std::size_t>(i)];auto& row=all[static_cast<std::size_t>(n++)];row={};
        row.leader=q.top.obj;row.identity=q.top;row.number=SquadNumberOf(q.top,0);row.alive=q.alive;row.hp=q.hp;row.hpMax=q.hpMax;row.locked=npc::Scripted(q.control) && !JoinOnly(q.control,q.top.obj);
        row.riding=!HumanOnFoot(static_cast<const unsigned char*>(q.top.obj));
        {float at[3];if(!ReadMapCommandGoal(q.top,&row.goal,&row.goalDrives,at))row.goal=0;}   // its host's goal (Kind::goal)
        std::snprintf(row.name,sizeof(row.name),"%s",kClassWords[q.cls]);std::snprintf(row.status,sizeof(row.status),"%s",row.locked ? "SCRIPT" : "REMOTE");
        row.rank=mapcmd::SquadRank(q.control==npc::Control::recruited,row.locked,row.riding);
    }
    std::stable_sort(all.begin(),all.begin()+n,[](const SquadRow& a,const SquadRow& b){ return a.rank<b.rank; });
    if(tally) {
        tally->total=n;
        for(int i=0;i<n;++i){tally->riding+=all[i].rank==2;tally->scripted+=all[i].rank==3;}
    }
    const int k=n<most ? n : most;
    for(int i=0;i<k;++i)out[i]=all[i];
    return k;
}

namespace {
// The squad's soldiers: its top and its followers down the tree (live ones, on foot or riding), at most `most`.
int Members(unsigned char* top,unsigned char** out,int most) noexcept {
    if(!top || !out || most<=0)return 0;
    int n=0;
    out[n++]=top;
    for(int i=0;i<n && n<most;++i) {
        unsigned char* f[kMaxSquad];
        const int k=Followers(out[i],f,kMaxSquad);
        for(int j=0;j<k && n<most;++j) {
            bool present=false;for(int used=0;used<n;++used)present=present || out[used]==f[j];
            if(!present)out[n++]=f[j];
        }
    }
    return n;
}

// The march's roster this frame round player `me` (this machine's player's `march`, or another player's): its recruited
// squads with no order (on foot), squad by squad.
void MarchRoster(ULONGLONG ms,March& mr,const unsigned char* me) noexcept {
    if(mr.frame==GameFrame())return;
    mr.frame=GameFrame();mr.n=0;
    mr.moversLast=mr.movers;mr.pendingLast=mr.pending;mr.movers=mr.pending=0;
    if(ShapeOf(mr)==npc::formation::Shape::bounding)npc::formation::Step(mr.bound,mr.moversLast,mr.pendingLast,ms);
    if(!me)return;
    for(const Squad& q:squads) {
        if(!Live(q,ms) || q.control!=npc::Control::recruited || Exec(q).order!=Order::none)continue;
        auto top=static_cast<unsigned char*>(const_cast<void*>(q.top.obj));
        if(!q.top.Is(top) || top[kDead] || TopNpc(top)!=top || RootLeader(top)!=me)continue;
        unsigned char* m[kMaxSquad];
        const int k=Members(top,m,kMaxSquad);
        for(int i=0;i<k && mr.n<static_cast<int>(sizeof(mr.member)/sizeof(mr.member[0]));++i)
            if(HumanOnFoot(m[i]) && IsOnlineAuthority(m[i]) && !npc::Scripted(ControlOf(m[i],RootLeader(m[i]))))
                mr.member[mr.n++]=m[i];
    }
}
void MarchRoster(ULONGLONG ms) noexcept { MarchRoster(ms,march,PlayerHuman()); }

// Walks the soldier to its formation slot (formation.h) and holds it there; false when it has none (stock shape,
// not in a formation). Blocked routes wait/replan inside MoveTo; they never fall back to walking through a wall.
bool FormationMove(Soldier& s,unsigned char* h,const float* pos,const Squad* q,const unsigned char* root,ULONGLONG ms,
                   const char** move,float* left) noexcept {
    using namespace npc::formation;
    const float spacing=Cfg().npcFormationSpacing;
    Shape shape=Shape::stock;
    const float* anchor=nullptr;
    float fwd[2]={0.0f,1.0f};
    int k=-1,n=0;
    bool marching=false;
    March* mr=nullptr;   // the march it is in (its player's)
    if(q && mapcmd::PointOrder(Exec(*q).order) && q->guardShape!=Shape::stock) {
        shape=q->guardShape;anchor=Exec(*q).at;fwd[0]=q->guardFwd[0];fwd[1]=q->guardFwd[1];
        unsigned char* m[kMaxSquad];
        const int c=Members(static_cast<unsigned char*>(const_cast<void*>(q->top.obj)),m,kMaxSquad);
        for(int i=0;i<c;++i){if(!HumanOnFoot(m[i]))continue;if(m[i]==h)k=n;++n;}
    } else if(s.control==npc::Control::recruited && root && (!q || Exec(*q).order==Order::none) &&
              ((root==PlayerHuman() && world.player) || (InSession() && IsAnyPlayer(root))) &&
              (mr=MarchOf(root,true))!=nullptr && ShapeOf(*mr)!=Shape::stock) {
        // This machine's player's march round where it stands and looks; another player's (online: its squads' authority
        // here) round that player, ahead along its body's facing (its camera is its own machine's).
        MarchRoster(ms,*mr,root);
        shape=ShapeOf(*mr);marching=true;
        float look[2]={0.0f,1.0f};
        const auto* avatar=CommanderAvatar(root);
        if(avatar && avatar!=h) {
            anchor=Pos(avatar);
            const float* m=reinterpret_cast<const float*>(avatar+kMatrix);
            look[0]=m[8];look[1]=m[10];
        } else if(mr==&march) {
            anchor=world.playerAt;
            if(world.lookOk){look[0]=world.look[0];look[1]=world.look[2];}
        } else {
            anchor=Pos(root);
            const float* m=reinterpret_cast<const float*>(root+kMatrix);
            look[0]=m[8];look[1]=m[10];
        }
        for(int i=0;i<mr->n;++i)if(mr->member[i]==h)k=i;
        n=mr->n;
        Track(mr->heading,anchor,look,2.0f);
        fwd[0]=mr->heading.fwd[0];fwd[1]=mr->heading.fwd[1];
    }
    float x,z;
    if(!anchor || k<0 || !Offset(shape,k,n,spacing,&x,&z))return false;
    // The march keeps up (formation.h Keep): its slots round where the player will be a moment on, eased round when
    // the heading turns, spread round the player who stands; the route's goal re-sent only when it moved enough.
    float at[3]={anchor[0],anchor[1],anchor[2]},speed=0.0f;
    bool resting=false;
    if(marching) {
        Observe(mr->motion,anchor,ms);
        speed=SpeedOf(mr->motion);
        resting=Resting(mr->rest,anchor,ms) && Scatter(k,spacing,&x,&z);
        if(!resting)Lead(mr->motion,anchor,at);
    }
    float slot[3];
    npc::formation::World(at,fwd,x,z,slot);
    if(marching){Ease(s.keep.goal,slot,speed,ms);slot[0]=s.keep.goal.at[0];slot[2]=s.keep.goal.at[2];}
    const float d=npc::Horiz(pos,slot);
    if(left)*left=d;
    if(marching && !resting && shape==Shape::bounding) {
        if(TeamOf(k)!=mr->bound.moving && npc::Horiz(pos,anchor)<Cfg().npcLeash) {
            Stand(h);*move="overwatch";   // the other half covers: it holds where it is
            return true;
        }
        ++mr->movers;
        if(d>kArrive)++mr->pending;
    }
    // World() inherits the anchor's height, which is only a hint on a slope.
    // Project locally; never search the whole vertical map and choose a roof.
    const float top[3]={slot[0],slot[1]+0.55f,slot[2]},bottom[3]={slot[0],slot[1]-2.0f,slot[2]};
    float floor[3];
    if(MapFloorRay(top,bottom,floor)>=0.0f && std::isfinite(floor[1])) {
        slot[1]=floor[1];
        if(marching) {
            Resend(s.keep.sent,slot,ms);
            MoveTo(h,pos,s.keep.sent.at,kArrive,ms,1.0f,Hull{},EaseLeast(speed,npc::Horiz(pos,s.keep.sent.at)));
        } else MoveTo(h,pos,slot,kArrive,ms,q ? MapPaceScale(q->top.obj) : 1.0f);
    } else Stand(h);
    *move=marching ? (resting ? "formation rest" : "formation") : "guard formation";
    return true;
}

// --- The box sweep (pickup.h; docs/re/itembox-re.md; the user, 2026-10-08) ---
// The player's key (NpcPickupKey, on foot) sends the recruited squads with no order out for the item boxes within
// NpcPickupRange of the player, one soldier a box (pickup::Assign), until none is left or NpcPickupSec is up (the key
// again calls them back). The boxes are DropItemManager's list (H): not objects, read where they are each frame.
//  - Weapon and armour boxes use Collect's per-box body: Notify 0x2C7D50, Apply 0x2C7540, then mark this Unit taken.
//    The radius-based Collect itself can consume overlapping health boxes, even with a tiny radius. These native
//    calls preserve the player's mission credit, sound and online arbitration without touching adjacent boxes.
//  - A health box heals the soldier that took it (the plugin marks it taken and calls the stock heal 0x547870 on
//    that soldier with the box's share of its full health); offline only, NpcPickupHealth on, a hurt soldier.
constexpr unsigned kDropManager=0x20B2988,kBoxVtable=0x17A6C18,kNotifyBox=0x2C7D50,kApplyBox=0x2C7540,kHealHuman=0x547870,kNodePos=0x11B15B0;
constexpr std::size_t kBoxList=0xDE0,kBoxNodeUnit=0x18,kBoxModel=0xB0,kBoxKind=0xC0,kBoxTaken=0xC4,kBoxId=0xC8;
constexpr int kMaxBoxes=128;
const unsigned char kNotifyBoxSig[]={0x40,0x53,0x55,0x56,0x57,0x41,0x56,0x48,0x81,0xEC,0x60,0x06,0x00,0x00};
const unsigned char kApplyBoxSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x30,0x0F,0x29,0x74,0x24,0x20};
const unsigned char kHealHumanSig[]={0x80,0xB9,0xE8,0x02,0x00,0x00,0x00,0x75,0x20,0xF3,0x0F,0x58,0x89,0xF8,0x02,0x00,0x00,0xF3,0x0F,0x5D};
const unsigned char kNodePosSig[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x8B,0x91,0xF0,0x00,0x00,0x00,0x48,0x8B,0x48};
using NotifyBoxFn=void(__fastcall*)(void*,std::int32_t,std::int32_t,void*);
using ApplyBoxFn=void(__fastcall*)(void*,void*,std::int32_t,float);
using HealHumanFn=void(__fastcall*)(void*,float);
using NodePosFn=const float*(__fastcall*)(const void*);
bool boxesOk=false;

struct SweepBox { void* unit; float pos[3]; int kind; };
constexpr int kSweepTops=16;
struct Sweep {
    bool on,held,logged;
    ObjRef top[kSweepTops];   // the squads sent (the map's selection; none: the player's recruited squads)
    int tops;
    ULONGLONG until,frame;
    int taken,left;
    ULONGLONG endedAt;    // wall clock: the HUD's closing line
};
Sweep sweep{};
SRWLOCK sweepLock=SRWLOCK_INIT;

void* DropManager() noexcept {
    void* const m=At<void*>(image,kDropManager);
    return m && Readable(m,kBoxList+0x10) ? m : nullptr;
}

// The boxes on the ground (not taken), at most `most`: their Unit, position (the model's, as Collect reads it) and kind.
int Boxes(SweepBox* out,int most) noexcept {
    unsigned char* const m=static_cast<unsigned char*>(DropManager());
    if(!m)return 0;
    const auto head=At<unsigned char*>(m,kBoxList);
    if(!Readable(head,0x20))return 0;
    int n=0,guard=0;
    for(auto node=At<unsigned char*>(head,0);node && node!=head && n<most && guard<kMaxBoxes*2;node=At<unsigned char*>(node,0),++guard) {
        if(!Readable(node,0x20))break;
        auto u=At<unsigned char*>(node,kBoxNodeUnit);
        if(!Readable(u,kBoxId+sizeof(std::int32_t)) || At<const void*>(u,0)!=image+kBoxVtable || u[kBoxTaken])continue;
        const int kind=At<std::int32_t>(u,kBoxKind);
        const void* const model=At<const void*>(u,kBoxModel);
        if(kind<0 || kind>3 || !model)continue;
        const float* p=reinterpret_cast<NodePosFn>(image+kNodePos)(model);
        if(!p || !std::isfinite(p[0]+p[1]+p[2]))continue;
        out[n++]=SweepBox{u,{p[0],p[1],p[2]},kind};
    }
    return n;
}

void EndSweep(const char* why) noexcept {
    if(!sweep.on)return;
    AcquireSRWLockExclusive(&sweepLock);
    sweep.on=false;sweep.endedAt=GetTickCount64();
    ReleaseSRWLockExclusive(&sweepLock);
    Log("NPCAI box sweep over (%s): %d taken",why,sweep.taken);
}

void InstallBoxes() noexcept {
    __try {
        boxesOk=Matches(kNotifyBox,kNotifyBoxSig,sizeof(kNotifyBoxSig)) && Matches(kApplyBox,kApplyBoxSig,sizeof(kApplyBoxSig)) &&
                Matches(kHealHuman,kHealHumanSig,sizeof(kHealHumanSig)) &&
                Matches(kNodePos,kNodePosSig,sizeof(kNodePosSig));
    } __except(EXCEPTION_EXECUTE_HANDLER){boxesOk=false;}
    if(!boxesOk)Log("NPCAI the item boxes' code is not as docs/re/itembox-re.md reads it: no box sweep");
}

void ResetSweep() noexcept {
    AcquireSRWLockExclusive(&sweepLock);
    sweep.on=false;sweep.held=false;sweep.taken=sweep.left=0;sweep.endedAt=0;
    ReleaseSRWLockExclusive(&sweepLock);
}

// The player's choice of health boxes this session: the ini's NpcPickupHealth until the map's switch flips it.
int healthPick=-1;
bool PickupHealth() noexcept { return healthPick<0 ? Cfg().npcPickupHealth : healthPick!=0; }

// Starts the sweep: the squads whose tops are `tops` (`n` 0: the player's recruited squads with no order).
void StartSweep(const void* const* tops,int n,const char* by) noexcept {
    const Config& c=Cfg();
    if(!boxesOk) {
        if(!sweep.logged){sweep.logged=true;Log("NPCAI box sweep: the item boxes are not as docs/re/itembox-re.md reads them: off");}
        return;
    }
    ObjRef selected[kSweepTops];int count=0;
    for(int i=0;i<n && count<kSweepTops;++i)if(tops[i])selected[count++]=ObjRef::Of(tops[i]);
    AcquireSRWLockExclusive(&sweepLock);
    sweep.on=true;sweep.taken=0;sweep.left=0;sweep.endedAt=0;
    sweep.until=GameMs()+static_cast<ULONGLONG>(c.npcPickupSec*1000.0f);
    sweep.tops=count;
    for(int i=0;i<count;++i)sweep.top[i]=selected[i];
    ReleaseSRWLockExclusive(&sweepLock);
    Log("NPCAI box sweep (%s): %s out for the boxes within %.0f m (health boxes %s)",by,sweep.tops ? "the selected squads" : "the recruited squads",
        c.npcPickupRange,PickupHealth() && !InSession() ? "too, for the hurt" : "left alone");
}

// The soldiers the sweep sends (on foot): its squads' when it was given some, else the march's roster.
int SweepRoster(ULONGLONG ms,const void** out,int most) noexcept {
    int n=0;
    if(!sweep.tops) {
        MarchRoster(ms);
        for(int i=0;i<march.n && n<most;++i)out[n++]=march.member[i];
        return n;
    }
    for(int i=0;i<sweep.tops;++i) {
        auto t=static_cast<unsigned char*>(const_cast<void*>(sweep.top[i].obj));
        if(!sweep.top[i].Is(t) || t[kDead])continue;
        const Squad* q=FindSquad(t);
        if(!q || !Live(*q,ms) || q->dismissed || TopNpc(t)!=t || npc::Scripted(ControlOf(t,RootLeader(t))))continue;
        const unsigned char* const root=RootLeader(t);
        if(InSession() && root && IsAnyPlayer(root) && !LocalPlayerSoldier(root))continue;
        unsigned char* m[kMaxSquad];
        const int k=Members(t,m,kMaxSquad);
        for(int j=0;j<k && n<most;++j)
            if(HumanOnFoot(m[j]) && IsOnlineAuthority(m[j]) && !npc::Scripted(ControlOf(m[j],RootLeader(m[j]))))out[n++]=m[j];
    }
    return n;
}

void SweepFrame() noexcept {
    const Config& c=Cfg();
    unsigned char* const me=PlayerHuman();
    const bool down=c.npcPickupKey>0 && me && HumanOnFoot(me) && KeyHeld(c.npcPickupKey);
    const ULONGLONG ms=GameMs();
    if(down && !sweep.held && !MapHoldsKeys()) {
        if(sweep.on)EndSweep("called back by the key");
        else StartSweep(nullptr,0,"the key");
    }
    sweep.held=down;
    if(!sweep.on)return;
    if(!me || !world.player){EndSweep("the player is gone");return;}
    if(ms>=sweep.until){EndSweep("its time is up");return;}
    SweepBox boxes[kMaxBoxes];
    const int nb=Boxes(boxes,kMaxBoxes);
    const void* who[32];
    const int np=SweepRoster(ms,who,32);
    npc::pickup::Box b[kMaxBoxes];
    for(int i=0;i<nb;++i){std::memcpy(b[i].pos,boxes[i].pos,12);b[i].kind=boxes[i].kind;}
    npc::pickup::Picker p[32];
    for(int i=0;i<np;++i) {
        auto h=static_cast<const unsigned char*>(who[i]);
        std::memcpy(p[i].pos,Pos(h),12);
        p[i].hp=At<float>(h,kHumanHp);p[i].hpMax=At<float>(h,kHumanHpMax);
    }
    npc::pickup::Rules r{PickupHealth(),InSession(),c.npcPickupRange,{world.playerAt[0],world.playerAt[1],world.playerAt[2]}};
    int out[32];
    const int given=npc::pickup::Assign(b,nb,p,np,r,out);
    int left=0;
    for(int i=0;i<nb;++i)for(int k=0;k<np;++k)if(npc::pickup::Takes(b[i],p[k],r)){++left;break;}
    AcquireSRWLockExclusive(&sweepLock);sweep.left=left;ReleaseSRWLockExclusive(&sweepLock);
    if(!given){EndSweep(np ? "no box left within reach" : "no soldier to send");return;}
    for(int k=0;k<np;++k) {
        if(out[k]<0)continue;
        Soldier* s=Entry(static_cast<const unsigned char*>(who[k]),ms);
        if(!s)continue;
        const SweepBox& x=boxes[out[k]];
        s->pickUnit=x.unit;std::memcpy(s->pickPos,x.pos,12);s->pickKind=x.kind;s->pickFrame=GameFrame();
    }
}

// The box still lying where the sweep saw it this frame (not taken since): its current position.
bool BoxStill(const void* unit,float* at4) noexcept {
    SweepBox boxes[kMaxBoxes];
    const int n=Boxes(boxes,kMaxBoxes);
    for(int i=0;i<n;++i) {
        if(boxes[i].unit!=unit)continue;
        const float* p=reinterpret_cast<NodePosFn>(image+kNodePos)(At<const void*>(static_cast<const unsigned char*>(unit),kBoxModel));
        std::memcpy(at4,p,16);
        return true;
    }
    return false;
}

// A dropped box's centre is not necessarily a foot point. The walking target
// must be ground inside its 3D pickup sphere; collecting still checks the box.
void MoveToBox(unsigned char* h,const float* pos,const float* box,ULONGLONG ms) noexcept {
    const float top[3]={box[0],box[1]+0.1f,box[2]},bottom[3]={box[0],box[1]-npc::pickup::kReach,box[2]};
    float at[3];
    if(MapFloorRay(top,bottom,at)<0.0f || !std::isfinite(at[1]) || npc::Dist(at,box)>npc::pickup::kReach){Stand(h);return;}
    MoveTo(h,pos,at,0.2f,ms);
}

// Runs to its box and takes it there; false when the box is gone (someone took it): the soldier's other moves then.
bool PickUp(Soldier& s,unsigned char* h,const float* pos,ULONGLONG ms) noexcept {
    if(!sweep.on || !IsOnlineAuthority(h) || h[kDead])return false;
    if(npc::Dist(pos,s.pickPos)>npc::pickup::kReach){MoveToBox(h,pos,s.pickPos,ms);return true;}
    alignas(16) float at[4];
    auto u=static_cast<unsigned char*>(s.pickUnit);
    if(!boxesOk || !BoxStill(u,at))return false;
    if(npc::Dist(pos,at)>npc::pickup::kReach){MoveToBox(h,pos,at,ms);return true;}
    s.pickUnit=nullptr;
    Stand(h);
    if(npc::pickup::IsHeal(s.pickKind)) {
        const float hpMax=At<float>(h,kHumanHpMax);
        if(!PickupHealth() || InSession() || !(At<float>(h,kHumanHp)<hpMax))return true;   // healed meanwhile: leave it
        u[kBoxTaken]=1;
        reinterpret_cast<HealHumanFn>(image+kHealHuman)(h,npc::pickup::HealShare(s.pickKind)*hpMax);
        AcquireSRWLockExclusive(&sweepLock);++sweep.taken;ReleaseSRWLockExclusive(&sweepLock);
        Log("NPCAI soldier %p took a health box: %.0f/%.0f",h,At<float>(h,kHumanHp),hpMax);
        return true;
    }
    unsigned char* const me=PlayerHuman();
    void* const m=DropManager();
    if(!me || !m || !At<const void*>(me,0x340))return true;
    reinterpret_cast<NotifyBoxFn>(image+kNotifyBox)(m,At<std::int32_t>(u,kBoxId),s.pickKind,me);
    reinterpret_cast<ApplyBoxFn>(image+kApplyBox)(m,me,s.pickKind,0.0f);
    u[kBoxTaken]=1;   // Notify/Apply do not take a Unit pointer; deletion is deferred to the manager's update
    AcquireSRWLockExclusive(&sweepLock);++sweep.taken;ReleaseSRWLockExclusive(&sweepLock);
    Log("NPCAI soldier %p brought in a %s box",h,s.pickKind==npc::pickup::kWeapon ? "weapon" : "armour");
    return true;
}

// `top`'s members walking to a seat stop (`onlyTo`: only those walking to that vehicle's).
int CancelBoarding(unsigned char* top,const void* onlyTo=nullptr) noexcept {
    unsigned char* members[kMaxSquad];
    const int n=Members(top,members,kMaxSquad);
    int cancelled=0;
    for(int i=0;i<n;++i)
        if(Soldier* s=FindSoldier(members[i]); s && s->boardV && (!onlyTo || s->boardV.Is(onlyTo))){s->boardV=ObjRef{};++cancelled;}
    return cancelled;
}

// The vehicle a squad boards: the one the player rides when it has a seat for them, else the nearest friendly vehicle
// within kBoardFar of the top with one.
constexpr float kBoardFar=150.0f;
bool Reserved(const unsigned char* v,unsigned seat,ULONGLONG ms,const void* except=nullptr) noexcept;
bool FriendlyVehicle(const unsigned char* v,const unsigned char* member) noexcept {
    const int team=At<int>(v,kTeam),soldier=At<int>(member,kTeam);
    return team==soldier || ((soldier==0 || soldier==kTeamFriend) && (team==0 || team==kTeamFriend || team==kTeamVehicle));
}
// Whether `v` is a vehicle a squad gets into at all (BOARD's, the map card's and this machine's pick alike: npcai.h
// NpcBoardable): one the plugin knows (crew.cpp KnownVehicle), alive, not a fighter (jet.cpp IsJet: its pilot's alone),
// with a seat some soldier's class fits. Not whether a seat is free now, nor whether this machine seats NPCs in it.
bool Boardable(const unsigned char* v) noexcept {
    if(!v || !stepobj::Reads(v,kSeatCount+8) || v[kDead] || !KnownVehicle(v) || IsJet(v) || aircraft::Dedicated(v))return false;
    auto* const seats=const_cast<unsigned char*>(v);
    for(unsigned seat=0;seat<SeatCount(seats) && seat<edf::kMaxSeats;++seat)
        if((At<std::uint32_t>(SeatAt(seats,seat),kSeatClass)&At<std::uint32_t>(SeatAt(seats,seat),kSeatEnable))!=0)return true;
    return false;
}
// A member BOARD seats in `v` (the same test for the card's count and the authority's pick): on foot, this machine's to
// seat, not a script's, not a support soldier held for its delivery, `v` friendly to it.
bool BoardsInto(const unsigned char* v,const unsigned char* h) noexcept {
    return HumanOnFoot(h) && !SupportSoldierHeld(h) && IsOnlineAuthority(h) && !npc::Scripted(ControlOf(h,RootLeader(h))) &&
           FriendlyVehicle(v,h);
}
// The seats of `v` the squad of `members` could take now: free, its class's, not walked to by another, the seat's
// riding point within kBoardFar of a member who boards (BoardsInto). `nearest`: that member's distance to the nearest.
// One predicate for both: the card greys BOARD by it (NpcBoardRoom) and BoardTarget picks by it.
// `reachMost`: how far from a member a seat is offered (kBoardFar; the auto ride's own transport: anywhere, transport.cpp).
int OpenSeats(unsigned char* v,unsigned char* const* members,int count,ULONGLONG ms,float* nearest=nullptr,float reachMost=kBoardFar) noexcept {
    if(nearest)*nearest=reachMost+1;
    if(!Boardable(v) || !OnlineMaySeatNpc(v))return 0;
    int room=0;
    for(unsigned seat=0;seat<SeatCount(v) && seat<edf::kMaxSeats;++seat) {
        float point[3],reach;
        if(!SeatPoint(v,seat,point,&reach) || !std::isfinite(reach) || reach<=0)continue;
        bool open=false;
        for(int m=0;m<count;++m) {
            auto* h=members[m];
            if(!BoardsInto(v,h) || !SeatTakes(v,seat,h) || Reserved(v,seat,ms,h))continue;
            const float distance=npc::Dist(Pos(h),point);
            if(distance>reachMost)continue;
            open=true;
            if(nearest && distance<*nearest)*nearest=distance;
        }
        room+=open ? 1 : 0;
    }
    return room;
}
float BoardDistance(unsigned char* v,unsigned char* const* members,int count,ULONGLONG ms) noexcept {
    float nearest=kBoardFar+1;
    return OpenSeats(v,members,count,ms,&nearest)>0 ? nearest : -1;
}
// `named`: the vehicle the player picked (BOARD's focus, command protocol v12: a selected vehicle with room, the one
// right clicked): that one alone, none when it has no seat for them (not another one nearby instead).
unsigned char* BoardTarget(unsigned char* top,const unsigned char* requester,ULONGLONG ms,bool* sawVehicle=nullptr,
                           unsigned char* named=nullptr) noexcept {
    unsigned char* members[kMaxSquad];const int count=Members(top,members,kMaxSquad);
    if(sawVehicle)*sawVehicle=false;
    if(named) {
        if(!Boardable(named))return nullptr;   // a fighter, a thing with no seat: no vehicle to get into
        if(sawVehicle)*sawVehicle=true;
        return BoardDistance(named,members,count,ms)>=0 ? named : nullptr;
    }
    if(requester && !HumanOnFoot(requester)) {
        auto* v=At<unsigned char*>(requester,kHumanRiding);
        if(v && stepobj::Reads(v,kSeatCount+8) && !v[kDead]) {
            if(sawVehicle)*sawVehicle=true;
            if(BoardDistance(v,members,count,ms)>=0)return v;
        }
    }
    unsigned char* best=nullptr;float bestD=kBoardFar+1;
    const auto consider=[&](const void* candidate) {
        auto* object=static_cast<unsigned char*>(const_cast<void*>(candidate));
        if(!Boardable(object))return;
        if(sawVehicle)*sawVehicle=true;
        const float distance=BoardDistance(object,members,count,ms);
        if(distance>=0 && distance<bestD){best=object;bestD=distance;}
    };
    for(int i=0;i<world.friends;++i)consider(world.frObject[i]);
    for(int i=0;i<world.nobodys;++i)consider(world.nobody[i]);   // the empty ones (team 5): FriendlyVehicle takes them
    return best;
}

// Pending walkers reserve their seats across squads and automatic recruitment. Stale/dead/reused
// soldiers cannot reserve a seat, and a seat occupied before arrival cancels the pending order.
bool Reserved(const unsigned char* v,unsigned seat,ULONGLONG ms,const void* except) noexcept {
    return boardingOrders.Any(v,[&](const Soldier& s) noexcept {
        return s.ref.obj!=except && s.boardV.Is(v) && s.boardSeat==static_cast<int>(seat) && ms-s.boardAt<=kBoardMs &&
               stepobj::Reads(s.ref.obj,kDead+1) && s.ref.Is(s.ref.obj) && !At<unsigned char>(s.ref.obj,kDead);
    });
}

int SeatPriority(const unsigned char* v,unsigned seat) noexcept {
    return seat==0 ? 0 : At<std::uint64_t>(SeatAt(const_cast<unsigned char*>(v),seat),kSeatWeaponCount)>0 ? 1 : 2;
}

// The index of `seat` among `v`'s seats (its role: SeatPriority), or the count when it is not one of them.
unsigned SeatIndex(unsigned char* v,const unsigned char* seat) noexcept {
    const unsigned n=SeatCount(v);
    for(unsigned k=0;k<n && k<edf::kMaxSeats;++k)if(SeatAt(v,k)==seat)return k;
    return n;
}

bool AssignBoard(unsigned char* v,unsigned char* h,ULONGLONG ms) noexcept {
    if(!HumanOnFoot(h) || SupportSoldierHeld(h) || !IsOnlineAuthority(h) || !OnlineMaySeatNpc(v) ||
       npc::Scripted(ControlOf(h,RootLeader(h))))return false;
    Soldier* const s=Entry(h,ms);
    if(!s)return false;
    if(s->boardV) return s->boardV.Is(v) && s->boardSeat>=0 && static_cast<unsigned>(s->boardSeat)<SeatCount(v) &&
        ms-s->boardAt<=kBoardMs && SeatTakes(v,static_cast<unsigned>(s->boardSeat),h);
    for(int priority=0;priority<3;++priority)for(unsigned k=0;k<SeatCount(v) && k<edf::kMaxSeats;++k) {
        if(SeatPriority(v,k)!=priority || Reserved(v,k,ms,h) || !SeatTakes(v,k,h))continue;
        boardingOrders.Assign(*s,v,static_cast<int>(k),ms);
        if(Cfg().debug)Log("NPCAI soldier %p: board order v=%p seat %u",h,v,k);
        return true;
    }
    return false;
}

// `top`'s members on foot get seats of `v`, role by role in `roles` order and each the nearest free seat its class
// fits (ride_along.h Assign: test site #45 "NPC bu qiang zaiju, zidong fenpei"; before, the first free seat in member
// order, so the farthest member could take the seat beside the nearest one). The seats a walker of any squad is on its
// way to stay its own (Reserved); a member already walking to a seat of `v` keeps it and is counted. Assignment never
// creates a rider.
int BoardInto(unsigned char* v,unsigned char* top,ULONGLONG ms,const int* roles,int roleCount) noexcept {
    if(!v || !stepobj::Reads(v,kSeatCount+8) || v[kDead] || !OnlineMaySeatNpc(v))return 0;
    unsigned char* m[kMaxSquad];
    const int n=Members(top,m,kMaxSquad);
    static_assert(kMaxSquad<=ridealong::kMembersMost && edf::kMaxSeats<=static_cast<unsigned>(ridealong::kSeatsMost),"the offer holds a squad and a vehicle");
    ridealong::Offer o;
    const unsigned seats=SeatCount(v)<edf::kMaxSeats ? SeatCount(v) : edf::kMaxSeats;
    o.seats=static_cast<int>(seats);
    for(unsigned k=0;k<seats;++k)o.seat[k]=ridealong::Seat{SeatPriority(v,k),true};
    Soldier* who[kMaxSquad]{};
    int already=0;
    for(int i=0;i<n;++i) {
        unsigned char* const h=m[i];
        if(!HumanOnFoot(h) || SupportSoldierHeld(h) || !IsOnlineAuthority(h) || npc::Scripted(ControlOf(h,RootLeader(h))) ||
           !FriendlyVehicle(v,h))continue;
        Soldier* const s=Entry(h,ms);
        if(!s)continue;
        if(s->boardV) {   // on its way already: to a seat of this vehicle it is counted, to another's it is left to it
            already+=s->boardV.Is(v) && s->boardSeat>=0 && static_cast<unsigned>(s->boardSeat)<seats && ms-s->boardAt<=kBoardMs &&
                     SeatTakes(v,static_cast<unsigned>(s->boardSeat),h);
            continue;
        }
        who[i]=s;
        for(unsigned k=0;k<seats;++k) {
            if(!SeatTakes(v,k,h) || Reserved(v,k,ms,h))continue;
            float point[3],reach;
            if(!SeatPoint(v,k,point,&reach) || !std::isfinite(reach) || reach<=0)continue;
            o.fits[i][k]=true;o.distance[i][k]=npc::Dist(Pos(h),point);
        }
    }
    o.members=n;
    int seat[ridealong::kMembersMost];
    ridealong::Assign(o,roles,roleCount,seat);
    int given=0;
    for(int i=0;i<n;++i) {
        if(!who[i] || seat[i]<0)continue;
        Soldier& s=*who[i];
        boardingOrders.Assign(s,v,seat[i],ms);++given;
        if(Cfg().debug)Log("NPCAI soldier %p: board order v=%p seat %d (%.1f m)",m[i],v,seat[i],o.distance[i][seat[i]]);
    }
    return given+already;
}

// Driver first, then actual armed seats, then passengers. Assignment never creates a rider.
bool BoardSquad(unsigned char* top,ULONGLONG ms,const unsigned char* requester=nullptr,int* affected=nullptr,NpcCommandReason* why=nullptr,
                unsigned char** boarded=nullptr,unsigned char* named=nullptr) noexcept {
    bool saw=false;
    unsigned char* const v=BoardTarget(top,requester ? requester : PlayerHuman(),ms,&saw,named);
    if(boarded)*boarded=v;
    if(affected)*affected=0;
    if(why)*why=saw ? NpcCommandReason::noSeat : NpcCommandReason::noVehicle;
    if(!v){Log("NPCAI squad %p: no friendly vehicle with a seat for it within %.0f m",top,kBoardFar);return false;}
    unsigned char* m[kMaxSquad];
    const int n=Members(top,m,kMaxSquad);
    const int given=BoardInto(v,top,ms,ridealong::kBoardRoles,3);
    Log("NPCAI squad %p boards v=%p: %d of %d members have a seat",top,v,given,n);
    if(affected)*affected=given;
    if(given && why)*why=NpcCommandReason::none;
    return given>0;
}


// The riding members off (SeatKick: the get-off message, a real soldier lands and walks on; a dummy rider would die,
// so only soldiers are kicked): `all` every one (DISMOUNT ALL), else those on passenger seats (DISMOUNT: the driver and
// the gunners keep the vehicle going; mapcmd_logic.h LeavesSeat). Also cancels members still walking to a seat; false
// when neither applied.
// `param`: DISMOUNT ALL's choice (mapcmd_logic.h DismountLeaves: all but the driver, some classes' riders); `onlyIn`: only
// the riders of that vehicle (a squad riding along with its player gets out of the player's vehicle, not of another).
bool DismountSquad(unsigned char* top,int* affected=nullptr,bool all=true,std::uint32_t param=0,const unsigned char* onlyIn=nullptr) noexcept {
    const int cancelled=CancelBoarding(top,onlyIn);   // riding along: those still walking to that vehicle stop too
    unsigned char* m[kMaxSquad];
    const int n=Members(top,m,kMaxSquad);
    int off=0;
    for(int i=0;i<n;++i) {
        if(HumanOnFoot(m[i]) || !IsOnlineAuthority(m[i]) || npc::Scripted(ControlOf(m[i],RootLeader(m[i]))))continue;
        const auto v=At<unsigned char*>(m[i],kHumanRiding);
        const auto seat=At<unsigned char*>(m[i],kHumanSeat);
        if(!v || !seat || !Readable(seat,kSeatRiderCtrl+8) || At<const void*>(seat,kSeatRider)!=m[i])continue;
        if(onlyIn && v!=onlyIn)continue;
        if(!OnlineMaySeatNpc(v))continue;   // NPC riders come and go where they may be seated (online_authority.h)
        const unsigned k=SeatIndex(v,seat);
        if(k>=SeatCount(v) || !mapcmd::DismountLeaves(SeatPriority(v,k),all,param,SoldierClassIndex(m[i])))continue;
        reinterpret_cast<void(__fastcall*)(void*,void*)>(image+kSeatKick)(v,seat);
        AnnounceNpcDismount(m[i]);
        ++off;
    }
    Log("NPCAI squad %p dismounts (%s, choice 0x%X%s): %d off",top,all ? "all" : "passengers",param,onlyIn ? ", one vehicle" : "",off);
    if(affected)*affected=off+cancelled;
    return off>0 || cancelled>0;
}
}  // namespace

int NpcBoardCrew(unsigned char* v,unsigned char* const* humans,int count) noexcept {
    if(!ok || !rideOk || !Cfg().enabled || !Cfg().customNpcAi || !Cfg().npcBoarding || !v ||
       !stepobj::Reads(v,kDead+1) || v[kDead] || !humans || count<=0 || !OnlineMaySeatNpc(v))return 0;
    int assigned=0;
    const ULONGLONG ms=GameMs();
    for(int i=0;i<count;++i) {
        auto* h=humans[i];
        if(!IsSoldierClass(h) || IsAnyPlayer(h) || h[kDead])continue;
        const auto team=At<std::int32_t>(v,kTeam),theirTeam=At<std::int32_t>(h,kTeam);
        if(theirTeam!=team && !(theirTeam==kTeamFriend && (team==0 || team==kTeamVehicle)))continue;
        assigned+=AssignBoard(v,h,ms);
    }
    return assigned;
}

// A support aircraft created in the air (support_dispatch.cpp): its new real crew, made inside it in the same frame, take
// their seats at once through the stock RideVehicle (no walk: they start aboard; never RideAi, no Dummy). Done on every
// machine for its own copies before they are registered, so no native ride event crosses the network before peers
// know the objects. The first soldier takes the driver's seat. Returns how many are seated.
int NpcSeatCrewNow(unsigned char* v,unsigned char* const* humans,int count) noexcept {
    if(!ok || !rideOk || !Cfg().enabled || !v || !stepobj::Reads(v,kSeatCount+8) || v[kDead] || !humans || count<=0 ||
       !OnlineMaySeatNpc(v))return 0;
    auto* ctrl=At<unsigned char*>(v,kSelfCtrl);
    if(!ctrl || At<std::int32_t>(ctrl,8)<=0)return 0;
    int seated=0;
    for(int i=0;i<count;++i) {
        auto* h=humans[i];
        if(!IsSoldierClass(h) || IsAnyPlayer(h) || h[kDead])continue;
        int seat=-1;
        for(unsigned k=0;k<SeatCount(v) && seat<0;++k)if(SeatTakes(v,k,h))seat=static_cast<int>(k);
        if(seat<0 || (seat==0 && !PrepareNpcVehicle(v,true)))continue;
        _InterlockedIncrement(reinterpret_cast<volatile long*>(ctrl+8));
        SharedRef ref{v,ctrl};
        reinterpret_cast<RideFn>(image+kRideVehicle)(h,&ref,seat);
        if(At<const void*>(SeatAt(v,static_cast<unsigned>(seat)),kSeatRider)!=h)continue;
        ++seated;
        // Created aboard: no boarding. The vehicle takes the seat as held from the start, so neither its seat scan
        // nor RideVehicle's own change leaves a boarding sound to play (seat_events.h; the user, 2026-10-09:
        // "来支援的时候会有上车声音", "上车声是原版的上载具声音"). A soldier who walks aboard (NpcBoardCrew) still sounds.
        if(seatEventsOk && Readable(v+seatevt::kShift,12)) {
            auto& mask=*reinterpret_cast<std::uint16_t*>(v+seatevt::kMask);
            mask=seatevt::Quiet(mask,At<std::uint32_t>(v,seatevt::kShift),static_cast<unsigned>(seat));
        }
    }
    return seated;
}

// Recruit only real, already registered soldiers from the world's friendly roster. A request is
// asynchronous: they walk to the native entry point and RideVehicle consumes its shared_ptr there.
bool NpcRequestCrew(unsigned char* v,bool /*spawned*/) noexcept {
    if(!ok || !rideOk || !Cfg().enabled || !Cfg().customNpcAi || !Cfg().npcBoarding || !v ||
       !stepobj::Reads(v,kDead+1) || v[kDead] || !OnlineMaySeatNpc(v))return false;
    const ULONGLONG ms=GameMs();
    if(boardingOrders.Any(v,[&](const Soldier& s) noexcept {return s.boardV.Is(v) && ms-s.boardAt<=kBoardMs;}))return true;
    if(world.frame!=GameFrame())Gather(At<std::int32_t>(v,kTeam)==kTeamVehicle ? player.team : At<std::int32_t>(v,kTeam));
    int given=0;
    for(int i=0;i<world.friends;++i) {
        auto* const h=static_cast<unsigned char*>(const_cast<void*>(world.frObject[i]));
        if(!IsSoldierClass(h) || IsAnyPlayer(h) || h[kDead] || npc::Dist(Pos(h),Pos(v))>kBoardFar)continue;
        given+=AssignBoard(v,h,ms);
    }
    if(given)Log("CREW v=%p: %d existing soldiers walking to their seats",v,given);
    return given>0;
}

bool NpcCanYieldSeat(const unsigned char* seat) noexcept {
    if(!seat || SeatRider(seat)!=Rider::other)return false;
    auto* h=At<unsigned char*>(seat,kSeatRider);
    return IsSoldierClass(h) && !IsAnyPlayer(h) && !h[kDead] && IsOnlineAuthority(h) &&
        !npc::Scripted(ControlOf(h,RootLeader(h)));
}

bool NpcMoveSeat(unsigned char* v,unsigned from,int to) noexcept {
    auto* seat=SeatAt(v,from);
    if(!rideOk || !NpcCanYieldSeat(seat) || !OnlineMaySeatNpc(v))return false;
    auto* h=At<unsigned char*>(seat,kSeatRider);
    if(to<0) {
        reinterpret_cast<void(__fastcall*)(void*,void*)>(image+kSeatKick)(v,seat);
        if(SeatRider(seat)==Rider::none)AnnounceNpcDismount(h);
        return SeatRider(seat)==Rider::none;
    }
    if(static_cast<unsigned>(to)>=SeatCount(v) || !SeatTakes(v,static_cast<unsigned>(to),h))return false;
    auto* ctrl=At<unsigned char*>(v,kSelfCtrl);
    if(!ctrl || At<std::int32_t>(ctrl,8)<=0 || (to==0 && !PrepareNpcVehicle(v,false)))return false;
    _InterlockedIncrement(reinterpret_cast<volatile long*>(ctrl+8));
    SharedRef ref{v,ctrl};
    reinterpret_cast<RideFn>(image+kRideVehicle)(h,&ref,to);
    const bool moved=SeatRider(seat)==Rider::none && At<const void*>(SeatAt(v,static_cast<unsigned>(to)),kSeatRider)==h;
    if(!moved)return false;
    // A mission AI vehicle's own crew moved aside (crew.cpp Bump / MoveRider): no boarding sound, the same Quiet the
    // peer's RemoteRide writes after this ride's announcement, so every machine hears this seat change alike.
    if(MissionCrewAboard(v,h))QuietRide(v,h);
    AnnounceNpcBoarding(h);
    return true;
}

void SetNpcMissionCrew(NpcMissionCrewFn judge) noexcept {missionCrewJudge=judge;}

bool NpcRestoreMissionSeat(unsigned char* v,unsigned char* h) noexcept {
    if(!rideOk || !v || !IsSoldierClass(h) || IsAnyPlayer(h) || h[kDead] ||
       !OnlineMaySeatNpc(v) || !IsOnlineAuthority(h) || At<const void*>(h,kHumanRiding)!=v)return false;
    const auto* current=At<const unsigned char*>(h,kHumanSeat);
    for(unsigned i=0;i<SeatCount(v);++i) {
        auto* seat=SeatAt(v,i);
        // Never dereference an old seat pointer after a reallocation. Same-seat RideVehicle still
        // calls SeatRide before its early return, so it can repair a cleared snapshot seat in place.
        if(seat!=current || !SeatTakes(v,i,h))continue;
        auto* ctrl=At<unsigned char*>(v,kSelfCtrl);
        if(!ctrl || At<std::int32_t>(ctrl,8)<=0)return false;
        _InterlockedIncrement(reinterpret_cast<volatile long*>(ctrl+8));
        SharedRef ref{v,ctrl};reinterpret_cast<RideFn>(image+kRideVehicle)(h,&ref,static_cast<int>(i));
        if(At<const void*>(seat,kSeatRider)!=h)return false;
        QuietRide(v,h);   // back in the seat it held: no boarding
        AnnounceNpcBoarding(h);return true;
    }
    return false;
}

bool NpcReleaseVehicleCrew(unsigned char* v) noexcept {
    if(!v || !stepobj::Reads(v,kSeatCount+8) || !OnlineMaySeatNpc(v))return false;
    bool released=false;
    for(unsigned i=0;i<SeatCount(v);++i)
        if(NpcCanYieldSeat(SeatAt(v,i)))released=NpcMoveSeat(v,i,-1) || released;
    return released;
}

bool NpcInSeat(const unsigned char* seat) noexcept {
    if(!seat)return false;
    const Rider who=SeatRider(seat);
    if(who==Rider::dummy)return true; // original mission-script crew, never fabricated here
    return who==Rider::other && LiveNpcRider(seat);
}

bool NpcDriver(const unsigned char* v) noexcept {
    return v && SeatCount(v)>0 && NpcInSeat(SeatAt(const_cast<unsigned char*>(v),0));
}

// An order to a squad (§6.2): guard / engage / release change what its members work round; follow / recruit make it the
// player's (the stock SetFollow, as the stock recruit does), refused during its dismissal's cooldown; dismiss lets go a
// recruited squad where it stands and starts the cooldown (+0x540 cleared meanwhile, or the stock would take it back at
// once). The squads of a mission script take none (§4.3).
bool NpcSquadSuccessor(const ObjRef& old,ObjRef* now) noexcept {
    if(!old.obj || !now)return false;
    const ULONGLONG ms=GameMs();
    ObjRef at=old;bool found=false;
    for(int hop=0;hop<4;++hop) {   // a new leader dead too: its own hand-over (newest first)
        // The newest hand-over of this top; another object's at its address (rare): the older ones, newest first.
        const Handover* hit=nullptr;
        if(const int i=handoverIndex.Find(at.obj);i>=handoverFirst) {
            const Handover& h=handovers[static_cast<std::size_t>(i-handoverFirst)];
            if(h.old.ctrl==at.ctrl)hit=&h;
            else for(std::size_t k=handovers.size();k-- && !hit;)
                if(handovers[k].old.obj==at.obj && handovers[k].old.ctrl==at.ctrl)hit=&handovers[k];
        }
        if(!hit || ms-hit->at>kHandoverMs)break;
        at=hit->now;found=true;
    }
    if(found)*now=at;
    return found;
}

// A squad's members by identity (mapcmd_logic.h UnitRef): its top and its followers down the tree, at most `most`.
int NpcSquadMembers(const void* top,ObjRef* out,int most) noexcept {
    if(!top || !out || most<=0)return 0;
    __try {
        auto* t=static_cast<unsigned char*>(const_cast<void*>(top));
        if(!stepobj::Reads(t,kDead+1) || t[kDead] || !IsSoldierClass(t))return 0;
        unsigned char* m[kMaxSquad];
        const int n=Members(t,m,kMaxSquad);
        int k=0;
        for(int i=0;i<n && k<most;++i)if(m[i] && !m[i][kDead])out[k++]=ObjRef::Of(m[i]);
        return k;
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
float NpcOrderReach() noexcept { return PointArrive(npc::formation::Shape::stock); }
int NpcPathPoints(const void* human,float* out,int most,bool* onNavmesh) noexcept {
    const Soldier* const s=FindSoldier(human);
    if(!s || !out || !onNavmesh || most<=0)return 0;
    *onNavmesh=s->navmeshWalk.usedLast;
    const auto h=static_cast<const unsigned char*>(human);
    if(*onNavmesh)return navmesh::PathAhead(h,Pos(h),out,most);
    const npc::navigation::State& r=s->navigation;
    int k=0;
    for(int i=(std::max)(r.cursor,0);i<r.length && k<most;++i,++k) {
        out[k*3]=r.path[i].x;out[k*3+1]=r.path[i].y;out[k*3+2]=r.path[i].z;
    }
    return k;
}
bool NpcRouteOf(const void* human,NpcRoute* out) noexcept {
    const Soldier* const s=FindSoldier(human);
    if(!s || !out)return false;
    const npc::navmesh::Track& t=s->navmeshWalk;
    *out={t.agent ? navmesh::PathName(t.path) : "unasked",t.changedGround,t.searches};
    return true;
}
// The top of a living member's squad now (the native follow tree, which a guest replicates: the host's hand-over seen
// there too). False when `member` is dead, gone or another object at its address.
bool NpcSquadTopOf(const ObjRef& member,ObjRef* top) noexcept {
    if(!member.obj || !top)return false;
    __try {
        auto* h=static_cast<unsigned char*>(const_cast<void*>(member.obj));
        if(!stepobj::Reads(h,kLeader+8) || !stepobj::Reads(h,kSelfCtrl+8) || !member.Is(h) || h[kDead] || !IsSoldierClass(h))return false;
        unsigned char* const t=TopNpc(h);
        if(!t || t[kDead])return false;
        *top=ObjRef::Of(t);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// A guarding squad's defence (the shape from the map's formation menu or T's cycle): the shape, -1 when it guards
// nothing, -2 when it takes no orders or `shape` is no defence (formation.h kGuard).
Squad* GuardingSquad(const void* leader,int* why) noexcept {
    *why=-2;
    if(!ok || !Cfg().enabled || !Cfg().customNpcAi)return nullptr;
    Squad* const q=FindSquad(leader);
    // Online only the squad's authority keeps its defence (the order reaches it as Order::formation, v7).
    if(!q || npc::Scripted(q->control) || (InSession() && !IsOnlineAuthority(q->top.obj)))return nullptr;
    *why=-1;
    return mapcmd::PointOrder(Exec(*q).order) ? q : nullptr;   // the player's guard / move, or its own goal's hold
}
int SetGuardFormation(const void* leader,int shape) noexcept {
    int why;
    Squad* const q=GuardingSquad(leader,&why);
    if(!q)return why;
    const npc::formation::Shape s=npc::formation::FromInt(shape);
    if(!npc::formation::GuardShape(s) || static_cast<int>(s)!=shape)return -2;
    q->guardShape=s;
    Log("NPCAI squad %p guard formation: %s",leader,npc::formation::Name(q->guardShape));
    return static_cast<int>(q->guardShape);
}
int CycleGuardFormation(const void* leader) noexcept {
    int why;
    const Squad* const q=GuardingSquad(leader,&why);
    return q ? SetGuardFormation(leader,static_cast<int>(npc::formation::Next(q->guardShape,true))) : why;
}
int NpcGuardShape(const void* leader) noexcept {
    const Squad* const q=FindSquad(leader);
    return q && !npc::Scripted(q->control) ? static_cast<int>(q->guardShape) : -1;
}

// The march of the player's recruited squads: `shape` (formation.h kMarch), the shape now; -2 when it is no march.
int SetMarchFormation(int shape) noexcept {
    const npc::formation::Shape s=npc::formation::FromInt(shape);
    if(!npc::formation::MarchShape(s) || static_cast<int>(s)!=shape)return -2;
    SetMarchShape(s,"the map");
    return static_cast<int>(s);
}
int CycleMarchFormation() noexcept {
    return SetMarchFormation(static_cast<int>(npc::formation::Next(MarchShape(),false)));
}

constexpr ULONGLONG kSweepEndMs=3000;
bool PlayerSweepCue(SweepCue* out) noexcept {
    AcquireSRWLockShared(&sweepLock);
    const SweepCue c{sweep.on,sweep.left,sweep.taken,Cfg().npcPickupKey};
    const ULONGLONG ended=sweep.endedAt;
    ReleaseSRWLockShared(&sweepLock);
    if(!c.on && (!ended || GetTickCount64()-ended>kSweepEndMs))return false;
    *out=c;
    return true;
}

bool NpcSweepToggle(const void* const* tops,int n) noexcept {
    if(!ok || !Cfg().enabled || !Cfg().customNpcAi)return false;
    if(sweep.on){EndSweep("called back from the map");return false;}
    StartSweep(tops,n,"the map");
    return sweep.on;
}
bool NpcSweepOn() noexcept { return sweep.on; }
bool NpcBoardingOn() noexcept { return ok && Cfg().customNpcAi && Cfg().npcBoarding && rideOk; }
void NpcSeatRoster(const void* vehicle,std::uint8_t (&counts)[5]) noexcept {
    std::memset(counts,0,sizeof(counts));
    auto* const v=static_cast<unsigned char*>(const_cast<void*>(vehicle));
    if(!stepobj::Reads(v,kSeatCount+8) || v[kDead])return;
    const unsigned n=SeatCount(v);
    for(unsigned i=0;i<n;++i) {
        auto* const seat=SeatAt(v,i);
        if(!stepobj::Reads(seat,kSeatRiderCtrl+8) || SeatRider(seat)!=Rider::other)continue;
        const auto* const h=At<const unsigned char*>(seat,kSeatRider);
        if(!stepobj::Reads(h,kHumanRiding+8) || !IsSoldierClassLive(h) || h[kDead] || IsAnyPlayer(h) ||
           At<const void*>(h,kHumanSeat)!=seat || At<const void*>(h,kHumanRiding)!=v)continue;
        const int cls=SoldierClassIndex(h);
        ++counts[cls>=0 && cls<4 ? cls : 4];
    }
}
bool NpcBoardable(const void* vehicle) noexcept {
    __try {return Boardable(static_cast<const unsigned char*>(vehicle));} __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
int NpcBoardRoom(const void* leader,const void* vehicle) noexcept {
    if(!NpcBoardingOn() || !leader)return 0;
    __try {
        auto* top=static_cast<unsigned char*>(const_cast<void*>(leader));
        constexpr std::size_t kTopNeed=(kDead+1)>(kPosition+12) ? (kDead+1) : (kPosition+12);
        if(!Readable(top,kTopNeed) || top[kDead])return 0;
        unsigned char* members[kMaxSquad];const int count=Members(top,members,kMaxSquad);
        const ULONGLONG ms=GameMs();
        if(vehicle)return OpenSeats(static_cast<unsigned char*>(const_cast<void*>(vehicle)),members,count,ms);
        // As BoardTarget picks (the same seats: OpenSeats): the player's ride, else any friendly or empty vehicle near.
        int most=0;
        if(const unsigned char* me=PlayerHuman(); me && !HumanOnFoot(me))most=OpenSeats(At<unsigned char*>(me,kHumanRiding),members,count,ms);
        for(int i=0;i<world.friends && !most;++i)
            most=OpenSeats(static_cast<unsigned char*>(const_cast<void*>(world.frObject[i])),members,count,ms);
        for(int i=0;i<world.nobodys && !most;++i)
            most=OpenSeats(static_cast<unsigned char*>(const_cast<void*>(world.nobody[i])),members,count,ms);
        return most;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
int NpcAutoCarriers(const void* leader,const void* own,NpcCarrier* out,int most) noexcept {
    if(!NpcBoardingOn() || !leader || !out || most<=0)return 0;
    __try {
        auto* top=static_cast<unsigned char*>(const_cast<void*>(leader));
        constexpr std::size_t kTopNeed=(kDead+1)>(kPosition+12) ? (kDead+1) : (kPosition+12);
        if(!Readable(top,kTopNeed) || top[kDead])return 0;
        unsigned char* members[kMaxSquad];const int count=Members(top,members,kMaxSquad);
        int going=0;
        for(int i=0;i<count;++i)
            if(HumanOnFoot(members[i]) && !SupportSoldierHeld(members[i]) && IsOnlineAuthority(members[i]) &&
               !npc::Scripted(ControlOf(members[i],RootLeader(members[i]))))++going;
        if(going<=0)return 0;
        const ULONGLONG ms=GameMs();
        int n=0;
        const auto consider=[&](const void* candidate,bool mine) {
            auto* v=static_cast<unsigned char*>(const_cast<void*>(candidate));
            if(n>=most || !Boardable(v))return;
            for(int k=0;k<n;++k)if(out[k].vehicle==v)return;
            const bool driven=NpcDriver(v);
            if(!mine)   // nobody's vehicle: empty, every seat (nobody's driver, passenger or gunner is taken from)
                for(unsigned seat=0;seat<SeatCount(v) && seat<edf::kMaxSeats;++seat)if(SeatRider(SeatAt(v,seat))!=Rider::none)return;
            if(!driven) {   // a member of theirs drives it
                bool drives=false;
                for(int i=0;i<count && !drives;++i)drives=BoardsInto(v,members[i]) && SeatTakes(v,0,members[i]);
                if(!drives)return;
            }
            float nearest=0.0f;
            const int room=OpenSeats(v,members,count,ms,&nearest,mine ? FLT_MAX : kBoardFar);
            if(room<going)return;
            out[n++]=NpcCarrier{v,room,going,driven};
        };
        if(own)consider(own,true);
        for(int i=0;i<world.nobodys;++i)consider(world.nobody[i],false);
        return n;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
bool NpcPickupHealthToggle() noexcept {
    healthPick=PickupHealth() ? 0 : 1;
    Log("NPCAI health boxes: %s (the map)",healthPick ? "hurt soldiers may take them" : "left for the player");
    return healthPick!=0;
}
bool NpcPickupHealthOn() noexcept { return PickupHealth(); }
int NpcMarchShape() noexcept { return static_cast<int>(MarchShape()); }

constexpr ULONGLONG kFormationCueMs=2500;
bool PlayerFormationCue(FormationCue* out) noexcept {
    AcquireSRWLockShared(&marchLock);
    const ULONGLONG at=march.changedAt;
    const int shape=static_cast<int>(march.shape);
    ReleaseSRWLockShared(&marchLock);
    if(!at || GetTickCount64()-at>kFormationCueMs)return false;
    out->shape=shape;out->key=Cfg().npcFormationKey;
    return true;
}

namespace {
void GuardOrder(Squad& q,const Command& c,const unsigned char* requester=nullptr) noexcept {
    q.cmd=c;q.cmdLead=npc::LeadOf(q.control);
    q.attackSeenFrame=q.attackHoldAt=q.attackShotAt=0;
    q.moveJudgedAt=0;q.moveRushes=true;
    float dir[3];const auto* me=requester ? requester : PlayerHuman();
    if(me && npc::HorizDir(Pos(me),c.at,dir)){q.guardFwd[0]=dir[0];q.guardFwd[1]=dir[2];}
    else{q.guardFwd[0]=0;q.guardFwd[1]=1;}
}
Squad* SupportRouteOwner(unsigned char* top) noexcept {
    if(!ok || !Cfg().enabled || !Cfg().customNpcAi || !followOk || !top ||
       !stepobj::Reads(top,kHumanVehicleCtrl+8) || !IsSoldierClass(top) || IsAnyPlayer(top) || top[kDead] ||
       !IsOnlineAuthority(top) || !HumanOnFoot(top) || TopNpc(top)!=top || SupportSoldierHeld(top))return nullptr;
    Squad* const q=FindSquad(top);
    if(!q || GameMs()-q->seen>kOrderSeenMs || !q->top.Is(top) || q->routeCancelled ||
       npc::Scripted(ControlOf(top,RootLeader(top))) || (!q->routeActive && q->cmd.order!=Order::none))return nullptr;
    return q;
}
}
bool NpcPrepareSquadRoute(unsigned char* leader,const float* waypoint,float arrivalRadius) noexcept {
    __try {
        Squad* const q=SupportRouteOwner(leader);
        if(!q || !waypoint || !std::isfinite(waypoint[0]+waypoint[1]+waypoint[2]) ||
           !std::isfinite(arrivalRadius) || arrivalRadius<=0 || arrivalRadius>10 || npc::Horiz(Pos(leader),waypoint)>32)return false;
        if(!q->routeActive)q->routeLead=npc::LeadOf(q->control);
        q->routeActive=true;q->routeArrival=arrivalRadius;std::memcpy(q->routePoint,waypoint,12);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool NpcFinishSquadRoute(unsigned char* leader,const float* destination) noexcept {
    __try {
        Squad* const q=SupportRouteOwner(leader);
        if(!q || !q->routeActive || !destination || !std::isfinite(destination[0]+destination[1]+destination[2]) ||
           npc::Horiz(Pos(leader),destination)>32)return false;
        // There: it holds the point as its own goal (it may go to help a pressed friend or regroup, and comes back), or
        // with goals off as a guard order.
        if(Cfg().npcGoals) {
            npcgoal::SetBase(q->goal,npcgoal::HoldBase(destination));q->goalLead=npc::LeadOf(q->control);q->goalLeadSet=true;
            npcmark::Assign(q->goalEscort,{});
        } else GuardOrder(*q,Command{Order::guard,{destination[0],destination[1],destination[2]}});
        q->routeActive=false;return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// --- The transports' primitives (npcai.h; transport.cpp) ---
namespace {
unsigned char* TransportTop(const void* top) noexcept {
    auto* t=static_cast<unsigned char*>(const_cast<void*>(top));
    return t && stepobj::Reads(t,kHumanVehicleCtrl+8) && !t[kDead] && IsSoldierClass(t) && !IsAnyPlayer(t) ? t : nullptr;
}
}  // namespace
bool NpcSquadSeats(const void* top,const void* vehicle,SquadSeats* out) noexcept {
    __try {
        auto* const t=TransportTop(top);
        if(!t || !out)return false;
        unsigned char* m[kMaxSquad];const int n=Members(t,m,kMaxSquad);
        SquadSeats seats{};
        for(int i=0;i<n;++i) {
            if(m[i][kDead])continue;
            ++seats.alive;
            if(HumanOnFoot(m[i])){++seats.onFoot;continue;}
            if(vehicle && At<const void*>(m[i],kHumanRiding)==vehicle) {
                ++seats.aboard;
                auto* v=const_cast<unsigned char*>(static_cast<const unsigned char*>(vehicle));
                const unsigned seat=SeatIndex(v,At<const unsigned char*>(m[i],kHumanSeat));
                if(seat<SeatCount(v) && SeatPriority(v,seat)<mapcmd::kSeatPassenger)++seats.crew;
            }
        }
        *out=seats;return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
int NpcSquadBoardVehicle(const void* top,unsigned char* vehicle) noexcept {
    __try {
        auto* const t=TransportTop(top);
        if(!t || !ok || !rideOk || !Cfg().npcBoarding || !vehicle || !stepobj::Reads(vehicle,kSeatCount+8) || vehicle[kDead] ||
           !OnlineMaySeatNpc(vehicle))return 0;
        return BoardInto(vehicle,t,GameMs(),ridealong::kBoardRoles,3);
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
// --- Riding along with the player (ride_along.h; test site #45) ---
// Once a frame (map.cpp, from the local player's pre-update, beside TransportTick: a get-off is a native seat kick, not
// done inside a soldier's Think). Every squad this machine runs that follows a player with no order of its own (online
// the host runs the guests' squads: their players' seats are read on the host as its RemoteRide puts them there).
void NpcRideAlongTick() noexcept {
    if(!ok || !rideOk || !Cfg().enabled || !Cfg().customNpcAi)return;
    const bool on=Cfg().npcBoarding && Cfg().npcRideAlong;
    const ULONGLONG ms=GameMs();
    __try {
        for(Squad& q:squads) {
            if(!Live(q,ms))continue;
            auto* const top=static_cast<unsigned char*>(const_cast<void*>(q.top.obj));
            if(!IsOnlineAuthority(top) || TopNpc(top)!=top)continue;
            const unsigned char* const root=RootLeader(top);
            const bool eligible=on && q.control==npc::Control::recruited && Exec(q).order==Order::none && !q.dismissed &&
                                root && IsAnyPlayer(root) && stepobj::Reads(root,kHumanRiding+8) && !root[kDead] && !TransportOf(top);
            unsigned char* now=nullptr;
            if(eligible && !HumanOnFoot(root)) {
                auto* const v=At<unsigned char*>(root,kHumanRiding);
                if(v && stepobj::Reads(v,kSeatCount+8) && !v[kDead])now=v;
            }
            const ridealong::Step step=ridealong::Advance(q.along,eligible,now,ms);
            if(step.left) {
                int off=0;
                DismountSquad(top,&off,true,0,static_cast<const unsigned char*>(step.left));
                Log("NPCAI squad %p: its player got out of v=%p, %d out with them",top,step.left,off);
            }
            if(step.act==ridealong::Act::board || step.act==ridealong::Act::leaveThenBoard) {
                const int given=BoardInto(now,top,ms,ridealong::kAlongRoles,2);
                if(step.act!=ridealong::Act::board || given)
                    Log("NPCAI squad %p: its player got into v=%p, %d member(s) given a seat (the rest walk on after them)",top,now,given);
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

// --- The first-time hint (ride_along.h HintStep) ---
namespace {
// The ini written off the game thread (loadout_store.cpp SaveIniFlag: a read and an atomic replace).
DWORD WINAPI WriteHintShown(void*) noexcept {
    Log(SaveIniFlag("CommandHintShown","1") ? "NPCAI command hint: shown, CommandHintShown=1 written" :
                                              "NPCAI command hint: the ini was not written");
    return 0;
}
// The nearest squad the map can command within kHintNear of `me`: one to recruit or `me`'s own, on foot (this machine's
// squads, and online the others' replicas the map lists).
const void* HintCandidate(const unsigned char* me,float* at) noexcept {
    const ULONGLONG ms=GameMs();
    const float* p=Pos(me);
    float best=ridealong::kHintNear;const void* who=nullptr;
    const auto consider=[&](const unsigned char* top,const float* pos) {
        const float d=npc::Dist(p,pos);
        if(d<best){best=d;who=top;std::memcpy(at,pos,12);}
    };
    for(const Squad& q:squads) {
        if(!Live(q,ms))continue;
        const auto* top=static_cast<const unsigned char*>(q.top.obj);
        if(!HumanOnFoot(top))continue;
        if(SquadRecruitable(q) || (q.control==npc::Control::recruited && RootLeader(top)==me))consider(top,Pos(top));
    }
    if(InSession()) {
        RefreshCommandSnapshots();
        for(int i=0;i<remoteSquadCount;++i) {
            const RemoteSquad& r=remoteSquads[static_cast<std::size_t>(i)];
            const auto* top=static_cast<const unsigned char*>(r.top.obj);
            if(!top || !stepobj::Reads(top,kHumanVehicleCtrl+8) || !r.top.Is(top) || top[kDead] || !HumanOnFoot(top))continue;
            if(r.control==npc::Control::free || (r.control==npc::Control::recruited && RootLeader(top)==me))consider(top,r.pos);
        }
    }
    return who;
}
}  // namespace
void NpcCommandHintFrame(const unsigned char* human,bool mapOpen) noexcept {
    hintOn=false;
    if(!ok || !Cfg().enabled || !Cfg().customNpcAi || !Cfg().map || !Cfg().mapKey || Cfg().commandHintShown)return;
    if(hint.done)return;
    __try {
        float at[3]{};
        const void* candidate=human && !human[kDead] && HumanOnFoot(human) && !mapOpen ? HintCandidate(human,at) : nullptr;
        // Over the squad it began on while that one is still there (at the head: the stock recruit mark's place).
        if(hint.showing && hint.who) {
            const auto* who=static_cast<const unsigned char*>(hint.who);
            if(stepobj::Reads(who,kHumanVehicleCtrl+8) && !who[kDead] && IsSoldierClass(who)){std::memcpy(at,Pos(who),12);candidate=who;}
        }
        bool finished=false;
        if(ridealong::HintStep(hint,candidate,GameMs(),&finished) && candidate) {
            hintOut=CommandHint{{at[0],at[1]+2.4f,at[2]},Cfg().mapKey,reinterpret_cast<std::uintptr_t>(candidate)};hintOn=!mapOpen;
        }
        if(finished)QueueUserWorkItem(&WriteHintShown,nullptr,WT_EXECUTEDEFAULT);
    } __except(EXCEPTION_EXECUTE_HANDLER){hintOn=false;}
}
bool NpcCommandHint(CommandHint* out) noexcept {
    if(!hintOn || !out)return false;
    *out=hintOut;return true;
}

int NpcSquadDisembark(const void* top,const unsigned char* vehicle) noexcept {
    __try {
        auto* const t=TransportTop(top);
        if(!t || !rideOk || !vehicle)return 0;
        int off=0;DismountSquad(t,&off,false,0,vehicle);return off;
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
bool NpcSquadSetOrder(const void* top,const mapcmd::Command& c,bool keepBoarding) noexcept {
    __try {
        auto* const t=TransportTop(top);
        if(!t || !ok)return false;
        Squad* const q=FindSquad(t);
        if(!q || !q->top.Is(t) || GameMs()-q->seen>kOrderSeenMs)return false;
        if(mapcmd::PointOrder(c.order)) {
            if(!std::isfinite(c.at[0]+c.at[1]+c.at[2]))return false;
            GuardOrder(*q,c);
        } else if(c.order==Order::none)q->cmd={};
        else return false;
        npcmark::Assign(q->commandFocus,{});
        q->routeActive=false;q->routeCancelled=true;
        if(!keepBoarding)CancelBoarding(t);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
namespace {
// The friendly side's lists (0 and kTeamFriend have the same enemies: Think's note) whichever of the two gathered them.
bool GoalSide(std::int32_t team) noexcept {
    const auto friendly=[](std::int32_t t) noexcept { return t==0 || t==kTeamFriend; };
    return team==player.team || (friendly(team) && friendly(player.team));
}
}  // namespace
bool CommanderGuardGoal(const unsigned char* requester,const void* top,const float* point) noexcept {
    if(!Cfg().npcGoals || !CommanderAvatar(requester))return false;
    return NpcSquadSetGoal(top,npcgoal::HoldBase(point),ObjRef{});
}

bool NpcSquadSetGoal(const void* top,const npcgoal::Base& base,const ObjRef& escort,const char** why) noexcept {
    const char* unused=nullptr;
    const char*& reason=why ? *why : unused;
    reason=nullptr;
    __try {
        auto* const t=TransportTop(top);
        if(!ok){reason="the NPC AI is not running";return false;}
        if(!t){reason="no squad top";return false;}
        if(!npcgoal::BaseValid(base)){reason="an invalid base";return false;}
        if(base.kind==npcgoal::Kind::escort && !npcmark::Alive(escort)){reason="its escorted unit is gone";return false;}
        if(!IsOnlineAuthority(t)){reason="another machine runs it";return false;}
        Squad* const q=FindSquad(t);
        if(!q || !q->top.Is(t)){reason="not a squad seen here";return false;}
        if(GameMs()-q->seen>kOrderSeenMs){reason="not seen lately";return false;}
        if(npc::Scripted(q->control)){reason="a script's squad";return false;}
        npcgoal::SetBase(q->goal,base);q->goalLead=npc::LeadOf(q->control);q->goalLeadSet=true;
        npcmark::Assign(q->goalEscort,base.kind==npcgoal::Kind::escort ? escort : ObjRef{});
        q->goalDriving=false;   // taken up afresh next frame (GoalFrame)
        Log("NPCAI squad %p: base goal %s (%u points)",t,npcgoal::Name(base.kind),base.n);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool NpcSquadGoalOf(const void* top,npcgoal::Goal* out,bool* drives) noexcept {
    const Squad* const q=FindSquad(top);
    if(!q || !out)return false;
    *out=q->goal.current;
    if(drives)*drives=Cfg().npcGoals && q->cmd.order==Order::none && !q->routeActive && q->goal.current.kind!=npcgoal::Kind::none;
    return true;
}
int NpcGoalFriends(npcgoal::Friend* out,int most) noexcept {
    if(!ok || !Cfg().enabled || !Cfg().customNpcAi || !out)return 0;
    __try {
        if(world.frame!=GameFrame())Gather(player.team);
        if(!GoalSide(world.team))return 0;
        GoalFriends(GameMs());
        int n=0;
        for(const auto& e:goalFriends)if(n<most)out[n++]=e.f;
        return n;
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
int NpcGoalGroups(const float* at,npcgoal::Group* out,int most,bool* engaged) noexcept {
    if(engaged)*engaged=false;
    if(!ok || !Cfg().enabled || !Cfg().customNpcAi || !at || !out)return 0;
    __try {
        if(world.frame!=GameFrame())Gather(player.team);
        if(!GoalSide(world.team))return 0;
        npc::Threat threats[kMaxThreats];
        const int n=ThreatsNear(at,npcgoal::kHuntRange,threats);
        float pos[kMaxThreats][3],weight[kMaxThreats];
        for(int i=0;i<n;++i){std::memcpy(pos[i],threats[i].pos,12);weight[i]=threats[i].radius;}
        const int g=npcgoal::Groups(pos,weight,n,at,out,most);
        const Enemy* nearest=NearestEnemy(at);
        if(engaged)*engaged=npcgoal::Engaged(out,g) || (nearest && npc::Horiz(at,nearest->aim)<=npcgoal::kEngageRange);
        return g;
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
const void* NpcSquadTopOf(const void* human) noexcept {
    __try {
        auto* h=static_cast<unsigned char*>(const_cast<void*>(human));
        if(!h || !stepobj::Reads(h,kHumanVehicleCtrl+8) || h[kDead] || !IsSoldierClass(h) || IsAnyPlayer(h))return nullptr;
        return TopNpc(h);
    } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}
int NpcSoldierClass(const void* human) noexcept {
    if(!human || !stepobj::Reads(human,8))return -1;
    for(int c=0;c<kClasses;++c)if(At<const void*>(human,0)==image+kSoldiers[c].vtable)return c;
    return -1;
}

namespace {
NpcCommandResult lastCommand{};
NpcCommandResult CommandResult(NpcCommandReason reason,unsigned affected=0) noexcept {
    lastCommand={reason,affected};return lastCommand;
}
bool CommandActor(const ObjRef& ref,bool playerActor) noexcept {
    const auto* h=static_cast<const unsigned char*>(ref.obj);
    return h && stepobj::Reads(h,kHumanVehicleCtrl+8) && ref.Is(h) && !h[kDead] && !(h[kObjectFlags]&4) &&
        IsSoldierClass(h) && (playerActor ? IsAnyPlayer(h) : !IsAnyPlayer(h));
}
struct CommandFocusCheck { ObjRef wanted;bool found=false;float at[3]{}; };
void SeeCommandFocus(void* context,const void* object,const float* aim) noexcept {
    auto& check=*static_cast<CommandFocusCheck*>(context);
    if(object==check.wanted.obj && stepobj::Reads(object,kSelfCtrl+8) && check.wanted.Is(object)) {
        check.found=true;std::memcpy(check.at,aim,12);
    }
}
}
NpcCommandResult LastNpcCommandResult() noexcept {return lastCommand;}
NpcCommandResult NpcMapCommandForRequester(const ObjRef& selected,const mapcmd::Command& c,
    const ObjRef& requester,const ObjRef& focus) noexcept {
    using Reason=NpcCommandReason;
    __try {
        if(IsSoldierClass(selected.obj))return NpcSquadCommandForRequester(selected,c,requester,focus);
        if(!ok || !Cfg().enabled || !Cfg().customNpcAi)return CommandResult(Reason::disabled);
        if(!CommandActor(requester,true))return CommandResult(Reason::invalidRequester);
        auto* v=static_cast<unsigned char*>(const_cast<void*>(selected.obj));
        if(!npcmark::Alive(selected) || !NpcDrivable(v) || !NpcDriver(v))return CommandResult(Reason::notFound);
        if(!IsOnlineAuthority(v))return CommandResult(Reason::notAuthority);
        const int vehicleTeam=At<int>(v,kTeam);
        if(vehicleTeam!=0 && vehicleTeam!=kTeamFriend && vehicleTeam!=kTeamVehicle)return CommandResult(Reason::notFriendly);
        if(At<const void*>(v,0x4A8))return CommandResult(Reason::scripted);
        auto* driver=At<unsigned char*>(SeatAt(v,0),kSeatRider);
        auto* top=TopNpc(driver);
        if(!top || !CommandActor(npcmark::Capture(top),false))return CommandResult(Reason::notFound);
        const auto* caller=static_cast<const unsigned char*>(requester.obj);
        const int team=At<int>(top,kTeam),callerTeam=At<int>(caller,kTeam);
        if((team!=0 && team!=kTeamFriend) || (callerTeam!=0 && callerTeam!=kTeamFriend))return CommandResult(Reason::notFriendly);
        const auto* root=RootLeader(top);
        if(root && IsAnyPlayer(root) && root!=caller)return CommandResult(Reason::notOwner);
        if(npc::Scripted(ControlOf(top,root)))return CommandResult(Reason::scripted);
        const auto* q=FindSquad(top);
        if(!q || !q->top.Is(top) || GameMs()-q->seen>kOrderSeenMs)return CommandResult(Reason::stale);
        // HOLD FIRE: the vehicle's state in the map's table (its driver and gunners ask it: DriverPayloadAim, NpcGunnersInput).
        if(c.order==Order::holdFire) {
            if(!mapcmd::OrderParamValid(c.order,c.param))return CommandResult(Reason::unsupported);
            SetUnitHoldFire(v,c.param!=0);return CommandResult(Reason::none,1);
        }
        // HOLD: the post where the vehicle is now (the authority's own reading of it). REVERSE MOVE stays itself (TankCommand
        // backs onto its point).
        const float* at=c.order==Order::hold ? Pos(v) : c.at;
        const Command order{mapcmd::VehicleCommandOf(c.order,true),{at[0],at[1],at[2]},c.param};
        if(!mapcmd::VehicleOrder(order.order) && order.order!=Order::focus)return CommandResult(Reason::unsupported);
        const bool accepted=TankCommand(v,order,focus,requester);
        return CommandResult(accepted ? Reason::none : Reason::failed,accepted ? 1u : 0u);
    } __except(EXCEPTION_EXECUTE_HANDLER){return CommandResult(Reason::failed);}
}
ObjRef NpcMarkedIdentity() noexcept {return npcmark::Enabled() && MarkAlive() ? mark.obj : ObjRef{};}
NpcCommandResult NpcSquadCommandForRequester(const ObjRef& selected,const mapcmd::Command& c,
    const ObjRef& requester,const ObjRef& focus) noexcept {
    using Reason=NpcCommandReason;
    __try {
        if(!ok || !Cfg().enabled || !Cfg().customNpcAi || !followOk)return CommandResult(Reason::disabled);
        if((InSession() || requester.obj) && !CommandActor(requester,true))return CommandResult(Reason::invalidRequester);
        if(!CommandActor(selected,false))return CommandResult(Reason::notFound);
        auto* top=static_cast<unsigned char*>(const_cast<void*>(selected.obj));
        const auto* caller=static_cast<const unsigned char*>(requester.obj);
        if(TopNpc(top)!=top)return CommandResult(Reason::notLeader);
        if(!IsOnlineAuthority(top))return CommandResult(Reason::notAuthority);
        const int team=At<int>(top,kTeam),callerTeam=caller ? At<int>(caller,kTeam) : player.team;
        if((team!=0 && team!=kTeamFriend) || (caller && callerTeam!=0 && callerTeam!=kTeamFriend))return CommandResult(Reason::notFriendly);
        const auto* root=RootLeader(top);
        if(root && IsAnyPlayer(root) && root!=caller)return CommandResult(Reason::notOwner);
        const auto control=ControlOf(top,root);
        // A script's squad takes no order, but the join the stock walk-up would have given it (VanillaRecruit=0:
        // the map's FOLLOW / RECRUIT is that walk-up now; NativeJoinable). Only the join: nothing else of the script's changes.
        const bool joinOrder=c.order==Order::follow || c.order==Order::recruit;
        if(npc::Scripted(control) && !(joinOrder && NativeJoinable(top)))return CommandResult(Reason::scripted);
        const ULONGLONG ms=GameMs();
        Squad* const q=FindSquad(top);
        if(!q || !q->top.Is(top) || ms-q->seen>kOrderSeenMs)return CommandResult(Reason::stale);
        q->control=control;
        const bool recruited=control==npc::Control::recruited;
        unsigned char* members[kMaxSquad];const int count=Members(top,members,kMaxSquad);
        int affected=count;
        // Its transport (transport.cpp): a point order given aboard goes by the paired vehicle (on foot it walks, however far:
        // 2026-10-10 the far-order ride was removed); WITHDRAW sends
        // that vehicle off; any other order, once taken, ends the squad's part in a trip (it stays where it is, aboard or
        // not). A refused one leaves the trip as it was (TransportCancel below, after every refusal).
        if(mapcmd::PointOrder(c.order) && std::isfinite(c.at[0]+c.at[1]+c.at[2]) && TransportOrder(top,c)) {
            npcmark::Assign(q->commandFocus,{});q->routeActive=false;q->routeCancelled=true;
            return CommandResult(Reason::none,static_cast<unsigned>(count));
        }
        // WITHDRAW goes to the transport only when it is one that leaves (a support vehicle, transport.cpp
        // TransportWithdrawable): BOARD pairs a squad with any vehicle it got into (a mission's truck, a player's
        // helicopter), which no order sends off -- a recruited squad paired with one is dismissed (the card's B is its
        // only way out of the player's command).
        if(c.order==Order::withdraw && TransportWithdrawable(top)) {
            const Reason why=TransportWithdraw(top);
            return why==Reason::none ? CommandResult(Reason::none,1) : CommandResult(why);
        }
        // The Broken Arrow states (mapcmd_logic.h): HOLD FIRE the squad's in the map's table (by its top: Retop carries it),
        // SPRINT its dashes unrested, its rollers' walk rolled, for kSprintMs (Mobility). Its order, trip, boarding stay as they are.
        if(c.order==Order::holdFire) {
            if(!mapcmd::OrderParamValid(c.order,c.param))return CommandResult(Reason::unsupported);
            SetUnitHoldFire(top,c.param!=0);return CommandResult(Reason::none,static_cast<unsigned>(count>0 ? count : 1));
        }
        if(c.order==Order::sprint) {
            q->sprintUntil=ms+mapcmd::kSprintMs;return CommandResult(Reason::none,static_cast<unsigned>(count>0 ? count : 1));
        }
        if(mapcmd::PlaceOrder(c.order) || c.order==Order::engage || c.order==Order::focus) {
            affected=0;
            for(int i=0;i<count;++i)if(HumanOnFoot(members[i]) && IsOnlineAuthority(members[i]) &&
                !npc::Scripted(ControlOf(members[i],RootLeader(members[i]))))++affected;
            if(!affected)return CommandResult(Reason::unsupported); // select the ridden vehicle to command its driver
        }
        switch(c.order) {
        case Order::guard:
        case Order::move:
        case Order::attackMove:   // the guard's point and formation; Drive walks there first (Pursue)
        case Order::reverseMove:  // on foot: a move (backing off is walking there)
            if(!std::isfinite(c.at[0]+c.at[1]+c.at[2]))return CommandResult(Reason::noTarget);
            GuardOrder(*q,c,caller);break;
        case Order::engage:
            q->cmd=c;q->cmdLead=npc::LeadOf(control);std::memcpy(q->cmd.at,Pos(top),12);break;
        case Order::hold:   // RTS hold position: a guard of the spot its top stands on now (each squad its own)
            GuardOrder(*q,Command{Order::guard,{Pos(top)[0],Pos(top)[1],Pos(top)[2]}},caller);break;
        case Order::focus: {
            if(!focus.obj || !stepobj::Reads(focus.obj,kDead+1) || static_cast<const unsigned char*>(focus.obj)[kDead])return CommandResult(Reason::noTarget);
            CommandFocusCheck checked{focus};VisitEnemiesOf(caller ? callerTeam : team,&SeeCommandFocus,&checked);
            if(!checked.found)return CommandResult(Reason::noTarget);
            q->cmd=c;q->cmdLead=npc::LeadOf(control);std::memcpy(q->cmd.at,checked.at,12);npcmark::Assign(q->commandFocus,focus);break;
        }
        case Order::none:q->cmd={};break;
        case Order::follow:
        case Order::recruit:
            if(!caller)return CommandResult(Reason::invalidRequester);
            if(q->dismissed)return CommandResult(Reason::cooldown);
            // A squad seated in a vehicle is that vehicle's crew: not recruited out of it (command the vehicle).
            if(!HumanOnFoot(top))return CommandResult(Reason::riding);
            if(!recruited)Follow(top,const_cast<unsigned char*>(caller));
            // FOLLOW ME: what each kept of its own keeping up goes (its eased slot, its route's goal, a stranded
            // stretch), so it takes its slot in the march afresh.
            for(int i=0;i<count;++i)if(Soldier* m=FindSoldier(members[i]))m->keep=npc::formation::Keep{};
            // ...and its own goal is to follow that player again (whatever base a call or a mission gave it).
            q->cmd={};npcgoal::SetBase(q->goal,npcgoal::FollowBase());q->goalLead=npc::Lead::player;q->goalLeadSet=true;
            npcmark::Assign(q->goalEscort,{});q->goalCmd=Command{Order::none,{0.0f,0.0f,0.0f}};break;
        case Order::withdraw:   // a recruited squad's BACK TO BASE with no transport that leaves: dismissed (released where it stands)
        case Order::dismiss:
            if(!recruited)return CommandResult(c.order==Order::withdraw && TransportOf(top) ? Reason::noTransport : Reason::notOwner);
            q->autoFollow=top[kAutoFollow];top[kAutoFollow]=0;Follow(top,nullptr);
            cooldowns.Start(SquadKey(top),ms,static_cast<std::uint64_t>(Cfg().npcRecruitCooldownSec*1000.0f));
            q->dismissed=true;++dismissedCount;
            q->cmd={Order::guard,{Pos(top)[0],Pos(top)[1],Pos(top)[2]}};q->cmdLead=npc::Lead::own;break;
        case Order::board: {
            if(!Cfg().npcBoarding || !rideOk)return CommandResult(Reason::boardingUnavailable);
            Reason why=Reason::noVehicle;unsigned char* vehicle=nullptr;
            // The vehicle picked on the map (the request's focus), else the nearest with room (BoardTarget).
            auto* named=static_cast<unsigned char*>(const_cast<void*>(focus.obj));
            if(named && (!Readable(named,kSelfCtrl+8) || !focus.Is(named)))return CommandResult(Reason::noVehicle);
            if(!BoardSquad(top,ms,caller,&affected,&why,&vehicle,named))return CommandResult(why);
            TransportPair(top,vehicle);   // its transport from now on, when it is one (transport.cpp)
            break;
        }
        case Order::formation: {
            // The map's T / formation menu (command protocol v7): a guarding squad's defence, or the march of the
            // requester's own recruited squads. Nothing else of the squad's changes (its trip, its boarding, its route).
            if(!mapcmd::FormationParamValid(c.param))return CommandResult(Reason::unsupported);
            if(!HumanOnFoot(top))return CommandResult(Reason::riding);
            const bool cycle=mapcmd::FormationCycles(c.param);
            const int guard=mapcmd::FormationGuardShape(c.param);
            if(guard>=0 || (cycle && (mapcmd::PointOrder(Exec(*q).order) || !recruited))) {
                const auto shape=cycle ? npc::formation::Next(q->guardShape,true) : npc::formation::FromInt(guard);
                if(!npc::formation::GuardShape(shape) || (!cycle && static_cast<int>(shape)!=guard))
                    return CommandResult(Reason::unsupported);
                q->guardShape=shape;
            } else if(recruited && caller && root==caller) {
                // The march of the requester's own squads (MarchRoster round that player: this machine's player's, or
                // online another player's whose squads this machine runs).
                const int marchShape=mapcmd::FormationMarchShape(c.param);
                const npc::formation::Shape marchAs=npc::formation::FromInt(marchShape);
                if(marchShape<0 || !npc::formation::MarchShape(marchAs) || static_cast<int>(marchAs)!=marchShape ||
                   !SetPeerMarchShape(caller,marchAs))return CommandResult(Reason::unsupported);
            } else return CommandResult(Reason::unsupported);
            return CommandResult(Reason::none,static_cast<unsigned>(count>0 ? count : 1));
        }
        case Order::dismount:
        case Order::dismountAll:
            if(!Cfg().npcBoarding || !rideOk)return CommandResult(Reason::boardingUnavailable);
            if(!mapcmd::DismountParamValid(c.order,c.param))return CommandResult(Reason::unsupported);
            if(!DismountSquad(top,&affected,c.order==Order::dismountAll,c.param))
                return CommandResult(c.order==Order::dismount ? Reason::noPassengers : Reason::noSeat);
            break;
        default:return CommandResult(Reason::unsupported);
        }
        // Only a validated on-foot guard or hold changes the base. GuardOrder resolved HOLD to
        // the squad's actual position. Let GoalFrame drive it, leaving the temporary slot free.
        if((c.order==Order::guard || c.order==Order::hold) && CommanderGuardGoal(caller,top,q->cmd.at))
            q->cmd={};
        TransportCancel(top);
        // On foot, a move / attack-move walks off at once; a vehicle that gets it there clearly sooner may be given it
        // (transport.cpp TransportAutoRide, weighed with every squad ordered this frame: test site #45 4).
        if(c.order==Order::move || c.order==Order::attackMove)TransportAutoRide(top,c);
        // Riding along with the player (ride_along.h): FOLLOW / RECRUIT / STOP give the squad back to it (the player's
        // vehicle offered again at once); any other order takes the ride over until the player's vehicle changes.
        if(c.order==Order::follow || c.order==Order::recruit || c.order==Order::none)q->along=ridealong::Follow{};
        else ridealong::Ordered(q->along);
        if(c.order!=Order::focus)npcmark::Assign(q->commandFocus,{});
        if(c.order!=Order::board)CancelBoarding(top);
        q->routeActive=false;q->routeCancelled=true;
        return CommandResult(Reason::none,static_cast<unsigned>(affected));
    } __except(EXCEPTION_EXECUTE_HANDLER){return CommandResult(Reason::failed);}
}
bool SquadCommand(const void* leader,const Command& c) noexcept {
    __try {
        const auto result=NpcSquadCommandForRequester(ObjRef::Of(leader),c,ObjRef::Of(PlayerHuman()),
            c.order==Order::focus && MarkAlive() ? mark.obj : ObjRef{});
        return result.Accepted();
    } __except(EXCEPTION_EXECUTE_HANDLER){CommandResult(NpcCommandReason::failed);return false;}
}

namespace {
// --- NPC gunners (§7) ---
// An AI rider (AiGunner: a soldier, or the stock RideAi's DummyVehicleRider a bump or a seat swap moved there; the
// user 2026-10-07: "上车的npc应该可以用对应的炮塔武器") in a gunner seat (1..) of a CarBase vehicle (slot 70 the stock
// 0x65F6F0): the stock aims and fires only seat 0 for its AI (0x661440 calls 0x65F6F0 with 0), and a DummyVehicleRider
// never writes its seat's stick (docs/re/ground-ai-re.md), so the plugin calls it for those seats, before the stock
// input reads the seats (crew.cpp InputHook): it aims by the seat's right stick and pulls its trigger (+0x2E4) only in
// reach, the limits and the map ray, as for the driver. The target: the mark in reach, else the nearest enemy in reach.
constexpr std::size_t kSlotSeatFire=70;
constexpr unsigned kSeatFire=0x65F6F0;
const unsigned char kSeatFireSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x20,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56};
using SeatFireFn=void(__fastcall*)(void*,int,const void*);
struct GunnerPick { const void* self; const float* from; float reach; const void* best; float bestD; };
// Where a gunner lays on `object`: its row's aim point this frame, else its position.
const float* AimOf(const void* object) noexcept {
    const int i=world.frame==GameFrame() ? world.enemyIndex.Find(object) : -1;
    return i>=0 ? world.enemy[static_cast<std::size_t>(i)].aim : Pos(static_cast<const unsigned char*>(object));
}
// One the seat's guns can take (tactical.h SeatLays: the pitch stops, the barrel, a blast among friends) and whose fire
// is not wasted. A close one the mounts keep off is called for help (the others take it: NearestHelp, the vehicles'
// tactical pick). WastedFire and the guns are asked only of one that would be the best (NearestEnemyThisStep): the
// costly tests, and one passed over is passed over either way.
struct GunnerSeat { unsigned char* v; unsigned seat; };
bool GunnerUsable(void* ctx,const void* object) {
    const auto& g=*static_cast<const GunnerSeat*>(ctx);
    if(WastedFire(g.v,object))return false;
    const float* const at=AimOf(object);
    const tactical::GunLay lay=SeatLays(g.v,g.seat,at,world.frame==GameFrame());
    if(lay==tactical::GunLay::mounts && npc::Dist(Pos(g.v),Pos(static_cast<const unsigned char*>(object)))<=tactic::kHelpNear)
        tactical::RaiseHelp(object,g.v,at,GameMs());
    return lay==tactical::GunLay::ok;
}
}  // namespace

namespace {
// Only inputs written by this module are reclaimed, including switch-off and authority transfer. Human seats
// and a new rider at a reused address are never cleared. No-target frames cannot retain the NPC's last trigger.
struct GunnerWrite { ObjRef vehicle,rider; unsigned seat; float values[4]; };
// A vehicle may release only its own writes. Partition by vehicle so
// empty seats and unrelated vehicles do not scan the whole crew list.
// Collisions are harmless: the caller still checks object and control block.
template<class Write> struct SeatWrites {
    std::vector<Write> rows[kCrewBuckets];
    std::size_t count=0;
    auto& For(const void* v) noexcept {return rows[CrewBucket(v)];}
    void clear() noexcept {for(auto& r:rows)r.clear();count=0;}
    bool empty() const noexcept {return count==0;}
    void Add(const Write& write) {
        For(write.vehicle.obj).push_back(write);
        ++count;
    }
    // Swap with the last entry. A release never relies on traversal order.
    void Drop(std::vector<Write>& group,std::size_t i) noexcept {
        group[i]=group.back();group.pop_back();--count;
    }
};
SeatWrites<GunnerWrite> gunnerWrites;
constexpr std::size_t kGunnerInputs[4]={0x2D0,0x2D4,0x2E4,0x2E0};
// Per-(vehicle, seat) staggered target cache: avoids full enemy grid scans every step when the previous target
// is still alive, in reach, and usable. Immediate full re-pick whenever the target dies, moves out of reach, or blocks.
// Vehicles allocated a page (or a multiple) apart used to select the
// same slot at every station. Mix the high bits and retain four ways.
constexpr std::size_t kGunnerWays=4,kGunnerSets=256;
struct GunnerPickSlot {
    ObjRef vehicle{};
    unsigned seat=0;
    ObjRef target{};
    ULONGLONG step=0;
};
GunnerPickSlot gunnerPickCache[kGunnerSets*kGunnerWays]{};
GunnerPickSlot& GunnerSlotFor(const void* v,unsigned seat) noexcept {
    const auto key=(reinterpret_cast<std::uintptr_t>(v)>>4)^seat;
    const auto bucket=(key*0x9E3779B97F4A7C15ull)>>56;
    auto* const set=gunnerPickCache+bucket*kGunnerWays;
    auto* victim=set;
    for(std::size_t i=0;i<kGunnerWays;++i) {
        auto& slot=set[i];
        if(slot.seat==seat && slot.vehicle.obj==v)return slot;
        if(!slot.vehicle || slot.step<victim->step)victim=&slot;
    }
    return *victim;
}
void ResetGunnerInputs() noexcept {
    gunnerWrites.clear();
    for(auto& slot:gunnerPickCache)slot=GunnerPickSlot{};
}
// An entry whose vehicle is gone (or its address another object's) is dropped with nothing cleared.
template<class Write> bool StaleWrite(const Write& w) noexcept {
    return !stepobj::Reads(w.vehicle.obj,kSelfCtrl+8) || !w.vehicle.Is(w.vehicle.obj);
}
void ReleaseGunnerInputs(unsigned char* v) noexcept {
    // Only v's own entries are tested here (staleness too); the others' stale ones go once a frame (PurgeStaleWrites).
    if(gunnerWrites.empty())return;
    auto& writes=gunnerWrites.For(v);
    for(std::size_t i=0;i<writes.size();) {
        const GunnerWrite& w=writes[i];
        if(w.vehicle.obj!=v){++i;continue;}
        if(!StaleWrite(w)) {
            unsigned char* seat=w.seat<SeatCount(v) ? SeatAt(v,w.seat) : nullptr;
            if(seat && !AnyPlayerIn(seat) && stepobj::Reads(w.rider.obj,kSelfCtrl+8) && w.rider.Is(At<const void*>(seat,kSeatRider)))
                for(int k=0;k<4;++k)if(At<float>(seat,kGunnerInputs[k])==w.values[k])Put<float>(seat,kGunnerInputs[k],0.0f);
        }
        gunnerWrites.Drop(writes,i);
    }
}
void RememberGunnerInputs(unsigned char* v,unsigned index,const unsigned char* seat) {
    GunnerWrite write{ObjRef::Of(v),ObjRef::Of(At<const void*>(seat,kSeatRider)),index,{}};
    bool any=false;
    for(int k=0;k<4;++k){write.values[k]=At<float>(seat,kGunnerInputs[k]);any=any || write.values[k]!=0.0f;}
    if(any)gunnerWrites.Add(write);
}
} // namespace

bool AiGunner(const unsigned char* vehicle,const unsigned char* seat) noexcept {
    if(!Cfg().enabled || !Cfg().npcGunners || !seat)return false;
    const Rider who=SeatRider(seat);
    if(who==Rider::dummy) {
        if(!InSession())return true;
        // A registered vehicle's Dummy exists on the host only. Never pick the driver machine instead:
        // native shots carry the NPC's firing event to every vehicle copy, including a remote driver's.
        if(!stepobj::Reads(vehicle,0x12A))return false;
        if(online::LocalCopy(At<std::uint16_t>(vehicle,0x128)))return IsOnlineAuthority(vehicle);
        return OnlineHostOnly();
    }
    if(who!=Rider::other || !Cfg().customNpcAi || !Cfg().npcBoarding)return false;
    const auto rider=At<const unsigned char*>(seat,kSeatRider);
    return IsSoldierClass(rider) && !IsAnyPlayer(rider) && IsOnlineAuthority(rider);
}

namespace {
// 0x65F74F and 0x65FF90 use the seat's first holder for native aiming, lock and
// safety tests. Supply the chosen existing holder for this synchronous call, then
// restore the original list even on an exception. Weapon/holder ownership is unchanged.
void AimSelectedGunner(unsigned char* v,unsigned index,const void* target,unsigned char* weapon,PayloadFire fire) {
    static bool aiming=false; // game thread; a nested callback must not borrow another stack list
    if(aiming)return;
    auto seat=SeatAt(v,index);
    auto original=At<unsigned char**>(seat,kSeatWeapons);
    const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
    if(!count || count>16 || !Readable(original,count*8))return;
    unsigned char* selected[16]{};
    std::memcpy(selected,original,count*8);
    bool found=false;
    for(std::uint64_t i=0;i<count;++i)if(Readable(original[i],kHolderWeapon+8) && At<unsigned char*>(original[i],kHolderWeapon)==weapon) {
        selected[0]=original[i];found=true;break;
    }
    if(!found)return;
    __try {
        aiming=true;
        Put<void*>(seat,kSeatWeapons,selected);
        reinterpret_cast<SeatFireFn>(image+kSeatFire)(v,static_cast<int>(index),target);
    } __finally { Put<void*>(seat,kSeatWeapons,original);aiming=false; }
    if(fire==PayloadFire::secondary) {
        Put<float>(seat,0x2E0,At<float>(seat,0x2E4));Put<float>(seat,0x2E4,0.0f);
    }
}
// Independent mounted weapons share this turret, but retain their own native lock,
// geometry and safety decision. Never copy the cannon's accepted intent to a missile.
// When a primary remains usable it owns the turret axes; otherwise the secondary can
// turn toward targets beyond the cannon's reach. Both fire results stay independent.
// No round of weapon `w` from `v` would hurt `target` now (damagestats.h HoldFire, with the round's speed and drop).
bool WeaponHoldsFire(unsigned char* v,const void* target,const unsigned char* w) noexcept {
    return HoldFire(v,target,Pos(v),At<float>(w,0x894)*60.0f,At<float>(w,0x8E0)*14.7f);
}
void AimIndependentSecondary(unsigned char* v,unsigned index,NpcShotTarget& current,float distance,bool primaryAim) {
    const void* target=current.object;
    const auto weapon=NpcSecondarySelect(v,index,distance,current);
    if(!weapon || WeaponHoldsFire(v,target,weapon))return;
    const auto seat=SeatAt(v,index);
    const float saved[4]={At<float>(seat,0x2D0),At<float>(seat,0x2D4),At<float>(seat,0x2E4),At<float>(seat,0x2E0)};
    float secondary=0.0f;
    __try {
        Put<float>(seat,0x2E4,0.0f);Put<float>(seat,0x2E0,0.0f);
        AimSelectedGunner(v,index,target,weapon,PayloadFire::secondary);
        secondary=At<float>(seat,0x2E0);
    } __finally {
        if(primaryAim){Put<float>(seat,0x2D0,saved[0]);Put<float>(seat,0x2D4,saved[1]);}
        Put<float>(seat,0x2E4,saved[2]);Put<float>(seat,0x2E0,saved[3]);
    }
    Put<float>(seat,0x2E0,secondary);
    if(FireIndependentSecondary(v,index,weapon))simlod::NoteFire(v);
}
// A seat's crew against `target` (the driver's seat 0 and the gunners' alike): the main gun or store NpcPayloadSelect
// picks, laid and fired by the native seat aim (AimSelectedGunner); nullptr when none would hurt it (with no target: the
// old pick's redirect cleared). The seat's inputs zeroed first by the caller.
unsigned char* CrewMainGun(unsigned char* v,unsigned index,NpcShotTarget& current,float distance) {
    const void* target=current.object;
    PayloadFire fire=PayloadFire::other;
    if(!target){NpcPayloadSelect(v,index,0.0f,current,&fire);return nullptr;}   // the old pick's redirect cleared
    unsigned char* w=NpcPayloadSelect(v,index,distance,current,&fire,AimOf(target));
    if(w && WeaponHoldsFire(v,target,w))w=nullptr;
    if(w)AimSelectedGunner(v,index,target,w,fire);
    return w;
}
// ...and the seat's own weapons alongside it: the own secondary planned apart (AimIndependentSecondary), the coax and the
// extra keys' weapons on their own shots (payload.cpp NpcOwnWeaponsFire, the auto turrets' rule).
void CrewOwnWeapons(unsigned char* v,unsigned index,NpcShotTarget& current,float distance,bool primaryAim) {
    const void* target=current.object;
    AimIndependentSecondary(v,index,current,distance,primaryAim);
    SeatTurretsTrain(v,index,target);   // a gunner seat's own turret turns to it (seat_turret.h)
    if(NpcOwnWeaponsFire(v,index,target,&FriendInLine))simlod::NoteFire(v);
}
}  // namespace
bool GunnerAirTarget(const void* target) noexcept {
    if(!stepobj::Reads(target,kPosition+12))return false;
    const auto p=reinterpret_cast<const float*>(static_cast<const unsigned char*>(target)+kPosition);
    const float from[3]={p[0],p[1]+1.0f,p[2]},end[3]={p[0],p[1]-512.0f,p[2]};float hit[3];
    return MapFloorRay(from,end,hit)>=0.0f && p[1]-hit[1]>15.0f;
}
namespace {

// CarBase's stock AI calls slot 70 for seat 0 after deciding its target and driving
// inputs. Wrap those calls, rather than running a second driver fire pass in InputHook.
constexpr unsigned kDriverAimCalls[]={0x66173E,0x6617DB};
constexpr unsigned char kDriverAimCall[]={0xFF,0x90,0x30,0x02,0,0};
constexpr unsigned char kDriverAimContext[2][17]={
    {0x48,0x8B,0x03,0x4C,0x8B,0xC5,0x33,0xD2,0x48,0x8B,0xCB,0xFF,0x90,0x30,0x02,0,0},
    {0x48,0x8B,0x03,0x45,0x33,0xC0,0x33,0xD2,0x48,0x8B,0xCB,0xFF,0x90,0x30,0x02,0,0}};
bool driverPayloadReady=false;
struct DriverWrite { ObjRef vehicle,rider; float fire[2]; ULONGLONG at; };
SeatWrites<DriverWrite> driverWrites;
ULONGLONG writesPurged=~0ull;   // the GameFrame whose first NpcGunnersInput dropped the stale entries of both lists
void ResetDriverPayload() noexcept { driverWrites.clear();writesPurged=~0ull; }
// Once a frame, the stale entries of vehicles no Release call matches (gone ones): the lists stay as long as the
// crewed vehicles, without every vehicle's call testing every entry.
void PurgeStaleWrites() noexcept {
    const auto frame=GameFrame();
    if(writesPurged==frame)return;
    writesPurged=frame;
    auto purge=[](auto& entries) noexcept {
        if(entries.empty())return;
        for(auto& writes:entries.rows)
            for(std::size_t i=0;i<writes.size();)if(StaleWrite(writes[i]))entries.Drop(writes,i);else ++i;
    };
    purge(gunnerWrites);purge(driverWrites);
}
bool RealPayloadDriver(unsigned char* v) noexcept {
    return Cfg().enabled && (Cfg().stockStores || NativePayloadControl(v,0)) && !v[kDead] && SeatCount(v)>0 &&
        edf::LivingSoldierInSeat(image,SeatAt(v,0)) && AiGunner(v,SeatAt(v,0));
}
void ReleaseDriverPayload(unsigned char* v,bool replace) noexcept {
    // As ReleaseGunnerInputs: v's own entries only, the stale test on those.
    if(driverWrites.empty())return;
    auto& writes=driverWrites.For(v);
    for(std::size_t i=0;i<writes.size();) {
        const DriverWrite& w=writes[i];
        if(w.vehicle.obj!=v){++i;continue;}
        if(!StaleWrite(w)) {
            if(!replace && RealPayloadDriver(v) && GameMs()-w.at<=200){++i;continue;}
            auto seat=SeatCount(v) ? SeatAt(v,0) : nullptr;
            if(seat && !AnyPlayerIn(seat) && stepobj::Reads(w.rider.obj,kSelfCtrl+8) && w.rider.Is(At<const void*>(seat,kSeatRider))) {
                constexpr std::size_t offsets[]={0x2E4,0x2E0};
                for(int k=0;k<2;++k)if(At<float>(seat,offsets[k])==w.fire[k])Put<float>(seat,offsets[k],0.0f);
            }
        }
        driverWrites.Drop(writes,i);
    }
}
void RememberDriverPayload(unsigned char* v) {
    const auto seat=SeatAt(v,0);
    driverWrites.Add({ObjRef::Of(v),ObjRef::Of(At<const void*>(seat,kSeatRider)),
                           {At<float>(seat,0x2E4),At<float>(seat,0x2E0)},GameMs()});
}
void __fastcall DriverPayloadAim(unsigned char* v,int index,const void* target) noexcept {
    const auto vt=At<void* const*>(v,0);
    const auto native=reinterpret_cast<SeatFireFn>(vt[kSlotSeatFire]);
    // Preserve the original virtual dispatch on unmodified classes and occupants.
    // HOLD FIRE (the map's H; mapcmd.h UnitHoldsFire, the vehicle's): its driver's gun aims at nothing (the stock's own
    // null-target call, 0x6617DB) until it is hurt.
    if(ok && index==0 && target && UnitHoldsFire(v))target=nullptr;
    if(!driverPayloadReady || !ok || index!=0 || native!=reinterpret_cast<SeatFireFn>(image+kSeatFire) || !RealPayloadDriver(v)) {
        native(v,index,target);
        if(index==0 && SeatCount(v)){
            const auto seat=SeatAt(v,0);
            if(At<float>(seat,0x2E4)>0.f || At<float>(seat,0x2E0)>0.f)simlod::NoteFire(v);
        }
        return;
    }
    __try {
        ReleaseDriverPayload(v,true);
        if(target && HoldFire(v,target))target=nullptr;   // the stock AI's target no round would hurt now: none
        const auto seat=SeatAt(v,0);
        Put<float>(seat,0x2E4,0.0f);Put<float>(seat,0x2E0,0.0f);
        if(target && !stepobj::Reads(target,kPosition+12))target=nullptr;
        const float distance=target ? npc::Dist(Pos(v),Pos(static_cast<const unsigned char*>(target))) : 0.0f;
        NpcShotTarget current{target};
        unsigned char* const weapon=CrewMainGun(v,0,current,distance);   // with no target: the old redirect cleared
        if(!weapon) {
            native(v,0,target); // keep native tracking/idle behavior, but no unavailable shot
            Put<float>(seat,0x2E4,0.0f);Put<float>(seat,0x2E0,0.0f);
        }
        if(target)CrewOwnWeapons(v,0,current,distance,weapon!=nullptr);
        RememberDriverPayload(v);
        if(At<float>(seat,0x2E4)>0.f || At<float>(seat,0x2E0)>0.f)simlod::NoteFire(v);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        // The selected-list helper restores its temporary pointer in __finally.
        if(SeatCount(v)){Put<float>(SeatAt(v,0),0x2E4,0.0f);Put<float>(SeatAt(v,0),0x2E0,0.0f);}
    }
}
bool InstallDriverPayload() noexcept {
    if(driverPayloadReady)return true;
    __try {
        if(!Matches(kSeatFire,kSeatFireSig,sizeof(kSeatFireSig)))return false;
        for(int i=0;i<2;++i)if(!Matches(kDriverAimCalls[i]-11,kDriverAimContext[i],sizeof(kDriverAimContext[i])))return false;
        unsigned char patch[2][6]{};
        for(int i=0;i<2;++i) {
            const auto at=image+kDriverAimCalls[i];
            const auto thunk=AllocateNearThunk(at,reinterpret_cast<void*>(&DriverPayloadAim));
            if(!thunk)return false;
            const auto rel=reinterpret_cast<std::intptr_t>(thunk)-reinterpret_cast<std::intptr_t>(at+5);
            if(rel<INT32_MIN || rel>INT32_MAX)return false;
            patch[i][0]=0xE8;const auto rel32=static_cast<std::int32_t>(rel);std::memcpy(patch[i]+1,&rel32,4);patch[i][5]=0x90;
        }
        if(!edf::PatchCode(image+kDriverAimCalls[0],kDriverAimCall,patch[0],6))return false;
        if(!edf::PatchCode(image+kDriverAimCalls[1],kDriverAimCall,patch[1],6)) {
            edf::PatchCode(image+kDriverAimCalls[0],patch[0],kDriverAimCall,6);return false;
        }
        driverPayloadReady=true;Log("NPCAI driver payload: wraps both native seat-0 aim calls");
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

}

namespace {
float SeatReach(const unsigned char* seat,GunnerStep* step=nullptr) noexcept {
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    const auto n=At<std::uint64_t>(seat,kSeatWeaponCount);
    if(!n || n>16 || !Readable(holders,n*8))return 0.0f;
    if(step)*step=GunnerStep::noReach;
    float reach=0.0f;
    for(std::uint64_t k=0;k<n;++k) {
        if(!Readable(holders[k],kHolderWeapon+8))continue;
        const auto w=At<const unsigned char*>(holders[k],kHolderWeapon);
        if(stepobj::Reads(w,kArmReach+4) && At<float>(w,kArmReach)>reach)reach=At<float>(w,kArmReach);
    }
    return reach;
}
struct SeatRow { ObjRef vehicle; unsigned seat; };
std::vector<SeatRow> seatsSeen,seatsBefore;
std::vector<seatpick::Query> seatQueries;
std::vector<unitstep::Output<seatpick::Reply>> seatReplies;
seatpick::SeatIndex seatIndex;
const enemypoints::StepPoints* seatPoints=nullptr;
ULONGLONG seatStep=~0ull;

void ResetSeats() noexcept {
    seatsSeen.clear();seatsBefore.clear();seatQueries.clear();seatReplies.clear();
    seatIndex.Clear();
    seatStep=~0ull;seatPoints=nullptr;
}
void RotateSeats(ULONGLONG frame) noexcept {
    if(seatStep==frame)return;
    seatsBefore.swap(seatsSeen);seatsSeen.clear();
    seatStep=frame;
}
unsigned BeginSeats(const unitstep::StepArg&) noexcept {
    if(!stepab::On(stepab::Item::seats))return 0;
    const auto frame=GameFrame();
    RotateSeats(frame);
    seatPoints=nullptr;
    seatQueries.clear();seatReplies.clear();
    seatIndex.Clear();
    if(world.frame!=frame || !unitstep::BatchSize(seatsBefore.size()) || !WastedFirePrimed())return 0;
    for(const auto& row:seatsBefore) {
        const auto* v=static_cast<const unsigned char*>(row.vehicle.obj);
        const auto i=row.seat;
        if(!objref::Alive(row.vehicle) || !row.vehicle.Is(v) || i>=SeatCount(v))continue;
        const auto* seat=SeatAt(const_cast<unsigned char*>(v),i);
        const auto team=SideOf(At<std::int32_t>(v,kTeam));
        if(team!=world.team || !AiGunner(v,seat))continue;
        if(!seatPoints) {
            seatPoints=EnemyPointsThisStep(v);
            if(!seatPoints || seatPoints->points.empty())return 0;
        }
        if(Cfg().npcAiStagger && seatpick::SeatKeeps(GunnerSlotFor(v,i),v,i,frame))continue;
        const float reach=SeatReach(seat);
        if(!(reach>0))continue;
        auto& q=seatQueries.emplace_back();
        if(!SeatGuns(v,i,q.guns)){seatQueries.pop_back();continue;}
        q.vehicle=v;q.ctrl=row.vehicle.ctrl;q.seat=i;q.team=team;q.reach=reach;
        std::memcpy(q.from,Pos(v),sizeof q.from);
    }
    const auto count=unitstep::BatchSize(seatQueries.size());
    if(!count){seatQueries.clear();return 0;}
    seatReplies.resize(seatQueries.size());
    seatIndex.Build(seatQueries);
    return count;
}
void PrepareItem(unsigned i) noexcept {
    const auto& q=seatQueries[i];
    seatpick::Pick(q,seatPoints->points,seatPoints->blocks,
        [&](const void* object) noexcept { return WastedFirePeek(q.vehicle,object); },
        [](const void* object) noexcept -> const float* {
            const int j=world.enemyIndex.Find(object);
            return j<0 ? nullptr : world.enemy[static_cast<std::size_t>(j)].aim;
        },
        [&](const seatpick::Gun& g,const float* p) noexcept {
            return g.hurts && tactic::BlastAmongFriends(g.blast,g.hurts,FriendNearNow(q.vehicle,p,tactic::BlastCheckRadius(g.blast)));
        },seatReplies[i].value);
}
void DiscardSeat(unsigned i) noexcept { seatReplies[i].value.known=false; }
void SeatInputs(unitstep::AddInput add) noexcept {
    add(seatQueries.data(),seatQueries.size()*sizeof(seatQueries[0]));
    add(world.enemy.data(),world.enemies*sizeof(world.enemy[0]));
    add(world.fr.data(),world.friends*sizeof(world.fr[0]));
    add(world.frObject.data(),world.friends*sizeof(world.frObject[0]));
    add(seatPoints->points.data(),seatPoints->points.size()*sizeof(seatPoints->points[0]));
    add(seatPoints->blocks.data(),seatPoints->blocks.size()*sizeof(seatPoints->blocks[0]));
    stepobj::Batch snapshot;
    if(stepobj::BeginBatch(snapshot)) {
        add(snapshot.table,(snapshot.mask+1)*sizeof(*snapshot.table));
        stepobj::EndBatch(snapshot);
    }
}
bool GuardSeat(unsigned i,bool arm) noexcept { return seatReplies[i].Guard(arm); }
void InstallSeats() noexcept {
    if(!unitstep::Add({"seats",BeginSeats,PrepareItem,DiscardSeat,SeatInputs,GuardSeat}))Log("UNITSTEP seats off");
    else {
        stepab::Ready(stepab::Item::seats,&Config::unitDecideMT);
        Log("UNITSTEP seats installed");
    }
}
bool TakeSeatPick(unsigned char* v,unsigned seat,GunnerPick& p) noexcept {
    if(!unitstep::Split() || !stepab::On(stepab::Item::seats))return false;
    const int i=seatIndex.Find(v,ObjRef::Of(v).ctrl,seat);
    if(i<0)return false;
    const auto& reply=seatReplies[static_cast<std::size_t>(i)].value;
    if(!reply.known || (reply.best && !seatpick::LivePick(reply.best)))return false;
    for(int j=0;j<reply.asked;++j) {
        const auto& a=reply.list[j];
        if(seatpick::NeedsHelp(a,v,Pos))
            tactical::RaiseHelp(a.object,v,a.at,GameMs());
    }
    p.best=reply.best;p.bestD=reply.dist;
    return true;
}
} // namespace

void NpcGunnersInput(unsigned char* v) noexcept {
    PurgeStaleWrites();
    ReleaseDriverPayload(v,false); // never erase this frame's still-valid stock driver aim
    ReleaseGunnerInputs(v);
    if(!ok || !Cfg().enabled || !Cfg().npcGunners || v[kDead])return;
    // A vehicle's seat array is built with it and never regrown (seat.cpp).
    // Release stale inputs first, including on vehicles with no gunner now.
    const unsigned seats=SeatCount(v);
    SeeVehicleAiFrame(v,seats);   // the diagnosis (Debug): an NPC driver whose Think does not come
    if(seats<=1)return;
    static int sig=0;
    if(!sig)sig=Matches(kSeatFire,kSeatFireSig,sizeof(kSeatFireSig)) ? 1 : -1;
    if(sig<0)return;
    const auto vt=At<void* const*>(v,0);
    if(!(edf::InImage(image,vt,(kSlotSeatFire+1)*8) || Readable(vt,(kSlotSeatFire+1)*8)) || vt[kSlotSeatFire]!=image+kSeatFire)return;
    for(unsigned i=1;i<seats;++i) {
        unsigned char* const seat=SeatAt(v,i);
        GunnerStep step=GunnerStep::notAi;   // each test below that passes moves it on (the diagnosis: SeeGunnerStep)
        struct Seen { unsigned char* v;unsigned i;GunnerStep& step;~Seen(){SeeGunnerStep(v,i,step);} } seen{v,i,step};
        if(!AiGunner(v,seat))continue;
        step=GunnerStep::noWeapons;
        for(const auto offset:kGunnerInputs)Put<float>(seat,offset,0.0f);
        const float reach=SeatReach(seat,&step);
        if(!(reach>0.0f))continue;
        step=GunnerStep::noTarget;
        GunnerPick p{v,Pos(v),reach,nullptr,1e30f};
        const bool listed=world.frame==GameFrame();   // the soldiers' list of this frame only
        const Enemy* const m=listed ? NearestMark(Pos(v)) : nullptr;
        // Then a call for help (any vehicle's, this one's driver too: a gunner's guns may lay where the main gun cannot).
        const Enemy* const hp=listed && !m ? NearestHelp(nullptr,Pos(v)) : nullptr;
        GunnerSeat gs{v,i};
        // The call taken while the side's fire does not cover it twice over (tactical_team.h kHelpCover; this seat's
        // own claim on it not counted): the others on it already, the seat fights its own nearest.
        const bool helpOpen=hp && tactical::WeighFor(seat,hp->object,At<float>(static_cast<const unsigned char*>(hp->object),kHp),
                                                     GameMs()).covered<tactic::kHelpCover;
        if(m && npc::Dist(Pos(v),m->aim)<=reach && !WastedFire(v,m->object)){p.best=m->object;p.bestD=npc::Dist(Pos(v),m->aim);}
        else if(helpOpen && npc::Dist(Pos(v),hp->aim)<=reach && GunnerUsable(&gs,hp->object)){p.best=hp->object;p.bestD=npc::Dist(Pos(v),hp->aim);}
        else {
            const ULONGLONG curStep=GameFrame();
            GunnerPickSlot& slot=GunnerSlotFor(v,i);
            RotateSeats(curStep);
            seatsSeen.push_back({ObjRef::Of(v),i});
            bool reused=false;
            if(Cfg().npcAiStagger && listed && seatpick::SeatKeeps(slot,v,i,curStep)) {
                const auto* const cached=static_cast<const unsigned char*>(slot.target.obj);
                if(world.enemyIndex.Find(cached)>=0 && stepobj::Reads(cached,kSelfCtrl+8) &&
                   stepobj::Reads(cached,kDead+1) && slot.target.Is(cached) && !cached[kDead]) {
                    const float d=npc::Dist(p.from,AimOf(cached));
                    if(d<=reach && GunnerUsable(&gs,cached)) {
                        p.best=cached;p.bestD=d;reused=true;
                    }
                }
            }
            if(!reused) {
                const bool used=TakeSeatPick(v,i,p);
                if(used && unitstats::active)++unitstats::execution.used;
                if(stepab::Measuring()){++unitstep::adoption.seats;unitstep::adoption.used+=used;}
                if(!used)NearestEnemyThisStep(v,p.from,reach,&GunnerUsable,&gs,p.best,p.bestD);   // the side's points of this frame (enemy_points.h)
                slot.vehicle=ObjRef::Of(v);
                slot.seat=i;
                slot.target=p.best ? ObjRef::Of(p.best) : ObjRef{};
                slot.step=curStep;
            }
        }
        if(p.best && HoldFire(v,p.best)){p.best=nullptr;step=GunnerStep::holdFire;}   // no round would hurt it now (HoldFire): the seat idles
        if(p.best && UnitHoldsFire(v)){p.best=nullptr;step=GunnerStep::holdFire;}     // the map's HOLD FIRE on its vehicle
        tactical::StakeFire(seat,nullptr,p.best,GameMs());   // the seat's claim (its hits are booked under the vehicle)
        if(p.best) {
            if(Cfg().stockStores || NativePayloadControl(v,i)) {
                NpcShotTarget current{p.best};
                const bool primaryAim=CrewMainGun(v,i,current,p.bestD)!=nullptr;
                CrewOwnWeapons(v,i,current,p.bestD,primaryAim);
            } else reinterpret_cast<SeatFireFn>(image+kSeatFire)(v,static_cast<int>(i),p.best);
            RememberGunnerInputs(v,i,seat);
            step=At<float>(seat,0x2E4)!=0.0f || At<float>(seat,0x2E0)!=0.0f ? GunnerStep::trigger : GunnerStep::noShot;
            if(step==GunnerStep::trigger)simlod::NoteFire(v);
        }
    }
}

// The mark takes what the turret lock took (a new lock, a press cycling it on): the NPCs fight the boxed enemy.
void FollowTurretLock(const void* lock) noexcept {
    if(qmark::MarkLock(lock,followedLock,mark.obj.Is(lock)) && npcmark::Capture(lock)) {
        Mark(lock,nullptr);   // its point: KeepMark, this frame
        QMarkPlay(QMarkCue::own);
        Log("NPCAI mark: the turret's lock marked");
    }
    followedLock=lock;
}

// A press of the key in a turret seat of EDF6AutoTurret's (qmark_ray.h TurretMarkPress): the lock rule's pick `t`
// marked or let go, or with none in sight the ground point (and the selected squads sent); never the near-miss word.
void TurretMark(const unsigned char* human,const edf::aimlink::TurretLockV1& t,bool lockOwns) noexcept {
    switch(qmark::TurretMarkPress(lockOwns,t.pick!=nullptr)) {
    case qmark::TurretPress::none: return;   // the lock takes it on the release; the mark follows (FollowTurretLock)
    case qmark::TurretPress::point: {
        float eye[3],dir[3];
        if(QMarkRay(human,eye,dir))SendToPoint(eye,dir);
        return;
    }
    case qmark::TurretPress::toggle: {
        const bool same=mark.obj.Is(t.pick);
        if(!same && !npcmark::Capture(t.pick))return;
        if(same)npcmark::Assign(mark.obj,{});
        else Mark(t.pick,t.pickAt);
        QMarkPlay(same ? QMarkCue::off : QMarkCue::own);
        Log("NPCAI mark: %s (the turret's pick)",same ? "let go" : "an enemy marked");
        return;
    }
    }
}

// A press at the stick of one of the plugin's aircraft (qmark_ray.h SeatMarkPress / JetMarkDue): the same key cycles its
// store's target, so the mark waits for the lock it brings and marks that (plan-2026-10-25-keybinds.md §3.3 C).
void JetMarkFrame(const unsigned char* human) noexcept {
    const void* locked=nullptr;float at[3]{};
    if(!npcmark::MarkOn() || !PlayerJetMarkTarget(human,&locked,at)){jetMark=JetMark{};return;}   // left the stick
    const bool expired=GetTickCount64()>=jetMark.until;
    const void* due=qmark::JetMarkDue(jetMark.from,locked,expired,locked && mark.obj.Is(locked));
    if(due && npcmark::Capture(due)) {
        Mark(due,at);QMarkPlay(QMarkCue::own);
        Log("NPCAI mark: the aircraft's locked target marked");
        jetMark=JetMark{};
    } else if(expired)jetMark=JetMark{};
}

bool NpcMarked() noexcept { return npcmark::Enabled() && MarkAlive(); }

bool NpcMarkEnemy(const void* object,const float* at,bool toggle) noexcept {
    if(!npcmark::MarkOn() || !npcmark::Capture(object))return false;
    const bool same=mark.obj.Is(object);
    if(toggle && same){npcmark::Assign(mark.obj,{});QMarkPlay(QMarkCue::off);Log("NPCAI mark: let go (the map)");return false;}
    if(!same){QMarkPlay(QMarkCue::own);Log("NPCAI mark: an enemy marked (the map)");}
    Mark(object,at);
    return true;
}

bool NpcMarkOwn(const void** object,float* at) noexcept {
    if(!npcmark::MarkOn() || !MarkAlive())return false;
    *object=mark.obj.obj;std::memcpy(at,mark.at,12);
    return true;
}

// The mark key held kMarkClearMs (qmark_ray.h StepMarkKey; the user, 2026-10-31: "长按q应该能取消标记"): this machine's
// player's marks cleared, the enemy one and the point alike, and an aircraft's press waiting for its lock dropped. The
// teammates' marks stay theirs; the units sent to a point keep their order. The teammates see it through the state the
// mark already shares (qmark_protocol.h: no enemy, no point, the let-go counted: their off cue). A ring and 「已取消标记」
// where the mark was; nothing marked: nothing done.
void ClearOwnMarks() noexcept {
    jetMark=JetMark{};
    float at[3],pointAt[3];
    bool had=static_cast<bool>(mark.obj);
    if(had){std::memcpy(at,mark.at,12);npcmark::Assign(mark.obj,{});}
    if(QMarkClearPoint(pointAt) && !had){had=true;std::memcpy(at,pointAt,12);}
    if(!had){Log("NPCAI mark: held, nothing marked to clear");return;}
    Ping(at,kPingCleared);QMarkPlay(QMarkCue::off);
    Log("NPCAI mark: held: this machine's marks cleared");
}

void NpcMarkFrame(unsigned char* human,bool mapOpen) noexcept {
    const Config& c=Cfg();
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    const bool down=c.npcMarkKey>0 && pid==GetCurrentProcessId() && (edf::AsyncKey(c.npcMarkKey)&0x8000)!=0;
    // Held is followed while the map holds the keys too: a press made in the map (mapcmd.cpp) and still down when it
    // closes is not a press on foot; the map opened mid-press drops it.
    // On foot and riding alike (the stock spot it replaces was both). At a turret of EDF6AutoTurret's the pick is its
    // lock rule's, auto-aim on or off (TurretMark); with its auto-aim on and the keyboard, the same key is its lock
    // (qmark_ray.h KeyIsTurretLock) and the mark follows the lock.
    edf::aimlink::TurretLockV1 turret{};
    const bool atTurret=AutoTurretSeat(&turret);
    const bool turretKey=atTurret && qmark::KeyIsTurretLock(c.npcMarkKey,turret.autoAim && turret.keys,turret.lockKey);
    const bool keep=!mapOpen && !MapHoldsKeys() && npcmark::MarkOn();
    const auto atStick=[&](const void** locked) noexcept {
        float lockAt[3];
        return !atTurret && PlayerJetMarkTarget(human,locked,lockAt);
    };
    bool start=false;
    if(down && !mark.key.down && keep) {
        // The bridge's strafe holds the key: no press at all. At an aircraft's stick the target key, the same, cycles
        // the lock on its press: the lock it cycles away from is this one.
        start=!(!atTurret && DreadnoughtBridgeClaims(human,c.npcMarkKey));
        const void* locked=nullptr;
        mark.pressFrom=atStick(&locked) && c.playerJetTargetKey==c.npcMarkKey ? locked : nullptr;
    }
    switch(qmark::StepMarkKey(mark.key,down,start,keep,GameMs())) {   // the game clock: a pause mid-press is not held
    case qmark::MarkPress::none: break;
    case qmark::MarkPress::hold: ClearOwnMarks();break;
    case qmark::MarkPress::tap: {   // on the release (the press held kMarkClearMs is the hold's)
        const void* locked=nullptr;
        switch(qmark::SeatMarkPress(false,atStick(&locked))) {
        case qmark::SeatPress::none: break;
        case qmark::SeatPress::markLock:   // wait for the lock its cycle brings, else mark the lock now
            jetMark=JetMark{true,mark.pressFrom,GetTickCount64()+qmark::kJetMarkWaitMs};break;
        case qmark::SeatPress::normal:
            if(atTurret)TurretMark(human,turret,turretKey);
            else ToggleMark(human,At<std::int32_t>(human,kTeam));
            break;
        }
        break;
    }
    }
    if(jetMark.pending)JetMarkFrame(human);
    if(turretKey && npcmark::MarkOn())FollowTurretLock(turret.target);
    else followedLock=nullptr;
    KeepMark();
    QMarkFrame();
}

bool NpcMarkReadout(float* at) noexcept {
    AcquireSRWLockShared(&markLock);
    const bool on=markPub.on && stepfresh::Fresh(markPub.step);
    if(on)std::memcpy(at,markPub.at,12);
    ReleaseSRWLockShared(&markLock);
    return on;
}

bool NpcPingReadout(NpcPing* out) noexcept {
    AcquireSRWLockShared(&markLock);
    *out=markPub.ping;
    const bool fresh=stepfresh::Fresh(markPub.step);
    ReleaseSRWLockShared(&markLock);
    // The handoff is the step's; how long a given point shows (kPingMs since it was given) stays the notice's own time.
    return fresh && out->on && GetTickCount64()-out->wall<=kPingMs;
}
}  // namespace crew
