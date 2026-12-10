// The marked gun run's guidance flown offline (src/strike_path.h; the user, 2026-11-29: 「那个入场轰炸又绕圈去了」): a jet
// of each DN kind (jet_internal.h kKinds: attack speed, 5 g) flown as a point that turns no tighter than the turn it
// holds (jet_flight.cpp TurnRadiusOf, wider than the hardest turn the guidance plans with) and rolls into its turns with a
// lag, from the entries a call makes (support_entry.h AirRoute: on the line produced, the formation's slots 70 m apart
// off lanes 90 m apart, so up to 65 m beside its lane; heading errors up to 30 deg; an entry the square clamped short).
// Every one: along the line all the way (never back), less than half a circle turned in all (no lap), into the strafe
// and out past the line's end; from a full run in, on its lane by the window (heading within the band, cross a few m)
// and its bombs landing on the lane from the line's start.
#include "../src/strike_path.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace crew::strike;
int checks=0;
bool dump=false;   // any argument: every flight's numbers printed, a failed check printed and gone on from
void Check(bool ok,const char* why,int kind,float cross,float heading,float half,float t) {
    ++checks;
    if(!ok) {
        std::fprintf(stderr,"FAIL %s (kind %d, %.0f m off, %.0f deg, half %.0f, entry %.0f m out)\n",why,kind,cross,
                     heading*180.0f/kPi,half,t);
        if(!dump)std::exit(1);
    }
}
constexpr float kGrav=9.8f,kSettleS=2.0f,kLeadMost=1100.0f;
// The release point's error it may have down the line: m beside its lane, rad off it (a level bomb from 150 m falls
// ~4.5 s, ~1 km on at its speed: 0.032 rad is 32 m of it, inside the lane's 45 m half width with the 12 m beside; the
// worst flown: 65 m off its lane heading 10 deg away from it, its heading loop 40% quicker than JetSteer's).
constexpr float kReleaseCross=12.0f,kReleaseAngle=0.032f;
// Its heading loop: jet_flight.cpp JetSteer turns its path onto `want` at 1 / SteerTau (the time its roll takes out of
// its steepest bank, at least kSteerTau 0.5 s), its body rolling after (Attitude, kAttGain 6 /s): flown at that and at
// kGains times it, the bank kRollLagS behind.
constexpr float kGains[]={0.7f,1.0f,1.4f},kRollLagS=0.3f;
struct Kind { float attack,maxG,thrust,gunClose,roll; };
// jet_internal.h kKinds: the strike jet, the fighter, the interceptor, the multirole.
constexpr Kind kKinds[]={{215.0f,5.0f,10.0f,120.0f,1.4f},{235.0f,5.0f,15.0f,150.0f,2.4f},{245.0f,5.0f,25.0f,150.0f,2.0f},
                         {225.0f,5.0f,12.0f,130.0f,2.0f}};
float SteerGain(const Kind& k) { const float rollOut=std::acos(1.0f/k.maxG)/k.roll;return 1.0f/(rollOut>0.5f ? rollOut : 0.5f); }
float Sharp(const Kind& k) { return k.attack*k.attack/(std::sqrt(k.maxG*k.maxG-1.0f)*kGrav); }   // jet_sortie.cpp `sharp`
float Held(const Kind& k) {   // jet_flight.cpp TurnRadiusOf (kTurnBleed 3, kTurnWide 1.15)
    float g=1.0f+k.thrust/3.0f;
    if(g>k.maxG)g=k.maxG;
    return k.attack*k.attack/(std::sqrt(g*g-1.0f)*kGrav)*1.15f;
}
float Wrap(float a) { while(a>kPi)a-=2.0f*kPi;while(a<-kPi)a+=2.0f*kPi;return a; }

