// The player's fixed wings as the real aircraft they stand for (2026-11-30, the user: 「根据机体具体的速度和重量来」「不同
// 机体的阻力之类的都不同」「全按真实数据」). Each airframe carries its prototype's own numbers (sea level, a combat weight:
// about half its fuel and no stores; the stores the player loads are playerjet.cpp's burden on top), and every speed the
// flight uses comes out of them, War Thunder's way:
//   lift   L = q S CL, at most q S CLmax and the airframe's g limit; q = rho v^2 / 2 (rho the air's at its height)
//   drag   D = q S (Cd0 + wave(M) + CL^2 / (pi e AR)): the parasitic, the transonic rise from Mcrit (Lock's: up to `wave` by
//          M 1.05, held above), the induced
//   thrust a jet's: idle..military..afterburner by the lever, times 1 + lapse x M (a low-bypass engine gains a little with
//          the ram, a high-bypass one loses); a turboprop's: eta P / v (at most its static thrust, P eta / kPropStatic)
//   Vne    the airframe's never-exceed speed: the flight does not go past it (playerjet.cpp Air clamps there)
// So the F-16 levels at ~1200 km/h on military power and ~1400 on the burner, the A-10 at ~750, the B-52 runs into its
// 722 km/h Vne, the C-130 at ~570; a hard turn bleeds what its wing's induced drag costs against what its engine gives.
// The numbers are public figures (manufacturer / USAF fact sheets, Jane's); Cd0, e and the wave rise are typical of
// each layout (tools/pjet_energy_check.cpp prints what they give). Pure arithmetic: offline tools use it as the plugin does.
//
// By height (2026-12-14, the big world one climbs to space in; the user: 「不同高度环境的空阻不同吧」): every function
// takes the air it flies in (atmosphere.h Air, the ISA at its altitude; sea level by default, where the figures above
// are), so
//   q        uses the local density: thin air drags less and lifts less, the stall and corner speeds rise as 1/sqrt(sigma)
//            in true airspeed (the same equivalent airspeed);
//   Mach     is over the local speed of sound (the wave drag and a jet's ram);
//   thrust   a jet's (dry and afterburning) and a turboprop's shaft power times atmosphere.h EngineLapse (sigma^0.7
//            under the tropopause, in proportion to the density above it: Mair & Birdsall's);
//   Vne      the lower of the airframe's never-exceed equivalent airspeed (`vne`, the published IAS / CAS / EAS limit,
//            sea level's true airspeed) over sqrt(sigma) and its limiting Mach `mmo` times the local speed of sound: a real
//            airframe's two limits, the dynamic pressure's low and the Mach's high (an F-16's 800 KCAS / M2.05);
//   gravity  along the path is the local g (atmosphere.h Gravity).
// So each airframe's ceiling is where its best climb falls to 100 ft/min (Ceiling, the service ceiling's definition):
// nothing per type is set, tools/atmo_check.cpp prints them against the public figures.
#pragma once
#include "atmosphere.h"

