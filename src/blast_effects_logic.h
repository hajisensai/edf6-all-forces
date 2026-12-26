// The explosion model's ground, fire and structure effects (blast_effects.cpp; docs/plans/plan-2026-12-16-explosion-model.md
// §5 the fireball, §6 the crater and the ejecta, §9 a building's parts by the overpressure): what a charge of W kg TNT
// does to the ground under it (a crater or none by its scaled height / burial, its lip, the ejecta thrown out of it, the
// part of its air blast the ground takes), the fireball it makes, the buoyant thermal a big one becomes (its rise, the
// inflow wind at the ground under it), and whether a building part at a range breaks. Pure: no Windows, no game memory;
// tests/blast_effects_logic_test.cpp drives it offline.
//
// Sources of the constants (each again where it is used):
//  - Craters: Cooper, "Explosives Engineering" (Wiley-VCH 1996) ch. 26 and the US Army TM 5-855-1 (1986) ch. 4 cratering
//    curves (apparent crater radius against the scaled depth of burst for TNT in soils and rock): a contact burst's
//    apparent radius about 0.4-0.55 m/kg^(1/3) in soil, the largest crater at a scaled burial of about 0.5-1 m/kg^(1/3)
//    (about twice the contact burst's), none at the surface past about 1.6-2 m/kg^(1/3) (a mound, then a camouflet: the
//    cavity stays underground), rock and pavement a third to a half of soil's; the apparent depth about 0.4-0.5 of the
//    apparent radius, the lip about a quarter to a third of the apparent depth high, the ejecta lip out to about 1.5-2 radii.
//    A burst above the ground scours no crater past a scaled height of about 0.5 (plan §6).
//  - Ejecta: Housen & Holsapple, "Ejecta from impact craters" (Icarus 211, 2011), the launch speed of material from a
//    radius x of a crater of radius R: v = C1 sqrt(g R) (x/R)^(-1/mu), mu 0.41 and C1 0.55 for dry soil / sand. A buried
//    charge throws its ejecta steeper and narrower (TM 5-855-1 ch. 4: the mound's vent).
//  - Hazardous debris: a piece of 79 J (58 ft-lb) or more at its impact is hazardous to a person (US DoD 6055.09-M, the
//    hazardous fragment criterion).
//  - The air blast of a buried charge: the part of the yield left to the air falls about exponentially with the scaled
//    burial (TM 5-855-1 ch. 3, the coupling of buried charges: at 0.3-0.4 m/kg^(1/3) the air blast is a third or less of a
//    surface burst's). A contact burst on flat ground is the calibration point of the whole model (plan §7: the stock
//    damage at half the stock radius on open flat ground): the ground's reflection there is the propagation's to model.
//  - The fireball: plan §5 (from the HE fireball measurements it cites: radius 1.5-2 W^(1/3) m, tens of milliseconds;
//    TNT's afterburn a little bigger; thermobaric charges burn most of their energy in the air, a fireball about half
//    again as wide burning many times longer).
//  - The thermal: Morton, Taylor & Turner, "Turbulent gravitational convection from maintained and instantaneous sources"
//    (Proc. R. Soc. A 234, 1956) and Scorer, "Experiments on convection of isolated masses of buoyant fluid" (J. Fluid
//    Mech. 2, 1957): a buoyant thermal grows linearly with its height (R = R0 + alpha z, alpha about 0.25), keeps its
//    buoyancy B = g (dT/T) R^3, and rises at w = C sqrt(g R dT/T), C about 1.
//  - A building part: the P-I asymptotes of house damage (Baker, Cox, Westine, Kulesz & Strehlow, "Explosion Hazards and
//    Evaluation" 1983 ch. 9, Jarrett's damage categories: a load-bearing masonry wall about 0.2 m thick breaks at about
//    35 kPa reflected for a long load, or an impulse that gives it about 1.5 m/s (its mass per m^2 times that speed)
//    for a short one); the reflected pressure and impulse on the face the wave meets (Rankine-Hugoniot,
//    blast_physics_logic.h ReflectedPressure).
#pragma once
#include "blast_physics_logic.h"
#include "plume_material.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::blastfx {

constexpr double kG=9.81;          // m/s^2 (the effects fly on real gravity: their sizes and times are the real ones)
constexpr double kPi=3.14159265358979;

