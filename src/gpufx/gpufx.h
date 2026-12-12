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
struct ID3D11DeviceContext;

namespace crew::gpufx {

struct CollapseEvent;   // gpufx_layers.h: a caller of QueueCollapse includes that header

// Plugin setup, once: the stock particle draw slot (fingerprinted) and the flipbook's generation (a worker thread).
bool Install() noexcept;
// Game thread, once a frame (crew.cpp SharedFrameTick): the pool's step, the test emitter, the publish to the renderer.
void Tick() noexcept;
// Mission shutdown (mission.cpp): our particles and the test anchor are dropped.
void Reset() noexcept;

// Game thread, heli.cpp's hook on the shot entry 0x696FD0 (every round of every weapon class, a remote player's too:
// replayed through it). ShotBegin before the stock shot: a vehicle gun's stock muzzle effect off for this round (ours
// draws it), returned; ShotEnd after it: the effect back, the round's layers queued (gpufx_layers.h).
// Whether Install hooked EffectGenUtil::Explosion 0x2E5ED0 (its prologue is a jump now: edf41classes' fingerprint).
bool ExplosionHooked() noexcept;
// The same for EffectGenUtil::Explosion_Big 0x2E7A30.
bool ExplosionBigHooked() noexcept;
// Game thread (a building's collapse scheduler): one stage of a part's collapse (gpufx_layers.h CollapseEvent), queued
// on its own bounded queue and spawned with the shot and blast layers; dropped when the queue is full or GpuFx is off.
// The per-building rate limit is the caller's.
void QueueCollapse(const CollapseEvent& e) noexcept;
void* ShotBegin(unsigned char* weapon) noexcept;
void ShotEnd(unsigned char* weapon,unsigned muzzle,void* muzzleEffect) noexcept;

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
bool InstallWorld() noexcept;
// Any thread: whether `pos` is inside a cloud bank of the world's clouds (gpufx_world.h CloudCover: the map preset's
// deterministic field, the same on every machine; the holes jets blow in the drawn puffs are not counted). False with
// the world off (GpuFxWorld=0, GpuFx off) or a map without clouds (caves).
bool GpuFxCloudCover(const float pos[3]) noexcept;

// Any thread: hot gas shimmering this frame (plume_heat.cpp: an engine's exhaust, each frame it burns). The capsule
// from `at` along `axis` for `length` m, `radius` m wide, at `tempK` (gpufx_heat.h Strength: none below ~450 K).
// Merged by place, drawn while reported (0.25 s past the last report) as a refraction of the scene behind it. Visual
// only, this machine's: no network message. GpuFxQueueJetWash's hot surfaces add their own.
void GpuFxQueueHeatHaze(const float at[3],const float axis[3],float radius,float length,float tempK) noexcept;

// Render thread (thermal.cpp's world begin / end redirect, firstperson.cpp's mesh callback).
void WorldBegin(ID3D11DeviceContext* context,const void* view) noexcept;
void WorldEnd(ID3D11DeviceContext* context,const void* view) noexcept;
void ObserveSurface(ID3D11DeviceContext* context,int pass) noexcept;

} // namespace crew::gpufx
