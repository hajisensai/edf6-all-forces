// NPC crews for friendly vehicles, and the player bumping them out.
//
// Auto-crew recruits existing real soldiers through NpcRequestCrew. They walk to the native entry
// and use Human::RideVehicle; no DummyVehicleRider is created. Original mission vehicle slots are
// intercepted by mission_crew and receive real support actors while keeping the vehicle's script and route.
//
// Bump: the stock code never lets anyone board an occupied seat. The on-foot prompt (0x62DCB0) and
// the board button (vehicle slot 49, 0x633B80 -> 0x6346D0) both skip a seat whose rider's use count
// is non-zero, and RideVehicle (0x5765E0) only flags an occupant to leave and then fails. So:
//   prompt: hide the NPC rider of each NPC-held seat (null its control block for one call) and ask
//           the stock check again;
//   board:  the same check per seat; a real NPC yields through Human's native seat transition,
//           or dismounts alive when none is free, before slot 49 reserves the seat for the player.
//           The raw seat/clear fallback is only for legacy Dummy objects awaiting migration.
// Team: RideAi puts the vehicle on its NPC rider's team (2), and the stock seat check (0x6346D0) only
// lets a human board a vehicle of their own team or the unowned team 5. A vehicle crewed here keeps
// the team it had before (State::ownTeam): both checks run with it, and the bump gives it back.
// The NPC in a gunner seat stays until the player leaves; then the vehicle is crewed afresh.
// Per vehicle the module keeps a State, keyed by the vehicle's ObjRef (a new object at an old address is a
// new vehicle), dropped at a new mission (ResetCrew) and reused only once its vehicle has not run its
// per-frame input for kStaleMs (gone): a full table takes on no new vehicle rather than drop a live one.
#include "keyconfig.h"
#include "step_fresh.h"
#include "edf/step_objects.h"
#include "edf/hash_index.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "boarding.h"
#include "plugin_body.h"
#include "aircraft_class.h"
#include "carrierlaser.h"
#include "dreadnought.h"
#include "ground.h"
#include "helisight.h"
#include "jet.h"
#include "map.h"
#include "seats.h"
#include "sidecar.h"
#include "sound.h"
#include "subcarrier.h"
#include "core.h"
#include "vhud.h"
#include "hud.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "perf_probe.h"
#include "plugin_work_probe.h"
#include "perf_census.h"
#include "nan_watch.h"
#include "perf_hud.h"
#include "aura.h"
#include "pvp.h"
#include "enemy_control.h"
#include "enemy_control_net.h"
#include "thermal.h"
#include "gpufx/gpufx.h"
#include "vehicle_look.h"
#include "seat_switch_logic.h"
#include "drivegear.h"
#include "aim_line_want.h"
#include "boarding_entrance.h"
#include "boarding_motion.h"
#include "mission_crew.h"
#include "ground_snap.h"
#include "mech_worm.h"
#include "origin_shift.h"
#include "underground_recover_logic.h"
#include "body506.h"
#include "game_clock.h"
#include "perf_body_player.h"
#include "diagnostic_read.h"
#include "edf/game_frame.h"
#include "gravity.h"
#include "gravity_net.h"
#include "jet_lever_net.h"
#include "floatgun.h"
#include "edf/host.h"
#include "heli.h"
#include "layout.h"
#include "memory.h"
#include "online_authority.h"
#include "playarea.h"
#include "streamworld.h"
#include "sazabi_sound.h"
#include "sazabi.h"
#include "seat_turret.h"
#include "support_points.h"
#include "support_warning.h"
#include "warn.h"
#include "module.h"
#include "crew_frame.h"
#include "close_combat.h"
#include <memory>
#include <atomic>
#include <new>
#include <cmath>

