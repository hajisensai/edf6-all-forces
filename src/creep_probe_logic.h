// The creeping tank probe's pure part (src/creep_probe.h; docs/re/streamworld-re.md §14.9): the conditions one launch goes through, where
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
    kStab=64u,       // stab.cpp, turretcam.cpp: a seat's aim step and its hinges' read-back, the game's own alone
    kAutoTurret=128u,// EDF6AutoTurret gunner.cpp: its frame of a 403 / 404 (aimlink.h kGunnersOff)
    kRest=256u,      // no switch of ours but the game's own test: the turret's say (slot 0x210) taken for "still"
};
constexpr unsigned kAll=kDrive|kSteps|kHeavy|kQuality|kWorkers|kPose|kStab|kAutoTurret;

// In order. The launch of 2026-12-22 (docs/re/streamworld-re.md 14.9): a tank creeps where it was put with the first six off as well, and no
// more far from the origin. So: at home, what may turn the turret by itself and everything of ours, `home` (nothing off) between, so that
// a creep that grows or dies by itself is seen; then the turret's say in the game's own test for rest, with ours on and off. `away`: m the
// worlds are moved along x and z, whole blocks of the streamed ground: where the shift stage's tank crept, where the straight stage's.
constexpr double kAway=9216.0,kFurther=27648.0;
struct Condition { const char* name;unsigned off;double away; };
constexpr Condition kConditions[]={
    {"home",0,0},{"stab",kStab,0},{"autoturret",kAutoTurret,0},{"all",kAll,0},{"home",0,0},
    {"rest",kRest,0},{"all_rest",kAll|kRest,0},{"home",0,0},
    {"away",0,kAway},{"further",0,kFurther},{"home",0,0},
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

// The car's own test for rest (0x673A40, once a tick): the speed and spin its step leaves the hull with, the stick, and a turret under way
// (0x669AB0: an axis with a rate, or a hinge more than kHingeStill off its target, 0x5EC9C0). All four pass: the hull is put to sleep.
constexpr float kRestLin=0.01f,kRestAng=0.0075f,kHingeStill=1e-4f;
constexpr int kHinges=8;                 // a seat's yaw and pitch, seat by seat
constexpr unsigned kTraceTicks=120;      // the first condition's first ticks, a row each
struct Hinge {
    int type=0;                          // its motor: 1 a speed (yaw), 2 a place (pitch), 0 none
    bool moving=false;                   // the game's own flag of it
    float target=0,measured=0,off=0;     // radians; off: what is left to the target
    float rate=0;                        // the axis' own, from its input (whoever wrote that)
};

// One tank over one condition's measured part: fed each tick with the body after the physics steps.
struct Tick {
    double pos[3]{};
    float yaw=0;                 // radians
    float lin[3]{},ang[3]{};     // the body's, after the physics
    float set[3]{},setLin[3]{};  // the spin and speed the car's own step left on it, before the physics (+0x1BD0, +0x1BC0)
    bool awake=false,turret=false,input=false;
    int wheels=0,gear=0,hinges=0;
    float traction=0;
    Hinge hinge[kHinges]{};
};
struct HingeSum { int n=0,moving=0;double off=0,most=0,rate=0; };
struct Sum {
    int n=0,awake=0,turret=0,input=0,leastWheels=0,mostWheels=0,gear=0;
    Tick first,last;
    double turned=0;             // radians, unwrapped
    double path=0;               // m: every tick's own move added up (a tremble is path without drift)
    double physics=0,step=0;     // rad/s: what the physics, and the car's step, added to the spin about up, over the ticks
    double lin=0,ang=0;          // the greatest speed and spin
    double traction=0;
    int fast=0,spinning=0,blocked=0;     // ticks the speed / the spin kept it up, and those nothing but the turret did
    HingeSum hinge[kHinges];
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
        const bool f=len(t.setLin)>kRestLin,s=len(t.set)>kRestAng;
        fast+=f;spinning+=s;blocked+=t.awake && !f && !s && !t.input && t.turret;
        for(int i=0;i<t.hinges && i<kHinges;++i) {
            HingeSum& h=hinge[i];
            const double o=std::fabs(double{t.hinge[i].off});
            ++h.n;h.moving+=t.hinge[i].moving;h.off+=o;h.most=std::fmax(h.most,o);h.rate=std::fmax(h.rate,std::fabs(double{t.hinge[i].rate}));
        }
        awake+=t.awake;turret+=t.turret;input+=t.input;gear=t.gear;
        last=t;++n;
    }
    double Moved() const noexcept { return std::hypot(last.pos[0]-first.pos[0],last.pos[2]-first.pos[2]); }
    double Rose() const noexcept { return last.pos[1]-first.pos[1]; }
};
}  // namespace creep
