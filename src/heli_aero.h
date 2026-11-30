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
#pragma once
#include <cmath>

namespace crew {
namespace heliaero {

constexpr float kRho=1.225f;     // kg/m^3, sea level
constexpr float kG=9.80665f;
constexpr float kPi=3.14159265f;
constexpr float kKappa=1.15f;    // induced power factor (tip loss, non-uniform inflow)
constexpr float kCd0=0.011f;     // blade section profile drag
constexpr float kMu=4.65f;       // the profile power's advance-ratio rise (Bramwell)
constexpr float kHoverShare=0.9f;// the heaviest the model takes: hover needs at most this share of the drive (the stock lift
                                 // holds any weight up; a rotor at its limit would have nothing left to move it with)
constexpr float kKt=0.514444f;   // m/s a knot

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
};

// The 506 class flying the N9 Eros (a light attack / scout helicopter): MD 530F / AH-6M Little Bird. Allison 250-C30
// (650 shp) through a 425 shp transmission, 5 blades 8.33 m, 492 rpm, chord 0.171 m; Vne 152 kt.
inline constexpr Rotorcraft kLittleBird{"MD 530F / AH-6M",1400.0f,317000.0f,0.88f,1.0f,8.33f,214.6f,0.0654f,0.55f,152.0f*kKt,35.0f*kKt,
                                        0.524f,152.0f*kKt};
// The 409 Nereid (the attack helicopter): AH-64D Apache. 2 x T700-GE-701C through the 2,828 shp main transmission, 4
// blades 14.63 m, 289 rpm, chord 0.533 m; max 158 kt, Vne 197 kt, 45 kt sideward / rearward.
inline constexpr Rotorcraft kApache{"AH-64D",8000.0f,2109000.0f,0.88f,1.0f,14.63f,221.0f,0.092f,3.6f,197.0f*kKt,45.0f*kKt,0.524f,
                                    158.0f*kKt};
// The 506 class flying the Heron 602 (twice the Eros's lift, gatlings and missiles: a heavy gunship): Mi-24V. 2 x
// TV3-117 (2,200 shp), 5 blades 17.3 m, 240 rpm, chord 0.58 m; max 335 km/h.
inline constexpr Rotorcraft kHind{"Mi-24V",11100.0f,3280000.0f,0.88f,1.0f,17.3f,217.0f,0.107f,3.7f,340.0f/3.6f,30.0f*kKt,0.436f,
                                  335.0f/3.6f};
// The 410 Brute (the heavy tandem gunship, 15 t): CH-47F Chinook. 2 x T55-GA-714A through the 7,500 shp drive, two
// 3-blade 18.29 m rotors, 225 rpm, chord 0.81 m, no tail rotor; max / Vne 170 kt.
inline constexpr Rotorcraft kChinook{"CH-47F",15000.0f,5593000.0f,0.95f,2.0f,18.29f,215.5f,0.0846f,9.2f,170.0f*kKt,35.0f*kKt,0.349f,
                                     170.0f*kKt};

inline float Area(const Rotorcraft& r) noexcept { return r.rotors*kPi*0.25f*r.diameter*r.diameter; }
// The profile power in a hover (W).
inline float ProfileHover(const Rotorcraft& r) noexcept { return r.solidity*kCd0/8.0f*kRho*Area(r)*r.tip*r.tip*r.tip; }
// The induced velocity (m/s) at the forward speed `v` (m/s) holding `mass` kg up.
inline float Induced(const Rotorcraft& r,float v,float mass) noexcept {
    const float vh2=mass*kG/(2.0f*kRho*Area(r)),v2=v*v;
    return std::sqrt(std::fmax(0.5f*(-v2+std::sqrt(v2*v2+4.0f*vh2*vh2)),0.0f));
}
// The rotor's power (W) at `v` holding `mass` up: induced and profile (the H-force's part included).
inline float RotorPower(const Rotorcraft& r,float v,float mass) noexcept {
    const float mu=v/r.tip;
    return kKappa*mass*kG*Induced(r,v,mass)+ProfileHover(r)*(1.0f+kMu*mu*mu);
}
inline float Available(const Rotorcraft& r) noexcept { return r.power*r.eta; }
// The mass (kg) the model flies for stores weighing it `heavy` times: at most the weight its drive hovers with
// kHoverShare of its power (bisected; momentum theory's hover power rises as the weight^1.5).
inline float Mass(const Rotorcraft& r,float heavy) noexcept {
    const float want=r.mass*(heavy>1.0f && std::isfinite(heavy) ? heavy : 1.0f),cap=kHoverShare*Available(r);
    if(RotorPower(r,0.0f,want)<=cap)return want;
    float lo=0.0f,hi=want;
    for(int i=0;i<40;++i){const float mid=0.5f*(lo+hi);(RotorPower(r,0.0f,mid)<=cap ? lo : hi)=mid;}
    return lo;
}
// The drags (N) along the motion at `v` m/s: the fuselage's (f, or `area` for another axis) and the rotor's H-force.
inline float Parasite(float area,float v) noexcept { return 0.5f*kRho*area*v*v; }
inline float HForce(const Rotorcraft& r,float v) noexcept { return ProfileHover(r)*kMu*std::fabs(v)/(r.tip*r.tip); }
// The power (W) left to push it along at `v` against the drags (the fuselage's and the H-force: the profile power's
// 4.65 mu^2 is that push's work, so it is not taken here), climbing `vy` m/s, its mass `mass`.
inline float Spare(const Rotorcraft& r,float v,float vy,float mass) noexcept {
    return Available(r)-kKappa*mass*kG*Induced(r,v,mass)-ProfileHover(r)-mass*kG*vy;
}
// The power the flight needs level at `v` (W) and the speed it levels at (m/s; power meets need, at most Vne).
inline float Required(const Rotorcraft& r,float v,float mass) noexcept {
    return RotorPower(r,v,mass)+Parasite(r.flatPlate,v)*v;
}
inline float TopSpeed(const Rotorcraft& r,float heavy) noexcept {
    const float m=Mass(r,heavy);
    if(Required(r,r.vne,m)<=Available(r))return r.vne;
    float lo=0.0f,hi=r.vne;
    for(int i=0;i<40;++i){const float mid=0.5f*(lo+hi);(Required(r,mid,m)<=Available(r) ? lo : hi)=mid;}
    return lo;
}

}  // namespace heliaero
}  // namespace crew
