// The blast wave's physics (blast_wave.cpp; docs/plans/plan-2026-12-16-explosion-model.md §1 §2 §7): what a stock explosion of
// radius R0 is as a real charge, the free-field shock at a range (peak overpressure, impulse, duration, arrival), its
// modified Friedlander waveform, the wind behind it (Rankine-Hugoniot), the damage it deals by the pressure-impulse (P-I)
// criterion calibrated on the stock damage, and the push a body of a mass, a projected area and a drag coefficient takes
// from it between two moments. Pure: no Windows, no game memory; tests/blast_physics_logic_test.cpp drives it offline.
//
// Sources of the constants (each again where it is used):
//  - Kinney & Graham, "Explosive Shocks in Air", 2nd ed. (Springer 1985), eq. 7.2 (peak overpressure), 7.3 (positive
//    impulse), 7.5 (positive duration): free-field TNT, Z = R / W^(1/3) in m / kg^(1/3).
//  - Rankine-Hugoniot for a normal shock in an ideal gas of gamma 1.4 (Kinney & Graham ch. 5; Baker, "Explosions in
//    Air" 1973 ch. 2): shock speed U = c0 sqrt(1 + 6P/7P0), particle speed u = 5P/(7P0) c0 / sqrt(1 + 6P/7P0), dynamic
//    pressure q = 5 P^2 / (2 (P + 7 P0)).
//  - The modified Friedlander waveform P(t) = Ps (1 - tau) exp(-b tau), tau = (t - ta)/td (Baker 1973 §6.2): the decay b
//    fitted so its positive impulse is Kinney-Graham's.
//  - P-I damage: Baker, Cox, Westine, Kulesz & Strehlow, "Explosion Hazards and Evaluation" (Elsevier 1983) ch. 9, the
//    lung-damage P-I curves' asymptotes for a 70 kg man (scaled overpressure ~0.7 of P0 -> about 70 kPa, scaled impulse
//    ~0.2 Pa s / kg^(1/3) * m^(1/3) -> about 260 Pa s): E = 1 / (Pc/P + Ic/I), the hyperbola those curves follow.
//  - The yield from the stock radius: the stock radius R0 is taken as the 50 kPa contour of a free-field TNT burst
//    (Ps(3.6) = 55.6 kPa: Kinney-Graham at Z 3.6), W = (R0 / 3.6)^3 kg. So every stock radius maps to one charge and half
//    the stock radius is always Z = 1.8, the calibration point (§7: there the stock damage is kept).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::blast {

// The air at sea level, 15 C (ISA).
constexpr double kP0=101325.0;     // Pa
constexpr double kC0=340.3;        // m/s, the speed of sound
constexpr double kRho0=1.225;      // kg/m^3
constexpr double kGamma=1.4;

// The stock radius's Z (the 50 kPa contour of free-field TNT, above), and the calibration Z (half of it).
constexpr double kStockZ=3.6;
constexpr double kCalibZ=kStockZ*0.5;
// Inside about Z 0.3 Kinney-Graham's fits leave the shock and describe the fireball (its td fit turns up again below
// Z 0.3); a target there takes the Z 0.3 wave. Past Z 60 the shock is a sound wave (Ps below 1 kPa): taken as Z 60's.
constexpr double kLeastZ=0.3,kMostZ=60.0;
// The waveform is followed for this many td after its arrival (§2: [ta, ta + 4 td]): the negative phase is over by then.
constexpr double kTailTd=4.0;
// The P-I asymptotes (Baker et al. 1983 ch. 9, above).
constexpr double kDamagePc=70.0e3;    // Pa
constexpr double kDamageIc=260.0;     // Pa s
// The cap near the centre (2026-12-16 capped at 2.0 from bare ~26x; 2026-12-17 lowered to 1.4 so close-in HE bursts
// never eclipse AP kinetic rounds on single targets): a target nearer than half the stock radius takes more than the
// stock damage, never past this many times it.
constexpr double kDamageMostRatio=1.4;
// The cap on everything one explosion deals one target (blast waves and fragments together, including fragments settled
// ahead of the shock). A piece alone stays within blast_fragments_logic.h kPieceMost (0.5). TotalWithin applies it.
constexpr double kTotalMostRatio=1.4;

// The charge a stock radius is: W^(1/3) (kg^(1/3)) and W (kg TNT).
inline double CubeRootYield(double stockRadius) noexcept { return stockRadius>0.0 ? stockRadius/kStockZ : 0.0; }
inline double YieldKg(double stockRadius) noexcept { const double s=CubeRootYield(stockRadius); return s*s*s; }

// Kinney-Graham, free field (eq. 7.2, 7.3, 7.5). Ps in Pa; i (impulse) in Pa s per kg^(1/3); td in s per kg^(1/3).
inline double KgOverpressurePa(double z) noexcept {
    const double a=z/4.5,b=z/0.048,c=z/0.32,d=z/1.35;
    return kP0*808.0*(1.0+a*a)/std::sqrt((1.0+b*b)*(1.0+c*c)*(1.0+d*d));
}
inline double KgImpulse(double z) noexcept {   // 0.067 sqrt(1 + (Z/0.23)^4) / (Z^2 cbrt(1 + (Z/1.55)^3)) bar ms per kg^(1/3)
    const double a=z/0.23,b=z/1.55;
    const double barMs=0.067*std::sqrt(1.0+a*a*a*a)/(z*z*std::cbrt(1.0+b*b*b));
    return barMs*100.0;   // 1 bar ms = 1e5 Pa * 1e-3 s = 100 Pa s
}
inline double KgDuration(double z) noexcept {   // 980 (1 + (Z/0.54)^10) / ((1 + (Z/0.02)^3)(1 + (Z/0.74)^6) sqrt(1 + (Z/6.9)^2)) ms
    const double a=z/0.54,b=z/0.02,c=z/0.74,d=z/6.9;
    const double a2=a*a,a10=a2*a2*a2*a2*a2,c2=c*c,c6=c2*c2*c2;
    return 980.0*(1.0+a10)/((1.0+b*b*b)*(1.0+c6)*std::sqrt(1.0+d*d))*1.0e-3;
}

