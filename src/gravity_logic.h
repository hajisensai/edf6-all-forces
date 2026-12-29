// The gravity operations, the pure part (no game, no Windows: tools/gravity_check.cpp includes it alone). gravity.cpp moves
// the game's objects with it; the gravity gun (gravitygun.cpp) and anything else that grabs, holds or throws goes through
// gravity.h (docs/re/gravity-re.md). World metres, seconds, kg, y up.
//  - Hold: a velocity-level spring onto a goal point (the goal's own motion fed forward), its speed capped by the mass: a
//    light thing snaps to the goal, a heavy one is dragged there, past kMostLiftKg not at all (HoldVelocity).
//  - Throw: the speed falls with the mass's fourth root (ThrowSpeed): a heavier throw flies slower but carries more energy,
//    so what it deals grows with its mass and its speed together (the user, 2026-10-20: 「根据速度和质量造成伤害」).
//  - Impact: what a thrown thing loses in a frame beyond its gravity, or the speed it lands with (Flight::Step); its damage is
//    the rams' formula (vehicleram.h ram::Damage: 1/2 m dv^2 at 287 kJ a point) times the ini's GravityDamage.
//  - Mass: the physics' own for a rigid body or a ragdoll; estimates for the characters the game moves without one
//    (docs/re/gravity-re.md §4: an insect's collision sphere, the families' fixed weights), CharacterKg.
#pragma once
#include "vehicleram.h"
#include <cmath>
#include <cstdint>

namespace gravmath {
// A pressure field has no ray hit. In that case use the heaviest dynamic
// part for position and velocity. A real hit wins even on a lighter part.
struct RagdollAnchor {
    static constexpr std::uint32_t none=0xFFFFFFu;
    std::uint32_t hit,body=none;
    float largest=0.f;
    explicit RagdollAnchor(std::uint32_t requested) noexcept:hit(requested){}
    void Consider(std::uint32_t id,float kg) noexcept {
        if((id&none)==none || !(kg>0.f) || !std::isfinite(kg))return;
        // A reused slot cannot supply a missing hit, even as a fallback.
        if(id!=hit && (id&none)==(hit&none))return;
        if(id==hit || ((body==none || body!=hit) && kg>largest)) {
            body=id;
            largest=kg;
        }
    }
};
constexpr float kWorldGravity=14.7f;    // m/s^2: EDF.dll's hknp world (1.5 g, docs/re/gravity-re.md §2)
// Hold (HoldVelocity):
constexpr float kHoldTau=0.12f;         // s: the spring's time to close the gap by e (a critically damped feel at 60 fps)
constexpr float kHoldMostSpeed=60.0f;   // m/s: the fastest a light thing is carried
constexpr float kHoldRefKg=2000.0f;     // a thing up to this heavy is carried at full speed
constexpr float kMostLiftKg=60000.0f;   // a heavier thing is not moved at all (a tank of 40 t still is, slowly)
constexpr float kHoldLeastSpeed=4.0f;   // m/s: the cap's floor for anything liftable
// Throw (ThrowSpeed):
constexpr float kThrowRefKg=2000.0f;    // a thing this heavy leaves at the base speed
constexpr float kThrowLeast=12.0f,kThrowMost=90.0f;   // m/s
// Impact (Flight):
constexpr float kImpactLeastDv=6.0f;    // m/s lost in a frame beyond gravity: less is a scrape, not a blow
constexpr float kImpactGapS=0.3f;       // a thing's next impact counts this long after its last at the soonest
constexpr float kFlightMostS=8.0f;      // a throw is followed this long at most
constexpr float kRestSpeed=2.0f,kRestS=0.6f;   // slower than this for this long: it has come to rest, no longer followed
constexpr float kMostStepS=0.1f;        // a longer step (a pause, a load) starts the flight's readings over

inline float Len(const float* v) noexcept { return std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]); }
inline float Clamp(float x,float lo,float hi) noexcept { return x<lo ? lo : x>hi ? hi : x; }

