// The air the aircraft fly in, by height (2026-12-14, the user, for the big world one can climb to space in: 「不同高度环境
// 的空阻不同吧，感觉可以试试」): the International Standard Atmosphere (ISO 2533:1975 = ICAO = US Standard Atmosphere
// 1976 up to 86 km). aero.h (the fixed wings) and heli_aero.h (the rotorcraft) take their density, speed of sound and
// engine lapse from here, so every airframe's ceiling comes out of its own numbers rather than a table.
//   layers (geopotential H, m; lapse K/m): 0 -0.0065 | 11000 0 | 20000 +0.001 | 32000 +0.0028 | 47000 0 |
//            51000 -0.0028 | 71000 -0.002 | 84852 (86 km geometric) the last; T0 288.15 K, p0 101325 Pa
//   H = R h / (R + h) (R 6356766 m, ISO 2533's), h the geometric altitude; p by the hydrostatic law in each layer;
//   rho = p / (R_air T), a = sqrt(gamma R_air T)
//   past 86 km the density falls on with the 86 km scale height (R_air T / g) and fades linearly to none at 100 km
//   (the Karman line: above it no air at all); the temperature (so the speed of sound) is held at 86 km's
//   g = g0 (Re / (Re + h))^2 (Re the mean radius)
// The engines (Air::engine, the share of sea level's thrust / shaft power a gas turbine makes here): the usual
// textbook lapse sigma^0.7 in the troposphere and, above the tropopause where the temperature holds, in proportion to
// the density (Mair & Birdsall, Aircraft Performance, CUP 1992, §2.4's T/T0 = sigma^x, x ~0.7 for a turbofan below
// 11 km, 1 in the isothermal stratosphere). aero.h applies it to the jets (dry and afterburning) and the turboprops,
// heli_aero.h to the turboshafts (their engines' rating, not the transmission's: a flat-rated drive holds its rating up
// to where its engines fall under it).
// Heights are metres above mean sea level. Altitude and AtWorld take local scene y and add its current datum,
// including on a mountainside or below sea level. Already absolute heights (ISA tables, service ceilings and
// weather jobs carrying their own datum snapshot) use At / LayerAt / Density / Sound directly, all constexpr.
#pragma once
#include "world_altitude.h"

