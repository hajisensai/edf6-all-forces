// The exhaust plume's physics (plume_heat.cpp): what leaves a nozzle at the throttle it burns at, how the free jet
// carries it, what it does where it strikes, and how the struck face heats, gives way and cools. Pure, no game memory;
// tests/plume_logic_test.cpp drives it offline. docs/plume-heat.md: the model and its sources.
//
// The user (2026-12-12): 「按喷口类型自动区分吗，不能根据实际的温度和大小之类的吗，比如我全力和80力的烟尘和温度肯定不一样？」.
// Nothing here is looked up per nozzle model: the exit temperature, speed and thrust follow the throttle actually burnt
// (booster.cpp's callers hand it in: a jet's throttle, a thruster's level; online every machine has the same, the
// lever is synced) and the nozzle's size. Only the engine's cycle differs, as physics does: a turbofan (its afterburner
// a further stage), a rocket-like thruster, a burning flare.
#pragma once
#include "plume_material.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::plume {

constexpr float kAirPressure=101325.0f;   // Pa
constexpr float kGasR=287.05f;            // J/(kg K), air and exhaust alike
constexpr float kAirK=293.0f;             // the air round the plume
constexpr float kAirDensity=kAirPressure/(kGasR*kAirK);
constexpr float kGasCp=1150.0f;           // J/(kg K), hot exhaust
constexpr float kSigma=5.670374e-8f;      // Stefan-Boltzmann

// ------------------------------------------------------------------------------------------------- the nozzle's exit
enum class Cycle : std::uint8_t { turbofan, rocket, flare };

struct Exit {
    float tempK=kAirK;     // exit gas temperature
    float speed=0.0f;      // m/s
    float density=kAirDensity;
    float diameter=1.0f;   // m
    float thrust=0.0f;     // N: the exit's momentum flux (density speed^2 area)
    float coreLength=0.0f; // m: the potential core (speed undecayed)
    float thermalCore=0.0f;// m: the temperature's core (mixes out a little sooner)
    float reach=0.0f;      // m: where its centreline speed and heat no longer matter
};

// A turbofan's exit: the exhaust gas temperature rises with the throttle (about 455 K at idle to 943 K at full military
// power); the afterburner burns the rest of the oxygen, to about 2090 K at full. The exit's dynamic pressure at full
// military power is ~135 kPa (600 m/s at 943 K: a fighter engine's 100 kN out of 1 m), the thrust goes with throttle^2
// and the exit area, the afterburner's 1.6 times; the speed then follows from the exit density.
constexpr float kFanIdleK=455.0f,kFanFullK=943.0f,kBurnerAddK=1150.0f;
constexpr float kFanDynamic=1.35e5f,kBurnerThrust=1.6f;
// A rocket-like thruster (a mecha's verniers, a para-drop's retro rockets): 600 K at the lightest burn to 2500 K, its
// exit's dynamic pressure 300 kPa at full.
constexpr float kRocketLowK=600.0f,kRocketFullK=2500.0f,kRocketDynamic=3.0e5f;
// A flare: magnesium burning at ~2300 K, its smoke leaving slowly.
constexpr float kFlareK=2300.0f,kFlareSpeed=20.0f;
// The free jet: a core of 6 diameters for a jet as dense as the air, shorter for a hotter (lighter) one; the
// temperature's core 0.8 of it; past the core the half width spreads 0.11 m per m.
constexpr float kCoreDiameters=6.0f,kThermalCore=0.8f,kSpread=0.11f;
constexpr float kMaxReach=80.0f;   // m: the ray's length at most
constexpr float kGoneSpeed=12.8f;  // m/s: 100 Pa of dynamic pressure in the air
constexpr float kGoneHeat=10.0f;   // K over the air

inline float Clamp01(float x) noexcept { return !(x>0.0f) ? 0.0f : x>1.0f ? 1.0f : x; }

