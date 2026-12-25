// The blast's fragments (docs/plans/plan-2026-12-16-explosion-model.md §4, second version: the cased round's side spray by its
// body's axis, each piece against a penetration threshold), and the families' armour (§4.3, the P-I threshold of hard
// targets). Pure: no Windows, no game memory; blast_fragments.cpp reads the round and the target, blast_wave.cpp settles
// what comes out of here as DamageParts::fragments; tests/blast_fragments_logic_test.cpp drives it offline.
//
// The model, step by step (each again where it is used):
//  1. The ammunition (AmmoSpec): its kind (HE, HE-FRAG, proximity), its casing (small-calibre AA shell, tank / howitzer
//     shell, rocket / missile warhead, grenade, bomb), its charge C (the stock radius's TNT yield, blast_physics_logic.h
//     YieldKg) and case mass M (C times the casing's case-to-charge ratio), and from them:
//       - the initial speed by Gurney (cylinder: sqrt(2E) / sqrt(M/C + 1/2); sphere: sqrt(2E) / sqrt(M/C + 3/5));
//       - the masses by Mott (N(>m) = N0 exp(-sqrt(m / Mk)), N0 = M / (2 Mk), the mean 2 Mk; sqrt(Mk) = B t^(5/6)
//         d^(1/3) (1 + t/d), the wall t and the inside diameter d from C and M), or one designed piece mass (HE-FRAG's
//         scored case, the proximity round's preformed pellets).
//  2. The direction (ZoneTable): the share of the pieces in each 10-degree polar zone from the nose (the axis is the
//     round's velocity at the burst) and their mass there, one table per casing; the side spray (70-110 degrees) holds
//     seven to eight tenths of a cylinder's pieces. Moving rounds throw their pieces forward: each piece's velocity is its
//     static one plus the round's (DynamicZone), which tilts the side spray forward and folds a proximity round's slow
//     pellets into a forward cone.
//  3. The flight: v(r) = v0 exp(-r / lambda), lambda = 2 m / (rho_air Cd A), A = gamma m^(2/3) the mean presented area.
//  4. The hits on a target: the pieces per steradian of each zone (lab frame) times the part of the target's solid angle
//     A / r^2 that lies in it: an expected count per zone and mass, Poisson-drawn by a deterministic seed.
//  5. Each piece against the target's armour (an equivalent steel thickness by family): the de Marre ballistic limit v50;
//     past it the residual speed by Lambert-Jonas (p 2) and the energy 1/2 m vr^2 deals damage, else none (the hit
//     still interrupts). The damage's scale is pinned to the stock damage as the blast's is (§7): a soft man broadside
//     at half the stock radius takes kFragShare of the stock damage on average; a piece at most kPieceMost of it, all
//     the pieces at most kFragMost.
#pragma once
#include "blast_physics_logic.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::blastfrag {

constexpr double kPi=3.14159265358979323846;
constexpr double kDeg=kPi/180.0;

// ---- the ammunition ----------------------------------------------------------------------------------------------

// The fill and its fragmentation (§4; the user, 2026-12-16: 「弹药种类：HE / HE-FRAG / 近炸」).
//  - he: a natural-fragmentation case (Mott's random breakup); every stock explosive round by default.
//  - heFrag: a scored / pre-fragmented case: heavier, broken into pieces of one designed mass (no dust, no big chunks).
//  - proximity: preformed pellets (the AHEAD type: tungsten sub-projectiles let out of the carrier's front by its
//    spin), a forward cone once the round's own speed is added.
enum class AmmoKind : std::uint8_t { he, heFrag, proximity };
// The body (the zone table and the case ratio). none: no case (energy rounds, acid, an enemy's death, a script's): the
// blast alone.
enum class Casing : std::uint8_t { none, smallCalibre, shell, rocket, grenade, bomb };

// The materials. Steel 7850 kg/m^3, tungsten alloy 17000, a cast TNT-class fill 1600.
constexpr double kSteelDensity=7850.0,kTungstenDensity=17000.0,kFillDensity=1600.0;
// Gurney's characteristic speed sqrt(2E) of TNT: about 2440 m/s (Cooper, "Explosives Engineering" 1996, the Gurney
// constants; Comp B about 2700). The stock charges are all TNT-equivalent yields (blast_physics_logic.h), so TNT's.
constexpr double kGurneyTnt=2440.0;
// Mott's constant B for TNT: 0.0640 lb^(1/2) in^(-7/6) (the Mott constants as tabulated for cased charges, e.g. in
// Carlucci & Jacobson, "Ballistics: Theory and Design of Guns and Ammunition" 2008; Comp B 0.0554), in SI
// 0.0640 x sqrt(0.45359237) x 0.0254^(-7/6) = 3.13 kg^(1/2) m^(-7/6).
constexpr double kMottB=3.13;
// A cylinder's fill is about three calibres long; its side wall carries about seven tenths of the case (the rest the
// nose / fuze and the base). Both shape the wall t the Mott formula wants.
constexpr double kFillCalibres=3.0,kWallShare=0.7;
// The mean presented area of a piece of mass m is gamma m^(2/3) (Cauchy: a convex body's mean projected area is a
// quarter of its surface; a steel cube's 1.5 / 7850^(2/3) = 0.0038, natural fragments being flatter and rougher, about
// 0.0045). Tungsten pellets: the cube's 1.5 / 17000^(2/3) = 0.0023.
constexpr double kSteelAreaFactor=0.0045,kTungstenAreaFactor=0.0023;
// A tumbling fragment's drag coefficient, supersonic: about 1.2 (McCleskey 1988, "Drag coefficients for irregular
// fragments", NSWC: about 1 to 1.5 between Mach 1 and 4).
constexpr double kFragmentCd=1.2;
// The air (blast_physics_logic.h kRho0).
constexpr double kAirDensity=blast::kRho0;