// The fastest a thing of `kg` is carried (m/s): full speed up to kHoldRefKg, then falling with the square root of the mass;
// 0 past kMostLiftKg (or without a mass).
inline float HoldCap(float kg) noexcept {
    if(!(kg>0.0f) || kg>kMostLiftKg)return 0.0f;
    if(kg<=kHoldRefKg)return kHoldMostSpeed;
    const float cap=kHoldMostSpeed*std::sqrt(kHoldRefKg/kg);
    return cap<kHoldLeastSpeed ? kHoldLeastSpeed : cap;
}

// One frame of the hold: the velocity that brings a thing at `at` toward `goal` (moving at `goalVel`) in kHoldTau, capped at
// HoldCap(kg) (the goal's own motion inside the cap: a carried thing keeps pace with its carrier). `out` is the velocity to
// set; false (and `out` zero) when nothing that heavy can be carried.
inline bool HoldVelocity(const float* at,const float* goal,const float* goalVel,float kg,float* out) noexcept {
    const float cap=HoldCap(kg);
    out[0]=out[1]=out[2]=0.0f;
    if(!(cap>0.0f))return false;
    float v[3];
    for(int k=0;k<3;++k)v[k]=(goal[k]-at[k])/kHoldTau+(goalVel ? goalVel[k] : 0.0f);
    const float s=Len(v);
    const float f=s>cap ? cap/s : 1.0f;
    for(int k=0;k<3;++k)out[k]=v[k]*f;
    return std::isfinite(out[0]+out[1]+out[2]);
}

// The speed a throw of `base` m/s gives a thing of `kg` (m/s): base x (kThrowRefKg / kg)^(1/4), within kThrowLeast ..
// kThrowMost and never above `base` x 2. Its energy 1/2 m v^2 then grows with the root of the mass: a car thrown hits harder
// than an ant though it flies slower.
inline float ThrowSpeed(float kg,float base) noexcept {
    if(!(kg>0.0f) || !(base>0.0f))return 0.0f;
    const float v=base*std::pow(kThrowRefKg/kg,0.25f);
    const float hi=base*2.0f<kThrowMost ? base*2.0f : kThrowMost;
    return Clamp(v,kThrowLeast<hi ? kThrowLeast : hi,hi);
}

// The damage of an impact (or a contact) of a thing of `kg` at `dv` m/s, the ini's scale applied (vehicleram.h).
inline float ImpactDamage(float kg,float dv,float scale) noexcept { return ram::Damage(kg,dv,1.0f,scale); }

// A thrown thing followed frame by frame for its impacts.
struct Flight {
    float prev[3]{};
    bool have=false;      // prev is a reading of the last step
    bool airborne=false;  // the last step's landed flag was off
    float age=0.0f,still=0.0f,sinceHit=kImpactGapS;
    // One step of `dt` s with the thing's velocity `vel` and its landed flag (characters: on the ground now; a rigid body:
    // false). Returns the speed lost in an impact this step (0: none): the drop of velocity beyond what gravity explains
    // (|prev - vel| less g dt twice over, the gravity of the families that fall faster), or the speed it was falling with
    // when it lands. `done` is set when the flight is over (at rest, or followed kFlightMostS).
    float Step(const float* vel,bool landed,float dt,bool* done) noexcept {
        *done=false;
        if(!(dt>0.0f) || dt>kMostStepS || !std::isfinite(vel[0]+vel[1]+vel[2])) {
            have=false;
            return 0.0f;
        }
        age+=dt;sinceHit+=dt;
        float dv=0.0f;
        if(have) {
            const float d[3]={prev[0]-vel[0],prev[1]-vel[1],prev[2]-vel[2]};
            dv=Len(d)-2.0f*kWorldGravity*dt;
            if(landed && airborne) {   // a character's landing: its fall (and its drive) stopped at once
                const float fell=Len(prev);
                if(fell>dv)dv=fell;
            }
        }
        for(int k=0;k<3;++k)prev[k]=vel[k];
        have=true;
        airborne=!landed;
        still=Len(vel)<kRestSpeed ? still+dt : 0.0f;
        if(still>=kRestS || age>=kFlightMostS)*done=true;
        if(dv<kImpactLeastDv || sinceHit<kImpactGapS)return 0.0f;
        sinceHit=0.0f;
        return dv;
    }
};