// Rankine-Hugoniot (gamma 1.4). P: the overpressure (Pa). A negative P (the suction phase) is far weaker than P0: there
// the acoustic relations hold (u = P / (rho0 c0), q = P^2 / (2 gamma P0), the strong-shock forms' small-P limit).
inline double ShockSpeed(double p) noexcept { return kC0*std::sqrt(1.0+6.0*(std::max)(p,0.0)/(7.0*kP0)); }
inline double WindSpeed(double p) noexcept {
    if(p<=0.0)return p/(kRho0*kC0);
    return 5.0*p/(7.0*kP0)*kC0/std::sqrt(1.0+6.0*p/(7.0*kP0));
}
// Shocked air density behind a normal shock in gamma 1.4 air (kg/m^3); ambient for non-positive overpressure.
// Satisfies 0.5 * ShockedDensity(p) * WindSpeed(p)^2 == DynamicPressure(p) identically for p > 0.
inline double ShockedDensity(double p) noexcept {
    if(p<=0.0)return kRho0;
    return kRho0*(7.0*kP0+6.0*p)/(7.0*kP0+p);
}
// The dynamic pressure, signed as the wind (negative: blowing back toward the centre).
inline double DynamicPressure(double p) noexcept {
    if(p<=0.0)return -p*p/(2.0*kGamma*kP0);
    return 5.0*p*p/(2.0*(p+7.0*kP0));
}

// The modified Friedlander waveform's positive impulse over Ps td for a decay b: 1/b - (1 - e^-b)/b^2 (0.5 at b -> 0).
inline double FriedlanderRatio(double b) noexcept {
    if(b<1e-6)return 0.5;
    return 1.0/b-(1.0-std::exp(-b))/(b*b);
}
// The waveform's shape (1 - tau) e^(-b tau) (0 before the arrival), and its integral from the arrival to tau:
// (1 - e^-b tau)/b - (1 - e^-b tau (1 + b tau))/b^2 (its derivative is the shape).
inline double FriedlanderShape(double tau,double b) noexcept { return tau<0.0 ? 0.0 : (1.0-tau)*std::exp(-b*tau); }
inline double FriedlanderIntegral(double tau,double b) noexcept {
    if(tau<=0.0)return 0.0;
    if(b<1e-6)return tau-0.5*tau*tau;
    const double e=std::exp(-b*tau);
    return (1.0-e)/b-(1.0-e*(1.0+b*tau))/(b*b);
}
// The decay b whose positive impulse is `ratio` x Ps td. Kept within [kLeastDecay, kMostDecay]: below 1 the curve's
// negative phase would grow past 0.135 Ps (its least, at tau = 1 + 1/b, is -e^-(1+b) / b: -e^-2 at b 1), more suction
// than a free-field burst ever shows (Baker 1973 §6.2: the negative peak stays a small part of Ps, a few kPa for
// ordinary charges). Far out (Z past about 3) Kinney-Graham's impulse is a little more than a b-1 curve carries (ratio
// 0.37 against up to 0.56): the far wave's impulse is then up to a third short, which only weakens a push already small.
constexpr double kLeastDecay=1.0,kMostDecay=40.0;
inline double FitDecay(double ratio) noexcept {
    if(!(ratio<FriedlanderRatio(kLeastDecay)))return kLeastDecay;
    if(!(ratio>FriedlanderRatio(kMostDecay)))return kMostDecay;
    double lo=kLeastDecay,hi=kMostDecay;   // FriedlanderRatio falls with b
    for(int i=0;i<60;++i) {
        const double mid=0.5*(lo+hi);
        if(FriedlanderRatio(mid)>ratio)lo=mid; else hi=mid;
    }
    return 0.5*(lo+hi);
}

