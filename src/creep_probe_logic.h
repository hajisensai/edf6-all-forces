// The creeping tank probe's pure part (src/creep_probe.h; docs/streamworld-re.md §14.9): the conditions one launch goes through, where
// the two tanks are put, and what a second of samples adds up to. No game, no Windows: tools/streamworld_shift_check.cpp drives it.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace creep {
// What of ours a condition switches off (creep_probe.h Off): only the probe ever sets one.
enum : unsigned {
    kDrive=1u,       // ground_drive.cpp: the gear row's k (the row's own k put back)
    kSteps=2u,       // modules.cpp RunVehicle: every module's step on a vehicle but the gear row's
    kHeavy=4u,       // physics.cpp: the hull's material HEAVY against rubble (the stock material put back)
    kQuality=8u,     // body_quality.cpp: the hull's body quality (the game's own put back)
    kWorkers=16u,    // havok_mt.cpp: one physics worker thread instead of all
    kPose=32u,       // frame_rate_objects.cpp: the objects posed between two ticks for the draw
};
constexpr unsigned kAll=kDrive|kSteps|kHeavy|kQuality|kWorkers|kPose;

// In order. `away`: m the worlds are moved along x and z, whole blocks of the streamed ground: `home` where they were laid, then where the
// shift stage's tank crept (floats step 1 mm there), each switch by itself with `base` (nothing off) between, so that a creep that grows
// or dies by itself is seen; `further` where the straight stage's crept (2 mm); home again.
constexpr double kAway=9216.0,kFurther=27648.0;
struct Condition { const char* name;unsigned off;double away; };
constexpr Condition kConditions[]={
    {"home",0,0},{"home_all",kAll,0},
    {"base",0,kAway},{"drive",kDrive,kAway},{"steps",kSteps,kAway},{"heavy",kHeavy,kAway},{"quality",kQuality,kAway},
    {"base",0,kAway},{"workers",kWorkers,kAway},{"pose",kPose,kAway},{"all",kAll,kAway},{"base",0,kAway},
    {"further",0,kFurther},{"home",0,0},
};
constexpr int kConditionCount=static_cast<int>(sizeof(kConditions)/sizeof(kConditions[0]));
constexpr unsigned kFirstMs=10000,kSettleMs=2000,kMeasureMs=6000;   // kFirstMs: the first condition's settling, the tanks just put in
constexpr float kNudge=0.3f;        // m/s up, at each condition's start: every one begins with the tank awake
constexpr unsigned Milliseconds() noexcept { return kFirstMs-kSettleMs+static_cast<unsigned>(kConditionCount)*(kSettleMs+kMeasureMs); }

constexpr double AwayBefore(int condition) noexcept { return condition>0 ? kConditions[condition-1].away : 0.0; }

// Where a tank is put: the ground's heights at a spot and `kArm` m either way along x and z.
constexpr float kArm=4.0f,kLevelMost=0.5f,kSlopeLeast=4.0f,kSlopeMost=12.0f,kRoughMost=0.15f;   // degrees, m
struct Spot { float slope=NAN,rough=NAN; };   // slope: degrees; rough: how far from a plane
inline Spot SpotOf(float at,float px,float nx,float pz,float nz) noexcept {
    Spot s;
    const float gx=(px-nx)/(2*kArm),gz=(pz-nz)/(2*kArm);
    s.slope=std::atan(std::sqrt(gx*gx+gz*gz))*57.29578f;
    s.rough=std::fmax(std::fabs((px+nx)*0.5f-at),std::fabs((pz+nz)*0.5f-at));
    return s;
}
inline bool Level(const Spot& s) noexcept { return s.slope<=kLevelMost && s.rough<=kRoughMost; }
inline bool Slope(const Spot& s) noexcept { return s.slope>=kSlopeLeast && s.slope<=kSlopeMost && s.rough<=kRoughMost; }

// One tank over one condition's measured part: fed each tick with the body after the physics steps.
struct Tick {
    double pos[3]{};
    float yaw=0;                 // radians
    float lin[3]{},ang[3]{};     // the body's, after the physics
    float set[3]{};              // the spin the car's own step left on it, before the physics (+0x1BD0)
    bool awake=false,turret=false,input=false;
    int wheels=0,gear=0;
    float traction=0;
};
struct Sum {
    int n=0,awake=0,turret=0,input=0,leastWheels=0,mostWheels=0,gear=0;
    Tick first,last;
    double turned=0;             // radians, unwrapped
    double path=0;               // m: every tick's own move added up (a tremble is path without drift)
    double physics=0,step=0;     // rad/s: what the physics, and the car's step, added to the spin about up, over the ticks
    double lin=0,ang=0;          // the greatest speed and spin
    double traction=0;
    void Add(const Tick& t) noexcept {
        const auto len=[](const float* v) noexcept { return std::sqrt(double{v[0]}*v[0]+double{v[1]}*v[1]+double{v[2]}*v[2]); };
        if(!n) { first=t;leastWheels=mostWheels=t.wheels; }
        else {
            double d=double{t.yaw}-last.yaw;
            d-=6.283185307179586*std::round(d/6.283185307179586);
            turned+=d;
            double s=0;
            for(int i=0;i<3;++i)s+=(t.pos[i]-last.pos[i])*(t.pos[i]-last.pos[i]);
            path+=std::sqrt(s);
            step+=double{t.set[1]}-last.ang[1];
        }
        physics+=double{t.ang[1]}-t.set[1];
        lin=std::fmax(lin,len(t.lin));ang=std::fmax(ang,len(t.ang));traction+=t.traction;
        if(t.wheels<leastWheels)leastWheels=t.wheels;
        if(t.wheels>mostWheels)mostWheels=t.wheels;
        awake+=t.awake;turret+=t.turret;input+=t.input;gear=t.gear;
        last=t;++n;
    }
    double Moved() const noexcept { return std::hypot(last.pos[0]-first.pos[0],last.pos[2]-first.pos[2]); }
    double Rose() const noexcept { return last.pos[1]-first.pos[1]; }
};
}  // namespace creep
