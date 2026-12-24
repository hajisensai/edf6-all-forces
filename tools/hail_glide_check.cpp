// Offline flight of the hail's approach (src/playerjet_board.inc Approach / SteerAt, src/hail_glide.h) for every wing
// the player can call down, on flat ground, with the wing flight model of src/playerjet.cpp Air / AimSteer (the same
// handling functions, src/pjet_handling.h, and the airframe's thrust and drag, src/aero.h; formulas as
// tools/pjet_turn_sim.cpp mirrors them).
//  - the two logged hails of 2026-10-09 (EDF6VehicleCrew.log 10:34:38 and 11:24:15: fighters that crashed at 110 and
//    50 m/s of sink before their final) flown with the legacy law (aim at the entry, its lead shrinking, a 30 m floor
//    clamp) and with the production law: the legacy one must crash in at least one (the negative control: the sim
//    reproduces the fault), the production one must land in both;
//  - a sweep of hail states (heights, speeds, climbs, banks, headings round the strip): the production law never
//    meets the ground but on its touchdown, and lands within kLandSink m/s of sink, wings level.
// `hail_glide_check` (CTest hail_glide_<I>: `--shard I/N`, Shard below): exit 1 on a miss. Flat ground and no
// obstacles: no claim about terrain or buildings.
#include "../src/hail_glide.h"
#include "../src/pjet_handling.h"
#include "../src/playerjet_kinds.h"
#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <list>
#include <optional>
#include <string>
#include <vector>

