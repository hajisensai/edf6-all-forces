// The jets' IndirectFireControl users (jet.cpp): the bomb bay of a jet that takes over a bomber, the gunship's
// shells and its cannon, and the impact charges (ImpactDamage) a crash of the plugin's aircraft sets off.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "jet_internal.h"
#include "physical_recoil.h"
#include "py_consts.inc"
#include "preload_set.h"
#include "online_authority.h"
#include "vehicleram.h"
#include "gunmuzzle.h"
#include "ifc_model.h"
#include "scene_object.h"
#include <malloc.h>
#include <cstdio>
#include <cwchar>
#include "config.h"
#include "plugin_log.h"
#include "bay_rounds.h"
#include "cannon_fx.h"
#include <algorithm>
#include "plugin_body.h"

namespace crew {
namespace jet {
namespace {
// The bomb bay of a jet that takes over a bomber (JetLaunchBomber): an IndirectFireControl of its own, set
// up as BombingPlane_Init (0x5AABB0) sets up the bomber's (plane+0xC20) and driven as the bomber's update
// (0x5AB240) drives it: opened (0x2B4340) when the target is fireDist ahead along the line, which is what
// the bomber computes into +0xC14 (frames of fire (0x2B8470: (shots-1) x (interval+1)) x speed a frame x
// target_adjust + target_distance), then stepped once a frame (0x2B95A0) with the drop point (+0x20, each
// bomb lands on it within the spread: the shot is solved ballistically onto it) and the release point the
// jet itself (+0x300, used as +0x2F9 says). The stock bomber moves its fixed speed a frame (0x5AB240), so
// its drop point does too and the carpet is frames x speed a frame long; ours moves the same, a step at a
// time (BayFrame), whatever the jet's real flight does meanwhile.
// The bombs are the bomber's: its bombing_plane_param, damage, spread, seed and owner.
constexpr unsigned kIfcCtor=0x2B3940,kIfcDtor=0x2B3C90,kIfcConfig=0x2B5F40,kIfcOwner=0x2B8390,kIfcDamage=0x2B82E0,
                   kIfcSpread=0x2B8460,kIfcFrames=0x2B8470,kIfcOpen=0x2B4340,kIfcStep=0x2B95A0,kIfcDone=0x2B7B90;
constexpr std::size_t kIfcSize=0x600,kIfcAim=0x20,kIfcShots=0x2F0,kIfcBallistic=0x2F8,kIfcFromJet=0x2F9,kIfcFrom=0x300;
// ms the bay's last bombs (and a cluster's bomblets) still pass the bomber's flight after it closes.
constexpr ULONGLONG kBombClearMs=15000;
struct Sig { unsigned rva; unsigned char bytes[12]; };
const Sig kBaySigs[]={
    {kIfcCtor,{0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x4C,0x24,0x08,0x57,0x48}},
    {kIfcDtor,{0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48}},
    {kIfcConfig,{0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x54}},
    {kIfcOwner,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48}},
    {kIfcDamage,{0xF3,0x0F,0x11,0x89,0xDC,0x00,0x00,0x00,0xC3,0xCC,0xCC,0xCC}},
    {kIfcSpread,{0xF3,0x0F,0x11,0x89,0x24,0x02,0x00,0x00,0xC3,0xCC,0xCC,0xCC}},
    {kIfcFrames,{0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,0x89}},
    {kIfcOpen,{0x48,0x8B,0x81,0xC0,0x02,0x00,0x00,0x0F,0x57,0xC0,0x48,0xBA}},
    {kIfcStep,{0x48,0x8B,0xC4,0x48,0x89,0x58,0x10,0x48,0x89,0x70,0x18,0x48}},
    {kIfcDone,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89}},
};
bool bayOk=false;        // the spawn functions matched (InstallJets) and the bay's (kBaySigs)

// A bomber's model -> its body: the mesh bone that names it (bone records as jet_flight.cpp's kInstBones says).
constexpr std::size_t kInstBones=0x10;   // the bone count and record size: body506.h
struct BomberModel { const wchar_t* bone; JetBody body; };
const BomberModel kBomberModels[]={{L"bomber501_2",JetBody::bomber501_2},{L"bomber401",JetBody::bomber401}};

// Shells (Shell): a DemoIndirectFire object (docs/re/mission-airstrike-re.md, docs/re/carrier-laser-re.md §2-3) made
// with CreateObject as carrierlaser.cpp's beams are, and fired once by the plugin's aircraft: owned by it (its IFC
// takes the owner's team every step: team, kills, its own hull not hit), started from where it says (+0x2F9 /
// +0x300) and aimed (+0x20), its damage written (+0xDC). The object deletes itself when done. The IFC calls are
// the bay's (bayOk); the object's class is checked by its vtable.
constexpr unsigned kDemoVtable=0x17D4B20;
constexpr std::size_t kDemoIfc=0x170;
bool shellsOk=false;     // bayOk, and the DemoIndirectFire vtable is there
// The stock artillery object the smoke capture fires (StockStrike): preloaded only with SmokeProbe and SmokeProbeCapture.
const wchar_t kStockStrikeSgo[]=L"app:/object/DemoIndirectFireE50.sgo";
bool stockStrikeReady=false;
// The gunship's shells (GunshipFire): the missions' whale gunship round, DEMOGUNSHIPFIREE25 (one RocketBullet01
// round at 8 m/frame, 10 m blast, 60 frames before it goes), from the gunship itself at its target's lock
// point, so it is seen leaving the gunship instead of the stock off-screen sky point.
constexpr ULONGLONG kGunshipGapMs=2500;   // between shells
constexpr float kGunshipReach=1800.0f;    // m from the gunship to its target at the most
constexpr float kGunshipDamage=300.0f;    // a shell's damage at the base tier, times the gunship's (Tier; the SGO's own is the missions' 250)
const wchar_t kGunshipSgo[]=L"app:/object/demogunshipfiree25.sgo";
bool gunshipReady=false;                  // the shell SGO was preloaded for this mission (PreloadShells)
// The gunship's long-range side cannon (CannonShot; docs/manual 炮舰机的机炮, the user 2026-10-05: "炮舰机应该加装远距离
// 机炮", an AC-130's 30-40 mm side gun): tools/make_jets.py's EDF6VC_GUNSHIP_CANNON.SGO, an impact charge (the stock
// gunship's solid round, one round, no wait) made a 40 mm HE round: 16 m a frame (kCannonSpeed), no fall, 170 frames
// (2720 m, past kCannonReach), a 4 m blast, a thin orange tracer. Fired straight (IFC +0x2F8 = 0) from the gunship at
// its aim, a round every kCannonGapMs: 2 a second, at kCannonDamage a round at the base tier times the gunship's tier
// (Tier: the same factor the ram's damage takes, playerjet.cpp RamDamage, and the shells': every weapon of the plugin's
// grows with the mission's difficulty / the call's tier as the stock ones do, docs/manual), so 5 rounds in a shell's 2.5 s gap
// carry a shell's damage at any tier: as strong as the shells, but far, quick and exact where they are slow and wide. Its own
// gap: the shells and the cannon are two guns. Without the file (an install from before) there is no cannon: the
// gunship has its shells alone, as before.
constexpr ULONGLONG kCannonGapMs=500;
constexpr float kCannonReach=2500.0f;     // m from the gunship to what it fires at, at the most
constexpr float kCannonDamage=60.0f;      // a round's at the base tier
constexpr float kCannonSpeed=960.0f;      // m/s: the round's (make_jets.py CANNON_SPEED, 16 m a frame), for the NPCs' lead
const wchar_t kCannonSgo[]=L"app:/object/edf6vc_gunship_cannon.sgo";
const wchar_t kCannonFile[]=L"EDF6VC_GUNSHIP_CANNON.SGO";
// The gunship's 25 mm gatling (docs/manual 炮舰机的机炮, the user 2026-10-07: 「炮舰机的机炮等」应该有的挂载都要有; an AC-130's
// third gun, the GAU-12/U 25 mm, beside the 40 mm and the 105 mm): tools/make_jets.py's EDF6VC_GUNSHIP_GATLING.SGO, the
// cannon's impact charge made a 25 mm HEI round: 17 m a frame (kGatlingSpeed: 1020 m/s, the GAU-12's ~1040), no fall, 100
// frames (1700 m, past kGatlingReach), a 2 m blast (under the drill's 3 m: it does not break buildings, a 25 mm shell does
// not), a thinner, yellower tracer. A round every kGatlingGapMs (10 a second: the real gun's 1800 a minute is 30, but each
// round is one game object, docs/re/carrier-laser-re.md §3; 10 keeps a held trigger at ~16 rounds in the air) at
// kGatlingDamage, a fifth of the cannon's: 12 x 10 = 120 a second, as the cannon's 60 x 2 and the shells' 300 / 2.5 s: the
// three guns carry the same damage over time at any tier and trade it for reach and spread (shells 1800 m, wide; cannon
// 2500 m, exact; gatling 1500 m, quick, kGatlingSpread scattered). Its own gap: three guns, three gaps. Without the file
// (an install from before) there is no gatling: the gunship has the guns it had.
constexpr ULONGLONG kGatlingGapMs=100;
constexpr float kGatlingReach=1500.0f;    // m: shorter than the cannon's 2500 (a lighter round, the GAU-12's effective ~1.5 km)
constexpr float kGatlingDamage=12.0f;     // a round's at the base tier: a fifth of the cannon's 60
constexpr float kGatlingSpeed=1020.0f;    // m/s: the round's (make_jets.py GATLING_SPEED, 17 m a frame), for the NPCs' lead
constexpr float kGatlingSpread=0.004f;    // rad: the cone the rounds scatter in (4 mrad: 6 m across at its reach)
const wchar_t kGatlingSgo[]=L"app:/object/edf6vc_gunship_gatling.sgo";
const wchar_t kGatlingFile[]=L"EDF6VC_GUNSHIP_GATLING.SGO";
// The gunship's side guns as one table (GunShot / GunAtTarget fire either), in jet::SideGun's order. `ready`: its file
// installed and preloaded this mission (PreloadShells). Spread 0: every round on the aim (the cannon).
struct SideGunSpec {
    const wchar_t* sgo; const wchar_t* file; const char* name;
    ULONGLONG gapMs; float reach,damage,speed; gunmuzzle::Round round; float spread;
    bool ready;
};
SideGunSpec kSideGuns[]={
    {kCannonSgo,kCannonFile,"cannon",kCannonGapMs,kCannonReach,kCannonDamage,kCannonSpeed,gunmuzzle::kCannon,0.0f,false},
    {kGatlingSgo,kGatlingFile,"gatling",kGatlingGapMs,kGatlingReach,kGatlingDamage,kGatlingSpeed,gunmuzzle::kGatling,kGatlingSpread,false},
};
static_assert(sizeof(kSideGuns)/sizeof(kSideGuns[0])==static_cast<std::size_t>(SideGun::count),"jet::SideGun's order");
static_assert(kCannonSpeed==gunmuzzle::kCannon.speed*60.0f && kGatlingSpeed==gunmuzzle::kGatling.speed*60.0f,
              "a side gun's lead speed is its round's (gunmuzzle.h)");
SideGunSpec& GunOf(SideGun g) noexcept { return kSideGuns[static_cast<int>(g)]; }
bool& cannonReady=kSideGuns[0].ready;
// Impact charges (ImpactDamage): tools/make_jets.py's EDF6VC_IMPACT_*.SGO, the gunship round made a one-round,
// no-wait GrenadeBullet01 that bursts at the end of its kImpact life (or on what it meets first), its blast
// radius the charge's (indirect_fire_param #9 AmmoExplosion): a blast's radius is the SGO's, so one charge per
// radius; its damage the plugin writes. Fired straight (IFC +0x2F8 = 0) from kImpactDrop over the impact point
// down onto it, it bursts there. The blast spares the owner's team's friends: the IFC's team is its owner's.
// In make_jets.py's IMPACT_FILES order (appended there, appended here: tools/selftest.py holds the two equal); the
// pick is by radius (ChargeFor), not by place. 2, 4 and 12 m came with the ground vehicles' ram (vehicleram.cpp: a
// foot, a fist, a hull's slab are a few metres) and to give the jets their own size (a 12 m strike jet had a 16 m
// blast); an install from before has the four others alone and takes the nearest of those (logged).
struct Charge { const wchar_t* sgo; const wchar_t* file; float radius; };
const Charge kCharges[]={
    {L"app:/object/edf6vc_impact_08.sgo",L"EDF6VC_IMPACT_08.SGO",8.0f},
    {L"app:/object/edf6vc_impact_16.sgo",L"EDF6VC_IMPACT_16.SGO",16.0f},
    {L"app:/object/edf6vc_impact_32.sgo",L"EDF6VC_IMPACT_32.SGO",32.0f},
    {L"app:/object/edf6vc_impact_64.sgo",L"EDF6VC_IMPACT_64.SGO",64.0f},
    {L"app:/object/edf6vc_impact_02.sgo",L"EDF6VC_IMPACT_02.SGO",2.0f},
    {L"app:/object/edf6vc_impact_04.sgo",L"EDF6VC_IMPACT_04.SGO",4.0f},
    {L"app:/object/edf6vc_impact_12.sgo",L"EDF6VC_IMPACT_12.SGO",12.0f},
};
constexpr int kChargeCount=static_cast<int>(sizeof(kCharges)/sizeof(kCharges[0]));
bool chargeReady[kChargeCount]{};         // preloaded this mission (PreloadShells)
float chargeRadii[kChargeCount]{};        // kCharges' radii, for ram::NearestCharge
bool chargeAll[kChargeCount]{};           // every one (the nearest there would be with all installed)
int missionCount=0;                       // PreloadShells calls: the missing-charge note once a mission
// m over the impact the charge starts, straight down (make_jets.py IMPACT_*: 10 m a frame for 6 frames, bursting on
// what it meets: the ground under the impact, or the enemy rammed in the air)
constexpr float kImpactDrop=2.0f;
// The drill tank's charge (DrillCharge, drill.cpp): tools/make_drill.py's EDF6VC_DRILL_CHARGE.SGO, the impact charges'
// recipe with a small blast (pylib/vcobjects.py DRILL_CHARGE: 4 m, at least the 3 m from which a blast breaks buildings,
// docs/re/drill-re.md §3) and a short flight (from the drill's base along its axis, it meets what the drill touches).
using pyconst::kDrillChargeSgo;
using pyconst::kDrillChargeFile;
bool drillReady=false;                    // preloaded this mission (PreloadShells)
// The EMC's rounds (emc.cpp, EmcFire; pylib/vcobjects.py EMC_*, tools/make_emc.py): its beam, its charge's glow, the
// break charge it fires at each building on its line and the blast at its end; then the Sazabi's beams (sazabi.cpp;
// pylib/vcobjects.py SAZABI_ROUND_FILES, tools/make_sazabi.py). Order: EmcRound's.
// `model`: its round's class builds the firing weapon's model from the InitParam (BarrierBullet01, ifc_model.h):
// the SGO carries an animation_model and EmcFire hands it to the IFC before it fires.
struct EmcFile { const wchar_t* sgo; const wchar_t* file; const char* name; bool model=false; };
const EmcFile kEmcFiles[]={
    {L"app:/object/edf6vc_emc_beam.sgo",L"EDF6VC_EMC_BEAM.SGO","beam"},
    {L"app:/object/edf6vc_emc_sight.sgo",L"EDF6VC_EMC_SIGHT.SGO","sight"},
    {L"app:/object/edf6vc_emc_break.sgo",L"EDF6VC_EMC_BREAK.SGO","break charge"},
    {L"app:/object/edf6vc_emc_blast.sgo",L"EDF6VC_EMC_BLAST.SGO","blast"},
    {L"app:/object/edf6vc_sz_mega.sgo",L"EDF6VC_SZ_MEGA.SGO","Sazabi mega particle cannon"},
    {L"app:/object/edf6vc_sz_charge.sgo",L"EDF6VC_SZ_CHARGE.SGO","Sazabi charge"},
    {L"app:/object/edf6vc_sz_funnel.sgo",L"EDF6VC_SZ_FUNNEL.SGO","Sazabi funnel beam"},
    {L"app:/object/edf6vc_proteus_shield.sgo",L"EDF6VC_PROTEUS_SHIELD.SGO","Proteus shield",true},   // tools/make_proteus.py
    // the ultimate strike's (ultimate.cpp; pylib/vcobjects.py ULT_FILES, tools/make_ultimate.py)
    {L"app:/object/edf6vc_ult_bolt.sgo",L"EDF6VC_ULT_BOLT.SGO","ultimate bolt"},
    {L"app:/object/edf6vc_ult_spark.sgo",L"EDF6VC_ULT_SPARK.SGO","ultimate spark"},
    {L"app:/object/edf6vc_ult_blast.sgo",L"EDF6VC_ULT_BLAST.SGO","ultimate blast"},
    // the long-range barrages' (barrage.cpp; pylib/vcobjects.py BARRAGE_FILES, tools/make_barrage.py)
    {L"app:/object/edf6vc_barrage_round.sgo",L"EDF6VC_BARRAGE_ROUND.SGO","barrage round"},
    {L"app:/object/edf6vc_barrage_burst.sgo",L"EDF6VC_BARRAGE_BURST.SGO","barrage burst"},
    {L"app:/object/edf6vc_barrage_missile.sgo",L"EDF6VC_BARRAGE_MISSILE.SGO","barrage missile"},
    // the Andryusha's bomblets (andryusha.cpp; pylib/vcobjects.py ANDRYUSHA_BOMBLET_FILES, tools/make_katyusha.py)
    {L"app:/object/edf6vc_andryusha_blast.sgo",L"EDF6VC_ANDRYUSHA_BLAST.SGO","Andryusha bomblet blast"},
    {L"app:/object/edf6vc_andryusha_fire.sgo",L"EDF6VC_ANDRYUSHA_FIRE.SGO","Andryusha bomblet fire"},
};
constexpr int kEmcCount=static_cast<int>(sizeof(kEmcFiles)/sizeof(kEmcFiles[0]));
static_assert(kEmcCount==static_cast<int>(EmcRound::andryushaFire)+1,"kEmcFiles is indexed by EmcRound");
bool emcReady[kEmcCount]{};               // preloaded this mission (PreloadShells)
// The Dreadnought's turrets' rounds (dreadnought_turrets.inc kGuns, DreadnoughtRound; tools/make_dreadnought.py
// TURRET_ROUNDS): each kind of its secondary guns fires the round of the fixed emplacement made of that gun (tools/
// make_tracked_combat.py GUNS['emp_<kind>']: its speed, life, blast and thickness, the E551 shell's tracer), the gunship
// cannon's recipe (one SolidBullet01, straight, no wait); a round's damage the emplacement's (AmmoDamage) at the ship's
// tier. An install from before them: the gunship cannon's round, at its damage (DreadnoughtRound says so once a mission).
struct DnRound { const wchar_t* sgo; const wchar_t* file; const char* name; float damage; };
const DnRound kDnRounds[]={
    {L"app:/object/edf6vc_dn_round_mid.sgo",L"EDF6VC_DN_ROUND_MID.SGO","SecMid",120.0f},
    {L"app:/object/edf6vc_dn_round_short.sgo",L"EDF6VC_DN_ROUND_SHORT.SGO","SecShort",700.0f},
    {L"app:/object/edf6vc_dn_round_long.sgo",L"EDF6VC_DN_ROUND_LONG.SGO","SecLong",450.0f},
};
constexpr int kDnRoundCount=static_cast<int>(sizeof(kDnRounds)/sizeof(kDnRounds[0]));
bool dnRoundReady[kDnRoundCount]{};       // preloaded this mission (PreloadShells)
int dnRoundSaid=-1;                       // the mission (missionCount) a missing round was said in
// The IFC's own copy of the round's AmmoSize (#7), AmmoHitSizeAdjust (#8) and AmmoExplosion (#9), as its config 0x2B5F40
// writes them (r14 = the IFC: 0x2B6A15 movss [r14+0x100],xmm0; 0x2B6AC7 movss [r14+0x104],xmm0; 0x2B68C5 movss
// [r14+0xF0],xmm0; docs/re/carrier-laser-re.md §3): a round takes its InitParam (IFC +0x70 on) when it is fired, so a write here
// changes the rounds fired after it (RoundSize, RoundBlast; BarrageFire's mark).
constexpr std::size_t kIfcAmmoSize=0x100,kIfcAmmoHit=0x104,kIfcAmmoBlast=0xF0;
const Sig kIfcAmmoSigs[]={
    {0x2B6A15,{0xF3,0x41,0x0F,0x11,0x86,0x00,0x01,0x00,0x00,0x66,0x3B,0xC6}},
    {0x2B6AC7,{0xF3,0x41,0x0F,0x11,0x86,0x04,0x01,0x00,0x00,0x66,0x3B,0xC6}},
    {0x2B68C5,{0xF3,0x41,0x0F,0x11,0x86,0xF0,0x00,0x00,0x00,0x66,0x3B,0xC6}},
};
bool ifcAmmoOk=false;
// The IFC's frames before its first round (indirect_fire_param #15: config 0x2B5F40 reads index 15 (0x2B61ED) and writes it
// here (0x2B624D); the step 0x2B95A0 counts it down a frame at a time (0x2B97BC / 0x2B97D3) and fires only at 0, from +0x300
// as it is then (0x2B9B7D)). The plugin fires its rounds when it means them to leave, from where it says: ShellMake zeroes
// this. The stock DEMOGUNSHIPFIREE25 waits 60 frames (the missions' gunship is a sound off-screen, its round arriving a
// second later): a round of the plugin's then left from where its shooter had been a second before, 120 m behind a gunship
// circling at 120 m/s (the user, 2026-10-06: 「炮舰机的轰炸炮弹，感觉在飞机后面出现的」), and the Proteus's salvo led its
// target a second short. The plugin's own SGOs (cannon, impact, drill, EMC) already wait 0.
constexpr std::size_t kIfcWait=0x2D8;
const Sig kIfcWaitSigs[]={
    {0x2B624D,{0x41,0x89,0x86,0xD8,0x02,0x00,0x00,0x66,0x41,0x3B,0xCD,0x74}},
    {0x2B97BC,{0x41,0x8B,0x86,0xD8,0x02,0x00,0x00,0x41,0xBF,0xFF,0xFF,0xFF}},
    {0x2B97D3,{0x41,0x89,0x86,0xD8,0x02,0x00,0x00,0x48,0x8B,0x4D,0xE8,0x48}},
};
bool ifcWaitOk=false;
// The round model's contract (ifc_model.h): a BarrierBullet01 builds its model from InitParam +0x1B0; the InitParam
// ctor leaves it valueless; a DemoIndirectFire's SGO root is at +0x100, read with the variant's find / get visitors.
const Sig kIfcModelSigs[]={
    {0x28FCEC,{0x4C,0x8D,0x86,0xB0,0x01,0x00,0x00,0x45,0x8D,0x4E,0x01,0x49}},   // lea r8,[rsi+0x1B0] (then 0x6BB890)
    {0x28FD02,{0xE8,0x89,0xBB,0x42,0x00,0x49,0x8D,0x8F,0x40,0x12,0x00,0x00}},   // call 0x6BB890
    {0x100321,{0x66,0x89,0xBB,0xC0,0x01,0x00,0x00,0x48,0x89,0xB3,0xC8,0x01}},   // InitParam: +0x1C0 = 0xFFFF
    {0x5B56F9,{0x48,0x8D,0x9F,0x00,0x01,0x00,0x00,0x0F,0xB7,0x43,0x10,0x41}},   // DemoIndirectFire: SGO root +0x100
    {0x5B5723,{0x4D,0x8B,0x84,0xC4,0xA8,0xEB,0x79,0x01,0x48,0x8D,0x54,0x24}},   // ...its find visitor (0x179EBA8)
    {0x5B5767,{0x4D,0x8B,0x84,0xC4,0xF0,0xEA,0x79,0x01,0x48,0x8D,0x54,0x24}},   // ...its get visitor (0x179EAF0)
};
bool ifcModelOk=false;

using PreloadFn=void(*)(void*,const wchar_t*,std::int32_t,std::int32_t);
constexpr unsigned kPreload=0x7A3780;

// A bay set up from a bomber's payload (see kIfcCtor); `fireDist` gets where it opens at `perFrame`
// metres a frame. nullptr when it cannot be made.
unsigned char* BayMake(const BombLoad& l,float perFrame,float* fireDist) noexcept {
    auto ifc=static_cast<unsigned char*>(_aligned_malloc(kIfcSize,16));
    if(!ifc)return nullptr;
    std::memset(ifc,0,kIfcSize);
    __try {
        reinterpret_cast<void(*)(void*)>(image+kIfcCtor)(ifc);
        reinterpret_cast<void(*)(void*,const void*,std::int32_t)>(image+kIfcConfig)(ifc,l.param,l.seed);
        reinterpret_cast<void(*)(void*,const void*)>(image+kIfcOwner)(ifc,l.owner);
        ifc[kIfcFromJet]=1;
        reinterpret_cast<void(*)(void*,float)>(image+kIfcDamage)(ifc,l.damage);
        reinterpret_cast<void(*)(void*,float)>(image+kIfcSpread)(ifc,l.spread);
        const std::int32_t frames=reinterpret_cast<std::int32_t(*)(void*)>(image+kIfcFrames)(ifc);
        *fireDist=static_cast<float>(frames)*perFrame*l.adjust+l.reach;
        return ifc;
    } __except(FaultLog("JET bay setup (left as is)",GetExceptionInformation())) {
        return nullptr;
    }
}

Body BodyOfBomber(JetBody b) noexcept {
    switch(b) {
        case JetBody::bomber401: return Body::bomber401;
        case JetBody::bomber501_2: return Body::bomber501_2;
        default: return Body::strike;
    }
}

unsigned char* ShellCreate(const wchar_t* sgo,const float* m,bool& ok) noexcept {
    __try { return scene::CreateSceneObject(m,sgo); }
    __except(FaultLog("JET shell create (off for this mission)",GetExceptionInformation())) {
        ok=false;
        return nullptr;
    }
}

// Shell `sgo` (preloaded: `ok`) fired by `owner` from `from` at `aim` with `damage` (see kDemoVtable): whether
// it was. `ok` goes false for the mission when the game cannot build it or it is no DemoIndirectFire.
// `straight`: the shot flies the line from `from` to `aim` (IFC +0x2F8 = 0), not the ballistic arc the IFC
// solves by default.
// The object (nullptr: not made), for a caller that keeps steering it (the EMC's beams: EmcFire).
unsigned char* ShellMake(const wchar_t* sgo,bool& ok,const unsigned char* owner,const float* from,const float* aim,float damage,
                         bool straight,const char* what,online::Shooter by=online::Shooter::vehicle,
                         const unsigned char* credit=nullptr) noexcept {
    if(!ok || !shellsOk || !At<void*>(image,kObjectMgr))return nullptr;
    // Online, the damage is dealt on the one machine where this round counts (online_authority.h ShotCounts: a player of
    // this machine at a registered vehicle's gun; else the vehicle's authority, its driver's machine or the host for an
    // NPC driver; for the plugin's own copies, the machine whose player made them). Every machine runs the ram, the drill,
    // the EMC and the guns on its own copy, so elsewhere the round still flies and bursts (the same sight) with no damage:
    // the hit counts once, not once per machine and not nowhere.
    if(damage>0.0f && !OnlineShotCounts(owner,by))damage=0.0f;
    alignas(16) const float m[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, from[0],from[1],from[2],1};
    unsigned char* const o=ShellCreate(sgo,m,ok);
    if(!o)return nullptr;
    __try {
        if(At<const void*>(o,0)!=image+kDemoVtable) {
            Log("JET %s: %p is no DemoIndirectFire: deleted, off for this mission",what,o);
            reinterpret_cast<DeleteFn>(image+kDelete)(o);
            ok=false;
            return nullptr;
        }
        unsigned char* const ifc=o+kDemoIfc;
        // The attacker the hit is credited to and judged by: the vehicle, or online the player of this machine who pulled
        // the trigger of a registered vehicle's gun (online_authority.h ShooterIsAttacker). Only with the bullets' collector
        // hook in (PassThrough: jet_hooks.cpp keeps such a round off the vehicle the player rides, SparesRide); without
        // it the vehicle stays the attacker (no self-hit; the coop hit authority may then drop the round).
        const unsigned char* attacker=PassThrough() ? OnlineAttacker(owner,by) : owner;
        if(At<std::int32_t>(attacker,kTeam)==kTeamVehicle) {
            if(credit && Readable(credit,kTeam+4) && At<std::int32_t>(credit,kTeam)!=kTeamVehicle)attacker=credit;
            else if(const auto* human=PlayerHuman(); human && Readable(human,kTeam+4) && At<std::int32_t>(human,kTeam)!=kTeamVehicle)attacker=human;
        }
        const void* const weak[2]={At<const void*>(attacker,kSelf),At<const void*>(attacker,kSelfCtrl)};
        reinterpret_cast<void(*)(void*,const void*)>(image+kIfcOwner)(ifc,weak);
        reinterpret_cast<void(*)(void*,float)>(image+kIfcDamage)(ifc,damage);
        ifc[kIfcFromJet]=1;
        if(straight)ifc[kIfcBallistic]=0;
        if(ifcWaitOk)Put<std::int32_t>(ifc,kIfcWait,0);   // it leaves on its first step, from `from` (see kIfcWait)
        alignas(16) const float st[4]={from[0],from[1],from[2],1.0f},am[4]={aim[0],aim[1],aim[2],1.0f};
        std::memcpy(ifc+kIfcFrom,st,16);std::memcpy(ifc+kIfcAim,am,16);
        // These calls bypass the stock Weapon shot entry. Only the actual
        // guns, never a bomb, impact charge or an EMC beam sharing this path.
        if(sgo==kGunshipSgo)gpufx::DirectCannon(owner,from,aim,10.f,false);
        else if(sgo==kGatlingSgo)gpufx::DirectCannon(owner,from,aim,2.f,true);
        else if(sgo==kCannonSgo)gpufx::DirectCannon(owner,from,aim,4.f,false);
        else for(const DnRound& r:kDnRounds)if(sgo==r.sgo) {
            gpufx::DirectCannon(owner,from,aim,std::clamp(r.damage/40.f,2.f,16.f),false);
            break;
        }
        return o;
    } __except(FaultLog("JET shell setup",GetExceptionInformation())){return nullptr;}
}

bool Shell(const wchar_t* sgo,bool& ok,const unsigned char* owner,const float* from,const float* aim,float damage,bool straight,
           const char* what,online::Shooter by=online::Shooter::vehicle,const unsigned char* credit=nullptr) noexcept {
    return ShellMake(sgo,ok,owner,from,aim,damage,straight,what,by,credit)!=nullptr;
}

// The charge for `radius` (a part's size: the blast follows it, never the damage): the preloaded one nearest it in ratio
// (vehicleram.h ram::NearestCharge); -1: none. When the nearest of all is not installed (an install from before the
// 2 / 4 / 12 m charges), the nearest that is, said once a mission per size asked.
int ChargeFor(float radius) noexcept {
    for(int i=0;i<kChargeCount;++i){chargeRadii[i]=kCharges[i].radius;chargeAll[i]=true;}
    const int c=ram::NearestCharge(chargeRadii,chargeReady,kChargeCount,radius);
    const int ideal=ram::NearestCharge(chargeRadii,chargeAll,kChargeCount,radius);
    static int missingLogged[kChargeCount]{};
    if(c>=0 && ideal!=c && missingLogged[ideal]!=missionCount) {
        missingLogged[ideal]=missionCount;
        Log("JET impact %.1f m: no %ls this mission (python tools/make_jets.py, or the installer): a %.0f m charge instead",radius,
            kCharges[ideal].file,kCharges[c].radius);
    }
    return c;
}

// The tier the game gave aircraft `v` (its max HP over its SGO durability, stores.inc kJetMasses): what a weapon's
// damage is scaled by (the ram's too, playerjet.cpp RamDamage). 1 for a body without a durability.
float Tier(const unsigned char* v) noexcept {
    const JetMass* const kind=JetMassOf(BodyMark(v));
    const float hpMax=At<float>(v,kHpMax);
    return kind && kind->durability>0.0f && hpMax>0.0f && std::isfinite(hpMax) ? hpMax/kind->durability : 1.0f;
}

gunmuzzle::Motion MotionOf(const Jet& j) noexcept {
    gunmuzzle::Motion mo{};
    for(int c=0;c<3;++c){mo.vel[c]=j.m.vel[c]/60.0f;mo.spin[c]=j.m.omega[c]/60.0f;}   // m/s, rad/s -> a frame
    return mo;
}
// The airframe gunship `v` is, by its mark: the support's AC-130 (Body::c130Gunship) or the bomber401 (Body::gunship, its
// requested twin's).
const gunmuzzle::Airframe& AirframeOf(const unsigned char* v) noexcept {
    return BodyMark(v)==Row(Body::c130Gunship).mark ? gunmuzzle::kC130Gunship : gunmuzzle::kGunship;
}
bool GunshipMuzzle(const Jet& j,const unsigned char* v,const float* at,const gunmuzzle::Round& r,float* out,int gatlingShot=-1) noexcept {
    const float* const pose=reinterpret_cast<const float*>(v+kMatrix);
    const auto& airframe=AirframeOf(v);
    if(&airframe==&gunmuzzle::kC130Gunship) {
        const float* const barrel=gatlingShot>=0 ? gunmuzzle::kC130Gatling[gatlingShot&1] : gunmuzzle::kC130Bofors;
        gunmuzzle::ToWorld(pose,barrel,out);
        return gunmuzzle::LeavesC130Port(pose,out,at);
    }
    return gunmuzzle::Launch(pose,MotionOf(j),airframe,r,at,r.hit+gunmuzzle::kMargin,out);
}

// Whether round `r` from `muzzle` at `aim` keeps its hit sphere off gunship `v`'s airframe as both fly (gunmuzzle.h Clears:
// leaving at once or a frame late, falling as it does, the gunship flying and turning on). A round that would not is
// not fired: `held: own airframe`, counted in `count` and logged whatever the debug switch, at most every kOwnHeldLogMs
// (`at`), so a user's log shows whether a round was ever about to come at its own gunship (the user, 2026-10-10:
// 「炮舰机的机炮有可能会打在自己身上，导致没打出去」).
constexpr ULONGLONG kOwnHeldLogMs=2000;
bool GunshipClears(const Jet& j,const unsigned char* v,const gunmuzzle::Round& r,const float* muzzle,const float* aim,const char* gun,
                   const char* who,int& count,ULONGLONG& at) noexcept {
    const float* const pose=reinterpret_cast<const float*>(v+kMatrix);
    const auto& airframe=AirframeOf(v);
    // Port guns start within the full-span collision box. The collector already skips the shooter's bodies.
    // Keep their shot on the port side even after scattering it.
    if(&airframe==&gunmuzzle::kC130Gunship)
        return PassThrough() && gunmuzzle::LeavesC130Port(pose,muzzle,aim);
    if(gunmuzzle::Clears(pose,MotionOf(j),airframe,r,muzzle,aim))return true;
    ++count;
    const ULONGLONG ms=GameMs();
    if(!at || ms-at>=kOwnHeldLogMs) {
        at=ms;
        const float d[3]={aim[0]-muzzle[0],aim[1]-muzzle[1],aim[2]-muzzle[2]};
        Log("JET v=%p gunship %s held: own airframe (%s): its round's path at %.0f m would cross the gunship flying at %.0f m/s "
            "(%d held so far)",v,gun,who,Len(d),Len(j.m.vel),count);
    }
    return false;
}

// A round of side gun `gun` fired by `who` from the gunship (`pos`, its reach measured from there) at `at` (see
// kSideGuns), leaving from its muzzle (GunshipMuzzle): its gap after its last, within its reach; a gun with a spread puts
// the round off `at` within that cone (gunmuzzle::Scatter, the round's count its place in the pattern). Every tenth
// logged (Debug): two to ten a second would drown the log.
bool GunShot(Jet& j,SideGun g,const unsigned char* v,const float* pos,const float* at,ULONGLONG ms,const char* who,
             online::Shooter by=online::Shooter::vehicle) noexcept {
    SideGunSpec& gun=GunOf(g);
    GunClock& c=j.shells.guns[static_cast<int>(g)];
    if(!gun.ready || ms-c.at<gun.gapMs)return false;
    const float d[3]={at[0]-pos[0],at[1]-pos[1],at[2]-pos[2]};
    if(Len(d)>gun.reach)return false;
    const float damage=gun.damage*Tier(v);
    float muzzle[3],aim[3];
    if(!GunshipMuzzle(j,v,at,gun.round,muzzle,g==SideGun::gatling ? c.shots : -1))return false;
    gunmuzzle::Scatter(muzzle,at,gun.spread,c.shots,aim);
    if(!GunshipClears(j,v,gun.round,muzzle,aim,gun.name,who,c.ownHeld,c.ownHeldAt))return false;
    c.at=ms;
    if(!Shell(gun.sgo,gun.ready,v,muzzle,aim,damage,true,gun.name,by))return false;
    kick::SideGun(v,muzzle,aim,g==SideGun::gatling ? 0.185f : 0.90f,gun.speed);
    if(Cfg().debug && c.shots%10==0)
        Log("JET v=%p gunship %s round #%d from %s at (%.0f,%.0f,%.0f), %.0f m, %.0f damage",v,gun.name,c.shots+1,who,aim[0],aim[1],
            aim[2],Len(d),damage);
    ++c.shots;
    return true;
}

// The NPC crew's side gun `g` at its target (j.t: on the ground or a flyer), led: where a round fired now meets it as it moves on
// (tgtVel, m/s) over the round's flight to where it is now. Only with the line from the gunship to that point clear of
// the map (kGunSightSlack): the rounds fly straight at 8-11 deg down from 350 m over up to the gun's reach and burst on
// the first thing they meet (HE, no penetration), so a target behind a building or a ridge took every round into the
// building. One ray per gap at the most (lookAt): a blocked look waits a gap before the next, the gun's gap itself left
// as it was (the player's CANNON / GATLING share it). The player's own rounds go where the screen's centre looks, which
// is the first thing on that line already: no look for them (PlayerSideGun).
constexpr float kGunSightSlack=20.0f;   // m: what stands this near the aim point short of it is the target's ground
bool GunAtTarget(Jet& j,SideGun g,const unsigned char* v,const float* pos,ULONGLONG ms,const char* who) noexcept {
    const SideGunSpec& gun=GunOf(g);
    GunClock& c=j.shells.guns[static_cast<int>(g)];
    if(!gun.ready || !j.t.target)return false;
    if(ms-c.at<gun.gapMs || ms-c.lookAt<gun.gapMs)return false;
    const float d[3]={j.t.aim[0]-pos[0],j.t.aim[1]-pos[1],j.t.aim[2]-pos[2]};
    const float t=Len(d)/gun.speed;
    const float at[3]={j.t.aim[0]+j.t.tgtVel[0]*t,j.t.aim[1]+j.t.tgtVel[1]*t,j.t.aim[2]+j.t.tgtVel[2]*t};
    const float to[3]={at[0]-pos[0],at[1]-pos[1],at[2]-pos[2]};
    if(Len(to)>gun.reach)return false;
    c.lookAt=ms;
    float muzzle[3],hit[3];
    if(!GunshipMuzzle(j,v,at,gun.round,muzzle,g==SideGun::gatling ? c.shots : -1))return false;
    if(MapRay(muzzle,at,hit)>=0.0f) {
        const float gap[3]={hit[0]-at[0],hit[1]-at[1],hit[2]-at[2]};
        if(Len(gap)>kGunSightSlack) {
            if(Cfg().debug && c.held++%10==0)
                Log("JET v=%p gunship %s held (%s): the map %.0f m short of its aim, %.0f m out",v,gun.name,who,Len(gap),Len(to));
            return false;
        }
    }
    return GunShot(j,g,v,pos,at,ms,who);
}

// Every side gun of the NPC crew at its target, each when its own gap allows: true when one fired.
bool GunsAtTarget(Jet& j,const unsigned char* v,const float* pos,ULONGLONG ms,const char* who) noexcept {
    bool fired=false;
    for(int g=0;g<static_cast<int>(SideGun::count);++g)fired=GunAtTarget(j,static_cast<SideGun>(g),v,pos,ms,who) || fired;
    return fired;
}
}  // namespace

