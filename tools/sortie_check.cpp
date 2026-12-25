// The sorties' geometry offline (src/sortie_plan.h as src/jet_sortie.cpp and src/heli.cpp fly them;
// docs/plans/plan-2026-10-25-strikes.md §1.2):
//  - the pass line: along the heading through the mark, a formation's aircraft keeping their places abreast (at most
//    kMaxOffset across), along it negative short of the mark;
//  - a gun run's line: two ground points or a heading make the request, and the bomb gap spreads a load over the line;
//  - the lap: a circle counted either way round across the angle's wrap, done after one full turn, not before;
//  - the circle's velocity: round the centre at its speed on the radius, back onto it from inside and outside;
//  - the air sweep: its flyers within its radius of the mark alone, and what ends it (clear, empty, spent, its time up);
//
//   cmake --build build --target sortie_check && build\sortie_check.exe        exit code 0: every check passed
#include "../src/sortie_plan.h"
#include "../src/strike_path.h"
#include "../src/salvo_volley.h"
#include "../src/airbound.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
using namespace crew::sortie;
int failures=0;
void Check(bool ok,const char* what) {
    std::printf("%s  %s\n",ok ? "ok  " : "FAIL",what);
    if(!ok)++failures;
}
bool Near(float a,float b,float tol) { return std::fabs(a-b)<=tol; }

void Lines() {
    const float mark[3]={100,20,50},heading[3]={0,0,1};
    const float lead[3]={100,300,-2000},left[3]={130,300,-2000},wide[3]={500,300,-2000};
    const Line a=LineThrough(mark,lead,heading),b=LineThrough(mark,left,heading),c=LineThrough(mark,wide,heading);
    Check(Near(a.at[0],100,1e-3f) && Near(a.at[2],50,1e-3f) && Near(a.dir[2],1,1e-5f),"the lead's line runs through the mark");
    Check(Near(b.at[0]-a.at[0],30,1e-3f) && Near(b.dir[0],a.dir[0],1e-6f),"a wingman's line beside it, as far as it flies abreast");
    Check(Near(std::fabs(c.at[0]-mark[0]),kMaxOffset,1e-3f),"no line farther than kMaxOffset across from the mark");
    Check(Near(Along(a,lead),-2050,1e-2f) && Along(a,mark)==0.0f,"along: negative short of the mark");
    float p[3];Ahead(a,lead,200,p);
    Check(Near(p[2],-1800,1e-2f) && Near(p[0],100,1e-3f),"ahead: on the line, on from where it is");
    const float none[3]={0,0,0};
    const Line d=LineThrough(mark,lead,none);
    Check(Near(d.dir[2],1,1e-4f),"no heading: toward the mark");
}

void RunLine() {
    const float speed=200.0f;
    const unsigned long long gap=LineBombGapMs(6,speed,150.0f);
    Check(Near(static_cast<float>(gap)*0.001f*speed*5.0f,300.0f,2.0f),"six bombs a gap apart cover the line");
    Check(LineBombGapMs(1,speed,150.0f)==250 && LineBombGapMs(6,0.0f,150.0f)==250,"one bomb or no speed: a fixed gap");
    const float start[3]={10.0f,20.0f,40.0f},end[3]={310.0f,20.0f,440.0f};
    RunSpec request;
    float centre[3]{};
    Check(RunFromPoints(start,end,&request,centre) && RunValid(request) &&
          Near(request.half,250.0f,0.01f) && Near(request.x,0.6f,0.001f) && Near(centre[2],240.0f,0.01f),
          "two ground points define the requested direction, midpoint and distance");
    Check(!RunFromPoints(start,start,&request,centre),"a zero-length run cannot be called");
    // The way in alone (a flown call's heading, no line): unit, half 0; any other length refused on the wire.
    const RunSpec way=HeadingRun(3.0f,4.0f);
    Check(HasHeading(way) && RunValid(way) && way.half==0.0f && Near(way.x,0.6f,1e-5f) && Near(way.z,0.8f,1e-5f),
          "a heading alone is a valid request, made unit");
    Check(!HasHeading(HeadingRun(0.0f,0.0f)) && RunValid(RunSpec{}) && !RunValid(RunSpec{2.0f,0.0f,0.0f}) &&
          !RunValid(RunSpec{1.0f,0.0f,5.0f}),"no heading is none; a non-unit heading or a too short line is refused");
    const auto shortGap=LineBombGapMs(6,speed,100.0f),longGap=LineBombGapMs(6,speed,250.0f);
    Check(shortGap<longGap && Near(static_cast<float>(longGap)*0.001f*speed*5.0f,500.0f,2.0f),
          "release timing follows the length of the marked attack run");
}