// The characters' weights where the game keeps none (docs/re/gravity-re.md §4). An insect / berserker: its collision sphere's
// radius (its cling controller's, from its SGO) at kClingDensity (a sphere round a leggy body is mostly air: a giant ant of
// r 1.5 m comes to about 2 t). The walkers' are fixed per family (the game's own capsule mass is 100 for every humanoid
// and monster alike, which tells nothing): a colonist (EDF5's Primer infantry, three times a man's height) 1.5 t, a
// kaiju (Monster501/504) past kMostLiftKg. A human is not here: its body has a mass, its weapons included (soldier_mass.h).
constexpr float kClingDensity=150.0f;   // kg/m^3 of the bounding sphere (L: a feel, docs/re/gravity-re.md §4)
constexpr float kPi=3.14159265f;
inline float ClingKg(float radius) noexcept {
    if(!(radius>0.05f) || !std::isfinite(radius))return 1000.0f;
    const float r=radius>20.0f ? 20.0f : radius;
    return kClingDensity*4.0f/3.0f*kPi*r*r*r;
}
enum class Family : int { insect, humanoid, humanoidBoss, monster, human, berserker, walker };
inline float FamilyKg(Family f,float clingRadius) noexcept {
    switch(f) {
    case Family::insect:
    case Family::berserker:return ClingKg(clingRadius);
    case Family::humanoid:return 1500.0f;
    case Family::humanoidBoss:return 3000.0f;
    case Family::monster:return 2.0e6f;      // a kaiju: past kMostLiftKg, never lifted
    case Family::human:return 0.0f;          // soldier_mass.h SoldierKg
    case Family::walker:return 2000.0f;      // the other walking characters (mermen, flying dinos, squids)
    }
    return 1000.0f;
}
// What a radial (gravity.h Radial) moves round its point: a mask of these (the wire carries it: gravity_net_protocol.h).
//  - enemies: the live enemies of the caller's side, by their lock points (heli.h VisitEnemiesOf), as every radial did
//    before the mask (the default);
//  - corpses: any side's dead character still in the scene (+0x2E8 set, its ragdoll on), but never a player's;
//  - vehicles: any side's vehicle (a wreck too) with no live rider who is not the caller's enemy (a friend inside, the
//    caller's own vehicle, a player's: left alone).
// A live friend on foot is never in a radial; neither is anything past kMostLiftKg (gravity.cpp: HoldCap 0, never moved).
// The black hole call (blackhole.cpp) pulls all three, the Small Magic singularity's 「everything in range」.
constexpr unsigned char kRadialEnemies=1,kRadialCorpses=2,kRadialVehicles=4;
constexpr unsigned char kRadialAll=kRadialEnemies|kRadialCorpses|kRadialVehicles;
constexpr bool RadialMaskOk(unsigned char mask) noexcept { return mask!=0 && (mask&~kRadialAll)==0; }
// The team walk is needed (corpses or vehicles asked for); the enemies come from the lock points alone.
constexpr bool RadialWalksTeams(unsigned char mask) noexcept { return (mask&(kRadialCorpses|kRadialVehicles))!=0; }
// An object of the team walk (gravity.cpp RadialWalk), as read: a vehicle (VehicleBase), dead (+0x2E8), a player's
// character (any machine's), a live rider aboard who is not an enemy of the caller (vehicles only).
struct RadialSeen { bool vehicle=false,dead=false,player=false,friendAboard=false; };
// Whether the team walk takes it into a radial of `mask` (its live enemies are the lock points', never the walk's).
constexpr bool RadialWalkTakes(unsigned char mask,const RadialSeen& s) noexcept {
    if(!RadialMaskOk(mask) || s.player)return false;
    if(s.vehicle)return (mask&kRadialVehicles)!=0 && !s.friendAboard;
    return s.dead && (mask&kRadialCorpses)!=0;
}
// Where a candidate `d` metres off the centre goes in a radial's list of `n` of at most `most` (`dist` their distances):
// n while there is room, else the farthest's slot when it is nearer than that one, else -1 (the nearest `most` kept).
inline int RadialSlot(const float* dist,int n,int most,float d) noexcept {
    if(n<most)return n;
    int worst=-1;
    for(int i=0;i<n;++i)if(worst<0 || dist[i]>dist[worst])worst=i;
    return worst>=0 && d<dist[worst] ? worst : -1;
}