// The bombing run (Mode::bomb): level at bombAlt along the bomber's line through the target at its speed,
// turning back onto the line when off it; the bay opens fireDist (and a frame) short of the target, and
// with the last bomb gone it flies on and withdraws.
void BombRun(Jet& j,const float* pos,ULONGLONG ms,float* want,float* speed) noexcept {
    BayState& b=j.bay;
    const float rel[3]={b.bombAt[0]-pos[0],0,b.bombAt[2]-pos[2]};
    const float side[3]={b.bombDir[2],0,-b.bombDir[0]};
    const float along=Dot(rel,b.bombDir),off=-Dot(rel,side);   // ahead to the target; right of the line
    // Onto the line as Ferry follows its own: toward the point BombLead (its turn's radius at kBombG) on along it. Its
    // 250 m before, against that turn (1.3 km at 120 m/s, 2.9 km at 180), had it swing across the line and back
    // (jet_obstacle_sim --wobble-suite; the user, 2026-11-27: 「飞机会左右摇摆」).
    BombLine(pos,b.bombAt,b.bombDir,BombLead(b.bombSpeed),b.bombAlt,want);
    *speed=b.bombSpeed;
    if(Cfg().debug && ms-j.t.gateAt>1000){j.t.gateAt=ms;Log("JET v=%p bomb run: %.0f m to the target, %.0f m off the line",j.Vehicle(),along,off);}
    // The last bomb out (BayFrame may have torn the bay down already, its bombs gone too): it flies on, leaving.
    if(b.bombing && (!b.ifc || At<std::int32_t>(b.ifc,kIfcShots)<=0)) {
        Log("JET v=%p bombs away",j.Vehicle());
        std::memcpy(j.t.out,b.bombDir,12);Withdraw(j,"bombs dropped",ms);
        return;
    }
    if(b.ifc && !b.bombing && along<b.fireDist+b.bombSpeed/60.0f) {
        reinterpret_cast<void(*)(void*)>(image+kIfcOpen)(b.ifc);
        b.bombing=true;b.bayFrom=-along;b.baySteps=0;b.bayOpenAt=ms;
        Log("JET v=%p bay open: %.0f m short of the target, %.0f m off the line, %d to drop",j.Vehicle(),along,off,At<std::int32_t>(b.ifc,kIfcShots));
    }
}

