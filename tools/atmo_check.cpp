// The air by height offline (src/atmosphere.h) and what it makes of every airframe the player flies (src/aero.h,
// src/heli_aero.h; 2026-12-14, the user: 「不同高度环境的空阻不同吧，感觉可以试试」):
//  - the ISA: its density, temperature and speed of sound against the US Standard Atmosphere 1976 table (geometric
//    altitude) within 1%, continuous across every layer's boundary, none from 100 km, gravity's fall with height;
//  - the fixed wings: the level speed on the afterburner (or military power) and the 1 g stall speed (true) at 0 / 5 /
//    10 / 15 km, and the service ceiling (aero::Ceiling: the best climb down to 100 ft/min) in its prototype's range
//    (public figures: F-16C 15.2 km, F-15C 20 km, F/A-18C 15.2 km, A-10C 13.6 km, B-52H 15.2 km, C-130H 10 km light /
//    7 km at its max weight, XQ-58A 13.7 km); nothing per type is set to make these, so a wide band around each;
//  - the rotorcraft: the top speed at 0 / 2 / 4 km and the hover ceiling out of ground effect (thousands of metres),
//    and heli.cpp's lift share: 1 at sea level, 0 at the ceiling.
//
//   cmake --build build --target atmo_check && build\atmo_check.exe
#include "aero.h"
#include "heli_aero.h"
#include <cmath>
#include <cstdio>
#include <limits>