// ------------------------------------------------------------------------------------------------------ the ground
// The ground a charge goes off on, by its cratering (the map's surfaces, plume_material.h, mapped by SoilOf).
enum class Soil : std::uint8_t { soil, sand, rock, pavement, none };
struct SoilRow {
    float contactK;     // a contact burst's apparent radius, m / kg^(1/3)
    float bestK;        // the largest apparent radius (at the best burial kBestBurial), m / kg^(1/3)
    float depthRatio;   // apparent depth / apparent radius
    float density;      // kg/m^3 of the thrown material
};
inline SoilRow RowOf(Soil s) noexcept {
    switch(s) {
    case Soil::soil:return {0.45f,0.95f,0.45f,1700.0f};
    case Soil::sand:return {0.40f,0.85f,0.40f,1600.0f};
    case Soil::rock:return {0.20f,0.45f,0.35f,2600.0f};
    case Soil::pavement:return {0.16f,0.35f,0.30f,2300.0f};   // concrete / asphalt over its base course
    default:return {0.0f,0.0f,0.0f,0.0f};
    }
}
// The map's surface kinds (plume_material.h: 0 soil, 1 sand, 2 grass, 3 rock, 4 concrete, 5 paving, 6 metal, 7 ice,
// 8 water). Grass is the topsoil over soil; ice cratered as rock; metal and water make no crater.
inline Soil SoilOf(int surface) noexcept {
    switch(surface) {
    case plume::kSoil:case plume::kGrass:return Soil::soil;
    case plume::kSand:return Soil::sand;
    case plume::kRock:case plume::kIce:return Soil::rock;
    case plume::kConcrete:case plume::kPaving:return Soil::pavement;
    default:return Soil::none;
    }
}

// The scaled offsets (m / kg^(1/3)) that bound the cases (plan §6, Cooper / TM 5-855-1 above).
constexpr double kNoCraterHeight=0.5;   // a burst higher above the ground than this scours no crater
constexpr double kBestBurial=0.7;       // the burial of the largest crater
constexpr double kVentBurial=1.8;       // deeper than this nothing vents: the ground heaves into a mound
constexpr double kContainBurial=3.0;    // deeper than this not even a mound: a camouflet (an underground cavity)
constexpr double kLipRatio=0.3;         // the lip's height over the apparent depth
constexpr double kLipReach=1.6;         // the lip's outer edge over the apparent radius
constexpr double kMoundK=1.1;           // a heave's radius over the best crater's
constexpr double kMoundRatio=0.12;      // a heave's height over its radius at the vent burial (none at containment)
constexpr double kCollapseK=1.5;        // cavities (an ant's tunnels) within this many best-crater radii collapse

enum class CraterKind : std::uint8_t { none, bowl, mound, camouflet };
struct Crater {
    CraterKind kind=CraterKind::none;
    float radius=0.0f;     // m: the bowl's apparent radius, or the mound's
    float depth=0.0f;      // m: the bowl's apparent depth (a mound: its height)
    float lipHeight=0.0f;  // m: the lip at the rim
    float lipRadius=0.0f;  // m: the lip's outer edge
    float collapse=0.0f;   // m: a buried charge's reach for collapsing the cavities round it (0: none)
    float burial=0.0f;     // m / kg^(1/3): the scaled burial (0 for a burst above the ground)
    float ejectaKg=0.0f;   // kg thrown out of the bowl
    float density=0.0f;
};
// `cubeRoot` W^(1/3) (kg^(1/3)); `offset` the burst's height over the ground (m; negative: buried that deep).
inline Crater CraterOf(double cubeRoot,double offset,Soil soil) noexcept {
    Crater c;
    const SoilRow row=RowOf(soil);
    if(!(cubeRoot>0.0) || !std::isfinite(offset) || !(row.bestK>0.0f))return c;
    const double lambda=offset/cubeRoot;
    c.density=row.density;
    if(lambda>=kNoCraterHeight)return c;
    double k=0.0,ratio=row.depthRatio;
    if(lambda>=0.0) {   // above the ground: the contact burst's, shrinking to none at kNoCraterHeight
        const double f=1.0-lambda/kNoCraterHeight;
        k=row.contactK*f*std::sqrt(f);
    } else {
        const double d=-lambda;
        c.burial=static_cast<float>(d);
        c.collapse=static_cast<float>(kCollapseK*row.bestK*cubeRoot);
        if(d<=kBestBurial) {
            k=row.contactK+(row.bestK-row.contactK)*std::sin(0.5*kPi*d/kBestBurial);
            ratio*=1.0+0.3*d/kBestBurial;   // the deeper bowls are steeper
        } else if(d<kVentBurial) {
            k=row.bestK*std::cos(0.5*kPi*(d-kBestBurial)/(kVentBurial-kBestBurial));
            ratio*=1.3;
        } else if(d<kContainBurial) {
            c.kind=CraterKind::mound;
            c.radius=static_cast<float>(kMoundK*row.bestK*cubeRoot);
            c.depth=static_cast<float>(kMoundRatio*c.radius*(kContainBurial-d)/(kContainBurial-kVentBurial));
            return c;
        } else {
            c.kind=CraterKind::camouflet;
            return c;
        }
    }
    if(!(k>0.0))return c;
    c.kind=CraterKind::bowl;
    c.radius=static_cast<float>(k*cubeRoot);
    c.depth=static_cast<float>(ratio*c.radius);
    c.lipHeight=static_cast<float>(kLipRatio*c.depth);
    c.lipRadius=static_cast<float>(kLipReach*c.radius);
    // The bowl as a paraboloid (pi/2 R^2 D) of the material, most of it thrown (the rest pushed down and aside).
    c.ejectaKg=static_cast<float>(0.8*0.5*kPi*c.radius*c.radius*c.depth*row.density);
    return c;
}

