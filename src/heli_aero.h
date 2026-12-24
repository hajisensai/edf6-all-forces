// The stock helicopters the player flies, as the real rotorcraft they stand for (2026-11-30, the user: 「你要弄成那种根据机体
// 具体的速度和重量来吧，为什么是固定的值。还有不同机体的阻力之类的都不同吧」, the speeds 「全按真实数据」; the fixed
// wings' twin is aero.h). Each carries its prototype's public numbers (sea level, a mission weight; the stores the player
// loads weigh it on top, HeliMass), and every speed the flight uses (heli_wt.h) comes out of them, momentum theory's way:
//   induced  P_i = kappa W v_i, v_i from v_i^2 (V^2 + v_i^2) = v_h^4 (Glauert), v_h = sqrt(W / (2 rho A))
//   profile  P_0 = sigma Cd0 / 8 rho A (Omega R)^3 (1 + 4.65 mu^2), mu = V / (Omega R); the 4.65 mu^2 part is the rotor's
//            H-force (a drag along the motion, P_0h 4.65 V / (Omega R)^2)
//   parasite D = rho / 2 f V^2 (f the fuselage's equivalent flat-plate area), P = D V
//   the drive eta x its rating (the transmission's / engines' takeoff, the tail rotor and accessories taken by eta)
// The top speed is where the drive's power meets P_i + P_0 + D V, or the airframe's Vne. The masses, powers, rotors, tip
// speeds, solidities, Vne and sideward limits are public (manufacturer / Jane's / flight manual figures); f is the one
// number not published for most of them: each is in its class's range (light 0.5-1, attack 2.5-4, heavy tandem 7-10 m^2)
// at the value that levels it at its published top speed (tools/heli_aim_check.cpp prints what each gives). Pure
// arithmetic: offline tools use it as the plugin does.
//
// By height (2026-12-14, the user: 「不同高度环境的空阻不同吧」; atmosphere.h): every rho above is the air's at its height
// (the functions take an atmo::Air, sea level by default), and the drive is the lower of the transmission's rating and
// its engines' (`engine`) times atmosphere.h EngineLapse: a flat-rated drive (the Apache's 2 x 1890 shp through a 2828 shp
// transmission, the Little Bird's 650 shp through 425) keeps its rating up to where its engines fall under it. Thin
// air needs more induced power (v_h grows as 1/sqrt(rho)) for less profile and parasite drag, and the blades stall at
// kBladeLoad (C_T / sigma), so each craft's hover ceiling (HoverCeiling: out of ground effect, where the most it lifts
// is its weight) comes out of its own numbers. The flight (heli.cpp HeliPhysicsHook) weighs the stock lift by it
// (LiftShare): at the ceiling a full collective just holds it, above it sinks.
#pragma once
#include <cmath>
#include "atmosphere.h"