void Laps() {
    const float c[3]={0,0,0};
    Lap l;bool early=false;
    for(int i=0;i<=360;++i) {
        const float a=static_cast<float>(i)*kPi/180.0f+2.5f;   // across the angle's wrap at pi
        const float p[3]={std::cos(a)*100.0f,0,std::sin(a)*100.0f};
        LapStep(l,c,p);
        if(i<359 && LapDone(l))early=true;
    }
    Check(!early && LapDone(l),"a lap counts done after one full turn, not before (across the wrap)");
    Lap r;
    for(int i=0;i<=360;++i){const float a=-static_cast<float>(i)*kPi/180.0f;const float p[3]={std::cos(a)*100.0f,0,std::sin(a)*100.0f};LapStep(r,c,p);}
    Check(LapDone(r) && r.swept<0.0f,"the other way round as well");
    // The Arsenal Bird's lap (600 m round at 25 m/s, some 150 s) is not given up while flown, only once it stops sweeping.
    Lap slow;bool stalled=false;
    const unsigned long long lapMs=150000;
    for(unsigned long long ms=0;ms<=lapMs;ms+=16) {
        const float a=static_cast<float>(ms)/static_cast<float>(lapMs)*2.0f*kPi;
        const float p[3]={std::cos(a)*600.0f,0,std::sin(a)*600.0f};
        LapStep(slow,c,p,1000+ms);
        if(LapStalled(slow,1000,1000+ms))stalled=true;
    }
    Check(!stalled && LapDone(slow),"a slow wide lap flown is not stalled, however long it takes");
    const unsigned long long end=slow.progressAt;
    Check(!LapStalled(slow,1000,end+kSearchMs) && LapStalled(slow,1000,end+kSearchMs+1),"held in one place it stalls kSearchMs on");
    Lap never;
    Check(!LapStalled(never,1000,1000+3*kSearchMs) && LapStalled(never,1000,1001+3*kSearchMs),"never come onto it, 3 kSearchMs");
}

void Circle() {
    const float c[3]={0,0,0};
    float v[3];
    const float on[3]={kCircleRadius,0,0};
    CircleVelocity(c,on,kCircleRadius,kCircleSpeed,1,v);
    Check(Near(v[0],0,1e-4f) && Near(v[2],kCircleSpeed,1e-4f),"on the circle: its speed, tangent to it");
    const float in[3]={kCircleRadius-20.0f,0,0},out[3]={kCircleRadius+20.0f,0,0};
    CircleVelocity(c,in,kCircleRadius,kCircleSpeed,1,v);
    const bool outward=v[0]>0.0f;
    CircleVelocity(c,out,kCircleRadius,kCircleSpeed,1,v);
    Check(outward && v[0]<0.0f,"back onto the radius from inside and from outside");
    CircleVelocity(c,on,kCircleRadius,kCircleSpeed,-1,v);
    Check(Near(v[2],-kCircleSpeed,1e-4f),"the other way round");
}
// The salvo's volleys (src/salvo_volley.h): the rhythm, the rails, and the rounds over the enemies locked.
void Volleys() {
    namespace salvo=crew::salvo;
    Check(salvo::VolleyFrames(salvo::kRounds)==93 && salvo::VolleyFrames(8)==0 && salvo::VolleyFrames(9)==3 &&
          salvo::VolleyFrames(0)==0,"32 volleys three frames apart");
    Check(salvo::kVolley>=salvo::kMuzzles && salvo::kVolley%salvo::kMuzzles==0,"every rail fires each volley");
    // Nodes: enemy A twice (two lock points), B, a dead lock, C.
    int a=0,b=0,c=0;
    const void* objects[]={&a,&b,&a,nullptr,&c};
    int enemyOf[5];
    Check(salvo::NumberEnemies(objects,5,enemyOf)==3 && enemyOf[0]==0 && enemyOf[1]==1 && enemyOf[2]==0 && enemyOf[3]==-1 &&
          enemyOf[4]==2,"enemies numbered in the order first locked, a dead lock none");
    const int first[]={0,1,4,2,1,4};   // A, B, C, then A's second point, B again, C again
    bool order=true;
    for(int r=0;r<6;++r)order=order && salvo::SalvoNode(r,enemyOf,5,3)==first[r];
    Check(order,"every enemy one round before any gets a second; an enemy's lock points in turn");
    int per[3]={},points[2]={};
    bool live=true;
    for(int r=0;r<salvo::kRounds;++r) {
        const int node=salvo::SalvoNode(r,enemyOf,5,3);
        live=live && node>=0 && enemyOf[node]>=0;
        if(node>=0 && enemyOf[node]>=0)++per[enemyOf[node]];
        if(node==0 || node==2)++points[node/2];
    }
    Check(live && per[0]==86 && per[1]==85 && per[2]==85 && points[0]==43 && points[1]==43,
          "256 rounds over 3 enemies: 86 85 85, never the dead lock");
    const void* dead[]={nullptr,nullptr};
    int none[2];
    Check(salvo::NumberEnemies(dead,2,none)==0 && salvo::SalvoNode(0,none,2,0)==-1 && salvo::SalvoNode(0,enemyOf,0,0)==-1,
          "no live lock: the round goes unguided");
    int one=0;
    const void* single[]={&one};
    int so[1];
    bool all=salvo::NumberEnemies(single,1,so)==1;
    for(int r=0;r<salvo::kRounds;++r)all=all && salvo::SalvoNode(r,so,1,1)==0;
    Check(all,"one lock takes the whole salvo");
}
}  // namespace