// The free-field wave at a scaled distance Z, precomputed (log-spaced Z, interpolated): Ps (Pa), i (Pa s / kg^(1/3)),
// td and ta (s / kg^(1/3)), the Friedlander decay b. ta is the shock's travel time (integral of dz / U(Ps(z))).
struct ScaledWave { double ps=0,impulse=0,td=0,ta=0,decay=1; };
class Table {
public:
    static constexpr int kRows=384;
    Table() noexcept {
        const double l0=std::log(kLeastZ),l1=std::log(kMostZ);
        double ta=kLeastZ/ShockSpeed(KgOverpressurePa(kLeastZ));   // the first Z 0.3 at its own speed
        for(int i=0;i<kRows;++i) {
            const double z=std::exp(l0+(l1-l0)*i/(kRows-1));
            ScaledWave& w=rows_[i];
            w.ps=KgOverpressurePa(z);
            w.impulse=KgImpulse(z);
            w.td=KgDuration(z);
            if(i>0) {   // trapezoid on dz / U between this row and the last
                const double zp=std::exp(l0+(l1-l0)*(i-1)/(kRows-1));
                ta+=(z-zp)*0.5*(1.0/ShockSpeed(w.ps)+1.0/ShockSpeed(rows_[i-1].ps));
            }
            w.ta=ta;
            w.decay=FitDecay(w.impulse/(w.ps*w.td));
        }
        z0_=l0;dz_=(l1-l0)/(kRows-1);
    }
    ScaledWave At(double z) const noexcept {
        const double l=std::log(std::clamp(z,kLeastZ,kMostZ));
        double f=(l-z0_)/dz_;
        int i=static_cast<int>(f);
        if(i<0)i=0;
        if(i>kRows-2)i=kRows-2;
        f=std::clamp(f-i,0.0,1.0);
        const ScaledWave& a=rows_[i];const ScaledWave& b=rows_[i+1];
        ScaledWave w;
        // Ps, i and td change by orders of magnitude: interpolated in log, ta and b linearly.
        w.ps=std::exp(std::log(a.ps)+(std::log(b.ps)-std::log(a.ps))*f);
        w.impulse=std::exp(std::log(a.impulse)+(std::log(b.impulse)-std::log(a.impulse))*f);
        w.td=std::exp(std::log(a.td)+(std::log(b.td)-std::log(a.td))*f);
        w.ta=a.ta+(b.ta-a.ta)*f;
        w.decay=a.decay+(b.decay-a.decay)*f;
        if(z>kMostZ) {   // past the table: the shock goes on at the speed of sound
            w.ta+= (z-kMostZ)/kC0;
        }
        return w;
    }
private:
    ScaledWave rows_[kRows];
    double z0_=0,dz_=1;
};
inline const Table& Tables() noexcept { static const Table t; return t; }

// What reaches a target, as the propagation found it (phase 1: the free field and a straight-line test; phase 2: rays,
// reflections and diffraction). Scales over the free field's wave at the target's range; wind_dir: the unit direction the
// positive phase blows the target (away from the centre along the path the wave came by).
struct Vec3 { float x=0,y=0,z=0; };
struct PropagationSample {
    float arrival_s=0.0f;        // s after the burst
    float pressure_scale=1.0f;   // over the free field's Ps
    float impulse_scale=1.0f;    // over the free field's impulse
    Vec3 wind_dir{};
};
// Phase 1's shadow: a target the straight line from the centre does not reach (terrain, a building) takes this part of
// the free-field pressure and impulse, a little later (diffraction round an edge: a loss of about 10 dB and a longer
// path; L: a placeholder until phase 2's fast-marching diffraction, docs/plans/plan-2026-12-16-explosion-model.md §3.2).
constexpr float kShadowScale=0.3f;
constexpr float kShadowDelay=1.15f;

// The wave at a target: the scaled wave at its Z, made real for the charge, with the propagation's scales applied.
// impulse_scale over pressure_scale stretches td, so the waveform carries both scales (its impulse is Ps td x ratio(b)).
struct Wave {
    double ps=0;       // peak overpressure, Pa
    double impulse=0;  // positive impulse, Pa s
    double td=0;       // positive duration, s
    double ta=0;       // arrival, s after the burst
    double decay=1;    // Friedlander b
    explicit operator bool() const noexcept { return ps>0.0 && td>0.0; }
};
inline Wave FreeField(double range,double stockRadius) noexcept {
    Wave w;
    const double s=CubeRootYield(stockRadius);
    if(!(s>0.0) || !(range>=0.0))return w;
    const ScaledWave sw=Tables().At(range/s);
    w.ps=sw.ps;w.impulse=sw.impulse*s;w.td=sw.td*s;w.ta=sw.ta*s;w.decay=sw.decay;
    return w;
}
inline Wave Apply(Wave w,const PropagationSample& p) noexcept {
    const double ps=(std::max)(0.0,static_cast<double>(p.pressure_scale));
    const double is=(std::max)(0.0,static_cast<double>(p.impulse_scale));
    if(!(ps>0.0) || !(is>0.0))return Wave{};
    w.td*=is/ps;w.ps*=ps;w.impulse*=is;w.ta=p.arrival_s;
    return w;
}
// The free field's sample (the straight line clear): arrival as the table, both scales 1.
inline PropagationSample FreeSample(double range,double stockRadius,Vec3 dir) noexcept {
    PropagationSample p;
    p.arrival_s=static_cast<float>(FreeField(range,stockRadius).ta);
    p.wind_dir=dir;
    return p;
}
inline PropagationSample ShadowSample(double range,double stockRadius,Vec3 dir) noexcept {
    PropagationSample p=FreeSample(range,stockRadius,dir);
    p.arrival_s*=kShadowDelay;p.pressure_scale=kShadowScale;p.impulse_scale=kShadowScale;
    return p;
}

// The overpressure at t seconds after the burst (Pa; negative: the suction).
inline double Pressure(const Wave& w,double t) noexcept {
    if(!w)return 0.0;
    return w.ps*FriedlanderShape((t-w.ta)/w.td,w.decay);
}
// Its integral from the burst to t (Pa s): the positive impulse at ta + td, less again through the suction.
inline double ImpulseTo(const Wave& w,double t) noexcept {
    if(!w)return 0.0;
    return w.ps*w.td*FriedlanderIntegral((t-w.ta)/w.td,w.decay);
}
inline double TailEnd(const Wave& w) noexcept { return w.ta+kTailTd*w.td; }