struct Flown {
    bool strafed=false,over=false,forward=true;
    float turned=0.0f;           // rad, all its turns added up
    float windowCross=1e9f,windowAngle=1e9f;   // at the window's opening
    float banded=0.0f;           // m of the line flown on the band
    float releaseCross=0.0f,releaseAngle=0.0f;   // the most off its lane (m, rad) while its point is on the line
};
// One jet from `t` m short of the mark, `cross` m beside its lane, `heading` rad off it; the line `half` m either side.
Flown Fly(const Kind& k,float cross,float heading,float half,float t,float lead,float gain) {
    const float dt=1.0f/60.0f,v=k.attack,settle=v*kSettleS,radius=Sharp(k),rateMost=v/Held(k);
    const float closeOut=k.gunClose*1.5f;
    float along=-t,psi=heading,rate=0.0f;
    Leg leg=Leg::in;
    Flown f;
    bool opened=false;
    for(int step=0;step<60*120 && leg!=Leg::over;++step) {
        leg=NextLeg(leg,along,half,settle,lead,closeOut);
        if(leg==Leg::over)break;
        const float course=leg==Leg::in ? CaptureCourse(cross,radius) : PursuitCourse(cross,lead);
        if(leg==Leg::strafe)f.strafed=true;
        if(leg==Leg::strafe && !opened && along+lead>=-half){opened=true;f.windowCross=std::fabs(cross);f.windowAngle=std::fabs(psi);}
        if(leg==Leg::strafe && along+lead<=half && OnBand(along,lead,half,cross,psi))f.banded+=v*dt*std::cos(psi);   // the point on the line
        // Where it lets go from (its rounds on the point; its bombs, which jet_sortie.cpp SortieFire lets go only where
        // they land on the lane, from beside it by this much and on its heading off it by this much).
        if(leg==Leg::strafe && along+lead>=-half && along+lead<=half) {
            f.releaseCross=std::fmax(f.releaseCross,std::fabs(cross));
            f.releaseAngle=std::fmax(f.releaseAngle,std::fabs(psi));
        }
        // Its heading loop (`gain` /s on the error) at most the turn it holds, the bank kRollLagS behind.
        float want=Wrap(course-psi)*gain;
        if(want>rateMost)want=rateMost;
        if(want< -rateMost)want=-rateMost;
        rate+=(want-rate)*dt/kRollLagS;
        psi+=rate*dt;f.turned+=std::fabs(rate*dt);
        if(std::cos(psi)<=0.0f)f.forward=false;
        along+=v*std::cos(psi)*dt;cross+=v*std::sin(psi)*dt;
    }
    f.over=leg==Leg::over;
    return f;
}
}  // namespace

bool Near(float a,float b,float tol=1e-3f) { return std::fabs(a-b)<=tol; }

