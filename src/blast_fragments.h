// The blast's fragments in the game (docs/plans/plan-2026-12-16-explosion-model.md §4; the physics blast_fragments_logic.h).
// blast_wave.cpp asks this module three things:
//  - at the capture (0x542FD4's enqueue, the game thread): what the exploding round was (ReadBurst): its body (the
//    casing, by its class), its velocity at the burst (the axis and the forward throw), the ammunition its weapon is set
//    to (SetWeaponAmmo; HE by default). Only a round's own burst has a case: an enemy's death, a script's, a map
//    object's or an energy round's blast has none (the blast alone).
//  - at the first tick that sees the wave (Sample): each target's armour (its family; a weak part as exposed) and the
//    pieces that reach it (in line of sight of the burst; Poisson-drawn by a seed of the burst and the target): their
//    damage, their count, when the first arrives. The wave core settles them as DamageParts::fragments, at their own
//    arrival when that is before the shock's, else with the shock; stopped pieces with no damage (they interrupt).
//  - the armour's factor on the blast's damage (blast_fragments_logic.h BlastFactor).
// Online: the damage goes through the stock damage call like every captured blast's (its refusal on the machines that
// do not settle the target: docs/re/explosion-re.md §4); the pieces push nothing. Every machine draws the same pieces for
// the same burst (the seed), only the settling machine's count.
#pragma once
#include "blast_effects_logic.h"
#include "blast_fragments_logic.h"
#include <cstdint>

namespace crew::blastfrag {

// What the round was at its burst. read: a round's burst was found (else: no case, no pieces).
struct Burst {
    bool read=false;
    Casing casing=Casing::none;
    AmmoKind kind=AmmoKind::he;
    Motion motion{};
    blastfx::Charge charge=blastfx::Charge::tnt;
    std::uint8_t warhead=0;     // ammo::Warhead
    std::uint8_t fuze=0;        // ammo::Fuze
    bool isShapedCharge=false;
    bool isDelay=false;
    const void* primaryTarget=nullptr;
    float primaryNormal[3]{0.0f,1.0f,0.0f};
    double penMm=0.0;
    double jetShare=0.0;
    double splashShare=1.0;
    double spallShare=0.0;
    double spallRadius=0.0;
    double spallCos=0.8;
    double weakMultiplier=1.0;
    double noPenFloor=0.15;
    double delayBurialRatio=0.7;
    double delaySeconds=0.0;
    double delayBuildingScale=1.6;
};
// The source GDI of the explosion whose target 0x542FD4 is enqueuing: `returnSlot` the enqueue hook's
// _AddressOfReturnAddress() (the stub jumps to the hook: its return is 0x542FD9, the caller's frame right above it,
// 0x542860 keeping its source GDI at rsp+0x50, 0x5428B2). Null: not called from there.
const unsigned char* SourceGdi(void* returnSlot) noexcept;
// The round behind a source GDI (round = GDI - 0x870, a BulletBase), `radius` the blast's. Not a round: read false.
Burst ReadBurst(const unsigned char* sourceGdi,float radius) noexcept;

// One target's share of a burst: its armour, its pieces (due: still to settle).
struct Hit {
    Armour armour=Armour::none;
    Strike strike{};
    bool due=false;
};
// Sampled once, at the first tick that sees the closed wave (game thread; the target held: objref::ExistsHeld). `body`,
// `point`, `range`: the target's nearest hit record (blast_wave.cpp Group); stockDamage: its GDI's damage (the scale).
// `sight`: the straight line from the burst as the propagation tested it (blast_propagation.h SampleAt: 1 clear, 0
// blocked; the same line, lifted and short of the target, as the pieces fly): no cast of its own. -1 (not tested): one
// cast here, at most a few a frame (past them: clear, the stock's way).
Hit Sample(const Burst& b,const float* centre,float radius,const void* target,std::uint32_t body,const float* point,
           float range,double stockDamage,int sight) noexcept;

// The weapon's ammunition (the user, 2026-12-16: the switching key and its UI come later; this is their entry): the
// rounds `weapon` (a Weapon* object) fires from now on burst as `kind`. Kept for the mission (ResetFragments). Game thread.
void SetWeaponAmmo(const void* weapon,AmmoKind kind) noexcept;
void ClearWeaponAmmo(const void* weapon) noexcept;
// The kind `weapon` is set to (false: none set: HE).
bool WeaponAmmo(const void* weapon,AmmoKind* out) noexcept;
// The shared RTTI armour classifier (used by blast_fragments, ammo_ballistics, and NPC ammo selection).
Armour ClassifyTarget(const void* target) noexcept;
// A new mission (blast_wave.cpp ResetBlastWave): every setting dropped (the weapons are new objects).
void ResetFragments() noexcept;

}  // namespace crew::blastfrag