inline Exit ExitOf(Cycle cycle,float throttle,bool burner,float diameter) noexcept {
    Exit e;
    const float t=Clamp01(throttle);
    e.diameter=std::clamp(std::isfinite(diameter) ? diameter : 1.0f,0.05f,8.0f);
    const float area=0.25f*3.14159265f*e.diameter*e.diameter;
    float dynamic=0.0f;
    switch(cycle) {
    case Cycle::turbofan:
        e.tempK=kFanIdleK+(kFanFullK-kFanIdleK)*t+(burner ? kBurnerAddK*t : 0.0f);
        dynamic=kFanDynamic*t*t*(burner ? kBurnerThrust : 1.0f);
        break;
    case Cycle::rocket:
        e.tempK=kRocketLowK+(kRocketFullK-kRocketLowK)*t;
        dynamic=kRocketDynamic*t*t*(burner ? kBurnerThrust : 1.0f);
        break;
    case Cycle::flare:
        e.tempK=kAirK+(kFlareK-kAirK)*t;
        break;
    }
    e.density=kAirPressure/(kGasR*e.tempK);
    e.speed=cycle==Cycle::flare ? kFlareSpeed*t : std::sqrt(dynamic/e.density);
    e.thrust=e.density*e.speed*e.speed*area;
    e.coreLength=(std::max)(1.5f*e.diameter,kCoreDiameters*e.diameter*std::sqrt(e.density/kAirDensity));
    e.thermalCore=(std::max)(e.diameter,kThermalCore*e.coreLength);
    const float bySpeed=e.speed>kGoneSpeed ? e.coreLength*e.speed/kGoneSpeed : e.coreLength;
    const float heat=e.tempK-kAirK;
    const float byHeat=heat>kGoneHeat ? e.thermalCore*heat/kGoneHeat : e.thermalCore;
    // the heat carried only as far as there is flow to carry it (a flare's hot, slow smoke: a couple of metres)
    e.reach=t>0.0f ? (std::min)(kMaxReach,(std::max)(2.0f,(std::min)((std::max)(bySpeed,byHeat),4.0f*bySpeed))) : 0.0f;
    return e;
}

// ------------------------------------------------------------------------------------------------- along the jet
// The centreline `x` m from the exit: the speed 1/x past the core, the temperature's excess 1/x past its core, the half
// width growing linearly past the core; the gas density from its temperature (the pressure the air's).
struct Station { float tempK,speed,radius,density; };
inline Station At(const Exit& e,float x) noexcept {
    x=(std::max)(0.0f,x);
    Station s;
    s.speed=e.speed*(std::min)(1.0f,e.coreLength/(std::max)(x,1e-3f));
    s.tempK=kAirK+(e.tempK-kAirK)*(std::min)(1.0f,e.thermalCore/(std::max)(x,1e-3f));
    s.radius=0.5f*e.diameter+kSpread*(std::max)(0.0f,x-e.coreLength);
    s.density=kAirPressure/(kGasR*s.tempK);
    return s;
}
// `d` m off the axis at a station: speed and temperature excess fall as a Gaussian, half at the half width.
inline Station Off(const Station& s,float d) noexcept {
    const float u=d/(std::max)(s.radius,1e-3f);
    const float f=std::exp(-0.6931472f*u*u);
    Station o=s;
    o.speed=s.speed*f;
    o.tempK=kAirK+(s.tempK-kAirK)*f;
    o.density=kAirPressure/(kGasR*o.tempK);
    return o;
}
// The heat transfer coefficient of the jet on a face it strikes (W/(m^2 K)): an impinging jet's Stanton number ~0.004
// on the gas's density, heat capacity and speed, over the still air's natural convection.
constexpr float kStanton=0.004f,kStillAirH=10.0f;
inline float HeatCoeff(const Station& s) noexcept { return kStanton*s.density*kGasCp*s.speed+kStillAirH; }
// The jet's pressure on the face: the stagnation pressure's share normal to it.
inline float Pressure(const Station& s,float cosTheta) noexcept { return 0.5f*s.density*s.speed*s.speed*Clamp01(cosTheta); }
// The jet's cross-section (radius r) on a face met at `cosTheta` (the axis against the face's normal) is an ellipse of
// area pi r^2 / cos; a grazing face is held at 1/0.15 of it.
constexpr float kGrazingCos=0.15f;
inline float ContactArea(float radius,float cosTheta) noexcept {
    return 3.14159265f*radius*radius/(std::max)(kGrazingCos,Clamp01(cosTheta));
}

