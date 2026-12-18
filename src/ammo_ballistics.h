// Runtime ammunition & ballistics runtime (src/ammo_ballistics.cpp; pure half src/ammo_logic.h; online fuze sync
// src/ammo_net.h). Gated on ExplosionModelInEffect() so offline ini and online host sync share one authority.
#pragma once
#include "ammo_logic.h"
#include "blast_fragments.h"
#include <cstdint>

namespace crew {

bool InstallAmmoBallistics() noexcept;
void AmmoBallisticsTick() noexcept;
void ResetAmmoBallistics() noexcept;
bool AmmoBallisticsActive() noexcept;

// Called from damagestats.cpp SpawnHook right after a round is spawned (game thread).
void AmmoOnSpawn(unsigned char* round,const unsigned char* weapon) noexcept;
// Called from damagestats.cpp SettleHook right after 0x543920 (restores flags after a tandem HEAT precursor skip).
void AmmoAfterSettle(unsigned char* core) noexcept;

// Called from blastsound.cpp HitSeen BEFORE calling 0x230CA0.
enum class AmmoHitAction : std::uint8_t { proceed, skip };
AmmoHitAction AmmoBeforeHit(void* core,const float* vel,std::uint32_t bodyId,const float* point,const float* normal) noexcept;
// Sound override for the just-processed hit on `core`: -1 none, 0 ricochet/no-pen, 1 penetrated.
int AmmoHitSoundHint(const void* core) noexcept;

// Called from boarding.cpp HitDamageHook right before 0x541FF0 copies GDI into the direct-hit queue.
// Returns the damage multiplier to apply to GDI+0x50 (caller restores original damage after 0x541FF0).
float AmmoDirectDamageScale(const unsigned char* core,const void* target) noexcept;

// Called from dmgnum.cpp ShowNumber (game thread): true when `victim` just took a no-pen / ricochet hit this frame.
bool AmmoWasNoPenHit(const void* victim) noexcept;
// Records a no-pen hit on `victim` (used by blast_wave.cpp for HEAT jet / non-penetrating blasts).
void AmmoNoteNoPenHit(const void* victim) noexcept;

// Called from jet_hooks.cpp AddBodyHook: true when a tandem HEAT round skips its 1st already-consumed soft blocker.
bool AmmoHasTandemSkips() noexcept;
bool AmmoShouldSkipBody(const void* collector,std::uint32_t bodyId) noexcept;

// Called from blast_fragments.cpp ReadBurst: fills burst metadata from the firing round / weapon profile.
bool AmmoFillBurst(const unsigned char* sourceGdi,float radius,blastfrag::Burst* out) noexcept;
// Called from blast_effects.cpp when a blast is recorded: resolves its charge kind (TNT / thermobaric / incendiary).
blastfx::Charge AmmoChargeOfGdi(const unsigned char* sourceGdi,float radius,bool* isDelay,double* burialRatio,
                                double* buildingScale) noexcept;

// Queues a rear-cone spalling hit from a penetrating kinetic / HEAT-jet strike (settled on AmmoBallisticsTick).
void AmmoQueueSpall(const float point[3],const float dir[3],float damage,float radius,float cosHalf,
                    std::int32_t team,const void* attackerObj,const void* attackerCtrl,const void* excludeObj) noexcept;

// Fuze / ammo mode (AmmoFuzeKey): queried by payload.cpp / vhud.cpp / hud_vehicle.cpp.
ammo::Profile AmmoProfileOfWeapon(const unsigned char* weapon) noexcept;
ammo::Fuze AmmoWeaponFuze(const void* weapon) noexcept;
// True when `weapon` supports switching fuze / ammo mode on vehicle `vehicle` (nullptr = on foot).
// When true and `outTag` is non-null, writes the short tag (GND / AIR / PD / FRAG / VT / DLY).
bool AmmoWeaponFuzeTag(const void* weapon,bool isBlacker505,wchar_t* outTag,std::size_t cap) noexcept;
// Cycles `weapon`'s fuze mode (player press in payload.cpp or on foot) and broadcasts 'AMFZ' if on a vehicle.
bool AmmoCycleWeaponFuze(unsigned char* vehicle,unsigned seat,unsigned char* weapon) noexcept;
// Cycles a co-fired weapon group (e.g. KG6 L+R flak guns) to one shared fuze mode with a single HUD banner.
bool AmmoCycleWeaponGroupFuze(unsigned char* vehicle,unsigned seat,unsigned char* const* weapons,int count) noexcept;
// Called from payload.cpp PayloadFrame: refreshes 'AMFZ' sync for any modified weapon holder on `vehicle`.
void AmmoVehicleNetTick(unsigned char* vehicle,unsigned seat,bool localRider,unsigned char* const* weapons,int count) noexcept;
// Brief HUD toast (e.g. "FUZE: AIR") for 2 s after switching (returns true while active, draw-thread safe).
bool AmmoFuzeBanner(wchar_t* out,std::size_t cap) noexcept;

// Helper for payload.cpp NPC ammo selection: counts hostile units within `radius` m of `at` (capped at 16).
int AmmoCountNearbyEnemies(const float at[3],std::int32_t myTeam,float radius) noexcept;

}  // namespace crew
