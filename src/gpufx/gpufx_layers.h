// GPU particle effects (src/gpufx): the War Thunder style layered emitters, the pure half (no Windows, no game memory:
// tests/gpufx_sim_test.cpp runs it). A gun's shot and a blast are each a few layers of the one Pool, each layer a Desc:
//   - a big gun's shot (a vehicle's, AmmoExplosion >= kCannonBlast): the muzzle's flash, a shock ring of fast puffs in the
//     plane across the bore, a ground dust ring when the muzzle is near the ground, a thick smoke ball pushed out along
//     the bore that swells, rises and drifts with the wind for 8-20 s; a hand-held launcher's: the smoke ball only,
//     smaller.
//   - a blast (EffectGenUtil::Explosion 0x2E5ED0, size = radius / 5; Explosion_Big 0x2E7A30, size = radius / 70; the
//     event carries the radius): a fireball, a dirt column thrown up and falling
//     back, a black smoke column rising 10-18 s, debris, low residual smoke 15-25 s; a radius of kHeavyBlast or more (an
//     artillery shell, a bomb) adds a wide dust cloud for 20-30 s.
// The counts scale with the size and with `lod` (the caller's: distance to the camera and the pool's load): a far or
// crowded blast is fewer, bigger puffs, never a cut. Everything is visual and made on each machine from its own events.
#pragma once
#include "gpufx_sim.h"
#include "gpufx_decoration.h"
#include "gpufx.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>