namespace crew {
// The game's pause (docs/re/hud-re.md §10, H): xgs::game::System (*(EDF+0x20B2958), vtable 0x1AE2278) keeps the pause
// reasons in +0xCD8 and the ones that count in +0xCDC; the game is paused while they share a bit. The pause menu
// (HUiPause) sets reason 2 when it is built (0x934A46: 0x1196FC0(system, 2, true)) and clears it when it goes
// (0x934ED3); the System's update skips the scene (every object's update, the vehicles' input with it) while it is
// set (0x1198DFE, 0x11990C7) but still steps the viewport cameras (0x119953B on). Checked at load; off (never paused,
// the old gap rule alone) when any of it differs.
namespace {
constexpr std::size_t kSystem=gameframe::kSystem,kPauseWhy=0xCD8,kPauseCounts=0xCDC;   // the System (edf/game_frame.h)
constexpr unsigned kSystemVtable=gameframe::kSystemVtable;
bool pauseOk=false;
}  // namespace
bool CheckPauseFlag() noexcept {
    static const unsigned char kOn[]={0x41,0xB0,0x01,0xBA,0x02,0x00,0x00,0x00,0x48,0x8B,0x0D,0x03,0xDF,0x77,0x01,0xE8,0x66,0x25,0x86,0x00};
    static const unsigned char kOff[]={0x45,0x33,0xC0,0x41,0x8D,0x50,0x02,0x48,0x8B,0x0D,0x77,0xDA,0x77,0x01,0xE8,0xDA,0x20,0x86,0x00};
    static const unsigned char kSet[]={0x40,0x56,0x48,0x83,0xEC,0x20,0x44,0x8B,0x89,0xDC,0x0C,0x00,0x00,0x8B,0x81,0xD8,0x0C,0x00,0x00};
    static const unsigned char kSkip[]={0x41,0x8B,0x86,0xD8,0x0C,0x00,0x00,0x41,0x85,0x86,0xDC,0x0C,0x00,0x00,0x0F,0x85,0x67,0x04,0x00,0x00};
    pauseOk=Matches(0x934A46,kOn,sizeof(kOn)) && Matches(0x934ED3,kOff,sizeof(kOff)) && Matches(0x1196FC0,kSet,sizeof(kSet)) &&
            Matches(0x11990C0,kSkip,sizeof(kSkip));
    Log("HOOK pause flag=%d (the plugin's game clock and HUD stop with the pause menu)",pauseOk);
    return pauseOk;
}
namespace {
// The pause bits (the System asked Readable: only here, once a period).
template<bool diagnostic>
bool PauseBits() noexcept {
    if(!pauseOk)return false;
    __try {
        const unsigned char* const system=At<const unsigned char*>(image,kSystem);
        if(!system || !(diagnostic ? DiagnosticReadable(system,kPauseCounts+4) : Readable(system,kPauseCounts+4)) ||
           At<const void*>(system,0)!=image+kSystemVtable)return false;
        return (At<std::uint32_t>(system,kPauseWhy)&At<std::uint32_t>(system,kPauseCounts))!=0;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool ReadPaused() noexcept { return PauseBits<false>(); }
stepobj::PerPeriod<bool> paused;
}  // namespace
// Once a frame (stepobj's period): a pause set within a frame is seen from the next one, as the game's own sub-step
// loop sees it (0x11990C0 tests it once a sub-step).
bool GamePaused() noexcept { return stepobj::Once(paused,&ReadPaused); }
// The game clock (game_clock.h): stopped while the game is paused, a gap longer than 250 ms (loading) one 16 ms frame.
// It starts an hour in: 0 is "never" for the timestamps it fills (crashAt, missileAt, launchAt, ...).
namespace { gameclock::Clock clock; }
perfbodies::TimeFix perfbodies::TimeForCensus() noexcept {
    // GamePaused would fill stepobj's shared per-period cache.
    return {clock,GetTickCount64(),PauseBits<true>()};
}
ULONGLONG GameMs() noexcept { return gameclock::Read(clock,GetTickCount64(),GamePaused()); }
// The native scene step (common/edf/game_frame.h, shared with EDF6AutoTurret): the System increments it once before the
// scene's complete input/update traversal. Reading it on the game thread avoids guessing frame boundaries from vehicle order.
namespace { gameframe::Clock frameClock; bool frameClockOk=false; std::uint32_t missionCount=0; }
// The handoffs' step (step_fresh.h): one per scene traversal the plugin saw run. Not frameClock.logical itself: System::update
// increments +CE0 at the top of its step loop (0x1198FD0), before the pause test (0x11990C0) skips the scene, so under the
// pause menu the native count runs on and the first traversal after it sees the whole pause as one jump. Counting the
// traversals instead keeps the count still across the pause: a readout published just before it is as fresh after it.
namespace { stepfresh::Traversals traversals; }
ULONGLONG GameFrame() noexcept { return frameClock.logical; }
ULONGLONG WallMs() noexcept { return GetTickCount64(); }
std::uint32_t perfbodies::MissionForCensus() noexcept { return missionCount; }
SceneStep SceneStepNow() noexcept {
    gameframe::Step s{};
    if(!frameClockOk || !gameframe::ReadStep(image,s))return {};
    return {s.scene,s.count,missionCount};
}
void SeeFrame(const void*) noexcept {
    if(!frameClockOk)return;
    gameframe::Step s{};
    if(!gameframe::ReadStep(image,s))return;   // as gameframe::See, which the traversal count needs the outcome of
    // Fast skip for repeated calls within the exact same native scene step (hundreds of soldiers & vehicles/step).
    if(frameClock.bound && frameClock.system==s.system && frameClock.scene==s.scene && frameClock.native==s.count)return;
    frameClock.Observe(s.system,s.scene,s.count);
    stepfresh::See(traversals.Observe(frameClock.logical,GamePaused()));   // every thread's step count (step_fresh.h)
}
namespace {
using FindSeatFn=unsigned char*(__fastcall*)(void*,void*);
// Forwarded with all four register arguments: CarBase's input (slot 55) also reads r8 (its drive block)
// and the 502's pre-update (slot 4) takes `this` alone.
using InputFn=edf::VehicleInputFn;   // the slot 55 signature both plugins chain (common/edf/layout.h)
using PromptFn=void(__fastcall*)(void*,void*);
using CanRideSeatFn=bool(__fastcall*)(void*,void*,void*);
using CanRideFn=bool(__fastcall*)(void*,void*);
using SeatRideFn=unsigned char*(__fastcall*)(void*,void*,int,bool);
using SeatFn=void(__fastcall*)(void*,void*);

// Every vehicle class we crew: vtable RVA, the stock function in its input slot (0: not hooked), name,
// its stock slot 49 (FindSeat), and the slot we chain its per-frame input on. Every class here gets an NPC
// driver, armed or not (the user 2026-10-07: "所有载具都要支持ai"): an unarmed truck's driver holds its post and
// goes where the map sends it (npcpost.cpp).
// The 502 has the 54-slot VehicleBase vtable: no slot 55, its per-frame input copy is slot 4 (0x612D20).
// The Begaruta family (504, the 612 Nix, Begaruta, BigBegaruta = Proteus) all share slot 4 0x644350, their per-frame
// update: the player's input (0x641800) and the guns' fire (0x645190) are reached from it alone (0x6443A2 / 0x6443F6).
// Their slot 55 (0x63C1C0; the Proteus's 0x648F70 calls it first) is the AI's think, which slot 6 (0x642970, 0x642CC5)
// registers as a callback on the AI component (veh+0x1FA0), not the per-frame update: with the player driving it is not
// the frame. So the whole family chains slot 4, as the crawler does: a player-driven one runs every step (HUD, seat
// switch, stabilizer, sounds, the Proteus rework) whoever drives it. That function takes (vehicle, step); the shared
// four-register forwarding preserves both and it ignores r8/r9.
// Barga (501) also chains slot 4; it has no slot 55.
// Vehicle_Car (the Grape, also the unarmed 512 Kei truck and 513 trailer cab) has its own slot 49
// (0x65B910, a preferred-seat wrapper round the stock one) and its CarBase input in slot 55 (0x65A390).
// The 607 RoboTruck and the 60X truck share both (their slot 6 calls CarBase's 0x6731C0 first: the stock AI
// action 0x661440 is theirs); the 507 rescue vehicle (TankBase's slot 4) has its own wrapper 0x61D310 of the
// same shape (no preferred seats: a tail call of 0x633B80; else 0x633AE0's order). docs/re/ground-ai-re.md.
struct VehicleClass {
    unsigned vtable; unsigned input; const char* name;
    unsigned findSeat=kFindSeat; std::size_t inputSlot=kSlotInput;
};
const VehicleClass kClasses[]={
    {0x17D8B50,0x5FD8E0,"402_Rocket"},{0x17D8FA0,0x5FEBE0,"403_Tank"},{0x17D9458,0x5FFC50,"404_Tank"},
    {0x17D98C8,0x60AEC0,"501_FortressRobo",kFindSeat,4},{kVt502,0x612D20,"502_GroundRobo",kFindSeat,4},{0x17DA508,0x6178B0,"503_Bike"},
    {0x17DA960,0x644350,"504_begaruta",kFindSeat,4},{0x17DADB0,0x61ACD0,"505_Tank"},{kVt506,0x61B8F0,"506_Helicopter"},
    {0x17DB9D8,0x61DDF0,"510_Maser"},{0x17DBDF8,0x61F080,"511_Bike"},{0x17DC250,0x620790,"601_Tank"},
    {0x17DC620,0x621460,"603_Flak"},{0x17DD440,0x644350,"612_nix",kFindSeat,4},{0x17DD720,0,"VehicleBase"},
    {0x17DE0A8,0x644350,"Begaruta",kFindSeat,4},{0x17DEC40,0x644350,"BigBegaruta",kFindSeat,4},{kVt409,0x64C020,"Helicopter409"},
    {kVt410,0x64E080,"Helicopter410"},{kVtHeliBase,0x6543A0,"HelicopterBase"},{0x17DFDC8,0,"BikeBase"},
    {0x17E0A80,0,"CarBase"},{0x17E1828,0,"TankBase"},
    {0x17E01B0,0x65A390,"Car",0x65B910},{0x17DCAB0,0x65A390,"607_RoboTruck",0x65B910},{0x17DCFB8,0x65A390,"60X_Truck",0x65B910},
    {0x17DB590,0x61BFD0,"507_Rescuetank",0x61D310},
};
constexpr int kClassCount=static_cast<int>(sizeof(kClasses)/sizeof(kClasses[0]));
// Only native vtables are patched above. The wing has its own dispatch
// index and calls the game's seat and weapon routines directly.
constexpr int kFixedWingClass=kClassCount;
constexpr unsigned kWingInput=0x61B8F0;
const char* ClassLabel(int cls) noexcept {
    if(cls==kFixedWingClass)return aircraft::kVehicleClass;
    return cls>=0 && cls<kClassCount ? kClasses[cls].name : "vehicle";
}
int RuntimeClass(const void* vehicle,int native) noexcept {
    return native>=0 && native<kClassCount && kClasses[native].vtable==kVt506 &&
           aircraft::Dedicated(vehicle) ? kFixedWingClass : native;
}
// The next function in each patched input slot: the stock one, or another plugin's hook
// (EDF6AutoTurret hooks 403/404/603) that ran its patch before ours.
// The extra entry always points straight at the native seat/weapon input.
// InstallInputs only chains the original module's kClassCount entries.
InputFn nextInput[kClassCount+1]{};
// Each class's own slot 49, which our FindSeat hook calls through (null: that class not hooked).
FindSeatFn originalFindSeat_[kClassCount]{};
PromptFn originalPrompt=nullptr;   // null: the prompt hook is not in (the prompt features are off)
volatile LONG inputsHooked=0;      // EnsureInputs has run (once)

// Aim lines (docs/re/aim-line-re.md): the red line out of a vehicle gun's muzzle. Weapon_VehicleShoot's ctor
// (0x6B3250, also VehicleMaser / RailGun / SwingShoot) makes a WeaponAimLine (vtable kAimLineVtable) of
// custom_parameter[0] segments and keeps it at weapon+kWeaponAimLine; each frame 0x6899F0 builds the line
// from its segment count (+kAimLineSegments, 0: no line). An NPC's seat gets 0; a player in the seat gets
// the count back. The count taken away is kept with its vehicle's State (the lines are its weapons'), so it
// is never handed to another vehicle's line at a reused address and never overwritten while still owed.
constexpr std::size_t kWeaponAimLine=0x1638,kAimLineSegments=0x130;
constexpr unsigned kAimLineVtable=0x17E2418;
constexpr int kLinesPerVehicle=32;   // every empty seat's lines are hidden too (aim_line_want.h): room for all of them
struct HiddenLine { const unsigned char* line; std::int32_t segments; };

struct State {
    ObjRef ref;
    ULONGLONG emptySince,playerAt,bumpedAt,crewedAt,loggedAt,seen;
    std::int32_t ownTeam;   // the vehicle's team before we crewed it (valid when crewedAt != 0)
    HiddenLine lines[kLinesPerVehicle];
    bool linesFullLogged;   // SetLine found no room once for this vehicle: said once, not every frame
    bool powered;           // started this mission (VehiclePowered)
};
// Every live vehicle runs its input every frame (seen); one not seen for kStaleMs is gone.
constexpr int kStatePage=128;
constexpr ULONGLONG kStaleMs=2000;
// The game thread is the single writer. Growth never moves an existing
// state, including a line owner held across a nested vehicle callback.
// Other readers follow only published pages, never the mutable slot index.
struct StatePage {
    State rows[kStatePage]{};
    edf::PtrSlots<kStatePage> slots{};
    std::unique_ptr<StatePage> storage;
    std::atomic<StatePage*> next{nullptr};
};
StatePage firstStates;
ULONGLONG fullLoggedAt=0;
State* FindState(const void* vehicle) noexcept {
    if(!vehicle)return nullptr;
    const bool indexed=stepobj::Period()!=0;
    for(auto* page=&firstStates;page;page=page->next.load(std::memory_order_acquire)) {
        if(indexed) {
            const int i=page->slots.Find(vehicle,[&](int slot) {return page->rows[slot].ref.Is(vehicle);});
            if(i>=0)return &page->rows[i];
        } else {
            for(auto& s:page->rows)if(s.ref.Is(vehicle))return &s;
        }
    }
    return nullptr;
}

const unsigned char kSetTeamSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x41};
bool setTeamOk=false;

}  // namespace

void SetObjectTeam(unsigned char* object,std::int32_t team) noexcept {
    if(!setTeamOk || At<std::int32_t>(object,kTeam)==team)return;
    const bool registered=((At<std::uint32_t>(object,kObjectFlags)>>6)&1)!=0;
    reinterpret_cast<void(__fastcall*)(void*,std::int32_t,bool)>(image+kSetTeam)(object,team,registered);
}

namespace {

// The team a player boards it as: the team it had before we crewed it, else its own. One of the plugin's aircraft the
// player may board (playerjet.cpp PlayerJetBoardable) is nobody's vehicle to the seat check: its NPC pilot holds it on
// the friends' team (2), which the stock check lets no player into.
std::int32_t OwnTeam(const unsigned char* vehicle) noexcept {
    if(IsJet(vehicle) && PlayerJetBoardable(vehicle))return kTeamVehicle;
    const State* st=FindState(vehicle);
    return st && st->crewedAt ? st->ownTeam : At<std::int32_t>(vehicle,kTeam);
}

// The vehicle's state, a new one for a vehicle not tracked yet: in a free slot, the slot of a gone object at
// the same address, or one whose vehicle is stale. Never a live vehicle's: with none free, nullptr (the
// vehicle is left to the stock game, logged).
State* StateFor(const void* vehicle,ULONGLONG now) noexcept {
    if(State* current=FindState(vehicle))return current;
    StatePage* page=&firstStates;
    unsigned capacity=kStatePage;
    for(;;) {
        for(int i=0;i<kStatePage;++i) {
            auto& s=page->rows[i];
            if(s.ref && s.ref.obj!=vehicle && now-s.seen<=kStaleMs)continue;
            s=State{};s.ref=ObjRef::Of(vehicle);s.seen=now;
            page->slots.Bind(static_cast<std::size_t>(i),vehicle);
            return &s;
        }
        capacity+=kStatePage;
        if(!page->storage) {
            page->storage.reset(new(std::nothrow) StatePage{});
            if(!page->storage) {
                if(now-fullLoggedAt>10000){fullLoggedAt=now;Log("CREW no memory to track vehicle %p",vehicle);}
                return nullptr;
            }
            page->next.store(page->storage.get(),std::memory_order_release);
            if(Cfg().debug)Log("CREW tracking capacity=%u, stable vehicle state pages",capacity);
        }
        page=page->storage.get();
    }
}

int ClassOfVtable(const void* vtable) noexcept {
    if(aircraft::OwnTable(vtable))return kFixedWingClass;
    for(int i=0;i<kClassCount;++i)if(vtable==image+kClasses[i].vtable)return i;
    return -1;
}
int ClassOf(const void* object) noexcept {
    if(!Readable(object,8))return -1;
    return RuntimeClass(object,ClassOfVtable(At<const unsigned char*>(object,0)));
}

const void* RiderObject(const unsigned char* seat) noexcept { return At<const void*>(seat,kSeatRider); }


HiddenLine* HiddenOf(State& st,const unsigned char* line) noexcept {
    for(auto& h:st.lines)if(h.line==line)return &h;
    return nullptr;
}

// The ends of adjacent ranges must be less than one page apart, so
// the combined check cannot include an unrelated page. Stay within
// Readable's 16-page fast path even when the first byte is unaligned.
template<std::size_t bytes>
inline bool ReadableAimGroup(unsigned char* const* objects,std::uint64_t n) noexcept {
    static_assert(bytes<=15*4096);
    auto low=reinterpret_cast<std::uintptr_t>(objects[0]),high=low;
    for(std::uint64_t i=1;i<n;++i) {
        const auto at=reinterpret_cast<std::uintptr_t>(objects[i]);
        if(at<low) {
            if(low-at>=bytes+4096)return false;
            low=at;
        } else if(at>high) {
            if(at-high>=bytes+4096)return false;
            high=at;
        }
    }
    return high-low<=15*4096-bytes && Readable(reinterpret_cast<const void*>(low),high-low+bytes);
}

// The current line address is only a candidate. No read of a line, even
// its vtable, before WritableAimLine checks the whole segment field.
unsigned char* LineCandidate(unsigned char* const* holders,std::uint64_t i) noexcept {
    if(!Readable(holders[i],kHolderWeapon+8))return nullptr;
    const auto weapon=At<unsigned char*>(holders[i],kHolderWeapon);
    if(!stepobj::Reads(weapon,kWeaponAimLine+8))return nullptr;
    return At<unsigned char*>(weapon,kWeaponAimLine);
}
unsigned char* ReadableAimLine(unsigned char* line) noexcept {
    if(!line || !Readable(line,kAimLineSegments+4) || At<const unsigned char*>(line,0)!=image+kAimLineVtable)return nullptr;
    return line;
}
unsigned char* AimLineOf(unsigned char* const* holders,std::uint64_t i) noexcept {
    return ReadableAimLine(LineCandidate(holders,i));
}

// The line's points: a std::vector<hkVector4> at line+kAimLinePoints (begin +8, capacity +0x10, size +0x18),
// built by 0x6899F0 only while the segment count is non-zero. A line hidden from the vehicle's first frame
// never got one, and the render (0x687F20, on the render thread) reads `segments` points from begin without
// looking at the size: putting the count back onto a null begin crashed it (EDF.dll+0x6880C1, null read, the
// frame the player was bumped in). So the buffer is made before the count: grown the way 0x6899F0 grows it
// (game operator new; 0x1000 bytes and up 32-aligned with the raw pointer at [-8], what the release 0x6895C0
// frees), every point at the vehicle -- a zero-length line until the next build fills it.
constexpr std::size_t kAimLinePoints=0x70,kGameNew=0x12D85B0,kPointsRelease=0x6895C0;
using GameNewFn=void*(*)(std::size_t);
using PointsReleaseFn=void(*)(void*);

bool EnsurePoints(unsigned char* line,std::int32_t segments,const float* at) noexcept {
    unsigned char* const vec=line+kAimLinePoints;
    const auto count=static_cast<std::uint64_t>(segments);
    if(At<const void*>(vec,8) && At<std::uint64_t>(vec,0x10)>=count)return true;
    const std::size_t bytes=count*16;
    const auto gameNew=reinterpret_cast<GameNewFn>(image+kGameNew);
    float* points=nullptr;
    if(bytes>=0x1000) {
        auto* raw=static_cast<unsigned char*>(gameNew(bytes+0x27));
        if(!raw)return false;
        points=reinterpret_cast<float*>((reinterpret_cast<std::uintptr_t>(raw)+0x27)&~std::uintptr_t{0x1F});
        reinterpret_cast<unsigned char**>(points)[-1]=raw;
    } else {
        points=static_cast<float*>(gameNew(bytes));
        if(!points)return false;
    }
    for(std::uint64_t i=0;i<count;++i) {
        points[i*4]=at[0];points[i*4+1]=at[1];points[i*4+2]=at[2];points[i*4+3]=1.0f;
    }
    if(At<const void*>(vec,8))reinterpret_cast<PointsReleaseFn>(image+kPointsRelease)(vec);
    Put<std::uint64_t>(vec,0x18,count);
    Put<std::uint64_t>(vec,0x10,count);
    Put<float*>(vec,8,points);
    return true;
}

// What a seat's lines get this frame: aim_line_want.h Want.
using aimline::LineWant;

// Hides the line (its count kept in the vehicle's state; with no room left the line stays as it is, said once per
// vehicle: AimLines walks up to 16 seats x 16 weapons, more than kLinesPerVehicle), or gives back what was taken (its
// point buffer first: EnsurePoints). A line is only ever zeroed with its count kept, so none is lost for good.
void SetLine(State& st,unsigned char* line,LineWant want,const float* at) noexcept {
    const auto segments=At<std::int32_t>(line,kAimLineSegments);
    if(want==LineWant::hide && segments<=0)return;
    HiddenLine* h=HiddenOf(st,line);
    if(want==LineWant::hide && segments>0) {
        if(!Readable(line,kAimLineSegments+4,true))return;
        if(!h)h=HiddenOf(st,nullptr);
        if(!h) {
            if(!st.linesFullLogged) {
                st.linesFullLogged=true;
                Log("AIMLINE v=%p: %d lines already hidden, the room for this vehicle; line=%p and further ones left showing",
                    st.ref.obj,kLinesPerVehicle,line);
            }
            return;
        }
        *h=HiddenLine{line,segments};
        Put<std::int32_t>(line,kAimLineSegments,0);
    } else if(want==LineWant::show && h) {
        if(!Readable(line,kAimLineSegments+4,true))return;
        if(!EnsurePoints(line,h->segments,at))return;
        Put<std::int32_t>(line,kAimLineSegments,h->segments);
        *h=HiddenLine{};
    }
}

bool AnyHiddenLine(const State& st) noexcept {
    for(const auto& h:st.lines)if(h.line)return true;
    return false;
}

// Who holds a seat, as aim_line_want.h Want reads it: an NPC is a legacy Dummy or a live soldier no machine's player
// drives (npcai.cpp NpcInSeat: the support's real crews, seated as Rider::other), not the rider's object class alone.
aimline::Holder LineHolder(const unsigned char* seat) noexcept {
    switch(SeatRider(seat)) {
        case Rider::none: return aimline::Holder::empty;
        case Rider::dummy: return aimline::Holder::npc;
        case Rider::player: return aimline::Holder::player;
        default: return NpcInSeat(seat) ? aimline::Holder::npc : aimline::Holder::other;
    }
}

// Every seat's guns' lines as Want has them. Only for a vehicle with a state (Crew made it this frame).
void AimLines(unsigned char* vehicle) noexcept {
    State* const st=FindState(vehicle);
    if(!st)return;
    const unsigned count=SeatCount(vehicle);
    const bool enabled=Cfg().enabled;
    // Only the local player's line depends on the three HUDs, and one vehicle needs the answer once.
    bool checkedSight=false,sight=false;
    const auto ownSight=[&] {
        if(!checkedSight) {
            sight=(Cfg().sazabi && IsSazabi(vehicle)) || PlayerJetOwnSight(vehicle) || PlayerHeliOwnSight(vehicle) || PlayerStockOwnSight(vehicle);
            checkedSight=true;
        }
        return sight;
    };
    const bool anyHidden=AnyHiddenLine(*st);
    for(unsigned i=0;i<count && i<16;++i) {
        auto seat=SeatAt(vehicle,i);
        const auto n=At<std::uint64_t>(seat,kSeatWeaponCount);
        if(!n || n>16)continue;
        // Decide want before touching holder/weapon/aimline pages: a seat that
        // only wants to show lines when nothing on this vehicle is hidden needs
        // zero Readable() calls.
        const auto holder=enabled ? LineHolder(seat) : aimline::Holder::other;
        const LineWant want=enabled ? aimline::Want(holder,holder==aimline::Holder::player && ownSight()) : LineWant::show;
        if(want==LineWant::keep || (want==LineWant::show && !anyHidden))continue;
        const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
        if(!Readable(holders,n*8))continue;
        // Loaded aircraft and multi-gun tanks often have independent allocations.
        // Batch this seat's current pages (n >= 2). Revalidate every line in
        // order, and reacquire the holder after a restoration (which can call
        // the game's allocator). No cross-frame pointer cache.
        unsigned char* lines[16];
        const bool batch=n>=2 && enabled;
        if(batch) {
            // Snapshot only this seat. A failed group check falls back
            // per member so one unreadable mount cannot mask its neighbours.
            std::memcpy(lines,holders,n*sizeof(*holders));
            const bool mounts=ReadableAimGroup<kHolderWeapon+8>(lines,n);
            for(std::uint64_t w=0;w<n;++w) {
                auto* const mh=lines[w];
                lines[w]=mounts || Readable(mh,kHolderWeapon+8) ? At<unsigned char*>(mh,kHolderWeapon) : nullptr;
            }
            const bool weapons=ReadableAimGroup<kWeaponAimLine+8>(lines,n);
            const void* pages[16];
            if(!weapons) {
                int occupied=0;
                for(std::uint64_t w=0;w<n;++w)if(lines[w] && !stepobj::Trusted(lines[w]))pages[occupied++]=lines[w];
                if(occupied>1)edf::PrefetchReadable(pages,kWeaponAimLine+8,occupied);
            }
            int found=0;
            for(std::uint64_t w=0;w<n;++w) {
                auto* const weapon=lines[w];
                lines[w]=weapons || stepobj::Reads(weapon,kWeaponAimLine+8) ? At<unsigned char*>(weapon,kWeaponAimLine) : nullptr;
                if(lines[w])pages[found++]=lines[w];
            }
            if(found>=2)edf::PrefetchReadable(pages,kAimLineSegments+4,found);
        }
        for(std::uint64_t w=0;w<n;++w) {
            auto* line=batch && want!=LineWant::show ? ReadableAimLine(lines[w]) : AimLineOf(holders,w);
            if(!line)continue;
            SetLine(*st,line,want,reinterpret_cast<const float*>(vehicle+kPosition));
        }
    }
}

// WithTeamField: `f` run with the vehicle on `team` for the stock seat checks, put back right after (a fault too): the field alone (+0x314), not
// registered. The board prompt (0x5735E7) and the board button (0x56D77F) call their visitors, and the visitors
// FindSeat (slot 49), while the team manager walks a team's set (0x5E11D0): a SetTeam there takes the vehicle out
// of the set the walk is in and frees the node the walk stands on. It read freed memory (a dynamic_cast on it threw:
// dumps EDF6.exe.76548, .66844) or a broken tree (an 'object' at 0x68, the walk never ending: the game hung,
// 2026-10-05 10:30). A field changed and put back within the visit leaves every set as it is (they are keyed by
// the object's address); the vehicle's real team changes only as the stock code changes it (the player getting in).
// The one raw write of +0x314 (tools/selftest.py team_changes_go_through_set_team names this function).
template<class F> auto WithTeamField(unsigned char* v,std::int32_t team,F f) noexcept -> decltype(f()) {
    const std::int32_t was=At<std::int32_t>(v,kTeam);
    Put<std::int32_t>(v,kTeam,team);
    decltype(f()) r{};
    __try { r=f(); } __except(EXCEPTION_EXECUTE_HANDLER) {}
    Put<std::int32_t>(v,kTeam,was);
    return r;
}

// `check` with the NPC riders of the vehicle's NPC-held seats hidden (put back after, a fault too).
template<class F> bool WithRidersHidden(unsigned char* vehicle,F check) noexcept {
    void* saved[16]{};
    const unsigned count=SeatCount(vehicle);
    for(unsigned i=0;i<count && i<16;++i) {
        auto seat=SeatAt(vehicle,i);
        if(SeatRider(seat)!=Rider::dummy && !NpcCanYieldSeat(seat))continue;
        saved[i]=At<void*>(seat,kSeatRiderCtrl);Put<void*>(seat,kSeatRiderCtrl,nullptr);
    }
    bool ok=false;
    __try { ok=check(); } __except(EXCEPTION_EXECUTE_HANDLER) { ok=false; }
    for(unsigned i=0;i<count && i<16;++i)if(saved[i])Put<void*>(SeatAt(vehicle,i),kSeatRiderCtrl,saved[i]);
    return ok;
}

// Run `check` with the NPC riders of the vehicle's NPC-held seats hidden and the vehicle on its own
// team (see OwnTeam, WithTeamField); restores both before returning.
template<class F> bool WithDummiesHidden(unsigned char* vehicle,F check) noexcept {
    return WithTeamField(vehicle,OwnTeam(vehicle),[&]{ return WithRidersHidden(vehicle,check); });
}


// A free seat other than `skip` for the NPC to move into, or -1.
int FreeGunnerSeat(unsigned char* vehicle,unsigned skip) noexcept {
    const unsigned count=SeatCount(vehicle);
    for(unsigned i=0;i<count;++i)if(i!=skip && SeatRider(SeatAt(vehicle,i))==Rider::none)return static_cast<int>(i);
    return -1;
}

// The NPC now seated in `to` as well leaves `from`; a fault in that clear takes it out of `to` again, so it
// is never left in two seats (or the player's seat still held). False then.
bool LeaveSeat(unsigned char* vehicle,unsigned char* from,unsigned char* to) noexcept {
    __try { reinterpret_cast<SeatFn>(image+kSeatClear)(vehicle,from); return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) {}
    __try { reinterpret_cast<SeatFn>(image+kSeatClear)(vehicle,to); }
    __except(EXCEPTION_EXECUTE_HANDLER){Log("BUMP v=%p: the move undo faulted too",vehicle);}
    return false;
}

}  // namespace

bool VehiclePowered(const void* vehicle) noexcept {
    const State* s=FindState(vehicle);
    return s && s->powered;
}
void PowerVehicle(const void* vehicle) noexcept {
    if(State* s=StateFor(vehicle,GameMs()))s->powered=true;
}

// The NPC in seat `from` to seat `to` (seat, then clear: LeaveSeat pairs them). False: not moved, the NPC still where
// it was (the seat refused it, or the clear faulted and the seating was undone).
bool MoveRider(unsigned char* vehicle,unsigned from,unsigned to) noexcept {
    if(NpcCanYieldSeat(SeatAt(vehicle,from)))return NpcMoveSeat(vehicle,from,static_cast<int>(to));
    auto seat=SeatAt(vehicle,from);
    auto rider=const_cast<void*>(RiderObject(seat));
    auto dest=reinterpret_cast<SeatRideFn>(image+kSeatRide)(vehicle,rider,static_cast<int>(to),false);
    return dest && LeaveSeat(vehicle,seat,dest);
}

namespace {
// Free the NPC-held seat `index` for the player: move the NPC to a free gunner seat, else kick it. Every
// choice is made before the first write; the move is seat, then clear (LeaveSeat pairs them). False when the
// seat could not be freed (the caller then offers the player nothing).
bool Bump(unsigned char* vehicle,unsigned index) noexcept {
    auto seat=SeatAt(vehicle,index);
    auto rider=const_cast<void*>(RiderObject(seat));
    const int gunner=Cfg().bumpToGunner ? FreeGunnerSeat(vehicle,index) : -1;
    if(NpcCanYieldSeat(seat))return NpcMoveSeat(vehicle,index,gunner);
    bool freed=false;
    if(gunner>=0) {
        if(auto to=reinterpret_cast<SeatRideFn>(image+kSeatRide)(vehicle,rider,gunner,false)) {
            freed=LeaveSeat(vehicle,seat,to);
            Log(freed ? "BUMP v=%p seat=%u -> npc moved to gunner seat %d" : "BUMP v=%p seat=%u -> the move to seat %d faulted: undone",
                vehicle,index,gunner);
            if(!freed)return false;   // as it was: the NPC still in its seat
        }
    }
    if(!freed) {
        reinterpret_cast<SeatFn>(image+kSeatKick)(vehicle,seat);
        Log("BUMP v=%p seat=%u -> npc kicked (no free gunner seat)",vehicle,index);
    }
    if(State* st=FindState(vehicle))st->bumpedAt=GameMs();
    return true;
}

// The gunship's two seats (playerjet_crew.inc, docs/manual 炮舰机): the board button takes the seat GunshipBoardSeat names,
// not the stock first free one (the gunner's, while the NPC flies). The NPC in that seat moves to the other one when it
// is free (Bump: the pilot to the gun, or the gunner up to the stick: the gunship keeps its pilot), else it is kicked;
// then the seat is reserved as the stock FindSeat reserves the one it finds (0x633BFE: 0x633FE0(vehicle, human, seat),
// returned). nullptr: not a gunship with both seats, not the player's to board now, or that seat not theirs to take (the
// stock / generic path goes on).
using ReserveSeatFn=void(__fastcall*)(void*,void*,void*);
constexpr unsigned kReserveSeat=0x633FE0;
unsigned char* GunshipSeat(unsigned char* v,void* human) noexcept {
    if(!IsPlayer(static_cast<const unsigned char*>(human)) || !GunshipCrewSeats(v) || !PlayerJetBoardable(v))return nullptr;
    const unsigned want=GunshipBoardSeat();
    auto seat=SeatAt(v,want);
    const Rider rider=SeatRider(seat);
    if(rider!=Rider::none && rider!=Rider::dummy && !NpcCanYieldSeat(seat))return nullptr;
    const auto canRide=[&]{ return reinterpret_cast<CanRideSeatFn>(image+kCanRideSeat)(v,human,seat); };
    if(!WithDummiesHidden(v,canRide))return nullptr;   // out of reach, or its class may not sit there
    if(rider!=Rider::none && !Bump(v,want))return nullptr;
    return WithTeamField(v,OwnTeam(v),[&]()->unsigned char* {   // the stock seat check's team (see WithTeamField)
        if(!canRide())return nullptr;
        reinterpret_cast<ReserveSeatFn>(image+kReserveSeat)(v,human,seat);
        Log("BOARD v=%p gunship: the player takes the %s seat",v,want==kGunnerSeat ? "gunner" : "pilot");
        return seat;
    });
}

// Sample stock vehicles in the native player visitor. Uncrewed vehicles need no plugin State.
struct NearbyDoor {
    stepfresh::Step stamp=0;
    const void* owner=nullptr;
    BoardingEntrance mark{};
    const void* vehicle=nullptr;
};
NearbyDoor nearby{};
unsigned char* __fastcall FindSeatHook(void* vehicle,void* human) {
    EnsureInputs();   // the board button in the first mission (with no prompt hook nor mission start hooked)
    const int cls=ClassOf(vehicle);
    const FindSeatFn originalFindSeat=cls>=0 && cls<kClassCount && originalFindSeat_[cls] ?
        originalFindSeat_[cls] : reinterpret_cast<FindSeatFn>(image+kFindSeat);
    // The boarding gun's press (boarding.cpp): the vehicle its round hit, no other the visitor comes to first.
    if(const void* only=BoardingOnly(); only && only!=vehicle)return nullptr;
    // A Dreadnought's hangars (dreadnought_hangar.inc HangarBoard): the local player standing over a fitted one takes a
    // fighter of it out through its bay, no seat of the ship's (the user's choice, 2026-10-24).
    if(Cfg().enabled) {
        bool hangar=false;
        __try { hangar=DreadnoughtHangarBoard(static_cast<unsigned char*>(vehicle),static_cast<unsigned char*>(human)); } __except(EXCEPTION_EXECUTE_HANDLER) {}
        if(hangar)return nullptr;
    }
    // The sidecar motorcycle's sidecar (sidecar.cpp): the player standing nearer it than the saddle takes it, no seat.
    if(Cfg().enabled) {
        bool sidecar=false;
        __try { sidecar=SidecarBoard(static_cast<unsigned char*>(vehicle),static_cast<unsigned char*>(human)); } __except(EXCEPTION_EXECUTE_HANDLER) {}
        if(sidecar)return nullptr;
    }
    auto& survey=accessmotion::survey;
    auto* claim=accessmotion::For(human);
    if((human && survey.rider==human) || (claim && claim->committing)){
        auto* v=static_cast<unsigned char*>(vehicle);
        auto* h=static_cast<unsigned char*>(human);
        if(!v || v[kDead] || IsSub(v) || (IsJet(v) && !PlayerJetBoardable(v)))return nullptr;
        const auto count=SeatCount(v);
        for(unsigned i=0;i<count;++i){
            auto* chosen=SeatAt(v,i);
            if(claim && (claim->vehicle!=v || claim->seat!=chosen))continue;
            if(accessmotion::Taken(chosen,human))continue;
            if(GunshipCrewSeats(v) && i!=GunshipBoardSeat())continue;
            const bool empty=SeatRider(chosen)==Rider::none;
            if(!empty && (!Cfg().bump || BumpSuppressed() ||
               (SeatRider(chosen)!=Rider::dummy && !NpcCanYieldSeat(chosen))))continue;
            const auto fits=[&]{return reinterpret_cast<CanRideSeatFn>(image+kCanRideSeat)(v,human,chosen);};
            if(!WithTeamField(v,OwnTeam(v),[&]{return empty ? fits() : WithDummiesHidden(v,fits);}))continue;
            if(claim){
                if(!empty && !Bump(v,i))return nullptr;
                if(!WithTeamField(v,OwnTeam(v),fits))return nullptr;
                reinterpret_cast<ReserveSeatFn>(image+kReserveSeat)(v,human,chosen);
                return chosen;
            }
            float point[3],reach;
            if(!SeatPoint(v,i,point,&reach))continue;
            const float* here=reinterpret_cast<const float*>(h+kPosition);
            const float x=here[0]-point[0],y=here[1]-point[1],z=here[2]-point[2];
            const float distance=x*x+y*y+z*z;
            if(std::isfinite(distance) && (!survey.vehicle || distance<survey.distance))
                survey={human,v,i,distance};
        }
        return nullptr;
    }
    if(Cfg().enabled && Cfg().bump && !BumpSuppressed()) {
        unsigned char* crewSeat=nullptr;
        __try { crewSeat=GunshipSeat(static_cast<unsigned char*>(vehicle),human); } __except(EXCEPTION_EXECUTE_HANDLER) {}
        if(crewSeat)return crewSeat;
    }
    // Select the indicated native entrance on multi-seat vehicles. Check the seat again
    // in the active visitor and let the stock path handle changed occupancy and NPC yields.
    if(Cfg().enabled && nearby.owner==human && nearby.vehicle==vehicle && nearby.mark.inReach &&
       !BoardingOnly() && !BumpSuppressed() &&
       stepfresh::Fresh(nearby.stamp,stepfresh::Now(),stepfresh::kEveryStep)){
        auto* v=static_cast<unsigned char*>(vehicle);
        const unsigned slot=nearby.mark.seat;
        if(slot<SeatCount(v) && !IsJet(v) && !IsSub(v)){
            auto* chosen=SeatAt(v,slot);
            if(SeatRider(chosen)==Rider::none &&
               reinterpret_cast<CanRideSeatFn>(image+kCanRideSeat)(v,human,chosen)){
                reinterpret_cast<ReserveSeatFn>(image+kReserveSeat)(v,human,chosen);
                return chosen;
            }
        }
    }
    auto seat=originalFindSeat(vehicle,human);
    if(seat || !Cfg().enabled || !Cfg().bump || BumpSuppressed())return seat;
    __try {
        auto v=static_cast<unsigned char*>(vehicle);
        // The jets: only one of ours the player may board now (on the ground or hovering low and slow, playerjet.cpp
        // PlayerJetBoardable); its pilot is kicked (it has no other seat).
        if(!IsPlayer(static_cast<const unsigned char*>(human)) || (IsJet(v) && !PlayerJetBoardable(v)) || IsSub(v))return nullptr;
        // An NPC still aboard (one moved to a gunner seat, the player gone again) keeps the vehicle on
        // its team, and the stock check then refuses even a free seat: ask again on the vehicle's own.
        const auto team=At<std::int32_t>(v,kTeam),own=OwnTeam(v);
        if(team!=own) {
            if(auto free=WithTeamField(v,own,[&]{ return originalFindSeat(vehicle,human); }))return free;   // see WithTeamField
        }
        const unsigned count=SeatCount(v);
        for(unsigned i=0;i<count;++i) {
            auto s=SeatAt(v,i);
            if(SeatRider(s)!=Rider::dummy && !NpcCanYieldSeat(s))continue;
            const bool ok=WithDummiesHidden(v,[&]{ return reinterpret_cast<CanRideSeatFn>(image+kCanRideSeat)(v,human,s); });
            if(!ok)continue;
            // the stock slot 49 re-checks the team (see WithTeamField)
            return WithTeamField(v,own,[&]{ return Bump(v,i) ? originalFindSeat(vehicle,human) : nullptr; });
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return nullptr;
}

// The boarding point as the game reads it (debug; docs/re/player-jet-re.md §12): once per jet the player may board,
// when the player on foot first comes within kDoorLogRange of it, seat 0's riding point and stock reach (heli.cpp
// SeatPoint, CanRideSeat's own reading) from its position (its collision box's centre) in its own frame, where the
// player stands in that frame, their distance to the point and the stock prompt's answer. pylib/vcobjects.py
// move_door puts the point on the ground beside the box; its y says whether `mdl` carries the grounding's lift there.
constexpr float kDoorLogRange=40.0f;
constexpr int kDoorLogged=64;
const void* doorLogged[kDoorLogged]{};
int doorLoggedNext=0;

void ToFrame(const unsigned char* v,const float* world,float* out) noexcept {
    const float* p=reinterpret_cast<const float*>(v+kPosition);
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    const float d[3]={world[0]-p[0],world[1]-p[1],world[2]-p[2]};
    for(int r=0;r<3;++r)out[r]=d[0]*m[r*4]+d[1]*m[r*4+1]+d[2]*m[r*4+2];
}

void DoorLog(const unsigned char* v,const unsigned char* human,bool prompt) noexcept {
    for(const void* p:doorLogged)if(p==v)return;
    const float* hp=reinterpret_cast<const float*>(human+kPosition);
    float who[3],door[3],at[3],reach=0.0f;
    ToFrame(v,hp,who);
    if(who[0]*who[0]+who[1]*who[1]+who[2]*who[2]>kDoorLogRange*kDoorLogRange)return;
    if(!SeatPoint(v,0,at,&reach))return;
    doorLogged[doorLoggedNext++%kDoorLogged]=v;
    ToFrame(v,at,door);
    const float g[3]={hp[0]-at[0],hp[1]-at[1],hp[2]-at[2]};
    Log("DOOR v=%p seat 0's door at (%.2f,%.2f,%.2f) from object frame, reach %.2f m; the player at "
        "(%.2f,%.2f,%.2f), %.2f m from the door; the stock prompt %s",v,door[0],door[1],door[2],reach,who[0],who[1],
        who[2],std::sqrt(g[0]*g[0]+g[1]*g[1]+g[2]*g[2]),prompt ? "shows" : "does not show");
}

void SampleDoor(unsigned char* v,unsigned char* human) noexcept {
    const auto now=stepfresh::Now();
    if(nearby.stamp!=now || nearby.owner!=human)nearby={now,human,{}};
    if(v[kDead] || human[kDead])return;
    const auto* pos=reinterpret_cast<const float*>(human+kPosition);
    const auto mask=At<std::uint32_t>(human,0x31C);
    auto& best=nearby.mark;
    for(unsigned i=0;i<SeatCount(v);++i){
        auto* seat=SeatAt(v,i);
        const auto flags=At<std::uint32_t>(seat,0x30)&At<std::uint32_t>(seat,0x34);
        if(!(mask&flags))continue;
        const auto team=At<std::int32_t>(v,kTeam);
        if(team!=kTeamVehicle && team!=At<std::int32_t>(human,kTeam) && !(flags&0x80))continue;
        const auto who=SeatRider(seat);
        const bool full=accessmotion::Taken(seat,human) || (who!=Rider::none && !(Cfg().bump && !BumpSuppressed() &&
                        (who==Rider::dummy || NpcCanYieldSeat(seat))));
        float point[3],reach;
        if(!SeatPoint(v,i,point,&reach) || !std::isfinite(reach) || reach<=0.f)continue;
        const float x=point[0]-pos[0],y=point[1]-pos[1],z=point[2]-pos[2];
        const float d=std::sqrt(x*x+y*y+z*z);
        if(!std::isfinite(d) || d>reach+12.f)continue;
        if(full && d>reach+2.f)continue;
        const bool usable=!full && d<reach;
        if(best.of && best.full!=full && full)continue;
        if(best.of && best.full==full && (best.inReach!=usable ? best.inReach : best.distance<=d))continue;
        std::memcpy(best.at,point,12);
        best.reach=reach;best.distance=d;best.inReach=usable;
        nearby.vehicle=v;
        best.seat=i;best.gun=i && At<std::uint64_t>(seat,kSeatWeaponCount)>0;best.full=full;
        best.of=reinterpret_cast<std::uintptr_t>(v)*8u+i;
    }
}

// The on-foot ride prompt, once per object per frame for every human on foot.
void __fastcall PromptHook(void* functor,void* object) {
    originalPrompt(functor,object);
    if(!Cfg().enabled)return;
    __try {
        auto f=static_cast<unsigned char*>(functor);
        auto human=At<unsigned char*>(f,kFunctorHuman);
        if(!IsPlayer(human))return;
        if(accessmotion::For(human)){f[kFunctorResult]=0;return;}
        SeePlayer(reinterpret_cast<const float*>(human+kPosition),At<std::int32_t>(human,kTeam));
        EnsureInputs();    // first mission frame: every plugin has loaded by now
        // `object`: a member of the team the manager walks (0x5E11D0) under its lock (0x5E1207 call 0x50BC0): live for
        // this visit, so its vtable is read without asking Readable first. (The stock visitor 0x5725A0 need not have
        // touched it: with the human's [+0x1550] set and that one's [+8] non-zero it returns at once, 0x5725C0 jne
        // 0x5725FB, before its __RTDynamicCast.) Asked once per object per frame on the player's walk (stress:100
        // 2026-11-08: 1.1 ms a frame, a working-set call an object). Only a 506 can be a jet or the carrier's sub
        // (IsJet / IsSub: a 506's mark, BodyMark 0 for any other vtable), so both, which ask Readable for the mark, are
        // asked of a 506 alone.
        const auto vtable=At<const void*>(object,0);
        const bool body506=Heli506Vtable(vtable);
        // DoorLog only reads this vehicle. Reuse the immediate boarding
        // check for the bump gate without retaining a result across frames.
        const bool jet=body506 && IsJet(object);
        const bool allowed=jet && PlayerJetBoardable(object);
        if(Cfg().debug && allowed)DoorLog(static_cast<const unsigned char*>(object),human,f[kFunctorResult]!=0);
        if(ClassOfVtable(vtable)<0 || (jet && !allowed) || (body506 && IsSub(object)))return;
        SampleDoor(static_cast<unsigned char*>(object),human);
        if(!Cfg().bump || BumpSuppressed() || f[kFunctorResult])return;
        auto v=static_cast<unsigned char*>(object);
        bool any=false;
        for(unsigned i=0;i<SeatCount(v);++i)any=any || SeatRider(SeatAt(v,i))==Rider::dummy || NpcCanYieldSeat(SeatAt(v,i));
        if(any && WithDummiesHidden(v,[&]{ return reinterpret_cast<CanRideFn>(image+kCanRide)(v,human); }))
            f[kFunctorResult]=1;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

float Distance2(const unsigned char* vehicle,const float* pos) noexcept {
    const float* p=reinterpret_cast<const float*>(vehicle+kPosition);
    const float d[3]={p[0]-pos[0],p[1]-pos[1],p[2]-pos[2]};
    return d[0]*d[0]+d[1]*d[1]+d[2]*d[2];
}

// TestBoardVehicle (tests only, tests/autopilot): kTestBoardMs after the first vehicle of that class is seen (the player
// has landed), the player on foot is put into it once a mission, as the boarding gun puts them (BoardingRequest).
// A request is made only while the board button can act (not BoardButtonBlocked) and none is underway; one that ends
// with the player still on foot is made again, up to kTestBoardTries. Until 2026-10-21 it was made once, whenever the
// time came: in the test range the soldier is busy (+0x5D0 bit 2, act 0x29E) for 10 s at a time, the boarding's
// kTryMs of presses ran out inside it ("no seat of 1 taken in 90 presses ... +0x5D0=0000029e") and two background runs
// in three never boarded (docs/feedback/feedback-2026-10-21-attitude-indicator.md).
constexpr ULONGLONG kTestBoardMs=6000;
constexpr int kTestBoardTries=8;
bool testBoarded=false;
int testBoardTries=0;
ULONGLONG testBoardSeen=0;
bool TestBoardMatches(const unsigned char* vehicle,int cls,const char* want) noexcept {
    // A pre-split SGO keeps its old test selector too. A new wing must
    // never be mistaken for a 506 by a helicopter acceptance run.
    cls=RuntimeClass(vehicle,cls);
    const auto matches=[&](const char* name) noexcept {
        return std::strstr(ClassLabel(cls),name)!=nullptr ||
            (cls==kFixedWingClass && At<const void*>(vehicle,0)==image+kVt506 &&
             std::strstr("506_Helicopter",name)!=nullptr);
    };
    const char* separator=std::strchr(want,'@');
    if(!separator)return matches(want);
    char className[32]{};
    const auto length=static_cast<std::size_t>(separator-want);
    if(!length || length>=sizeof(className) || !separator[1])return false;
    std::memcpy(className,want,length);
    if(!matches(className))return false;
    const auto inst=vehicle+0xEE0;
    if(!Readable(inst,0x24))return false;
    const auto n=At<std::int32_t>(inst,0x20);
    const auto bones=At<const unsigned char*>(inst,0x10);
    if(n<=0 || n>256 || !Readable(bones,static_cast<std::size_t>(n)*0x110))return false;
    wchar_t wanted[32]{};
    std::size_t size=0;
    for(const char* p=separator+1;*p && size<31;++p)wanted[size++]=static_cast<unsigned char>(*p);
    for(int i=0;i<n;++i) {
        const auto name=At<const wchar_t*>(bones+static_cast<std::size_t>(i)*0x110,0);
        if(name && Readable(name,(size+1)*sizeof(wchar_t)) && std::wcscmp(name,wanted)==0)return true;
    }
    return false;
}
void TestBoard(unsigned char* vehicle,int cls) noexcept {
    const char* want=Cfg().testBoardVehicle;
    if(!want[0] || testBoarded || !TestBoardMatches(vehicle,cls,want))return;
    const ULONGLONG ms=GameMs();
    if(!testBoardSeen)testBoardSeen=ms;
    unsigned char* const human=PlayerHuman();
    if(ms-testBoardSeen<kTestBoardMs || !human)return;
    if(!HumanOnFoot(human)){testBoarded=true;Log("TESTBOARD: the player is aboard (request %d)",testBoardTries);return;}
    if(BoardingUnderway() || BoardButtonBlocked(human))return;
    if(testBoardTries>=kTestBoardTries){testBoarded=true;Log("TESTBOARD: not aboard after %d requests, given up",testBoardTries);return;}
    ++testBoardTries;
    Log("TESTBOARD v=%p %s: the player put into it (request %d)",vehicle,ClassLabel(cls),testBoardTries);
    BoardingRequest(vehicle);
}

void Crew(unsigned char* vehicle,int cls) noexcept {
    MissionCrewVehicleFrame(vehicle);
    if(!Readable(vehicle,kSeatCount+8,true) || vehicle[kDead])return;
    TestBoard(vehicle,cls);
    const auto now=GameMs();
    const unsigned count=SeatCount(vehicle);
    // anyPlayer: a player of any machine aboard (no NPC driver for it); localPlayer: this machine's (its fix).
    bool anyPlayer=false,localPlayer=false,driver=false,started=false;
    int dummies=0;
    for(unsigned i=0;i<count;++i) {
        const Rider r=SeatRider(SeatAt(vehicle,i));
        localPlayer=localPlayer || r==Rider::player;
        started=started || (r!=Rider::none && r!=Rider::player);   // this machine's player starts it in PowerVehicle
        anyPlayer=anyPlayer || AnyPlayerIn(SeatAt(vehicle,i));
        driver=driver || (i==0 && r!=Rider::none);
        dummies+=r==Rider::dummy;
    }
    // The player riding: their fix, whether or not this vehicle has a state.
    if(localPlayer)SeePlayer(reinterpret_cast<const float*>(vehicle+kPosition),At<std::int32_t>(vehicle,kTeam));
    State* const sp=StateFor(vehicle,now);
    if(!sp)return;
    State& st=*sp;st.seen=now;
    st.powered=st.powered || started;
    if(Cfg().debug && now-st.loggedAt>5000) {
        st.loggedAt=now;
        char riders[17]{};
        for(unsigned i=0;i<count && i<16;++i)riders[i]="-dPo"[static_cast<int>(SeatRider(SeatAt(vehicle,i)))];
        const float* p=reinterpret_cast<const float*>(vehicle+kPosition);
        Log("VEH v=%p %s team=%d playerTeam=%d seats=[%s] pos=(%.0f,%.0f,%.0f) dist=%.0f",vehicle,ClassLabel(cls),
            At<std::int32_t>(vehicle,kTeam),player.team,riders,p[0],p[1],p[2],player.at ? std::sqrt(Distance2(vehicle,player.pos)) : -1.0f);
    }
    if(anyPlayer){if(SeatRider(SeatAt(vehicle,0))==Rider::player)st.playerAt=now;st.emptySince=0;return;}
    // A player jet waits for the player, and so does one of the plugin's aircraft the player holds (playerjet.cpp).
    // A sidecar passenger does not grant driver authority; an existing real driver is assigned separately.
    if(driver || !Cfg().autoCrew || cls==kFixedWingClass || IsPlayerJet(vehicle) || PlayerJetHolds(vehicle) || SidecarHoldsPlayer(vehicle) || IsPrimerVehicle(vehicle) ||
       JetFliesItself(vehicle) || IsDreadnought(vehicle)){st.emptySince=0;return;}   // a drone of the plugin's: no one is ever seated in it; the Dreadnought waits for the player
    // Online, the host coordinates recruitment for registered vehicles. Real soldiers keep their native
    // network identities and announce boarding; each vehicle copy follows the resulting native authority.
    if(!OnlineMaySeatNpc(vehicle)){st.emptySince=0;return;}
    if(!st.emptySince)st.emptySince=now;
    // Every first-use parked vehicle belongs to the waiting player, not only helicopters/Proteus.
    // An existing mission NPC is untouched above; a player must have driven seat 0 before auto-crew is eligible.
    if(!st.playerAt && !Cfg().npcCrewTest)return;   // NpcCrewTest: tests only (tests/autopilot)
    // Wait out the delay since it emptied, since a player left it and since a bump (the player is
    // walking up to the seat it reserved).
    ULONGLONG since=st.emptySince;
    if(st.playerAt>since)since=st.playerAt;
    if(st.bumpedAt>since)since=st.bumpedAt;
    if(now-since<Cfg().crewDelayMs)return;
    // Its own team, not the one an NPC left aboard (in a gunner seat) holds it on.
    const auto team=OwnTeam(vehicle);
    if(!player.at || now-player.at>10000 || (team!=player.team && team!=kTeamVehicle))return;
    if(Cfg().crewRange>0.0f && Distance2(vehicle,player.pos)>Cfg().crewRange*Cfg().crewRange)return;
    // Existing soldiers walk to the entrance; an empty vehicle never creates a new occupant.
    if(!SeatNpcRider(vehicle,false))return;
    st.crewedAt=now;st.emptySince=0;st.ownTeam=team;
    // HeliFrame starts piloting only after the assigned real soldier actually boards.
    Log("CREW v=%p %s seats=%u driver=%d",vehicle,ClassLabel(cls),count,SeatRider(SeatAt(vehicle,0))==Rider::dummy);
}

// A vehicle's input step that took kSlowMs or more (the stock one, the plugin's) is logged (Debug=1, once a
// second at most): the hitch at a mission's start with the submarine carrier out, to tell whose it is.
constexpr double kSlowMs=8.0;
void SlowLog(int cls,const void* v,LONGLONG stock,LONGLONG plugin) noexcept {
    static ULONGLONG at=0;
    static const double msPerTick=[]{LARGE_INTEGER f;QueryPerformanceFrequency(&f);return 1000.0/static_cast<double>(f.QuadPart);}();
    if(!Cfg().debug)return;
    const double s=static_cast<double>(stock)*msPerTick,p=static_cast<double>(plugin)*msPerTick;
    if(s<kSlowMs && p<kSlowMs)return;
    const ULONGLONG now=GetTickCount64();
    if(now-at<1000)return;
    at=now;
    Log("SLOW v=%p %s: stock input %.1f ms, plugin %.1f ms",v,ClassLabel(RuntimeClass(v,cls)),s,p);
}

// Once a game frame, from the first vehicle input of the frame: what is no one vehicle's (the sea rescue,
// which needs no heli to exist yet; the HUD's publish of what it gathered last frame).
ULONGLONG tickFrame=0;
// Diagnostics of things under the ground (the user, 2026-10-04: everything falls through it now and then, the
// player too; the RE found no single cause, docs/re/bigworld-re.md): an object is under the terrain when a map ray
// from kProbeUp over it hits a fixed floor above it and there is no fixed floor below, as in recovery
// (a bridge or a roof over it has ground under it too). Each object's going under and coming back up is logged
// (UNDERGROUND), at most one line per kUnderLogMs: where, the surface over it, its fall speed, a soldier's support
// state; coming up, the jump (the game's put-back, 0x5A9E50, moves a vehicle up but keeps its fall speed).
constexpr float kProbeUp=400.0f;
constexpr ULONGLONG kUnderLogMs=5000,kUnderEveryMs=100;
constexpr std::size_t kHumanSupport=0x711;   // CharacterControl_Walk +0x91: 2 on the ground, 1 sliding, 0 in the air
struct UnderWatch { const void* object; float y; ULONGLONG ms,loggedAt; bool under; };
// Room for every vehicle and the player at once; when full, the one probed longest ago gives way (it used to be
// slot 0 whenever none was stale: past 64 objects the newcomers and slot 0 took each other's place every frame,
// each time with no probe time, so they cast both rays every frame, 2026-10-07 CPU audit).
UnderWatch underWatch[256]{};
underground::State playerRecover{};
underground::State vehicleRecover{};
ULONGLONG playerRecoverProbeMs=0,vehicleRecoverProbeMs=0;
ULONGLONG playerRecoverFailMs=0;
OriginShiftHook undergroundOriginShift([](const float* off) noexcept {
    underground::ShiftOrigin(playerRecover,off);
    underground::ShiftOrigin(vehicleRecover,off);
    if(off)for(auto& w:underWatch)if(w.ms)w.y+=off[1];
});

bool HumanInVehicle(const unsigned char* human) noexcept {
    const auto ctrl=At<const unsigned char*>(human,kHumanVehicleCtrl);
    return ctrl && Readable(ctrl,0x10) && At<std::int32_t>(ctrl,8)!=0;
}

bool PlayerRidesVehicle(unsigned char* v) noexcept {
    const unsigned count=SeatCount(v);
    for(unsigned i=0;i<count;++i)if(SeatRider(SeatAt(v,i))==Rider::player)return true;
    return false;
}

void ProbeFloors(underground::Sample& s,bool needBelow) noexcept {
    const float* p=s.pos;
    const float upFrom[3]={p[0],p[1]+kProbeUp,p[2]},upTo[3]={p[0],p[1]-1.0f,p[2]};
    float aboveHit[3]{};
    if(MapGroundRay(upFrom,upTo,aboveHit)>=0.0f && std::isfinite(aboveHit[1])) {
        s.hasSurfaceAbove=true;
        s.surfaceAboveY=aboveHit[1];
    }
    // A new diagnostic track without overhead needs no second ray.
    if(!needBelow && !underground::Overhead(s))return;
    const float down[3]={p[0],p[1]-3000.0f,p[2]};
    float belowHit[3]{};
    if(MapGroundRay(p,down,belowHit)>=0.0f && std::isfinite(belowHit[1])) {
        s.hasGroundBelow=true;
        s.groundClearance=p[1]-belowHit[1];
    }
}

underground::Sample SampleUnderground(const unsigned char* obj,bool isHuman,ULONGLONG ms) noexcept {
    underground::Sample s{};
    const float* p=reinterpret_cast<const float*>(obj+kPosition);
    if(!std::isfinite(p[0]+p[1]+p[2]))return s;
    if(!StreamWorldRouteReady(p))return s;   // an unpublished floor cannot rule out a bridge or a cave
    s.object=obj;
    s.pos[0]=p[0];s.pos[1]=p[1];s.pos[2]=p[2];
    s.valid=true;
    s.ms=ms;
    ProbeFloors(s,true);
    const bool overhead=underground::Overhead(s);
    s.grounded=isHuman ? (At<unsigned char>(obj,kHumanSupport)==2)
                       : (s.hasGroundBelow && !overhead && s.groundClearance>=underground::kSafeClearanceMin &&
                          s.groundClearance<=underground::kSafeClearanceMax);
    const PlayArea pa=MapPlayArea();
    s.hasPlayFloor=pa.hasFloor;
    s.playFloorY=pa.floor;
    s.insidePlayArea=!pa.ground || (p[0]>=pa.lo[0] && p[0]<=pa.hi[0] && p[2]>=pa.lo[1] && p[2]<=pa.hi[1]);
    return s;
}

UnderWatch& WatchOf(const void* object) noexcept {
    UnderWatch* oldest=&underWatch[0];
    for(auto& w:underWatch) {
        if(w.object==object)return w;
        if(w.ms<oldest->ms)oldest=&w;
    }
    *oldest=UnderWatch{object,0.0f,0,0,false};
    return *oldest;
}

void WatchUnder(const unsigned char* object,const char* what,const unsigned char* human) noexcept {
    const float* p=reinterpret_cast<const float*>(object+kPosition);
    if(!std::isfinite(p[0]+p[1]+p[2]))return;
    const ULONGLONG ms=GameMs();
    UnderWatch& w=WatchOf(object);
    if(w.ms && ms-w.ms<kUnderEveryMs)return;   // two rays an object a kUnderEveryMs, not a frame
    if(!StreamWorldRouteReady(p)) {
        w.ms=0;w.under=false;
        return;
    }
    underground::Sample sample{};
    sample.valid=true;
    sample.pos[0]=p[0];sample.pos[1]=p[1];sample.pos[2]=p[2];
    ProbeFloors(sample,w.under);
    const bool under=underground::UnderTerrain(sample,w.under);
    const float dt=w.ms && ms>w.ms ? static_cast<float>(ms-w.ms)*0.001f : 0.0f,vy=dt>0.0f ? (p[1]-w.y)/dt : 0.0f;
    if(under!=w.under && ms-w.loggedAt>=kUnderLogMs) {
        w.loggedAt=ms;
        if(under) {
            const float above=sample.surfaceAboveY-p[1];
            if(human)Log("UNDERGROUND %s %p went under the ground at (%.1f,%.1f,%.1f): the surface %.1f m over it, falling %.1f m/s, support %d",
                         what,object,p[0],p[1],p[2],above,-vy,At<unsigned char>(human,kHumanSupport));
            else Log("UNDERGROUND %s %p went under the ground at (%.1f,%.1f,%.1f): the surface %.1f m over it, falling %.1f m/s",
                     what,object,p[0],p[1],p[2],above,-vy);
        }
        else Log("UNDERGROUND %s %p came back up to (%.1f,%.1f,%.1f): %.0f m in %.2f s",what,object,p[0],p[1],p[2],p[1]-w.y,dt);
    }
    w.under=under;w.y=p[1];w.ms=ms;
}

void UnderPlayer() noexcept {
    unsigned char* const human=PlayerHuman();
    if(!human)return;
    // Neither the transit distance nor the time in the worm is a fall.
    // Keep the last safe ground and the cooldown from any real recovery.
    if(worm::Carries(human)) {
        playerRecover.underSince=0;
        return;
    }
    WatchUnder(human,"player",human);
    if(!Cfg().enabled || !Cfg().undergroundRecover)return;
    if(human[kDead] || (At<std::uint8_t>(human,0x128)&1)!=0 || HumanInVehicle(human)) {
        playerRecover.underSince=0;
        return;
    }
    const ULONGLONG ms=GameMs();
    if(playerRecoverProbeMs && ms>=playerRecoverProbeMs && ms-playerRecoverProbeMs<kUnderEveryMs)return;
    playerRecoverProbeMs=ms;
    const underground::Sample sample=SampleUnderground(human,true,ms);
    const underground::Decision d=underground::Step(playerRecover,sample,0.5f);
    if(d.action==underground::Action::none)return;
    const char* const mode=d.action==underground::Action::toSurface ? "surface" : "safePos";
    if(RecoverHuman(human,d.target))
        Log("UNDERGROUND RECOVER player %p (%s) (%.1f,%.1f,%.1f) -> (%.1f,%.1f,%.1f)",human,mode,
            sample.pos[0],sample.pos[1],sample.pos[2],d.target[0],d.target[1],d.target[2]);
    else if(!playerRecoverFailMs || ms<playerRecoverFailMs || ms-playerRecoverFailMs>=kUnderLogMs) {
        playerRecoverFailMs=ms;
        Log("UNDERGROUND RECOVER FAILED player %p (%s) (%.1f,%.1f,%.1f) -> (%.1f,%.1f,%.1f)",human,mode,
            sample.pos[0],sample.pos[1],sample.pos[2],d.target[0],d.target[1],d.target[2]);
    }
}

// The player off a vehicle onto the floor (ground_snap.h Correct): from the frame they are on foot, kExitWatchMs in which the
// stock get-off (0x5701B0) and the ride state's exit (0x57B12F's warp to the same point) put them down; whenever in it
// they are in the floor under them, they are put on it.
constexpr ULONGLONG kExitWatchMs=1000;
struct ExitWatch { const void* human; bool riding; ULONGLONG off; } exitWatch{};
void ExitGroundTick() noexcept {
    if(!Cfg().enabled){exitWatch=ExitWatch{};return;}
    unsigned char* const human=PlayerHuman();
    if(human!=exitWatch.human)exitWatch=ExitWatch{human,false,0};
    if(!human || human[kDead]){exitWatch=ExitWatch{};return;}
    const auto ctrl=At<const unsigned char*>(human,kHumanVehicleCtrl);
    if(ctrl && Readable(ctrl,0x10) && At<std::int32_t>(ctrl,8)!=0){exitWatch.riding=true;exitWatch.off=0;return;}
    const ULONGLONG ms=GameMs();
    if(exitWatch.riding){exitWatch.riding=false;exitWatch.off=ms;}
    if(!exitWatch.off)return;
    // A bite just after dismount can also overlap this short floor snap.
    if(ms-exitWatch.off>kExitWatchMs || worm::Carries(human)){exitWatch.off=0;return;}
    const float* p=reinterpret_cast<const float*>(human+kPosition);
    if(!std::isfinite(p[0]+p[1]+p[2]))return;
    float to=0.0f;
    const groundsnap::Fix fix=groundsnap::Correct(p,&MapGroundRay,&MapGroundNear,&to);
    if(fix==groundsnap::Fix::deep) {   // under the terrain's support bodies: reported once, not moved (plan A3)
        Log("EXIT the player put down under the ground at (%.1f,%.1f,%.1f): more than %.0f m under the nearest floor, not moved",
            p[0],p[1],p[2],groundsnap::kMostLift);
        exitWatch.off=0;
        return;
    }
    if(fix!=groundsnap::Fix::lift)return;
    const float at[3]={p[0],to,p[2]};
    const float was=p[1];
    if(WarpHuman(human,at))Log("EXIT the player put down %.2f m in the floor at (%.1f,%.1f,%.1f): put on it",to-groundsnap::kLift-was,at[0],at[1],at[2]);
}

void UnderVehicle(unsigned char* v) noexcept {
    if(!v)return;
    if(worm::Carries(v)) {
        // The recovery record belongs to the player's last ridden vehicle.
        if(vehicleRecover.tracked==v)vehicleRecover.underSince=0;
        return;
    }
    const int c=ClassOf(v);
    const char* const name=ClassLabel(c);
    WatchUnder(v,name,nullptr);
    if(!Cfg().enabled || !Cfg().undergroundRecover || v[kDead])return;
    if((At<std::uint8_t>(v,0x128)&1)!=0 || !PlayerRidesVehicle(v))return;
    const ULONGLONG ms=GameMs();
    if(vehicleRecoverProbeMs && ms>=vehicleRecoverProbeMs && ms-vehicleRecoverProbeMs<kUnderEveryMs)return;
    vehicleRecoverProbeMs=ms;
    const underground::Sample sample=SampleUnderground(v,false,ms);
    float lift=2.0f;
    float mid[3]{},half[3]{};
    if(gravity::VehicleBox(v,mid,half,nullptr) && std::isfinite(half[1]) && half[1]>0.5f && half[1]<20.0f)
        lift=half[1]+0.5f;
    const underground::Decision d=underground::Step(vehicleRecover,sample,lift);
    if(d.action==underground::Action::none)return;
    const float by[3]={d.target[0]-sample.pos[0],d.target[1]-sample.pos[1],d.target[2]-sample.pos[2]};
    const char* why=nullptr;
    const char* const mode=d.action==underground::Action::toSurface ? "surface" : "safePos";
    if(gravity::RecoverVehicle(v,by,&why))
        Log("UNDERGROUND RECOVER %s %p (%s) (%.1f,%.1f,%.1f) -> (%.1f,%.1f,%.1f)",name,v,mode,
            sample.pos[0],sample.pos[1],sample.pos[2],d.target[0],d.target[1],d.target[2]);
    else
        Log("UNDERGROUND RECOVER %s %p failed: %s",name,v,why ? why : "unknown");
}

// The live objects of a team as the mission scripts count them: the game's own GetTeamObjectCount (0x1B5260 ->
// 0x5E13E0(TeamManager, team, true), `mov r8b,1`; under the manager's lock). Not counted: the dead not yet deleted
// (+0x2E8) and the objects flagged +0x380 & 0x2000 (docs/re/swarm-team-re.md Q3). -1 off a mission or faulted.
constexpr unsigned kTeamObjectCount=0x5E13E0,kPerfTeamManager=0x20B2978;
int TeamObjects(std::int32_t team) noexcept {
    __try {
        void* const manager=At<void*>(image,kPerfTeamManager);
        if(!manager)return -1;
        return reinterpret_cast<int(__fastcall*)(void*,std::int32_t,bool)>(image+kTeamObjectCount)(manager,team,true);
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}

// The frame time, every kPerfMs (debug; the user, 2026-10-05: "it plays choppy"): the frames' mean and worst, and
// how many took over kPerfSlowMs: whether the game is slow all along or stalls now and then.
// This hook runs once a simulation STEP (the player soldier's pre-update, guarded by GameFrame), and a frame steps the
// scene 0..3 times (System::update 0x1199713 loop, n clamped at 0x11A2F76): the frames themselves are timed on the main
// loop by perf_probe.cpp. Here: the steps, how far apart (a frame's draw and wait fall between its last step and the
// next frame's first), and what each step asked of memory.
constexpr ULONGLONG kPerfMs=5000;
constexpr double kPerfSlowMs=33.4;
constexpr double kPerfLateMs=20.0;   // over one 1/60 s tick and its jitter: a frame that took two (frame_pacing.cpp)
struct Perf { LARGE_INTEGER last; double worst,sum; unsigned steps; ULONGLONG at; } perf{};
void PerfTick() noexcept {
    LARGE_INTEGER now,hz;QueryPerformanceCounter(&now);QueryPerformanceFrequency(&hz);
    if(perf.last.QuadPart) {
        const double ms=1000.0*static_cast<double>(now.QuadPart-perf.last.QuadPart)/static_cast<double>(hz.QuadPart);
        if(ms<1000.0){perf.sum+=ms;++perf.steps;if(ms>perf.worst)perf.worst=ms;}
    }
    perf.last=now;
    const ULONGLONG t=GetTickCount64();
    perfcensus::Tick();   // its own sample clock: a sample a kSampleMs, folded into the period's census
    if(t-perf.at<kPerfMs)return;
    const perfprobe::Frames fr=perfprobe::TakeFrames();
    if(Cfg().debug && fr.frames)Log("PERF %u frames, %u steps: mean %.1f ms (%.0f fps), worst %.1f ms, %u over %.0f ms, %u over "
        "%.0f ms; a step every %.1f ms (%.0f steps/s), worst %.1f ms",fr.frames,fr.steps,fr.sum/fr.frames,1000.0*fr.frames/fr.sum,
        fr.worst,fr.over20,kPerfLateMs,fr.over33,kPerfSlowMs,perf.steps ? perf.sum/perf.steps : 0.0,
        perf.sum>0.0 ? 1000.0*perf.steps/perf.sum : 0.0,perf.worst);
    else if(Cfg().debug && perf.steps)Log("PERF %u steps (no frame hook): a step every %.1f ms (%.0f steps/s), worst %.1f ms",
        perf.steps,perf.sum/perf.steps,1000.0*perf.steps/perf.sum,perf.worst);
    // what the steps carried (the stress runs: how many there really were, not how many the mission asked for)
    if(Cfg().debug && perf.steps)Log("PERF OBJECTS enemies %d, player team %d, friends %d",TeamObjects(1),TeamObjects(0),
        TeamObjects(2));
    perfcensus::Report();   // the period's census by kind (PERF CENSUS lines), then zeroed
    // the game thread's memory asks over the same 5 s (edf::Readable): how many, how many the page cache answered, and
    // the system calls left with their time
    const edf::ReadableStats r=edf::TakeReadableStats();   // taken every period: a line covers its own 5 s only
    if(Cfg().debug && perf.steps) {
        const double f=static_cast<double>(perf.steps),tick=1000.0/static_cast<double>(hz.QuadPart);
        Log("PERF MEM a step: %.0f asks, %.0f page hits, %.1f working-set calls (%.1f pages, %.3f ms), %.1f VirtualQuery (%.3f ms)",
            static_cast<double>(r.asks)/f,static_cast<double>(r.pageHits)/f,static_cast<double>(r.wsCalls)/f,
            static_cast<double>(r.wsPages)/f,static_cast<double>(r.wsTicks)*tick/f,static_cast<double>(r.vqCalls)/f,
            static_cast<double>(r.vqTicks)*tick/f);
    }
    modules::ReportWork(fr.frames,fr.steps,1000.0/static_cast<double>(hz.QuadPart));
    perfprobe::Report(fr.frames);
    NpcParallelReport(Cfg().debug ? perf.steps : 0);   // the soldiers' Think split and parallel Decide (PerfProbe>=1)
    perf.at=t;perf.worst=perf.sum=0.0;perf.steps=0;
}

void SharedFrameTick() noexcept {
    sceneStepOwner=true;
    if(tickFrame==GameFrame())return;
    tickFrame=GameFrame();
    UseTextLanguage();   // the words follow the language setting / the game's options (docs/notes/i18n.md)
    const auto report=Cfg().perfCombat && perfprobe::work::gameThread ? perfprobe::work::Now() : 0;
    PerfTick();
    const auto watch=report ? perfprobe::work::Now() : 0;
    nanwatch::Tick();   // Debug=1: the first non-finite place / speed of a team object (nan_watch.h)
    const auto tick=watch ? perfprobe::work::Now() : 0;
    const auto& cfg=Cfg();
    const bool timed=cfg.debug && cfg.perfProbe;
    const LONGLONG start=timed ? perfprobe::work::Now() : 0;
    KeyConfigTick();   // the keys follow the game's key config (keyconfig.cpp): seeded once, republished when changed
    if(timed)perfprobe::work::keyConfig.Add(perfprobe::work::Now()-start);
    modules::RunTicks();   // the modules' ticks (modules.cpp kTicks), each under its module's guard
    if(report) {
        auto& d=perfprobe::work::detail;
        d.report+=watch-report;
        d.watch+=tick-watch;
        d.modules+=perfprobe::work::Now()-tick;
    }
}

// The vehicle's input: the modules' vehicle steps (modules.cpp kVehicleSteps) at this hook's seams, each under its
// module's guard; with the plugin off (ini Enabled=0) only those that give back what they changed.
template<int I> void __fastcall InputHook(void* vehicle,std::uintptr_t hasInput,void* a3,void* a4) {
    using modules::VehiclePhase;
    const bool slowTimed=Cfg().debug;
    LARGE_INTEGER t0{},t1{},t2{};
    if(slowTimed)QueryPerformanceCounter(&t0);
    auto v=static_cast<unsigned char*>(vehicle);
    VehicleLookInput observation(v);
    modules::RunVehicle(VehiclePhase::kBeforeGears,v,I,Cfg().enabled);
    // The player driver's War Thunder gears on the keyboard (drivegear.cpp): the stock input reads the gear's stick, the
    // seat gets the keys' own back at the end of this traversal.
    if(Cfg().enabled && Cfg().testDriveCycle)TestDriveInput(v);   // tests only, before the gears
    DriveGearInput gears(v);
    modules::RunVehicle(VehiclePhase::kBeforeStockInput,v,I,Cfg().enabled);
    closecombat::WalkerInput melee(v);
    nextInput[I](vehicle,hasInput,a3,a4);
    melee.Restore(v);
    if(slowTimed)QueryPerformanceCounter(&t1);
    SeeFrame(v);               // the frame is a clock: it steps with the plugin off too (body506's steps test it)
    {   // Once per game frame (before Enabled test so Enabled=0 can still turn back on the next frame).
        static ULONGLONG reloadFrame=~0ull;
        const ULONGLONG gf=GameFrame();
        if(reloadFrame!=gf){reloadFrame=gf;ReloadConfigIfChanged();}
    }
    modules::RunVehicle(VehiclePhase::kAfterStockInput,v,I,Cfg().enabled);
    modules::SoundNow(GameMs());   // one "now" for the step and its recording (vehsound.cpp stepMs)
    modules::RunVehicle(VehiclePhase::kSound,v,I,Cfg().enabled);
    TraceEnd();
    modules::RunVehicle(VehiclePhase::kAfterSound,v,I,Cfg().enabled);
    if(!Cfg().enabled){modules::RunVehicle(VehiclePhase::kFrame,v,I,false);return;}
    FrameTick();
    modules::RunVehicle(VehiclePhase::kFrame,v,I,true);
    closecombat::WalkerFrame(v);
    if(slowTimed) {
        QueryPerformanceCounter(&t2);
        SlowLog(I,vehicle,t1.QuadPart-t0.QuadPart,t2.QuadPart-t1.QuadPart);
    }
}

template<int... I> struct Hooks { static constexpr InputFn table[]={&InputHook<I>...}; };
using AllHooks=Hooks<0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26>;
static_assert(sizeof(AllHooks::table)/sizeof(AllHooks::table[0])==kClassCount,"one hook per class");

// Chains every concrete class's input slot (see EnsureInputs).
void InstallInputs() noexcept {
    int hooked=0;
    for(int i=0;i<kClassCount;++i) {
        if(!kClasses[i].input || !originalFindSeat_[i])continue;   // abstract bases, classes we leave alone or could not hook
        auto slot=reinterpret_cast<void**>(image+kClasses[i].vtable)+kClasses[i].inputSlot;
        void* current=*slot;
        nextInput[i]=reinterpret_cast<InputFn>(current);
        if(current!=image+kClasses[i].input)Log("HOOK input %s: chaining onto %p (another plugin)",kClasses[i].name,current);
        hooked+=PatchVtableSlot(slot,current,reinterpret_cast<void*>(AllHooks::table[i]));
    }
    Log("HOOK inputs=%d",hooked);
}
}  // namespace
int TeamObjectCount(std::int32_t team) noexcept { return TeamObjects(team); }

bool CrewInstalled() noexcept { return nextInput[kFixedWingClass]!=nullptr; }

#if defined(EDF6VehicleCrew_EXPORTS) || defined(EDF6_TEST_AIRCRAFT_CLASS)
namespace aircraft {
void __fastcall FixedWingInput(void* v,std::uintptr_t hasInput,void* a3,void* a4) noexcept {
    if(!CrewInstalled()) {
        reinterpret_cast<InputFn>(image+kWingInput)(v,hasInput,a3,a4);
        return;
    }
    // The installed input hook also runs the cleanup passes on Enabled=0.
    // They return the native lines, magnification and sounds to this craft.
    if(!inputsHooked && Cfg().enabled)EnsureInputs();
    InputHook<kFixedWingClass>(v,hasInput,a3,a4);
}

unsigned char* __fastcall FixedWingSeat(void* v,void* human) noexcept {
    if(!CrewInstalled() || !Cfg().enabled)return reinterpret_cast<FindSeatFn>(image+kFindSeat)(v,human);
    return FindSeatHook(v,human);
}
}  // namespace aircraft
#endif

// Both the local Soldier pre-update and vehicle inputs use this one scene-clock boundary. In a mission with no
// vehicles, the local player still advances PVP, thermal cleanup, HUD publication and support; repeated actors do not.
void FrameTick() noexcept { SharedFrameTick(); }

// crew.cpp's own steps of the registry's passes (crew_frame.h).
namespace frame {
void CrewVehicle(unsigned char* v,int cls) noexcept { Crew(v,RuntimeClass(v,cls)); }
void AimLinesVehicle(unsigned char* v) noexcept { AimLines(v); }
void JetReapVehicle(unsigned char* v) noexcept { JetReap(v); }
void HeliReapVehicle(unsigned char* v) noexcept { HeliReap(v); }
void HeliVehicle(unsigned char* v) noexcept {
    // The player controller has already run. Publish only the wing's
    // position for separation, including remote pilots, never rotor input.
    if(aircraft::Dedicated(v)){NoteAirTraffic(v,false);return;}
    if(!IsHelicopter(v))return;
    if(!Cfg().perfProbe || !perfprobe::work::gameThread){HeliFrame(v);return;}
    static unsigned seed=16127;
    seed=seed*1664525u+1013904223u;
    const bool was=perfprobe::work::sampleAir;
    perfprobe::work::sampleAir=(seed>>29)==0;
    __try {HeliFrame(v);} __finally {perfprobe::work::sampleAir=was;}
}
void SubVehicle(unsigned char* v) noexcept { if(BodyOf(v)==PluginBody::sub){SubFrame(v);CarrierLaserFrame(v);} }
void GroundVehicle(unsigned char* v) noexcept { if(IsGroundRobo(v))GroundFrame(v); }
void UnderPlayerTick() noexcept { UnderPlayer(); }
void UnderVehicleStep(unsigned char* v) noexcept { UnderVehicle(v); }
void UnderReset() noexcept {
    for(auto& w:underWatch)w=UnderWatch{};
    underground::Reset(playerRecover);
    underground::Reset(vehicleRecover);
    playerRecoverProbeMs=vehicleRecoverProbeMs=0;
    playerRecoverFailMs=0;
}   // the last mission's objects: their addresses may be the new ones
void ExitGroundWatchTick() noexcept { ExitGroundTick(); }
}  // namespace frame

// Not at load: another plugin (EDF6AutoTurret hooks 403/404/603) may patch the same input slots after us, and
// ours must chain onto theirs. Once, from the first of the mission's start (mission.cpp), the on-foot prompt
// and the board button, whichever is hooked and comes first: no single hook's failure leaves the per-frame
// layer off.
void EnsureInputs() noexcept {
    if(InterlockedCompareExchange(&inputsHooked,1,0)!=0)return;
    InstallInputs();
    InstallNpcAi();   // the soldiers' Think, chained after any other plugin's the same way (npcai.cpp)
}

bool InstallCrew() noexcept {
    frameClockOk=gameframe::CounterAsExpected(image);
    if(!frameClockOk){Log("HOOK crew: native scene step counter changed: crew off");return false;}
    // Without the game's SetTeam the plugin does not change a team at all (SetObjectTeam): no crew.
    setTeamOk=Matches(kSetTeam,kSetTeamSig,sizeof(kSetTeamSig));
    if(!setTeamOk){Log("HOOK crew: SetTeam not as expected: crew off");return false;}
    unsigned crewTables[kClassCount]{};
    for(int i=0;i<kClassCount;++i)crewTables[i]=kClasses[i].vtable;
    if(!InstallMissionCrewHooks(crewTables,kClassCount)) {
        Log("HOOK mission crew: could not replace all stock RideAi slots");return false;
    }
    // A class whose slot 49 is not its own stock FindSeat (another plugin's) is left alone, seats and input
    // both. The prompt visitor not stock costs only the prompt's part (on-foot prompt for an NPC's seat, the
    // on-foot player fix, the reaps with the player on foot); the board button still bumps.
    int seats=0;
    for(int i=0;i<kClassCount;++i) {
        const auto& c=kClasses[i];
        void* stock=image+c.findSeat;
        auto slot=reinterpret_cast<void**>(image+c.vtable)+kSlotFindSeat;
        if(*slot!=stock){Log("HOOK crew: %s slot 49 not stock, class skipped",c.name);continue;}
        if(!PatchVtableSlot(slot,stock,reinterpret_cast<void*>(&FindSeatHook)))continue;
        originalFindSeat_[i]=reinterpret_cast<FindSeatFn>(stock);
        ++seats;
    }
    if(!seats)return false;   // no class hooked: no input to chain either (InstallInputs takes the hooked ones)
    void** const promptSlot=reinterpret_cast<void**>(image+kPromptFunctorVtable)+1;
    bool prompt=false;
    if(*promptSlot!=image+kPromptVisit)Log("HOOK crew: prompt visitor not stock: no prompt for an NPC's seat (the board button still bumps)");
    else {
        originalPrompt=reinterpret_cast<PromptFn>(image+kPromptVisit);
        prompt=PatchVtableSlot(promptSlot,image+kPromptVisit,reinterpret_cast<void*>(&PromptHook));
        if(!prompt){originalPrompt=nullptr;Log("HOOK crew: prompt patch failed: no prompt for an NPC's seat");}
    }
    nextInput[kFixedWingClass]=reinterpret_cast<InputFn>(image+kWingInput);
    Log("HOOK crew findSeat=%d/%d prompt=%d (inputs at the mission's start or the first prompt / board)",seats,kClassCount,prompt);
    return true;
}

int HiddenAimGuns(const unsigned char* seat,const unsigned char** out,int most) noexcept {
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    const auto n=At<std::uint64_t>(seat,kSeatWeaponCount);
    if(n>8 || !Readable(holders,n*8))return 0;
    int found=0;
    for(std::uint64_t w=0;w<n && found<most;++w) {
        const unsigned char* line=AimLineOf(holders,w);
        if(line && At<std::int32_t>(line,kAimLineSegments)==0)out[found++]=At<const unsigned char*>(holders[w],kHolderWeapon);
    }
    return found;
}

bool KnownVehicleVtable(const void* vtable) noexcept { return ClassOfVtable(vtable)>=0; }
bool KnownVehicle(const void* object) noexcept {
    // Both the new table and pre-split 506s are vehicles. A yes/no query
    // (e.g. a team visitor) does not need to fetch the model's body mark.
    return Readable(object,8) && KnownVehicleVtable(At<const void*>(object,0));
}

bool EntranceHudReady() noexcept { return originalPrompt && HudReady(); }

bool PlayerBoardingEntrance(BoardingEntrance* out) noexcept {
    if(!out || !Cfg().enabled)return false;
    __try {
        const auto* human=PlayerHuman();
        if(!human || human[kDead])return false;
        const auto* riding=At<const unsigned char*>(human,kHumanVehicleCtrl);
        if(riding && At<std::int32_t>(riding,8)>0)return false;
        const auto mask=At<std::uint32_t>(human,0x31C);
        const auto* pos=reinterpret_cast<const float*>(human+kPosition);
        if(accessmotion::For(human)){*out={};out->entering=true;return true;}
        out->entering=false;
        if(nearby.owner==human && nearby.mark.of &&
           stepfresh::Fresh(nearby.stamp,stepfresh::Now(),stepfresh::kEveryStep)){
            *out=nearby.mark;
            if(Cfg().debug){
                static std::uint64_t previous=0;
                const auto key=out->of*4u+(out->inReach ? 1u : 0u)+(out->full ? 2u : 0u);
                if(previous!=key){
                    Log("BOARDING entrance seat=%u reach=%.2f distance=%.2f ready=%d full=%d",out->seat,
                        out->reach,out->distance,out->inReach,out->full);
                    previous=key;
                }
            }
            return true;
        }
        if(!(Cfg().playerJet || Cfg().dreadnought))return false;
        // m: a seat's entrance marked within this of the player; the 500 m Dreadnought's door (by its right side's
        // middle, on the ground) within kShipEntrance: its other entrance, the bridge, is reached from that door (the
        // user, 2026-10-25: 「缺少蓝色的入口提示」: it is no IsJet, so its door had never been marked)
        constexpr float kEntrance=120.0f,kShipEntrance=400.0f;
        float best=kShipEntrance*kShipEntrance;
        bool found=false;
        const ULONGLONG now=GameMs();
        for(auto* page=&firstStates;page;page=page->next.load(std::memory_order_acquire))
        for(const auto& st:page->rows) {
            if(!st.ref || now-st.seen>300)continue;
            auto* v=static_cast<unsigned char*>(const_cast<void*>(st.ref.obj));
            if(!Readable(v,kSeatCount+8) || !st.ref.Is(v))continue;
            const bool ship=Cfg().dreadnought && IsDreadnought(v);
            if(!ship && !(Cfg().playerJet && IsJet(v) && PlayerJetBoardable(v)))continue;
            const float most=ship ? kShipEntrance : kEntrance;
            for(unsigned i=0;i<SeatCount(v);++i) {
                const auto* seat=SeatAt(v,i);
                const Rider rider=SeatRider(seat);
                if(rider!=Rider::none && !(rider==Rider::dummy && Cfg().bump))continue;
                if(!(mask & At<std::uint32_t>(seat,0x30) & At<std::uint32_t>(seat,0x34)))continue;
                float point[3],reach=0.0f;
                if(!SeatPoint(v,i,point,&reach) || !std::isfinite(reach) || reach<=0.0f)continue;
                const float dx=point[0]-pos[0],dy=point[1]-pos[1],dz=point[2]-pos[2];
                const float d=dx*dx+dy*dy+dz*dz;
                if(!std::isfinite(d) || d>=best || d>=most*most)continue;
                best=d;found=true;
                std::memcpy(out->at,point,12);out->reach=reach;out->distance=std::sqrt(d);out->inReach=d<=reach*reach;
                out->seat=i;out->gun=i && At<std::uint64_t>(seat,kSeatWeaponCount)>0;out->full=false;
                out->hail=out->coming=false;out->of=reinterpret_cast<std::uintptr_t>(v)*8u+i;
            }
        }
        if(found)return true;
        // None to board near them: the one up in the air the hail key calls down (the user, 2026-10-07: "the carrier has
        // no boarding point": an NPC carrier holds 150 m up, boardable only once called down, and nothing said so).
        float at[3],distance=0.0f;bool coming=false;
        if(!Cfg().playerJet || !PlayerJetHailHint(pos,at,&distance,&coming))return false;
        std::memcpy(out->at,at,12);out->reach=0.0f;out->distance=distance;out->inReach=false;out->hail=true;out->coming=coming;
        out->of=1;   // the one carrier the hail calls (a seat's are vehicle x 8 + seat: never 1)
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

const char* VehicleClassName(const void* vehicle) noexcept {
    return ClassLabel(ClassOf(vehicle));
}


// The scene's end (mission.cpp ReleaseGroupHook: the scene's resource group released): no traversal runs from here to the
// next mission's, so the step count would stand still and keep every last-step stamp fresh in the menus. The scene's
// handoffs are stale from here on, and the magnified sight lets the window's wheel go (map.cpp WheelProc).
void SceneOver() noexcept {
    ClearBoardingMotion();nearby={};
    stepfresh::NewMission(traversals.steps);
    TakeScopeWheel(false);
}

// A new mission (mission.cpp MissionStart): the last mission's vehicles are gone, their lines with them.
void ResetCrew() noexcept {
    ClearBoardingMotion();nearby={};
    closecombat::ResetWalkers();
    frameClock.Reset();tickFrame=0;++missionCount;
    stepfresh::NewMission(traversals.steps);   // nothing handed over in the last mission is fresh (step_fresh.h)
    ResetMissionCrew();
    exitWatch=ExitWatch{};
    for(auto* page=&firstStates;page;page=page->storage.get()) {
        for(auto& s:page->rows)s=State{};
        page->slots.Clear();
    }
    fullLoggedAt=0;
    for(auto& p:doorLogged)p=nullptr;
    testBoarded=false;testBoardSeen=0;testBoardTries=0;
}
int VehicleClassOf(const void* object) noexcept { return ClassOf(object); }
unsigned StockPadReads(const void* vehicle,unsigned seat) noexcept {
    const int c=ClassOf(vehicle);
    if(c<0 || c>=kClassCount || kClasses[c].input!=seatsw::kCarInputFn)return 0;
    constexpr std::size_t kHorn=0x29B0;   // the Car's horn flag (setup 0x659F72 from its SGO; read at 0x65A5FC)
    return seatsw::CarPadReads(seat,Readable(vehicle,kHorn+1) && At<unsigned char>(vehicle,kHorn)!=0);
}
}  // namespace crew
