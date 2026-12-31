// The jets' stores (src/stores.cpp, docs/re/stores-re.md): the missiles and bombs a jet carries besides its guns, each in
// a holder of its own (pylib/vcobjects.py JETS: guns L / R, the stores, the fuel tank). The plugin tells them apart by
// their weapon's SGO, picks and fires them itself (the 506 fires only holders 0-2 from its two fire bytes), and
// weighs them: a jet with stores aboard is heavier and draggier, and the pylons they hang on stay when they are gone
// (test hub #39; store_burden.h).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cwchar>

namespace crew {
// Preserve native store role ids 0..3; special actions have their own semantics,
// rather than borrowing bomb merely to get an aiming-point cross.
// coax: a tank's / an IFV's coaxial machine gun, fired by its own (secondary) trigger, never one of the switch's choices
// (payload.cpp).
enum class StoreRole { air, ground, bomb, rocket, gun, drone, charge, coax };
// The round a gun store's sight names when its numbers alone would name it wrong (tools/gen_stores.py SHELLS): `native`
// the sight's own reading (reticle.h ShellOf), `heat` a shaped charge (it bursts, but is no HE), `canister` a cloud of
// balls (vhud.cpp Arm).
enum class StoreShell : std::uint8_t { native, heat, canister };
// The vehicles' own fire keys (StoreSpec::fireKey; pylib/vcobjects.py FIRE_KEYS): the second trigger, then the extra keys.
// kSeatTriggerKey: a gunner seat's own weapon (StoreSpec::seat), fired by that seat's primary trigger (payload.cpp ControlOf).
constexpr unsigned char kSeatTriggerKey=1,kSecondTriggerKey=2,kFireLastKey=6;
constexpr unsigned char kMostGunnerSeat=7;   // pylib/vcobjects.py MOST_GUNNER_SEAT
// A store's own turret (pylib/vcobjects.py Turret; seat_turret.cpp poses it): its model's yaw bone (it turns about its
// upright) and pitch bone (its guns lift about their across), its guns' elevations, its traverse either side of ahead
// (pi: all round), rad; its rates, rad/s. `yaw` nullptr: none (the store fires along its holder's bone).
struct StoreTurret {
    const wchar_t* yaw=nullptr;
    const wchar_t* pitch=nullptr;
    float low=0.0f,high=0.0f,arc=0.0f,yawRate=0.0f,pitchRate=0.0f;
};
struct StoreSpec {
    const wchar_t* prefix;   // its weapon files' names: prefix + rounds + ".SGO" (vcobjects.store_file)
    const char* name;        // shown in the cockpit
    StoreRole role;
    float mass;              // kg a round
    float drag;              // a round's share of the clean jet's parasitic drag
    unsigned group=0;        // nonzero: one selectable loadout spanning its native barrel holders
    unsigned barrel=0;       // original native holder index for that linked barrel
    bool nativeControl=false; // a native trigger source, independently selectable (alternate ammunition)
    StoreShell shell=StoreShell::native;
    // Its own fire key (pylib/vcobjects.py Store.key, docs/notes/multi-weapon-keys.md): 0 none (the primary's cycle, or native);
    // kSecondTriggerKey the seat's otherwise unread second trigger (the BMPT's missiles: their own switch, T / the d-pad
    // right, payload.cpp Switch, cycles the weapons on it, never R / LB); 3..kFireLastKey VehicleFire<n>Key, one weapon
    // a key. Each fires at once with the primary and the other keys.
    unsigned char fireKey=0;
    bool autoTurret=false;   // a gunner seat's own turret (seat >= 1) that lays and fires itself with nobody in it and the
                             // vehicle's auto turrets on (VehicleAutoTurretKey; payload.cpp ControlOf, UnmannedTurretsFire)
    // The gunner seat that mans it (pylib/vcobjects.py Store.seat): 0 the seat its key is on; n >= 1 seat n's own weapon
    // (its holder on that seat), fired by that seat's primary trigger (kSeatTriggerKey) and aimed by its rider, an auto
    // turret by itself with nobody in it.
    unsigned char seat=0;
    StoreTurret turret{};
    // What it hangs on (pylib/vcobjects.py Store.pylon_mass / pylon_drag / per_pylon): ceil(rounds / perPylon) pylons for a
    // holder of `rounds`, each pylonMass kg and pylonDrag of the clean jet's drag, loaded or spent; perPylon 0: none. Last, so the
    // hand-written specs (playerjet_board.inc kSpecials, the tests) keep their fields' meaning.
    float pylonMass=0.0f;
    float pylonDrag=0.0f;
    unsigned perPylon=0;
};
constexpr unsigned kSalvoLockLimit=256;
inline bool IsSalvoStore(const StoreSpec* spec) noexcept {
    return spec && std::wcscmp(spec->prefix,L"EDF6VC_SALVO_")==0;
}
// A jet kind's mass without stores (kg) and the durability its SGO gives it (the HP before the game's tier scales it).
struct JetMass { float mark,mass,durability; };
// A barrel that fires in turn with the other of its pair (pylib/vcobjects.py GroundVehicle.alternate, twin_barrels;
// src/twin_cadence.h): its weapon file (exact, any case) and its pair (from 1: one per belt of a twin gun).
struct TwinBarrel { const wchar_t* file; unsigned pair; };

// One holder of seat 0 that holds a store, as its weapon is now.
struct Store {
    unsigned char* weapon;
    const StoreSpec* spec;
    std::int32_t ammo;
    std::int32_t locked;     // targets in its lock list (homing ones)
    float lockRange;         // m (homing ones; its SGO's LockonRange)
    std::int32_t rounds=0;   // what its holder was loaded with (its file's EDF6VC_<KIND>_<rounds>.SGO): its pylons' count
};
constexpr int kMostStores=7;   // the gunship: its four pylons and its shells, cannon and gatling (playerjet_board.inc SpecialRoom)
constexpr int kStoreHolderLimit=16;   // native seat holder bound, including guns and fuel

// The stores aboard `vehicle` (seat 0's holders, in their order: the cockpit's cycle). Their count.
int ReadStores(unsigned char* vehicle,Store* out,int most) noexcept;
// The caller has already checked this holder's weapon through kWeaponLocked+8.
bool ReadCheckedStore(unsigned char* w,Store& out) noexcept;
// Same checks as ReadCheckedStore, in holder order, for count already checked weapons.
// out has room for count entries. No resource pointers are kept after the call.
int ReadFlightStores(unsigned char* const* weapons,int count,Store* out) noexcept;
// Fires the store's weapon this frame (its trigger latch, weapon +0x139; held, again each frame).
void TriggerStore(const Store& s) noexcept;
// Where a round of `s` let go now first meets the map, as the game flies it (rounds.cpp RoundLands: from the store's
// muzzle, its eject along it, the shooter's share of velocity, the world's gravity x its AmmoGravityFactor), at most
// `reach` m on, and the seconds it falls there (`sec`): false with no weapon, its round unread, or none landing within `reach`.
// With an optional moving target, false also means the path cannot
// reach that target. Only read the hit and time on a true return.
namespace rounds {struct AimWindow;}
bool StoreLands(const Store& s,float reach,float* at,float* sec,const rounds::AimWindow* aim=nullptr) noexcept;
// What `count` stores add to the jet of mark `mark`: its mass over its clean mass (>= 1) and its parasitic drag's
// share over clean (>= 0), their rounds left and the pylons they were loaded on (store_burden.h). A mark without a mass:
// none.
struct Burden { float mass,drag; };
Burden BurdenOf(float mark,const Store* stores,int count,float crewKg=0.0f) noexcept;
// The same over a clean mass of `cleanKg` (a stock helicopter's, heli.cpp HeliType::mass).
Burden BurdenOver(float cleanKg,const Store* stores,int count,float crewKg=0.0f) noexcept;
// What this vehicle's living seated soldiers weigh with their weapons, kg (soldier_mass.h SoldierKg).
float SeatedCrewMass(const unsigned char* vehicle) noexcept;
// The kind of mark `mark` (pylib/vcobjects.py JET_MASSES: every jet's), or nullptr.
const JetMass* JetMassOf(float mark) noexcept;
// The `i`th of the NPC jets' weapon SGOs (stores.inc kJetWeapons): its jet's mark and its path (app:/weapon/...); nullptr
// past the last.
struct JetWeaponRow { float mark; const wchar_t* sgo; };
const JetWeaponRow* JetWeapon(int i) noexcept;
// Whether weapon `w` is one of the stores' (its SGO one of kStores'): the cockpit marks and sounds their locks itself.
bool IsStoreWeapon(const unsigned char* w) noexcept;
// The store weapon `w` is (its SGO one of kStores'), else nullptr.
const StoreSpec* StoreOf(const unsigned char* w) noexcept;
// The store whose weapon files are `prefix` + rounds + ".SGO" (exactly that prefix, any case), else nullptr.
const StoreSpec* StoreSpecOfPrefix(const wchar_t* prefix) noexcept;
// The twin-barrel pair weapon `w` fires in turn within (its SGO one of kTwinBarrels'), else 0.
unsigned TwinPairOf(const unsigned char* w) noexcept;
// The file name of weapon `w`'s SGO (after the last separator of its resource key, upper case), `length` characters;
// nullptr when it cannot be read. Not zero-terminated where the key goes on.
const wchar_t* WeaponFile(const unsigned char* w,std::size_t* length) noexcept;
// Same key and bounds, without writing to the game's shared page cache.
const wchar_t* DiagnosticWeaponFile(const unsigned char* w,std::size_t* length) noexcept;
// Whether weapon `w` is one the installer hung on a stock vehicle besides its own (its SGO file one of the plugin's,
// EDF6VC_*: the jets' stores, tools/make_stock_stores.py's copies): the stock vehicles' switch goes round them.
bool IsLoadoutWeapon(const unsigned char* w) noexcept;
// The 506's weapon build made one weapon a holder, the other stock classes' build their holders past their own (stores.cpp,
// docs/re/stock-payload-re.md §4): at load. The stores' locks: lockon.h.
bool InstallStores() noexcept;
}  // namespace crew