// Tears down the bay (the game's destructor, then the memory). Only for a bay of this mission: the mission's
// reset forgets the last one's (ResetJets).
void BayFree(unsigned char*& ifc) noexcept {
    if(!ifc)return;
    __try { reinterpret_cast<void(*)(void*)>(image+kIfcDtor)(ifc); } __except(FaultLog("JET bay tear-down",GetExceptionInformation())) {}
    _aligned_free(ifc);
    ifc=nullptr;
}

// A frame of the open bay: drop point and release point as the bomber's update sets them, one step; torn
// down once the last bomb is out and none it tracks is left. The stock bomber (0x5AB240) aims
// target_distance ahead of itself on its straight line from its start to the target (Init 0x5AABB0 points
// it there), and moves its speed a frame: the drop point here is where that would be this step, on the
// line from where the bay opened. Off the nose, every swing of the jet's heading swept it sideways; off the
// jet's position, the carpet stretched with however far the jet really flew a step.
void BayFrame(Jet& j,const float* pos) noexcept {
    BayState& b=j.bay;
    if(!b.ifc || !b.bombing)return;
    const float perFrame=b.bombSpeed/60.0f;
    const float along=b.bayFrom+b.reach+static_cast<float>(b.baySteps)*perFrame;
    alignas(16) const float aim[4]={b.bombAt[0]+b.bombDir[0]*along,b.bombAt[1],b.bombAt[2]+b.bombDir[2]*along,1.0f};
    alignas(16) const float from[4]={pos[0],pos[1],pos[2],1.0f};
    std::memcpy(b.ifc+kIfcAim,aim,16);std::memcpy(b.ifc+kIfcFrom,from,16);
    const float frame=1.0f;
    reinterpret_cast<void(*)(void*,const float*)>(image+kIfcStep)(b.ifc,&frame);
    if(At<std::int32_t>(b.ifc,kIfcShots)>0)++b.baySteps;
    if(At<std::int32_t>(b.ifc,kIfcShots)<=0 && reinterpret_cast<bool(*)(void*)>(image+kIfcDone)(b.ifc)) {
        BayFree(b.ifc);
        const ULONGLONG ms=GameMs();
        b.bombClear=ms+kBombClearMs;
        Log("JET v=%p bay closed: dropped over %d steps (%.0f m from %.0f m to %.0f m along the line) in %.1f s",j.Vehicle(),b.baySteps,
            static_cast<float>(b.baySteps)*perFrame,b.bayFrom+b.reach,along,static_cast<float>(ms-b.bayOpenAt)*0.001f);
    }
}

