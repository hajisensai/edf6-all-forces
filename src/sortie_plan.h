// The sorties' geometry without the game (src/jet_sortie.cpp and src/heli.cpp fly them, tools/sortie_check.cpp checks
// it; docs/plans/plan-2026-10-25-strikes.md §1.2): a sortie's aircraft make one pass at the mark and leave the map.
//   Line   the pass: level, along the way the aircraft came in, through the mark moved across by where it came in
//          beside its formation (a formation's aircraft keep their places abreast: three bombers lay three bands)
//   Lap    a circle round the mark counted as it is flown (the heli's death circle, the gunship's marking lap)
// and the few numbers each pass is made of.
#pragma once
#include <cmath>

namespace crew {
namespace sortie {
constexpr float kPi=3.14159265358979f;

// The passes (jet.h SortiePass's order after its `none`; tools/calls.py SORTIE_PASSES).
// Jets
constexpr float kMaxOffset=80.0f;         // m: a formation's aircraft at most this far across their line from the mark
constexpr float kPassBeyond=900.0f;       // m past the mark along its line a level pass ends (it withdraws)
constexpr float kMissilePassAlt=320.0f;   // m over the mark: the missile pass
constexpr float kBombLeastAlt=66.0f;      // m over the mark: lower, a bomb's own blast reaches the jet (none let go)
constexpr unsigned long long kLockMs=700,kMissileGapMs=700;   // a sortie's missiles: the nose held, then one a gap
constexpr unsigned long long kSearchMs=45000;   // a pass that found nothing to strike this long after it came gives up
// The air sweep (airSweep: src/jet_sortie.cpp; tools/calls.py, a jet airframe whose stores hold nothing for the ground; the
// user, 2026-12-10: 「DN 战斗机 这种没对地挂载的改成对空攻击模式不就好了，不让他对地」): in from off the map at its attack
// speed to over the mark, the flyers within kSweepRadius of the mark (flat) fought as any jet's dogfight, nothing on the
// ground taken; away once the sky there is clear (kSweepClearMs after its last flyer), its air rounds are spent, no flyer
// came kSweepEmptyMs after it got over the mark (kSweepOver), or kSweepMostMs after its call whatever.
constexpr float kSweepRadius=1500.0f,kSweepOver=600.0f;
constexpr unsigned long long kSweepClearMs=5000,kSweepEmptyMs=12000,kSweepMostMs=120000;
enum class SweepEnd : unsigned char { none, cleared, empty, spent, expired };
struct Sweep { bool over=false,engaged=false; unsigned long long overAt=0,seenAt=0; };
// Whether `p` lies within `radius` of the mark (flat: a flyer high over it is over it).
inline bool SweepWithin(const float* mark,const float* p,float radius=kSweepRadius) noexcept {
    const float x=p[0]-mark[0],z=p[2]-mark[2];
    return x*x+z*z<=radius*radius;
}
// The targets a sweep takes: a flyer within kSweepRadius of the mark, never one on the ground.
inline bool SweepTakes(const float* mark,const float* p,bool flyer) noexcept { return flyer && SweepWithin(mark,p); }
// One frame of the sweep at `ms` (its call at `begun`): `over` it is within kSweepOver of the mark, `target` it has a flyer
// to fight, `armed` air rounds left (guns or air-to-air missiles). What ends it, or none.
inline SweepEnd SweepStep(Sweep& s,bool over,bool target,bool armed,unsigned long long begun,unsigned long long ms) noexcept {
    if(over && !s.over){s.over=true;s.overAt=ms;}
    if(target){s.engaged=true;s.seenAt=ms;}
    if(!armed)return SweepEnd::spent;
    if(ms-begun>=kSweepMostMs)return SweepEnd::expired;
    if(target)return SweepEnd::none;
    if(s.engaged)return ms-s.seenAt>=kSweepClearMs ? SweepEnd::cleared : SweepEnd::none;
    return s.over && ms-s.overAt>=kSweepEmptyMs ? SweepEnd::empty : SweepEnd::none;
}
constexpr float kRunMin=100.0f,kRunMax=2400.0f;
// A call's way in (the user, 2026-11-26: 「叫支援的时候应该可以调整入场方向」): (x, z) the unit heading it flies in on, or
// none (0, 0: from the requester toward the target); `half` > 0 only with a gun run's line on the map (its
// half length, the target its centre). An aircraft comes in on that heading exactly (support_entry.h AirRoute).
struct RunSpec { float x=0.0f,z=0.0f,half=0.0f; };
inline bool HasHeading(const RunSpec& r) noexcept { return r.x!=0.0f || r.z!=0.0f; }
inline bool RunValid(const RunSpec& r) noexcept {
    if(r.half==0.0f && !HasHeading(r))return true;
    if(!std::isfinite(r.x+r.z+r.half) || std::fabs(r.x*r.x+r.z*r.z-1.0f)>=0.001f)return false;
    return r.half==0.0f || (r.half>=kRunMin*0.5f && r.half<=kRunMax*0.5f);
}
// The heading alone (no line): (x, z) made unit; none for a zero one.
inline RunSpec HeadingRun(float x,float z) noexcept {
    const float n=std::sqrt(x*x+z*z);
    if(!(n>1e-4f) || !std::isfinite(n))return RunSpec{};
    return RunSpec{x/n,z/n,0.0f};
}
inline bool RunFromPoints(const float* a,const float* b,RunSpec* out,float* centre) noexcept {
    const float x=b[0]-a[0],z=b[2]-a[2],length=std::hypot(x,z);
    if(!(length>=kRunMin && length<=kRunMax))return false;
    *out=RunSpec{x/length,z/length,length*0.5f};
    for(int i=0;i<3;++i)centre[i]=a[i]+(b[i]-a[i])*0.5f;
    return true;
}
// What one aircraft of a ground run (a gun run's line) lets go along it: its bombs, its rockets (rounds), its
// air-to-ground missiles. Its stores' rates on the line: a bomb every kBombGapMs (the store's own ripple is 8 frames,
// pylib/vcobjects.py Bomb.interval), a rocket ripple of kRocketRipple every kRocketGapMs
// (jet_combat.cpp Fire; vcobjects.py RKT burst), a missile after the lock's kLockMs and one every kMissileGapMs.
struct RunLoad { int bombs=0,rockets=0,missiles=0; };
constexpr unsigned long long kBombGapMs=150,kRocketGapMs=600;
constexpr int kRocketRipple=4;
// The shortest line it all goes down on (the user, 2026-11-27: the length "最短也得是能投完这架飞机所有对地挂载的距离"):
// the time its slowest store takes to empty at `speed` m/s, within kRunMin..kRunMax.
inline float RunLeast(const RunLoad& l,float speed) noexcept {
    float seconds=0.0f;
    if(l.bombs>1)seconds=static_cast<float>(l.bombs-1)*static_cast<float>(kBombGapMs)*0.001f;
    const int ripples=(l.rockets+kRocketRipple-1)/kRocketRipple;
    if(ripples>1)seconds=std::fmax(seconds,static_cast<float>(ripples-1)*static_cast<float>(kRocketGapMs)*0.001f);
    if(l.missiles>0)
        seconds=std::fmax(seconds,(static_cast<float>(kLockMs)+static_cast<float>(l.missiles-1)*static_cast<float>(kMissileGapMs))*0.001f);
    const float length=(speed>0.0f && std::isfinite(speed) ? speed : 0.0f)*seconds;
    return length<kRunMin ? kRunMin : length>kRunMax ? kRunMax : length;
}
// The map's ground run (the user, 2026-11-27: the way first, then the length; Broken Arrow's order drag): pressed at its
// start `a`, dragged toward `b`: along a -> b, as long as the drag and at least `least` (at most kRunMax). A press let go
// short of kRunDragLeast keeps the way it had (x, z: from the player toward the point, or turned) at `least`. `centre`
// its middle (the request's target), `end` where it ends. False for no way at all.
constexpr float kRunDragLeast=25.0f;   // m on the ground: a press let go nearer its start is a click
inline bool RunFromDrag(const float* a,const float* b,float least,float x,float z,RunSpec* out,float* centre,float* end) noexcept {
    const float dx=b[0]-a[0],dz=b[2]-a[2],dragged=std::hypot(dx,dz);
    if(dragged>=kRunDragLeast && std::isfinite(dragged)){x=dx/dragged;z=dz/dragged;}
    else {
        const float n=std::hypot(x,z);
        if(!(n>1e-4f) || !std::isfinite(n))return false;
        x/=n;z/=n;
    }
    least=least<kRunMin ? kRunMin : least>kRunMax ? kRunMax : least;
    const float length=dragged>=kRunDragLeast ? (dragged<least ? least : dragged>kRunMax ? kRunMax : dragged) : least;
    *out=RunSpec{x,z,length*0.5f};
    end[0]=a[0]+x*length;end[1]=b[1];end[2]=a[2]+z*length;
    for(int i=0;i<3;++i)centre[i]=(a[i]+end[i])*0.5f;
    return true;
}
// A line shorter than `least` (the host flies stock stores where the requester asked with its own pylons:
// support_dispatch.cpp DecideVariant) made `least` long from the same start on the same way: its new centre.
inline void RunLengthen(RunSpec& r,float* centre,float least) noexcept {
    const float half=(least>kRunMax ? kRunMax : least)*0.5f;
    if(!(r.half>0.0f) || r.half>=half)return;
    centre[0]+=r.x*(half-r.half);centre[2]+=r.z*(half-r.half);
    r.half=half;
}
// The gun run's strafe along a line (the user, 2026-11-26: 「扫射时间是不是不对」「只有机枪」). The nose (and the path,
// the guns and rockets along it) on the point `lead` m on along the line: that point walks at the jet's speed, so the
// whole line from -half to +half is under fire for 2 half / speed s, and the jet comes down as exp(-x / lead) (the slope
// to the point is its height over its lead). A fixed lead of 260 m from 160 m came down to the old 70 m floor in some
// 215 m (2.5 s) and fired no more. The lead is chosen so the height it comes in at lasts the whole line down to
// kStrafeFloor; the height it comes in at so the lead the guns reach (StrafeHeight) does.
constexpr float kStrafeFloor=45.0f;                      // m over the mark: the run ends with the jet about this low
constexpr float kStrafeLow=160.0f,kStrafeTop=600.0f;      // m over the mark: the run in's height bounds
constexpr float kStrafeLeadMost=1100.0f;                  // m: the rockets' reach (jet_combat.cpp kRocketOpen) inside
constexpr float kStrafeCross=65.0f;                       // m beside its line a jet strafes it from
constexpr float kStrafeAngle=0.35f;                       // rad off its line a jet strafes it at (20 deg)
constexpr float kStrafeSettleS=2.0f;                      // s its nose is on the point before the window opens
// `floorOver`: the lowest the run comes to over the mark (kStrafeFloor; a planned run's own: flight_plan.h DiveFloor).
inline float StrafeLead(float half,float over,float least,float most,float floorOver=kStrafeFloor) noexcept {
    const float ratio=over/(floorOver>1.0f ? floorOver : kStrafeFloor);
    float lead=ratio>1.05f ? 2.0f*half/std::log(ratio) : most;
    if(lead>most)lead=most;
    if(lead<least)lead=least;
    return lead;
}
inline float StrafeHeight(float half,float lead,float floorOver=kStrafeFloor) noexcept {
    const float f=floorOver>1.0f ? floorOver : kStrafeFloor;
    const float h=f*std::exp(2.0f*half/(lead>1.0f ? lead : 1.0f));
    const float low=kStrafeLow>f*1.25f ? kStrafeLow : f*1.25f,top=kStrafeTop>low ? kStrafeTop : low;
    return h<low ? low : h>top ? top : h;
}
// m short of the mark (a marked run's centre) a jet must stand, straight on its line, to fly its gun run in without a
// turn (the user, 2026-11-27: 「还是会进场先转圈」; support_entry.h AirRoute `runIn`). A marked strafe (jet_sortie.cpp
// MarkedRun, src/strike_path.h) puts its nose down once `room` = -half - settle - lead - along is used up: from an entry
// `t` m out (along = -t) that is t >= half + settle + lead, the lead at most kStrafeLeadMost, and one more settle for it
// to come onto its lane first. Every gun run has its line (support_dispatch.cpp Plan); one without (half 0) is not flown.
// `attack`: the jet's attack speed (m/s); 0 for a pass that needs no straight run in.
inline float StraightRunIn(bool gunRun,float half,float attack) noexcept {
    if(!gunRun || !(attack>0.0f) || !(half>0.0f))return 0.0f;
    return half+2.0f*attack*kStrafeSettleS+kStrafeLeadMost;
}
// The aim on the line (along + lead): from -half the window is open, past +half it is over.
inline bool StrafeOpen(float along,float lead,float half) noexcept { return along+lead>=-half; }
inline bool StrafeOver(float along,float lead,float half) noexcept { return along+lead>half; }
// m over the mark after `flown` m with the nose on the point `lead` on (from `over`).
inline float StrafeDescent(float over,float lead,float flown) noexcept { return over*std::exp(-flown/lead); }
// s the strafe lasts at `speed` m/s.
inline float StrafeSeconds(float half,float speed) noexcept { return speed>1.0f ? 2.0f*half/speed : 0.0f; }

// The marked gun run's closing strafe (src/strike_path.h StrafePoint; the user, 2026-12-10: 「他完全不像一个正常的飞机
// 支援」: a 260 m line under fire 1.1 s at 235 m/s). Its nose on the line's start through its settle (a straight dive at
// that point: the height falls as the distance to it, lead / (lead + settle)), then on the point walking the line while
// its lead closes evenly from `lead` to `closing` over 2 half + lead - closing m (pursuit: dh / h = -dx / lead(x), the
// height falling by (closing / lead) ^ (2 half / (lead - closing) + 1); at closing = lead, exp(-2 half / lead)).
// The share of its height at its settle's start it still has at the line's end:
inline float ClosingShare(float half,float settle,float lead,float closing) noexcept {
    const float l=lead>1.0f ? lead : 1.0f;
    const float c=closing<1.0f ? 1.0f : closing>l ? l : closing;
    float share=l/(l+(settle>0.0f ? settle : 0.0f));
    const float twice=2.0f*(half>0.0f ? half : 0.0f);
    share*=l-c<1e-3f*l ? std::exp(-twice/l) : std::pow(c/l,twice/(l-c)+1.0f);
    return share;
}
// m over the mark it comes in at so that run ends on `floorOver` (kStrafeLow..kStrafeTop, as StrafeHeight).
inline float ClosingHeight(float half,float settle,float lead,float closing,float floorOver=kStrafeFloor) noexcept {
    const float f=floorOver>1.0f ? floorOver : kStrafeFloor;
    const float share=ClosingShare(half,settle,lead,closing);
    const float h=share>1e-4f ? f/share : kStrafeTop;
    const float low=kStrafeLow>f*1.25f ? kStrafeLow : f*1.25f,top=kStrafeTop>low ? kStrafeTop : low;
    return h<low ? low : h>top ? top : h;
}
// The steepest dive (tan) a planned closing strafe opens in: its settle a straight dive at the line's start from level
// at that slope, as steep as the old held lead's settle began on a strike jet's 500 m line (11 deg). Steeper, a strike
// jet (1.4 rad/s) was still pitching down as its window opened and fired on the line's last half only (the strafe
// cases of tools/jet_obstacle_sim --selftest).
constexpr float kStrafeOpenSlope=0.19f;
// The nearest lead a run planned onto `floorOver` closes to from its opening `lead` with its window no steeper than
// kStrafeOpenSlope: from `least` (strike::CloseLead) out to `lead` (a long line: the lead held all of it).
inline float ClosingLeast(float half,float lead,float least,float floorOver=kStrafeFloor) noexcept {
    const float f=floorOver>1.0f ? floorOver : kStrafeFloor,most=kStrafeOpenSlope*lead/f;   // the opening's share of f
    if(least>lead)least=lead;
    if(ClosingShare(half,0.0f,lead,least)*most>=1.0f)return least;
    float lo=least,hi=lead;
    for(int i=0;i<40;++i){const float m=(lo+hi)*0.5f;if(ClosingShare(half,0.0f,lead,m)*most>=1.0f)hi=m;else lo=m;}
    return hi;
}
// The opening lead it flies from `over` m: its `preferred` (its guns' reach), longer only when even a lead held all the
// line (closing = lead) would come under `floorOver` from that height (a run low for its plan), up to `most`.
inline float ClosingLead(float half,float settle,float over,float preferred,float most,float floorOver=kStrafeFloor) noexcept {
    const float f=floorOver>1.0f ? floorOver : kStrafeFloor;
    if(most<preferred)most=preferred;
    if(over*ClosingShare(half,settle,preferred,preferred)>=f)return preferred;
    if(over*ClosingShare(half,settle,most,most)<f)return most;
    float lo=preferred,hi=most;
    for(int i=0;i<40;++i){const float m=(lo+hi)*0.5f;if(over*ClosingShare(half,settle,m,m)>=f)hi=m;else lo=m;}
    return hi;
}
// The lead it closes to from `over` m on `lead`: the nearest from `least` (strike::CloseLead: its longest window) to `lead`
// whose run still ends on or over `floorOver` (the share grows as the closing does: a higher run closes further).
inline float ClosingFor(float half,float settle,float lead,float over,float least,float floorOver=kStrafeFloor) noexcept {
    const float f=floorOver>1.0f ? floorOver : kStrafeFloor;
    if(least>lead)least=lead;
    if(over*ClosingShare(half,settle,lead,least)>=f)return least;
    if(over*ClosingShare(half,settle,lead,lead)<f)return lead;
    float lo=least,hi=lead;
    for(int i=0;i<40;++i){const float m=(lo+hi)*0.5f;if(over*ClosingShare(half,settle,lead,m)>=f)hi=m;else lo=m;}
    return hi;
}
// s the closing strafe's window lasts at `speed` m/s: from its lead reaching the line's start to the point at its end.
inline float ClosingSeconds(float half,float lead,float closing,float speed) noexcept {
    const float span=2.0f*half+lead-closing;
    return speed>1.0f ? (span>2.0f*half ? span : 2.0f*half)/speed : 0.0f;
}

// m along its line a jet `cross` m beside it (signed along the line's side) heading `angle` rad off it (signed: toward
// +side) needs, turning at `radius`, to be on it and along it: turned straight first (its sideways drift with it), then
// an S of two arcs (or two quarter circles and the rest straight across) onto it; straight on and one arc where it
// already closes on it at that angle. Heading away (a quarter circle or more off): it cannot, short of a lap (1e9).
// The gun run's capture (jet_sortie.cpp): onto its line by turns it can make, small misses mended, never a lap.
inline float CaptureDistance(float cross,float angle,float radius) noexcept {
    const float a=std::fabs(angle);
    if(a>=kPi*0.5f)return 1e9f;
    const float r=radius>1.0f ? radius : 1.0f;
    const float arc=r*(1.0f-std::cos(a));   // the sideways an arc of `a` covers
    const float left=std::fabs(cross+(angle>0.0f ? arc : -arc));
    const float first=r*std::sin(a);
    float turned;   // turned straight, then the S across what is left
    if(left>=2.0f*r)turned=first+2.0f*r;
    else {
        const float c=1.0f-left/(2.0f*r);
        turned=first+2.0f*r*std::sin(std::acos(c<-1.0f ? -1.0f : c>1.0f ? 1.0f : c));
    }
    if(a>1e-3f && cross*angle<0.0f && std::fabs(cross)>=arc) {   // closing: straight on, then one arc onto it
        const float closing=(std::fabs(cross)-arc)/std::tan(a)+r*std::sin(a);
        return closing<turned ? closing : turned;   // a shallow closing angle: steeper by an S instead
    }
    return turned;
}

// Helicopters
constexpr float kHeliStrafeAlt=35.0f,kHeliStrafeLead=200.0f,kHeliPassBeyond=450.0f;
constexpr float kCircleRadius=110.0f,kCircleAlt=40.0f,kCircleSpeed=16.0f,kCircleGain=0.5f,kCircleNear=40.0f;
constexpr unsigned long long kCircleMs=120000;   // a circle not flown this long after the call: away all the same

inline float Dot2(const float* a,const float* b) noexcept { return a[0]*b[0]+a[2]*b[2]; }

struct Line { float at[3]; float dir[3]; float side[3]; };

// The pass of an aircraft at `from` flying `heading`, at the mark `mark`: level along the heading through the mark moved
// across to where the aircraft is beside it (at most kMaxOffset).
inline Line LineThrough(const float* mark,const float* from,const float* heading) noexcept {
    Line l{};
    float d[2]={heading[0],heading[2]};
    float n=std::sqrt(d[0]*d[0]+d[1]*d[1]);
    if(n<1e-4f){d[0]=mark[0]-from[0];d[1]=mark[2]-from[2];n=std::sqrt(d[0]*d[0]+d[1]*d[1]);}
    if(n<1e-4f){d[0]=0.0f;d[1]=1.0f;n=1.0f;}
    l.dir[0]=d[0]/n;l.dir[1]=0.0f;l.dir[2]=d[1]/n;
    l.side[0]=l.dir[2];l.side[1]=0.0f;l.side[2]=-l.dir[0];
    const float off[3]={from[0]-mark[0],0.0f,from[2]-mark[2]};
    float across=Dot2(off,l.side);
    if(across>kMaxOffset)across=kMaxOffset;
    if(across<-kMaxOffset)across=-kMaxOffset;
    for(int i=0;i<3;++i)l.at[i]=mark[i]+l.side[i]*across;
    return l;
}
// m along the line from its point (negative: short of it).
inline float Along(const Line& l,const float* p) noexcept {
    const float d[3]={p[0]-l.at[0],0.0f,p[2]-l.at[2]};
    return Dot2(d,l.dir);
}
// The point on the line `lead` m on from where `p` is along it (the line's height).
inline void Ahead(const Line& l,const float* p,float lead,float* out) noexcept {
    const float a=Along(l,p)+lead;
    for(int i=0;i<3;++i)out[i]=l.at[i]+l.dir[i]*a;
}

// The gap between bombs that spreads `bombs` over a gun run's line `half` m either side of its centre at `speed` m/s (ms).
inline unsigned long long LineBombGapMs(int bombs,float speed,float half) noexcept {
    if(bombs<2 || !(speed>1.0f))return 250;
    const float s=2.0f*half/speed/static_cast<float>(bombs-1);
    return static_cast<unsigned long long>(s*1000.0f);
}

// A circle round `centre` counted as it is flown: the angle swept since the first point (either way round).
// `ms` (LapStep's, 0: none) when it first came onto it, or last swept another kLapProgress of it (`mark`: the sweep then).
struct Lap { bool set=false; float last=0.0f,swept=0.0f,mark=0.0f; unsigned long long progressAt=0; };
constexpr float kLapProgress=kPi/8.0f;   // rad: a lap's sixteenth
inline void LapStep(Lap& l,const float* centre,const float* pos,unsigned long long ms=0) noexcept {
    const float a=std::atan2(pos[2]-centre[2],pos[0]-centre[0]);
    if(!l.set){l.set=true;l.last=a;l.progressAt=ms;return;}
    float d=a-l.last;
    while(d>kPi)d-=2.0f*kPi;
    while(d<-kPi)d+=2.0f*kPi;
    l.swept+=d;l.last=a;
    if(std::fabs(l.swept-l.mark)>=kLapProgress){l.mark=l.swept;l.progressAt=ms;}
}
inline bool LapDone(const Lap& l) noexcept { return std::fabs(l.swept)>=2.0f*kPi; }
// A lap given up (a pass begun at `begun`): not on it kSearchMs*3 after, or on it but no kLapProgress more of it swept in
// kSearchMs (held off it, or circling something else): whatever its circle's size and speed.
inline bool LapStalled(const Lap& l,unsigned long long begun,unsigned long long ms) noexcept {
    return l.set ? ms-l.progressAt>kSearchMs : ms-begun>3*kSearchMs;
}

// The circle's velocity at `pos` (level, m/s): `speed` round `centre` (anticlockwise seen from above with `turn` 1,
// clockwise -1) and back onto `radius` at kCircleGain per metre off it.
inline void CircleVelocity(const float* centre,const float* pos,float radius,float speed,int turn,float* out) noexcept {
    float r[2]={pos[0]-centre[0],pos[2]-centre[2]};
    float d=std::sqrt(r[0]*r[0]+r[1]*r[1]);
    if(d<1e-3f){r[0]=1.0f;r[1]=0.0f;d=1.0f;}
    r[0]/=d;r[1]/=d;
    const float t[2]={-r[1]*static_cast<float>(turn),r[0]*static_cast<float>(turn)};
    float in=(radius-d)*kCircleGain;
    if(in>speed)in=speed;
    if(in<-speed)in=-speed;
    out[0]=t[0]*speed+r[0]*in;out[1]=0.0f;out[2]=t[1]*speed+r[1]*in;
}
}  // namespace sortie
}  // namespace crew