// The terrain's dig (terrain_destruct_logic.h Excavate): a column's voxel layer L (0.25 m) costs on average 288 + 24 L
// 256ths of a unit of work per 1/1024: the work that takes a column `depth` m down. Kept in step with the dig by
// tests/blast_effects_logic_test.cpp (it digs a column with Excavate).
constexpr double kDigVoxel=0.25,kDigCostMean=287.5,kDigCostPerLayer=24.0,kDigUnit=1024.0;
inline double WorkForDepth(double depth) noexcept {
    if(!(depth>0.0))return 0.0;
    const double n=depth/kDigVoxel;
    return (kDigCostMean*n+0.5*kDigCostPerLayer*n*(n-1.0))/kDigUnit;
}
// The ridge dig (terrain_destruct_logic.h DigGrid with ridge): raises the ground by `depth` x Falloff(d / radius) with
// Falloff(t) = (1 - t^2)^2, at most 1 m (the room's event check refuses more). The depth whose raise at the rim
// (d = rim) is `lip`, for a ridge of `reach`.
constexpr double kRidgeMost=1.0;
inline double RidgeDepth(double lip,double rim,double reach) noexcept {
    if(!(lip>0.0) || !(reach>rim) || !(rim>=0.0))return 0.0;
    const double t=rim/reach,u=1.0-t*t;
    return (std::min)(kRidgeMost,lip/(u*u));
}

// The part of the yield left to the air blast (the rest went into the ground): 1 for a burst on or above the ground,
// falling with the scaled burial (TM 5-855-1 above), none deeper than the vent burial (nothing reaches the air).
constexpr double kCouplingBurial=0.3;
inline double AirYieldFraction(double cubeRoot,double offset) noexcept {
    if(!(cubeRoot>0.0) || !std::isfinite(offset) || offset>=0.0)return 1.0;
    const double d=-offset/cubeRoot;
    if(d>=kVentBurial)return 0.0;
    return std::exp(-d/kCouplingBurial);
}
// A propagation sample with the air blast of a charge that kept `fraction` of its yield: the free field of the smaller
// charge over the full one's at the same range (the stock radius of the smaller charge is R0 fraction^(1/3)).
inline blast::PropagationSample CoupledSample(blast::PropagationSample s,double range,double stockRadius,double fraction) noexcept {
    if(!(fraction<1.0))return s;
    const blast::Wave full=blast::FreeField(range,stockRadius);
    const blast::Wave part=fraction>0.0 ? blast::FreeField(range,stockRadius*std::cbrt(fraction)) : blast::Wave{};
    if(!full || !part){s.pressure_scale=0.0f;s.impulse_scale=0.0f;return s;}
    s.pressure_scale=static_cast<float>(s.pressure_scale*part.ps/full.ps);
    s.impulse_scale=static_cast<float>(s.impulse_scale*part.impulse/full.impulse);
    return s;
}

