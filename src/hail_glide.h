// The hail's approach of a wing (playerjet_board.inc Approach / SteerAt): where the ferry leg flies and how steep
// any leg may descend. Pure, so tools/hail_glide_check.cpp flies it offline against the logged crashes.
//
// 2026-10-09, the user: "呼叫npc降落，直接撞地上爆炸了". Both hails in the log crashed before the final:
//  - 10:34 fighter: climbed to 680 m, reached the final's entry heading the wrong way (east, the strip faces west) at
//    250 m, and the reversal it then flew with the aim on the entry point went in at 110 m/s sink, banked;
//  - 11:24 fighter: hailed in an inverted dive at 590 m over the touchdown point, the entry 1.5 km behind it: the
//    reversal toward a goal 480 m lower hit the ground at 50 m/s sink.
// Causes: (1) the ferry aimed straight at the entry (its lead shrank to nothing as it closed), so it arrived there
// misaligned with no room to turn and turned at the final's height; (2) the aim had no descent limit and no ground
// margin but a 30 m floor clamp of the aim's vertical (kCatchFloor), far too late for 50-110 m/s of sink.
// The ferry joins a downwind leg and turns onto the runway heading before the final's entry. Every leg
// descends at most kFerryDescent / kFinalDescent, keeps kFloor over the ground under it while ferrying (sinking no
// faster than its clearance allows within kReact s), and a sink that would breach that floor within kReact s flies
// wings level up first (the turn waits).
#pragma once
#include "pjet_handling.h"
#include <cmath>
#include <initializer_list>