namespace {
using namespace crew;
int failures=0;
void Check(bool ok,const char* what,const char* detail) {
    if(!ok){std::printf("FAIL  %s: %s\n",what,detail);++failures;}
}
bool Within(float got,float want,float share) { return std::fabs(got-want)<=share*std::fabs(want); }

// The US Standard Atmosphere 1976 at geometric altitudes: m, K, kg/m^3.
struct Row { float h,t,rho; };
constexpr Row kTable[]={
    {0.0f,288.150f,1.2250f},{5000.0f,255.676f,0.73643f},{11000.0f,216.774f,0.36480f},{20000.0f,216.650f,0.088035f},
    {32000.0f,228.490f,0.013555f},{50000.0f,270.650f,0.0010269f},{80000.0f,198.639f,0.000018458f},
};
// The geometric heights of the layers' geopotential bases (h = R H / (R - H)), and 86 km.
float GeometricOf(double H) { return static_cast<float>(atmo::kEarthGeo*H/(atmo::kEarthGeo-H)); }

void Atmosphere() {
    std::printf("ISA        h m      T K    rho kg/m3     a m/s    sigma   engine   g\n");
    for(const Row& r:kTable) {
        const atmo::Air a=atmo::At(r.h);
        std::printf("      %8.0f %8.2f %12.6g %9.2f %8.5f %8.5f %7.4f\n",r.h,atmo::Temperature(r.h),a.rho,a.sound,a.sigma,a.engine,a.g);
        char what[64];std::snprintf(what,sizeof(what),"ISA at %.0f m",r.h);
        Check(Within(atmo::Temperature(r.h),r.t,0.01f),what,"temperature off the US 1976 table by over 1%");
        Check(Within(a.rho,r.rho,0.01f),what,"density off the US 1976 table by over 1%");
        Check(Within(a.sound,std::sqrt(1.4f*287.05287f*r.t),0.01f),what,"speed of sound off the table's temperature's");
    }
    Check(std::fabs(atmo::kSeaLevel.rho-1.225f)<1e-5f && std::fabs(atmo::kSeaLevel.sound-340.294f)<0.01f &&
          atmo::kSeaLevel.sigma>0.99999f && std::fabs(atmo::kSeaLevel.engine-1.0f)<1e-5f && std::fabs(atmo::kSeaLevel.g-9.80665f)<1e-5f,
          "sea level","not ISA's 1.225 kg/m3, 340.29 m/s, sigma 1, full thrust, g0");
    for(int i=1;i<atmo::detail::kLayers+1;++i) {
        const float h=GeometricOf(atmo::detail::kBase[i]);
        const float below=atmo::Density(h-0.5f),above=atmo::Density(h+0.5f);
        const float tb=atmo::Temperature(h-0.5f),ta=atmo::Temperature(h+0.5f);
        char what[64];std::snprintf(what,sizeof(what),"the layer boundary at %.0f m",h);
        Check(std::fabs(above-below)<=5e-4f*below && std::fabs(ta-tb)<0.01f,what,"a step in density or temperature");
        Check(above<below,what,"the density does not fall across it");
    }
    const float e0=atmo::EngineLapse(atmo::kSigmaTropo*1.0001f),e1=atmo::EngineLapse(atmo::kSigmaTropo*0.9999f);
    Check(std::fabs(e0-e1)<1e-3f,"the engine lapse","a step at the tropopause");
    Check(atmo::Density(86000.0f)>6.5e-6f && atmo::Density(86000.0f)<7.5e-6f,"86 km","not the ISA's 6.96e-6 kg/m3");
    Check(atmo::Density(93000.0f)<atmo::Density(86000.0f) && atmo::Density(99999.0f)<1e-8f && atmo::Density(100000.0f)==0.0f &&
          atmo::Density(150000.0f)==0.0f && atmo::At(200000.0f).engine==0.0f && std::isfinite(atmo::At(200000.0f).root),
          "space","the air does not fade to none at 100 km");
    float last=atmo::Density(-1000.0f);
    bool falls=true;
    for(float h=-900.0f;h<=100000.0f;h+=100.0f){const float d=atmo::Density(h);falls=falls && d<=last;last=d;}
    Check(falls,"the density","rises somewhere with height");
    Check(Within(atmo::Gravity(20000.0f),9.80665f*0.99374f,1e-4f),"gravity at 20 km","not g0 (Re / (Re + h))^2");
    Check(atmo::Altitude(1234.0f)==1234.0f && atmo::AtWorld(5000.0f).rho==atmo::At(5000.0f).rho,"the world's y","not a metre of height a unit");

    SetWorldDatum(4550.f);
    const auto high=atmo::AtWorld(450.f),reference=atmo::At(5000.f);
    Check(high.h==5000.f && high.rho==reference.rho && high.engine==reference.engine && high.root==reference.root &&
          high.g==reference.g && high.sound==reference.sound,"plateau","local altitude applied incorrectly");
    Check(aero::Stall(aero::kF16,high)>aero::Stall(aero::kF16) &&
          aero::Thrust(aero::kF16,1.f,180.f,high)<aero::Thrust(aero::kF16,1.f,180.f) &&
          heliaero::LiftShare(heliaero::kApache,1.f,high)<heliaero::LiftShare(heliaero::kApache,1.f,atmo::kSeaLevel),
          "plateau","stalls, power and rotor lift must use absolute altitude");
    Check(atmo::Sound(atmo::Altitude(450.f))==high.sound && high.sound<atmo::kSeaLevel.sound,
          "speed of sound","Mach and sonic boom use different heights");
    bool same=true;
    for(int i=-3000;i<=101000;++i) {
        const float h=static_cast<float>(i);
        if(atmo::WorldDensityRatio(h-4550.f)!=atmo::DensityRatio(h)){same=false;break;}
    }
    Check(same,"runtime drag","density differs from the ISA table or origin shift");
    SetWorldDatum(5100.f);
    Check(atmo::AtWorld(-100.f).rho==high.rho && atmo::AtWorld(-100.f).engine==high.engine,
          "vertical rebase","unchanged physical altitude changed the air");
    SetWorldDatum(-400.f);
    Check(atmo::AtWorld(20.f).rho>atmo::kSeaLevel.rho && atmo::AtWorld(400.f).rho==atmo::kSeaLevel.rho,
          "below sea level","low basin clamped or offset twice");
    SetWorldDatum(0.f);
    Check(atmo::AtWorld(450.f).rho==atmo::At(450.f).rho,"mission reset","datum leaked into another mission");
    SetWorldDatum(std::numeric_limits<float>::quiet_NaN());
    Check(WorldDatum()==0.f,"invalid datum","nonfinite origin escaped into the ISA");
}

constexpr float kKmh=3.6f;
constexpr float kHeights[]={0.0f,5000.0f,10000.0f,15000.0f};

// `lo`..`hi`: its service ceiling's band (m); `fastAt` the height its top speed should beat sea level's at (0: none).
void Wing(const aero::Airframe& a,float lo,float hi,bool fasterHigh) {
    std::printf("%-8s",a.type);
    float top[4]={};
    for(int i=0;i<4;++i) {
        const atmo::Air air=atmo::At(kHeights[i]);
        const float lever=1.0f,v=aero::Level(a,lever,air),stall=aero::Stall(a,air);
        const bool holds=aero::Along(a,v,lever,1.0f,1.0f,0.0f,false,0.0f,air)>=-1e-3f && v>stall*1.001f;
        top[i]=holds ? v : 0.0f;
        if(holds)std::printf(" | %5.0f %4.0f M%.2f",v*kKmh,stall*kKmh,v/air.sound);
        else std::printf(" | ---- %4.0f      ",stall*kKmh);
    }
    const float ceiling=aero::Ceiling(a,1.0f),mil=aero::Ceiling(a,aero::kLever);
    std::printf(" | %6.0f %6.0f\n",ceiling,mil);
    Check(ceiling>=lo && ceiling<=hi,a.type,"its service ceiling is out of its prototype's band");
    Check(mil<=ceiling+1.0f,a.type,"military power climbs higher than full power");
    Check(aero::ClimbMost(a,1.0f,atmo::At(ceiling+1500.0f))<aero::kServiceClimb,a.type,"it still climbs well over its ceiling");
    if(fasterHigh)Check(top[2]>top[0],a.type,"a fighter is not faster high (thin air) than at sea level");
    // Its stall speed rises as 1 / sqrt(sigma): the same equivalent airspeed.
    const atmo::Air ten=atmo::At(10000.0f);
    Check(Within(aero::Stall(a,ten)*ten.root,aero::Stall(a),1e-4f),a.type,"its stall is not the same equivalent airspeed");
    Check(aero::Vne(a,ten)<=a.mmo*ten.sound+0.01f && aero::Vne(a,ten)<=a.vne/ten.root+0.01f,a.type,"its Vne is over a limit");
}

// `lo`..`hi`: its hover ceiling's band (m).
void Rotor(const heliaero::Rotorcraft& r,float lo,float hi) {
    const float c=heliaero::HoverCeiling(r,1.0f),f=heliaero::FlightCeiling(r,1.0f),m=heliaero::Mass(r,1.0f);
    const float cruise=0.6f*r.vne;
    std::printf("%-16s %6.0f kg | %4.0f %4.0f %4.0f km/h | ceiling hover %5.0f, flight %5.0f m | lift share hover 0/1/2 km "
                "%.2f %.2f %.2f, at %.0f km/h %.2f %.2f %.2f\n",
                r.type,m,heliaero::TopSpeed(r,1.0f)*kKmh,heliaero::TopSpeed(r,1.0f,atmo::At(2000.0f))*kKmh,
                heliaero::TopSpeed(r,1.0f,atmo::At(4000.0f))*kKmh,c,f,heliaero::LiftShare(r,1.0f,atmo::kSeaLevel),
                heliaero::LiftShare(r,1.0f,atmo::At(1000.0f)),heliaero::LiftShare(r,1.0f,atmo::At(2000.0f)),cruise*kKmh,
                heliaero::LiftShare(r,1.0f,atmo::kSeaLevel,cruise),heliaero::LiftShare(r,1.0f,atmo::At(1000.0f),cruise),
                heliaero::LiftShare(r,1.0f,atmo::At(2000.0f),cruise));
    Check(c>=lo && c<=hi,r.type,"its hover ceiling is out of its band");
    Check(f>=c && f<=c+5000.0f,r.type,"its ceiling in forward flight is not over its hover ceiling (by a few km at most)");
    Check(std::fabs(heliaero::LiftShare(r,1.0f,atmo::kSeaLevel)-1.0f)<1e-4f,r.type,"its lift share at sea level is not 1");
    Check(std::fabs(heliaero::LiftShare(r,1.0f,atmo::At(c)))<0.02f,r.type,"its lift share hovering at its hover ceiling is not 0");
    Check(heliaero::LiftShare(r,1.0f,atmo::At(c+500.0f))<0.0f,r.type,"over its hover ceiling it still hovers");
    Check(heliaero::LiftShare(r,1.0f,atmo::At(c),cruise)>=heliaero::LiftShare(r,1.0f,atmo::At(c))-1e-3f,r.type,
          "at its hover ceiling forward flight lifts less than the hover");
    Check(heliaero::LiftBest(r,atmo::At(f+500.0f))<m && heliaero::TopSpeed(r,1.0f,atmo::At(f+1000.0f))==0.0f,r.type,
          "over its flight ceiling it still flies level");
    Check(heliaero::HoverCeiling(r,1.3f)<c,r.type,"stores do not lower its hover ceiling");
}
}  // namespace

int main() {
    Atmosphere();
    std::printf("\nkm/h (true)   level on full power / 1 g stall / Mach at 0, 5, 10, 15 km          | ceiling m full, mil\n");
    Wing(aero::kF16,14000.0f,20000.0f,true);
    Wing(aero::kF15,16000.0f,21000.0f,true);
    Wing(aero::kFA18,13500.0f,19000.0f,true);
    Wing(aero::kA10,10000.0f,14500.0f,false);
    Wing(aero::kB52,13000.0f,17000.0f,false);
    Wing(aero::kC130,7500.0f,11000.0f,false);
    Wing(aero::kAC130,7000.0f,10500.0f,false);
    Wing(aero::kXQ58,10000.0f,16000.0f,false);
    std::printf("\n");
    Rotor(heliaero::kLittleBird,2500.0f,8000.0f);
    Rotor(heliaero::kApache,2000.0f,6000.0f);
    Rotor(heliaero::kHind,1500.0f,5000.0f);
    Rotor(heliaero::kChinook,2500.0f,8000.0f);
    std::printf(failures ? "%d FAILED\n" : "all ok\n",failures);
    return failures ? 1 : 0;
}