// -------------------------------------------------------------------------------------------------------- ejecta
constexpr double kEjectaMu=0.41,kEjectaC1=0.55;
constexpr double kEjectaInner=0.2;       // material from inside 0.2 R is the vent's gas-driven jet: taken as 0.2 R's
constexpr double kEjectaMostSpeed=150.0; // m/s
struct Launch { double x=0,speed=0,elevation=0,azimuth=0; };   // from radius x (m), m/s, rad above the ground, rad
// One piece's launch from three uniform numbers in [0, 1): its source radius (by area, so most come from near the rim),
// the elevation (a contact burst's about 50 degrees spread +-15; the deeper the burial, the steeper and narrower: about
// 80 +-5 at the best burial), the azimuth.
inline Launch EjectaLaunch(const Crater& c,double u1,double u2,double u3) noexcept {
    Launch l;
    if(c.kind!=CraterKind::bowl || !(c.radius>0.0f))return l;
    const double r=c.radius;
    const double f=std::sqrt(kEjectaInner*kEjectaInner+(1.0-kEjectaInner*kEjectaInner)*std::clamp(u1,0.0,1.0));
    l.x=f*r;
    l.speed=(std::min)(kEjectaMostSpeed,kEjectaC1*std::sqrt(kG*r)*std::pow(f,-1.0/kEjectaMu));
    const double b=std::clamp(static_cast<double>(c.burial)/kBestBurial,0.0,1.0);
    const double mean=(50.0+30.0*b)*kPi/180.0,spread=(15.0-10.0*b)*kPi/180.0;
    l.elevation=mean+spread*(2.0*std::clamp(u2,0.0,1.0)-1.0);
    l.azimuth=2.0*kPi*std::clamp(u3,0.0,1.0);
    return l;
}
// Its flight to the ground `drop` m below its launch (negative: above): the time it lands at (s; 0: never reaches it).
inline double FlightTime(const Launch& l,double drop) noexcept {
    const double vz=l.speed*std::sin(l.elevation);
    const double disc=vz*vz+2.0*kG*drop;
    if(!(disc>=0.0) || !(l.speed>0.0))return 0.0;
    const double t=(vz+std::sqrt(disc))/kG;
    return t>0.0 ? t : 0.0;
}
inline double LaunchRange(const Launch& l,double t) noexcept { return l.x+l.speed*std::cos(l.elevation)*t; }
inline double ImpactSpeed(const Launch& l,double t) noexcept {
    const double vh=l.speed*std::cos(l.elevation),vz=l.speed*std::sin(l.elevation)-kG*t;
    return std::sqrt(vh*vh+vz*vz);
}

// The big blocks among the ejecta (the ones that hurt what they land on): their half size (m, a tenth of the crater's
// radius, 0.05-0.45: under half a metre, so the stock blast's capture never takes their hit for a charge's) and mass (a
// rough block half its cube), how many (a twentieth of the ejecta's mass in such blocks, at most kMostChunks).
constexpr int kMostChunks=12;
constexpr double kChunkLeastRadius=0.6;   // m: a smaller crater throws only clods
struct Chunks { int count=0; double half=0,kg=0; };
inline Chunks ChunksOf(const Crater& c) noexcept {
    Chunks k;
    if(c.kind!=CraterKind::bowl || !(c.radius>=kChunkLeastRadius))return k;
    k.half=std::clamp(0.1*c.radius,0.05,0.45);
    k.kg=0.5*8.0*k.half*k.half*k.half*c.density;
    if(!(k.kg>0.0))return k;
    k.count=static_cast<int>((std::min)(static_cast<double>(kMostChunks),0.05*c.ejectaKg/k.kg));
    return k;
}
// What a block landing at `speed` m/s deals, over the stock damage of the blast that threw it: nothing under the
// hazardous 79 J, rising with its energy to kChunkMost at kChunkFullJ. Tuning constants, not physics: a direct hit by a
// tonne of rock is fatal whatever the game's numbers say, so the top is a share of the blast's own damage.
constexpr double kHazardJ=79.0,kChunkFullJ=10.0*kHazardJ,kChunkMost=0.5;
inline double ChunkDamageRatio(double kg,double speed) noexcept {
    const double e=0.5*kg*speed*speed;
    if(!(e>=kHazardJ))return 0.0;
    return kChunkMost*(std::min)(1.0,e/kChunkFullJ);
}

