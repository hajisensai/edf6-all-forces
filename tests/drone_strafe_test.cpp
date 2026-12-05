// An Arsenal Bird's M101 strafing its mother's line flown offline (src/drone_strafe_logic.h; the decision board
// pr451-0315c863, 2026-11-30: 「M101 沿标记线直线扫射；母机绕圈时子机直飞扫射；进场距离不够先拉开再折返」): a point
// drone at its attack speed turning at most at its radius, steered by the legs' courses as jet_sortie.cpp DroneStrafe
// steers it. Wherever it is launched (over the mark, past the line, beside it, any heading) it never strafes from a
// turn: every strafe starts straight on the line; a short run in opens first; it goes round for run after run.
#include "../src/drone_strafe_logic.h"
#include "../src/arsenal_anim.h"
#include <cmath>
#include <cstdio>

namespace {
int failures=0;
void Check(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}
static_assert(crew::jet::arsenalanim::LaunchFold(0)==1.0f);
static_assert(crew::jet::arsenalanim::LaunchFold(640)==0.5f);
static_assert(crew::jet::arsenalanim::LaunchFold(960)==0.0f);
static_assert(crew::jet::arsenalanim::RecoverFold(25.0f)==1.0f);
static_assert(crew::jet::arsenalanim::RecoverFold(60.0f)==0.5f);
static_assert(crew::jet::arsenalanim::RecoverFold(90.0f)==0.0f);
static_assert(crew::jet::arsenalanim::Rack(120,0,470)==0.5f);
static_assert(crew::jet::arsenalanim::Rack(470,0,470)==1.0f);
static_assert(crew::jet::arsenalanim::Rack(670,0,470)==0.5f);
static_assert(crew::jet::arsenalanim::Rack(870,0,470)==0.0f);
constexpr float kPi=3.14159265f;
float Wrap(float a) noexcept {
    while(a>kPi)a-=2.0f*kPi;
    while(a<-kPi)a+=2.0f*kPi;
    return a;
}
struct Flown {
    int runs=0,opened=0,strafeFrames=0,firedFrames=0;
    bool badStart=false,openedFirst=false;
    float worstStartCross=0.0f,worstStartAngle=0.0f;
};
// The line along +x through the origin (side +z). `x`, `z` where the drone starts, `heading` its course (rad off +x
// toward +z).
Flown Fly(float x,float z,float heading,float half,float seconds) {
    using namespace crew;
    const float speed=160.0f,radius=330.0f,settle=speed*2.0f,lead=600.0f,closeOut=45.0f,dt=0.05f;
    Flown f;
    dronestrafe::Leg leg=dronestrafe::Begin(x,half,settle,lead,radius);
    f.openedFirst=leg==dronestrafe::Leg::open;
    if(f.openedFirst)++f.opened;
    for(float t=0.0f;t<seconds;t+=dt) {
        const float along=x,cross=z,angle=Wrap(heading);
        const dronestrafe::Leg was=leg;
        leg=dronestrafe::Next(leg,along,half,settle,lead,closeOut,radius);
        if(leg==dronestrafe::Leg::strafe && was!=dronestrafe::Leg::strafe) {
            // The strafe starts straight on the line: the in leg's capture flown out (strike::OnBand's band).
            if(std::fabs(cross)>std::fabs(f.worstStartCross))f.worstStartCross=cross;
            if(std::fabs(angle)>std::fabs(f.worstStartAngle))f.worstStartAngle=angle;
            if(std::fabs(cross)>strike::kBandCross || std::fabs(angle)>strike::kBandAngle)f.badStart=true;
        }
        if(leg==dronestrafe::Leg::over && was!=dronestrafe::Leg::over)++f.runs;
        if(leg==dronestrafe::Leg::open && was!=dronestrafe::Leg::open)++f.opened;
        float course;   // rad off +x
        switch(leg) {
        case dronestrafe::Leg::open: course=kPi+dronestrafe::OpenCourse(cross,radius);break;   // reverse frame: -x, -z
        case dronestrafe::Leg::in: course=strike::CaptureCourse(cross,radius);break;
        case dronestrafe::Leg::strafe: {
            course=strike::PursuitCourse(cross,lead);
            ++f.strafeFrames;
            if(strike::OnBand(along,lead,half,cross,angle))++f.firedFrames;
            break;
        }
        default: course=0.0f;break;
        }
        const float most=speed/radius*dt;
        float turn=Wrap(course-heading);
        if(turn>most)turn=most;
        if(turn<-most)turn=-most;
        heading=Wrap(heading+turn);
        x+=std::cos(heading)*speed*dt;
        z+=std::sin(heading)*speed*dt;
    }
    return f;
}
}  // namespace