struct Impact {
    float distance=0.0f,cosTheta=1.0f;
    Station centre{};
    float area=0.0f;        // m^2
    float radius=0.0f;      // m: the circle of that area (the effects' contact radius)
    float pressure=0.0f;    // Pa at the centre
    float heatCoeff=0.0f;   // W/(m^2 K) at the centre
    float force=0.0f;       // N: the jet's momentum flux there
    float strength=0.0f;    // pressure over kStrengthPa (the effects' 0..: 1 = 2 kPa, a strong gale on the ground)
};
constexpr float kStrengthPa=2000.0f;
inline Impact ImpactAt(const Exit& e,float x,float cosTheta) noexcept {
    Impact i;
    i.distance=x;
    i.cosTheta=Clamp01(cosTheta);
    i.centre=At(e,x);
    i.area=ContactArea(i.centre.radius,i.cosTheta);
    i.radius=std::sqrt(i.area/3.14159265f);
    i.pressure=Pressure(i.centre,i.cosTheta);
    i.heatCoeff=HeatCoeff(i.centre);
    i.force=i.centre.density*i.centre.speed*i.centre.speed*3.14159265f*i.centre.radius*i.centre.radius;
    i.strength=i.pressure/kStrengthPa;
    return i;
}

// ------------------------------------------------------------------------------------------------- the face's heat
// A patch of the struck face, two layers: the skin (kSkin m, what the jet heats and what glows) over the body under it
// (kDeep m), which takes the skin's heat by conduction and gives it to the ground beyond; the skin also loses heat to
// the air (convection, radiation). Solved implicitly (stable at any step, the cooling of a minute in one call).
// Past the material's removal temperature the skin holds there and the energy over it removes the face: depth =
// energy / (volHeat (removeK - ambient) + latent), the fresh face under it heated from where it stood. Loose ground is
// also blown away by the jet's pressure past its threshold.
constexpr float kSkin=0.005f,kDeep=0.05f,kAirH=12.0f,kSubStep=0.05f;
struct Patch {
    float skinK=kAirK,deepK=kAirK;
    bool init=false;
};
struct StepOut {
    float removed=0.0f;    // m of face removed in the step (heat and pressure)
    float absorbed=0.0f;   // J/m^2 the jet put in
};
inline void Begin(Patch& p,const Material& m) noexcept {
    if(!p.init){p.skinK=p.deepK=m.ambientK;p.init=true;}
}
// `gasK`, `h` (W/(m^2 K), before the ini's heatScale) and `pressure` (Pa) of the jet on the patch for `dt` s; h = 0
// and pressure 0: it only cools.
inline StepOut Step(Patch& p,const Material& m,float gasK,float h,float pressure,float dt,float heatScale,float meltScale) noexcept {
    StepOut out;
    Begin(p,m);
    if(!(dt>0.0f) || !std::isfinite(dt+gasK+h+pressure))return out;
    const float he=(std::max)(0.0f,h*heatScale);
    const float ta=m.ambientK;
    const float cs=m.volHeat*kSkin,cb=m.volHeat*kDeep;
    const float g=m.conductivity/(0.5f*(kSkin+kDeep)),gb=m.conductivity/kDeep;
    const float perVolume=m.volHeat*(std::max)(1.0f,m.removeK-ta)+m.latent;
    const int n=(std::min)(20,(std::max)(1,static_cast<int>(std::ceil(dt/kSubStep))));
    const float d=dt/static_cast<float>(n);
    for(int k=0;k<n;++k) {
        const float ts=p.skinK;
        const float rc=m.emissivity*kSigma*(ts*ts+ta*ta)*(ts+ta);
        const float a11=cs/d+he+kAirH+rc+g,a12=-g,b1=cs/d*ts+he*gasK+(kAirH+rc)*ta;
        const float a21=-g,a22=cb/d+g+gb,b2=cb/d*p.deepK+gb*ta;
        const float det=a11*a22-a12*a21;
        float ns=(b1*a22-a12*b2)/det;
        float nb=(a11*b2-a21*b1)/det;
        out.absorbed+=he*(std::max)(0.0f,gasK-ns)*d;
        if(ns>m.removeK) {
            out.removed+=cs*(ns-m.removeK)/perVolume*meltScale;
            ns=m.removeK;
        }
        if(nb>m.removeK)nb=m.removeK;
        p.skinK=ns;p.deepK=nb;
        if(m.erodeRate>0.0f && pressure>m.erodeQ)out.removed+=m.erodeRate*(pressure-m.erodeQ)*d*meltScale;
    }
    return out;
}
// The skin's temperature the jet would hold it at (no removal): the effects' glow on a face not tracked (a moving
// vehicle's hull).
inline float SteadySkin(const Material& m,float gasK,float h,float heatScale) noexcept {
    const float he=(std::max)(0.0f,h*heatScale);
    const float g=m.conductivity/(0.5f*(kSkin+kDeep)),gb=m.conductivity/kDeep;
    const float series=g*gb/(g+gb);
    const float t=(he*gasK+(kAirH+series)*m.ambientK)/(he+kAirH+series);
    return (std::min)(t,m.removeK);
}