// The case-to-charge mass ratio M/C of each casing, from published rounds' masses (the order, not one round):
//  - small-calibre AA HE: 20-35 mm HEI rounds carry 10-15 % of their projectile in fill: about 6.
//  - tank / howitzer HE: the 155 mm M107 is 43 kg with 6.6 kg TNT (body about 36 kg): about 5.
//  - rocket / missile warhead: the 70 mm M151 warhead about 4.3 kg with 1.0 kg Comp B-4: about 3.
//  - hand grenade: the M67 about 0.4 kg with 0.18 kg Comp B: about 1.2.
//  - general-purpose bomb: the Mk 82 241 kg with 87 kg tritonal: about 1.7.
inline double CaseRatio(Casing c) noexcept {
    switch(c) {
    case Casing::smallCalibre:return 6.0;
    case Casing::shell:return 5.0;
    case Casing::rocket:return 3.0;
    case Casing::grenade:return 1.2;
    case Casing::bomb:return 1.7;
    default:return 0.0;
    }
}
// HE-FRAG's scored case is heavier for the same fill (more steel turned into designed pieces): this many times HE's.
constexpr double kHeFragCaseScale=1.25;
// The share of the case that leaves as the base plate (one heavy piece thrown backwards at kBasePlateSpeed of the
// side wall's speed): shells and bombs have a thick base; a rocket's warhead base is the motor's bulkhead (a little); a
// grenade none.
inline double BasePlateShare(Casing c) noexcept {
    switch(c) {
    case Casing::smallCalibre:return 0.08;
    case Casing::shell:return 0.06;
    case Casing::rocket:return 0.03;
    case Casing::bomb:return 0.04;
    default:return 0.0;
    }
}
constexpr double kBasePlateSpeed=0.5;
// The proximity round's pellets: the AHEAD 35 mm carries 152 tungsten pellets of 3.3 g (Rheinmetall's published
// figures); a larger round's pellets scale with its calibre cubed. A small-calibre carrier throws them out by its spin
// and a small expelling charge, not a burst: about kSpinSpread m/s sideways (a cone of about 10 degrees at 1000 m/s, as
// the AHEAD's), a larger warhead by its charge (Gurney).
constexpr double kPelletKg=0.0033,kPelletCalibre=0.035,kSpinSpread=170.0;

struct AmmoSpec {
    AmmoKind kind=AmmoKind::he;
    Casing casing=Casing::none;
    double chargeKg=0.0;     // C, TNT
    double caseKg=0.0;       // M (the pellets' for a proximity round)
    double calibre=0.0;      // m: the inside diameter d (Mott; the pellets' scale)
    double wall=0.0;         // m: t
    double eject=0.0;        // m/s: the static ejection speed (Gurney; a proximity small-calibre round: its spin)
    double mottMk=0.0;       // kg: Mott's Mk (the mean natural piece 2 Mk); 0 with a designed piece
    double pieceKg=0.0;      // kg: the designed piece (HE-FRAG, proximity); 0: Mott's distribution
    double areaFactor=kSteelAreaFactor;
    double basePlate=0.0;    // kg: the base plate (one piece), out of caseKg
    explicit operator bool() const noexcept { return casing!=Casing::none && caseKg>0.0 && eject>0.0; }
};

// Gurney's initial speed (m/s) for a case-to-charge ratio, a cylinder or a sphere (Gurney 1943; Cooper 1996 ch. 27).
inline double GurneyCylinder(double caseToCharge) noexcept { return kGurneyTnt/std::sqrt((std::max)(0.0,caseToCharge)+0.5); }
inline double GurneySphere(double caseToCharge) noexcept { return kGurneyTnt/std::sqrt((std::max)(0.0,caseToCharge)+0.6); }
// Mott's Mk (kg) for a wall t and an inside diameter d (m): (B t^(5/6) d^(1/3) (1 + t/d))^2.
inline double MottMk(double wall,double calibre) noexcept {
    if(!(wall>0.0) || !(calibre>0.0))return 0.0;
    const double s=kMottB*std::pow(wall,5.0/6.0)*std::cbrt(calibre)*(1.0+wall/calibre);
    return s*s;
}