int main() {
    using namespace crew;
    dronestrafe::PassObservation obs;
    obs.Begin(1000,20);
    obs.Sample(1150,18,true);obs.Sample(1200,18,false);obs.Sample(1300,16,true);
    Check(obs.longest==150 && obs.spent==4,"observes the longest uninterrupted trigger hold and native ammo spent");
    obs.Sample(1400,20,false);obs.Sample(1500,19,true);
    Check(obs.spent==5,"a reload does not subtract rounds spent");
    obs.Begin(2000,19);
    Check(obs.longest==0 && obs.spent==0,"each pass starts a fresh observation");
    // The legs themselves.
    Check(dronestrafe::Begin(-5000.0f,150.0f,320.0f,600.0f,330.0f)==dronestrafe::Leg::in,"far short of the line: in at once");
    Check(dronestrafe::Begin(0.0f,150.0f,320.0f,600.0f,330.0f)==dronestrafe::Leg::open,"over the mark: opens first");
    Check(dronestrafe::Begin(-1300.0f,150.0f,320.0f,600.0f,330.0f)==dronestrafe::Leg::open,
          "short of the line but less room than its S onto it: opens first");
    Check(dronestrafe::Next(dronestrafe::Leg::over,0.0f,150.0f,320.0f,600.0f,45.0f,330.0f)==dronestrafe::Leg::open,
          "after a run: opens for the next");
    Check(dronestrafe::Next(dronestrafe::Leg::in,200.0f,150.0f,320.0f,600.0f,45.0f,330.0f)==dronestrafe::Leg::over,
          "past the line's end before its window: that run over");
    Check(dronestrafe::OpenCross(10.0f,330.0f)>0.0f && dronestrafe::OpenCross(-10.0f,330.0f)<0.0f,
          "opens on the side it is on");
    Check(std::fabs(dronestrafe::OpenCourse(dronestrafe::OpenCross(5.0f,330.0f),330.0f))<1e-4f,
          "on its open lane: straight back along it");

    // Flown from its mother's bays: over the mark, past the line's end, beside it, every heading; and from far out.
    const float halves[]={75.0f,dronestrafe::kDefaultHalf,600.0f};
    const float starts[][2]={{0.0f,0.0f},{300.0f,0.0f},{-200.0f,150.0f},{100.0f,-400.0f},{-900.0f,60.0f},{-6000.0f,0.0f},
                             {-6000.0f,500.0f}};
    const float headings[]={0.0f,0.8f,-1.6f,kPi,2.4f};
    for(const float half:halves)for(const auto& at:starts)for(const float h:headings) {
        const Flown f=Fly(at[0],at[1],h,half,240.0f);
        Check(!f.badStart,"every strafe starts straight on the line (on the band)");
        Check(f.runs>=3,"run after run while its mother circles (4 min)");
        Check(f.firedFrames>0 && f.strafeFrames>0,"its guns go down the line");
        if(at[0]>=-1000.0f)Check(f.openedFirst,"launched near the line: it opens first, never turns its nose down from a turn");
        if(f.badStart || f.runs<3)
            std::printf("  start (%.0f,%.0f) heading %.2f half %.0f: %d runs, start %.0f m off at %.2f rad\n",at[0],at[1],h,
                        half,f.runs,f.worstStartCross,f.worstStartAngle);
    }
    if(failures){std::printf("%d failure(s)\n",failures);return 1;}
    std::printf("drone_strafe: ok\n");
    return 0;
}