// A gunship's guns while its weapons are free (WeaponsFree, as every jet weapon) at its target: its side guns
// (GunsAtTarget: the cannon within kCannonReach, the gatling within kGatlingReach, each on its own gap), at a flyer too
// (their rounds fly straight, led onto it; the user 2026-10-10: the aircraft are to attack the flyers, it circled a whole
// sortie without a shot at them), and at a target on the ground a shell every kGunshipGapMs within kGunshipReach of the
// gunship (`pos`), from its muzzle (GunshipMuzzle) onto the target's lock point (the shell strikes where it lands).
void GunshipFire(Jet& j,const unsigned char* v,const float* pos,ULONGLONG ms) noexcept {
    if(!WeaponsFree(j) || !j.t.target)return;
    GunsAtTarget(j,v,pos,ms,"its NPC crew");
    if(j.t.flyer || ms-j.shells.gunAt<kGunshipGapMs)return;
    const float d[3]={j.t.aim[0]-pos[0],j.t.aim[1]-pos[1],j.t.aim[2]-pos[2]};
    if(Len(d)>kGunshipReach)return;
    float muzzle[3];
    if(!GunshipMuzzle(j,v,j.t.aim,gunmuzzle::kShell,muzzle))return;
    if(!GunshipClears(j,v,gunmuzzle::kShell,muzzle,j.t.aim,"shell","its NPC crew",j.shells.shellHeld,j.shells.shellHeldAt))return;
    j.shells.gunAt=ms;
    if(!Shell(kGunshipSgo,gunshipReady,v,muzzle,j.t.aim,kGunshipDamage*Tier(v),false,"gunship shell"))return;
    kick::SideGun(v,muzzle,j.t.aim,15.0f,gunmuzzle::kShell.speed*60.0f);
    ++j.shells.gunShots;
    if(Cfg().debug)Log("JET v=%p gunship shell #%d at %p (%.0f m)",v,j.shells.gunShots,j.t.target,Len(d));
}