// The P-I damage (Baker et al. 1983 ch. 9): the load E = 1 / (Pc/P + Ic/I) of a wave, against the same charge's at the
// calibration point (Z 1.8 in the free field, §7): there the stock damage is dealt, nearer more (at most
// kDamageMostRatio times), further less. The ratio to multiply the stock damage by.
inline double Load(double ps,double impulse) noexcept {
    if(!(ps>0.0) || !(impulse>0.0))return 0.0;
    return 1.0/(kDamagePc/ps+kDamageIc/impulse);
}
inline double DamageRatio(const Wave& w,double stockRadius) noexcept {
    const Wave ref=FreeField(kCalibZ*CubeRootYield(stockRadius),stockRadius);
    const double e0=Load(ref.ps,ref.impulse);
    if(!(e0>0.0) || !w)return 0.0;
    return (std::min)(kDamageMostRatio,Load(w.ps,w.impulse)/e0);
}

// The damage one target takes from one burst: the blast's (the stock damage times DamageRatio, capped above) plus the
// other sources the burst has, each computed on its own and added here. Phase 1 has the blast alone (fragments 0);
// phase 2's fragments (a cased round's side spray by its body's axis, each piece against a penetration threshold)
// come in as `fragments`, their own damage, not through the blast's cap; the two together within kTotalMostRatio
// (TotalWithin).
struct DamageParts { double blast=0,fragments=0; };
inline DamageParts BlastDamage(double stockDamage,const Wave& w,double stockRadius) noexcept {
    DamageParts d;
    d.blast=stockDamage>0.0 ? stockDamage*DamageRatio(w,stockRadius) : 0.0;
    return d;
}
inline double TotalDamage(const DamageParts& d) noexcept { return (std::max)(0.0,d.blast)+(std::max)(0.0,d.fragments); }
// The parts cut to what is left of the burst's whole cap on this target (kTotalMostRatio x `stockDamage`), `dealt` already
// gone to it (the pieces settled ahead of the shock). The pieces take the room first (they arrive first), the blast
// what is left after them.
inline DamageParts TotalWithin(DamageParts d,double stockDamage,double dealt) noexcept {
    double room=stockDamage>0.0 ? (std::max)(0.0,kTotalMostRatio*stockDamage-(std::max)(0.0,dealt)) : 0.0;
    d.fragments=(std::min)((std::max)(0.0,d.fragments),room);
    room-=d.fragments;
    d.blast=(std::min)((std::max)(0.0,d.blast),room);
    return d;
}

// The normally reflected overpressure of an incident Ps (Rankine-Hugoniot, gamma 1.4; Kinney & Graham ch. 5, Glasstone
// & Dolan, "The Effects of Nuclear Weapons" 1977 §3.78): Pr = 2 Ps (7 P0 + 4 Ps) / (7 P0 + Ps), from 2 Ps (weak) to 8 Ps.
inline double ReflectedPressure(double ps) noexcept {
    if(!(ps>0.0))return 0.0;
    return 2.0*ps*(7.0*kP0+4.0*ps)/(7.0*kP0+ps);
}

