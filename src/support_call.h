#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include "sortie_plan.h"
namespace crew {
// Real support soldiers are the stock Ranger templates N601_COMMON_RANGER_<variant>[_LEADER] of Root.cpk: the same
// AssultSoldier class, model and CAS, each loading its own stock AI weapon (tests/support_soldier_native_audit.py).
// A soldier resource id is (weapon << 8) | role, role 1 = member, 2 = squad leader. The rifle (AF) keeps ids 1 / 2,
// so protocol v2 plans from an older host remain the same soldiers.
// After the five Rangers, the other stock AI templates of Root.cpk a player composes a transport's load from (the user,
// 2026-10-09: "支援栏是断剑那种，先点载具，然后选里面的人"): the Wing Divers N606_AIPALEWING_<LANCE|LR|MS|IZN|TB>[_LEADER]
// (class PaleWing, EDF6_wingDiver.cas) and the Fencers N607_AIHEAVYARMOR_<SC|SMC|SP|SSG>[_LEADER] (HeavyArmor,
// EDF6HeavyArmor.cas), each with its own stock AI weapon; Root.cpk has no Air Raider AI template (airRaider below). Every transport's
// passenger seat takes all four classes (the APC's mask 143, the truck's 15, the transports' 15). Only the Rangers are
// ini weapons (kSupportRangerWeaponCount, support_config.cpp); the others come only in a composed load, which a host
// plans only when every peer announced support_protocol.h kCapLoadout.
enum class SupportWeapon : std::uint8_t { rifle, flame, rocket, shotgun, sniper,
                                          wingLance, wingLaser, wingMonster, wingIzuna, wingThunderBow,
                                          fencerCannon, fencerMiddleCannon, fencerPileBanker, fencerShotgun,
                                          xmInfantry, zwVehicler, zwRuneBlade, airRaider, count };
inline constexpr int kSupportWeaponCount=static_cast<int>(SupportWeapon::count);
inline constexpr int kSupportRangerWeaponCount=5;
// The last kind: the X-Morph: Defense powered-suit infantry (EDF6VC_XM_SMALL_INFANTRY[_LEADER].SGO, written by the
// installer): an AssultSoldier, so a Ranger's class, on the plugin's own model.
// After it the two new classes' NPCs (docs/plan-2026-11-28-zero-worldline-gear.md stage 6): the Vehicler (ZwVehicler) and
// the Rune Blade (ZwRuneBlade), each on its own body EDF6VC_ZW_<CLASS>[_LEADER].SGO (tools/make_zw_classes.py): the stock
// N601 Ranger template with the class's factory and the class's weapon, so the soldier is that class's clone object
// (soldier_factory.h ZwType 4 / 5) and the plugin's per-class frame runs on it. Neither carries player weapons
// (support_net.h kArmsKinds stops before them): the body's own weapon is the class's (the Gyrojet pistol, the rune carbine).
constexpr bool SupportKindIsZw(SupportWeapon w) noexcept { return w==SupportWeapon::zwVehicler || w==SupportWeapon::zwRuneBlade; }
inline constexpr int kSupportArmedKindCount=static_cast<int>(SupportWeapon::zwVehicler);
// Last the Air Raider (docs/air-raider-npc-re.md): Root.cpk has no Air Raider AI template, so its body is the installer's
// own, EDF6VC_AIRRAIDER[_LEADER].SGO (tools/make_air_raider_npc.py): the stock player Air Raider P508_AIRRADER (class
// Engineer, its model and EDF6Engineer.cas) with the AI keys the N601 Ranger template has over the player Ranger, and a
// stock Air Raider weapon of its own (the Limpet Detector: proximity-fused, so no detonation the AI would have to press).
// It carries no player weapons either (after kSupportArmedKindCount) and has no looks.
constexpr bool SupportKindIsAirRaider(SupportWeapon w) noexcept { return w==SupportWeapon::airRaider; }
// A soldier kind's class: 0 Ranger, 1 Wing Diver, 2 Fencer, 3 the new classes, 4 Air Raider (the bar's composition panel
// rows).
constexpr int SupportSoldierClass(SupportWeapon w) noexcept {
    return SupportKindIsAirRaider(w) ? 4 : SupportKindIsZw(w) ? 3 : w==SupportWeapon::xmInfantry ? 0 :
           static_cast<int>(w)<kSupportRangerWeaponCount ? 0 : w<SupportWeapon::fencerCannon ? 1 : 2;
}
// Whether a kind can wear a colour or a backpack: those are generated from the kind's stock template in Root.cpk. The
// X-Morph infantry has no such template and its model no change-colour material, so it is always the plain body.
// The new classes' bodies are the installer's too (no generated variants): the plain body as well.
// So is the Air Raider's (its body the installer's, no stock template a variant could be generated from).
constexpr bool SupportKindHasLooks(SupportWeapon k) noexcept {
    return k!=SupportWeapon::xmInfantry && !SupportKindIsZw(k) && !SupportKindIsAirRaider(k);
}
// Whether a kind's bodies (member and leader) are installed here, so that it is offered at all: the room menu, its
// dialogs, the map's composition panel, a SupportPreset_ value and the host's plan / every peer's Validate all ask this
// one answer (CLAUDE.md: a missing resource is a broken install, the feature does not deploy; no stand-in). The stock
// kinds are Root.cpk templates, always there; the X-Morph infantry's bodies are files the installer writes from the
// model pack (pylib/xm_infantry.py). support_soldier.cpp NoteSupportKindsInstalled fills it once at plugin load, before
// the ini is first read, from its BodyInstalled (Mods/OBJECT); until then only the stock kinds. Offline tests set it.
namespace support_kind_detail {
constexpr std::uint32_t StockKinds() noexcept {
    std::uint32_t m=0;
    for(int k=0;k<kSupportWeaponCount;++k)
        if(SupportKindHasLooks(static_cast<SupportWeapon>(k)))m|=1u<<k;   // the stock templates' kinds
    return m;
}
inline std::atomic<std::uint32_t> installed{StockKinds()};
}  // namespace support_kind_detail
inline bool SupportKindInstalled(SupportWeapon k) noexcept {
    const int i=static_cast<int>(k);
    return i>=0 && i<kSupportWeaponCount && ((support_kind_detail::installed.load(std::memory_order_relaxed)>>i)&1u)!=0;
}
inline void SetSupportKindInstalled(SupportWeapon k,bool on) noexcept {
    const int i=static_cast<int>(k);
    if(i<0 || i>=kSupportWeaponCount)return;
    if(on)support_kind_detail::installed.fetch_or(1u<<i,std::memory_order_relaxed);
    else support_kind_detail::installed.fetch_and(~(1u<<i),std::memory_order_relaxed);
}
inline constexpr std::uint32_t kSupportRangerResource=1,kSupportLeaderResource=2,
    kSupportAircraftResource=0x10000,kSupportVehicleResource=0x20000;
constexpr std::uint32_t SupportSoldierResource(SupportWeapon weapon,bool leader) noexcept {
    return (static_cast<std::uint32_t>(weapon)<<8) | (leader ? kSupportLeaderResource : kSupportRangerResource);
}
constexpr bool IsSupportSoldierResource(std::uint32_t id) noexcept {
    return ((id&0xFFu)==kSupportRangerResource || (id&0xFFu)==kSupportLeaderResource) &&
           (id>>8)<static_cast<std::uint32_t>(kSupportWeaponCount);
}
constexpr bool IsSupportLeaderResource(std::uint32_t id) noexcept {
    return IsSupportSoldierResource(id) && (id&0xFFu)==kSupportLeaderResource;
}
constexpr SupportWeapon SupportSoldierWeapon(std::uint32_t id) noexcept {
    return IsSupportSoldierResource(id) ? static_cast<SupportWeapon>(id>>8) : SupportWeapon::rifle;
}
// An aircraft created in the air at the plan's matrix, its real crew created inside it and seated at once (2026-10-09,
// the user: "空中支援不是场外飞进来吗，不需要真起飞吧"). kSupportAircraftResource + catalog is the older plan of a host
// before this: the hull on a runway, its crew walking aboard (still applied as it was, for such a host).
inline constexpr std::uint32_t kSupportAirborneOffset=0x8000;
constexpr bool IsSupportAirborneAircraft(std::uint32_t id) noexcept {
    return id>=kSupportAircraftResource+kSupportAirborneOffset && id<kSupportVehicleResource;
}
constexpr bool IsSupportAircraft(std::uint32_t id) noexcept { return id>=kSupportAircraftResource && id<kSupportVehicleResource; }
static_assert(SupportSoldierResource(SupportWeapon::rifle,false)==kSupportRangerResource &&
              SupportSoldierResource(SupportWeapon::rifle,true)==kSupportLeaderResource,"protocol v2 rifle ids unchanged");
static_assert(SupportSoldierResource(SupportWeapon::sniper,true)<kSupportAircraftResource,"soldiers stay below hulls");
// The catalog of the map's support bar (since 2026-10-26 the only way a support is called: the user, 「所有插件支援改成m里面
// 消耗pt召唤」): the flown calls (tools/calls.py, airstrike.cpp kCalls), the infantry, the ground vehicles, the transports,
// the airdrops, the strikes (kStrikes), the sea rescue last. Online requests go through the host (support_net); a world
// whose only actual participant is this host is deployed here directly (no peer exists to replicate to).
// --- A composed load (the user, 2026-10-09: "支援栏是断剑那种，先点载具，然后选里面的人并且可以点多次，直到座位满") ---
// The soldiers a player puts aboard a call, in seat order: soldier i is the leader of its squad when i % 4 == 0 (the
// same rule as every infantry plan). On the wire (a request's `challenge`, support_protocol.cpp: unused by a request and
// ignored there by an older host) as 4 bits of count then 5 bits a soldier (5 since the new classes' kinds made 17; the
// room protocol's bump keeps older builds out, mod_room.h); 0 = no composition (the call's own load).
inline constexpr int kSupportLoadoutMost=12;
inline constexpr int kSupportLoadoutBits=5;
struct SupportLoadout { int count=0; SupportWeapon soldier[kSupportLoadoutMost]{}; };
static_assert(kSupportWeaponCount<=(1<<kSupportLoadoutBits) && kSupportLoadoutMost<=15 &&
              4+kSupportLoadoutBits*kSupportLoadoutMost<=64,"a soldier fits 5 bits, the count 4 bits, the load one word");
constexpr std::uint64_t PackSupportLoadout(const SupportLoadout& l) noexcept {
    if(l.count<=0 || l.count>kSupportLoadoutMost)return 0;
    std::uint64_t bits=static_cast<std::uint64_t>(l.count);
    for(int i=0;i<l.count;++i)
        bits|=static_cast<std::uint64_t>(static_cast<std::uint8_t>(l.soldier[i])&0x1Fu)<<(4+kSupportLoadoutBits*i);
    return bits;
}
// False (and *out empty) for 0 or anything malformed: a count past the most, a kind past the table, bits past the count.
constexpr bool UnpackSupportLoadout(std::uint64_t bits,SupportLoadout* out) noexcept {
    SupportLoadout l{};
    const int count=static_cast<int>(bits&0xFu);
    const int used=4+kSupportLoadoutBits*count;
    if(count<=0 || count>kSupportLoadoutMost || (used<64 && (bits>>used)!=0)){if(out)*out=l;return false;}
    l.count=count;
    for(int i=0;i<count;++i) {
        const auto kind=static_cast<int>((bits>>(4+kSupportLoadoutBits*i))&0x1Fu);
        if(kind>=kSupportWeaponCount){if(out)*out=SupportLoadout{};return false;}
        l.soldier[i]=static_cast<SupportWeapon>(kind);
    }
    if(out)*out=l;
    return true;
}
constexpr std::uint32_t SupportLoadoutResource(const SupportLoadout& l,int i) noexcept {
    return SupportSoldierResource(i>=0 && i<l.count ? l.soldier[i] : SupportWeapon::rifle,i%4==0);
}
// Every soldier of the load is of an installed kind (SupportKindInstalled).
inline bool SupportLoadoutInstalled(const SupportLoadout& l) noexcept {
    for(int i=0;i<l.count && i<kSupportLoadoutMost;++i)if(!SupportKindInstalled(l.soldier[i]))return false;
    return true;
}

int SupportCallCount() noexcept;
const wchar_t* SupportCallName(int index) noexcept;
// How many soldiers a player may put aboard the entry (the bar opens its composition panel), 0 for one called as it
// is: the infantry 12 (one plan, three squads), a transport helicopter / plane its 12 riders, a crewed APC / truck its
// passenger seats (the stock rows but the driver's: 4); a tank, an empty delivery, an air strike 0.
int SupportCallSeats(int index) noexcept;
// The load the entry brings uncomposed (the ini's weapons, support_config.h), the panel's start; false for none.
bool SupportCallPreset(int index,SupportLoadout* out) noexcept;
// SupportCallAt with a composed load (nullptr or empty: the call's own). A load past the entry's seats is refused.
bool SupportCallComposedAt(int index,const float* target,const SupportLoadout* load,wchar_t* note,std::size_t capacity,
                           const float* strikeHeading=nullptr,const sortie::RunSpec& run={}) noexcept;
// The catalog entry's stable configuration key (EDF6VehicleCrew.ini SupportDisabled / SupportAircraftCount_<key>).
const wchar_t* SupportCallKey(int index) noexcept;
// The map's call of entry `index` for its price (SupportCallPrice: refused with why when the pool holds less, taken once it
// is accepted, given back when it comes to nothing); the sea rescue entry is refused here and by SupportCallComposedAt
// (only the rescue's own trigger asks for it).
bool SupportCallAt(int index,const float* target,wchar_t* note,std::size_t capacity) noexcept;
// The same call for no pt: the autopilot's AirdropTest. `run`: its way in (sortie_plan.h RunSpec).
bool SupportCallUnpaidAt(int index,const float* target,wchar_t* note,std::size_t capacity,const sortie::RunSpec& run={}) noexcept;
// An entry's pt (tools/calls.py Call.pt for the calls and strikes, support_dispatch.cpp kGroundPt for the rest; the rescue
// 0) and its price now (times SupportPtScale: support_points.h).
std::uint32_t SupportCallPt(int index) noexcept;
std::int32_t SupportCallPrice(int index) noexcept;
// The strike an entry is (airstrike.cpp kStrikes index), -1 for none; whether it is a flown call (kCalls, not the
// submarine carrier).
int SupportCatalogStrike(int index) noexcept;
bool SupportCatalogAir(int index) noexcept;
// Whether an entry comes in by air (a flown call, a transport, an airdrop): the ones that take a way in (sortie_plan.h
// RunSpec's heading; the map's G turns it, mapcmd.cpp).
bool SupportCatalogFlown(int index) noexcept;
// The map's preview (support_warning.cpp): where a flown entry would come in for `target` as the planner sees it now
// from this machine's player (airstrike.cpp PreviewAirRoute: quiet). False: none found (or not a flown entry).
// `heading`: the way in the call would ask for (the map's turned entry; null: from this player toward the target).
bool SupportPreviewEntry(int index,const float* target,float* from,const float* heading=nullptr) noexcept;
// airstrike.cpp: the strikes (kStrikes): how many, a strike's ini key, its name on the bar, its pt, its barrage kind
// (barrage_plan.h Kind; -1: the ultimate), the heading one at `target` comes along (from the local player to it), and the
// local player's call of one (started here and told to the others; false with why in `note`).
int SupportStrikeCount() noexcept;
const wchar_t* SupportStrikeKey(int strike) noexcept;
const wchar_t* SupportStrikeName(int strike) noexcept;
std::uint32_t SupportStrikePt(int strike) noexcept;
int SupportStrikeBarrage(int strike) noexcept;
// The strikes that are no barrage (SupportStrikeBarrage -1): the ultimate (ultimate.cpp), the black hole (blackhole.cpp).
bool SupportStrikeUltimate(int strike) noexcept;
bool SupportStrikeBlackhole(int strike) noexcept;
void SupportStrikeHeading(const float* target,float* out) noexcept;
bool SupportStrikeAt(int strike,const float* target,wchar_t* note,std::size_t capacity,const float* strikeHeading=nullptr) noexcept;
// The entries the map's support bar offers and cycles (mapcmd.cpp): every one but the sea rescue, the catalog's last.
int SupportMenuCount() noexcept;
// Why the mission's rules (support_policy.h Allowed) keep entry `index` from coming now, nullptr when they let it: the
// bar shows such an entry dimmed and does not arm it, and a request of it is refused at once. Underground only soldiers
// (the user, 2026-10-14: 「只留步兵+钻地车」; the drill tank is the Air Raider's vehicle request). Not the rescue's.
const wchar_t* SupportCallForbidden(int index) noexcept;
// The sea rescue (2026-10-09, the user: 「给救援加一个支援目录项，走正规的呼叫支援流程」): the catalog's last entry,
// after the airdrops, so every older index keeps its meaning on the wire. heli.cpp's trigger (a local player on foot in
// the sea, a submarine carrier out) asks for it at the swimmer through the same request path as a map call: offline /
// a one-player world's host plans it here, any other online machine through the host (support_net). One 410 made on the carrier's deck or in the air at the edge, its real pilot and a door gunner made
// inside it and seated at once; its other door seat is left for the swimmer. Same return and note as SupportCallAt.
int SupportRescueCatalog() noexcept;
bool SupportRescueAt(const float* target,wchar_t* note,std::size_t capacity) noexcept;
// heli.cpp's half of the rescue (the dispatcher calls these, game thread):
//  - a rescue deployment was made on this machine with every crew seated (`target`: its plan's, the request's point,
//    identical on every machine). `flown`: this machine runs its flight (offline, the host), else it is a peer's copy.
//    `requester`: where it is flown, the player who asked (support_net.h SupportTransactionRequester; empty: unknown,
//    the heli leaves at once).
//  - this machine's rescue request ended without a heli (refused, timed out, cancelled, interrupted, not made): `why`.
struct ObjRef;
void RescueHeliDeployed(unsigned char* vehicle,const float* target,bool flown,const ObjRef& requester) noexcept;
void RescueRequestFailed(const wchar_t* why) noexcept;
//  - the ground helicopters stood on this mission and none stands on now (helipad.h; heli.cpp): takeoff points.
int RescueTakeoffPads(float (*out)[3],int most) noexcept;
void SupportDispatchTick() noexcept;
// Mission services progress from any actor update, independently of local input ownership.
void SupportActorFrame(const void* actor) noexcept;
void ResetSupportDispatch() noexcept;
void SupportCallStatus(wchar_t* out,std::size_t capacity) noexcept;
// What the map's support bar shows of the catalog (hud.cpp MapSupportBar): an entry's icon, and whether a call can be
// asked for now (one dispatcher serves every entry: a request still being planned, its cooldown after a delivery).
enum class SupportIcon : std::uint8_t { jet, heli, carrier, gunship, sub, squad, platoon, tank, apc, truck, barrage, satellite };
SupportIcon SupportCallIcon(int index) noexcept;
// Which of its kind's variants an entry is (the bar's chip icon): an aircraft guarding the mark or following the player,
// or its one attack pass (a sortie, 2026-11-27: the 「·出击」 chip on its airframe's row), a ground vehicle crewed or delivered empty; none for the ones with no variants (the infantry, the submarine carrier).
// The transports' (support_dispatch.cpp TransportCatalog): a squad or a platoon flown in (the row: a helicopter assault, a
// paratroop drop). The container airdrops' (AirdropCatalog): the vehicle the plane drops (the row: the plane).
enum class SupportVariant : std::uint8_t { none, guard, follow, sortie, crewed, empty, squad, platoon, tank, apc, truck };
SupportVariant SupportCallVariant(int index) noexcept;
// The bar's tabs (2026-10-26: every support on the bar, more rows than its column holds): everything flown (2026-11-27: the
// one 「出击」 tab: the aircraft that stay, guard / follow, the carriers, and the sorties, each flying the airframe the player
// configured, no separate air tab), the strikes (barrages, the ultimate), and the ones on the ground or carried there
// (infantry, vehicles, transports, airdrops). Each entry is in one.
enum class SupportTab : std::uint8_t { sortie, strike, ground, count };
inline constexpr int kSupportTabs=static_cast<int>(SupportTab::count);
SupportTab SupportCallTab(int index) noexcept;
// The catalog entry whose SupportVehicle_<key> pylons entry `index`'s aircraft fly (support_dispatch.cpp HullOf: its own
// where its key names a body), -1 none.
int SupportHullCatalog(int index) noexcept;
// m: the shortest line entry `index`'s ground run (SupportGroundRun) may be drawn (sortie_plan.h RunLeast: every ground
// store its jets fly let go down it, this machine's configured pylons where the room would fly them, else stock); 0 for
// an entry that flies none. The host plans the line that long at least (support_dispatch.cpp Plan).
float SupportRunLeast(int index) noexcept;
// m: half the band entry `index`'s ground run strafes across its line (flight_spread.h RunHalfWidth of the aircraft it
// brings as this machine plans it, SupportAircraftCount_<key>); 0 for an entry that flies none. The map's preview draws
// it (support_warning.cpp); the deployment's band is the plan's own aircraft's.
float SupportRunHalfWidth(int index) noexcept;
enum class SupportReady : std::uint8_t { ready, planning, cooldown, off };
struct SupportReadiness { SupportReady state; int seconds; };   // seconds: the cooldown left
SupportReadiness SupportCallReadiness() noexcept;
}