// The player's aircraft (playerjet_board.inc). A bay not yet open: its bombs.
int BayLeft(const unsigned char* v) noexcept {
    const Jet* const j=FindJet(v);
    if(!j || !j->bay.ifc || j->bay.bombing)return 0;
    const std::int32_t shots=At<std::int32_t>(j->bay.ifc,kIfcShots);
    return shots>0 ? shots : 0;
}

// The bay opened by the player: its first bomb on `at` (the cockpit's CCIP), the carpet laid on from there along the
// jet's track at its speed when the bay opened, a step a frame as the stock bomber lays it (BayFrame: the drop point
// starts at bayFrom + reach along the line from bombAt).
bool PlayerOpenBay(unsigned char* v,const float* at,const float* vel) noexcept {
    Jet* const j=FindJet(v);
    if(!j || !BayLeft(v))return false;
    BayState& b=j->bay;
    float dir[3]={vel[0],0.0f,vel[2]};
    const float speed=Len(dir);
    if(!Normalize(dir) || speed<1.0f)return false;
    std::memcpy(b.bombAt,at,12);std::memcpy(b.bombDir,dir,12);
    b.bombSpeed=speed;b.bayFrom=-b.reach;b.baySteps=0;b.bayOpenAt=GameMs();b.bombing=true;
    reinterpret_cast<void(*)(void*)>(image+kIfcOpen)(b.ifc);
    Log("JET v=%p bay opened by the player: %d to drop from (%.0f,%.0f,%.0f) along its track at %.0f m/s",v,At<std::int32_t>(b.ifc,kIfcShots),
        at[0],at[1],at[2],speed);
    return true;
}