// One radial's velocity for a thing `rel` off its centre moving at `vel` (gravity.h Radial: `speed` m/s along the line from
// the centre at the centre, `radius` its reach), into `out`; false (and `out` zero) when nothing that heavy is moved.
//  - A push (speed > 0) adds speed*(1 - d/radius) outward to what it has (a fling: it flies on, its own motion kept).
//  - A pull (speed < 0) sets the velocity: inward at |speed| times kPullEdgeShare at the edge rising to all of it at the
//    centre, capped by HoldCap(kg) and by what closes the distance in kPullSettleS (it slows into the centre and stays
//    there, never overshooting between pulses), plus what it had across the line, at most kPullSwirl of the inflow (a
//    swirl). Its old speed along the line is dropped: an additive pull fed every pulse, never taken away, built up past
//    the centre and flung things out of the reach before the burst (the feedback 2026-11-30 「黑洞吸人的时候好像会把怪
//    丢出去，没爆炸的时候」); a blast's knock in the core is taken back by the next pulse the same way.
constexpr float kPullEdgeShare=0.3f;   // of a pull's speed at its edge (a thing caught there is drawn in, not stopped)
constexpr float kPullSettleS=0.25f;    // s: a pull never asks more than the distance over this (> a pulse's gap: no overshoot)
constexpr float kPullSwirl=0.4f;       // a pulled thing's sideways motion kept, at most this share of its inflow
inline bool RadialVelocity(const float* rel,const float* vel,float radius,float speed,float kg,float* out) noexcept {
    out[0]=out[1]=out[2]=0.0f;
    const float cap=HoldCap(kg);
    if(!(cap>0.0f) || !(radius>0.0f) || !std::isfinite(speed))return false;
    const float len=Len(rel);
    const float u=Clamp(len/radius,0.0f,1.0f);
    if(speed>=0.0f) {
        float d[3]={0.0f,1.0f,0.0f};
        if(len>=1e-3f)for(int k=0;k<3;++k)d[k]=rel[k]/len;
        for(int k=0;k<3;++k)out[k]=vel[k]+d[k]*speed*(1.0f-u);
        return std::isfinite(out[0]+out[1]+out[2]);
    }
    if(len<1e-3f)return true;   // at the centre: held there
    float n[3];
    for(int k=0;k<3;++k)n[k]=-rel[k]/len;
    float in=-speed*(kPullEdgeShare+(1.0f-kPullEdgeShare)*(1.0f-u));
    in=in<cap ? in : cap;
    in=in<len/kPullSettleS ? in : len/kPullSettleS;
    const float along=vel[0]*n[0]+vel[1]*n[1]+vel[2]*n[2];
    float side[3];
    for(int k=0;k<3;++k)side[k]=vel[k]-along*n[k];
    const float s=Len(side),most=kPullSwirl*in;
    const float f=s>most ? most/s : 1.0f;
    for(int k=0;k<3;++k)out[k]=n[k]*in+side[k]*f;
    return std::isfinite(out[0]+out[1]+out[2]);
}
}  // namespace gravmath