// ------------------------------------------------------------------------------------------------------ the fire
enum class Charge : std::uint8_t { conventional, tnt, thermobaric, incendiary };
struct Fireball { double radius=0,duration=0,temperatureK=0; };
// The fireball of W^(1/3) = cubeRoot (plan §5).
inline Fireball FireballOf(double cubeRoot,Charge kind) noexcept {
    Fireball f;
    if(!(cubeRoot>0.0))return f;
    double k=1.6,t=0.03;
    switch(kind) {
    case Charge::tnt:k=2.0;t=0.04;break;               // TNT's afterburn (its products are short of oxygen)
    case Charge::thermobaric:k=3.0;t=0.25;break;       // burning in the air: wider, many times longer
    case Charge::incendiary:k=2.0;t=0.05;break;        // then the burning area (BurnSeconds)
    default:break;
    }
    f.radius=k*cubeRoot;f.duration=t*cubeRoot;f.temperatureK=kind==Charge::thermobaric ? 2400.0 : 2000.0;
    return f;
}
// A thermobaric charge's long pressure: its impulse at a range over the TNT's of its yield (the burning cloud keeps the
// pressure up while it burns: most within the fireball, a third more at three fireball radii).
inline double ThermobaricImpulseScale(double range,double fireballRadius) noexcept {
    if(!(fireballRadius>0.0))return 1.0;
    const double q=range/fireballRadius;
    return 1.3+0.7*std::exp(-q*q);
}
// How long an incendiary's area burns on a surface (s; plume_material.h kinds): fuel soaked into loose ground and
// vegetation burns longest, hard and wet surfaces shortest, water not at all.
inline double BurnSeconds(int surface) noexcept {
    switch(surface) {
    case plume::kGrass:return 40.0;
    case plume::kSoil:return 20.0;
    case plume::kSand:return 12.0;
    case plume::kPaving:return 25.0;   // the asphalt catches
    case plume::kConcrete:case plume::kRock:case plume::kMetal:return 8.0;
    case plume::kIce:return 4.0;
    default:return 0.0;
    }
}

// The buoyant thermal a big fireball becomes (plan §5: W of about a tonne or more). Its state `t` s after the burst:
// R = R0 + alpha z, dT/T = b0 (R0/R)^3 (buoyancy kept), w = C sqrt(g R dT/T) = K / R with K = C sqrt(g b0 R0^3), so
// R0 z + alpha z^2 / 2 = K t.
constexpr double kThermalLeastKg=1000.0;
constexpr double kThermalAlpha=0.25,kThermalC=1.0,kAmbientK=288.0;
constexpr double kThermalSeconds=12.0;   // followed this long (it has spread into the cap by then)
struct Thermal { double z=0,radius=0,rise=0,buoyancy=0; };   // m over the ground, m, m/s, dT/T
inline bool HasThermal(double yieldKg) noexcept { return yieldKg>=kThermalLeastKg; }
inline Thermal ThermalAt(const Fireball& f,double t) noexcept {
    Thermal s;
    if(!(f.radius>0.0) || !(t>=0.0))return s;
    const double r0=f.radius,b0=(std::max)(0.0,f.temperatureK/kAmbientK-1.0);
    const double k=kThermalC*std::sqrt(kG*b0*r0*r0*r0);
    s.z=(-r0+std::sqrt(r0*r0+2.0*kThermalAlpha*k*t))/kThermalAlpha;
    s.radius=r0+kThermalAlpha*s.z;
    s.rise=k/s.radius;
    const double q=r0/s.radius;
    s.buoyancy=b0*q*q*q;
    return s;
}
// The inflow along the ground toward the thermal's foot at `r` m from it (m/s, toward the centre): the air the rising
// thermal entrains (alpha w over its rim) drawn in under it as through a sink of its radius, weaker the higher it has
// risen (by R^2 / (R^2 + z^2), the share of its rim still near the ground), none past kInflowReach radii.
constexpr double kInflowReach=4.0;
inline double InflowSpeed(const Thermal& s,double r) noexcept {
    if(!(s.radius>0.0) || !(r>=0.0) || r>kInflowReach*s.radius)return 0.0;
    const double inner=(std::max)(r,0.5*s.radius);
    const double low=s.radius*s.radius/(s.radius*s.radius+s.z*s.z);
    const double fade=1.0-r/(kInflowReach*s.radius);
    return kThermalAlpha*s.rise*(s.radius/inner)*low*fade;
}
// The velocity change the inflow gives a body over dt (m/s toward the centre): its drag 1/2 rho Cd A u^2 over its mass.
inline double InflowDv(double u,const blast::Body& b,double dt) noexcept {
    if(!(b.kg>0.0f) || !(u>0.0) || !(dt>0.0))return 0.0;
    return 0.5*blast::kRho0*b.cd*blast::EffectiveDragArea(b)*u*u*dt/b.kg;
}
// The same on a body already moving `toward` m/s toward the centre: the drag is on its speed through the air (u less
// that), and never takes it past the wind itself (nor, in a step, past its kind's cap, blast_physics_logic.h
// MostPushDv): a thermal of 20 s draws a soldier in at the wind's speed, not ever faster.
inline double InflowDvRelative(double u,double toward,const blast::Body& b,double dt) noexcept {
    const double rel=u-toward;
    if(!(rel>0.0) || !std::isfinite(rel))return 0.0;
    return (std::min)((std::min)(InflowDv(rel,b,dt),rel),blast::MostPushDv(b.push));
}
// Grounded standing soldier in a steady surface inflow wind `u` (m/s): boot-ground friction (mu = 0.65) holds the
// soldier in place until wind drag exceeds mu m g (~30 m/s for an 80 kg soldier). Past that, returns a bounded
// horizontal slide speed for grounded shove (walk+0x60), never detaching into frictionless flight.
constexpr double kHumanInflowFriction=0.65;
inline double InflowGroundedShove(double u,const blast::Body& b) noexcept {
    if(!(b.kg>0.0f) || !(u>0.0) || !std::isfinite(u))return 0.0;
    const double drag=0.5*blast::kRho0*b.cd*blast::EffectiveDragArea(b)*u*u;
    const double brace=kHumanInflowFriction*b.kg*kG;
    if(!(drag>brace))return 0.0;
    const double excess=std::sqrt(2.0*(drag-brace)/(blast::kRho0*b.cd*blast::EffectiveDragArea(b)));
    return (std::min)(0.25*excess,blast::kHumanShoveMaxSpeed);
}