// The marked strafe (jet_sortie.cpp MarkedRun; the user, 2026-11-26: 「扫射时间是不是不对」「只有机枪」「需要绕一或n圈」).
void Strafe() {
    // The strike jet's: gunClose 120, the guns' reach 1000, attack 215 m/s.
    const float least=120.0f*2.6f,preferred=900.0f,speed=215.0f;
    // The old run: the nose 260 m on from 160 m up was at the 70 m floor 215 m (2.5 s) in, on a line of 500.
    Check(StrafeDescent(160.0f,260.0f,215.0f)<=70.5f,"the old fixed lead came down to its floor 2.5 s into the line");
    float last=0.0f;bool covered=true,longer=true,rockets=true;
    const float halves[]={100.0f,250.0f,400.0f,600.0f};
    for(float half:halves) {
        const float over=StrafeHeight(half,preferred),lead=StrafeLead(half,over,least,kStrafeLeadMost);
        // In at its height, the nose's point walking the whole line: never under the floor before the end.
        covered=covered && StrafeDescent(over,lead,2.0f*half)>=kStrafeFloor*0.99f && over>=kStrafeLow && over<=kStrafeTop;
        // The guns reach the point all the way (lead within reach) and the rockets fire on it (past 2.5 gunClose,
        // inside kRocketOpen 1400: jet_combat.cpp Fire), so a strafe is guns and stores, not guns only.
        rockets=rockets && lead>120.0f*2.5f && lead<1400.0f && lead<=1000.0f;
        const float s=StrafeSeconds(half,speed);
        longer=longer && s>last;last=s;
    }
    Check(covered,"the strafe's height and lead last the whole line down to the floor");
    Check(rockets,"the lead lies inside the guns' reach and the rockets' window all the line");
    Check(longer && Near(StrafeSeconds(250.0f,speed),500.0f/speed,1e-4f),"the fire window grows with the line: 2 half / speed");
    Check(!StrafeOpen(-600.0f,300.0f,250.0f) && StrafeOpen(-550.0f,300.0f,250.0f) && !StrafeOver(0.0f,200.0f,250.0f) &&
          StrafeOver(100.0f,200.0f,250.0f),"the window opens with the point at the line's start, over past its end");
    // The capture: on the line along it needs nothing; beside it, turns it can make; heading away, a lap (never flown).
    const float r=900.0f;
    Check(Near(CaptureDistance(0.0f,0.0f,r),0.0f,1e-3f),"on the line along it: captured");
    Check(CaptureDistance(100.0f,1.6f,r)>=1e8f && CaptureDistance(-50.0f,-1.6f,r)>=1e8f,"heading away from along it: no capture");
    const float s1=CaptureDistance(50.0f,0.0f,r),s2=CaptureDistance(200.0f,0.0f,r);
    Check(s1>0.0f && s2>s1 && s2<2.0f*r+1.0f,"beside it, parallel: an S onto it, longer the farther off");
    Check(CaptureDistance(200.0f,-0.3f,r)<CaptureDistance(200.0f,0.3f,r),"closing on it takes less than drifting off it");
}