// What a body is to the wind: its mass (kg), the area it shows the blast (m^2), its drag coefficient and its size across
// the wind (m: the reflection on its front face clears in 3 size / U, Glasstone & Dolan 1977 §4.06).
// `push`: the kind of target it is, for the cap on what one burst may give it (MostPushDv).
// `dragArea`: effective drag cross-section (m^2) during translation (0 => use `area`). For a tumbling human in the
// ground boundary layer this is ~0.58 of the upright standing area (Baker et al. 1983 ch. 9).
enum class PushClass : std::uint8_t { human, insect, vehicle, body };
struct Body { float kg=0,area=0,cd=1,depth=0; PushClass push=PushClass::body; float dragArea=0.0f; };
inline float EffectiveDragArea(const Body& b) noexcept { return b.dragArea>0.0f ? b.dragArea : b.area; }
// The most velocity a blast may give a body (m/s), by its kind:
//  - a man (HumanBase): real ground-hugging blasts knock a soldier over and tumble them low across the ground rather
//    than launching them upright at 45 degrees. Baker et al. 1983 ch. 9: whole-body translation above ~13-16 m/s is
//    already severe/lethal; saturating at 13.5 m/s with low lift (<= 4.2 m/s upward) yields ~3-13 m knockdowns.
//  - a giant insect: the stock slot 47 launches it at about 2 R: 30 m/s for R 15.
//  - a vehicle: the stock gives none; a hull of tonnes takes little from the wave anyway: 10 m/s.
//  - anything else (a corpse's ragdoll, a crate, debris): as an insect, 30 m/s.
constexpr double kMostDvHuman=13.5,kMostDvInsect=30.0,kMostDvVehicle=10.0,kMostDvBody=30.0;
// Human biomechanical blast response thresholds and limits (PlanHumanPush / BoundHumanBlastDv).
constexpr double kHumanBraceDv=1.5;        // m/s: grounded soldier holds stance below this impulse
constexpr double kHumanKnockdownDv=5.0;    // m/s: standing soldier is blown off feet into ragdoll at/above this
constexpr double kHumanShoveMaxSpeed=4.5;  // m/s: peak grounded horizontal stagger speed (Tier 1)
constexpr double kHumanSlideDecel=9.0;     // m/s^2: boot-ground friction decelerating a grounded stagger
constexpr double kHumanAirNudgeMax=4.5;    // m/s: bounded midair nudge for Tier 1
constexpr double kHumanRefusedAirMax=6.0;  // m/s: bounded midair knockback when game refuses knockdown (immunity/FF)
constexpr double kHumanSatScale=14.0;      // m/s: tanh saturation scale for Tier 2 launch speed
constexpr double kHumanMaxUpSpeed=4.2;     // m/s: ceiling on upward blast launch velocity (~0.6 m peak lift at g=14.7)
constexpr double kHumanDownedMinDv=1.5;    // m/s: minimum impulse to push an already-downed ragdoll
constexpr double kHumanCorpseMinDv=1.0;    // m/s: minimum impulse to push a dead human corpse
constexpr float kHumanKnockdownGdiRadius=0.5f;   // > 1e-6 triggers HumanBase ragdoll; ln(0.5) < 0 => 0 stock speed
inline double MostPushDv(PushClass c) noexcept {
    switch(c) {
    case PushClass::human:return kMostDvHuman;
    case PushClass::insect:return kMostDvInsect;
    case PushClass::vehicle:return kMostDvVehicle;
    default:return kMostDvBody;
    }
}
// `dv` cut so the burst's total (`given` m/s so far, its pieces' lengths added) stays within `most`; `given` grows by
// what is let through.
inline Vec3 CapPushDv(Vec3 dv,double most,double* given) noexcept {
    const double len=std::sqrt(static_cast<double>(dv.x)*dv.x+static_cast<double>(dv.y)*dv.y+static_cast<double>(dv.z)*dv.z);
    const double room=(std::max)(0.0,most-(given ? *given : 0.0));
    if(!(len>0.0) || !std::isfinite(len))return Vec3{};
    const double k=len>room ? room/len : 1.0;
    if(given)*given+=len*k;
    return Vec3{static_cast<float>(dv.x*k),static_cast<float>(dv.y*k),static_cast<float>(dv.z*k)};
}
// The impulse (N s) the wave gives the body between t0 and t1 (s after the burst), along the wind (negative: back
// toward the centre). Two loads (§2), integrated over the window within [ta, ta + 4 td]:
//  - the diffraction load: while the front is engulfed, its face holds the reflected pressure and the back face none of
//    it; the excess Pr - P falls to nothing over the clearing time tc = 3 depth / U (Glasstone & Dolan 1977 §4.06-4.08,
//    the drag-type target's front-face loading). The net over the faces is A (Pr - Ps) shape(tau) (1 - (t - ta)/tc).
//    The incident pressure itself reaches every face alike once the body is engulfed: it moves nothing.
//  - the drag: Cd A q(t), q signed with the wind (the suction phase blows back).
inline double PushImpulse(const Wave& w,const Body& b,double t0,double t1) noexcept {
    if(!w || !(b.area>0.0f) || !(t1>t0))return 0.0;
    const double a=(std::max)(t0,w.ta),e=(std::min)(t1,TailEnd(w));
    if(!(e>a))return 0.0;
    const double clearing=3.0*(std::max)(0.0,static_cast<double>(b.depth))/ShockSpeed(w.ps);
    const double excess=ReflectedPressure(w.ps)-w.ps;
    const auto load=[&](double t) noexcept {
        const double p=Pressure(w,t);
        double f=b.cd*DynamicPressure(p);
        if(clearing>0.0 && t-w.ta<clearing)f+=excess*FriedlanderShape((t-w.ta)/w.td,w.decay)*(1.0-(t-w.ta)/clearing);
        return f;
    };
    // Midpoint rule; the steps fine enough for the clearing (a fraction of a millisecond) and the decay (b up to 40 over
    // td): the clearing part, when it lies in the window, is stepped on its own.
    constexpr int kSteps=96;
    const auto integrate=[&](double from,double to) noexcept {
        if(!(to>from))return 0.0;
        const double h=(to-from)/kSteps;
        double sum=0.0;
        for(int i=0;i<kSteps;++i)sum+=load(from+(i+0.5)*h);
        return sum*h;
    };
    const double split=std::clamp(w.ta+clearing,a,e);
    return b.area*(integrate(a,split)+integrate(split,e));
}