namespace crew::gpufx {

constexpr float kCannonBlast=2.0f;   // m: a shot of a weapon with at least this AmmoExplosion makes smoke
constexpr float kHeavyBlast=12.0f;   // m: a blast of at least this radius adds the wide dust cloud
// A vehicle gun's shot is as big as its AmmoExplosion or, for a round that bursts not at all (an APFSDS: 0 m, 350 a
// round), its AmmoDamage / kDamagePerBlast: a tank's AP shot as big as its HE (8 m, 350), an autocannon's AP (40) or a
// machine gun's none. A round that leaves slower than kLaunchSpeed (m a frame: a missile off its rail, a rocket out of
// its tube, 0.3..2) is a launch, not a gun's blast: no flash, no shock ring, its puffs blown back out of the tube, and
// off the ground nothing (Ace Combat's rail launch: the round drops, then its own motor lights; docs/plans/feature-projectile-look.md).
constexpr float kDamagePerBlast=40.0f,kLaunchSpeed=2.5f;
inline float ShotPower(float blast,float damage,float speed,bool vehicle,bool& launch) noexcept {
    launch=std::isfinite(speed) && speed<kLaunchSpeed;
    float p=std::isfinite(blast) ? blast : 0.0f;
    if(vehicle && !launch && std::isfinite(damage))p=(std::max)(p,damage/kDamagePerBlast);
    return p;
}

struct LayerDescs {
    int pollen=-1,amber=-1,fleck=-1,flame=-1,mist=-1,crimson=-1;
    int flash=-1,ring=-1,groundDust=-1,gunDust=-1,muzzleSmoke=-1,hot=-1,ion=-1,wisp=-1,gas=-1;
    int fireball=-1,dirt=-1,black=-1,debris=-1,residual=-1,bigDust=-1;
    int collapseDust=-1,collapsePlume=-1,chips=-1,crackPuff=-1;   // a building's collapse (CollapseEvent)
    bool Ready() const noexcept { return flash>=0 && gas>=0 && muzzleSmoke>=0 && hot>=0 && ion>=0 && wisp>=0 && bigDust>=0 && collapseDust>=0 && collapsePlume>=0 && chips>=0 && crackPuff>=0; }
};

namespace layers_detail {
inline Curve Keys(std::initializer_list<Key> keys) noexcept { Curve c;for(const Key& k:keys)c.Add(k.t,k.v);return c; }
inline void Rgb(float* c,float r,float g,float b) noexcept { c[0]=r;c[1]=g;c[2]=b; }
}

// Shared by ordinary cannon and the three punch guns. The plume expands
// while its optical thickness falls. Expansion and stir share one area.
inline Desc MuzzleSmoke() noexcept {
    using namespace layers_detail;
    Desc d{};d.lifeMin=3.f;d.lifeMax=5.f;d.sizeMin=0.8f;d.sizeMax=1.1f;
    d.size=Keys({{0.f,0.6f},{0.15f,1.5f},{1.f,2.6f}});
    d.opticalMass=.29f;
    d.alpha=Keys({{0.f,0.f},{.025f,1.f},{.18f,.95f},{.68f,.52f},{1.f,0.f}});
    Rgb(d.color0,0.5f,0.48f,0.45f);Rgb(d.color1,0.66f,0.66f,0.65f);
    d.colorMix=Keys({{0.f,0.f},{0.6f,1.f}});
    d.drag=0.9f;d.buoyancy=0.12f;d.windFollow=1.f;d.spin=0.5f;d.soft=1.2f;
    return d;
}

// The layers' descriptions into `pool` (once; sizes are at a unit scale, Spawn's scale sets each event's).
template<class P>
LayerDescs RegisterLayers(P& pool) noexcept {
    using namespace layers_detail;
    LayerDescs l{};
    {   // the muzzle flash: a short additive burst
        Desc d{};d.lifeMin=0.07f;d.lifeMax=0.12f;d.sizeMin=1.0f;d.sizeMax=1.3f;
        d.size=Keys({{0.0f,0.6f},{0.3f,1.0f},{1.0f,1.2f}});d.alpha=Keys({{0.0f,1.0f},{1.0f,0.0f}});
        Rgb(d.color0,9.0f,5.0f,1.8f);Rgb(d.color1,4.0f,1.4f,0.3f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.0f;d.buoyancy=0.0f;d.windFollow=0.0f;d.spin=0.0f;d.emissive=1.0f;d.soft=0.5f;d.frameRate=30.0f;d.stir=0.0f;
        l.flash=pool.Register(d);
    }
    {   // the shock ring: pale, fast, gone in under a second
        Desc d{};d.lifeMin=0.45f;d.lifeMax=0.8f;d.sizeMin=0.6f;d.sizeMax=0.9f;
        d.size=Keys({{0.0f,0.7f},{1.0f,3.0f}});d.alpha=Keys({{0.0f,0.0f},{0.08f,0.45f},{1.0f,0.0f}});
        Rgb(d.color0,0.78f,0.76f,0.72f);Rgb(d.color1,0.8f,0.78f,0.75f);
        d.drag=0.97f;d.buoyancy=0.0f;d.windFollow=0.2f;d.spin=1.0f;d.soft=1.0f;
        l.ring=pool.Register(d);
    }
    Desc gunDust{};
    {   // the ground dust ring: brown, rolling out along the ground, settling
        Desc d{};d.lifeMin=3.0f;d.lifeMax=6.0f;d.sizeMin=1.0f;d.sizeMax=1.5f;
        d.size=Keys({{0.0f,0.8f},{0.3f,2.2f},{1.0f,3.6f}});d.alpha=Keys({{0.0f,0.0f},{0.05f,0.7f},{0.5f,0.45f},{1.0f,0.0f}});
        Rgb(d.color0,0.42f,0.35f,0.26f);Rgb(d.color1,0.56f,0.5f,0.41f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.85f;d.buoyancy=0.15f;d.windFollow=1.0f;d.spin=0.4f;d.soft=1.5f;
        l.groundDust=pool.Register(d);
        // A finite puff from one gun. As its projected area grows, dilute
        // it. Keep the continuously fed blast inflow and shock ring intact.
        gunDust=d;
        gunDust.lifeMin=3.f;gunDust.lifeMax=5.f;
        gunDust.opticalMass=1.f;
        gunDust.alpha=Keys({{0.f,0.f},{.05f,1.f},{.15f,.80f},{.3f,.67f},{.6f,.44f},{1.f,0.f}});
    }
    l.muzzleSmoke=pool.Register(MuzzleSmoke());
    {   // the fireball: additive, a third of a second
        Desc d{};d.lifeMin=0.25f;d.lifeMax=0.5f;d.sizeMin=0.5f;d.sizeMax=0.75f;
        d.size=Keys({{0.0f,0.5f},{0.4f,1.0f},{1.0f,1.25f}});d.alpha=Keys({{0.0f,1.0f},{0.5f,0.8f},{1.0f,0.0f}});
        Rgb(d.color0,10.0f,5.0f,1.6f);Rgb(d.color1,3.0f,0.9f,0.2f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.9f;d.buoyancy=2.0f;d.windFollow=0.0f;d.spin=0.8f;d.emissive=1.0f;d.soft=1.0f;d.frameRate=20.0f;
        l.fireball=pool.Register(d);
    }
    {   // the dirt column: dark earth thrown up, falling back
        Desc d{};d.lifeMin=1.4f;d.lifeMax=2.8f;d.sizeMin=0.25f;d.sizeMax=0.4f;
        d.size=Keys({{0.0f,0.6f},{0.4f,1.3f},{1.0f,1.8f}});d.alpha=Keys({{0.0f,0.95f},{0.6f,0.8f},{1.0f,0.0f}});
        Rgb(d.color0,0.2f,0.16f,0.12f);Rgb(d.color1,0.36f,0.31f,0.25f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.35f;d.buoyancy=-9.0f;d.windFollow=0.3f;d.spin=0.6f;d.soft=1.0f;d.stir=0.3f;
        l.dirt=pool.Register(d);
    }
    {   // the black smoke column: rising, spreading 8-9 s
        Desc d{};d.lifeMin=8.0f;d.lifeMax=9.0f;d.sizeMin=0.35f;d.sizeMax=0.5f;
        d.size=Keys({{0.0f,0.6f},{0.15f,1.6f},{1.0f,4.5f}});d.alpha=Keys({{0.0f,0.0f},{0.03f,0.9f},{0.4f,0.65f},{1.0f,0.0f}});
        Rgb(d.color0,0.07f,0.066f,0.062f);Rgb(d.color1,0.3f,0.29f,0.28f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.75f;d.buoyancy=1.2f;d.windFollow=1.0f;d.spin=0.35f;d.soft=2.0f;
        l.black=pool.Register(d);
    }
    {   // debris: small dark bits on ballistic arcs
        Desc d{};d.lifeMin=1.0f;d.lifeMax=2.2f;d.sizeMin=0.12f;d.sizeMax=0.25f;
        d.alpha=Keys({{0.0f,1.0f},{0.8f,1.0f},{1.0f,0.0f}});
        Rgb(d.color0,0.05f,0.045f,0.04f);Rgb(d.color1,0.05f,0.045f,0.04f);
        // Light visual debris drifts in a crosswind but keeps its ballistic
        // settling. Real fragments and their hit tests are independent.
        d.drag=0.19f;d.buoyancy=-9.8f;d.windFollow=0.48f;d.spin=6.0f;d.soft=0.2f;d.stir=0.055f;
        l.debris=pool.Register(d);
    }
    {   // residual smoke: low, grey-brown, lingering 8-9.5 s
        Desc d{};d.lifeMin=8.0f;d.lifeMax=9.5f;d.sizeMin=0.5f;d.sizeMax=0.7f;
        d.size=Keys({{0.0f,0.8f},{0.2f,1.8f},{1.0f,3.5f}});d.alpha=Keys({{0.0f,0.0f},{0.1f,0.45f},{0.6f,0.28f},{1.0f,0.0f}});
        Rgb(d.color0,0.4f,0.37f,0.33f);Rgb(d.color1,0.58f,0.56f,0.53f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.9f;d.buoyancy=0.12f;d.windFollow=1.0f;d.spin=0.2f;d.soft=2.5f;
        l.residual=pool.Register(d);
    }
    {   // the heavy blast's wide dust cloud: 8-9.5 s
        Desc d{};d.lifeMin=8.0f;d.lifeMax=9.5f;d.sizeMin=0.8f;d.sizeMax=1.1f;
        d.size=Keys({{0.0f,0.8f},{0.1f,2.0f},{1.0f,4.0f}});d.alpha=Keys({{0.0f,0.0f},{0.04f,0.5f},{0.6f,0.28f},{1.0f,0.0f}});
        Rgb(d.color0,0.45f,0.39f,0.31f);Rgb(d.color1,0.6f,0.56f,0.5f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.8f;d.buoyancy=0.2f;d.windFollow=1.0f;d.spin=0.15f;d.soft=3.0f;
        l.bigDust=pool.Register(d);
    }
    {   // collapse dust: pale concrete grey-beige, rolling along the ground, 12-20 s
        Desc d{};d.lifeMin=12.0f;d.lifeMax=20.0f;d.sizeMin=0.8f;d.sizeMax=1.2f;
        d.size=Keys({{0.0f,0.8f},{0.2f,2.0f},{1.0f,3.8f}});d.alpha=Keys({{0.0f,0.0f},{0.03f,0.55f},{0.35f,0.4f},{1.0f,0.0f}});
        Rgb(d.color0,0.52f,0.5f,0.46f);Rgb(d.color1,0.7f,0.69f,0.66f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.65f;d.buoyancy=-0.06f;d.windFollow=1.0f;d.spin=0.2f;d.soft=3.0f;
        l.collapseDust=pool.Register(d);
    }
    {   // the powder the falling mass sweeps up: a low haze over the whole footprint, spreading sideways and settling
        // (never a rising column: it grows with age and fades, and stays within about the footprint's height)
        Desc d{};d.lifeMin=8.0f;d.lifeMax=14.0f;d.sizeMin=0.7f;d.sizeMax=1.0f;
        d.size=Keys({{0.0f,0.7f},{0.25f,1.9f},{1.0f,3.8f}});d.alpha=Keys({{0.0f,0.0f},{0.04f,0.5f},{0.4f,0.35f},{1.0f,0.0f}});
        Rgb(d.color0,0.5f,0.48f,0.44f);Rgb(d.color1,0.68f,0.67f,0.64f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.7f;d.buoyancy=-0.03f;d.windFollow=1.0f;d.spin=0.25f;d.soft=3.0f;
        l.collapsePlume=pool.Register(d);
    }
    {   // concrete chips: light grey bits on ballistic arcs
        Desc d{};d.lifeMin=1.2f;d.lifeMax=2.6f;d.sizeMin=0.1f;d.sizeMax=0.22f;
        d.alpha=Keys({{0.0f,1.0f},{0.8f,1.0f},{1.0f,0.0f}});
        Rgb(d.color0,0.62f,0.61f,0.58f);Rgb(d.color1,0.62f,0.61f,0.58f);
        d.drag=0.12f;d.buoyancy=-9.8f;d.windFollow=0.24f;d.spin=6.0f;d.soft=0.2f;d.stir=0.03f;
        l.chips=pool.Register(d);
    }
    {   // a crack's quick puff: small, fast, gone in 0.6-1.2 s
        Desc d{};d.lifeMin=0.6f;d.lifeMax=1.2f;d.sizeMin=0.5f;d.sizeMax=0.8f;
        d.size=Keys({{0.0f,0.6f},{1.0f,1.8f}});d.alpha=Keys({{0.0f,0.0f},{0.1f,0.6f},{1.0f,0.0f}});
        Rgb(d.color0,0.6f,0.58f,0.54f);Rgb(d.color1,0.72f,0.7f,0.67f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.9f;d.buoyancy=0.1f;d.windFollow=0.5f;d.spin=0.5f;d.soft=1.0f;
        l.crackPuff=pool.Register(d);
    }
    {   // Sub-frame ignition would vanish at low frame rates. A small bright
        // centre decays faster than the outer, cooler gas, with no smoke drift.
        Desc d{};d.lifeMin=0.07f;d.lifeMax=0.105f;d.sizeMin=0.52f;d.sizeMax=0.68f;
        d.size=Keys({{0.f,1.f},{0.25f,1.1f},{1.f,0.2f}});
        d.alpha=Keys({{0.f,1.f},{0.3f,0.86f},{1.f,0.f}});
        d.colorMix=Keys({{0.f,0.f},{1.f,1.f}});
        d.drag=0.2f;d.windFollow=0.f;d.buoyancy=0.f;d.spin=0.f;d.stir=0.f;d.emissive=1.f;d.soft=0.15f;
        Rgb(d.color0,12.f,10.f,6.f);Rgb(d.color1,5.f,1.6f,0.2f);
        l.hot=pool.Register(d);
        Rgb(d.color0,4.f,10.f,14.f);Rgb(d.color1,0.2f,1.5f,7.f);
        l.ion=pool.Register(d);
    }
    {   // Belt fire: transparent, short-lived puffs. They can be stirred by the
        // firing vehicle and do not pile into the main gun's lingering cloud.
        Desc d{};d.lifeMin=0.48f;d.lifeMax=1.35f;d.sizeMin=0.38f;d.sizeMax=0.64f;
        d.size=Keys({{0.f,0.7f},{0.24f,1.75f},{1.f,3.1f}});
        d.alpha=Keys({{0.f,0.f},{0.07f,0.42f},{0.38f,0.22f},{1.f,0.f}});
        Rgb(d.color0,0.45f,0.44f,0.42f);Rgb(d.color1,0.65f,0.66f,0.65f);
        d.colorMix=Keys({{0.f,0.f},{1.f,1.f}});d.drag=0.97f;d.buoyancy=0.7f;d.soft=0.45f;
        l.wisp=pool.Register(d);
    }
    // Dust is lit by the scene. Do not run it through the bright tracer/muzzle shader.
    {
        Desc d{};
        d.lifeMin=.85f;d.lifeMax=1.55f;d.sizeMin=.8f;d.sizeMax=1.35f;
        d.size=Keys({{0,.5f},{.35f,1.3f},{1,2.35f}});
        d.alpha=Keys({{0,0},{.12f,.53f},{.5f,.36f},{1,0}});
        d.colorMix=Keys({{0,0},{1,1}});
        d.drag=.65f;d.buoyancy=-1.6f;d.windFollow=1.f;d.spin=1.7f;d.soft=1.f;
        Rgb(d.color0,.76f,.62f,.23f);Rgb(d.color1,.51f,.45f,.24f);
        d.emissive=3.0f;  // lit, noise-eroded powder mist in PsOurs
        l.pollen=pool.Register(d);
        Rgb(d.color0,.78f,.38f,.075f);Rgb(d.color1,.5f,.28f,.105f);
        l.amber=pool.Register(d);
        d.lifeMin=.55f;d.lifeMax=1.25f;d.sizeMin=.45f;d.sizeMax=1.6f;
        d.size=Keys({{0,.72f},{.36f,1.f},{1,.27f}});
        d.alpha=Keys({{0,.83f},{.72f,.9f},{1,0}});
        d.spin=5.5f;d.drag=.35f;d.soft=.11f;d.buoyancy=-3.5f;
        Rgb(d.color0,.97f,.79f,.32f);Rgb(d.color1,.78f,.55f,.18f);
        d.emissive=2.0f;  // turning wing scales in PsOurs
        l.fleck=pool.Register(d);
        // Short, rising tongues use the pollen noise shader. Leave the
        // slower, sinking moth dust and the bright flecks independent.
        d.lifeMin=.14f;d.lifeMax=.32f;d.sizeMin=.82f;d.sizeMax=1.23f;
        d.size=Keys({{0,.78f},{.42f,1.24f},{1,1.53f}});
        d.alpha=Keys({{0,.32f},{.18f,.72f},{.7f,.38f},{1,0}});
        d.spin=2.4f;d.drag=4.f;d.soft=.75f;d.buoyancy=6.f;d.windFollow=.22f;
        Rgb(d.color0,1.f,.67f,.19f);Rgb(d.color1,.83f,.095f,.02f);
        d.emissive=3.f;
        l.flame=pool.Register(d);
        d.lifeMin=.38f;d.lifeMax=.71f;d.drag=2.3f;d.buoyancy=.6f;
        d.alpha=Keys({{0,.12f},{.15f,.48f},{1,0}});
        Rgb(d.color0,1.f,.08f,.19f);Rgb(d.color1,.38f,.015f,.14f);
        l.crimson=pool.Register(d);
        d.lifeMin=.76f;d.lifeMax=1.43f;d.buoyancy=1.2f;
        d.alpha=Keys({{0,0},{.21f,.23f},{1,0}});
        Rgb(d.color0,.32f,.91f,1.f);Rgb(d.color1,.54f,.29f,.94f);
        l.mist=pool.Register(d);
    }
    l.gunDust=pool.Register(gunDust);
    if(l.gunDust<0)l.gunDust=l.groundDust;
    // Short pressure-driven gas, distinct from the additive flash and
    // the cold white tail. Share one description across both gun paths.
    Desc gas{};
    gas.lifeMin=.20f;gas.lifeMax=.30f;
    gas.sizeMin=.72f;gas.sizeMax=.97f;
    gas.size=Keys({{0.f,.44f},{.16f,1.f},{.54f,1.94f},{1.f,2.6f}});
    gas.alpha=Keys({{0.f,.16f},{.06f,1.f},{.38f,.88f},{1.f,0.f}});
    gas.opticalMass=.22f;
    Rgb(gas.color0,.86f,.79f,.66f);Rgb(gas.color1,.55f,.56f,.57f);
    gas.colorMix=Keys({{0.f,0.f},{.36f,1.f}});
    gas.drag=.996f;gas.buoyancy=.22f;gas.windFollow=1.f;gas.spin=1.8f;gas.soft=.62f;
    l.gas=pool.Register(gas);
    return l;
}

struct BlastEvent {
    float pos[3];
    float radius=5.0f;   // m (ExplosionRadius / ExplosionBigRadius from the stock call's size)
};

// A building's collapse, one event per stage of a part (the caller limits the rate per building).
enum class CollapseKind : int { crack=0, release=1, impact=2, settle=3 };
struct CollapseEvent {
    // Where it happens: crack / release, where the group parts from what carried it; impact, the contact point; settle,
    // the face it comes to rest on. The crack puffs and the chips start here.
    float pos[3];
    // The height of the ground (or the lowest support) under pos: the dust and the plume spread there, never in the air
    // at the height of a group that cracks or comes loose high up. Not finite, or above pos: pos[1].
    float ground=std::numeric_limits<float>::quiet_NaN();
    CollapseKind kind=CollapseKind::release;
    float mass=1000.0f;            // kg
    float footprint[2]{4.0f,4.0f}; // m, the part's width and depth
    float speed=0.0f;              // m/s: the fall speed (impact: the speed it lands at)
    float yaw=0.0f;                // rad about +Y
};

// The two stock blast calls' size units differ, so a hook turns its size back into the radius first:
//   - Explosion 0x2E5ED0: the callers pass radius / 5 (0x264B03 divss [0x1765A38] = 5.0; 0x254EE0 the same).
//   - Explosion_Big 0x2E7A30: the callers pass radius / 70 (0x255192 and 0x287E89 divss [0x179F74C] = 70.0; the
//     constant callers 0.5-2.5); inside, the stock scatter is size*100 and the point light size*600.
// Read as radius / 5, a big blast's layers were 14x too small.
constexpr float kExplosionSizeUnit=5.0f,kExplosionBigSizeUnit=70.0f;
constexpr float ExplosionRadius(float size) noexcept { return size*kExplosionSizeUnit; }
constexpr float ExplosionBigRadius(float size) noexcept { return size*kExplosionBigSizeUnit; }

// Continuous size within a visual class. A burst keeps its flash at the muzzle
// on every shot, but renews its smoke and ground wave at a much lower rate.
inline bool PrepareShot(ShotEvent& e) noexcept {
    const float len=std::sqrt(e.dir[0]*e.dir[0]+e.dir[1]*e.dir[1]+e.dir[2]*e.dir[2]);
    if(!(len>1e-3f) || !std::isfinite(len) || !std::isfinite(e.blast) || e.blast<kCannonBlast)return false;
    for(float v:e.pos)if(!std::isfinite(v))return false;
    for(float& v:e.dir)v/=len;
    e.ground=std::numeric_limits<float>::quiet_NaN();
    return true;
}

inline float ShotScale(const ShotEvent& e) noexcept {
    if(e.rapid)return std::clamp(e.blast*0.08f,0.21f,0.55f);
    return std::clamp(e.blast/10.0f,0.4f,1.6f)*(e.vehicle ? 1.0f : 0.5f);
}
inline float DustReach(const ShotEvent& e) noexcept {
    return e.launch ? 5.f : std::clamp(6.f*ShotScale(e),1.4f,8.f);
}
// How many particles of each layer after LOD, for the budget and the tests.
// Stock movement and the pressure grid carry each parcel after injection.
// Only the initial impulse is along the bore. No camera basis is involved.
template<class P>
int SpawnGas(P& pool,const LayerDescs& layers_,Rng& rng,const ShotEvent& e,
             float scale,float lod,int count) noexcept {
    const float grow=1.f/std::sqrt(std::clamp(lod,.2f,1.f));
    const float lifetime=std::clamp(.86f+.82f*scale,1.f,2.f);
    int made=0;
    for(int i=0;i<count;++i) {
        const float u=(static_cast<float>(i)+.5f)/static_cast<float>(count);
        float p[3],v[3];
        for(int k=0;k<3;++k) {
            p[k]=e.pos[k]+e.dir[k]*scale*(.35f+u);
            v[k]=e.dir[k]*scale*(17.f+18.f*u);
        }
        made+=pool.Spawn(layers_.gas,p,v,rng,grow*scale*(1.18f-.27f*u),lifetime)>=0;
    }
    return made;
}
inline float DustLifetime(bool sand,bool hard,float moisture) noexcept {
    const float dry=std::isfinite(moisture) ? 1.f-std::clamp(moisture,0.f,1.f) : 0.f;
    // Fine sand stays suspended. A wet film binds loose grains and
    // suppresses their initial release independently of the settling time.
    return hard ? .65f : .65f+dry*(sand ? 1.85f : .35f);
}
struct ShotCounts { int flash,ring,dust,smoke,gas=0; };
inline ShotCounts CountShot(const ShotEvent& e,float lod) noexcept {
    ShotCounts c{0,0,0,0};
    if(!(e.blast>=kCannonBlast) || !std::isfinite(e.blast) || !(lod>0.f) || !std::isfinite(lod))return c;
    const float k=std::clamp(e.blast/10.0f,0.4f,1.6f)*std::clamp(lod,0.0f,1.0f);
    const float gap=e.pos[1]-e.ground;
    const bool nearGround=gap>=0.f && gap<DustReach(e);
    auto n=[](float v){return static_cast<int>(v+0.5f);};
    if(e.launch) {   // the tube's backblast on the ground; a rail launch in the air leaves the motor's own trail alone
        if(!nearGround || e.repeat)return c;
        c.dust=n(10.0f*k);
        c.smoke=(std::max)(k>0.0f ? 2 : 0,n(6.0f*k));
        return c;
    }
    if(e.vehicle) {
        if(!e.rail && !e.repeat)c.gas=e.rapid || lod<.5f ? 1 : 2;
        if(e.rapid) {
            c.flash=lod>0.35f ? 3 : 1;
            if(!e.repeat) {
                c.smoke=e.rail ? 0 : 1+n(2.f*k);
                c.dust=nearGround ? n(4.f*k) : 0;
            }
            return c;
        }
        c.flash=2+n((e.rail ? 9.f : 6.f)*k);
        if(e.repeat)return c;
        c.ring=n(14.0f*k);
        c.dust=nearGround ? n(18.0f*k*std::clamp(2.f*(1.f-gap/DustReach(e)),0.f,1.f)) : 0;
        c.smoke=e.rail ? 0 : (std::max)(3,n(5.0f*k));
    } else if(!e.repeat) {
        c.smoke=(std::max)(2,n(6.0f*k));
    }
    return c;
}
struct BlastCounts { int fireball,dirt,black,debris,residual,bigDust; };
inline BlastCounts CountBlast(const BlastEvent& e,float lod) noexcept {
    BlastCounts c{0,0,0,0,0,0};
    const float r=e.radius;
    if(!(r>0.2f) || !(lod>0.0f))return c;
    const float k=std::clamp(std::sqrt(r/6.0f),0.35f,2.0f)*std::clamp(lod,0.0f,1.0f);
    auto n=[](float v,int least){return (std::max)(least,static_cast<int>(v+0.5f));};
    // Stock fireball is restored (clamped to ~4 s in gpufx.cpp, rendered on GPU via GpuFxNative), so synthetic fireball=0.
    c.fireball=0;c.dirt=n(14.0f*k,2);c.black=n(10.0f*k,2);c.debris=n(16.0f*k,0);c.residual=n(6.0f*k,1);
    c.bigDust=r>=kHeavyBlast ? n(12.0f*k,3) : 0;
    return c;
}

struct CollapseCounts { int dust,plume,chips,crack; };
// Counts ~ sqrt(mass/1000) * sqrt(speed) * lod. Mass and speed are clamped, so a huge slab is a big burst, not a flood.
// A far or crowded event gets fewer, bigger puffs (LodGrow), never none while lod > 0.
inline CollapseCounts CountCollapse(const CollapseEvent& e,float lod) noexcept {
    CollapseCounts c{0,0,0,0};
    if(!(e.mass>0.0f) || !std::isfinite(e.mass) || !(lod>0.0f))return c;
    const float sp=std::isfinite(e.speed) ? (std::max)(e.speed,0.0f) : 0.0f;
    const float m=std::clamp(std::sqrt(e.mass/1000.0f),0.3f,4.0f);
    const float v=std::clamp(std::sqrt(sp),0.6f,3.0f);
    const float k=m*v*std::clamp(lod,0.0f,1.0f);
    auto n=[](float x,int least){return (std::max)(least,static_cast<int>(x+0.5f));};
    switch(e.kind) {
    case CollapseKind::crack:   c.crack=n(5.0f*k,1);c.chips=n(1.5f*k,0);break;
    case CollapseKind::release: c.dust=n(3.0f*k,1);c.plume=n(2.0f*k,1);c.chips=n(3.0f*k,0);c.crack=n(2.0f*k,0);break;
    case CollapseKind::impact:  c.dust=n(8.0f*k,2);c.plume=n(5.0f*k,1);c.chips=n(8.0f*k,1);break;
    case CollapseKind::settle:  c.dust=n(2.0f*k,1);break;
    }
    return c;
}

// The blast layers' size units. The short-lived ones near the burst (fireball, dirt, debris: gone in under 3 s) are
// linear in the radius like the stock effect (1-40 m). The long-lived smoke (the black column: 10-18 s, growing 4.5x;
// residual smoke, the heavy blast's dust cloud: 15-30 s, growing 3.5-4x) uses BlastScale: the radius up to 6 m, then its
// square root's growth (a 15 m rocket's puffs 9.5, an artillery shell's 40 m 15.5); linear, a heavy blast's 4x-grown dust
// puffs were 60 m walls the camera stood inside of for half a minute (the range A/B, 2026-11-26), and the black column's
// were the same walls in black: 14-20 m puffs grown to 63-90 m over 18 s, a 25 m howitzer shell's 39-56 m (the user,
// 2026-11-27: 「这个烟雾和爆炸感觉怪怪的」).
inline float BlastNearScale(float r) noexcept { return std::clamp(r,1.0f,40.0f); }
inline float BlastScale(float r) noexcept { return r<=6.0f ? (std::max)(r,1.0f) : 6.0f*std::sqrt(r/6.0f); }

// A far or crowded event's fewer puffs are bigger: the cover stays about the same (area ~ count * size^2).
inline float LodGrow(float lod) noexcept { return 1.0f/std::sqrt(std::clamp(lod,0.2f,1.0f)); }

namespace layers_detail {
// Two unit vectors across `d` (unit).
inline void Across(const float* d,float* a,float* b) noexcept {
    const float up[3]{0.0f,1.0f,0.0f},side[3]{1.0f,0.0f,0.0f};
    const float* h=std::fabs(d[1])<0.9f ? up : side;
    a[0]=d[1]*h[2]-d[2]*h[1];a[1]=d[2]*h[0]-d[0]*h[2];a[2]=d[0]*h[1]-d[1]*h[0];
    const float l=std::sqrt(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]);
    for(int i=0;i<3;++i)a[i]/=l;
    b[0]=d[1]*a[2]-d[2]*a[1];b[1]=d[2]*a[0]-d[0]*a[2];b[2]=d[0]*a[1]-d[1]*a[0];
}
}

// A shot's layers into the pool; returns the particles spawned.
template<class P>
int SpawnShot(P& pool,const LayerDescs& l,Rng& rng,const ShotEvent& e,float lod) noexcept {
    using namespace layers_detail;
    ShotCounts c=CountShot(e,lod);
    c.dust=static_cast<int>(c.dust*e.dustYield+.5f);
    const float g=LodGrow(lod);
    if(!(c.flash+c.ring+c.smoke+c.dust))return 0;
    const float s=ShotScale(e);
    float a[3],b[3];Across(e.dir,a,b);
    int made=0;
    for(int i=0;i<c.flash;++i) {
        // First card stays on the muzzle. A narrowing chain follows the actual
        // firing direction; the tips split left/right only on powder guns.
        const float u=static_cast<float>(i)/static_cast<float>((std::max)(1,c.flash-1));
        const float reach=(e.rail ? 5.8f : 3.4f)*s;
        const bool splitTip=!e.rail && c.flash>=6 && i>=c.flash-2;
        const float lateral=splitTip ? ((i&1) ? 1.f : -1.f) : 0.f;
        const float shift=splitTip ? 0.26f : u;
        float at[3],v[3];
        for(int k=0;k<3;++k) {
            at[k]=e.pos[k]+e.dir[k]*reach*shift+a[k]*lateral*s*0.55f;
            v[k]=e.dir[k]*shift*9.f*s+a[k]*lateral*s*10.f;
        }
        const bool flame=!e.rail && i==1;
        const float size=flame ? 1.34f : 1.3f-0.76f*u;
        made+=pool.Spawn(e.rail ? l.ion : flame ? l.flash : l.hot,at,v,rng,g*size*s)>=0;
    }
    for(int i=0;i<c.ring;++i) {
        const float t=6.2831853f*(static_cast<float>(i)+rng.Unit()*0.5f)/static_cast<float>(c.ring);
        const float ca=std::cos(t),sa=std::sin(t),speed=rng.Range(22.0f,32.0f)*s;
        float v[3];for(int k=0;k<3;++k)v[k]=(a[k]*ca+b[k]*sa)*speed+e.dir[k]*6.0f*s;
        const float at[3]{e.pos[0]+e.dir[0]*0.5f,e.pos[1]+e.dir[1]*0.5f,e.pos[2]+e.dir[2]*0.5f};
        made+=pool.Spawn(l.ring,at,v,rng,g*s)>=0;
    }
    for(int i=0;i<c.dust;++i) {
        const float t=6.2831853f*(static_cast<float>(i)+rng.Unit())/static_cast<float>(c.dust);
        const float speed=rng.Range(9.0f,16.0f)*s;
        // The blast pushes the dust away from the muzzle's foot, more along the bore than behind it.
        const float fwd=0.5f+0.5f*(std::cos(t)*e.dir[0]+std::sin(t)*e.dir[2]);
        const float v[3]{std::cos(t)*speed*(0.6f+0.8f*fwd),rng.Range(0.5f,2.0f),std::sin(t)*speed*(0.6f+0.8f*fwd)};
        const float at[3]{e.pos[0]+e.dir[0]*2.0f,e.ground+0.6f*s,e.pos[2]+e.dir[2]*2.0f};
        made+=pool.Spawn(e.launch ? l.groundDust : l.gunDust,at,v,rng,g*1.6f*s,e.launch ? 1.f : e.dustLife)>=0;
    }
    for(int i=0;i<c.smoke;++i) {
        // Along the bore, the first puffs fastest (they travel furthest before the drag stops them).
        const float f=c.smoke>1 ? static_cast<float>(i)/static_cast<float>(c.smoke-1) : 0.0f;
        const float speed=((28.0f-20.0f*f)*s+rng.Range(-2.0f,2.0f))*(e.launch ? -0.4f : 1.0f);   // a launch's out back
        float v[3];for(int k=0;k<3;++k)v[k]=e.dir[k]*speed+(a[k]*rng.Range(-1.0f,1.0f)+b[k]*rng.Range(-1.0f,1.0f))*2.5f*s;
        made+=pool.Spawn(e.rapid ? l.wisp : l.muzzleSmoke,e.pos,v,rng,g*1.5f*s)>=0;
    }
    return made+SpawnGas(pool,l,rng,e,s,lod,c.gas);
}

// A blast's layers into the pool; returns the particles spawned.
template<class P>
int SpawnBlast(P& pool,const LayerDescs& l,Rng& rng,const BlastEvent& e,float lod,const BlastCounts* selected=nullptr,
               decor::Filter grit={}) noexcept {
    const BlastCounts c=selected ? *selected : CountBlast(e,lod);
    const float g=LodGrow(lod);
    const float r=e.radius;
    const float s=BlastNearScale(r);              // the short-lived layers' unit sizes are per metre of this
    const float sLow=BlastScale(r);               // the long-lived smoke's (black column, residual, bigDust)
    const float up=std::clamp(std::sqrt(r/6.0f),0.5f,2.2f);   // throw speeds grow slower than the radius
    int made=0;
    auto at=[&](float spread,float lift,float* p){
        p[0]=e.pos[0]+rng.Range(-spread,spread);p[1]=e.pos[1]+lift;p[2]=e.pos[2]+rng.Range(-spread,spread);
    };
    float p[3];
    for(int i=0;i<c.fireball;++i) {
        at(0.25f*s,0.2f*s,p);
        const float v[3]{rng.Range(-3.0f,3.0f),rng.Range(2.0f,6.0f),rng.Range(-3.0f,3.0f)};
        made+=pool.Spawn(l.fireball,p,v,rng,g*s)>=0;
    }
    for(int i=0;i<c.dirt;++i) {
        at(0.15f*s,0.1f*s,p);
        const float t=rng.Range(0.0f,6.2831853f),out=rng.Range(0.0f,0.35f);
        const float speed=rng.Range(14.0f,26.0f)*up;
        const float v[3]{std::cos(t)*out*speed,speed,std::sin(t)*out*speed};
        made+=pool.Spawn(l.dirt,p,v,rng,g*s)>=0;
    }
    for(int i=0;i<c.black;++i) {
        at(0.2f*sLow,0.3f*sLow*static_cast<float>(i)/static_cast<float>(c.black),p);
        const float v[3]{rng.Range(-1.5f,1.5f),rng.Range(4.0f,10.0f)*up,rng.Range(-1.5f,1.5f)};
        made+=pool.Spawn(l.black,p,v,rng,g*sLow)>=0;
    }
    for(int i=0;i<c.debris;++i) {
        // Only the tiny decorative dark specks. Neither the tracked
        // ejecta blocks nor any smoke/thermal layer goes through here.
        if(grit.Omit(static_cast<unsigned>(i))) {
            for(int k=0;k<5;++k)rng.Next(); // x,z, angle, elevation, speed
            decor::Skip(pool,rng);
            continue;
        }
        at(0.1f*s,0.1f*s,p);
        const float t=rng.Range(0.0f,6.2831853f),out=rng.Range(0.2f,0.8f);
        const float speed=rng.Range(14.0f,30.0f)*up;
        const float v[3]{std::cos(t)*out*speed,speed*std::sqrt(1.0f-out*out),std::sin(t)*out*speed};
        made+=pool.Spawn(l.debris,p,v,rng,g*1.0f)>=0;
    }
    for(int i=0;i<c.residual;++i) {
        at(0.5f*sLow,0.1f*sLow,p);
        const float t=rng.Range(0.0f,6.2831853f),speed=rng.Range(1.0f,3.0f)*up;
        const float v[3]{std::cos(t)*speed,rng.Range(0.2f,1.0f),std::sin(t)*speed};
        made+=pool.Spawn(l.residual,p,v,rng,g*sLow)>=0;
    }
    for(int i=0;i<c.bigDust;++i) {
        const float t=6.2831853f*(static_cast<float>(i)+rng.Unit())/static_cast<float>(c.bigDust);
        const float speed=rng.Range(6.0f,12.0f)*up;
        p[0]=e.pos[0]+std::cos(t)*0.3f*sLow;p[1]=e.pos[1]+0.2f*sLow;p[2]=e.pos[2]+std::sin(t)*0.3f*sLow;
        const float v[3]{std::cos(t)*speed,rng.Range(1.0f,3.0f),std::sin(t)*speed};
        made+=pool.Spawn(l.bigDust,p,v,rng,g*sLow)>=0;
    }
    return made;
}

// A collapse event's layers into the pool; returns the particles spawned. Puffs are sized by the footprint's square
// root (BlastScale), so a wide slab is a wide low cloud, not a wall.
template<class P>
int SpawnCollapse(P& pool,const LayerDescs& l,Rng& rng,const CollapseEvent& e,float lod,decor::Filter chips={}) noexcept {
    const CollapseCounts c=CountCollapse(e,lod);
    const float g=LodGrow(lod);
    const float fx=std::clamp(std::isfinite(e.footprint[0]) ? e.footprint[0] : 4.0f,0.5f,200.0f);
    const float fz=std::clamp(std::isfinite(e.footprint[1]) ? e.footprint[1] : 4.0f,0.5f,200.0f);
    const float s=BlastScale(std::clamp(0.35f*std::sqrt(fx*fz),1.0f,40.0f));
    const float sp=std::clamp(std::sqrt(std::isfinite(e.speed) ? (std::max)(e.speed,0.0f) : 0.0f),0.6f,3.0f);
    const float yaw=std::isfinite(e.yaw) ? e.yaw : 0.0f;
    const float cy=std::cos(yaw),sy=std::sin(yaw);
    int made=0;
    const float base=std::isfinite(e.ground) ? (std::min)(e.ground,e.pos[1]) : e.pos[1];
    // A point inside the footprint (yaw-rotated) at height y + `lift`; `edge` scales how far toward the rim.
    auto at=[&](float edge,float y,float lift,float* p){
        const float u=rng.Range(-0.5f,0.5f)*fx*edge,w=rng.Range(-0.5f,0.5f)*fz*edge;
        p[0]=e.pos[0]+u*cy+w*sy;p[1]=y+lift;p[2]=e.pos[2]-u*sy+w*cy;
    };
    float p[3];
    for(int i=0;i<c.crack;++i) {
        at(1.0f,e.pos[1],rng.Range(0.0f,0.4f)*s,p);   // at the crack
        const float v[3]{rng.Range(-2.0f,2.0f),rng.Range(0.5f,2.5f),rng.Range(-2.0f,2.0f)};
        made+=pool.Spawn(l.crackPuff,p,v,rng,g*0.6f*s)>=0;
    }
    for(int i=0;i<c.dust;++i) {
        at(1.0f,base,0.15f*s,p);   // the whole footprint at ground level, rushing outward from its centre along the ground
        const float dx=p[0]-e.pos[0],dz=p[2]-e.pos[2],len=std::sqrt(dx*dx+dz*dz);
        const float t=rng.Range(0.0f,6.2831853f);
        const float ux=len>0.05f ? dx/len : std::cos(t),uz=len>0.05f ? dz/len : std::sin(t);
        const float out=rng.Range(2.0f,6.0f)*sp*0.6f*(0.5f+0.5f*(std::min)(s,6.0f)/6.0f);
        const float v[3]{ux*out,rng.Range(0.0f,0.4f),uz*out};
        made+=pool.Spawn(l.collapseDust,p,v,rng,g*s)>=0;
    }
    for(int i=0;i<c.plume;++i) {
        at(1.0f,base,0.2f*s,p);   // over the whole footprint on the ground too, drifting outward and barely up
        const float dx=p[0]-e.pos[0],dz=p[2]-e.pos[2],len=std::sqrt(dx*dx+dz*dz);
        const float t=rng.Range(0.0f,6.2831853f);
        const float ux=len>0.05f ? dx/len : std::cos(t),uz=len>0.05f ? dz/len : std::sin(t);
        const float out=rng.Range(1.0f,3.5f)*sp*0.6f;
        const float v[3]{ux*out,rng.Range(0.1f,0.8f),uz*out};
        made+=pool.Spawn(l.collapsePlume,p,v,rng,g*s*0.8f)>=0;
    }
    for(int i=0;i<c.chips;++i) {
        if(chips.Omit(static_cast<unsigned>(i))) {
            for(int k=0;k<5;++k)rng.Next();
            decor::Skip(pool,rng);
            continue;
        }
        at(0.9f,e.pos[1],0.3f,p);
        const float t=rng.Range(0.0f,6.2831853f),out=rng.Range(0.3f,0.9f),speed=rng.Range(5.0f,14.0f)*sp*0.7f;
        const float v[3]{std::cos(t)*out*speed,speed*std::sqrt(1.0f-out*out),std::sin(t)*out*speed};
        made+=pool.Spawn(l.chips,p,v,rng,1.0f)>=0;
    }
    return made;
}

// The collapse events' bounded queue (the caller locks): Push returns false when full (the event is dropped, counted by
// the caller), Take copies out and empties. Never writes past N.
template<std::size_t N>
struct CollapseQueue {
    CollapseEvent ev[N];std::size_t count=0;
    bool Push(const CollapseEvent& e) noexcept { if(count>=N)return false;ev[count++]=e;return true; }
    std::size_t Take(CollapseEvent* out) noexcept { const std::size_t n=count;for(std::size_t i=0;i<n;++i)out[i]=ev[i];count=0;return n; }
};

// The caller's lod: full within 60 m, falling with the distance (a puff far away covers as many pixels as several
// near ones) down to a fifth; halved again while the pool is more than three quarters full.
inline float LayerLod(float distance,int live,int budget) noexcept {
    float lod=distance>60.0f ? std::clamp(60.0f/distance,0.2f,1.0f) : 1.0f;
    if(budget>0 && live*4>budget*3)lod*=0.5f;
    return lod;
}

} // namespace crew::gpufx