// The closing strafe (sortie_plan.h ClosingShare..ClosingSeconds, src/strike_path.h StrafePoint; the user, 2026-12-10:
// 「他完全不像一个正常的飞机支援」: a DN fighter's 260 m line under fire 1.1 s at 235 m/s). Flown point by point (its
// nose on the point, its height falling as the slope to it), the run ends on its floor from the height planned; its
// window lasts (2 half + lead - closing) / speed, longer than the old 2 half / speed; the leads chosen keep it over it.
// Its dive is steepest as the window opens (over its opening lead) and shallows as its lead closes: it comes onto its
// floor at floor / closing, the slope PlanRun takes its pull-out at.
void Closing() {
    bool ends=true,longer=true,chosen=true,steeper=true;
    const float speeds[]={215.0f,235.0f,245.0f},halves[]={50.0f,130.0f,300.0f,600.0f},floors[]={kStrafeFloor,90.0f,160.0f};
    const float leads[]={312.0f,682.0f,900.0f};
    for(float v:speeds)for(float half:halves)for(float f:floors)for(float lead:leads) {
        const float settle=v*kStrafeSettleS,closing=crew::strike::CloseLead(lead,180.0f);
        const float over=ClosingHeight(half,settle,lead,closing,f);
        // Flown: the settle a straight dive at the line's start, then the point walked down the line.
        float h=over*lead/(lead+settle);
        const float open=-half-lead,span=2.0f*half+lead-closing;
        float last=1e9f,d=lead;bool shallowing=true;
        for(int i=0;i<20000;++i) {
            const float a=open+span*(static_cast<float>(i)+0.5f)/20000.0f;
            d=crew::strike::StrafePoint(a,half,lead,closing)-a;   // the lead now
            shallowing=shallowing && h/d<=last*1.0001f;last=h/d;
            h-=h/d*span/20000.0f;
        }
        const bool clamped=over<=kStrafeLow*1.0001f || over>=kStrafeTop*0.9999f || over<=f*1.25f*1.0001f;
        ends=ends && (clamped ? h>=f*0.99f || over>=kStrafeTop*0.9999f : Near(h,f,f*0.01f));
        ends=ends && Near(h,over*ClosingShare(half,settle,lead,closing),over*0.01f);
        steeper=steeper && shallowing && Near(last,h/closing,h/closing*0.02f);
        longer=longer && ClosingSeconds(half,lead,closing,v)>=StrafeSeconds(half,v) &&
               Near(ClosingSeconds(half,lead,closing,v),(2.0f*half+lead-closing)/v,1e-3f);
        // The leads it takes from a height: its preferred opening when that lasts, the nearest closing that does.
        const float l=ClosingLead(half,settle,over,lead,kStrafeLeadMost,f);
        const float c=ClosingFor(half,settle,l,over,crew::strike::CloseLead(l,180.0f),f);
        chosen=chosen && l>=lead-0.01f && c<=l+0.01f && c>=crew::strike::CloseLead(l,180.0f)-0.01f &&
               (over*ClosingShare(half,settle,l,c)>=f*0.999f || l>=kStrafeLeadMost-0.01f);
        if(!clamped)chosen=chosen && Near(l,lead,0.01f) && Near(c,closing,closing*0.002f);
    }
    Check(ends,"the closing run planned from its height ends on its floor (flown point by point)");
    Check(steeper,"...its dive shallowing as it closes, at its floor floor / closing (PlanRun's DiveFloor pull-out slope)");
    Check(longer,"its window (2 half + lead - closing) / speed, never shorter than the old 2 half / speed");
    Check(chosen,"the leads from a height: the preferred opening, the nearest closing whose run stays over its floor");
    // The log's run: a 260 m line, lead 682 m at 235 m/s: 1.1 s held, 2.5 s closing.
    Check(Near(StrafeSeconds(130.0f,235.0f),1.106f,0.01f) && ClosingSeconds(130.0f,682.0f,341.0f,235.0f)>=2.5f,
          "the 2026-12-10 run: 1.1 s of fire before, 2.5 s closing");
}