// The bodies the game keeps no mass or size for (docs/plans/plan-2026-12-16-explosion-model.md §2 「家族 → 质量/投影面积/Cd」).
// The giant insects are sized by their collision sphere (the cling controller's radius r, from their SGO): their mass is
// chitin-and-tissue density (about 1100 kg/m^3, insect bodies are slightly denser than water) times the part of that
// sphere the body fills, their area the part of the sphere's disc the silhouette covers. The fill parts follow each
// body plan measured on real insects scaled up (a sphere round a leggy body is mostly air):
//  - ant: head, thorax and gaster as three ellipsoids about 0.45 / 0.3 / 0.35 L long and 0.25 L thick inside a sphere
//    of diameter L: about 7 % of its volume; side silhouette about 30 % of its disc. An r 1.5 m giant ant: about 1.1 t.
//  - spider: a smaller body slung between long legs (the sphere set by the leg span): about 4 %, silhouette 20 %.
//  - flyer (bee, wasp, the flying insects): a compact body, wings of no mass: about 6 %, silhouette 30 % (wings edge on).
//  - other insects (worms, larvae): a solid body filling about a third of the sphere, half its disc.
// Drag coefficients: a bluff, leggy body 1.2 (a cylinder across the flow is 1.2 at these Reynolds numbers; Hoerner,
// "Fluid-Dynamic Drag" 1965 ch. 3), a standing man 1.2 at about 0.8 m^2 (Baker et al. 1983 ch. 9, the translation
// model's man), a box-like hull 1.05 (Hoerner: a cube face on).
constexpr double kInsectDensity=1100.0;   // kg/m^3
enum class Shape : std::uint8_t { human, ant, spider, flyer, insect, humanoid, walker, monster, vehicle, body };
struct ShapeRow { float fill,silhouette,cd; };
inline ShapeRow ShapeOf(Shape s) noexcept {
    switch(s) {
    case Shape::ant:return {0.07f,0.30f,1.2f};
    case Shape::spider:return {0.04f,0.20f,1.2f};
    case Shape::flyer:return {0.06f,0.30f,1.2f};
    case Shape::insect:return {0.33f,0.50f,1.0f};
    default:return {0.0f,0.0f,1.0f};
    }
}
// A giant insect of collision radius r (m).
inline Body InsectBody(Shape s,float r) noexcept {
    const ShapeRow row=ShapeOf(s);
    const double rr=std::clamp(static_cast<double>(r),0.2,20.0);
    constexpr double kPi=3.14159265358979;
    Body b;
    b.kg=static_cast<float>(kInsectDensity*row.fill*4.0/3.0*kPi*rr*rr*rr);
    b.area=static_cast<float>(row.silhouette*kPi*rr*rr);
    b.cd=row.cd;
    b.depth=static_cast<float>(rr);
    b.push=PushClass::insect;
    return b;
}
// A man (the human soldiers, the NPCs): `kg` with its weapons (soldier_mass.h SoldierKg; 100 when not read), 0.8 m^2 standing, 1.2, 0.3 m deep.
// A colonist / walker of the game's fixed family mass `kg` (gravity_logic.h FamilyKg): a man scaled to that mass (area
// with the mass's two-thirds power: a 1.5 t colonist, three times a man's height, shows about 7 m^2).
inline Body HumanBody(float kg) noexcept {
    const float m=kg>0.0f ? kg : 100.0f;
    const float scale=std::cbrt(m/100.0f);
    return Body{m,0.8f*scale*scale,1.2f,0.3f*scale,PushClass::human,0.0f};
}
// A human soldier or civilian (HumanBase): `kg` includes kit/exoskeleton (soldier_mass.h SoldierKg; 80 when unread).
// Heavy armour and weapons raise density far more than silhouette (a 260 kg Fencer is ~1.3x wider, not 2x): area
// scales weakly with mass. `dragArea` is the effective tumbling / ground-boundary-layer drag area (~0.58 of standing
// silhouette; Baker et al. 1983 ch. 9 whole-body translation: Cd A ~ 0.50-0.55 m^2 for an adult).
inline Body SoldierBody(float kg) noexcept {
    const float m=kg>0.0f ? kg : 80.0f;
    const double ratio=static_cast<double>(m)/80.0;
    const float area=static_cast<float>(std::clamp(0.80*std::pow(ratio,0.25),0.68,1.12));
    const float depth=static_cast<float>(0.30*std::clamp(std::pow(ratio,0.20),0.90,1.25));
    return Body{m,area,1.2f,depth,PushClass::human,0.58f*area};
}
// Anything else of a known mass: a vehicle (its total mass), a corpse's ragdoll, a container, a debris piece. Its
// envelope from a bulk density (a vehicle's hull is mostly air: a 40 t tank's 7 x 3.5 x 2.5 m envelope is about 300
// kg/m^3; a crate or a corpse about 600), the area that envelope's face shows (its volume's two-thirds power), a box's
// drag.
inline Body MassBody(float kg,bool vehicle) noexcept {
    if(!(kg>0.0f))return Body{};
    const double rho=vehicle ? 300.0 : 600.0;
    const double side=std::cbrt(kg/rho);
    return Body{kg,static_cast<float>(side*side),1.05f,static_cast<float>(side),vehicle ? PushClass::vehicle : PushClass::body,0.0f};
}
// The velocity change of a body from the wave between t0 and t1 (m/s along the wind; negative: toward the centre).
inline double PushDv(const Wave& w,const Body& b,double t0,double t1) noexcept {
    if(!(b.kg>0.0f))return 0.0;
    return PushImpulse(w,b,t0,t1)/b.kg;
}
// Relative-velocity velocity change (m/s along the wind) over [t0, t1] starting from existing velocity `vAlong` along
// the wind direction: drag uses 0.5 rho(P) Cd A_drag (u(P) - v) |u(P) - v| so a moving body never accelerates past
// the wind and overlapping waves naturally diminish as the target approaches wind speed.
inline double PushStepDv(const Wave& w,const Body& b,double vAlong,double t0,double t1) noexcept {
    if(!w || !(b.kg>0.0f) || !(b.area>0.0f) || !(t1>t0) || !std::isfinite(vAlong))return 0.0;
    const double a=(std::max)(t0,w.ta),e=(std::min)(t1,TailEnd(w));
    if(!(e>a))return 0.0;
    const double clearing=3.0*(std::max)(0.0,static_cast<double>(b.depth))/ShockSpeed(w.ps);
    const double excess=ReflectedPressure(w.ps)-w.ps;
    const double dragArea=static_cast<double>(EffectiveDragArea(b));
    const double invMass=1.0/static_cast<double>(b.kg);
    double v=vAlong;
    constexpr int kSteps=96;
    const auto stepRange=[&](double from,double to) noexcept {
        if(!(to>from))return;
        const double h=(to-from)/kSteps;
        for(int i=0;i<kSteps;++i) {
            const double t=from+(i+0.5)*h;
            const double p=Pressure(w,t);
            const double u=WindSpeed(p);
            const double rho=ShockedDensity(p);
            const double du=u-v;
            double f=0.5*rho*b.cd*dragArea*du*std::fabs(du);
            const bool inClearing=clearing>0.0 && t-w.ta<clearing;
            if(inClearing)f+=b.area*excess*FriedlanderShape((t-w.ta)/w.td,w.decay)*(1.0-(t-w.ta)/clearing);
            double dv=f*invMass*h;
            if(!inClearing) {
                if(du>0.0 && dv>du)dv=du;
                else if(du<0.0 && dv<du)dv=du;
            }
            v+=dv;
        }
    };
    const double split=std::clamp(w.ta+clearing,a,e);
    stepRange(a,split);
    stepRange(split,e);
    return v-vAlong;
}
// Peak outward velocity impulse (m/s) a wave gives a body initially at rest across its positive phase [ta, ta + td].
inline double PeakPushDv(const Wave& w,const Body& b) noexcept {
    if(!w)return 0.0;
    return (std::max)(0.0,PushStepDv(w,b,0.0,w.ta,w.ta+w.td));
}