void PlayerBayFrame(unsigned char* v,const float* pos) noexcept {
    if(Jet* const j=FindJet(v))BayFrame(*j,pos);
}

namespace {
// A gunship's shell fired by its crew at `at`: as GunshipFire's (kGunshipGapMs apart, within kGunshipReach). One gun:
// the pilot's SHELLS, the player at the gunner seat and the NPC gunner under a player pilot share its gap.
bool CrewFire(Jet& j,unsigned char* v,const float* at,ULONGLONG ms,const char* who,online::Shooter by=online::Shooter::vehicle) noexcept {
    if(ms-j.shells.gunAt<kGunshipGapMs)return false;
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    const float d[3]={at[0]-pos[0],at[1]-pos[1],at[2]-pos[2]};
    if(Len(d)>kGunshipReach)return false;
    float muzzle[3];
    if(!GunshipMuzzle(j,v,at,gunmuzzle::kShell,muzzle))return false;
    if(!GunshipClears(j,v,gunmuzzle::kShell,muzzle,at,"shell",who,j.shells.shellHeld,j.shells.shellHeldAt))return false;
    j.shells.gunAt=ms;
    if(!Shell(kGunshipSgo,gunshipReady,v,muzzle,at,kGunshipDamage*Tier(v),false,"gunship shell",by))return false;
    kick::SideGun(v,muzzle,at,15.0f,gunmuzzle::kShell.speed*60.0f);
    ++j.shells.gunShots;
    if(Cfg().debug)Log("JET v=%p gunship shell #%d from %s at (%.0f,%.0f,%.0f), %.0f m",v,j.shells.gunShots,who,at[0],at[1],at[2],Len(d));
    return true;
}
}  // namespace

// The gunship's shell from the player (the pilot's SHELLS, the gunner seat): at `at`.
bool PlayerShell(unsigned char* v,const float* at,ULONGLONG ms) noexcept {
    Jet* const j=FindJet(v);
    return j && CrewFire(*j,v,at,ms,"the player",online::Shooter::localPlayer);
}

// The gunship's side gun `g` from the player (the pilot's CANNON / GATLING, the gunner seat): at `at`, where they aim
// (no lead: the cannon's round flies 2.6 s to its reach, the gatling's 1.5 s; the player leads a mover themselves).
bool PlayerSideGun(unsigned char* v,SideGun g,const float* at,ULONGLONG ms) noexcept {
    Jet* const j=FindJet(v);
    return j && GunShot(*j,g,v,reinterpret_cast<const float*>(v+kPosition),at,ms,"the player",online::Shooter::localPlayer);
}

// A Dreadnought turret's round (dreadnought_turrets.inc: its gunner keeps its gap and its aim): the cannon's, from its muzzle
// `from` at `at`: its kind's emplacement round (kDnRounds[round]) at its damage times the ship's tier, the local
// player's; an install without it, the cannon's round at kTurretDamage times the cannon's damage.
constexpr float kTurretDamage=1.5f;
bool TurretRound(unsigned char* owner,int round,const float* from,const float* at,bool real) noexcept {
    const char* const what=real ? "dreadnought turret" : "dreadnought turret (remote)";
    if(round>=0 && round<kDnRoundCount && dnRoundReady[round]) {
        const DnRound& r=kDnRounds[round];
        return Shell(r.sgo,dnRoundReady[round],owner,from,at,real ? r.damage*Tier(owner) : 0.0f,true,what,online::Shooter::localPlayer);
    }
    if(dnRoundSaid!=missionCount) {
        dnRoundSaid=missionCount;
        Log("JET dreadnought turret round %d not installed (%ls): the gunship cannon's round instead (python tools/make_dreadnought.py, or the installer)",
            round,round>=0 && round<kDnRoundCount ? kDnRounds[round].file : L"?");
    }
    SideGunSpec& gun=GunOf(SideGun::cannon);
    return gun.ready && Shell(gun.sgo,gun.ready,owner,from,at,real ? gun.damage*kTurretDamage*Tier(owner) : 0.0f,true,what,
                              online::Shooter::localPlayer);
}

// The NPC at the gun under a player pilot (playerjet_crew.inc CrewGunner): GunshipFire's target, picked round the
// gunship itself within the longer gun's reach (PickTarget; the entry's target is its own again when it is handed back:
// ResumeNpc); the side guns at it (led: the cannon, the gatling within its shorter reach) and a shell when it is within
// the shells' reach, each gun when it is ready.
// The target is tracked every frame, the guns ready or not: PickTarget takes the target's velocity from its move since
// the last call over this frame's dt, as the NPC jets call it (jet.cpp JetFrame). Called only when a gun was ready
// (every 0.5 s), it divided half a second's move by one frame: the velocity 30 times too fast, the cannon's lead 60-150 m
// off, or zeroed by its 80 m/s sanity cut.
bool CrewShell(unsigned char* v,float dt,ULONGLONG ms) noexcept {
    Jet* const j=FindJet(v);
    if(!j || !Cfg().jetPilot)return false;
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    PickTarget(*j,v,pos,pos,cannonReady ? kCannonReach : kGunshipReach,dt,ms);
    if(!j->t.target)return false;
    const bool shell=!j->t.flyer && ms-j->shells.gunAt>=kGunshipGapMs;   // a shell strikes where it lands: the ground
    const bool fired=GunsAtTarget(*j,v,pos,ms,"its NPC gunner");   // each side gun on its own gap (none ready: none fires)
    return (shell && CrewFire(*j,v,j->t.aim,ms,"its NPC gunner")) || fired;
}

float ShellWait(const unsigned char* v,ULONGLONG ms) noexcept {
    const Jet* const j=FindJet(v);
    if(!j)return 0.0f;
    const ULONGLONG since=ms-j->shells.gunAt;
    return since>=kGunshipGapMs ? 0.0f : static_cast<float>(kGunshipGapMs-since)*0.001f;
}

float ShellReach() noexcept { return kGunshipReach; }

bool ShellsReady() noexcept { return gunshipReady && shellsOk; }

float SideGunWait(const unsigned char* v,SideGun g,ULONGLONG ms) noexcept {
    const Jet* const j=FindJet(v);
    if(!j)return 0.0f;
    const ULONGLONG gap=GunOf(g).gapMs,since=ms-j->shells.guns[static_cast<int>(g)].at;
    return since>=gap ? 0.0f : static_cast<float>(gap-since)*0.001f;
}

float SideGunReach(SideGun g) noexcept { return GunOf(g).reach; }

bool SideGunReady(SideGun g) noexcept { return GunOf(g).ready && shellsOk; }

// How far from its anchor kind `k` takes targets (jet.cpp PickTarget): its range; a gunship with its cannon reaches out
// further, to where the cannon still reaches them from anywhere on its circle (kCannonReach over the circle's height,
// less the circle and a step of its spacing): about 1800 m instead of 1500, the targets past the shells' reach the
// cannon's alone.
float TargetRange(const Kind& k) noexcept {
    if(k.weapon!=Weapon::shells || !SideGunReady(SideGun::cannon))return k.range;
    const float out=std::sqrt(kCannonReach*kCannonReach-k.alt*k.alt)-k.patrol-k.patrolStep;
    return out>k.range ? out : k.range;
}

