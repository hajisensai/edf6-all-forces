// The plugin's NPC aircraft the player can board (2026-10-05, the user: "every one of our planes, and each really
// good to fly"): which they are, how each flies, what it fights with besides its guns and stores, and its flight
// performance for the player's flight model (playerjet.cpp Kind). playerjet.cpp turns each Perf into its Kind;
// tools/pjet_kinds.cpp prints and checks the table offline.
//
// A wing flies as the real aircraft it stands for (aero.h, 2026-11-30: 「全按真实数据」): each row names its prototype
// by its role (the fighters an F-16C, the interceptors an F-15C, the multiroles an F/A-18C, the strike jets an A-10C,
// the bombers a B-52H, the C-130s a C-130H / AC-130U, the jet drones an XQ-58A) and every number of its Perf comes out of
// that airframe (AeroWing): minAir = kMinAirOver x its 1 g stall speed, rotate = kRotateStall x it, top = what its
// afterburner (or military power) levels at, at most its Vne; cruise = what military power (the lever let go) levels
// at; thrust = its static thrust over its mass; brake = its airbrake at top; maxG = its g limit; corner = where its
// CLmax gives that. Only the roll (the body keeping up with its attitude: n.roll + 0.2, at least kLeastRoll) and the
// ram stay the game's. Before, the performance was the NPC row's, stretched (top = attack + 25 ...).
// These speeds are sea level's (atmosphere.h kSeaLevel). In the air the flight (playerjet.cpp Air) takes the air at its
// height: the wing's lift and the corner by its equivalent airspeed, the thrust, drag and Vne from aero.h in that air.
// A rotor craft (the carriers, the blast and doll drones) flies its NPC row as it is (jet_flight.cpp Hover, its
// lean): top = n.cruise, thrust = n.thrust, brake = n.brake, roll = n.roll; no wing speeds (minAir = rotate = 0);
// landMax is the fastest it may touch down (any way) without damage.
// The bombers the airstrikes take over (BOMBER401, BOMBER501_2) are the strike role in a bomber's model: their row is
// the stock bomber's own (it flies 3 m a frame, 180 m/s: kStockBomber), heavy and slow to turn.
// Not boardable: the enemy's jets (BodyRow::hostile: the enemy fighter, the Primer fighter: the stock seat check
// lets nobody into the other side's vehicle, and a jet the enemy flies is no ride for the player) and the helis
// (stock helicopters, flown by the stock heli code already).
// The paratroop plane (Body::transportPlane, transport.cpp) is the model pack's C-130 under a mark of its own, a row of its
// own (it was the bomber401 strike jet with passenger seats, found by BoardRowOf as bomber401, until 2026-11-10).
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#pragma once
#include "aero.h"
#include "jet_internal.h"