namespace {
using namespace crew;
// The small ones are marked inline: the build (/Ob1) inlines nothing else.
// playerjet.cpp's (lines 107-170) and playerjet_board.inc's constants.
constexpr float kG=9.8f,kHold=0.988f,kSettleSink=1.5f,kPush=0.5f,kVertical=0.97f,kSteer=1.6f;
constexpr float kAimBankMin=0.3f,kAimTurnFrom=0.09f,kAimSteep=0.77f,kStallFloor=25.0f,kBodyTop=450.0f,kTouch=3.0f;
constexpr float kLandSink=10.0f,kLandBank=0.77f,kLandNose=-0.26f;
constexpr float kFinal=1500.0f,kGlide=0.07f,kStripHigh=4.0f,kApproachOver=10.0f,kFinalLead=450.0f,kFinalOn=400.0f,kFinalAlign=0.85f;
constexpr float kMissPast=100.0f,kMissSide=150.0f,kMissHigh=80.0f,kMissLow=40.0f,kCatchFloor=30.0f;
constexpr float kAirbrakeOver=5.0f;
// gear.cpp: its gear down (on the final, GearStep) adds kGearDrag of the clean parasitic drag, each leg kLegSeconds
// down to up (the legs' staggered starts, 0.6 s at most, left out).
constexpr float kGearDrag=1.5f,kLegSeconds=2.5f;
constexpr int kTries=3;
constexpr float kDt=1.0f/60.0f,kPi=3.14159265f,kMostSeconds=240.0f;
bool trace=false;

inline float Dot(const float* a,const float* b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
inline void Cross(const float* a,const float* b,float* c){c[0]=a[1]*b[2]-a[2]*b[1];c[1]=a[2]*b[0]-a[0]*b[2];c[2]=a[0]*b[1]-a[1]*b[0];}
inline float Len(const float* a){return std::sqrt(Dot(a,a));}
inline bool Norm(float* a){const float l=Len(a);if(l<1e-6f)return false;for(int i=0;i<3;++i)a[i]/=l;return true;}
inline float Clamp(float x,float a,float b){return x<a ? a : x>b ? b : x;}
inline void Turn(float* v,const float* axis,float angle){float c[3];Cross(axis,v,c);const float co=std::cos(angle),si=std::sin(angle),a=Dot(axis,v)*(1.0f-co);
    for(int i=0;i<3;++i)v[i]=v[i]*co+c[i]*si+axis[i]*a;}
inline bool Across(float* u,const float* d){const float a=Dot(u,d);for(int i=0;i<3;++i)u[i]-=d[i]*a;return Norm(u);}
inline void BankToward(float* up,const float* dir,const float* want,float most){float c[3];Cross(up,want,c);
    Turn(up,dir,Clamp(std::atan2(Dot(c,dir),Dot(up,want)),-most,most));Across(up,dir);}
inline void RightOf(const float* d,float* r){r[0]=-d[2];r[1]=0;r[2]=d[0];if(!Norm(r)){r[0]=1;r[1]=0;r[2]=0;}}

struct Jet {
    float pos[3],dir[3],up[3],speed;
    float aim[3];
    float load=1.0f;   // g: last frame's lift (PJet::load: SteerAt's lever reads it)
    float gearUp=1.0f; // 1 up, 0 down (gear.cpp's legs, as one)
};
enum class Law { legacy, production };
enum class End { landed, crashed, gaveUp, refused };
struct Result { End end; float sink,speed,minClear,seconds; int phase; float beyond; float beyondAt[3],beyondSpeed; int beyondPhase; };   // beyond: its furthest past the box (m, < 0 inside), where and in which phase (0 ferry, 1 inbound, 2 final)

// One frame of Air with the aim's law (AimSteer: its speed cap and rudder) toward `aim`, at the throttle and airbrake
// SteerAt sets for `want` (aero.h HoldLever at last frame's g), the gear down on the final, its speed by the airframe's
// thrust and drag (aero.h Along) to its Vne. A clean jet: no burden (PJet::burden: mass 1, drag 0); the ini's aim gain
// and roll scale at 1.
inline void Fly(Jet& j,const pjet::Perf& k,const float* aim,float want,bool final){
    const aero::Airframe& a=*k.air;
    float dir[3];std::memcpy(dir,j.dir,12);
    const float speed=j.speed<kStallFloor ? kStallFloor : j.speed;
    float level[3]={-dir[0]*dir[1],1.0f-dir[1]*dir[1],-dir[2]*dir[1]};
    const bool vertical=!Norm(level) || std::fabs(dir[1])>kVertical;
    if(vertical){level[0]=0;level[1]=1;level[2]=0;}
    Across(j.up,dir);
    j.gearUp=Clamp(j.gearUp+(final ? -kDt : kDt)/kLegSeconds,0.0f,1.0f);   // GearStep(v,!final)
    const float gearDrag=kGearDrag*(1.0f-j.gearUp);
    const float throttle=aero::HoldLever(a,want,speed,j.load,1.0f,gearDrag);
    const float wing=speed<k.corner ? (speed/k.corner)*(speed/k.corner) : 1.0f;
    const float most=k.maxG*kG*wing;
    const float gPerp[3]={dir[0]*kG*dir[1],-kG+dir[1]*kG*dir[1],dir[2]*kG*dir[1]};
    const float across=Len(gPerp);
    const float hold=Clamp(across*Clamp(1.0f-(1.0f-kHold)*(1.0f-(-dir[1]*speed)/kSettleSink),kHold,1.0f),0.0f,most);
    const float c=Clamp(Dot(aim,dir),-1.0f,1.0f);
    float toward[3]={aim[0]-dir[0]*c,aim[1]-dir[1]*c,aim[2]-dir[2]*c};
    if(!Norm(toward)){if(c>0.0f)toward[0]=toward[1]=toward[2]=0.0f;else RightOf(dir,toward);}
    const float off=std::acos(c),turn=kSteer*handling::AimShare(off)*off*handling::AimSpeed(speed,k.corner);
    float l[3];for(int i=0;i<3;++i)l[i]=toward[i]*turn-(across>1e-4f ? gPerp[i]/across*hold : 0.0f);
    float side[3]={0.0f,0.0f,0.0f};
    const float rudder=handling::RudderShare(off);
    if(rudder>0.0f) {
        float wingwise[3];Cross(dir,j.up,wingwise);
        if(Norm(wingwise)) {
            const float t=Clamp(turn*Dot(toward,wingwise)*rudder,-handling::kRudderG*kG,handling::kRudderG*kG);
            for(int i=0;i<3;++i){side[i]=wingwise[i]*t;l[i]-=side[i];}
        }
    }
    float w[3];std::memcpy(w,l,12);
    const bool steep=vertical || std::fabs(dir[1])>kAimSteep;
    if(Len(l)>kAimBankMin*kG && (off>=kAimTurnFrom || !steep) && Across(w,dir))
        BankToward(j.up,dir,w,handling::AimRoll(handling::PathRoll(k.roll,1.0f),off)*kDt);
    const float lift=Clamp(Dot(l,j.up),-kPush*most,most);
    float next[3];for(int i=0;i<3;++i)next[i]=dir[i]+(j.up[i]*lift+side[i]+gPerp[i])*kDt/speed;
    Norm(next);Across(j.up,next);
    const float g=lift/kG;
    j.load=g;
    const bool airbrake=speed>want+kAirbrakeOver;
    j.speed=Clamp(speed+aero::Along(a,speed,throttle,g,1.0f,gearDrag,airbrake,next[1])*kDt,kStallFloor,a.vne<kBodyTop ? a.vne : kBodyTop);
    std::memcpy(j.dir,next,12);
    for(int i=0;i<3;++i)j.pos[i]+=j.dir[i]*j.speed*kDt;
}

// playerjet_board.inc FerrySpeed / FerryRadius: the ferry's speed (unladen) and its turns at it.
inline float FerrySpeed(const pjet::Perf& k){return hail::FerrySpeed(k.rotate+kApproachOver,k.rotate+kApproachOver*4.0f,k.corner);}
float FerryRadius(const pjet::Perf& k){
    const float speed=FerrySpeed(k),wing=speed<k.corner ? (speed/k.corner)*(speed/k.corner) : 1.0f;
    return hail::TurnRadius(speed,hail::LevelTurnLateral(k.maxG*kG*wing));
}
const hail::Box kOpen{{-1e6f,-1e6f},{1e6f,1e6f}};
// The hail from `start` to a strip touching down at `touch` along heading `head` deg, on flat ground at touch[1], the
// map's walls `box` (the production law plans its approach inside it, hail_glide.h PlanPattern: refused if none fits).
Result Hail(const pjet::Perf& k,Jet j,const float* touch,float head,Law law,const hail::Box& box=kOpen){
    const float d[3]={std::sin(head*kPi/180.0f),0.0f,std::cos(head*kPi/180.0f)};
    const float ground=touch[1];
    Result r{End::gaveUp,0,0,1e9f,0,0,-1e9f,{0,0,0},0,0};
    hail::Pattern pattern;
    if(law==Law::production) {
        pattern=hail::PlanPattern(touch,d,FerryRadius(k),box);
        if(!pattern.ok){r.end=End::refused;return r;}
    }
    const float entry[3]={touch[0]-d[0]*kFinal,touch[1]+kStripHigh+kFinal*kGlide,touch[2]-d[2]*kFinal};
    bool final=false,inbound=false;int tries=0;
    for(float t=0;t<kMostSeconds;t+=kDt) {
        const float clear=j.pos[1]-ground;
        if(clear<r.minClear)r.minClear=clear;
        const float past=std::fmax(std::fmax(box.lo[0]-j.pos[0],j.pos[0]-box.hi[0]),std::fmax(box.lo[1]-j.pos[2],j.pos[2]-box.hi[1]));
        if(past>r.beyond){r.beyond=past;std::memcpy(r.beyondAt,j.pos,12);r.beyondSpeed=j.speed;r.beyondPhase=final ? 2 : inbound ? 1 : 0;}
        float track[3]={j.dir[0],0.0f,j.dir[2]};Norm(track);
        float goal[3]{};float want=FerrySpeed(k);
        if(final) {   // Approach's final: a missed approach goes back to the ferry (at most kTries)
            const float rel[3]={j.pos[0]-touch[0],0.0f,j.pos[2]-touch[2]};
            const float along=rel[0]*d[0]+rel[2]*d[2],side=std::fabs(rel[0]*d[2]-rel[2]*d[0]);
            const float glide=touch[1]+kStripHigh-along*kGlide;
            if(along>kMissPast || (along<-kFinalLead && side>kMissSide) || j.pos[1]>glide+kMissHigh || j.pos[1]<glide-kMissLow) {
                if(++tries>=kTries){r.seconds=t;return r;}
                final=false;inbound=false;   // Approach: back to the downwind leg
            } else {
                const float ahead=along+kFinalLead;
                goal[0]=touch[0]+d[0]*ahead;goal[1]=touch[1]+kStripHigh-ahead*kGlide;goal[2]=touch[2]+d[2]*ahead;
                want=k.rotate+kApproachOver;
            }
        }
        if(!final) {   // the ferry: the legacy goal, or hail_glide.h FerryGoal
            const auto out=[&]{return std::hypot(j.pos[0]-entry[0],j.pos[2]-entry[2]);};
            if(law==Law::legacy){const float lead=Clamp(out()*0.5f,0.0f,2000.0f);
                goal[0]=entry[0]-d[0]*lead;goal[1]=entry[1];goal[2]=entry[2]-d[2]*lead;}
            else {
                hail::FerryGoal(j.pos,track,entry,d,pattern,inbound,goal);
            }
            if(Dot(track,d)>kFinalAlign && out()<kFinalOn && (law==Law::legacy || (j.speed<=FerrySpeed(k)+kAirbrakeOver && hail::FinalReady(j.pos,entry,d,kGlide,kMissHigh,kMissLow,kMissSide)))) {   // the final's goal from the next frame, as Approach
                final=true;
                if(trace)std::printf("  final from (%.0f,%.0f,%.0f) at %.1f m/s, %.0f m off the line\n",j.pos[0],j.pos[1],j.pos[2],j.speed,
                                     std::fabs((j.pos[0]-entry[0])*d[2]-(j.pos[2]-entry[2])*d[0]));
            }
        }
        float to[3]={goal[0]-j.pos[0],goal[1]-j.pos[1],goal[2]-j.pos[2]};
        if(law==Law::legacy){if(!final && clear<kCatchFloor && to[1]<0.0f)to[1]=0.0f;}
        else {
            const float vel[3]={j.dir[0]*j.speed,j.dir[1]*j.speed,j.dir[2]*j.speed};
            hail::LimitAim(to,vel,clear,true,final);
            const float wing=j.speed<k.corner ? (j.speed/k.corner)*(j.speed/k.corner) : 1.0f;
            hail::LimitTurn(to,vel,hail::LevelTurnLateral(k.maxG*kG*wing),kSteer,k.corner);
        }
        if(Norm(to))std::memcpy(j.aim,to,12);
        if(trace && std::fmod(t,1.0f)<kDt)std::printf("  t=%5.1f pos=(%6.0f,%5.0f,%6.0f) v=%5.1f climb=%5.1f up.y=%5.2f %s goal=(%6.0f,%5.0f,%6.0f) aim.y=%5.2f\n",
            t,j.pos[0],j.pos[1],j.pos[2],j.speed,std::asin(Clamp(j.dir[1],-1,1))*57.3f,j.up[1],final ? "FINAL" : "ferry",goal[0],goal[1],goal[2],j.aim[1]);
        Fly(j,k,j.aim,want,final);
        if(j.pos[1]-ground<=kTouch && j.dir[1]<0.0f) {
            const float sink=-j.dir[1]*j.speed;
            const bool level=j.up[1]>=kLandBank,nose=j.dir[1]>=kLandNose;
            r.sink=sink;r.speed=j.speed;r.seconds=t;r.phase=final ? 1 : 0;
            r.end=sink<=kLandSink && level && nose && j.speed<=k.landMax && final ? End::landed : End::crashed;
            if(trace)std::printf("  touch: sink %.1f up.y %.2f dir.y %.2f speed %.1f final %d at (%.0f,%.0f,%.0f)\n",sink,j.up[1],j.dir[1],j.speed,(int)final,j.pos[0],j.pos[1],j.pos[2]);
            return r;
        }
    }
    r.seconds=kMostSeconds;return r;
}

Jet Start(float x,float y,float z,float speed,float climbDeg,float headDeg,float bankDeg){
    Jet j{};j.pos[0]=x;j.pos[1]=y;j.pos[2]=z;j.speed=speed;
    const float c=climbDeg*kPi/180.0f,h=headDeg*kPi/180.0f;
    j.dir[0]=std::cos(c)*std::sin(h);j.dir[1]=std::sin(c);j.dir[2]=std::cos(c)*std::cos(h);
    float level[3]={-j.dir[0]*j.dir[1],1.0f-j.dir[1]*j.dir[1],-j.dir[2]*j.dir[1]};Norm(level);
    std::memcpy(j.up,level,12);Turn(j.up,j.dir,bankDeg*kPi/180.0f);
    std::memcpy(j.aim,j.dir,12);
    return j;
}
const char* Name(End e){return e==End::landed ? "landed" : e==End::crashed ? "CRASHED" : e==End::refused ? "refused" : "gave up";}
}  // namespace


namespace {
// The check in units (`hail_glide_check --list`), so ctest's hail_glide_<I> run them side by side (Shard): each returns
// its failures.
const pjet::Perf* Kind(const char* name){
    for(const auto& b:pjet::kBoardable)if(std::strcmp(b.perf.name,name)==0)return &b.perf;
    return nullptr;
}

// Several wings fly alike: their Perf differs only in the name, the mark and the ram's blast (the fighter, dnFighter,
// dnDefender, xmFighter and supFighter are one F-16C), so each of their hails is the same flight, bit for bit. It is
// flown once a run and judged for every wing. What the flights get is Flying(k), without those three: a flight cannot
// come to depend on them, and SameFlight stops compiling when Perf gets another field.
pjet::Perf Flying(const pjet::Perf& k){pjet::Perf p=k;p.name=nullptr;p.mark=0;p.ram=0.0f;return p;}
bool SameFlight(const pjet::Perf& a,const pjet::Perf& b){
    const auto& [name,mark,minAir,rotate,top,thrust,brake,maxG,corner,roll,landMax,ram,cruise,air]=a;
    return minAir==b.minAir && rotate==b.rotate && top==b.top && thrust==b.thrust && brake==b.brake && maxG==b.maxG &&
           corner==b.corner && roll==b.roll && landMax==b.landMax && cruise==b.cruise && air==b.air;
}
// The flights of one part ("sweep", "map1600", "map4000") by the wings that fly as `k`, in the part's own order; an
// empty one: a state its airframe cannot pull out of (Recovers).
class Flights {
public:
    Flights(const char* part,const pjet::Perf& k){
        for(auto& s:Sets())if(s.part==part && SameFlight(s.k,k)){set_=&s;return;}
        Sets().push_back({part,k,{}});set_=&Sets().back();
    }
    template<class F> std::optional<Result> Next(const F& fly){
        if(trace)return fly();   // traced as it flies
        if(next_==set_->flown.size())set_->flown.push_back(fly());
        return set_->flown[next_++];
    }
private:
    struct Set { std::string part; pjet::Perf k; std::vector<std::optional<Result>> flown; };
    static std::list<Set>& Sets(){static std::list<Set> sets;return sets;}
    Set* set_=nullptr;
    std::size_t next_=0;
};

// The logged hails (EDF6VehicleCrew.log, 2026-10-09).
int Logged(){
    const pjet::Perf* fighter=Kind("fighter");
    if(!fighter){std::printf("FAIL no fighter perf\n");return 1;}
    int fails=0;
    struct Logged { const char* when; Jet start; float touch[3],head; };
    const Logged logged[]={
        {"10:34:38",Start(-769,288,-666,133,32.7f,-47,65),{112,1,-89},-60},
        {"11:24:15",Start(-795,607,-187,131,-3.2f,28,172),{-456,0,-250},30},
    };
    int legacyCrashes=0;
    for(const auto& l:logged) {
        const Result old=Hail(*fighter,l.start,l.touch,l.head,Law::legacy),now=Hail(*fighter,l.start,l.touch,l.head,Law::production);
        legacyCrashes+=old.end==End::crashed;
        const bool ok=now.end==End::landed;
        std::printf("%s logged hail %s: legacy %s (sink %.1f m/s, %.0f s), production %s (sink %.1f m/s at %.0f m/s, %.0f s, lowest %.0f m before)\n",
                    ok ? "ok  " : "FAIL",l.when,Name(old.end),old.sink,old.seconds,Name(now.end),now.sink,now.speed,now.seconds,now.minClear);
        fails+=!ok;
    }
    const bool control=legacyCrashes>0;
    std::printf("%s negative control: the legacy law crashes %d of %zu logged hails in this model\n",control ? "ok  " : "FAIL",legacyCrashes,
                sizeof(logged)/sizeof(logged[0]));
    return fails+!control;
}

// Whether its own airframe takes it out of the hail state `s` (flat ground at 0) before the ground: the production
// law's recovery (hail_glide.h LimitAim: its wings levelled along its track and kRecoverClimb asked, its lift all the
// wing gives) flown from the first frame, until it climbs wings level. A hail state its airframe cannot pull out of is
// no claim on the law: the B-52 (2 g) inverted in a 20 deg dive at 190 m/s needs ~3.7 km of radius to pull out,
// ~220 m of height after rolling upright, from 250 m (2026-11-30: the real airframes; the fighter's 9 g an eighth of it).
bool Recovers(const pjet::Perf& k,Jet j){
    for(float t=0;t<kMostSeconds;t+=kDt) {
        if(j.dir[1]>=0.0f && j.up[1]>=kLandBank)return true;
        float track[3]={j.dir[0],0.0f,j.dir[2]};
        if(!Norm(track)){track[0]=j.up[0];track[2]=j.up[2];if(!Norm(track)){track[0]=0;track[2]=1;}}
        float to[3]={track[0],hail::kRecoverClimb,track[2]};Norm(to);
        Fly(j,k,to,FerrySpeed(k),false);
        if(j.pos[1]<=kTouch)return false;
    }
    return false;
}

// The sweep of one wing kind: hail states round a strip at the origin heading north. Never into the ground, and most
// of them must actually land (a law that never descends would not crash either): 9 in 10 of this kind's (before the
// split: of all the kinds' together; every kind lands all 1296). Only the states its airframe can pull out of
// (Recovers): the others are counted and shown, never flown.
int Sweep(const pjet::Perf& wing){
    const pjet::Perf k=Flying(wing);
    Flights flights("sweep",k);
    const float touch[3]={0,0,0};
    int flown=0,landed=0,gaveUpShown=0,kindFails=0,beyond=0;
    for(float y:{250.0f,500.0f,800.0f})for(float sp:{k.minAir+20.0f,0.5f*(k.minAir+k.top),k.top-10.0f})
    for(float climb:{-20.0f,0.0f,30.0f})for(float bank:{0.0f,90.0f,175.0f})for(int bearing=0;bearing<4;++bearing)for(int head=0;head<4;++head) {
        const float a=bearing*kPi/2.0f;
        const Jet s=Start(std::sin(a)*1500.0f,y,std::cos(a)*1500.0f,sp,climb,head*90.0f+20.0f,bank);
        const std::optional<Result> hail=flights.Next([&]() -> std::optional<Result> {
            if(!Recovers(k,s))return std::nullopt;
            return Hail(k,s,touch,0.0f,Law::production);
        });
        if(!hail){++beyond;continue;}
        const Result& r=*hail;
        ++flown;
        if(r.end==End::landed)++landed;
        else if(r.end==End::gaveUp && trace && gaveUpShown++<6)std::printf("  gave up: %s y %.0f speed %.0f climb %.0f bank %.0f bearing %d heading %.0f\n",
            wing.name,y,sp,climb,bank,bearing,head*90.0f+20.0f);
        // Never into the ground: a hail that does not land must give up in the air (HandBack), not crash.
        if(r.end==End::crashed){
            if(kindFails++<3)std::printf("FAIL %s from (%.0f,%.0f,%.0f) %.0f m/s climb %.0f bank %.0f heading %.0f: crashed at %.1f m/s sink, %.0f m/s (phase %s)\n",
                wing.name,s.pos[0],s.pos[1],s.pos[2],sp,climb,bank,head*90.0f+20.0f,r.sink,r.speed,r.phase ? "final" : "ferry");
        }
    }
    const bool lands=landed==flown;
    std::printf("%s %-12s sweep: %d crashes, %d of %d landed (%d more past its airframe's pull-out)\n",kindFails || !lands ? "FAIL" : "ok  ",
                wing.name,kindFails,landed,flown,beyond);
    return kindFails+!lands;
}

// 2026-10-09 16:53:56 (EDF6VehicleCrew.log): a gunship hailed on a map whose walls stand at +-1600 flew 4 minutes
// along the wall at z -1600 for an outer point past it, until the hail ran out. Negative control: that approach's
// outer point (straight behind a 1500 m final, 4 turn radii) lies outside the walls.
const hail::Box kWalls{{-1600.0f,-1600.0f},{1597.0f,1597.0f}};
const hail::Box kBig{{-4000.0f,-4000.0f},{4000.0f,4000.0f}};   // a BigWorld map's
int Walls(){
    const pjet::Perf* gunship=Kind("gunship");
    const pjet::Perf* fighter=Kind("fighter");
    if(!gunship || !fighter){std::printf("FAIL no gunship or fighter perf\n");return 1;}
    int fails=0;
    {
        const float touch16[3]={347,24,129},head16=-30.0f,d16[2]={std::sin(head16*kPi/180.0f),std::cos(head16*kPi/180.0f)};
        const float room=std::fmax(1200.0f,4.0f*FerryRadius(*gunship));   // the historical outer point
        const float oldOuter[2]={touch16[0]-d16[0]*(kFinal+room),touch16[2]-d16[1]*(kFinal+room)};
        const bool outside=!hail::InBox(kWalls,oldOuter[0],oldOuter[1],0.0f);
        std::printf("%s negative control: the 16:53 gunship's old outer point (%.0f,%.0f) lies %s the walls\n",outside ? "ok  " : "FAIL",
                    oldOuter[0],oldOuter[1],outside ? "outside" : "inside");
        fails+=!outside;
        const Result r=Hail(*gunship,Start(-601,399,161,75,0,-6,57),touch16,head16,Law::production,kWalls);
        const bool honest=r.end==End::refused || (r.end==End::landed && r.beyond<0.0f);
        std::printf("%s the 16:53 gunship hail now: %s (never flown at the wall: refused at once, or landed inside it)\n",honest ? "ok  " : "FAIL",Name(r.end));
        fails+=!honest;
    }
    {   // The entry fits but the downwind turn does not.
        const hail::Box mid{{-2500.0f,-2500.0f},{2500.0f,2500.0f}};
        const float t0[3]={0,0,0},north[3]={0,0,1},R=FerryRadius(*fighter);
        const bool entryIn=hail::InBox(mid,0.0f,-hail::kFinalLength,0.5f*R);
        const bool refused=!hail::PlanPattern(t0,north,R,mid).ok;
        std::printf("%s a strip whose final fits but whose turn does not is refused (entry inside %d)\n",entryIn && refused ? "ok  " : "FAIL",entryIn);
        fails+=!(entryIn && refused);
    }
    return fails;
}

// One wing on a walled map: strips round its middle (12 headings), hailed from states 600 m from the middle. Where an
// approach fits (PlanPattern) it lands, never meets the ground and never goes past a wall (there the wall turns it back);
// where none fits the hail is refused at once.
int OnMap(const char* part,const pjet::Perf& wing,const hail::Box& box){
    const pjet::Perf k=Flying(wing);
    Flights flights(part,k);
    int planned=0,down=0,out=0,crashed=0,cases=0;float worst=-1e9f;
    for(int h=0;h<12;++h)for(float tx:{-400.0f,0.0f,400.0f}) {
        const float touch2[3]={tx,0,tx*0.5f},head=h*30.0f;
        const float dd[3]={std::sin(head*kPi/180.0f),0.0f,std::cos(head*kPi/180.0f)};
        if(!hail::PlanPattern(touch2,dd,FerryRadius(k),box).ok)continue;
        ++planned;
        for(float y:{250.0f,500.0f})for(float bank:{0.0f,90.0f})for(int bearing=0;bearing<4;++bearing)for(int hd=0;hd<4;++hd) {
            const float a=bearing*kPi/2.0f;
            const Result r=*flights.Next([&]{return std::optional<Result>(Hail(k,Start(std::sin(a)*600.0f,y,std::cos(a)*600.0f,0.5f*(k.minAir+k.top),0.0f,hd*90.0f+20.0f,bank),touch2,head,Law::production,box));});
            ++cases;down+=r.end==End::landed;crashed+=r.end==End::crashed;
            if(r.beyond>worst)worst=r.beyond;
            if(r.beyond>0.0f)++out;
            if(trace)std::printf("  CASE %s strip (%.0f,%.0f) heading %.0f bearing %d y %.0f bank %.0f heading %.0f\n",Name(r.end),tx,tx*0.5f,head,bearing,y,bank,hd*90.0f+20.0f);
            if(trace && r.beyond>0.0f)std::printf("  past %.0f m at (%.0f,%.0f) at %.0f m/s phase %d: strip (%.0f,%.0f) heading %.0f, from bearing %d y %.0f bank %.0f heading %.0f\n",
                r.beyond,r.beyondAt[0],r.beyondAt[2],r.beyondSpeed,r.beyondPhase,tx,tx*0.5f,head,bearing,y,bank,hd*90.0f+20.0f);
        }
    }
    // map4000's 36 candidate strips: the measured baseline for each family, including
    // both drone variants' full coverage and a viable approach for each B-52 variant.
    int minimum=0;
    if(box.hi[0]==kBig.hi[0]) {
        minimum=24;   // interceptors, multiroles and the transport
        if(k.air==&aero::kXQ58)minimum=36;
        if(k.air==&aero::kA10)minimum=34;
        if(k.air==&aero::kAC130 || k.air==&aero::kF16)minimum=18;
        if(k.air==&aero::kB52)minimum=1;
    }
    const bool ok=planned>=minimum && !crashed && !out && down==cases;
    std::printf("%s %-12s (turns of %.0f m at %.0f m/s) on a +-%.0f map: %d of 36 strips fit, %d of %d hails landed, %d crashed, %d went past a wall (furthest %.0f m)\n",
                ok ? "ok  " : "FAIL",wing.name,FerryRadius(k),FerrySpeed(k),box.hi[0],planned,down,cases,crashed,out,worst);
    return !ok;
}

// Runs the unit `name` ("logged", "walls", "sweep:<kind>", "map1600:<kind>", "map4000:<kind>"); -1: no such unit.
// "selfcheck:fail" / "selfcheck:die" (not in --list): a unit that misses, one that dies (tests/hail_glide_shard_test.py).
int Run(const char* name){
    if(std::strcmp(name,"selfcheck:fail")==0)return 1;
    if(std::strcmp(name,"selfcheck:die")==0){std::fprintf(stderr,"the reason it died\n");std::abort();}
    if(std::strcmp(name,"logged")==0)return Logged();
    if(std::strcmp(name,"walls")==0)return Walls();
    const char* colon=std::strchr(name,':');
    if(!colon)return -1;
    const pjet::Perf* k=Kind(colon+1);
    if(!k)return -1;
    const std::size_t n=(std::size_t)(colon-name);
    if(n==5 && std::strncmp(name,"sweep",n)==0)return Sweep(*k);
    if(n==7 && std::strncmp(name,"map1600",n)==0)return OnMap("map1600",*k,kWalls);
    if(n==7 && std::strncmp(name,"map4000",n)==0)return OnMap("map4000",*k,kBig);
    return -1;
}

// The unit running, for Died.
const char* running="";
// A unit that dies (an assert, an access violation) is named before the check ends.
void Died(int sig){
    std::fflush(stdout);
    std::fprintf(stderr,"FAIL %s: died (signal %d)\n",running,sig);
    std::fflush(stderr);
    std::_Exit(3);
}
// Runs `units` in order; the failures, and what failed said last.
int RunAll(const std::vector<std::string>& units){
    int fails=0;std::string failed;
    for(const auto& u:units) {
        running=u.c_str();
        const int f=Run(running);
        if(f<0)std::printf("FAIL no unit %s (--list)\n",running);
        if(f){fails+=f<0 ? 1 : f;failed+=" "+u;}
        std::fflush(stdout);   // in order with a later unit's stderr
    }
    if(fails)std::printf("FAILED units:%s\n",failed.c_str());
    return fails;
}

// The hails a unit flies, about: the time it takes.
int Hails(const std::string& unit){
    const std::size_t colon=unit.find(':');
    if(colon==std::string::npos)return 1;
    if(unit.compare(0,colon,"sweep")==0)return 3*3*3*3*4*4;
    const pjet::Perf& k=*Kind(unit.c_str()+colon+1);
    const hail::Box& box=unit.compare(0,colon,"map1600")==0 ? kWalls : kBig;
    int planned=0;
    for(int h=0;h<12;++h)for(float tx:{-400.0f,0.0f,400.0f}) {
        const float touch[3]={tx,0,tx*0.5f},head=h*30.0f,d[3]={std::sin(head*kPi/180.0f),0.0f,std::cos(head*kPi/180.0f)};
        planned+=hail::PlanPattern(touch,d,FerryRadius(k),box).ok;
    }
    return 1+planned*2*2*4*4;
}
// The units of part `shard` of `count`: every unit in one part, the units of one flight (Flights) in the same one, the
// parts about equally long (the longest group first, each to the part with the least so far). Without a unit's result in
// it, so each part works out the same split.
std::vector<std::string> Shard(const std::vector<std::string>& units,int shard,int count){
    struct Group { std::string part; const pjet::Perf* k; int hails; std::vector<std::size_t> units; };
    std::vector<Group> groups;
    for(std::size_t i=0;i<units.size();++i) {
        const std::size_t colon=units[i].find(':');
        const std::string part=units[i].substr(0,colon);
        const pjet::Perf* k=colon==std::string::npos ? nullptr : Kind(units[i].c_str()+colon+1);
        const auto same=std::find_if(groups.begin(),groups.end(),[&](const Group& g){return k && g.k && g.part==part && SameFlight(*g.k,*k);});
        if(same!=groups.end())same->units.push_back(i);
        else groups.push_back({part,k,Hails(units[i]),{i}});
    }
    std::stable_sort(groups.begin(),groups.end(),[](const Group& a,const Group& b){return a.hails>b.hails;});
    std::vector<int> load(count);
    std::vector<std::size_t> mine;
    for(const auto& g:groups) {
        const auto least=std::min_element(load.begin(),load.end());
        *least+=g.hails;
        if(least-load.begin()==shard)mine.insert(mine.end(),g.units.begin(),g.units.end());
    }
    std::sort(mine.begin(),mine.end());
    std::vector<std::string> out;
    for(const std::size_t i:mine)out.push_back(units[i]);
    return out;
}
}  // namespace

// hail_glide_check [--trace] [UNIT...]: the named units (none: all of them, in order); --shard I/N: part I (0..N-1) of
// N of them; --list: the units' names (with --shard, the part's);
// KIND Y SPEED CLIMB BANK BEARING HEADING: one production hail traced.
int main(int argc,char** argv){
    std::signal(SIGABRT,Died);std::signal(SIGSEGV,Died);std::signal(SIGFPE,Died);std::signal(SIGILL,Died);
    if(argc>7) {   // one case traced: kind y speed climb bank bearing(0-3) heading
        trace=true;
        for(const auto& b:pjet::kBoardable)if(std::strcmp(b.perf.name,argv[1])==0) {
            const float a=std::atoi(argv[6])*kPi/2.0f;const float touch[3]={0,0,0};
            const Jet s=Start(std::sin(a)*1500.0f,(float)std::atof(argv[2]),std::cos(a)*1500.0f,(float)std::atof(argv[3]),
                              (float)std::atof(argv[4]),(float)std::atof(argv[7]),(float)std::atof(argv[5]));
            const Result r=Hail(b.perf,s,touch,0.0f,Law::production);
            std::printf("%s sink %.1f speed %.1f\n",Name(r.end),r.sink,r.speed);
        }
        return 0;
    }
    // Every unit, in the order the check printed them before it was split: as many as there are wings (no table to
    // outgrow and cut short).
    std::vector<std::string> names{"logged"};
    for(const char* part:{"sweep","walls","map1600","map4000"}) {
        if(std::strcmp(part,"walls")==0){names.emplace_back("walls");continue;}
        for(const auto& b:pjet::kBoardable)
            if(b.frame==pjet::Airframe::wing)names.push_back(std::string(part)+":"+b.perf.name);
    }
    bool list=false;int shard=0,count=0;
    std::vector<std::string> asked;
    for(int i=1;i<argc;++i) {
        if(std::strcmp(argv[i],"--list")==0)list=true;
        else if(std::strcmp(argv[i],"--trace")==0)trace=true;
        else if(std::strcmp(argv[i],"--shard")==0) {
            char end=0;
            if(++i>=argc || sscanf_s(argv[i],"%d/%d%c",&shard,&count,&end,1u)!=2 || shard<0 || shard>=count) {
                std::printf("FAIL --shard I/N: I must be 0..N-1\n");
                return 2;
            }
        }
        else asked.emplace_back(argv[i]);
    }
    if(count && !asked.empty()){std::printf("FAIL --shard I/N takes no unit\n");return 2;}
    const std::vector<std::string> mine=!asked.empty() ? asked : count ? Shard(names,shard,count) : names;
    if(list){for(const auto& n:mine)std::printf("%s\n",n.c_str());return 0;}
    if(count)std::printf("shard %d/%d: %zu of %zu units\n",shard,count,mine.size(),names.size());
    const int fails=RunAll(mine);
    std::printf(fails ? "hail_glide_check: %d FAILED\n" : "hail_glide_check: all passed\n",fails);
    return fails ? 1 : 0;
}