// The default ammunition of a stock explosive round of this casing and stock radius: the charge the radius is
// (YieldKg), the case its ratio, the rest from both (§4). kind: what the weapon is set to fire (blast_fragments.h
// SetWeaponAmmo; HE when nothing is set).
inline AmmoSpec DefaultSpec(Casing casing,AmmoKind kind,double stockRadius) noexcept {
    AmmoSpec a;
    a.kind=kind;a.casing=casing;
    const double c=blast::YieldKg(stockRadius);
    const double ratio=CaseRatio(casing);
    if(casing==Casing::none || !(c>0.0) || !(ratio>0.0)){a.casing=Casing::none;return a;}
    a.chargeKg=c;
    a.caseKg=c*ratio*(kind==AmmoKind::heFrag ? kHeFragCaseScale : 1.0);
    const bool sphere=casing==Casing::grenade;
    // The fill's diameter: a cylinder kFillCalibres long, or a sphere; the wall from the case spread over the body.
    if(sphere) {
        a.calibre=std::cbrt(6.0*c/(kPi*kFillDensity));
        a.wall=a.caseKg/(kSteelDensity*kPi*a.calibre*a.calibre);
    } else {
        a.calibre=std::cbrt(4.0*c/(kPi*kFillDensity*kFillCalibres));
        a.wall=kWallShare*a.caseKg/(kSteelDensity*kPi*a.calibre*kFillCalibres*a.calibre);
    }
    const double mc=a.caseKg/c;
    a.eject=sphere ? GurneySphere(mc) : GurneyCylinder(mc);
    switch(kind) {
    case AmmoKind::he:
        a.mottMk=MottMk(a.wall,a.calibre);
        a.basePlate=a.caseKg*BasePlateShare(casing);
        break;
    case AmmoKind::heFrag:   // the scored pieces: Mott's mean, one mass
        a.pieceKg=2.0*MottMk(a.wall,a.calibre);
        a.basePlate=a.caseKg*BasePlateShare(casing);
        break;
    case AmmoKind::proximity: {
        const double scale=a.calibre/kPelletCalibre;
        a.pieceKg=kPelletKg*scale*scale*scale;
        a.areaFactor=kTungstenAreaFactor;
        if(casing==Casing::smallCalibre)a.eject=kSpinSpread;
        break;
    }
    }
    if(!(a.mottMk>0.0) && !(a.pieceKg>0.0))a.casing=Casing::none;
    return a;
}

// ---- the direction -----------------------------------------------------------------------------------------------

// Each 10-degree polar zone from the nose (0) to the base (17): the share of the pieces thrown into it (summing to 1
// once normalised) and their mass against the case's mean (the nose's fuze and ogive and the base break into heavier
// pieces than the side wall). Static: the round at rest.
constexpr int kZones=18;
struct ZoneTable { double share[kZones]; double mass[kZones]; };

// The tables. An arena test counts and weighs the pieces caught in each 10-degree polar zone round the round; the
// tables below give the shape such records have, at the order the open literature describes, not one round's record
// (the US Army "Engineering Design Handbook: Warheads -- General", AMCP 706-290, 1964: a cylindrical charge's pieces
// leave close to the normal of its wall, tilted a few degrees by the detonation's sweep (Taylor's angle); Carlucci &
// Jacobson 2008, the fragmentation chapter: the arena test's polar zones, the side spray of a cased cylinder holding
// most of the count, the nose and the base a little and heavier). The nose zones are kept under half the uniform
// density (a few heavy fuze and ogive pieces), the base's a little more. A uniform sphere would put 34 % of the pieces in
// 70-110 degrees; these put 70-80 % there (§4.1), the peak zones about three times the uniform density per steradian
// (the band as a whole can be at most 1 / 0.34 = 2.9 times: §4.1's 3-6 times is the peak's).
//  - small-calibre (20-40 mm HE(I)): a short body, the fuze and base a large part of it: the widest band, 70 %.
//  - shell (tank HE, howitzer): 76 %.
//  - rocket / missile warhead, bomb: a long thin wall: 80 %.
inline constexpr ZoneTable kSmallCalibreZones{
    {0.5,0.5,1.0,2.0,2.5,3.5,6.0,12.0,24.0,24.0,10.0,5.0,4.5,2.0,1.2,0.5,0.3,0.5},
    {2.0,2.0,1.6,1.3,1.1,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.1,1.2,1.3,1.5,1.6,1.6}};
inline constexpr ZoneTable kShellZones{
    {0.3,0.4,0.6,1.2,1.5,2.0,5.0,13.0,27.0,26.0,10.0,4.0,3.8,1.6,1.2,1.0,0.8,0.6},
    {2.0,2.0,2.0,1.3,1.3,1.3,1.0,1.0,1.0,1.0,1.0,1.0,1.2,1.2,1.2,1.6,1.6,1.6}};
inline constexpr ZoneTable kRocketZones{
    {0.3,0.3,0.4,0.8,1.0,1.5,4.0,14.0,29.0,27.0,10.0,4.0,3.1,1.5,1.2,0.9,0.6,0.4},
    {1.8,1.8,1.5,1.2,1.1,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.1,1.2,1.3,1.4,1.4}};