// The straight run in (StraightRunIn; the user, 2026-11-27: 「还是会进场先转圈」): from an entry that far out on its line a
// marked strafe (jet_sortie.cpp MarkedRun, src/strike_path.h) comes onto its lane with room, whatever height it
// comes down from and whatever its lead; it still has a settle on the line before its nose goes down. The jets' kinds'
// attack speeds (jet_internal.h kKinds: 215-245 m/s) and their guns' close (120-150 m).
void StraightIn() {
    bool ok=true;
    const float attacks[]={215.0f,225.0f,235.0f,245.0f},halves[]={kRunMin*0.5f,300.0f,kRunMax*0.5f};
    const float overs[]={kStrafeFloor*1.06f,kStrafeLow,450.0f,kStrafeTop};
    for(float attack:attacks)for(float half:halves)for(float over:overs) {
            const float settle=attack*kStrafeSettleS,run=half+settle*0.5f;
            const float lead=StrafeLead(run,over,120.0f*2.6f,kStrafeLeadMost);
            const float t=StraightRunIn(true,half,attack);
            const float room=-half-settle-lead+t;   // MarkedRun: along = -t at the entry
            ok=ok && room>=settle;
        }
    Check(ok,"a marked strafe's entry leaves a settle of room on its line before its nose goes down: no miss, no lap");
    Check(StraightRunIn(false,300.0f,215.0f)==0.0f && StraightRunIn(true,300.0f,0.0f)==0.0f && StraightRunIn(true,0.0f,215.0f)==0.0f,
          "no run in asked for a pass that is not a jet's gun run down a line (every gun run has one: support_dispatch.cpp Plan)");
}

// A ground run's least line (the user, 2026-11-27: as long as it takes to let every ground store go) and the map's drag.
void Drag() {
    const auto nearly=[](float a,float b){return std::fabs(a-b)<0.5f;};
    // 12 bombs 150 ms apart at 200 m/s: 330 m; 38 rockets in ripples of 4 a 600 ms: 9 gaps, 1080 m; 6 missiles: a 700 ms
    // lock and 5 gaps, 4.2 s, 840 m; the slowest store sets it.
    Check(nearly(RunLeast(RunLoad{12,0,0},200.0f),330.0f),"bombs: their gaps at its speed");
    Check(nearly(RunLeast(RunLoad{0,38,0},200.0f),1080.0f),"rockets: a ripple of four every 600 ms");
    Check(nearly(RunLeast(RunLoad{0,0,6},200.0f),840.0f),"missiles: the lock, then one a gap");
    Check(nearly(RunLeast(RunLoad{12,38,6},200.0f),1080.0f),"several stores: the slowest to empty");
    Check(nearly(RunLeast(RunLoad{},215.0f),kRunMin) && nearly(RunLeast(RunLoad{1,4,0},215.0f),kRunMin),
          "nothing to space out: the shortest line");
    Check(nearly(RunLeast(RunLoad{200,0,0},300.0f),kRunMax),"never past the longest line");
    Check(nearly(RunLeast(RunLoad{12,0,0},-1.0f),kRunMin) && nearly(RunLeast(RunLoad{12,0,0},NAN),kRunMin),
          "no speed: the shortest");
    // The drag: its way from the press toward the pointer, as long as dragged within least..kRunMax.
    const float a[3]={100.0f,5.0f,200.0f};
    RunSpec r;float c[3],e[3];
    const float b[3]={100.0f,7.0f,800.0f};
    Check(RunFromDrag(a,b,330.0f,1.0f,0.0f,&r,c,e) && nearly(r.z,1.0f) && nearly(r.x,0.0f) && nearly(r.half,300.0f) &&
          nearly(c[2],500.0f) && nearly(e[2],800.0f) && nearly(e[0],100.0f) && RunValid(r),"a long drag: its way, its length");
    const float shortDrag[3]={160.0f,5.0f,200.0f};
    Check(RunFromDrag(a,shortDrag,330.0f,0.0f,1.0f,&r,c,e) && nearly(r.x,1.0f) && nearly(r.half,165.0f) && nearly(e[0],430.0f) &&
          nearly(c[0],265.0f),"a drag short of the least: its way, the least long");
    const float distant[3]={100.0f,5.0f,5000.0f};
    Check(RunFromDrag(a,distant,330.0f,1.0f,0.0f,&r,c,e) && nearly(r.half,kRunMax*0.5f) && RunValid(r),"never past the longest");
    const float click[3]={110.0f,5.0f,205.0f};
    Check(RunFromDrag(a,click,330.0f,0.0f,-2.0f,&r,c,e) && nearly(r.z,-1.0f) && nearly(r.half,165.0f) && nearly(e[2],-130.0f),
          "a click: the given way (normalised), the least long");
    Check(!RunFromDrag(a,a,330.0f,0.0f,0.0f,&r,c,e),"a click with no way: none");
    Check(RunFromDrag(a,a,10.0f,1.0f,0.0f,&r,c,e) && nearly(r.half,kRunMin*0.5f),"a least under the shortest line: the shortest");
    // The host lengthens a shorter line from the same start.
    RunSpec line{1.0f,0.0f,60.0f};float centre[3]={0.0f,0.0f,0.0f};
    RunLengthen(line,centre,330.0f);
    Check(nearly(line.half,165.0f) && nearly(centre[0],105.0f) && nearly(centre[2],0.0f),"lengthened: the start kept");
    RunLengthen(line,centre,200.0f);
    Check(nearly(line.half,165.0f) && nearly(centre[0],105.0f),"a line long enough stays");
    RunSpec heading=HeadingRun(1.0f,0.0f);float none[3]={0.0f,0.0f,0.0f};
    RunLengthen(heading,none,330.0f);
    Check(heading.half==0.0f && none[0]==0.0f,"a heading-only way is no line");
}