namespace crew {
namespace aero {

using atmo::Air;
constexpr float kG=9.80665f;
constexpr float kPi=3.14159265f;
constexpr float kLever=0.55f;      // playerjet.cpp kCruiseThrottle: the lever let go is military power (War Thunder's 100%)
constexpr float kIdle=0.05f;       // idle, of military power
constexpr float kPropEta=0.82f;    // a turboprop's propeller efficiency
constexpr float kPropStatic=55.0f; // m/s: under it a turboprop's thrust is its static thrust (eta P / this)

struct Airframe {
    const char* type;    // the real aircraft
    float mass;          // kg
    float thrustMil;     // N, all engines, military power (0: a turboprop)
    float thrustAB;      // N with the afterburner (0: none; the lever's top is military power)
    float power;         // W, a turboprop's shaft power, all engines (0: a jet)
    float lapse;         // a jet's thrust change per Mach
    float wingArea;      // m^2
    float aspect;        // wing aspect ratio
    float oswald;        // span efficiency e
    float cd0;           // zero-lift drag coefficient (clean)
    float clMax;         // the most lift coefficient (clean)
    float mcrit;         // Mach where the transonic drag rise starts
    float wave;          // its rise in Cd0 by Mach 1.05 (held above)
    float gLimit;        // structural g
    float vne;           // m/s, never-exceed at sea level (an equivalent-airspeed limit: Vne)
    float brakeArea;     // m^2: the airbrake's (speed brakes, spoilers, decelerons) drag area, Cd x S
    float mmo;           // its limiting Mach (Vne at height)
};

// F-16C Block 50: F110-GE-129 (76.3 / 131.6 kN), 27.87 m^2, span 9.96 m, 9 g, 800 KCAS, M2.05.
inline constexpr Airframe kF16{"F-16C",12000.0f,76300.0f,131600.0f,0.0f,0.05f,27.87f,3.55f,0.80f,0.0185f,1.55f,0.88f,0.035f,9.0f,
                               411.0f,1.2f,2.05f};
// F-15C: 2 x F100-PW-220 (64.9 / 105.7 kN), 56.5 m^2, span 13.05 m, 9 g, M2.5.
inline constexpr Airframe kF15{"F-15C",20200.0f,129800.0f,211400.0f,0.0f,0.05f,56.5f,3.01f,0.78f,0.018f,1.40f,0.88f,0.022f,9.0f,
                               411.0f,2.5f,2.5f};
// F/A-18C: 2 x F404-GE-402 (48.9 / 79.0 kN), 37.16 m^2, span 11.43 m, 7.5 g, M1.8.
inline constexpr Airframe kFA18{"F/A-18C",16800.0f,97900.0f,158000.0f,0.0f,0.05f,37.16f,3.52f,0.80f,0.022f,1.80f,0.86f,0.035f,7.5f,
                                380.0f,1.5f,1.8f};
// A-10C: 2 x TF34-GE-100A (40.3 kN, high bypass: loses thrust with speed), 47.01 m^2, span 17.53 m, 7.33 g, 450 KIAS,
// M0.75; its pylons, gun and nacelles make it draggy (706 km/h flat out at sea level).
inline constexpr Airframe kA10{"A-10C",14900.0f,80600.0f,0.0f,0.0f,-0.45f,47.01f,6.54f,0.87f,0.045f,1.50f,0.60f,0.06f,7.33f,
                               231.0f,4.0f,0.75f};
// B-52H: 8 x TF33-P-3 (76 kN), 370 m^2, span 56.4 m, 2 g, 390 KEAS, M0.84.
inline constexpr Airframe kB52{"B-52H",150000.0f,608000.0f,0.0f,0.0f,-0.25f,370.0f,8.56f,0.80f,0.019f,1.40f,0.78f,0.04f,2.0f,
                               200.0f,30.0f,0.84f};
// C-130H: 4 x T56-A-15 (3.43 MW), 162.1 m^2, span 40.4 m, 3 g, M0.6.
inline constexpr Airframe kC130{"C-130H",60000.0f,0.0f,0.0f,13700000.0f,0.0f,162.1f,10.1f,0.80f,0.026f,1.50f,0.60f,0.05f,3.0f,
                                155.0f,12.0f,0.6f};
// AC-130U: the C-130H's airframe, heavier, its guns and sensors in the wind; 2.5 g.
inline constexpr Airframe kAC130{"AC-130U",62000.0f,0.0f,0.0f,13700000.0f,0.0f,162.1f,10.1f,0.80f,0.032f,1.50f,0.60f,0.05f,2.5f,
                                 155.0f,12.0f,0.6f};
// XQ-58A Valkyrie (the jet drones): ~8.5 kN turbofan, ~9 m^2, span 8.2 m, Mach 0.85.
inline constexpr Airframe kXQ58{"XQ-58A",2300.0f,8500.0f,0.0f,0.0f,-0.2f,9.0f,7.5f,0.80f,0.022f,1.30f,0.82f,0.04f,8.0f,290.0f,0.5f,
                                0.85f};

constexpr float Clamp(float x,float lo,float hi) noexcept { return x<lo ? lo : x>hi ? hi : x; }
constexpr float Sqrt(float x) noexcept {
    if(!(x>0.0f))return 0.0f;
    float r=x>1.0f ? x : 1.0f;
    for(int i=0;i<40;++i)r=0.5f*(r+x/r);
    return r;
}

// The rise of Cd0 at Mach `m`.
constexpr float Wave(const Airframe& a,float m) noexcept {
    if(m<=a.mcrit)return 0.0f;
    if(m>=1.05f)return a.wave;
    const float x=(m-a.mcrit)/(1.05f-a.mcrit);
    return a.wave*x*x*(3.0f-2.0f*x);
}
// N of thrust at lever `lever` (0..1: idle, military at kLever, the afterburner at 1) at `v` m/s (true) in `air`.
constexpr float Thrust(const Airframe& a,float lever,float v,const Air& air=atmo::kSeaLevel) noexcept {
    lever=Clamp(lever,0.0f,1.0f);
    const float low=kIdle+(1.0f-kIdle)*(lever<kLever ? lever/kLever : 1.0f);
    if(a.power>0.0f)return low*a.power*air.engine*kPropEta/(v>kPropStatic ? v : kPropStatic);
    const float ram=1.0f+a.lapse*v/air.sound,mil=a.thrustMil*ram*air.engine;
    if(lever<=kLever || !(a.thrustAB>a.thrustMil))return mil*low;
    return mil+(a.thrustAB*ram*air.engine-mil)*(lever-kLever)/(1.0f-kLever);
}
// N of drag at `v` m/s (true) pulling `n` g, `mass` kg, the parasitic times 1 + `extra` (stores, gear), in `air`.
constexpr float Drag(const Airframe& a,float v,float n,float mass,float extra,const Air& air=atmo::kSeaLevel) noexcept {
    const float q=0.5f*air.rho*v*v;
    if(!(q>1.0f))return 0.0f;
    const float cl=n*mass*kG/(q*a.wingArea);
    return q*a.wingArea*((a.cd0+Wave(a,v/air.sound))*(1.0f+extra)+cl*cl/(kPi*a.oswald*a.aspect));
}
// The 1 g stall speed (m/s true in `air`: sea level's over sqrt(sigma)), and the corner: the slowest speed its wing
// gives its g limit.
constexpr float Stall(const Airframe& a,const Air& air=atmo::kSeaLevel) noexcept {
    return Sqrt(2.0f*a.mass*kG/(atmo::kRho0*a.wingArea*a.clMax))/air.root;
}
constexpr float Corner(const Airframe& a,const Air& air=atmo::kSeaLevel) noexcept { return Stall(a,air)*Sqrt(a.gLimit); }
// Its never-exceed true airspeed in `air` (see the top): its Vne's equivalent airspeed, or its limiting Mach.
constexpr float Vne(const Airframe& a,const Air& air=atmo::kSeaLevel) noexcept {
    const float eas=a.vne/air.root,mach=a.mmo*air.sound;
    return mach<eas ? mach : eas;
}
// m/s^2 along the path: the thrust less the drag (and the airbrake), over its mass times `heavy` (its stores'), less
// gravity along the path (`climb`, its sine).
constexpr float Along(const Airframe& a,float v,float lever,float n,float heavy,float extra,bool airbrake,float climb,
                      const Air& air=atmo::kSeaLevel) noexcept {
    const float m=a.mass*(heavy>1.0f ? heavy : 1.0f);
    const float brake=airbrake ? 0.5f*air.rho*v*v*a.brakeArea : 0.0f;
    return (Thrust(a,lever,v,air)-Drag(a,v,n,m,extra,air)-brake)/m-air.g*climb;
}
// The speed it levels off at (1 g, clean) at `lever`, at most its Vne; its stall speed where nothing holds it level.
constexpr float Level(const Airframe& a,float lever,const Air& air=atmo::kSeaLevel) noexcept {
    float lo=Stall(a,air),hi=Vne(a,air);
    if(!(hi>lo))return lo;
    if(Along(a,hi,lever,1.0f,1.0f,0.0f,false,0.0f,air)>=0.0f)return hi;
    if(Along(a,lo,lever,1.0f,1.0f,0.0f,false,0.0f,air)<=0.0f)return lo;
    for(int i=0;i<40;++i){const float mid=0.5f*(lo+hi);(Along(a,mid,lever,1.0f,1.0f,0.0f,false,0.0f,air)>0.0f ? lo : hi)=mid;}
    return 0.5f*(lo+hi);
}
// The lever that holds `v` level pulling `n` g (`heavy`, `extra`: its stores', as Along): 1 when nothing does.
constexpr float LeverFor(const Airframe& a,float v,float n=1.0f,float heavy=1.0f,float extra=0.0f,
                         const Air& air=atmo::kSeaLevel) noexcept {
    // Along at a zero climb, no airbrake: the thrust less the drag, over the mass. Only the thrust depends on the lever.
    const float m=a.mass*(heavy>1.0f ? heavy : 1.0f),drag=Drag(a,v,n,m,extra,air);
    const auto gains=[&](float lever){return (Thrust(a,lever,v,air)-drag)/m>0.0f;};
    float lo=0.0f,hi=1.0f;
    const float full=Thrust(a,1.0f,v,air);
    if((full-drag)/m<=0.0f)return 1.0f;
    // The answer is the bisection's below, bit for bit. Thrust never falls with the lever (nor does its rounding: the static_assert after this),
    // so over kLeastSolved, where 30 halvings of 0..1 end on neighbouring floats, they end on the least float that gains
    // speed whatever the bracket they start from: start from a narrow one round the thrust's inverse, both its ends
    // checked. Anything it does not catch is bisected from 0..1.
    constexpr float kLeastSolved=0.0078125f;   // 2^-7: the floats over it are at least 2^-30 apart
    const float mil=Thrust(a,kLever,v,air);
    const float guess=drag<mil ? kLever*(drag/mil-kIdle)/(1.0f-kIdle)
                               : full>mil ? kLever+(1.0f-kLever)*(drag-mil)/(full-mil) : 1.0f;
    if(guess>2.0f*kLeastSolved && guess<=1.0f) {
        for(float r=1.0f/2097152.0f;r<0.01f;r*=8.0f) {
            const float from=guess*(1.0f-r),to=guess*(1.0f+r)<1.0f ? guess*(1.0f+r) : 1.0f;
            if(gains(from) || !gains(to))continue;
            lo=from;hi=to;
            for(;;) {
                const float mid=0.5f*(lo+hi);
                if(!(mid>lo && mid<hi))return hi;
                (gains(mid) ? hi : lo)=mid;
            }
        }
    }
    for(int i=0;i<30;++i){const float mid=0.5f*(lo+hi);(gains(mid) ? hi : lo)=mid;}
    return hi;
}
static_assert(kIdle+(1.0f-kIdle)*1.0f==1.0f,"LeverFor: the lever's share of military power reaches it exactly at kLever");
// An autothrottle (the catch's and the hail's, playerjet.cpp AutoFly / playerjet_board.inc SteerAt): the lever that holds
// `want` m/s at the `n` g it pulls now, and `gain` more per m/s it flies under `want` (less over).
constexpr float kHoldGain=0.03f;
constexpr float HoldLever(const Airframe& a,float want,float speed,float n,float heavy,float extra,
                          const Air& air=atmo::kSeaLevel) noexcept {
    return Clamp(LeverFor(a,want,n>1.0f ? n : 1.0f,heavy,extra,air)+(want-speed)*kHoldGain,0.0f,1.0f);
}

// ---- Height (not constexpr: worked out at run time, for the log and tools/atmo_check.cpp) ----
// m/s, its best steady climb at `lever` (1 g, clean, `heavy` its stores' weight) in `air`: the most of the excess
// power over its weight, (T - D) v / (m g), between its stall speed and its Vne; < 0 where it cannot hold level.
inline float ClimbMost(const Airframe& a,float lever,const Air& air,float heavy=1.0f) noexcept {
    const float lo=Stall(a,air),hi=Vne(a,air),m=a.mass*(heavy>1.0f ? heavy : 1.0f);
    if(!(hi>lo))return -1.0f;
    float best=-1.0e9f;
    constexpr int kSteps=80;
    for(int i=0;i<=kSteps;++i) {
        const float v=lo+(hi-lo)*static_cast<float>(i)/kSteps;
        const float rate=(Thrust(a,lever,v,air)-Drag(a,v,1.0f,m,0.0f,air))*v/(m*air.g);
        if(rate>best)best=rate;
    }
    return best;
}
// m/s: the climb a service ceiling is defined by (100 ft/min).
constexpr float kServiceClimb=0.508f;
// m, its service ceiling at `lever`: the height its best climb falls to kServiceClimb (bisected; 0 when it cannot
// climb so at sea level).
inline float Ceiling(const Airframe& a,float lever=1.0f,float heavy=1.0f) noexcept {
    float lo=0.0f,hi=40000.0f;
    if(ClimbMost(a,lever,atmo::At(lo),heavy)<kServiceClimb)return 0.0f;
    if(ClimbMost(a,lever,atmo::At(hi),heavy)>=kServiceClimb)return hi;
    for(int i=0;i<30;++i){const float mid=0.5f*(lo+hi);(ClimbMost(a,lever,atmo::At(mid),heavy)>=kServiceClimb ? lo : hi)=mid;}
    return lo;
}

}  // namespace aero
}  // namespace crew