// A grenade's near-spherical body: each zone its solid angle's share (uniform per steradian), less in the first two
// (the fuze assembly: kFuzeShadow), its notched liner's pieces of one size.
constexpr double kFuzeShadow=0.6;
// The proximity pellets. A small-calibre carrier (the AHEAD type) lets its pellets go with the spin's tangential speeds
// (every radius of the payload its own): in the carrier's frame a spread every way at up to kSpinSpread, taken as
// uniform per steradian; the round's own speed, far above it, folds the whole spread into a filled forward cone of
// half-angle asin(u / V) (DynamicZone; about 10 degrees at 1000 m/s). A larger proximity warhead's pellets are its
// charge's, thrown as its casing's table.
inline ZoneTable UniformZones(double fuzeShadow) noexcept {
    ZoneTable t{};
    for(int j=0;j<kZones;++j) {
        t.share[j]=0.5*(std::cos(10.0*j*kDeg)-std::cos(10.0*(j+1)*kDeg))*(j<2 ? fuzeShadow : 1.0);
        t.mass[j]=1.0;
    }
    return t;
}
inline ZoneTable Zones(Casing casing,AmmoKind kind) noexcept {
    if(kind==AmmoKind::proximity && casing==Casing::smallCalibre)return UniformZones(1.0);
    switch(casing) {
    case Casing::smallCalibre:return kSmallCalibreZones;
    case Casing::shell:return kShellZones;
    case Casing::rocket:
    case Casing::bomb:return kRocketZones;
    case Casing::grenade:return UniformZones(kFuzeShadow);
    default:return ZoneTable{};
    }
}
// The table's count shares summed (to normalise) and the 70-110 degree band's part of them.
inline double ShareSum(const ZoneTable& t) noexcept { double s=0.0; for(double v:t.share)s+=v; return s; }
inline double SideSprayShare(const ZoneTable& t) noexcept {
    const double s=ShareSum(t);
    return s>0.0 ? (t.share[7]+t.share[8]+t.share[9]+t.share[10])/s : 0.0;
}
// Uniform density on the sphere in a zone: its solid angle over 4 pi.
inline double ZoneSolidAngle(double a,double b) noexcept { return 2.0*kPi*std::fabs(std::cos(a)-std::cos(b)); }

// A static zone as it leaves a moving round: each piece's velocity is its static one (speed u, polar angle phi from the
// axis) plus the round's (V along the axis): its lab polar angle atan2(u sin phi, u cos phi + V), its lab speed
// |u + V|. The zone's image is the band of lab angles [lo, hi] its static band maps to (sampled: with V > u the map
// folds back), its speed the image of the zone's middle.
struct LabZone { double lo=0.0,hi=0.0,speed=0.0,solid=0.0; };
inline double LabAngle(double u,double phi,double v) noexcept { return std::atan2(u*std::sin(phi),u*std::cos(phi)+v); }
inline double LabSpeed(double u,double phi,double v) noexcept { return std::sqrt((std::max)(0.0,u*u+v*v+2.0*u*v*std::cos(phi))); }
inline LabZone DynamicZone(int j,double u,double v) noexcept {
    LabZone z;
    const double a=10.0*j*kDeg,b=10.0*(j+1)*kDeg;
    constexpr int kSamples=9;
    z.lo=kPi;z.hi=0.0;
    for(int i=0;i<kSamples;++i) {
        const double phi=a+(b-a)*i/(kSamples-1);
        const double l=LabAngle(u,phi,v);
        z.lo=(std::min)(z.lo,l);z.hi=(std::max)(z.hi,l);
    }
    z.speed=LabSpeed(u,0.5*(a+b),v);
    // At least a hair of solid angle (a ring of pieces all leaving at one lab angle: spread by their own scatter).
    constexpr double kLeastSpread=0.5*kDeg;
    if(z.hi-z.lo<kLeastSpread){const double m=0.5*(z.lo+z.hi);z.lo=(std::max)(0.0,m-0.5*kLeastSpread);z.hi=(std::min)(kPi,m+0.5*kLeastSpread);}
    z.solid=ZoneSolidAngle(z.lo,z.hi);
    return z;
}

// ---- the masses --------------------------------------------------------------------------------------------------

// Mott's distribution cut into bins of s = sqrt(m / Mk) (s is exponentially distributed: N(>m) = N0 e^-s): each bin's
// share of the count and its mean mass over Mk (the integral of s^2 e^-s over the bin, (s^2 + 2s + 2) e^-s).
constexpr int kMassBins=7;
inline constexpr double kMottEdges[kMassBins+1]={0.0,0.5,1.0,1.5,2.0,3.0,4.5,1.0e9};
struct MassBin { double share=0.0,mass=0.0; };   // mass: kg
inline double MottTail(double s) noexcept { return s>700.0 ? 0.0 : (s*s+2.0*s+2.0)*std::exp(-s); }
inline MassBin MottBin(int k,double mk) noexcept {
    const double a=kMottEdges[k],b=kMottEdges[k+1];
    const double share=std::exp(-a)-(b>700.0 ? 0.0 : std::exp(-b));
    MassBin m;
    m.share=share;
    m.mass=share>0.0 ? mk*(MottTail(a)-MottTail(b))/share : 0.0;
    return m;
}
// The spec's bins: Mott's seven, or the designed piece alone (bin 0, share 1).
inline int BinCount(const AmmoSpec& a) noexcept { return a.pieceKg>0.0 ? 1 : kMassBins; }
inline MassBin Bin(const AmmoSpec& a,int k) noexcept {
    if(a.pieceKg>0.0)return MassBin{1.0,a.pieceKg};
    return MottBin(k,a.mottMk);
}
// The mean piece of the spec (kg): 2 Mk, or the designed one.
inline double MeanPiece(const AmmoSpec& a) noexcept { return a.pieceKg>0.0 ? a.pieceKg : 2.0*a.mottMk; }