// ---- Human biomechanical blast translation model ------------------------------------------------------------------
enum class HumanTier : std::uint8_t { brace, shove, knockdown };
struct HumanPushPlan {
    HumanTier tier=HumanTier::brace;
    bool requestKnockdown=false;   // pass kHumanKnockdownGdiRadius in GDI so HumanBase enters native ragdoll
    Vec3 vel{};                    // target launch velocity (ragdoll/corpse) or airborne nudge
    Vec3 slideVel{};               // grounded horizontal stagger velocity (walk+0x60 friction slide)
};
inline Vec3 HorizontalUnit(Vec3 rawDir) noexcept {
    const double h=std::sqrt(static_cast<double>(rawDir.x)*rawDir.x+static_cast<double>(rawDir.z)*rawDir.z);
    if(!(h>1e-5) || !std::isfinite(h))return Vec3{0.0f,0.0f,0.0f};
    return Vec3{static_cast<float>(rawDir.x/h),0.0f,static_cast<float>(rawDir.z/h)};
}
// Shapes a blast wind direction for a human knockdown/ragdoll launch: surface blasts run along the ground (Mach stem)
// rather than shooting upright soldiers skyward at 45-60 degrees. Limits upward elevation to a realistic low tumble
// (~8..17.5 deg) so the ragdoll lifts cleanly off the boots, lands quickly, and tumbles instead of soaring.
inline Vec3 ShapeHumanLaunchDir(Vec3 rawDir) noexcept {
    const double rx=rawDir.x,ry=rawDir.y,rz=rawDir.z;
    const double len=std::sqrt(rx*rx+ry*ry+rz*rz);
    if(!(len>1e-5) || !std::isfinite(len))return Vec3{0.0f,0.0f,0.0f};
    const double nx=rx/len,ny=ry/len,nz=rz/len;
    const double hlen=std::sqrt(nx*nx+nz*nz);
    if(hlen<0.15) {
        const double sy=ny>=0.0 ? 0.55 : -0.25;
        const double hx=hlen>1e-5 ? nx/hlen : 1.0;
        const double hz=hlen>1e-5 ? nz/hlen : 0.0;
        const double ch=std::sqrt((std::max)(0.0,1.0-sy*sy));
        return Vec3{static_cast<float>(hx*ch),static_cast<float>(sy),static_cast<float>(hz*ch)};
    }
    const double hx=nx/hlen,hz=nz/hlen;
    const double sy=ny>=-0.10 ? std::clamp(ny*0.45,0.14,0.30) : std::clamp(ny*0.50,-0.25,0.08);
    const double ch=std::sqrt((std::max)(0.0,1.0-sy*sy));
    return Vec3{static_cast<float>(hx*ch),static_cast<float>(sy),static_cast<float>(hz*ch)};
}
inline HumanPushPlan PlanHumanPush(double dvPeak,Vec3 rawDir,bool grounded,bool alreadyDowned,bool dead) noexcept {
    HumanPushPlan p{};
    if(!(dvPeak>0.0) || !std::isfinite(dvPeak))return p;
    if(dead || alreadyDowned) {
        const double minDv=dead ? kHumanCorpseMinDv : kHumanDownedMinDv;
        if(dvPeak<minDv)return p;
        p.tier=HumanTier::knockdown;
        const double speed=kMostDvHuman*std::tanh(dvPeak/kHumanSatScale);
        const Vec3 d=ShapeHumanLaunchDir(rawDir);
        double vy=speed*d.y;
        if(vy>kHumanMaxUpSpeed)vy=kHumanMaxUpSpeed;
        const double vh=std::sqrt((std::max)(0.0,speed*speed-vy*vy));
        const Vec3 h=HorizontalUnit(d);
        p.vel=Vec3{static_cast<float>(h.x*vh),static_cast<float>(vy),static_cast<float>(h.z*vh)};
        return p;
    }
    if(grounded && dvPeak<kHumanBraceDv)return p;
    if(dvPeak<kHumanKnockdownDv) {
        p.tier=HumanTier::shove;
        if(grounded) {
            const double frac=std::clamp((dvPeak-kHumanBraceDv)/(kHumanKnockdownDv-kHumanBraceDv),0.0,1.0);
            const double slideSpeed=frac*kHumanShoveMaxSpeed;
            const Vec3 h=HorizontalUnit(rawDir);
            p.slideVel=Vec3{static_cast<float>(h.x*slideSpeed),0.0f,static_cast<float>(h.z*slideSpeed)};
        } else {
            const double speed=kHumanAirNudgeMax*std::tanh(dvPeak/kHumanKnockdownDv);
            const Vec3 d=ShapeHumanLaunchDir(rawDir);
            const double vy=std::clamp(speed*d.y,-2.0,2.0);
            const double vh=std::sqrt((std::max)(0.0,speed*speed-vy*vy));
            const Vec3 h=HorizontalUnit(d);
            p.vel=Vec3{static_cast<float>(h.x*vh),static_cast<float>(vy),static_cast<float>(h.z*vh)};
        }
        return p;
    }
    p.tier=HumanTier::knockdown;
    p.requestKnockdown=true;
    const double speed=kMostDvHuman*std::tanh(dvPeak/kHumanSatScale);
    const Vec3 d=ShapeHumanLaunchDir(rawDir);
    double vy=speed*d.y;
    if(vy>kHumanMaxUpSpeed)vy=kHumanMaxUpSpeed;
    const double vh=std::sqrt((std::max)(0.0,speed*speed-vy*vy));
    const Vec3 h=HorizontalUnit(d);
    p.vel=Vec3{static_cast<float>(h.x*vh),static_cast<float>(vy),static_cast<float>(h.z*vh)};
    const Vec3 sh=HorizontalUnit(rawDir);
    p.slideVel=Vec3{static_cast<float>(sh.x*kHumanShoveMaxSpeed),0.0f,static_cast<float>(sh.z*kHumanShoveMaxSpeed)};
    return p;
}
// Incremental velocity change to add to a human moving at `vNow` toward blast target `want`: overlapping blasts in the
// same direction saturate smoothly rather than stacking, and total speed never exceeds max(|vNow_h|, maxHoriz) horizontally
// or max(vNow.y, maxUp) vertically.
inline Vec3 BoundHumanBlastDv(Vec3 vNow,Vec3 want,double maxHoriz=kMostDvHuman,double maxUp=kHumanMaxUpSpeed) noexcept {
    const double wh=std::sqrt(static_cast<double>(want.x)*want.x+static_cast<double>(want.z)*want.z);
    double dvx=0.0,dvz=0.0;
    if(wh>1e-5) {
        const double hx=want.x/wh,hz=want.z/wh;
        const double vAlong=vNow.x*hx+vNow.z*hz;
        const double add=(std::max)(0.0,wh-(std::max)(0.0,vAlong));
        dvx=hx*add;
        dvz=hz*add;
        const double nowH=std::sqrt(static_cast<double>(vNow.x)*vNow.x+static_cast<double>(vNow.z)*vNow.z);
        const double capH=(std::max)(nowH,maxHoriz);
        const double nextX=vNow.x+dvx,nextZ=vNow.z+dvz;
        const double nextH=std::sqrt(nextX*nextX+nextZ*nextZ);
        if(nextH>capH && nextH>1e-5) {
            const double s=capH/nextH;
            dvx=nextX*s-vNow.x;
            dvz=nextZ*s-vNow.z;
        }
    }
    double dvy=0.0;
    if(want.y>0.0f) {
        const double targetY=(std::min)(static_cast<double>(want.y),maxUp);
        if(vNow.y<targetY)dvy=targetY-vNow.y;
    } else if(want.y<0.0f) {
        const double targetY=(std::max)(static_cast<double>(want.y),-maxUp);
        if(vNow.y>targetY)dvy=targetY-vNow.y;
    }
    return Vec3{static_cast<float>(dvx),static_cast<float>(dvy),static_cast<float>(dvz)};
}
// Bounds a general (non-human) blast push delta `dv` against current velocity `vNow` so simultaneous salvos never stack
// velocity past max(|vNow|, maxSpeed).
inline Vec3 BoundTargetPushDv(Vec3 vNow,Vec3 dv,double maxSpeed) noexcept {
    if(!(maxSpeed>0.0))return Vec3{};
    const double nowLen=std::sqrt(static_cast<double>(vNow.x)*vNow.x+static_cast<double>(vNow.y)*vNow.y+static_cast<double>(vNow.z)*vNow.z);
    const double cap=(std::max)(nowLen,maxSpeed);
    const double nx=vNow.x+dv.x,ny=vNow.y+dv.y,nz=vNow.z+dv.z;
    const double nextLen=std::sqrt(nx*nx+ny*ny+nz*nz);
    if(!(nextLen>cap) || !(nextLen>1e-5))return dv;
    const double s=cap/nextLen;
    return Vec3{static_cast<float>(nx*s-vNow.x),static_cast<float>(ny*s-vNow.y),static_cast<float>(nz*s-vNow.z)};
}
// Merges a new grounded stagger velocity into an active slide, saturating along the same direction and capping at kHumanShoveMaxSpeed.
inline Vec3 MergeHumanSlide(Vec3 current,Vec3 incoming) noexcept {
    const double ih=std::sqrt(static_cast<double>(incoming.x)*incoming.x+static_cast<double>(incoming.z)*incoming.z);
    if(!(ih>1e-5))return current;
    const double hx=incoming.x/ih,hz=incoming.z/ih;
    const double along=current.x*hx+current.z*hz;
    const double add=(std::max)(0.0,ih-(std::max)(0.0,along));
    double nx=current.x+hx*add,nz=current.z+hz*add;
    const double len=std::sqrt(nx*nx+nz*nz);
    if(len>kHumanShoveMaxSpeed) {
        const double s=kHumanShoveMaxSpeed/len;
        nx*=s;nz*=s;
    }
    return Vec3{static_cast<float>(nx),0.0f,static_cast<float>(nz)};
}
// Advances a grounded stagger slide by `dt` seconds under boot-ground friction `kHumanSlideDecel`.
inline Vec3 DecayHumanSlide(Vec3 slide,double dt) noexcept {
    const double len=std::sqrt(static_cast<double>(slide.x)*slide.x+static_cast<double>(slide.z)*slide.z);
    if(!(len>1e-4) || !(dt>0.0))return Vec3{};
    const double next=(std::max)(0.0,len-kHumanSlideDecel*dt);
    if(!(next>1e-4))return Vec3{};
    const double s=next/len;
    return Vec3{static_cast<float>(slide.x*s),0.0f,static_cast<float>(slide.z*s)};
}

}  // namespace crew::blast