bool InstallBay(bool spawnOk) noexcept {
    bayOk=spawnOk;
    for(const auto& b:kBaySigs)bayOk=bayOk && Matches(b.rva,b.bytes,sizeof(b.bytes));
    shellsOk=bayOk && Readable(image+kDemoVtable,8);
    ifcAmmoOk=shellsOk;
    for(const auto& b:kIfcAmmoSigs)ifcAmmoOk=ifcAmmoOk && Matches(b.rva,b.bytes,sizeof(b.bytes));
    ifcWaitOk=shellsOk;
    for(const auto& b:kIfcWaitSigs)ifcWaitOk=ifcWaitOk && Matches(b.rva,b.bytes,sizeof(b.bytes));
    if(shellsOk && !ifcWaitOk)Log("JET the IFC's first-round wait (0x2B624D / 0x2B97BC) is not as known: shells keep their stock wait");
    ifcModelOk=shellsOk;
    for(const auto& b:kIfcModelSigs)ifcModelOk=ifcModelOk && Matches(b.rva,b.bytes,sizeof(b.bytes));
    if(shellsOk && !ifcModelOk)Log("JET the round model's code (0x28FCEC / 0x100321 / 0x5B56F9) is not as known: no Proteus shield");
    return bayOk;
}

void PreloadShells(void* mgr,bool gunship) noexcept {
    gunshipReady=shellsOk && gunship;
    // This mission's set (preload_set.h): the vehicles' rounds (every mission but PreloadMode=2), the Dreadnought's.
    const bool rounds=preload::Want(preload::Item::vehicleRounds),dn=preload::Want(preload::Item::dnRounds);
    if(gunshipReady)reinterpret_cast<PreloadFn>(image+kPreload)(mgr,kGunshipSgo,2,-1);
    for(auto& gun:kSideGuns) {   // each side gun whose round is installed; one from before the gun: the guns it had
        gun.ready=gunshipReady && ModFileThere(gun.file);
        if(gun.ready)reinterpret_cast<PreloadFn>(image+kPreload)(mgr,gun.sgo,2,-1);
        else if(gunshipReady)Log("JET the gunship has no %s this mission: no %ls (python tools/make_jets.py, or the installer)",gun.name,gun.file);
    }
    for(int i=0;i<kChargeCount;++i) {
        chargeReady[i]=shellsOk && rounds && ModFileThere(kCharges[i].file);
        if(chargeReady[i])reinterpret_cast<PreloadFn>(image+kPreload)(mgr,kCharges[i].sgo,2,-1);
    }
    drillReady=shellsOk && rounds && ModFileThere(kDrillChargeFile);
    if(drillReady)reinterpret_cast<PreloadFn>(image+kPreload)(mgr,kDrillChargeSgo,2,-1);
    for(int i=0;i<kEmcCount;++i) {
        emcReady[i]=shellsOk && rounds && ModFileThere(kEmcFiles[i].file) && (!kEmcFiles[i].model || ifcModelOk);
        if(emcReady[i])reinterpret_cast<PreloadFn>(image+kPreload)(mgr,kEmcFiles[i].sgo,2,-1);
    }
    for(int i=0;i<kDnRoundCount;++i) {   // with the Dreadnought (gunship: jet_spawn.cpp asks for its cannon with it)
        dnRoundReady[i]=gunshipReady && dn && ModFileThere(kDnRounds[i].file);
        if(dnRoundReady[i])reinterpret_cast<PreloadFn>(image+kPreload)(mgr,kDnRounds[i].sgo,2,-1);
    }
    stockStrikeReady=shellsOk && Cfg().smokeProbe && Cfg().smokeProbeCapture;
    if(stockStrikeReady)reinterpret_cast<PreloadFn>(image+kPreload)(mgr,kStockStrikeSgo,2,-1);
    char charges[64];
    int at=0;
    for(int i=0;i<kChargeCount;++i) {
        const int n=sprintf_s(charges+at,sizeof(charges)-at,"%s%.0f=%d",i ? " " : "",kCharges[i].radius,chargeReady[i]);
        if(n>0)at+=n;
    }
    ++missionCount;
    Log("JET preload gunship shells=%d cannon=%d gatling=%d (gunship %d) impact charges (m) %s drill charge %d emc beam %d sight %d break %d blast %d sazabi mega %d charge %d funnel %d proteus shield %d dreadnought rounds %d%d%d andryusha bomblets %d%d",gunshipReady,cannonReady,GunOf(SideGun::gatling).ready,gunship,charges,drillReady,
        emcReady[0],emcReady[1],emcReady[2],emcReady[3],emcReady[4],emcReady[5],emcReady[6],emcReady[7],dnRoundReady[0],dnRoundReady[1],
        dnRoundReady[2],emcReady[static_cast<int>(EmcRound::andryushaBlast)],emcReady[static_cast<int>(EmcRound::andryushaFire)]);
}

void ResetShells() noexcept {
    gunshipReady=false;
    for(auto& gun:kSideGuns)gun.ready=false;
    for(auto& c:chargeReady)c=false;
    drillReady=false;
    for(auto& e:emcReady)e=false;
    for(auto& d:dnRoundReady)d=false;
    stockStrikeReady=false;
}
}  // namespace jet

bool DreadnoughtRound(unsigned char* owner,int round,const float* from,const float* at,bool real) noexcept {
    return jet::TurretRound(owner,round,from,at,real);
}

using namespace jet;

JetBody BomberBody(const unsigned char* inst) noexcept {
    __try {
        const auto bones=At<const unsigned char*>(inst,kInstBones);
        const auto count=At<std::int32_t>(inst,kInstBoneCount);
        if(!bones || count<=0 || count>256 || !Readable(bones,static_cast<std::size_t>(count)*kBoneStride))return JetBody::kind;
        for(std::int32_t i=0;i<count;++i) {
            const auto name=At<const wchar_t*>(bones+static_cast<std::size_t>(i)*kBoneStride,0);
            if(!Readable(name,2))continue;
            for(const auto& m:kBomberModels)if(wcsncmp(name,m.bone,32)==0)return m.body;
        }
    } __except(FaultLog("JET bomber body",GetExceptionInformation())) {}
    return JetBody::kind;
}

bool JetLaunchBomber(const float* from,const float* heading,const float* target,const BombLoad& load,DWORD fuelSec,const void* source,
                     JetBody body,const void* hold) noexcept {
    if(!bayOk)return false;
    // The bomber's own model when its body is there this mission, else the strike jet's.
    const Body want=BodyOfBomber(body);
    const Body b=Preloaded(want) ? want : Body::strike;
    __try {
        const Kind& k=KindOf(Row(b).role);
        const float stock=load.speed*60.0f;
        // The bomber's own speed, whatever kind it is (most fly 180 m/s, the Kamui 450).
        const float own=std::isfinite(stock) && stock>k.minSpeed ? stock : k.attack;
        const float speed=own<kBodyTop ? own : kBodyTop;
        float fireDist=0.0f;
        unsigned char* ifc=BayMake(load,speed/60.0f,&fireDist);
        if(!ifc)return false;
        Jet* j=Launch(b,from,heading,target,fuelSec,speed,source);
        if(!j){BayFree(ifc);return false;}
        float dir[3]={heading[0],0.0f,heading[2]};
        if(!Normalize(dir)){dir[0]=0;dir[2]=1;}
        BayState& bay=j->bay;
        bay.ifc=ifc;std::memcpy(bay.bombAt,target,12);std::memcpy(bay.bombDir,dir,12);
        bay.bombOwner=Readable(load.owner,8) ? *static_cast<const void* const*>(load.owner) : nullptr;bay.bombClear=0;bay.hold=hold;
        bay.bombAlt=At<float>(j->Vehicle(),kPosition+4);bay.bombSpeed=speed;bay.fireDist=fireDist;bay.reach=load.reach;
        j->mode=Mode::bomb;j->m.top=speed*1.1f>k.attack*1.3f ? speed*1.1f : k.attack*1.3f;
        Log("JET v=%p bomber: %.0f m/s (its own %.0f) at %.0f m, bay opens %.0f m short, %d to drop, damage %.0f spread %.0f",j->Vehicle(),speed,
            own,bay.bombAlt-target[1],fireDist,At<std::int32_t>(ifc,kIfcShots),load.damage,load.spread);
        Publish(true);
        return true;
    } __except(FaultLog("JET bomber launch",GetExceptionInformation())){return false;}
}