// ---- the flight --------------------------------------------------------------------------------------------------

inline double PresentedArea(double kg,double areaFactor) noexcept { return areaFactor*std::pow((std::max)(kg,0.0),2.0/3.0); }
// The distance (m) over which a piece's speed falls by e: 2 m / (rho_air Cd A).
inline double DecayLength(double kg,double areaFactor) noexcept {
    const double a=PresentedArea(kg,areaFactor);
    return a>0.0 ? 2.0*kg/(kAirDensity*kFragmentCd*a) : 0.0;
}
inline double SpeedAt(double v0,double range,double lambda) noexcept { return lambda>0.0 ? v0*std::exp(-range/lambda) : 0.0; }
// The time (s) a piece takes to fly `range`: the integral of dr / v0 e^(-r/lambda) = lambda / v0 (e^(r/lambda) - 1).
inline double FlightTime(double v0,double range,double lambda) noexcept {
    if(!(v0>0.0))return 1.0e9;
    if(!(lambda>0.0))return range/v0;
    const double x=range/lambda;
    return x>50.0 ? 1.0e9 : lambda/v0*std::expm1(x);
}

// ---- the armour --------------------------------------------------------------------------------------------------

// What a target is to the pieces and to the shock (§4.3): an equivalent thickness of mild steel (m) for the ballistic
// limit, and the share of the calibration load (blast_physics_logic.h: the P-I load at half the stock radius) its hull
// takes before the shock hurts it at all (blast: see BlastFactor). By family; a weak part (a Deroy's joint, a ship's
// hatch: damagestats.h WeakPartObject) as `exposed`.
//  - soft: giant ants, bees, the soft-bodied (worms, mermen, small dragons, squids): skin and soft cuticle, 0.08 mm
//    (a 1 g steel piece's limit about 60 m/s: the wound-ballistics literature puts skin penetration by gram-sized
//    steel fragments at some tens of m/s, about 50-70).
//  - human: the EDF soldiers (combat dress and light armour plates): 0.15 mm.
//  - medium: the spiders, the Nephila, the armoured aliens (HumanoidBase): exoskeleton / armour, 1 mm (a steel
//    helmet's order: about 1 mm of steel stopping gram fragments up to some hundreds of m/s).
//  - exposed: a weak part of a hard target: 1 mm.
//  - kaiju: a monster's hide: 3 mm.
//  - hardLight: small drones, light scout UFOs, Berserkers: 3 mm fragment steel, 30 mm RHA.
//  - hard: heavy robots, Deroy, ships (motherships, carriers, fortress parts, time ship): 6 mm fragment steel, 150 mm RHA.
//  - vehicle: light / medium EDF vehicles and walkers: 10 mm fragment steel, 120 mm RHA.
//  - vehicleHeavy: main battle tanks and superheavy armour (Blacker, Varius, Titan, Epsilon, Apocalypse, Sturmtiger):
//    18 mm fragment steel, 350 mm RHA.
enum class Armour : std::uint8_t { none, soft, human, medium, exposed, kaiju, hardLight, hard, vehicle, vehicleHeavy };
struct ArmourRow {
    double steel;       // m: thin-cover / exoskeleton mild steel for gram-sized fragment ballistic limit (de Marre)
    double blastShare;  // legacy relative share kept for ShareFactor callers
    double rhaMm;       // mm: structural equivalent RHA for direct-fire AP / HEAT / railgun penetration
    double blastPc;     // Pa: absolute P-I overpressure asymptote (0 = soft/human, unattenuated stock calibration)
    double blastIc;     // Pa s: absolute P-I impulse asymptote (separates 20/30 mm HE from 120/155/380 mm overpressure)
};
inline ArmourRow ArmourOf(Armour a) noexcept {
    switch(a) {
    case Armour::soft:         return {0.08e-3, 0.00,   1.0,      0.0,    0.0};
    case Armour::human:        return {0.15e-3, 0.00,   3.0,      0.0,    0.0};
    case Armour::medium:       return {1.00e-3, 0.35,  20.0, 120.0e3,   40.0};
    case Armour::exposed:      return {1.00e-3, 0.35,  15.0, 120.0e3,   40.0};
    case Armour::kaiju:        return {3.00e-3, 0.50,  70.0, 220.0e3,  180.0};
    case Armour::hardLight:    return {3.00e-3, 0.55,  30.0, 180.0e3,   80.0};
    case Armour::hard:         return {6.00e-3, 0.70, 150.0, 280.0e3,  300.0};
    case Armour::vehicle:      return {10.0e-3, 0.80, 120.0, 320.0e3,  420.0};
    case Armour::vehicleHeavy: return {18.0e-3, 0.90, 350.0, 450.0e3,  700.0};
    default:                   return {0.0,     0.0,    0.0,      0.0,    0.0};
    }
}
constexpr bool IsSoftArmour(Armour a) noexcept { return a==Armour::soft || a==Armour::human; }
constexpr bool CanRicochetArmour(Armour a) noexcept { return a==Armour::hard || a==Armour::vehicle || a==Armour::vehicleHeavy; }

