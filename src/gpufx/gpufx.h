// GPU particle effects (src/gpufx): the game glue.
// Our own particles are simulated on the game thread (gpufx_sim.h Pool, the global budget) and drawn on the render thread
// at the world's end of each world view (thermal.cpp EndHook), soft against the scene depth, lit by sun + ambient
// (gpufx_gpu.h Renderer). Purely visual: every machine makes its own from its own events, no network message.
//
// The stock ParticleRender (smoke, dust, fire cards; vtable 0x17A8F70) draws through its slot 1 (0x302420). With ini
// GpuFxNative=1 a whitelisted emitter's draw is taken over: its render snapshot (the 0x40-byte entries SyncRender built)
// is copied into a batch with the stock texture and drawn by our renderer at that view's world end, the stock draw
// skipped. The stock simulation, culling and lifetime are untouched. Off by default until parity is shown.
//
// ini (Config): GpuFx (the module), GpuFxTest (test cards and a puff column 25 m ahead of the player at mission start),
// GpuFxNative (the stock cards' takeover), GpuFxProbe (render state, matrices, the light block, stock particle state
// to the log).
#pragma once
#include <cstdint>
struct ID3D11DeviceContext;

namespace crew::gpufx {

struct CollapseEvent;   // gpufx_layers.h: a caller of QueueCollapse includes that header
struct ModelPuffEvent;  // gpufx_blastmodel.h: a caller of QueueModelPuff includes that header
struct ShockRingEvent;   // gpufx_shockring.h: a caller of QueueShockRing includes that header

// Plugin setup, once: the stock particle draw slot (fingerprinted) and the flipbook's generation (a worker thread).
bool Install() noexcept;
// True only while the verified standalone draw remains our registered slot.
bool OwnsParticleDraw() noexcept;
// Game thread, once a frame (crew.cpp SharedFrameTick): the pool's step, the test emitter, the publish to the renderer.
void Tick() noexcept;
// Game thread. Rain reaching this listener, and nearby eave runoff (0..1).
void RainSoundAt(const float* pos,float& uncoveredRain,float& drips) noexcept;
// Revoke the mission tokens before the resource group is released.
void RevokeScene() noexcept;
// On the next preload, drop particles and the previous test anchor.
void Reset() noexcept;

// Whether Install hooked EffectGenUtil::Explosion 0x2E5ED0 (its prologue is a jump now: edf41classes' fingerprint).
bool ExplosionHooked() noexcept;
// The same for EffectGenUtil::Explosion_Big 0x2E7A30.
bool ExplosionBigHooked() noexcept;
// Game thread (what brings masonry down): one stage of a part's collapse (gpufx_layers.h CollapseEvent), queued
// on its own bounded queue and spawned with the shot and blast layers; dropped when the queue is full or GpuFx is off.
// The per-building rate limit is the caller's.
void QueueCollapse(const CollapseEvent& e) noexcept;
// Any thread (blast_effects.cpp): the explosion model's puffs (gpufx_blastmodel.h), queued (bounded; dropped when full or
// GpuFx's layers are off) and spawned with the layers. Visual only, this machine's.
void QueueModelPuff(const ModelPuffEvent& e) noexcept;
// Non-explosive solid rounds only, from the shared HitSeen recorder. Copy vectors
// before taking any lock. Only the game thread looks up the map's surface.
bool StrikeLayersEnabled() noexcept;
void QueueStrike(const float* point,const float* normal,const float* velocity,bool armour,bool heavy,bool ricochet=false) noexcept;
struct ShotEvent {
    float pos[3];        // the muzzle
    float dir[3];        // the bore (unit)
    float blast=0.0f;    // the weapon's AmmoExplosion, m
    float ground=0.0f;   // the queried dust surface. NaN when no dry surface was found
    bool vehicle=false;  // a vehicle's gun (else a hand-held launcher)
    bool launch=false;   // a missile's or a rocket's launch (ShotPower)
    bool rapid=false;    // a machine gun / autocannon
    bool rail=false;     // electric discharge, no powder smoke
    bool repeat=false;   // within the same gun's smoke holdoff
    float calibre=0.0f;  // gun_punch.h CalibreOf, mm; > 0: the sample guns' own fire and bend (gpufx_shot.h)
    float cycle=0.0f;    // the gun's firing interval, s (with calibre)
    bool flame=false;
    const void* gun=nullptr;
    const void* hull=nullptr;
    const void* control=nullptr;
    unsigned muzzle=0;
    float dustYield=1.f; // dry loose ground = 1, water = 0
    bool aimed=false;    // this machine's player looks through this vehicle's sight or in first person (with calibre)
    float dustLife=1.f;   // settling time multiplier from loose material and surface film
};

// One per native call, including nested shots. Temporarily suppress a stock
// flash only after acquiring a queue slot for this exact sampled muzzle.
struct PendingShot {
    ShotEvent event{};
    void* effect=nullptr;
    unsigned emitter=0,epoch=0;
    bool reserved=false;
    bool heatOnly=false;   // never suppress or replay a stock flash for a sensor sample
};
void ShotBegin(unsigned char* weapon,unsigned muzzle,PendingShot& shot) noexcept;
void ShotEnd(unsigned char* weapon,const PendingShot& shot,bool completed) noexcept;

// Any thread: an engine's jet meets a surface (booster.cpp / the VTOL plume's ground contact), reported as often as
// the caller likes. `at` the contact, `normal` the surface's, `flow` the jet's velocity there (m/s), `radius` its
// footprint (m), `strength` 0..1+, `tempK` the surface's skin temperature (K: it builds up while the jet heats it,
// 1450-1700 K molten; the glow and sparks start at ~900 K), `surface` the kind (gpufx_jetwash.h JetSurface, the same
// numbers as src/plume_material.h). Merged by place into impacts that emit at rates continuous in strength, radius and
// temperature while reported (an impact unreported for 0.25 s stops). Visual only, this machine's: no network message.
void GpuFxQueueJetWash(const float at[3],const float normal[3],const float flow[3],float radius,float strength,float tempK,
                       int surface) noexcept;

// Plugin setup, the mission phase (after terrain_destruct.cpp's redirects of the same calls): the map preload's two
// call sites chained, so the world's clouds (gpufx_world.h) know the map's preset.
// Game thread (blast_present.cpp, the explosion model's front): one ring of the shock layers at the front's radius, queued
// and spawned with the shot and blast layers; dropped when the queue is full or GpuFx is off. Visual only.
void QueueShockRing(const ShockRingEvent& e) noexcept;

bool InstallWorld() noexcept;
// Any thread: the stable mission cloud field for air drops and departures.
// Uses the base preset and room origin, independent of local GPU options,
// density, visual clock and wake holes. Cloudless maps still return false.
bool GpuFxCloudCover(const float pos[3]) noexcept;
// The advected visual field. Respects local cloud density and graphics switches.
bool GpuFxVisualCloudCover(const float pos[3]) noexcept;

// Any thread: hot gas shimmering this frame (plume_heat.cpp: an engine's exhaust, each frame it burns). The capsule
// from `at` along `axis` for `length` m, `radius` m wide, at `tempK` (gpufx_heat.h Strength: none below ~450 K).
// Merged by place, drawn while reported (0.25 s past the last report) as a refraction of the scene behind it. Visual
// only, this machine's: no network message. GpuFxQueueJetWash's hot surfaces add their own.
void GpuFxQueueHeatHaze(const float at[3],const float axis[3],float radius,float length,float tempK) noexcept;

// Render thread (thermal.cpp's world begin / end redirect).
void WorldBegin(ID3D11DeviceContext* context,const void* view) noexcept;
void WorldEnd(ID3D11DeviceContext* context,const void* view) noexcept;

// Dynamic clustered point light injection (0x112C860 at 0x11E2589; ini GpuFxLights).
// curve: 0 flash, 1 linear, 2 flicker, 3 instant. Non-zero tag refreshes/replaces in place.
void QueueLight(const float pos[3],float radius,const float color[3],float ttl,int curve=0,
                std::uint64_t tag=0,float wrap=0.25f,float falloff=2.0f) noexcept;

} // namespace crew::gpufx