namespace crew {
namespace heliaero {

using atmo::Air;
constexpr float kG=9.80665f;
constexpr float kPi=3.14159265f;
constexpr float kKappa=1.15f;    // induced power factor (tip loss, non-uniform inflow)
constexpr float kCd0=0.011f;     // blade section profile drag
constexpr float kMu=4.65f;       // the profile power's advance-ratio rise (Bramwell)
constexpr float kHoverShare=0.9f;// the heaviest the model takes: hover needs at most this share of the drive (the stock lift
                                 // holds any weight up; a rotor at its limit would have nothing left to move it with)
constexpr float kBladeLoad=0.12f;// the most blade loading C_T / sigma a rotor holds in hover before its blades stall (Leishman,
                                 // Principles of Helicopter Aerodynamics §2: ~0.12 in practice)
constexpr float kKt=0.514444f;   // m/s a knot
constexpr float kShp=745.7f;     // W a shaft horsepower

struct Rotorcraft {
    const char* type;   // the real rotorcraft
    float mass;         // kg, a mission weight
    float power;        // W, the drive's takeoff rating (all engines, through the transmission)
    float eta;          // its share left for the rotor(s) (the tail rotor, accessories)
    float rotors;       // main rotors (a tandem: 2)
    float diameter;     // m, a main rotor's
    float tip;          // m/s, the main rotor's tip speed (Omega R)
    float solidity;     // a main rotor's blade area over its disk
    float flatPlate;    // m^2, the fuselage's equivalent flat-plate drag area f (see the top)
    float vne;          // m/s, never-exceed
    float sideLimit;    // m/s, its sideward / rearward flight limit
    float maxTilt;      // rad, the most the model tilts its disk (its pitch attitude limit in hard acceleration)
    float published;    // m/s, its published top speed in level flight (the check's target)
    float engine;       // W, its engines' takeoff rating (all; >= power: the drive takes at most `power`, see the top)
};

// The 506 class flying the N9 Eros (a light attack / scout helicopter): MD 530F / AH-6M Little Bird. Allison 250-C30
// (650 shp) through a 425 shp transmission, 5 blades 8.33 m, 492 rpm, chord 0.171 m; Vne 152 kt.
inline constexpr Rotorcraft kLittleBird{"MD 530F / AH-6M",1400.0f,317000.0f,0.88f,1.0f,8.33f,214.6f,0.0654f,0.55f,152.0f*kKt,35.0f*kKt,
                                        0.524f,152.0f*kKt,650.0f*kShp};
// The 409 Nereid (the attack helicopter): AH-64D Apache. 2 x T700-GE-701C (1,890 shp) through the 2,828 shp main
// transmission, 4 blades 14.63 m, 289 rpm, chord 0.533 m; max 158 kt, Vne 197 kt, 45 kt sideward / rearward.
inline constexpr Rotorcraft kApache{"AH-64D",8000.0f,2109000.0f,0.88f,1.0f,14.63f,221.0f,0.092f,3.6f,197.0f*kKt,45.0f*kKt,0.524f,
                                    158.0f*kKt,2.0f*1890.0f*kShp};
// The 506 class flying the Heron 602 (twice the Eros's lift, gatlings and missiles: a heavy gunship): Mi-24V. 2 x
// TV3-117 (2,200 shp), 5 blades 17.3 m, 240 rpm, chord 0.58 m; max 335 km/h.
inline constexpr Rotorcraft kHind{"Mi-24V",11100.0f,3280000.0f,0.88f,1.0f,17.3f,217.0f,0.107f,3.7f,340.0f/3.6f,30.0f*kKt,0.436f,
                                  335.0f/3.6f,3280000.0f};
// The 410 Brute (the heavy tandem gunship, 15 t): CH-47F Chinook. 2 x T55-GA-714A (4,733 shp) through the 7,500 shp
// drive, two 3-blade 18.29 m rotors, 225 rpm, chord 0.81 m, no tail rotor; max / Vne 170 kt.
inline constexpr Rotorcraft kChinook{"CH-47F",15000.0f,5593000.0f,0.95f,2.0f,18.29f,215.5f,0.0846f,9.2f,170.0f*kKt,35.0f*kKt,0.349f,
                                     170.0f*kKt,2.0f*4733.0f*kShp};

inline float Area(const Rotorcraft& r) noexcept { return r.rotors*kPi*0.25f*r.diameter*r.diameter; }
// The profile power in a hover (W).
inline float ProfileHover(const Rotorcraft& r,const Air& air=atmo::kSeaLevel) noexcept {
    return r.solidity*kCd0/8.0f*air.rho*Area(r)*r.tip*r.tip*r.tip;
}
// The induced velocity (m/s) at the forward speed `v` (m/s) holding `mass` kg up.
inline float Induced(const Rotorcraft& r,float v,float mass,const Air& air=atmo::kSeaLevel) noexcept {
    const float rho=air.rho>1.0e-6f ? air.rho : 1.0e-6f;
    const float vh2=mass*kG/(2.0f*rho*Area(r)),v2=v*v;
    return std::sqrt(std::fmax(0.5f*(-v2+std::sqrt(v2*v2+4.0f*vh2*vh2)),0.0f));
}
// The rotor's power (W) at `v` holding `mass` up: induced and profile (the H-force's part included).
inline float RotorPower(const Rotorcraft& r,float v,float mass,const Air& air=atmo::kSeaLevel) noexcept {
    const float mu=v/r.tip;
    return kKappa*mass*kG*Induced(r,v,mass,air)+ProfileHover(r,air)*(1.0f+kMu*mu*mu);
}
// The power (W) the drive gives the rotor(s) in `air`: its rating, or its engines' lapsed under it (see the top).
inline float Available(const Rotorcraft& r,const Air& air=atmo::kSeaLevel) noexcept {
    const float engines=(r.engine>r.power ? r.engine : r.power)*air.engine;
    return r.eta*(engines<r.power ? engines : r.power);
}
// The mass (kg) the model flies for stores weighing it `heavy` times: at most the weight its drive hovers with
// kHoverShare of its power at sea level (bisected; momentum theory's hover power rises as the weight^1.5). Sea level's
// on purpose: what it carries does not change with its height; how high it can hover with it does (HoverCeiling).
inline float Mass(const Rotorcraft& r,float heavy) noexcept {
    const float want=r.mass*(heavy>1.0f && std::isfinite(heavy) ? heavy : 1.0f),cap=kHoverShare*Available(r);
    if(RotorPower(r,0.0f,want)<=cap)return want;
    float lo=0.0f,hi=want;
    for(int i=0;i<40;++i){const float mid=0.5f*(lo+hi);(RotorPower(r,0.0f,mid)<=cap ? lo : hi)=mid;}
    return lo;
}
// The drags (N) along the motion at `v` m/s: the fuselage's (f, or `area` for another axis) and the rotor's H-force.
inline float Parasite(float area,float v,const Air& air=atmo::kSeaLevel) noexcept { return 0.5f*air.rho*area*v*v; }
inline float HForce(const Rotorcraft& r,float v,const Air& air=atmo::kSeaLevel) noexcept {
    return ProfileHover(r,air)*kMu*std::fabs(v)/(r.tip*r.tip);
}
// The power (W) left to push it along at `v` against the drags (the fuselage's and the H-force: the profile power's
// 4.65 mu^2 is that push's work, so it is not taken here), climbing `vy` m/s, its mass `mass`.
inline float Spare(const Rotorcraft& r,float v,float vy,float mass,const Air& air=atmo::kSeaLevel) noexcept {
    return Available(r,air)-kKappa*mass*kG*Induced(r,v,mass,air)-ProfileHover(r,air)-mass*kG*vy;
}
// The power the flight needs level at `v` (W) and the speed it levels at (m/s; power meets need, at most Vne).
inline float Required(const Rotorcraft& r,float v,float mass,const Air& air=atmo::kSeaLevel) noexcept {
    return RotorPower(r,v,mass,air)+Parasite(r.flatPlate,v,air)*v;
}
// (0 where it cannot hold level at any speed: over its blades' limit, or its power's at its best speed; above its hover
// ceiling it still flies level from its best speed up, Required's bucket.)
inline float TopSpeed(const Rotorcraft& r,float heavy,const Air& air=atmo::kSeaLevel) noexcept {
    const float m=Mass(r,heavy),have=Available(r,air);
    if(m*kG>air.rho*Area(r)*r.tip*r.tip*r.solidity*kBladeLoad)return 0.0f;
    if(Required(r,r.vne,m,air)<=have)return r.vne;
    float lo=0.0f,least=Required(r,0.0f,m,air);
    for(int i=1;i<=24;++i) {
        const float v=r.vne*static_cast<float>(i)/24.0f,need=Required(r,v,m,air);
        if(need<least){least=need;lo=v;}
    }
    if(least>have)return 0.0f;
    float hi=r.vne;
    for(int i=0;i<40;++i){const float mid=0.5f*(lo+hi);(Required(r,mid,m,air)<=have ? lo : hi)=mid;}
    return lo;
}

// ---- Height ----
// kg: the most its rotor(s) hover out of ground effect in `air`: the lower of what the drive's power lifts
// (kappa (m g)^1.5 / sqrt(2 rho A) + P_0 = Available) and what the blades hold (rho A (Omega R)^2 sigma kBladeLoad).
inline float HoverMost(const Rotorcraft& r,const Air& air) noexcept {
    const float spare=Available(r,air)-ProfileHover(r,air);
    if(!(spare>0.0f) || !(air.rho>0.0f))return 0.0f;
    const float thrust=std::pow(spare*std::sqrt(2.0f*air.rho*Area(r))/kKappa,2.0f/3.0f);
    const float blades=air.rho*Area(r)*r.tip*r.tip*r.solidity*kBladeLoad;
    return (thrust<blades ? thrust : blades)/kG;
}
// kg: the most it holds up in level flight at `v` m/s in `air`: the mass whose Required is all the drive gives
// (bisected; in forward flight the induced power falls, so above its hover ceiling it still flies level: its service
// ceiling is higher), at most what the blades hold. HoverMost at v = 0.
inline float LiftMost(const Rotorcraft& r,const Air& air,float v) noexcept {
    v=std::fabs(v)<r.vne ? std::fabs(v) : r.vne;
    if(v<0.5f)return HoverMost(r,air);
    const float have=Available(r,air),blades=air.rho*Area(r)*r.tip*r.tip*r.solidity*kBladeLoad/kG;
    if(!(have>0.0f) || !(blades>0.0f) || Required(r,v,0.0f,air)>=have)return 0.0f;
    float lo=0.0f,hi=blades;
    if(Required(r,v,hi,air)<=have)return hi;
    for(int i=0;i<32;++i){const float mid=0.5f*(lo+hi);(Required(r,v,mid,air)<=have ? lo : hi)=mid;}
    return lo;
}
// m: its hover ceiling out of ground effect with stores weighing it `heavy` times (Mass): where HoverMost is its mass.
inline float HoverCeiling(const Rotorcraft& r,float heavy=1.0f) noexcept {
    const float m=Mass(r,heavy);
    float lo=0.0f,hi=20000.0f;
    if(HoverMost(r,atmo::At(lo))<m)return 0.0f;
    for(int i=0;i<30;++i){const float mid=0.5f*(lo+hi);(HoverMost(r,atmo::At(mid))>=m ? lo : hi)=mid;}
    return lo;
}
// The most it holds up at its best speed in `air` (LiftMost over 0..Vne).
inline float LiftBest(const Rotorcraft& r,const Air& air) noexcept {
    float best=0.0f;
    for(int i=0;i<=24;++i){const float m=LiftMost(r,air,r.vne*static_cast<float>(i)/24.0f);if(m>best)best=m;}
    return best;
}
// m: the highest it holds level at all (at its best speed): its ceiling in forward flight.
inline float FlightCeiling(const Rotorcraft& r,float heavy=1.0f) noexcept {
    const float m=Mass(r,heavy);
    float lo=0.0f,hi=20000.0f;
    if(LiftBest(r,atmo::At(lo))<m)return 0.0f;
    for(int i=0;i<30;++i){const float mid=0.5f*(lo+hi);(LiftBest(r,atmo::At(mid))>=m ? lo : hi)=mid;}
    return lo;
}
// Its lift to spare over its weight in `air` at `v` m/s as a share of its hover's at sea level: (LiftMost / m - 1) here
// over (HoverMost / m - 1) there, at most 1 (the stock lift at sea level is never raised), 0 where the most it holds is
// its weight (its hover ceiling at v = 0), < 0 above. heli.cpp weighs the stock lift's excess over the hover by it.
inline float LiftShare(const Rotorcraft& r,float heavy,const Air& air,float v=0.0f) noexcept {
    const float m=Mass(r,heavy);
    if(!(m>0.0f))return 1.0f;
    const float sea=HoverMost(r,atmo::kSeaLevel)/m-1.0f,here=LiftMost(r,air,v)/m-1.0f;
    if(!(sea>1.0e-4f))return 1.0f;
    const float share=here/sea;
    return share<1.0f ? share : 1.0f;
}

}  // namespace heliaero
}  // namespace crew