// The ballistic limit (m/s) of a piece of mass m against e of mild steel, de Marre's form m v50^2 = K^2 d^1.5 e^1.4
// (d the piece's presented-area diameter; the THOR equations' power-law shape), K fitted so a 1.1 g steel piece (the
// 17-grain fragment simulator's mass) is stopped by 1.2 mm of hard steel up to about 400 m/s, a steel helmet's order.
// The same piece then needs about 1300 m/s to hole 6.35 mm of plate: the order of the simulators' published limits.
constexpr double kDeMarreK=55950.0;
inline double BallisticLimit(double kg,double areaFactor,double steel) noexcept {
    if(!(kg>0.0))return 1.0e9;
    if(!(steel>0.0))return 0.0;
    const double d=2.0*std::sqrt(PresentedArea(kg,areaFactor)/kPi);
    return kDeMarreK*std::pow(d,0.75)*std::pow(steel,0.7)/std::sqrt(kg);
}
// Lambert-Jonas: the residual speed past the limit, vr = a (v^p - v50^p)^(1/p) with p 2 and a 1 (a = m / (m + the
// plug's mass): a thin plate's plug is light next to the piece); 0 at or below the limit.
inline double ResidualSpeed(double v,double v50) noexcept { return v>v50 ? std::sqrt(v*v-v50*v50) : 0.0; }

// The shock against a hull (§4.3: 「冲击波对硬目标同理：P–I 判据的阈值按目标家族给」): the wave's P-I load as a share
// of the calibration load (rho = E / E_ref; 1 at half the stock radius in the open) must pass the family's share h
// before it hurts at all; past it the excess does: factor max(0, 1 - h / rho) on the blast's damage. h 0 (soft, human)
// keeps the blast as it is; a hard hull takes a part near the charge and nothing further out (only the interruption).
inline double LoadShare(const blast::Wave& w,double stockRadius) noexcept {
    const blast::Wave ref=blast::FreeField(blast::kCalibZ*blast::CubeRootYield(stockRadius),stockRadius);
    const double e0=blast::Load(ref.ps,ref.impulse);
    if(!(e0>0.0) || !w)return 0.0;
    return blast::Load(w.ps,w.impulse)/e0;
}
// The factor for a load share already known (rho: one wave's LoadShare, or a wave train's summed share,
// blast_propagation_logic.h TrainLoadShare).
inline double ShareFactor(Armour a,double rho) noexcept {
    const double h=ArmourOf(a).blastShare;
    if(!(h>0.0))return 1.0;
    return rho>h ? 1.0-h/rho : 0.0;
}
inline double BlastFactor(Armour a,const blast::Wave& w,double stockRadius) noexcept {
    return ShareFactor(a,LoadShare(w,stockRadius));
}
// Absolute P-I overpressure factor against an armoured hull (2026-12-17 ammo redesign): replaces the weapon-relative
// ShareFactor in blast_wave.cpp so small-calibre HE (20/30 mm, tiny impulse) cannot hit heavy armour for full damage,
// while 155/380 mm artillery and bombs still overpressure it. Keeps a small floor (kBlastNoPenFloor) on close high-
// overpressure hits so players still see chip damage + stagger (user, 2026-12-17: 「保底伤害 + 硬直」), 0 further out.
constexpr double kBlastNoPenFloor=0.12;
constexpr double kBlastKneeLow=0.30,kBlastKneeSpan=2.20;
inline double AbsoluteBlastFactor(Armour a,double ps,double impulse) noexcept {
    const ArmourRow r=ArmourOf(a);
    if(!(r.blastPc>0.0) || !(r.blastIc>0.0))return 1.0;
    if(!(ps>0.0) || !(impulse>0.0))return 0.0;
    const double e=1.0/(r.blastPc/ps+r.blastIc/impulse);
    const double floor=(ps>=2.0*r.blastPc && e>=0.02) ? kBlastNoPenFloor : 0.0;
    if(e<=kBlastKneeLow)return floor;
    return std::clamp((e-kBlastKneeLow)/kBlastKneeSpan,floor,1.0);
}

// ---- the hits ----------------------------------------------------------------------------------------------------