// ------------------------------------------------------------------------------------------------- the throttles
// The terrain's removal goes out in events of at least one voxel layer (terrain_destruct_logic.h kVoxelHeight: a
// shallower one changes no column), each patch at most every kCellGapMs, the whole plugin at most kEventsPerSecond.
constexpr float kMeltLayer=0.25f;
constexpr float kMeltMaxDepth=8.0f;   // terrain_destruct_logic.h kMaxDepth (32 layers)
constexpr std::uint64_t kCellGapMs=500;
constexpr float kEventsPerSecond=8.0f;
constexpr int kTraceFrames=3;         // a nozzle's rays every 3rd frame
constexpr std::uint64_t kDamageGapMs=250;

inline bool TraceDue(std::uint64_t frame,std::uint64_t last) noexcept { return last==0 || frame>=last+kTraceFrames; }
inline bool MeltDue(float pending,std::uint64_t lastMs,std::uint64_t now) noexcept {
    return pending>=kMeltLayer && (lastMs==0 || now>=lastMs+kCellGapMs);
}
// A token bucket: `perSecond` refilled, `burst` held at most.
struct Bucket {
    float tokens=kEventsPerSecond;
    std::uint64_t lastMs=0;
    bool Take(std::uint64_t now,float perSecond=kEventsPerSecond,float burst=kEventsPerSecond) noexcept {
        if(lastMs && now>lastMs)tokens=(std::min)(burst,tokens+perSecond*static_cast<float>(now-lastMs)*0.001f);
        lastMs=now;
        if(tokens<1.0f)return false;
        tokens-=1.0f;
        return true;
    }
};
// A patch of `area` m^2 that lost `pending` m of face, dug as one crater whose depth falls as terrain_destruct_logic.h
// Falloff (1 - t^2)^2 (a third of the cylinder's volume): its radius sqrt(3 area / pi) keeps the patch's volume with the
// centre `pending` deep; held at kMinCrater (the dig grid's spacing), the depth then less, the same volume.
constexpr float kMinCrater=1.0f;
inline float CraterRadius(float area) noexcept {
    return (std::max)(kMinCrater,std::sqrt(3.0f*(std::max)(0.0f,area)/3.14159265f));
}
inline float CraterDepth(float pending,float area,float radius) noexcept {
    if(!(pending>0.0f) || !(radius>0.0f) || !(area>0.0f))return 0.0f;
    return (std::min)(kMeltMaxDepth,3.0f*pending*area/(3.14159265f*radius*radius));
}

}  // namespace crew::plume