namespace crew {
namespace atmo {

constexpr double kG0=9.80665;           // m/s^2, standard gravity
constexpr double kRAir=287.05287;       // J/(kg K), dry air's gas constant (ISO 2533)
constexpr double kGamma=1.4;
constexpr double kT0=288.15,kP0=101325.0;
constexpr double kEarthGeo=6356766.0;   // m: ISO 2533's radius for the geopotential altitude
constexpr double kEarthMean=6371008.8;  // m: the mean radius (gravity's fall with height)
constexpr float kRho0=1.225f;           // kg/m^3, sea level (p0 / (R_air T0))
constexpr float kIsaTop=86000.0f;       // m geometric: the ISA's last layer ends here (84852 m geopotential)
constexpr float kAirTop=100000.0f;      // m: no air above (the Karman line)
constexpr float kAirBottom=-2000.0f;    // m: the lowest the troposphere's law is taken to (a map's floor under the sea)
constexpr float kWorldScale=1.0f;       // m of altitude a world unit up (Altitude)
constexpr float kLapseExp=0.7f;         // the engines' lapse in the troposphere, sigma^this (see the top)
constexpr float kLeastRoot=1.0e-3f;     // Air::root's floor: a speed divided by it (EAS -> TAS) stays finite in space

// ---- constexpr exp / ln / pow / sqrt (double) ----
namespace detail {
constexpr double kLn2=0.69314718055994530942;
constexpr double Exp(double x) noexcept {
    if(x< -700.0)return 0.0;
    if(x>700.0)x=700.0;
    const long long n=static_cast<long long>(x/kLn2+(x>=0.0 ? 0.5 : -0.5));
    const double r=x-static_cast<double>(n)*kLn2;   // |r| <= ln 2 / 2
    double term=1.0,sum=1.0;
    for(int i=1;i<24;++i){term*=r/i;sum+=term;}
    double s=1.0;
    if(n>0)for(long long i=0;i<n;++i)s*=2.0;
    else for(long long i=0;i< -n;++i)s*=0.5;
    return sum*s;
}
constexpr double Ln(double x) noexcept {
    if(!(x>0.0))return -1.0e300;
    int e=0;
    while(x>=2.0){x*=0.5;++e;}
    while(x<1.0){x*=2.0;--e;}
    const double z=(x-1.0)/(x+1.0),z2=z*z;   // ln x = 2 atanh z, z <= 1/3
    double term=z,sum=0.0;
    for(int k=1;k<60;k+=2){sum+=term/k;term*=z2;}
    return 2.0*sum+e*kLn2;
}
constexpr double Pow(double x,double y) noexcept { return x>0.0 ? Exp(y*Ln(x)) : 0.0; }
constexpr double Sqrt(double x) noexcept {
    if(!(x>0.0))return 0.0;
    double r=x>1.0 ? x : 1.0;
    for(int i=0;i<64;++i){const double n=0.5*(r+x/r);if(n==r)break;r=n;}
    return r;
}

// The ISA's layers: each one's geopotential base, lapse and its base's temperature and pressure (made once, constexpr).
struct Layer { double base,lapse,t,p; };
constexpr int kLayers=7;
constexpr double kBase[kLayers+1]={0.0,11000.0,20000.0,32000.0,47000.0,51000.0,71000.0,84852.0};
constexpr double kLapse[kLayers]={-0.0065,0.0,0.001,0.0028,0.0,-0.0028,-0.002};
struct Table { Layer l[kLayers]; };
// Same pressure law for constexpr ISA tables and runtime projectile
// steps. The C++17 math library can replace the series at runtime.
template<bool Runtime=false>
constexpr double PressureIn(const Layer& b,double dh) noexcept {
    if(b.lapse==0.0) {
        const double e=-kG0*dh/(kRAir*b.t);
        return b.p*(Runtime ? std::exp(e) : Exp(e));
    }
    const double t=b.t/(b.t+b.lapse*dh),e=kG0/(kRAir*b.lapse);
    return b.p*(Runtime ? std::pow(t,e) : Pow(t,e));
}
constexpr Table MakeTable() noexcept {
    Table t{};
    t.l[0]=Layer{kBase[0],kLapse[0],kT0,kP0};
    for(int i=1;i<kLayers;++i) {
        const Layer& b=t.l[i-1];
        const double dh=kBase[i]-b.base;
        t.l[i]=Layer{kBase[i],kLapse[i],b.t+b.lapse*dh,PressureIn(b,dh)};
    }
    return t;
}
inline constexpr Table kTable=MakeTable();

constexpr double Geopotential(double h) noexcept { return kEarthGeo*h/(kEarthGeo+h); }
// Temperature (K) and pressure (Pa) at geometric `h` within the ISA (kAirBottom..kIsaTop).
struct State { double t,p; };
template<bool Runtime=false>
constexpr State Isa(double h) noexcept {
    const double lo=kAirBottom,hi=kIsaTop;
    h=h<lo ? lo : h>hi ? hi : h;
    const double geopotentialHeight=Geopotential(h);
    int i=0;
    while(i+1<kLayers && geopotentialHeight>=kTable.l[i+1].base)++i;
    const Layer& b=kTable.l[i];
    const double dh=geopotentialHeight-b.base;
    return State{b.t+b.lapse*dh,PressureIn<Runtime>(b,dh)};
}
constexpr double DensityOf(const State& s) noexcept { return s.p/(kRAir*s.t); }
}  // namespace detail

// m of altitude above the sea at the world's `y` (see the top).
inline float Altitude(float worldY) noexcept { return WorldAltitude(worldY*kWorldScale); }

// K at `h` m (geometric; held at 86 km's above it).
constexpr float Temperature(float h) noexcept { return static_cast<float>(detail::Isa(h).t); }
// kg/m^3 at `h` m (geometric; see the top past 86 km, 0 from 100 km).
constexpr float Density(float h) noexcept {
    if(h>=kAirTop)return 0.0f;
    const detail::State s=detail::Isa(h);
    const double rho=detail::DensityOf(s);
    if(h<=kIsaTop)return static_cast<float>(rho);
    const double g=kG0*(kEarthMean/(kEarthMean+kIsaTop))*(kEarthMean/(kEarthMean+kIsaTop));
    const double scale=kRAir*s.t/g,over=static_cast<double>(h)-kIsaTop;
    return static_cast<float>(rho*detail::Exp(-over/scale)*(static_cast<double>(kAirTop)-h)/(kAirTop-kIsaTop));
}
// m/s, the speed of sound at `h` m.
constexpr float Sound(float h) noexcept { return static_cast<float>(detail::Sqrt(kGamma*kRAir*detail::Isa(h).t)); }
// The density over sea level's (sigma).
constexpr float DensityRatio(float h) noexcept { return Density(h)/kRho0; }
// Per-frame drag, including long sight predictions. Keep the same float
// boundary before division, and the extended ISA above 86 km.
inline float WorldDensityRatio(float localY) noexcept {
    const float h=Altitude(localY);
    if(!std::isfinite(h))return 1.f;
    if(h>kIsaTop)return DensityRatio(h);
    return static_cast<float>(detail::DensityOf(detail::Isa<true>(h)))/kRho0;
}
// m/s^2 at `h` m: g0 (Re / (Re + h))^2.
constexpr float Gravity(float h) noexcept {
    const double k=kEarthMean/(kEarthMean+(h>kAirBottom ? h : kAirBottom));
    return static_cast<float>(kG0*k*k);
}

// A hot or cool puff mixes at the pressure of its current altitude. The
// shared CPU / GPU layer is one HLSL float4, sampled once per metre of
// height in each local grid. g / rho is zero above the atmospheric limit.
struct AirLayer {
    float kelvin,rho,g,gravityOverDensity;
    constexpr float DensityAt(float excess) const noexcept {
        const float dt=excess<-30.f ? -30.f : excess>120.f ? 120.f : excess;
        return !dt || !(rho>0.f) ? rho : rho*kelvin/(kelvin+dt);
    }
    constexpr float Buoyancy(float excess) const noexcept {
        return (rho-DensityAt(excess))*gravityOverDensity;
    }
};
static_assert(sizeof(AirLayer)==16,"one cbuffer register per grid row");
constexpr AirLayer LayerAt(float altitude) noexcept {
    const float rho=Density(altitude),g=Gravity(altitude);
    return {Temperature(altitude),rho,g,rho>0.f ? g/rho : 0.f};
}

// The tropopause's density ratio: the engines' lapse turns from sigma^0.7 to proportional there (see the top).
inline constexpr float kSigmaTropo=static_cast<float>(detail::DensityOf(detail::Isa(11019.0))/kRho0);
// A gas turbine's thrust / shaft power at density ratio `sigma` over sea level's (see the top).
constexpr float EngineLapse(float sigma) noexcept {
    if(!(sigma>0.0f))return 0.0f;
    const float tropo=static_cast<float>(detail::Pow(kSigmaTropo,kLapseExp));
    if(sigma>=kSigmaTropo)return static_cast<float>(detail::Pow(sigma,kLapseExp));
    return tropo*sigma/kSigmaTropo;
}

// The air at one height, worked out once a frame by whoever flies there and handed to aero.h / heli_aero.h.
struct Air {
    float h;        // m, the altitude it was made for
    float rho;      // kg/m^3
    float sound;    // m/s
    float sigma;    // rho / rho0
    float root;     // sqrt(sigma), at least kLeastRoot: a true airspeed is the equivalent airspeed over it
    float g;        // m/s^2
    float engine;   // a gas turbine's thrust / shaft power over sea level's (EngineLapse)
};
constexpr Air At(float h) noexcept {
    const float rho=Density(h),sigma=rho/kRho0,root=static_cast<float>(detail::Sqrt(sigma));
    return Air{h,rho,Sound(h),sigma,root>kLeastRoot ? root : kLeastRoot,Gravity(h),EngineLapse(sigma)};
}
// The air at the world's `y` (Altitude).
inline Air AtWorld(float y) noexcept { return At(Altitude(y)); }
// Sea level's: every airframe's published figures are its numbers here (the default of aero.h / heli_aero.h).
inline constexpr Air kSeaLevel=At(0.0f);

}  // namespace atmo
}  // namespace crew