namespace crew::hail {
constexpr float kFerryDescent=0.14f;    // the steepest slope the ferry descends (~8 deg)
constexpr float kFinalDescent=0.12f;    // the steepest on the final (its glide is 0.07)
constexpr float kFinalSink=0.08f;       // on the final the descent may always be this slope (the glide, landing)
constexpr float kFloor=60.0f;           // m over the ground under it while ferrying
constexpr float kReact=5.0f;            // s: the time to the floor its sink must leave
constexpr float kRecoverClimb=0.20f;    // the slope a recovery asks, wings level
constexpr float kLevelTurn=0.5f;        // cosine: a goal further off the track than this (60 deg) is turned to level

inline float FlatLen(float x,float z) noexcept { return std::sqrt(x*x+z*z); }

// A downwind leg runs parallel to the final, followed by a half circle and a straight
// intercept of the glide. The strip search chooses the side with more clearance.
struct Box { float lo[2],hi[2]; };
struct Pattern {
    float radius=0.0f;     // turn radius flown between the two parallel legs
    float straight=0.0f;   // from the exit tangent to the final's entry
    float side=1.0f;       // which side of the inbound track the downwind leg occupies
    bool ok=false;
};
constexpr float kFinalLength=1500.0f;
inline float BoxRoom(const Box& b,float x,float z) noexcept {
    return std::fmin(std::fmin(x-b.lo[0],b.hi[0]-x),std::fmin(z-b.lo[1],b.hi[1]-z));
}
inline bool InBox(const Box& b,float x,float z,float margin) noexcept { return BoxRoom(b,x,z)>=margin; }
inline Pattern PlanPattern(const float* touch,const float* d,float radius,const Box& box) noexcept {
    Pattern best;
    // Reserve steering authority for cross-track errors while following the arc. Allow one
    // further turn radius for a wing acquiring the downwind leg with a bank or excess speed.
    const float r=1.15f*radius;
    const float straight=std::fmax(800.0f,1.2f*r);
    const float endX=touch[0]-d[0]*(kFinalLength+straight);
    const float endZ=touch[2]-d[2]*(kFinalLength+straight);
    if(!InBox(box,touch[0],touch[2],0.0f))return best;
    float bestRoom=-1.0f;
    for(const float side:{1.0f,-1.0f}) {
        const float dx=side*d[2]*r,dz=-side*d[0]*r;
        const float circle=BoxRoom(box,endX+dx,endZ+dz)-r;
        const float downwind=BoxRoom(box,touch[0]+2.0f*dx,touch[2]+2.0f*dz);
        const float clear=std::fmin(circle,downwind);
        if(clear>=1.05f*radius && clear>bestRoom) {
            best={r,straight,side,true};
            bestRoom=clear;
        }
    }
    return best;
}
inline void FerryGoal(const float* pos,const float* track,const float* entry,const float* d,const Pattern& pattern,
                      bool& inbound,float* goal) noexcept {
    const float r=pattern.radius,arm=pattern.straight;
    const float sx=pattern.side*d[2],sz=-pattern.side*d[0];
    const float x=pos[0]-entry[0],z=pos[2]-entry[2];
    const float along=x*d[0]+z*d[2],across=x*sx+z*sz;
    const float align=track[0]*d[0]+track[2]*d[2];
    const float lead=std::fmax(450.0f,0.75f*r);
    if(inbound && along>0.0f)inbound=false;
    if(along< -0.4f*r && align>0.6f && std::fabs(across)<r)inbound=true;
    float aimAlong=along+lead,aimAcross=0.0f;
    if(!inbound && along>=-arm) {
        aimAlong=along-lead;
        aimAcross=2.0f*r;
    } else if(!inbound) {
        // Follow a point ahead on the semicircle. Beyond its exit tangent, extend the
        // lookahead along the inbound line so the last part of the turn rolls out smoothly.
        constexpr float pi=3.14159265f;
        const float theta=std::atan2(-(along+arm),across-r)+0.75f;
        if(theta<pi) {
            aimAlong=-arm-r*std::sin(theta);
            aimAcross=r*(1.0f+std::cos(theta));
        } else {
            aimAlong=-arm+r*(theta-pi);
        }
    }
    goal[0]=entry[0]+aimAlong*d[0]+aimAcross*sx;
    goal[1]=entry[1];
    goal[2]=entry[2]+aimAlong*d[2]+aimAcross*sz;
}
// Whether a wing at `pos` by the final's entry (its glide point) is well inside the missed approach's bands (`high`
// over, `low` under the slope, `side` off its line, `d` the strip's heading, `glide` the slope): the final may begin.
// Outside them the final was a missed approach the next frame, three in three frames, and the hail was handed back.
// The bands are the slope's where it is (as the missed approach measures them), not the entry's height: 330 m past the
// entry 32 m over the entry's height is 55 m over the slope, and a fighter let onto the final there (it had gone past
// the entry too high and was turning back) touched down 155 m past the touchdown point (tools/hail_glide_check.cpp).
inline bool FinalReady(const float* pos,const float* entry,const float* d,float glide,float high,float low,float side) noexcept {
    const float off=std::fabs((pos[0]-entry[0])*d[2]-(pos[2]-entry[2])*d[0]);
    const float slope=entry[1]-((pos[0]-entry[0])*d[0]+(pos[2]-entry[2])*d[2])*glide;
    return pos[1]<=slope+0.5f*high && pos[1]>=slope-0.5f*low && off<=0.5f*side;
}
// The ferry's speed: its corner (`corner`, m/s, where its wing first gives its whole g), within `slowest` (the final's)
// and `fastest`. Its level turns are tightest there: under the corner its lift falls with the speed squared (and the
// 1 g it holds up takes more of it), over it the g stays and the radius grows with the speed squared. Flown at its
// rotate + 40 m/s whatever its wing, a B-52 (corner 96 m/s) turned on 1280 m instead of ~760 m, and no map of the game
// held its approach (2026-11-30, tools/hail_glide_check.cpp map units).
inline float FerrySpeed(float slowest,float fastest,float corner) noexcept {
    return std::fmin(std::fmax(corner,slowest),fastest);
}
// The radius (m) of a level turn at `speed` m/s with `lateral` m/s^2 of sideways lift (LevelTurnLateral).
inline float TurnRadius(float speed,float lateral) noexcept { return lateral>0.1f ? speed*speed/lateral : 5000.0f; }

// Limits the aim `to` (any length, toward the goal) for a wing at velocity `vel`, `clear` m over the ground under it
// (`known`: false when there is no ground under it). `final`: on the glide (no floor, the touchdown allowed).
// True when it is recovering (wings level, climbing).
inline bool LimitAim(float* to,const float* vel,float clear,bool known,bool final) noexcept {
    const float speed=std::sqrt(vel[0]*vel[0]+vel[1]*vel[1]+vel[2]*vel[2]);
    const float sink=-vel[1];
    float h=FlatLen(to[0],to[2]);
    float hx,hz;
    if(h>1e-3f){hx=to[0]/h;hz=to[2]/h;}
    else {
        const float t=FlatLen(vel[0],vel[2]);
        hx=t>1e-3f ? vel[0]/t : 0.0f;hz=t>1e-3f ? vel[2]/t : 1.0f;h=1.0f;
    }
    float slope=to[1]/h;
    const float floor=final ? 0.0f : kFloor;
    if(known && !final) {
        const float margin=clear-floor;
        if(margin<0.0f || (sink>0.0f && margin<sink*kReact)) {
            // Out of height for its sink: level the wings along its own track and climb; the turn comes after.
            const float t=FlatLen(vel[0],vel[2]);
            if(t>1e-3f){hx=vel[0]/t;hz=vel[2]/t;}
            to[0]=hx;to[1]=kRecoverClimb;to[2]=hz;
            return true;
        }
    }
    // A turn of more than kLevelTurn off its track (a reversal onto the final's line) is flown level: the aim's law banks
    // hard for it, and a banked descent is what sank both logged hails.
    if(!final) {
        const float t=FlatLen(vel[0],vel[2]);
        if(t>1e-3f && (vel[0]*hx+vel[2]*hz)/t<kLevelTurn && slope<0.0f)slope=0.0f;
    }
    float most=final ? kFinalDescent : kFerryDescent;
    if(known && speed>1.0f) {
        const float allowed=(clear-floor)/kReact/speed;   // the slope that reaches the floor in kReact s
        most=std::fmin(most,std::fmax(final ? kFinalSink : 0.0f,allowed));
    }
    if(slope< -most)slope=-most;
    to[0]=hx;to[1]=slope;to[2]=hz;
    return false;
}
// Limits how far off its track (in the horizontal) the aim may point, so the turn the aim's law asks (AimSteer:
// steer x AimShare(off) x off x AimSpeed(speed, `corner`) of sideways lift) is one the wing holds level: `lateralMost`
// m/s^2, what its lift gives over its weight (SteerAt: kTurnLift of its most). Aimed at a goal behind, a 2 g gunship otherwise banks
// past 80 deg and dives (the sweep in tools/hail_glide_check.cpp). Keeps the aim's slope.
inline void LimitTurn(float* to,const float* vel,float lateralMost,float steer,float corner) noexcept {
    const float t=FlatLen(vel[0],vel[2]),h=FlatLen(to[0],to[2]);
    if(t<1e-3f || h<1e-3f)return;
    const float tx=vel[0]/t,tz=vel[2]/t,gx=to[0]/h,gz=to[2]/h;
    const float off=std::atan2(tx*gz-tz*gx,tx*gx+tz*gz);   // signed horizontal angle from the track to the goal
    // The aim's demand grows with the speed only to handling::kAimSpeedCap x its corner (2026-11-30): planned at the
    // full speed, a B-52 over 115 m/s was let ask 8% less than its wing holds, its turns that much wider than planned.
    const float speed=handling::AimSpeed(std::sqrt(vel[0]*vel[0]+vel[1]*vel[1]+vel[2]*vel[2]),corner);
    const auto holds=[&](float m){return steer*handling::AimShare(m)*m*speed<=lateralMost;};
    // The demand never falls with the angle, so the bisection's `lo` lies within its last step (under 1e-6) of the
    // largest angle held: a goal kSpare inside that angle is under `lo` without it.
    constexpr float kSpare=1e-5f;
    const float wide=std::fabs(off);
    const bool rising=steer>0.0f && speed>0.0f;
    if(rising && wide<3.0f && holds(wide+kSpare))return;
    // The largest angle held is about `most` (AimShare's three pieces inverted): the halvings outside a bracket round it,
    // its ends checked, are known without working out the demand. The angles halved, and so `lo`, stay the same.
    float held=0.0f,past=3.2f;
    if(rising) {
        const float turn=lateralMost/(steer*speed),fine=handling::kAimFine,least=handling::kAimFineLeast;
        const float most=turn<least*least*fine ? turn/least : turn<fine ? std::sqrt(turn*fine) : turn;
        const float under=most*(1.0f-1e-6f),over=most*(1.0f+1e-6f);
        if(under>0.0f && holds(under))held=under;
        if(over<past && !holds(over))past=over;
    }
    float lo=0.0f,hi=3.14159265f;
    for(int i=0;i<24;++i){const float m=0.5f*(lo+hi);(m<=held || (m<past && holds(m)) ? lo : hi)=m;}
    if(wide<=lo)return;
    const float a=off>0.0f ? lo : -lo,c=std::cos(a),sn=std::sin(a);
    const float rx=tx*c-tz*sn,rz=tx*sn+tz*c;   // the track turned by a toward the goal's side
    to[0]=rx*h;to[2]=rz*h;
}
// The sideways lift a wing may be asked for in a level turn: kTurnLift of its `most` (m/s^2) over 1 g.
constexpr float kTurnLift=0.8f;
inline float LevelTurnLateral(float most) noexcept {
    const float lift=kTurnLift*most,g=handling::kG;
    return lift>g ? std::sqrt(lift*lift-g*g) : 0.0f;
}
}  // namespace crew::hail