// An impact of `by` (a crash: jet.cpp, playerjet.cpp) at `at`: the impact charge for `radius` (see kCharges),
// fired by `by` with `damage`: its team's enemies hurt, its kills, friends spared as the game's team filter
// spares them for every shell of a side (the IFC's team is its owner's).
bool ImpactDamage(const unsigned char* by,const float* at,float damage,float radius,const unsigned char* credit) noexcept {
    if(!by || !at || !std::isfinite(at[0]+at[1]+at[2]) || !std::isfinite(damage) || damage<=0.0f)return false;
    const int c=ChargeFor(radius);
    if(c<0) {
        static ULONGLONG loggedAt=0;
        const ULONGLONG now=GetTickCount64();
        if(now-loggedAt>10000){loggedAt=now;Log("JET impact %.0f damage %.0f m: no impact charge preloaded (python tools/make_jets.py)",damage,radius);}
        return false;
    }
    const float from[3]={at[0],at[1]+kImpactDrop,at[2]};
    const bool fired=Shell(kCharges[c].sgo,chargeReady[c],by,from,at,damage,true,"impact charge",online::Shooter::vehicle,credit);
    if(fired && Cfg().debug)Log("JET impact by %p at (%.0f,%.0f,%.0f): %.0f damage, %.0f m charge (asked %.0f m)",by,at[0],at[1],at[2],damage,
                              kCharges[c].radius,radius);
    return fired;
}
// A bite of the drill tank's drill (drill.cpp): the drill charge fired by `by` straight from `from` (the drill's base)
// at `at` (what it touches) with `damage`; its team's enemies hurt, its kills, the map's buildings and rocks too.
bool DrillCharge(const unsigned char* by,const float* from,const float* at,float damage) noexcept {
    if(!by || !from || !at || !std::isfinite(from[0]+from[1]+from[2]+at[0]+at[1]+at[2]) || !std::isfinite(damage) || damage<=0.0f)return false;
    if(!drillReady) {
        static ULONGLONG loggedAt=0;
        const ULONGLONG now=GetTickCount64();
        if(now-loggedAt>10000){loggedAt=now;Log("DRILL no drill charge preloaded this mission (python tools/make_drill.py)");}
        return false;
    }
    return Shell(kDrillChargeSgo,drillReady,by,from,at,damage,true,"drill charge");
}

// The EMC's rounds (emc.cpp): a DemoIndirectFire of kEmcFiles[kind] fired by `by` straight (IFC +0x2F8 = 0) from `from`
// at `at` with `damage`; its team `by`'s (its side's enemies hurt, its kills, friends spared). The object and its
// weak-this control block (kept to tell it from another object at the same address later); none when not made.
bool EmcRoundReady(EmcRound kind) noexcept {
    const int i=static_cast<int>(kind);
    return i>=0 && i<kEmcCount && emcReady[i];
}

namespace {
// Round `i`'s model (a model round, kEmcFiles) into the IFC of `o` (just made, not yet fired): see ifc_model.h. Not
// carried, the round is deleted before it fires (its class would throw building it) and the kind is off this mission.
bool EmcCarryModel(unsigned char* o,int i) noexcept {
    ifcmodel::Carry c=ifcmodel::Carry::notMade;
    __try { c=ifcmodel::CarryModel(image,o+ifcmodel::kDemoSgo,o+kDemoIfc+ifcmodel::kIfcModel); }
    __except(FaultLog("EMC round model",GetExceptionInformation())){c=ifcmodel::Carry::notMade;}
    if(c==ifcmodel::Carry::done)return true;
    Log("JET %s: %s: deleted before it fires, off for this mission",kEmcFiles[i].name,ifcmodel::CarryText(c));
    __try { reinterpret_cast<DeleteFn>(image+kDelete)(o); } __except(FaultLog("EMC round model delete",GetExceptionInformation())){}
    emcReady[i]=false;
    return false;
}
}  // namespace

RoundObj EmcFire(EmcRound kind,const unsigned char* by,const float* from,const float* at,float damage) noexcept {
    const int i=static_cast<int>(kind);
    if(!by || !from || !at || !std::isfinite(from[0]+from[1]+from[2]+at[0]+at[1]+at[2]) || !std::isfinite(damage) || damage<0.0f ||
       !EmcRoundReady(kind))return RoundObj{};
    unsigned char* const o=ShellMake(kEmcFiles[i].sgo,emcReady[i],by,from,at,damage,true,kEmcFiles[i].name);
    if(!o)return RoundObj{};
    if(kEmcFiles[i].model && !EmcCarryModel(o,i))return RoundObj{};
    __try { return RoundObj{o,At<const void*>(o,kSelfCtrl)}; }
    __except(FaultLog("EMC round",GetExceptionInformation())){return RoundObj{};}
}

namespace {
// The IFC of round `r` while it is the object made (not deleted, its control block the same), else nullptr.
unsigned char* RoundIfc(const RoundObj& r) noexcept {
    if(!r.obj || !Readable(r.obj,kDemoIfc+0x310))return nullptr;
    if(At<const void*>(r.obj,0)!=image+kDemoVtable || At<const void*>(r.obj,kSelfCtrl)!=r.ctrl || (r.obj[kObjFlags]&kObjDeleted))return nullptr;
    return r.obj+kDemoIfc;
}
}  // namespace

bool RoundSteer(const RoundObj& r,const float* from,const float* at) noexcept {
    __try {
        unsigned char* const ifc=RoundIfc(r);
        if(!ifc)return false;
        alignas(16) const float st[4]={from[0],from[1],from[2],1.0f},am[4]={at[0],at[1],at[2],1.0f};
        std::memcpy(ifc+kIfcFrom,st,16);std::memcpy(ifc+kIfcAim,am,16);
        return true;
    } __except(FaultLog("EMC round steer",GetExceptionInformation())){return false;}
}

bool RoundSize(const RoundObj& r,float size) noexcept {
    if(!ifcAmmoOk || !(size>0.0f))return false;
    __try {
        unsigned char* const ifc=RoundIfc(r);
        if(!ifc)return false;
        Put<float>(ifc,kIfcAmmoSize,size);
        return true;
    } __except(FaultLog("EMC round size",GetExceptionInformation())){return false;}
}

bool RoundBlast(const RoundObj& r,float radius) noexcept {
    if(!ifcAmmoOk || !(radius>=0.0f))return false;
    __try {
        unsigned char* const ifc=RoundIfc(r);
        if(!ifc)return false;
        Put<float>(ifc,kIfcAmmoBlast,radius);
        return true;
    } __except(FaultLog("EMC round blast",GetExceptionInformation())){return false;}
}

bool BarrageFire(const unsigned char* by,const float* from,const float* aim,float damage,float size,float blast,float mark,bool missile) noexcept {
    const auto kind=missile ? EmcRound::barrageMissile : EmcRound::barrage;
    const int i=static_cast<int>(kind);
    if(!by || !ifcAmmoOk || !EmcRoundReady(kind) || !(size>0.0f) || !(blast>=0.0f))return false;
    unsigned char* const o=ShellMake(kEmcFiles[i].sgo,emcReady[i],by,from,aim,damage,true,kEmcFiles[i].name);
    if(!o)return false;
    __try {
        unsigned char* const ifc=o+kDemoIfc;
        Put<float>(ifc,kIfcAmmoSize,size);Put<float>(ifc,kIfcAmmoBlast,blast);Put<float>(ifc,kIfcAmmoHit,mark);
        return true;
    } __except(FaultLog("BARRAGE round setup",GetExceptionInformation())){return false;}
}

// The capture's stock round (SmokeProbe with SmokeProbeCapture; barrage.cpp ProbeAuto): the stock DemoIndirectFireE50,
// RM034A's opening artillery (its script's PointAirStrike(point, 300, DemoIndirectFireE50, 1, 10, 0.6): native 0x1B82E0,
// each object made at a random point within the radius by 0x1D8900), made as the script makes it: at `at`, an identity
// matrix, nothing of its IFC rewritten but the damage (0 here: the script's level message 0x10000008 is the damage's
// only other writer, and the test range's player stands near). Its own SGO's launch stands: the first round after its
// wait, from the sky point 0x2B43A0 computes (IFC +0x2F9 = 0), its speed, gravity, size and flame.
bool StockStrike(const float* at) noexcept {
    if(!stockStrikeReady || !shellsOk || !At<void*>(image,kObjectMgr))return false;
    alignas(16) const float m[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, at[0],at[1],at[2],1};
    unsigned char* const o=ShellCreate(kStockStrikeSgo,m,stockStrikeReady);
    if(!o)return false;
    __try {
        if(At<const void*>(o,0)!=image+kDemoVtable) {
            Log("SMOKECAP stock strike: %p is no DemoIndirectFire: deleted, off for this mission",o);
            reinterpret_cast<DeleteFn>(image+kDelete)(o);
            stockStrikeReady=false;
            return false;
        }
        reinterpret_cast<void(*)(void*,float)>(image+kIfcDamage)(o+kDemoIfc,0.0f);
        return true;
    } __except(FaultLog("SMOKECAP stock strike setup",GetExceptionInformation())){return false;}
}

void BarrageBurst(const unsigned char* by,const float* at) noexcept {
    const float from[3]={at[0],at[1]+2.0f,at[2]},to[3]={at[0],at[1]-2.0f,at[2]};
    (void)EmcFire(EmcRound::barrageBurst,by,from,to,0.0f);
}

bool AndryushaBomblet(const unsigned char* by,const float* from,const float* aim,float blast,float fire) noexcept {
    if(!by)return false;
    bool any=false;
    // Ballistic (straight false): each IFC solves the arc onto `aim` at its round's speed and gravity, the same for both
    // files (vcobjects.check_andryusha), so the blast and the fire fly one arc and land together.
    for(const auto kind:{EmcRound::andryushaBlast,EmcRound::andryushaFire}) {
        const int i=static_cast<int>(kind);
        if(!EmcRoundReady(kind))continue;
        if(ShellMake(kEmcFiles[i].sgo,emcReady[i],by,from,aim,kind==EmcRound::andryushaBlast ? blast : fire,false,kEmcFiles[i].name))any=true;
    }
    return any;
}

void RoundDrop(RoundObj& r) noexcept {
    const RoundObj was=r;
    r=RoundObj{};
    __try {
        if(RoundIfc(was))reinterpret_cast<DeleteFn>(image+kDelete)(was.obj);
    } __except(FaultLog("EMC round delete",GetExceptionInformation())){}
}

bool EmcIfcOk() noexcept { return ifcAmmoOk; }
}  // namespace crew