// The air sweep (airSweep, src/jet_sortie.cpp): only flyers within kSweepRadius of the mark (flat) taken; it ends once
// the sky there is clear, its air rounds are spent, none came after it got over the mark, or its time is up.
void Sweeps() {
    const float mark[3]={1000,50,-400};
    const float high[3]={1000+kSweepRadius-10,900,-400},out[3]={1000,300,-400+kSweepRadius+10},under[3]={1010,50,-390};
    Check(SweepTakes(mark,high,true),"a flyer high over the sweep's circle: taken (flat distance)");
    Check(!SweepTakes(mark,out,true),"a flyer past kSweepRadius of the mark: not taken");
    Check(!SweepTakes(mark,under,false),"a walker under the mark: never taken (no ground)");
    Check(SweepWithin(mark,under,kSweepOver) && !SweepWithin(mark,high,kSweepOver),"over the mark: within kSweepOver");
    const unsigned long long t0=10000;
    {   // in, a flyer fought, the sky clear kSweepClearMs after the last one
        Sweep s;
        Check(SweepStep(s,false,false,true,t0,t0+20000)==SweepEnd::none,"on its way in, nothing yet: on");
        Check(SweepStep(s,true,true,true,t0,t0+25000)==SweepEnd::none && s.engaged && s.over,"over the mark, a flyer: fighting");
        Check(SweepStep(s,true,false,true,t0,t0+25000+kSweepClearMs-1)==SweepEnd::none,"its flyer just gone: still looking");
        Check(SweepStep(s,true,false,true,t0,t0+25000+kSweepClearMs)==SweepEnd::cleared,"none for kSweepClearMs: cleared");
    }
    {   // over the mark and none comes: gives up kSweepEmptyMs after it got over, sooner than kSearchMs
        Sweep s;
        Check(SweepStep(s,false,false,true,t0,t0+30000)==SweepEnd::none,"never over yet: no give-up on the way in");
        Check(SweepStep(s,true,false,true,t0,t0+31000)==SweepEnd::none,"just over the mark: looking");
        Check(SweepStep(s,true,false,true,t0,t0+31000+kSweepEmptyMs-1)==SweepEnd::none,"short of kSweepEmptyMs: looking");
        Check(SweepStep(s,false,false,true,t0,t0+31000+kSweepEmptyMs)==SweepEnd::empty,"kSweepEmptyMs over it, none: empty");
        Check(kSweepEmptyMs<kSearchMs,"an empty sky given up sooner than a ground pass's search");
    }
    {   // out of air rounds mid-fight, and the cap
        Sweep s;
        Check(SweepStep(s,true,true,false,t0,t0+5000)==SweepEnd::spent,"no air rounds left: spent, flyer or not");
        Sweep f;
        Check(SweepStep(f,true,true,true,t0,t0+kSweepMostMs-1)==SweepEnd::none,"fighting short of kSweepMostMs: on");
        Check(SweepStep(f,true,true,true,t0,t0+kSweepMostMs)==SweepEnd::expired,"kSweepMostMs after its call: away, fighting or not");
    }
}

int main() {
    Sweeps();
    Lines();
    Strafe();
    Closing();
    RunLine();
    Laps();
    Circle();
    Drag();
    Volleys();
    StraightIn();
    std::printf(failures ? "\n%d check(s) FAILED\n" : "\nall checks passed\n",failures);
    return failures ? 1 : 0;
}