// The game's scale (§7: the stock damage kept where the blast is calibrated). A soft man (0.8 m^2, human armour) broadside
// to a round at rest at half the stock radius takes, on average, kFragShare of the stock damage from the pieces (on top
// of the blast's); one piece at most kPieceMost of it; all of one burst's at most kFragMost. Tuning constants, not
// physics (as blast_physics_logic.h kDamageMostRatio): kFragShare 0 turns the pieces' damage off, their hits still
// interrupting. Over them all, the burst's whole damage on one target, pieces and blast together, is at most
// blast_physics_logic.h kTotalMostRatio (2) times the stock damage (TotalWithin, in blast_wave.cpp: the pieces settled
// ahead of the shock count against it, the shock takes only what is left).
constexpr double kFragShare=0.5;
constexpr double kPieceMost=0.5;
constexpr double kFragMost=1.4;
constexpr double kReferenceArea=0.8;   // m^2: the man of blast_physics_logic.h HumanBody

// The burst as the pieces see it: the axis (unit: the round's velocity at the burst; up for a round at rest) and the
// round's speed along it (m/s).
struct Motion { blast::Vec3 axis{0.0f,1.0f,0.0f}; double speed=0.0; };
// A target as the pieces see it: the unit direction from the burst to it, its range (m), the area it shows the burst
// (m^2), its armour.
struct Aim { blast::Vec3 dir{}; double range=0.0,area=0.0; Armour armour=Armour::none; };

inline double Dot(const blast::Vec3& a,const blast::Vec3& b) noexcept {
    return static_cast<double>(a.x)*b.x+static_cast<double>(a.y)*b.y+static_cast<double>(a.z)*b.z;
}
// The part of a target's solid angle (a disc of half-angle alpha about lab polar angle theta, spread over the band
// [theta - alpha, theta + alpha] by solid angle) that lies in the lab band [lo, hi].
inline double BandShare(double theta,double alpha,double lo,double hi) noexcept {
    const double a=(std::max)(0.0,theta-alpha),b=(std::min)(kPi,theta+alpha);
    const double whole=ZoneSolidAngle(a,b);
    if(!(whole>0.0))return (theta>=lo && theta<=hi) ? 1.0 : 0.0;
    const double x=(std::max)(a,lo),y=(std::min)(b,hi);
    return y>x ? ZoneSolidAngle(x,y)/whole : 0.0;
}

// One kind of piece reaching the target: the expected count, the speed at the target, the mass, the flight time.
struct Stream { double expected=0.0,speed=0.0,kg=0.0,time=0.0,areaFactor=kSteelAreaFactor; };
// Visits every stream (zone x mass bin, then the base plate) the burst sends the target: f(const Stream&).
template<class F> void ForEachStream(const AmmoSpec& a,const Motion& m,const Aim& t,F&& f) {
    if(!a || !(t.range>0.0) || !(t.area>0.0))return;
    const ZoneTable zt=Zones(a.casing,a.kind);
    double weighted=0.0;   // the count's mean mass factor: sum share x mass factor
    for(int j=0;j<kZones;++j)weighted+=zt.share[j]*zt.mass[j];
    const double piece=MeanPiece(a);
    const double fragKg=a.caseKg-a.basePlate;
    if(!(weighted>0.0) || !(piece>0.0) || !(fragKg>0.0))return;
    const double count=fragKg/(piece*weighted);   // pieces per unit share
    // The target's solid angle (at most a hemisphere: a target that close is wrapped round the burst) and its place.
    const double solid=(std::min)(2.0*kPi,t.area/(t.range*t.range));
    const double alpha=(std::min)(kPi*0.5,std::sqrt(solid/kPi));
    const double theta=std::acos(std::clamp(Dot(t.dir,m.axis),-1.0,1.0));
    const double v=(std::max)(0.0,m.speed);
    for(int j=0;j<kZones;++j) {
        if(!(zt.share[j]>0.0))continue;
        const LabZone z=DynamicZone(j,a.eject,v);
        const double part=BandShare(theta,alpha,z.lo,z.hi);
        if(!(part>0.0) || !(z.solid>0.0))continue;
        const double pieces=count*zt.share[j]*solid*part/z.solid;   // the zone's pieces per steradian x the target's
        for(int k=0;k<BinCount(a);++k) {
            const MassBin b=Bin(a,k);
            const double kg=b.mass*zt.mass[j];
            const double lambda=DecayLength(kg,a.areaFactor);
            Stream s;
            s.expected=pieces*b.share;
            s.kg=kg;
            s.speed=SpeedAt(z.speed,t.range,lambda);
            s.time=FlightTime(z.speed,t.range,lambda);
            s.areaFactor=a.areaFactor;
            if(s.expected>0.0)f(s);
        }
    }
    if(a.basePlate>0.0) {   // one piece, backwards, slower
        const LabZone z=DynamicZone(kZones-1,a.eject*kBasePlateSpeed,v);
        const double part=BandShare(theta,alpha,z.lo,z.hi);
        if(part>0.0 && z.solid>0.0) {
            const double lambda=DecayLength(a.basePlate,kSteelAreaFactor);
            Stream s;
            s.expected=(std::min)(1.0,solid*part/z.solid);
            s.kg=a.basePlate;
            s.speed=SpeedAt(z.speed,t.range,lambda);
            s.time=FlightTime(z.speed,t.range,lambda);
            f(s);
        }
    }
}
// The energy (J) a stream's piece leaves in the target past its armour: 1/2 m vr^2.
inline double PieceEnergy(const Stream& s,Armour armour) noexcept {
    const double vr=ResidualSpeed(s.speed,BallisticLimit(s.kg,s.areaFactor,ArmourOf(armour).steel));
    return 0.5*s.kg*vr*vr;
}
// The expected energy (J) the burst leaves in the target (no draw).
inline double ExpectedEnergy(const AmmoSpec& a,const Motion& m,const Aim& t) noexcept {
    double e=0.0;
    ForEachStream(a,m,t,[&](const Stream& s){e+=s.expected*PieceEnergy(s,t.armour);});
    return e;
}
// The calibration energy (J): the reference man broadside to the round at rest, at half the stock radius (above).
inline double ReferenceEnergy(const AmmoSpec& a,double stockRadius) noexcept {
    Motion m;m.axis=blast::Vec3{0.0f,1.0f,0.0f};m.speed=0.0;
    Aim t;t.dir=blast::Vec3{1.0f,0.0f,0.0f};t.range=blast::kCalibZ*blast::CubeRootYield(stockRadius);
    t.area=kReferenceArea;t.armour=Armour::human;
    return ExpectedEnergy(a,m,t);
}