namespace crew {
namespace pjet {
using jet::Body;

// How it flies under the player: a wing (playerjet.cpp Air / Ground) or a rotor craft (Hover).
enum class Airframe { wing, rotor };
// Its own weapon besides its guns and stores, offered as one more store in the cockpit's cycle (playerjet_board.inc
// SpecialStore): none, the gunship's shells, the carrier's drones, the blast / doll drone's charge. (A bomber's bay
// is its jet's, not its kind's: any jet that still has one offers it.)
enum class Arm { none, shells, drones, charge };

// The catch (playerjet.cpp Catch, Cfg().playerJetCatch): the jet made to fly in under the parachuting player when the
// aircraft they left cannot come for them itself (shot down or crashed under them; a rotor craft: the catch is a wing's
// flight, AutoFly). Made with CreateObject on its SGO, so the SGO is preloaded at the mission's start
// (PreloadPlayerJets): the player jets' always, the requested twins only with PlayerJetAll and PlayerJetCatch on.
// The requested twins (tools/make_jets.py EDF6VC_FLY_<KIND>.SGO, pylib/vcobjects.py REQUEST_KINDS) are the kind as the
// player meets it: its mark, model and arms, a seat every class may take (the NPC body's SGO takes Rangers and Air
// Raiders only) and the whole plane's box; their models are the NPC bodies' (preloaded with them: jet_spawn.cpp
// PreloadJets), so each twin costs ~10 KB of SGO and no model of its own. `mark`: what its mission_setup writes.
struct CatchFile {
    const char* name;
    float mark;
    const wchar_t* sgo;
    const wchar_t* file;
    bool player;   // a player jet's SGO (preloaded whatever the ini says, as before)
};
enum CatchWith : int { kCatchNone=-1, kCatchPlayerFighter, kCatchPlayerStrike, kCatchInterceptor, kCatchFighter, kCatchMultirole,
                       kCatchGunship, kCatchDrone };
inline constexpr CatchFile kCatchFiles[]={
    {"player-fighter",7201.0f,L"app:/object/edf6vc_pjet_fighter.sgo",L"EDF6VC_PJET_FIGHTER.SGO",true},
    {"player-strike",7202.0f,L"app:/object/edf6vc_pjet_strike.sgo",L"EDF6VC_PJET_STRIKE.SGO",true},
    {"interceptor",7003.0f,L"app:/object/edf6vc_fly_interceptor.sgo",L"EDF6VC_FLY_INTERCEPTOR.SGO",false},
    {"fighter",7002.0f,L"app:/object/edf6vc_fly_fighter.sgo",L"EDF6VC_FLY_FIGHTER.SGO",false},
    {"multirole",7004.0f,L"app:/object/edf6vc_fly_multirole.sgo",L"EDF6VC_FLY_MULTIROLE.SGO",false},
    {"gunship",7011.0f,L"app:/object/edf6vc_fly_gunship.sgo",L"EDF6VC_FLY_GUNSHIP.SGO",false},
    {"drone",7006.0f,L"app:/object/edf6vc_fly_drone.sgo",L"EDF6VC_FLY_DRONE.SGO",false},
};
constexpr int kCatchFileCount=static_cast<int>(sizeof(kCatchFiles)/sizeof(kCatchFiles[0]));
// Why a row is caught by what it is (the catch's log line).
constexpr const char* kOwnTwin="its own kind's requested twin";
constexpr const char* kStrikeTwin="no requested twin of its own: the player strike jet, the same airframe, model and stores";
constexpr const char* kBomberCatch="a stock bomber a strike jet took over (no SGO of ours to make it): the player strike jet";
constexpr const char* kCarrierCatch="a 59 x 77 m rotor craft (the catch is a wing's flight): the player fighter";
constexpr const char* kDnCatch="a Dreadnought fighter (no player twin of its own): the player fighter";
constexpr const char* kXmCatch="an X-Morph jet (its twin is the model pack's, not always there): the player fighter";
constexpr const char* kC130Catch="a support C-130 (no twin of its own): the player strike jet";
constexpr const char* kHelicarrierCatch="a support Helicarrier, 46 x 80 m (no twin of its own; the catch is a wing's flight): the player fighter";
constexpr const char* kArsenalCatch="the Arsenal Bird, 200 x 43 m (no twin of its own; the catch is a wing's flight): the player fighter";
constexpr const char* kM101Catch="an Arsenal Bird's M101 drone (the model pack's, no twin of its own): the player fighter";
constexpr const char* kSupportCatch="a support call's aircraft (its kind in a Dreadnought model, no twin of its own): a player jet";
constexpr const char* kChargeCatch="a rotor drone its own charge destroys (the catch is a wing's flight): the player fighter";

// The player's flight model's numbers (playerjet.cpp Kind, the same fields and units).
struct Perf {
    const char* name;
    int mark;
    float minAir,rotate,top,thrust,brake,maxG,corner,roll,landMax,ram;
    float cruise;                 // m/s: what the lever let go levels at (a wing's; a rotor craft's 0)
    const aero::Airframe* air;    // the real aircraft a wing flies as (aero.h); a rotor craft's nullptr
};

struct Boardable {
    Body body;
    Airframe frame;
    Arm arm;
    Perf perf;
    CatchWith catchWith;   // the jet made to catch the player who left it in the air, when it cannot (kCatchFiles)
    const char* catchWhy;
};

constexpr float kMinAirOver=1.1f,kRotateStall=1.25f,kLandOver=40.0f,kLeastRoll=1.0f,kRotorTouch=6.0f;

constexpr float Root(float x) noexcept { return aero::Sqrt(x); }
constexpr float Most(float a,float b) noexcept { return a>b ? a : b; }

// A wing's Perf as the airframe `a` (see the file comment); `roll` rad/s, `ram` m (its ram's blast radius, half its size).
constexpr Perf AeroWing(const char* name,float mark,const aero::Airframe& a,float roll,float ram) noexcept {
    const float stall=aero::Stall(a),rotate=kRotateStall*stall,top=aero::Level(a,1.0f);
    return Perf{name,static_cast<int>(mark),kMinAirOver*stall,rotate,top,aero::Thrust(a,1.0f,0.0f)/a.mass,
                0.5f*atmo::kRho0*top*top*a.brakeArea/a.mass,a.gLimit,aero::Corner(a),Most(roll,kLeastRoll),rotate+kLandOver,ram,
                aero::Level(a,aero::kLever),&a};
}
// A wing the NPC row n flies, as the airframe `a`: its roll is the NPC's (+0.2).
constexpr Perf Wing(const char* name,float mark,const jet::Kind& n,const aero::Airframe& a,float ram) noexcept {
    return AeroWing(name,mark,a,n.roll+0.2f,ram);
}
constexpr Perf Rotor(const char* name,float mark,const jet::Kind& n,float ram) noexcept {
    return Perf{name,static_cast<int>(mark),0.0f,0.0f,n.cruise,n.thrust,n.brake,n.maxG,0.0f,n.roll,kRotorTouch,ram,0.0f,nullptr};
}

// The stock bomber as a flight row (see the file comment): 180 m/s cruise and attack, the strike jet's least speed,
// a heavy airframe's thrust, brake, g and roll (the NPC flies its bombing run at kBombG 1.5 g: jet_flight.cpp).
inline constexpr jet::Kind kStockBomber{jet::Role::strike,"bomber",jet::Prefer::ground,jet::FlightModel::wing,jet::Weapon::guns,
                                        jet::Pose::elevons,nullptr,180.0f,180.0f,85.0f,8.0f,12.0f,3.0f,1.0f,450.0f,0.0f,0.0f,0.0f,
                                        0.0f,0.0f,0.0f,0.0f,0.0f,0.0f,0.0f,0.0f,1.0f,0.0f,false,Body::strike};

constexpr const jet::Kind& Npc(jet::Role r) noexcept { return jet::KindOf(r); }
constexpr float MarkOf(Body b) noexcept { return jet::Row(b).mark; }

// `ram`: the ram's blast radius, half each model's size (pylib/vcobjects.py JETS): the bomber501 jets 25 m across (12),
// the interceptor 16 m (8), the multirole 26 m (13), the carrier 59 x 77 m (35), the drones 5.7 m long (3), the
// bomber401 bodies (gunship, BOMBER401) ~40 m (20). jet_bay.cpp ImpactDamage takes the impact charge nearest it.
inline constexpr Boardable kBoardable[]={
    {Body::strike,Airframe::wing,Arm::none,Wing("strike",MarkOf(Body::strike),Npc(jet::Role::strike),aero::kA10,12.0f),kCatchPlayerStrike,kStrikeTwin},
    {Body::fighter,Airframe::wing,Arm::none,Wing("fighter",MarkOf(Body::fighter),Npc(jet::Role::fighter),aero::kF16,12.0f),kCatchFighter,kOwnTwin},
    {Body::bomber401,Airframe::wing,Arm::none,Wing("bomber401",MarkOf(Body::bomber401),kStockBomber,aero::kB52,20.0f),kCatchPlayerStrike,kBomberCatch},
    {Body::bomber501_2,Airframe::wing,Arm::none,Wing("bomber501_2",MarkOf(Body::bomber501_2),kStockBomber,aero::kB52,12.0f),kCatchPlayerStrike,kBomberCatch},
    {Body::interceptor,Airframe::wing,Arm::none,Wing("interceptor",MarkOf(Body::interceptor),Npc(jet::Role::interceptor),aero::kF15,8.0f),kCatchInterceptor,kOwnTwin},
    {Body::multirole,Airframe::wing,Arm::none,Wing("multirole",MarkOf(Body::multirole),Npc(jet::Role::multirole),aero::kFA18,13.0f),kCatchMultirole,kOwnTwin},
    {Body::carrier,Airframe::rotor,Arm::drones,Rotor("carrier",MarkOf(Body::carrier),Npc(jet::Role::carrier),35.0f),kCatchPlayerFighter,kCarrierCatch},
    {Body::blastCarrier,Airframe::rotor,Arm::drones,Rotor("blastCarrier",MarkOf(Body::blastCarrier),Npc(jet::Role::carrier),35.0f),kCatchPlayerFighter,kCarrierCatch},
    {Body::dollCarrier,Airframe::rotor,Arm::drones,Rotor("dollCarrier",MarkOf(Body::dollCarrier),Npc(jet::Role::carrier),35.0f),kCatchPlayerFighter,kCarrierCatch},
    {Body::drone,Airframe::wing,Arm::none,Wing("drone",MarkOf(Body::drone),Npc(jet::Role::drone),aero::kXQ58,3.0f),kCatchDrone,kOwnTwin},
    {Body::blast,Airframe::rotor,Arm::charge,Rotor("blast",MarkOf(Body::blast),Npc(jet::Role::blast),3.0f),kCatchPlayerFighter,kChargeCatch},
    {Body::doll,Airframe::rotor,Arm::charge,Rotor("doll",MarkOf(Body::doll),Npc(jet::Role::doll),3.0f),kCatchPlayerFighter,kChargeCatch},
    {Body::gunship,Airframe::wing,Arm::shells,Wing("gunship",MarkOf(Body::gunship),Npc(jet::Role::gunship),aero::kAC130,20.0f),kCatchGunship,kOwnTwin},
    // The Dreadnought's fighters (29, 30, 28 m across; the interceptor 30 m long): its hangar's, crewless.
    {Body::dnFighter,Airframe::wing,Arm::none,Wing("dnFighter",MarkOf(Body::dnFighter),Npc(jet::Role::fighter),aero::kF16,14.0f),kCatchPlayerFighter,kDnCatch},
    {Body::dnDefender,Airframe::wing,Arm::none,Wing("dnDefender",MarkOf(Body::dnDefender),Npc(jet::Role::fighter),aero::kF16,15.0f),kCatchPlayerFighter,kDnCatch},
    {Body::dnBomber,Airframe::wing,Arm::none,Wing("dnBomber",MarkOf(Body::dnBomber),Npc(jet::Role::strike),aero::kA10,14.0f),kCatchPlayerFighter,kDnCatch},
    {Body::dnInterceptor,Airframe::wing,Arm::none,Wing("dnInterceptor",MarkOf(Body::dnInterceptor),Npc(jet::Role::interceptor),aero::kF15,15.0f),kCatchPlayerFighter,kDnCatch},
    // The X-Morph jets (5.7, 4.8, 12.3, 20.1 m across): requested to fly (tools/calls.py EDF6VC_CALL_XM_*).
    {Body::xmFighter,Airframe::wing,Arm::none,Wing("xmFighter",MarkOf(Body::xmFighter),Npc(jet::Role::fighter),aero::kF16,4.0f),kCatchPlayerFighter,kXmCatch},
    {Body::xmAttack,Airframe::wing,Arm::none,Wing("xmAttack",MarkOf(Body::xmAttack),Npc(jet::Role::multirole),aero::kFA18,5.0f),kCatchPlayerFighter,kXmCatch},
    {Body::xmHeavyAttack,Airframe::wing,Arm::none,Wing("xmHeavyAttack",MarkOf(Body::xmHeavyAttack),Npc(jet::Role::multirole),aero::kFA18,7.0f),kCatchPlayerFighter,kXmCatch},
    {Body::xmBomber,Airframe::wing,Arm::none,Wing("xmBomber",MarkOf(Body::xmBomber),Npc(jet::Role::strike),aero::kA10,10.0f),kCatchPlayerFighter,kXmCatch},
    // The support calls' aircraft (jet_internal.h Body::sup*: the real A-10, J-20, MiG-31 and J-16, 17.6 / 13.0 / 13.5 /
    // 14.7 m across), each flown as its kind; caught by a player jet (no twin of its own): the strike jet's the player strike
    // jet, the others' the player fighter.
    {Body::supStrike,Airframe::wing,Arm::none,Wing("supStrike",MarkOf(Body::supStrike),Npc(jet::Role::strike),aero::kA10,9.0f),kCatchPlayerStrike,kSupportCatch},
    {Body::supFighter,Airframe::wing,Arm::none,Wing("supFighter",MarkOf(Body::supFighter),Npc(jet::Role::fighter),aero::kF16,7.0f),kCatchPlayerFighter,kSupportCatch},
    {Body::supInterceptor,Airframe::wing,Arm::none,Wing("supInterceptor",MarkOf(Body::supInterceptor),Npc(jet::Role::interceptor),aero::kF15,7.0f),kCatchPlayerFighter,kSupportCatch},
    {Body::supMultirole,Airframe::wing,Arm::none,Wing("supMultirole",MarkOf(Body::supMultirole),Npc(jet::Role::multirole),aero::kFA18,7.5f),kCatchPlayerFighter,kSupportCatch},
    // The support's C-130s (jet_internal.h Body::transportPlane, Body::c130Gunship: 40 m across, 30 m long): the paratroop
    // plane flown as the strike jet, the AC-130 flown and crewed as the gunship.
    {Body::transportPlane,Airframe::wing,Arm::none,Wing("transportPlane",MarkOf(Body::transportPlane),Npc(jet::Role::strike),aero::kC130,20.0f),kCatchPlayerStrike,kC130Catch},
    {Body::c130Gunship,Airframe::wing,Arm::shells,Wing("c130Gunship",MarkOf(Body::c130Gunship),Npc(jet::Role::gunship),aero::kAC130,20.0f),kCatchPlayerStrike,kC130Catch},
    // The support's Helicarriers (jet_internal.h Body::supCarrier ..: 46 m across, 80 m long): flown as the carriers.
    {Body::supCarrier,Airframe::rotor,Arm::drones,Rotor("supCarrier",MarkOf(Body::supCarrier),Npc(jet::Role::carrier),35.0f),kCatchPlayerFighter,kHelicarrierCatch},
    {Body::supBlastCarrier,Airframe::rotor,Arm::drones,Rotor("supBlastCarrier",MarkOf(Body::supBlastCarrier),Npc(jet::Role::carrier),35.0f),kCatchPlayerFighter,kHelicarrierCatch},
    {Body::supDollCarrier,Airframe::rotor,Arm::drones,Rotor("supDollCarrier",MarkOf(Body::supDollCarrier),Npc(jet::Role::carrier),35.0f),kCatchPlayerFighter,kHelicarrierCatch},
    // The Arsenal Bird (jet_internal.h Body::arsenalCarrier: 200 m across, 43 m long; 2026-11-28) flown as the Helicarriers
    // are, a rotor carrier, on its own kind's numbers (Role::arsenal: slow, heavy); its M101 (Body::m101Drone) as the
    // carrier's gun drone is (the gun drone's numbers).
    {Body::arsenalCarrier,Airframe::rotor,Arm::drones,Rotor("arsenalCarrier",MarkOf(Body::arsenalCarrier),Npc(jet::Role::arsenal),50.0f),kCatchPlayerFighter,kArsenalCatch},
    {Body::m101Drone,Airframe::wing,Arm::none,Wing("m101Drone",MarkOf(Body::m101Drone),Npc(jet::Role::drone),aero::kXQ58,3.0f),kCatchPlayerFighter,kM101Catch},
};
constexpr int kBoardableCount=static_cast<int>(sizeof(kBoardable)/sizeof(kBoardable[0]));

// Each row's body flies its row's way (a rotor role is a rotor craft), is a jet body (a mark), not the enemy's,
// and no body is listed twice; a wing can idle above its 1 g speed, lift off past it and land at it.
constexpr bool BoardableConsistent() noexcept {
    for(int i=0;i<kBoardableCount;++i) {
        const Boardable& b=kBoardable[i];
        const jet::BodyRow& row=jet::Row(b.body);
        const bool rotor=jet::KindOf(row.role).flight==jet::FlightModel::rotor;
        if(row.mark<=0.0f || row.hostile || rotor!=(b.frame==Airframe::rotor) || b.perf.mark!=static_cast<int>(row.mark))return false;
        for(int k=i+1;k<kBoardableCount;++k)if(kBoardable[k].body==b.body)return false;
        const Perf& p=b.perf;
        if(b.frame==Airframe::wing &&
           !(p.minAir*p.minAir*p.maxG>p.corner*p.corner && p.rotate>p.minAir && p.top>p.rotate+20.0f && p.landMax>p.rotate))return false;
        if(p.top<=0.0f || p.thrust<=0.0f || p.roll<=0.0f || p.ram<=0.0f)return false;
    }
    return true;
}
static_assert(BoardableConsistent(),"kBoardable: rotor rows rotor craft, jet bodies of our side once each, flyable wings");

// A rotor craft's height over the floor (docs/re/player-jet-re.md §14). The ground probe (body506.cpp GroundClearance)
// measures from the vehicle's position, which on a 506 is its collision box's centre (heli_rigid_body[0]), while the
// drawn model's origin, its lowest point (pylib/jet_models.py grounded), is its mesh bone, `rest` m under it. The rotor
// flight (HoverStep, HoverDone, RotorHail) reads "on the ground" as under kTouch (3 m): the carrier's position is
// 8.516 m over its bottom, so standing on the ground it read 9 m up (2026-10-06 14:56:55, "air ... 9 m over the
// ground"): never set down, never parked, left on the ground it was handed back to its NPC pilot as if in the air, a
// called-down one never reached its spot. Its clearance is its bottom's: the position's less `rest`. Wings use the
// same convention: a larger wing's centre may stay above kTouch even while its collision body rests on the ground.
constexpr float kRestMost=100.0f;   // m: a rest no airframe of ours has (the bone not where it should be: none)
// The rest from the position's height and the mesh bone's: 0 when it is not a plausible one (or NaN).
constexpr float RestHeight(float posY,float meshY) noexcept {
    const float r=posY-meshY;
    return r>0.0f && r<kRestMost ? r : 0.0f;
}
// The bottom's clearance from the position's (`none`: no ground seen, kept).
constexpr float BottomClear(float clear,float rest,float none) noexcept { return clear==none ? clear : clear-rest; }
static_assert(BottomClear(8.516f,RestHeight(108.516f,100.0f),-1e9f)<0.01f,"a carrier standing on the ground is on it");
static_assert(BottomClear(20.0f,RestHeight(108.516f,100.0f),-1e9f)>11.0f,"a carrier 11.5 m up is in the air");
static_assert(RestHeight(100.0f,108.0f)==0.0f && RestHeight(500.0f,100.0f)==0.0f,"no rest from a bone out of place");
static_assert(BottomClear(-1e9f,8.0f,-1e9f)==-1e9f,"no ground stays no ground");
// The catch's jet of each row: one of kCatchFiles, a wing (a player jet, or a wing row's own kind: the catch is a wing's
// flight), its own kind's when it is its own mark; the player jets' marks are kKinds' (playerjet.cpp CatchOf).
constexpr bool CatchConsistent() noexcept {
    for(int i=0;i<kCatchFileCount;++i)
        for(int k=i+1;k<kCatchFileCount;++k)if(kCatchFiles[k].mark==kCatchFiles[i].mark)return false;
    for(const Boardable& b:kBoardable) {
        if(b.catchWith<0 || b.catchWith>=kCatchFileCount || !b.catchWhy)return false;
        const CatchFile& c=kCatchFiles[b.catchWith];
        const bool own=c.mark==jet::Row(b.body).mark;
        if(c.player==own || (own && b.frame!=Airframe::wing) || (own!=(b.catchWhy==kOwnTwin)))return false;
    }
    return true;
}
static_assert(CatchConsistent(),"kBoardable catchWith: a wing, its own kind's twin or a player jet, said why");

// The row of body `b`, or nullptr (not boardable).
constexpr const Boardable* Row(Body b) noexcept {
    for(const auto& r:kBoardable)if(r.body==b)return &r;
    return nullptr;
}
}  // namespace pjet
}  // namespace crew
