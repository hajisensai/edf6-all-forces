// The explosion model's ground, fire and structure effects (blast_effects.cpp; docs/plans/plan-2026-12-16-explosion-model.md
// §5 the fireball, §6 the crater and the ejecta, §9 a building's parts; the physics blast_effects_logic.h). With the model
// in effect (blast_wave.h: ini ExplosionModel, online the host's word) a blast's crater is the model's (terrain_destruct.cpp
// digs it: none for an airburst, a bowl on contact, the largest at the best burial, a mound or nothing deeper; its lip; the
// ant tunnels round a buried one collapse), its ejecta fly on their arcs (gpufx puffs, the big blocks hitting what they land
// on through the stock area damage), a buried charge's air blast is the part of its yield the ground let out, a big one's
// buoyant thermal rises (its fireball, stem and cap, the inflow at the ground drawing light targets in), and a building's
// parts break by the overpressure and impulse at each (building_structure_runtime.cpp). Off: every one of those stock.
#pragma once
#include "blast_effects_logic.h"
#include <cstdint>

namespace crew {
// Once a frame on the game thread (TP::kAfterHudPublish, after the blast wave's): the blasts heard turned into their
// ejecta and thermals, the blocks landing, the thermals rising and drawing the air in.
void BlastEffectsTick() noexcept;
// A new mission: every block in flight and every thermal dropped.
void ResetBlastEffects() noexcept;

// Any thread: records charge kind and delay-fuse metadata for a blast before ProbeGround / Start runs.
void BlastEffectsSetMeta(const float centre[3],float radius,blastfx::Charge charge,bool isDelay,
                         double burialRatio,double buildingScale) noexcept;
// Any thread: 0x542860's head (terrain_destruct.cpp OnArea) hands every area hit here first. Kept when the model
// captures it as a blast (blast_wave.h BlastWaveArmed, not a direct hit nor a burning area's tick, not this module's own
// block hits).
void BlastEffectsArea(const unsigned char* gdi) noexcept;
// The same thread, the same call: whether the model decides this area hit's crater (terrain_destruct.cpp then digs the
// model's crater, BlastModelCrater, for it instead of the stock one).
bool BlastModelOwnsCrater(const unsigned char* gdi) noexcept;

// What the ground under a blast at `centre` of stock radius `stockRadius` makes of it (game thread; found once a blast
// and kept a few seconds): the crater, the point on the ground it is centred on, the air blast's part of the yield.
struct BlastGround {
    blastfx::Crater crater{};
    float ground[3]{};      // the crater's centre on the ground (a buried charge: the surface over it)
    float offset=0.0f;      // m: the charge over the ground (negative: buried)
    float airFraction=1.0f; // the part of the yield its air blast has
    bool known=false;       // the ground was probed (false: the map's rays not ready; no crater, the whole air blast)
};
bool BlastModelCrater(const float centre[3],float stockRadius,BlastGround* out) noexcept;
// blast_wave.cpp's propagation: a buried charge's air blast weakened to its part of the yield (game thread).
blast::PropagationSample BlastGroundCoupled(const float centre[3],float stockRadius,float range,blast::PropagationSample s) noexcept;
// building_structure_runtime.cpp's RootDecision: whether the model judges this area hit's parts (the model in effect,
// a blast it captures), and whether a part (its box in the building's frame, `range` m from the blast; DSTR Part.mass,
// its solid volume m^3) breaks under the reflected pressure and impulse there.
bool BlastModelJudgesParts(const unsigned char* gdi) noexcept;
bool BlastModelBreaksPart(const float centre[3],float stockRadius,float range,const float lo[3],const float hi[3],float mass) noexcept;
// The stock radius of the charge its air blast is left with against a building (a buried one's less), for the push on a
// part it breaks off (building_blast_push.h).
float BlastModelAirRadius(const float centre[3],float stockRadius) noexcept;
}  // namespace crew