// --------------------------------------------------------------------------------------------------- a building part
// A building part (DSTR, building_structure_data.h Part: its box in the building's frame, `mass` the occupied voxel
// volume, m^3): its thickness to the wave (the solid volume over its largest face) and whether the reflected load on it
// breaks it.
constexpr double kPartDensity=2000.0;      // kg/m^3 of the solid (masonry, reinforced concrete)
constexpr double kPanelThickness=0.2;      // m: the reference wall
constexpr double kPanelPc=35.0e3;          // Pa reflected: its long-load (pressure) asymptote
constexpr double kPanelBreakSpeed=1.5;     // m/s: its short-load (impulse) asymptote over its mass per m^2
inline double PartThickness(const float lo[3],const float hi[3],float mass) noexcept {
    const double x=hi[0]-lo[0],y=hi[1]-lo[1],z=hi[2]-lo[2];
    const double face=(std::max)({x*y,y*z,x*z});
    if(!(face>0.0) || !(mass>0.0f))return 0.0;
    return std::clamp(static_cast<double>(mass)/face,0.05,2.0);
}
// Breaks under a wave of peak `ps` (Pa) and impulse `impulse` (Pa s): Pc/Pr + Ic/Ir <= 1 (the P-I hyperbola), the
// reflected values on its face, the asymptotes Pc growing with the square of its thickness (bending), Ic with its mass.
inline bool PartBreaks(double ps,double impulse,double thickness) noexcept {
    if(!(ps>0.0) || !(impulse>0.0) || !(thickness>0.0))return false;
    const double pr=blast::ReflectedPressure(ps);
    const double ir=impulse*pr/ps;
    const double q=thickness/kPanelThickness;
    const double pc=kPanelPc*q*q,ic=kPartDensity*thickness*kPanelBreakSpeed;
    return pc/pr+ic/ir<=1.0;
}
// The same for a part at `range` m from a charge of stock radius `stockRadius`, its air blast kept to `fraction`.
inline bool PartBreaksAt(double range,double stockRadius,double fraction,double thickness) noexcept {
    if(!(fraction>0.0))return false;
    const blast::Wave w=blast::FreeField(range,stockRadius*std::cbrt((std::min)(1.0,fraction)));
    return w && PartBreaks(w.ps,w.impulse,thickness);
}

}  // namespace crew::blastfx