// A deterministic draw (splitmix64): the same burst and target give the same pieces on every machine that computes them.
struct Rng {
    std::uint64_t s;
    explicit Rng(std::uint64_t seed) noexcept : s(seed) {}
    std::uint64_t Next() noexcept {
        std::uint64_t z=(s+=0x9E3779B97F4A7C15ull);
        z=(z^(z>>30))*0xBF58476D1CE4E5B9ull;
        z=(z^(z>>27))*0x94D049BB133111EBull;
        return z^(z>>31);
    }
    double Uniform() noexcept { return (static_cast<double>(Next()>>11)+0.5)*(1.0/9007199254740992.0); }   // (0, 1)
};
// A Poisson count of mean `mean`: Knuth's product below kPoissonNormal, the normal approximation (rounded, at least 0)
// above it.
constexpr double kPoissonNormal=40.0;
inline std::uint32_t Poisson(double mean,Rng& r) noexcept {
    if(!(mean>0.0))return 0;
    if(mean<kPoissonNormal) {
        const double limit=std::exp(-mean);
        double p=1.0;
        std::uint32_t n=0;
        for(;;) {
            p*=r.Uniform();
            if(p<=limit)return n;
            ++n;
        }
    }
    const double u1=r.Uniform(),u2=r.Uniform();
    const double z=std::sqrt(-2.0*std::log(u1))*std::cos(2.0*kPi*u2);
    const double n=std::floor(mean+std::sqrt(mean)*z+0.5);
    return n>0.0 ? static_cast<std::uint32_t>((std::min)(n,4.0e9)) : 0u;
}
// The seed of a burst and a target: their places to the centimetre (both machines see the same burst at about the
// same place; only the machine that settles the damage uses it: docs/re/explosion-re.md §4) and the body hit.
inline std::uint64_t Seed(const float* centre,const float* point,std::uint32_t body) noexcept {
    std::uint64_t h=0xCBF29CE484222325ull;
    const auto mix=[&](std::uint64_t v){h^=v;h*=0x100000001B3ull;h^=h>>29;};
    for(int i=0;i<3;++i)mix(static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(centre[i]*100.0f))));
    for(int i=0;i<3;++i)mix(static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(point[i]*100.0f))));
    mix(body);
    return h;
}

// What one burst's pieces do to one target: the damage (the stock damage's scale, capped), the pieces that holed it and
// those its armour stopped (hits all the same: they interrupt), and when the first of them arrives (s after the burst).
struct Strike {
    double damage=0.0;
    std::uint32_t pierced=0,stopped=0;
    double at=0.0;
    explicit operator bool() const noexcept { return pierced+stopped>0; }
};
inline Strike Draw(const AmmoSpec& a,const Motion& m,const Aim& t,double stockDamage,double referenceEnergy,Rng& r) noexcept {
    Strike out;
    out.at=1.0e9;
    const double scale=referenceEnergy>0.0 && stockDamage>0.0 ? stockDamage*kFragShare/referenceEnergy : 0.0;
    const double pieceCap=stockDamage>0.0 ? stockDamage*kPieceMost : 0.0;
    ForEachStream(a,m,t,[&](const Stream& s) {
        const std::uint32_t n=Poisson(s.expected,r);
        if(!n)return;
        const double e=PieceEnergy(s,t.armour);
        if(e>0.0){out.pierced+=n;out.damage+=n*(std::min)(pieceCap,scale*e);}
        else out.stopped+=n;
        out.at=(std::min)(out.at,s.time);
    });
    out.damage=(std::min)(out.damage,stockDamage>0.0 ? stockDamage*kFragMost : 0.0);
    if(!out)out.at=0.0;
    return out;
}

}  // namespace crew::blastfrag
