// GPU particle effects (src/gpufx): the moving bodies that stir the air (gpufx_disturb.h), gathered on the game thread
// once a tick (gpufx.cpp TickNative) from what the game keeps: every object of every team (the team manager's walk
// 0x5E0C80, team_walk.h: this machine's and the remote players, every NPC, vehicle and aircraft, a support's, team 5's
// unmanned ones, the enemies lockable or not) within the reach of the player, and the local player's soldier. Their velocity is their position's change since the last gather (one rule for every class: no class's own
// velocity field is trusted); their shape is their class's (gravity.h IsA, heli.h / plugin_body.h): a soldier a standing
// capsule, a vehicle a capsule along its length, a jet its fuselage and its wing, a helicopter its rotor's downwash.
// Pure local visuals: nothing goes over the network (each machine gathers what it sees).
#pragma once
#include "gpufx_gpusim.h"
#include "gpufx_decoration.h"
#include <algorithm>
#include <cmath>

namespace crew::gpufx { struct JetWashDescs; }

namespace crew::gpufx::air {

// The body classes the shapes are made for.
enum class Body : int { soldier=0, creature, giant, vehicle, jet, heli };

struct BodyPose {
    Body body=Body::soldier;
    float pos[3]{};        // the object's origin (its feet / its hull's base)
    float right[3]{1.0f,0.0f,0.0f},up[3]{0.0f,1.0f,0.0f},fwd[3]{0.0f,0.0f,1.0f};
    float vel[3]{};        // m/s
    float radius=0.4f;     // m: its girth (creature: its cling sphere; vehicle: from its mass)
    float rotorRadius=7.0f,rotorWash=0.0f;  // rotor disc (m), induced flow (m/s), zero for a parked rotor
    float ground=-1.0f;    // heli: metres from the rotor down to the ground (-1: none within reach)
};

// The disturbers of one body (1 or 2: a jet's fuselage and wing, a helicopter's rotor and fuselage) into `out`; how many.
// The sizes are the class's (a soldier 0.35 m round and 1.8 m tall, a jet 14 m long with a 12 m wing, a helicopter's
// wash from its actual rotor speed and class radius); the per-object ones are the creature's cling sphere and the vehicle's mass.
constexpr int kMostPerBody=2;
namespace detail {
inline int MakeShapes(const BodyPose& b,Disturber* out) noexcept {
    auto along=[](const float* o,const float* d,float s,float* r) noexcept { for(int i=0;i<3;++i)r[i]=o[i]+d[i]*s; };
    float c[3],a[3],e[3];
    switch(b.body) {
    case Body::soldier:
        along(b.pos,b.up,0.35f,a);along(b.pos,b.up,1.45f,e);
        out[0]=MakeCapsule(a,e,0.35f,b.vel);
        return 1;
    case Body::creature: {
        const float r=std::clamp(b.radius,0.5f,20.0f)*0.6f;
        along(b.pos,b.up,r,c);along(c,b.fwd,-r,a);along(c,b.fwd,r,e);
        out[0]=MakeCapsule(a,e,r,b.vel);
        return 1;
    }
    case Body::giant: {
        const float r=std::clamp(b.radius,1.0f,12.0f);
        along(b.pos,b.up,r,a);along(b.pos,b.up,3.0f*r,e);
        out[0]=MakeCapsule(a,e,r,b.vel);
        return 1;
    }
    case Body::vehicle: {
        const float r=std::clamp(b.radius,1.0f,8.0f);
        along(b.pos,b.up,r,c);along(c,b.fwd,-1.4f*r,a);along(c,b.fwd,1.4f*r,e);
        out[0]=MakeCapsule(a,e,r,b.vel);
        return 1;
    }
    case Body::jet: {
        // The fuselage along its flight (its nose when slow), the wing across it: the wing's tips trail the vortices.
        const float speed=std::sqrt(b.vel[0]*b.vel[0]+b.vel[1]*b.vel[1]+b.vel[2]*b.vel[2]);
        float dir[3];
        for(int i=0;i<3;++i)dir[i]=speed>5.0f ? b.vel[i]/speed : b.fwd[i];
        along(b.pos,dir,-7.0f,a);along(b.pos,dir,7.0f,e);
        out[0]=MakeCapsule(a,e,1.2f,b.vel);
        along(b.pos,b.right,-6.0f,a);along(b.pos,b.right,6.0f,e);
        out[1]=MakeCapsule(a,e,0.5f,b.vel);
        return 2;
    }
    case Body::heli: {
        along(b.pos,b.up,1.5f,c);along(c,b.fwd,-6.0f,a);along(c,b.fwd,6.0f,e);
        out[0]=MakeCapsule(a,e,1.5f,b.vel);
        if(!(b.rotorWash>0.0f))return 1;
        along(b.pos,b.up,3.5f,c);
        const float down[3]{-b.up[0],-b.up[1],-b.up[2]};
        // Past 170 m (3 of the column's e-foldings) the ground is out of its reach (its wall jet exp(-H / 3R): nil).
        out[1]=MakeRotor(c,down,b.rotorRadius,b.rotorWash,b.ground>0.0f ? (std::min)(b.ground,170.0f) : 170.0f,b.vel);
        return 2;
    }
    }
    return 0;
}
}  // namespace detail
// The usable ones only (a shape refused by FinishDisturber, a field not finite, takes no place).
inline int ShapeOf(const BodyPose& b,Disturber* out) noexcept {
    Disturber made[kMostPerBody];
    const int n=detail::MakeShapes(b,made);
    int kept=0;
    for(int i=0;i<n;++i)if(Usable(made[i]))out[kept++]=made[i];
    return kept;
}

// Game thread: the bodies near `eye` (at most `most`, the nearest; every one within kReach) into `out`; how many. `now`
// the particle clock (s: the velocities' time base).
constexpr float kReach=1500.0f;
int Gather(const float eye[3],float now,Disturber* out,int most,const float* other=nullptr,const void** owners=nullptr) noexcept;
// Game thread, before the next Gather. Use the same GPU descriptors as the engine wash,
// but never occupy or overwrite a hot contact in the engine's merge table.
int SpawnContacts(SlotPool<kGpuParticles>& pool,const JetWashDescs& desc,Rng& rng,float dt,float lod,
                  const decor::Views& views={}) noexcept;
void Reset() noexcept;   // a new mission: no velocity carried over

}  // namespace crew::gpufx::air