int main(int argc,char**) {
    dump=argc>1;
    // The pure parts.
    Check(std::fabs(CaptureCourse(0.0f,900.0f))<1e-6f && CaptureCourse(100.0f,900.0f)<0.0f && CaptureCourse(-100.0f,900.0f)>0.0f,
          "the field turns it toward the line",0,0,0,0,0);
    Check(std::fabs(CaptureCourse(1e6f,900.0f))<=kCaptureMost && std::fabs(CaptureCourse(-1e6f,900.0f))<=kCaptureMost,
          "...never steeper than kCaptureMost (never back)",0,0,0,0,0);
    Check(NextLeg(Leg::in,-3000.0f,300.0f,430.0f,600.0f,180.0f)==Leg::in &&
          NextLeg(Leg::in,-1330.0f,300.0f,430.0f,600.0f,180.0f)==Leg::strafe &&
          NextLeg(Leg::strafe,301.0f,300.0f,430.0f,600.0f,180.0f)==Leg::over &&
          NextLeg(Leg::strafe,200.0f,300.0f,430.0f,600.0f,180.0f)==Leg::over &&
          NextLeg(Leg::strafe,-400.0f,300.0f,430.0f,600.0f,180.0f)==Leg::strafe &&
          NextLeg(Leg::in,400.0f,300.0f,430.0f,0.0f,180.0f)==Leg::over,"the legs: in, strafe from its room, over past the end",0,0,0,0,0);
    Check(OnBand(-500.0f,600.0f,300.0f,10.0f,0.1f) && !OnBand(-1000.0f,600.0f,300.0f,10.0f,0.1f) &&
          !OnBand(-500.0f,600.0f,300.0f,80.0f,0.1f) && !OnBand(-500.0f,600.0f,300.0f,10.0f,0.5f),"the band",0,0,0,0,0);
    // The closing strafe (2026-12-10): the point held on the line's start until the window opens (its lead short of it),
    // then down the line to its end as the lead closes to `closing`; at closing = lead the point walks at its speed.
    Check(Near(CloseLead(682.0f,180.0f),341.0f) && Near(CloseLead(300.0f,180.0f),180.0f) && Near(CloseLead(150.0f,180.0f),150.0f),
          "the lead it closes to: half its opening, no nearer than the close-out, never past the opening",0,0,0,0,0);
    Check(Near(StrafePoint(-2000.0f,130.0f,682.0f,341.0f),-130.0f) && Near(StrafePoint(-812.0f,130.0f,682.0f,341.0f),-130.0f) &&
          Near(StrafePoint(-812.0f+601.0f*0.5f,130.0f,682.0f,341.0f),0.0f,0.5f) && Near(StrafePoint(-211.0f,130.0f,682.0f,341.0f),130.0f,0.5f) &&
          Near(StrafePoint(500.0f,130.0f,682.0f,341.0f),130.0f),"the point: the line's start, walked down it over 2 half + lead - closing, held at its end",0,0,0,0,0);
    {
        bool even=true;float last=-1e9f;
        for(float a=-1500.0f;a<=400.0f;a+=5.0f){const float p=StrafePoint(a,130.0f,682.0f,341.0f);even=even && p>=last-1e-3f;last=p;}
        for(float a=-812.0f;a<=-211.0f;a+=5.0f)even=even && Near(a+682.0f-(682.0f-341.0f)*(a+812.0f)/601.0f,StrafePoint(a,130.0f,682.0f,341.0f),0.5f);
        Check(even,"...never back along the line, its lead closing evenly from the opening to the closing",0,0,0,0,0);
    }
    Check(Near(StrafePoint(-650.0f,130.0f,600.0f,600.0f),-50.0f,0.5f) && Near(StrafePoint(-300.0f,130.0f,600.0f,600.0f),130.0f),
          "a lead held (closing = lead): the point its lead on, at the jet's speed, held at the line's end",0,0,0,0,0);
    Check(NextLeg(Leg::strafe,-212.0f,130.0f,470.0f,682.0f,341.0f)==Leg::strafe &&
          NextLeg(Leg::strafe,-210.0f,130.0f,470.0f,682.0f,341.0f)==Leg::over,"over as the point reaches the line's end",0,0,0,0,0);
    // The way out: a steady climb off the pass, never told to come down to a height under it (no push over).
    Check(Near(EgressHeight(300.0f,1150.0f),300.0f+kEgressClimb*kLevelGain) && Near(EgressHeight(1140.0f,1150.0f),1150.0f) &&
          EgressHeight(1300.0f,1150.0f)==1150.0f,"the way out: a steady climb, levelled under the ceiling",0,0,0,0,0);
    float v[3];const float dir[3]={0.0f,0.0f,1.0f},side[3]={1.0f,0.0f,0.0f};
    CourseVector(dir,side,0.5f,v);
    Check(std::fabs(v[0]-std::sin(0.5f))<1e-6f && std::fabs(v[2]-std::cos(0.5f))<1e-6f,"a course as a direction",0,0,0,0,0);

    // Flown.
    const float crosses[]={-65.0f,-45.0f,-25.0f,-5.0f,5.0f,25.0f,45.0f,65.0f};
    const float headings[]={0.0f,0.09f,-0.09f,0.17f,-0.17f,0.52f,-0.52f};   // rad; past kSteady only flown for the lap
    const float halves[]={75.0f,165.0f,600.0f,1200.0f};
    for(int ki=0;ki<4;++ki)for(float half:halves)for(float cross:crosses)for(float heading:headings) {
        const Kind& k=kKinds[ki];
        const float settle=k.attack*kSettleS,lead=600.0f;
        const float full=half+2.0f*settle+kLeadMost;   // sortie_plan.h StraightRunIn
        const float t[]={full,half+lead+settle*0.5f,half*0.5f};   // a full run in; the square's clamp; inside the line
        for(int e=0;e<3;++e)for(float gain:kGains) {
            const Flown f=Fly(k,cross,heading,half,t[e],lead,gain*SteerGain(k));
            Check(f.forward,"along the line all the way (never turned back)",ki,cross,heading,half,t[e]);
            Check(f.turned<kPi,"less than half a circle turned in all (no lap)",ki,cross,heading,half,t[e]);
            Check(f.over,"its pass over past the line's end",ki,cross,heading,half,t[e]);
            if(e==2)continue;   // made inside its line: strafes what is left
            Check(f.strafed,"into the strafe",ki,cross,heading,half,t[e]);
            if(e!=0 || std::fabs(heading)>0.2f)continue;   // 30 deg off, 930 m short of its window: no S onto the lane in that
            Check(f.windowAngle<=kReleaseAngle && f.windowCross<=kReleaseCross,"from a full run in: on its lane as the window opens",
                  ki,cross,heading,half,t[e]);
            Check(f.banded>=2.0f*half*0.95f,"...the whole line on the band",ki,cross,heading,half,t[e]);
            Check(f.releaseCross<=kReleaseCross && f.releaseAngle<=kReleaseAngle,
                  "...let go from its lane the whole line (the release point's error)",ki,cross,heading,half,t[e]);
            if(dump)std::printf("g%.1f %d %.0f %.0f %.2f wc=%.1f wa=%.3f band=%.2f rc=%.1f ra=%.4f turned=%.2f\n",gain,ki,half,cross,
                                heading,f.windowCross,f.windowAngle,f.banded/(2.0f*half),f.releaseCross,f.releaseAngle,f.turned);
        }
    }
    std::printf("strike_path_test: %d checks passed\n",checks);
    return 0;
}
