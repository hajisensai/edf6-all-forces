// The mouse-aim flight of a stock helicopter (src/heliaim.h), checked without the game: the plugin's own law as heli.cpp
// AimFly runs it (aim::Move, the Instructor's heading and climb, heli_wt.h's War Thunder model: its disk tilt, Accel and
// NativeStick; CollectiveThrottle / PlayerYawInput, the disk's tilt PlayerAttitudeHook hands the attitude function) flown
// against a stand-in of the stock heli's flight law as docs/re/aircraft-re.md and docs/re/heli-input-re.md §2a give it:
//  - heading angle a, nose (sin a, 0, cos a), heading rows: row 2 the nose, row 0 its right (-cos a, 0, sin a) (the
//    stock's -LX moves it right for LX > 0, docs/re/player-jet-re.md §2);
//  - horizontal: a frame v = d v + b (k (lateral row0 + forward row2) - d v), the stock d and b (the 506's 0.999 /
//    0.0003; the War Thunder table also a Heron-like 0.99 / 0.003, and a craft its stores weigh 1.3: b / 1.3, as
//    HeliPhysicsHook weighs it), k as PlayerAssist makes it for the mouse (heliwt::Authority / b, its prototype's Vne); the "before" law
//    PlayerAssist's old hover params (PlayerHeliStopSec 1 at the 506's stock 18.5 m/s); nothing horizontal on the ground;
//    the pilot's velocity the game's estimate (heli.cpp PlayerHeli: positions differenced, eased 0.3 a frame);
//  - attitude: pitch = lerp(pitch, maxTilt x forward input, tilt smoothing) (0x654E69; the input the hook hands it), the
//    tilt smoothing PlayerMouseTune's kPlayerTiltSmooth (the stock 0.005 for the "before" law);
//  - yaw: +0x1604 eases toward maxAngle*input, then the angular spring asks for angle*spring*60 rad/s.
//    The body blends its angular velocity separately (native audit: tests/heli_yaw_native_audit.py).
//    Positive input grows a; the "max yaw < 0" scenario verifies the native parameter's sign;
//  - vertical (aircraft-re.md "垂直", M): the rotor eases to the throttle at its up rate of the gap a frame (down rate
//    going down; 0x656744 / 0x656770): the stock 0.001 / 0.0007, the player's aim::kPlayerRotorRate (PlayerMouseTune),
//    never under the idle 0.13; a frame vy = lerp(1, 0.95, t) vy + rotor L - g / 60, t = (rotor - idle) / (hover - idle)
//    within 0..1, L such that the hover rotor 0.288 holds it; the ground at y 0 (contact: stopped, no horizontal input).
// Each sign scenario starts at a hover 50 m up, the nose along +Z, and prints where it went in its starting frame
// (forward, right, up), its compass turn (+ right) and speed, and whether that is the sign the keys and the mouse mean.
// Then the step responses (the user, 2026-10-09: 「这个直升机的飞控依旧怪怪的，参考战雷做吧」): the collective's climb and
// hold beside the law it replaces ("before": aim::Fly + StockThrottle on the stock rotor, whose porpoising is the root
// cause measured), the nose following the mouse, the coordinated bank; and the War Thunder table for each prototype the
// stock helis fly as (heli_aero.h; the user, 2026-11-30: 「抄一下战雷的速度之类的，还有阻力什么的。直升机也是」, then
// 「根据机体具体的速度和重量来」): the top speed the model works out against the prototype's published one (and its Vne),
// 0 to 100 / 200 km/h and to 90 % of the top, the coast let go, S's brake, the hover mode's stop, a hard turn's, a climb's
// and a dive's speed, the sidestep against its published sideward limit, stores; then the four side by side.
// Exit code 1 when one fails.
// Built on request (offline_checks): cmake --build build --target heli_aim_check && build\heli_aim_check.exe
#include "../src/heliaim.h"
#include "../src/heli_wt.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
using namespace crew;
// heli.cpp's gains (kBrakeGain, the NPC's kClimbGain / kHoverLearn / kRotorGain for the "before" law), AimFly's constants
// and PlayerMouseTune's tilt smoothing.
constexpr float kBrakeGain=0.12f,kPlayerClimb=6.0f,kPi=3.14159265f,kTiltSmooth=0.05f,kStockTilt=0.005f,kMaxTilt=0.611f;
constexpr aim::RotorGains kGains{0.08f,0.03f,4.0f};
// The stand-in stock heli (see the top).
// Brute's slow native angular response; kYawMost is the requested player turn rate.
constexpr float kDamp=0.999f,kTop=18.5f,kStopFrames=60.0f,kYawMost=50.0f*3.14159265f/180.0f,kYawBlend=0.005f,kSpring=0.15f,kAngularBlend=0.025f,kDt=1.0f/60.0f;
// The screen: the camera rides behind the nose (docs/re/camera-re.md 3b: the seat's anchors on the heli), so the aim's
// mark stays on the screen while it is at most kScreenYaw off the nose (MoveOnScreen in the game).
constexpr float kScreenYaw=0.55f;
constexpr float kHover=0.288f,kIdle=0.13f,kFall=9.8f/60.0f,kLift=kFall/kHover,kHoverDamp=0.95f;

// The hover mode's brake (PlayerHeliStopSec's default).
constexpr float kStopSec=1.0f;
using heliaero::Rotorcraft;
// A stock craft: its horizontal law's own d and b, k as PlayerAssist writes it for the mouse, the prototype it flies as
// (heli.cpp AirframeOf). The 409's and 410's d / b are not measured: the 506's stand in (the model, not the law, sets
// the speeds; the law only has to fly them, NativeStick's |stick| <= 1).
struct Craft { const char* name; float d,b; const Rotorcraft* r; };
constexpr Craft k506{"506 Eros (d .999, b .0003)",0.999f,0.0003f,&heliaero::kLittleBird},
                kHeron{"Heron 602 (d .99, b .003)",0.99f,0.003f,&heliaero::kHind},
                k409{"409 Nereid (506's d / b)",0.999f,0.0003f,&heliaero::kApache},
                k410{"410 Brute (506's d / b)",0.999f,0.0003f,&heliaero::kChinook};
struct Heli {
    float pos[3],vel[3],a,yawRate,rotor,maxYaw;
    float yawOffset=0.0f,pitch=0.0f,roll=0.0f;
    float up=aim::kPlayerRotorRate,down=aim::kPlayerRotorRate,tilt=kTiltSmooth;   // PlayerMouseTune's (Before: the stock's)
    float d=k506.d,b=k506.b,k=heliwt::Authority(k506.d,k506.b,*k506.r)/k506.b;  // the horizontal law (Before: its own)
    float mass=1.0f;   // its stores' weight: the blend / mass for the step (HeliPhysicsHook), the model's heavy
    const Rotorcraft* r=k506.r;
};
Heli Of(const Craft& c,Heli h) noexcept {
    h.d=c.d;h.b=c.b;h.r=c.r;h.k=heliwt::Authority(c.d,c.b,*c.r)/c.b;
    return h;
}
float Wrap(float a) noexcept {
    while(a>kPi)a-=2.0f*kPi;
    while(a<-kPi)a+=2.0f*kPi;
    return a;
}
// The input block, and what the attitude function is handed (heli.cpp PlayerAttitudeHook: pitch and roll).
struct Inputs { float lateral,forward,throttle,yaw,pitchIn,rollIn; };

void Step(Heli& h,const Inputs& in) noexcept {
    const bool ground=h.pos[1]<=0.0f;
    const float blend=h.b/h.mass,k=h.k,d=h.d;
    const float fwd[3]={std::sin(h.a),0.0f,std::cos(h.a)},right[3]={-std::cos(h.a),0.0f,std::sin(h.a)};
    if(!ground)for(int i=0;i<3;i+=2) {
        const float want=k*(in.lateral*right[i]+in.forward*fwd[i]);
        h.vel[i]=d*h.vel[i]+blend*(want-d*h.vel[i]);
    } else h.vel[0]=h.vel[2]=0.0f;
    // The attitude (0x654E69 / 0x654E84): + pitch nose down at + input, roll -maxTilt x the lateral; contact levels it.
    if(ground)h.pitch=h.roll=0.0f;
    else{h.pitch+=(kMaxTilt*in.pitchIn-h.pitch)*h.tilt;h.roll+=(-kMaxTilt*in.rollIn-h.roll)*h.tilt;}
    h.yawOffset+=(h.maxYaw*in.yaw-h.yawOffset)*kYawBlend;
    h.yawRate+=(h.yawOffset*kSpring*60.0f-h.yawRate)*kAngularBlend;
    if(!ground)h.a+=h.yawRate*kDt;
    h.rotor+=(in.throttle>h.rotor ? h.up : h.down)*(in.throttle-h.rotor);
    if(h.rotor<kIdle)h.rotor=kIdle;
    const float t=std::fmin(std::fmax((h.rotor-kIdle)/(kHover-kIdle),0.0f),1.0f);
    h.vel[1]=(1.0f+(kHoverDamp-1.0f)*t)*h.vel[1]+h.rotor*kLift-kFall;
    for(int i=0;i<3;++i)h.pos[i]+=h.vel[i]*kDt;
    if(h.pos[1]<0.0f){h.pos[1]=0.0f;if(h.vel[1]<0.0f)h.vel[1]=0.0f;}
}

// The player: what is held from `from` s to `to` s (keys: W / S `fore`, A / D `side`, Space / the brake key `vert`), and
// the mouse moved `mx`, `my` a frame for `frames` frames from `mouseAt` s.
struct Hand { float fore,side,vert; float from,to; float mx,my; float mouseAt; int frames; };

constexpr float kLiftOffSec=1.5f;   // heli.cpp kLiftOffMs
struct Pilot {
    float aim[3]; aim::Hold hold; float hover,yawPrev,yawRate,vel[3],groundAt;
    float prev[3]; bool havePrev; heliwt::Tilt tilt; bool hoverMode=true;   // the H toggle (the sign rows: hover mode)
};

void MoveAim(Pilot& p,const Heli& h,const Hand& hand,int frame) noexcept {
    const int mouseFrame=static_cast<int>(std::lround(hand.mouseAt/kDt));
    if(frame<mouseFrame || frame>=mouseFrame+hand.frames)return;
    // The stand-in's MoveOnScreen: a turn that takes the aim past the screen's edge is not taken, the elevation is.
    float a[3];std::memcpy(a,p.aim,12);
    aim::Move(a,hand.mx,0.0f,aim::kPerUnit);
    const float off=std::fabs(Wrap(std::atan2(a[0],a[2])-h.a)),was=std::fabs(Wrap(std::atan2(p.aim[0],p.aim[2])-h.a));
    if(off<=kScreenYaw || off<was)std::memcpy(p.aim,a,12);
    aim::Move(p.aim,0.0f,hand.my,aim::kPerUnit);
}

// heli.cpp PlayerHeli's velocity: the positions differenced, eased 0.3 a frame.
void Measure(Pilot& p,const Heli& h) noexcept {
    if(p.havePrev)for(int i=0;i<3;++i)p.vel[i]+=((h.pos[i]-p.prev[i])/kDt-p.vel[i])*0.3f;
    else std::memcpy(p.vel,h.vel,12);
    std::memcpy(p.prev,h.pos,12);p.havePrev=true;
}

float YawIn(Pilot& p,const Heli& h,const aim::Want& w) noexcept {
    p.yawRate+=((h.a-p.yawPrev)/kDt-p.yawRate)*0.3f;p.yawPrev=h.a;
    return aim::PlayerYawInput(Wrap(std::atan2(w.face[0],w.face[2])-h.a),p.yawRate,kYawMost,h.maxYaw,h.yawOffset,kYawBlend,kSpring);
}

// AimFly's frame on the stand-in (heli.cpp AimFly, the same calls in the same order).
Inputs Fly(Pilot& p,const Heli& h,const Hand& hand,float t,int frame) noexcept {
    const bool held=t>=hand.from && t<hand.to;
    const float vert=held ? std::fmax(-1.0f,std::fmin(1.0f,hand.vert)) : 0.0f,side=held ? hand.side : 0.0f,fore=held ? hand.fore : 0.0f;
    Measure(p,h);
    MoveAim(p,h,hand,frame);
    const float fwd[3]={std::sin(h.a),0.0f,std::cos(h.a)},right[3]={-std::cos(h.a),0.0f,std::sin(h.a)};
    const bool grounded=h.pos[1]<=0.0f;
    if(grounded)p.groundAt=t;
    const bool lifting=t-p.groundAt<kLiftOffSec,level=grounded || lifting;
    float pitch=0.0f;
    const aim::Want w=aim::Instructor(p.hold,p.aim,fwd,h.pos,p.vel,vert,side,heliwt::TopOf(*h.r,h.mass),kPlayerClimb,kMaxTilt,
                                      grounded,lifting,h.pos[1],fore,&pitch,p.hoverMode);
    Inputs in{};
    in.yaw=YawIn(p,h,w);
    const float off=Wrap(std::atan2(w.face[0],w.face[2])-h.a),turn=std::fmax(-kYawMost,std::fmin(kYawMost,off*aim::kTurnGain));
    const heliwt::Ask ask{fore,side,turn,p.hoverMode ? kStopSec : 0.0f,level};
    const heliwt::Tilt want=heliwt::Wanted(*h.r,ask,p.vel,fwd,right);
    if(level)p.tilt=heliwt::Tilt{0.0f,0.0f};
    else heliwt::Ease(p.tilt,want,h.tilt,kDt);
    in.pitchIn=std::fmax(-1.0f,std::fmin(1.0f,want.fore/kMaxTilt));
    in.rollIn=std::fmax(-1.0f,std::fmin(1.0f,want.right/kMaxTilt));
    if(!level) {
        float acc[3];
        heliwt::Accel(*h.r,h.mass,p.tilt,p.vel,fwd,right,acc);
        heliwt::NativeStick(p.vel,acc,h.d,h.b/h.mass,h.k,fwd,right,&in.forward,&in.lateral);
    }
    const float along=p.vel[0]*fwd[0]+p.vel[2]*fwd[2];
    p.hold.speed=level ? 0.0f : fore!=0.0f ? heliwt::Heading(*h.r,h.mass,want) : ask.stopSec>0.0f ? 0.0f : along;
    if(!grounded) {
        const bool learn=p.hold.holding && std::fabs(p.hold.y-h.pos[1])<6.0f;
        const aim::Rotor r{kLift,kHoverDamp,kIdle,h.up,h.down};
        in.throttle=p.hoverMode ? aim::CollectiveThrottle(w.climb,h.vel[1],h.rotor,&p.hover,learn,kDt,r) :
                                  aim::ManualCollectiveThrottle(vert,p.hover,h.rotor,r);
    } else in.throttle=vert>0.0f ? 1.0f : 0.0f;
    return in;
}

// The law the instructor replaces (2026-10-06 .. 10-08): aim::Fly (the aim's elevation a climb, W / S a speed setpoint),
// the nose the aim's pitch, the NPC's StockThrottle on the stock rotor.
Inputs Before(Pilot& p,const Heli& h,const Hand& hand,float t,int frame) noexcept {
    const bool held=t>=hand.from && t<hand.to;
    const aim::Keys keys{held ? hand.fore : 0.0f,held ? hand.side : 0.0f,held ? hand.vert : 0.0f};
    MoveAim(p,h,hand,frame);
    const float fwd[3]={std::sin(h.a),0.0f,std::cos(h.a)},right[3]={-std::cos(h.a),0.0f,std::sin(h.a)};
    const bool grounded=h.pos[1]<=0.0f;
    if(grounded)p.groundAt=t;
    const bool lifting=t-p.groundAt<kLiftOffSec;
    const aim::Want w=aim::Fly(p.hold,p.aim,fwd,h.pos,h.vel,keys,kTop,kPlayerClimb,grounded,lifting,h.pos[1],kDt);
    Inputs in{};
    aim::StockStick(w.vel,h.vel,kTop,kBrakeGain,fwd,right,&in.forward,&in.lateral);
    if(lifting)in.forward=in.lateral=0.0f;
    in.yaw=YawIn(p,h,w);
    in.pitchIn=-std::asin(p.aim[1])/kMaxTilt;in.rollIn=in.lateral;
    const bool learn=p.hold.holding && std::fabs(p.hold.y-h.pos[1])<6.0f;
    in.throttle=aim::StockThrottle(w.climb,h.vel[1],h.rotor,&p.hover,learn,kDt,kGains);
    return in;
}
using Law=Inputs(*)(Pilot&,const Heli&,const Hand&,float,int);

Heli Hovering(float y,float maxYaw,bool stock) noexcept {
    Heli h{{0.0f,y,0.0f},{0.0f,0.0f,0.0f},0.0f,0.0f,kHover,maxYaw};
    if(stock) {
        h.up=0.001f;h.down=0.0007f;h.tilt=kStockTilt;
        h.b=1.0f-(1.0f-1.0f/kStopFrames)/kDamp;h.d=kDamp;h.k=kTop/(kStopFrames*h.b);   // the old PlayerAssist's hover params
    }
    return h;
}
Pilot Fresh(float hover) noexcept {
    Pilot p{};
    p.aim[2]=1.0f;p.hover=hover;p.groundAt=-10.0f;
    return p;
}

struct Expect { float fwd,right,up,turn; };   // the sign each must have: +1, -1, 0 (about still: |x| under the slack), 2 (any)
struct Scenario { const char* name; const char* means; Hand hand; float seconds; Expect expect; float maxYaw; };

bool Matches(float x,float want,float slack) noexcept {
    if(want==2.0f)return true;
    if(want==0.0f)return std::fabs(x)<slack;
    return x*want>slack;
}

bool Run(const Scenario& sc) noexcept {
    Heli h=Hovering(50.0f,sc.maxYaw,false);
    Pilot p=Fresh(kHover);
    const int frames=static_cast<int>(sc.seconds/kDt);
    for(int f=0;f<frames;++f)Step(h,Fly(p,h,sc.hand,static_cast<float>(f)*kDt,f));
    // In the starting frame: forward +Z, right -X (heliaim.h RightOf), up +Y; the compass turn + right (a falling).
    const float fwd=h.pos[2],right=-h.pos[0],up=h.pos[1]-50.0f,turn=-h.a*180.0f/kPi;
    const float speed=std::sqrt(h.vel[0]*h.vel[0]+h.vel[2]*h.vel[2]);
    const bool ok=Matches(fwd,sc.expect.fwd,3.0f) && Matches(right,sc.expect.right,3.0f) && Matches(up,sc.expect.up,2.0f) &&
                  Matches(turn,sc.expect.turn,5.0f);
    std::printf("%-28s %-36s fwd %+7.1f m  right %+7.1f m  up %+6.1f m  turn %+6.1f deg  %5.1f m/s  %s\n",sc.name,sc.means,fwd,
                right,up,turn,speed,ok ? "ok" : "WRONG");
    return ok;
}

// --- The step responses ---
// The collective: W held kClimbSec from a hover, let go; the height it comes to, its overshoot past that, the time it
// settles within kSettleBand of it, and how often the climb changes its sign after the release (porpoising).
constexpr float kClimbSec=3.0f,kSettleBand=0.3f;
struct Climbed { float rate1,peak,end,overshoot,settle; int reversals; };
Climbed Collective(Law law,bool stock,float hoverGuess,float sign) noexcept {
    Heli h=Hovering(50.0f,kYawMost,stock);
    Pilot p=Fresh(hoverGuess);
    // Space / the brake key command collective independently of pitch.
    const Hand hand{0,0,sign,0,kClimbSec,0,0,0,0};
    Climbed c{};
    const int frames=static_cast<int>(40.0f/kDt),release=static_cast<int>(kClimbSec/kDt);
    float lastVy=0.0f,trace[2400];
    for(int f=0;f<frames;++f) {
        Step(h,law(p,h,hand,static_cast<float>(f)*kDt,f));
        trace[f]=h.pos[1];
        if(f==static_cast<int>(1.0f/kDt))c.rate1=h.vel[1];
        if(f>release+30 && std::fabs(h.vel[1])>0.05f) {
            if(lastVy!=0.0f && (h.vel[1]>0.0f)!=(lastVy>0.0f))++c.reversals;
            lastVy=h.vel[1];
        }
    }
    c.end=trace[frames-1];
    c.peak=trace[release];
    for(int f=release;f<frames;++f)c.peak=sign>0.0f ? std::fmax(c.peak,trace[f]) : std::fmin(c.peak,trace[f]);
    c.overshoot=std::fabs(c.peak-c.end);
    c.settle=0.0f;
    for(int f=frames-1;f>=release;--f)if(std::fabs(trace[f]-c.end)>kSettleBand){c.settle=static_cast<float>(f-release)*kDt;break;}
    return c;
}
bool CollectiveSteps() noexcept {
    bool ok=true;
    // The hover the pilot starts from is aim::HoverRotor's (the NPC's learned 0.424 for the 506, within 2 % of the measured
    // gravity's 14.7 m/s^2); the last case starts it 47 % off (the stand-in's 9.8 m/s^2) and must still settle unporpoised.
    const struct { const char* name; float sign,guess,settle; } cases[]={{"Space 3 s, let go",1.0f,kHover,5.0f},
        {"Ctrl 3 s, let go",-1.0f,kHover,5.0f},{"Space 3 s, hover guess +47%",1.0f,0.424f,8.0f}};
    for(const auto& k:cases) {
        const Climbed now=Collective(&Fly,false,k.guess,k.sign),was=Collective(&Before,true,k.guess,k.sign);
        // Climbs at once (half the most within 1 s), stops where it is let go (overshoot under 1.5 m), settles within 5 s, no
        // porpoise (at most one reversal of the climb after the release).
        const bool pass=k.sign*now.rate1>0.5f*kPlayerClimb && now.overshoot<1.5f && now.settle<k.settle && now.reversals<=1 &&
                        std::fabs(now.end-50.0f)>8.0f;
        std::printf("%-28s now:    climb at 1 s %+5.2f m/s, held %+6.1f m, overshoot %4.2f m, settles %4.1f s, reversals %d  %s\n",
                    k.name,now.rate1,now.end-50.0f,now.overshoot,now.settle,now.reversals,pass ? "ok" : "WRONG");
        std::printf("%-28s before: climb at 1 s %+5.2f m/s, held %+6.1f m, overshoot %4.2f m, settles %4.1f s, reversals %d\n","",
                    was.rate1,was.end-50.0f,was.overshoot,was.settle,was.reversals);
        ok=ok && pass;
    }
    return ok;
}

// --- The War Thunder table (heli_wt.h) ---
// A run on the stand-in: the frames go on from one hand to the next (Hand times are its own clock).
struct Sim {
    Heli h;Pilot p;int f=0;
    Sim(const Craft& c,float mass,bool hoverMode) noexcept : h(Of(c,Hovering(300.0f,kYawMost,false))),p(Fresh(kHover)) {
        h.mass=mass;p.hoverMode=hoverMode;
    }
    float T() const noexcept { return static_cast<float>(f)*kDt; }
    float Along() const noexcept { return h.vel[0]*std::sin(h.a)+h.vel[2]*std::cos(h.a); }
    float Across() const noexcept { return -h.vel[0]*std::cos(h.a)+h.vel[2]*std::sin(h.a); }
    float Speed() const noexcept { return std::sqrt(h.vel[0]*h.vel[0]+h.vel[2]*h.vel[2]); }
    // `hand` held (fore, side, vert; the mouse `mx` a frame for `frames` frames from now) for `sec` s, `each` after every frame
    // (returns false to stop early).
    template<class F> void Hold(float fore,float side,float vert,float sec,float mx,int frames,F&& each) noexcept {
        const Hand hand{fore,side,vert,T(),T()+sec+1.0f,mx,0.0f,T(),frames};
        for(int n=static_cast<int>(std::lround(sec/kDt));n>0;--n) {
            Step(h,Fly(p,h,hand,T(),f));++f;
            if(!each())break;
        }
    }
    void Hold(float fore,float side,float vert,float sec) noexcept { Hold(fore,side,vert,sec,0.0f,0,[]{return true;}); }
};
struct Range { float lo,hi; };
bool In(float x,Range r) noexcept { return x>=r.lo && x<=r.hi; }
int Row(const char* what,float value,const char* unit,Range r,const char* why) noexcept {
    const bool ok=In(value,r);
    std::printf("  %-44s %8.1f %-5s  want %6.1f .. %-6.1f %-38s %s\n",what,value,unit,r.lo,r.hi,why,ok ? "ok" : "WRONG");
    return ok ? 0 : 1;
}
constexpr float kKmh=1.0f/3.6f;

// From a hover, W held `sec` s (the flight mode: nothing but the model): 0 to 100 / 200 km/h, to 90 % of the model's
// top, the speed at the end.
struct Sprint { float to100,to200,to90,top,height; };
Sprint Accelerate(Sim& s,float sec) noexcept {
    Sprint r{-1.0f,-1.0f,-1.0f,0.0f,0.0f};
    const float t0=s.T(),y0=s.h.pos[1],model=heliwt::TopOf(*s.h.r,s.h.mass);
    s.Hold(1.0f,0.0f,0.0f,sec,0.0f,0,[&]{
        const float v=s.Speed(),t=s.T()-t0;
        if(r.to100<0.0f && v>=100.0f*kKmh)r.to100=t;
        if(r.to200<0.0f && v>=200.0f*kKmh)r.to200=t;
        if(r.to90<0.0f && v>=0.9f*model)r.to90=t;
        return true;
    });
    r.top=s.Speed();r.height=s.h.pos[1]-y0;
    return r;
}

// One prototype's figures for the side-by-side table.
struct Figures { const char* name; const Rotorcraft* r; float model,flown,to100,to200,to90,half,coast,dist,stop,turnLeft,climb,dive,side,heavy; };

int WarThunder(const Craft& c,Figures& out) noexcept {
    int bad=0;
    const Rotorcraft& r=*c.r;
    const float model=heliwt::TopOf(r,1.0f),power=heliaero::TopSpeed(r,1.0f);
    const float hover=heliaero::RotorPower(r,0.0f,r.mass),avail=heliaero::Available(r);
    std::printf("War Thunder table, %s as %s (%.0f kg, %.0f kW x %.2f, %.0f x %.2f m rotor, f %.2f m^2, Vne %.0f km/h, "
                "tilt %.0f deg):\n",c.name,r.type,r.mass,r.power/1000.0f,r.eta,r.rotors,r.diameter,r.flatPlate,r.vne*3.6f,
                r.maxTilt*180.0f/kPi);
    bad+=Row("hover power, of the drive's",hover/avail*100.0f,"%",{30.0f,90.0f},"(it hovers with power to spare)");
    bad+=Row("top speed, power = need (or Vne)",power*3.6f,"km/h",{0.95f*r.published*3.6f,1.05f*r.published*3.6f},
             "(the published top +-5 %)");
    bad+=Row("  ... with the disk's most tilt",model*3.6f,"km/h",{0.9f*r.published*3.6f,r.vne*3.6f+0.5f},"(tilt-limited: up to Vne)");
    Sim a(c,1.0f,false);
    const Sprint s0=Accelerate(a,120.0f);
    bad+=Row("flown: W held 120 s",s0.top*3.6f,"km/h",{0.98f*model*3.6f,1.01f*model*3.6f},"(the stock law flies the model)");
    bad+=Row("  ... of the published top",s0.top/r.published*100.0f,"%",{95.0f,105.0f},"");
    bad+=Row("0 -> 100 km/h",s0.to100,"s",{3.0f,12.0f},"(WT helis ~4-8 s)");
    bad+=Row("0 -> 200 km/h",s0.to200,"s",{8.0f,30.0f},"(WT ~10-20 s)");
    bad+=Row("0 -> 90 % of the top",s0.to90,"s",{12.0f,50.0f},"(inertia: no instant speed)");
    bad+=Row("height drift, level flight 120 s",s0.height,"m",{-5.0f,5.0f},"(the collective's neutral holds it)");
    Figures f{c.name,c.r,model,s0.top,s0.to100,s0.to200,s0.to90,-1,-1,0,-1,-1,-1,-1,-1,-1};
    // Let go at the top (the flight mode): the drags alone (the fuselage's f, the rotor's H-force) slow it.
    {
        Sim s=a;
        const float t0=s.T(),v0=s.Speed();
        float half=-1.0f,dist=0.0f,at10=-1.0f;
        s.Hold(0.0f,0.0f,0.0f,400.0f,0.0f,0,[&]{
            const float v=s.Speed();
            if(half<0.0f && v<=0.5f*v0)half=s.T()-t0;
            if(at10<0.0f)dist+=v*kDt;
            if(at10<0.0f && v<=10.0f){at10=s.T()-t0;return false;}
            return true;
        });
        bad+=Row("let go at the top: to half speed",half,"s",{10.0f,60.0f},"(coasts: drag, not a brake)");
        bad+=Row("  ... coasting to 10 m/s",at10,"s",{30.0f,300.0f},"");
        bad+=Row("  ... the distance it coasted",dist,"m",{1000.0f,8000.0f},"");
        f.half=half;f.coast=at10;f.dist=dist;
    }
    // S held at the top: the disk tilted back against the motion, plus the drag.
    {
        Sim s=a;
        const float t0=s.T();
        float stop=-1.0f;
        s.Hold(-1.0f,0.0f,0.0f,40.0f,0.0f,0,[&]{ if(s.Along()<=0.0f){stop=s.T()-t0;return false;} return true; });
        bad+=Row("S at the top: to a stop",stop,"s",{5.0f,20.0f},"(a full tilt back + drag)");
        f.stop=stop;
    }
    // The hover mode at the top, the keys let go: its brake (PlayerHeliStopSec) at most a full tilt.
    {
        Sim s=a;s.p.hoverMode=true;
        const float t0=s.T();
        float stop=-1.0f;
        s.Hold(0.0f,0.0f,0.0f,40.0f,0.0f,0,[&]{ if(s.Speed()<=1.0f){stop=s.T()-t0;return false;} return true; });
        bad+=Row("hover mode let go at the top: under 1 m/s",stop,"s",{5.0f,20.0f},"(auto-brake, a full tilt at most)");
        float drift=0.0f;
        s.Hold(0.0f,0.0f,0.0f,5.0f,0.0f,0,[&]{ drift=std::fmax(drift,s.Speed());return true; });
        bad+=Row("  ... then holds still (most speed in 5 s)",drift,"m/s",{0.0f,1.0f},"");
    }
    // A hard turn at the top, W held: the mouse swept right and held at the screen edge; the speed when the nose has turned 85 deg.
    {
        Sim s=a;
        const float a0=s.h.a,t0=s.T(),v0=s.Speed();
        float at=-1.0f,left=0.0f;
        s.Hold(1.0f,0.0f,0.0f,30.0f,1.0f,1800,[&]{
            if(at<0.0f && std::fabs(s.h.a-a0)>=85.0f*kPi/180.0f){at=s.T()-t0;left=s.Speed();return false;}
            return true;
        });
        bad+=Row("hard 90 deg turn at the top: turned in",at,"s",{1.5f,15.0f},"");
        bad+=Row("  ... speed left of the top",left/v0*100.0f,"%",{20.0f,95.0f},"(a hard turn bleeds speed)");
        f.turnLeft=left/v0*100.0f;
        float back=-1.0f;
        const float t1=s.T();
        s.Hold(1.0f,0.0f,0.0f,90.0f,0.0f,0,[&]{ if(s.Speed()>=0.9f*v0){back=s.T()-t1;return false;} return true; });
        bad+=Row("  ... back to 90 % of the top after",back,"s",{0.0f,60.0f},"");
    }
    // A climb at the top: W and Space held 15 s, the power the climb takes paid for in speed (none where the top is the
    // Vne's and the power to spare covers the climb).
    {
        Sim s=a;
        const float y0=s.h.pos[1];
        s.Hold(1.0f,0.0f,1.0f,15.0f);
        const float climb=s.h.vel[1],v=s.Speed();
        std::printf("  (climbing %.1f m/s, %.0f m up; power to spare at the top %.0f kW, the climb takes %.0f kW)\n",climb,
                    s.h.pos[1]-y0,(avail-heliaero::Required(r,s0.top,r.mass))/1000.0f,r.mass*heliaero::kG*climb/1000.0f);
        bad+=Row("climbing at full collective: speed of the top",v/s0.top*100.0f,"%",{60.0f,100.5f},"(a climb costs power)");
        f.climb=v/s0.top*100.0f;
    }
    // A dive: W and the brake key held 8 s from the top: the power given back, at most Vne.
    {
        Sim s=a;
        s.Hold(1.0f,0.0f,-1.0f,8.0f);
        std::printf("  (sinking %.1f m/s)\n",-s.h.vel[1]);
        bad+=Row("diving: speed of the top",s.Speed()/s0.top*100.0f,"%",{99.5f,r.vne/s0.top*101.0f},"(a dive gains, Vne the most)");
        f.dive=s.Speed()*3.6f;
    }
    // The sidestep: D held 30 s from a hover, against the published sideward limit; S backwards (a full tilt back).
    {
        Sim s(c,1.0f,false);
        s.Hold(0.0f,1.0f,0.0f,30.0f);
        bad+=Row("D held 30 s: sideways speed",s.Across(),"m/s",{0.8f*r.sideLimit,1.05f*r.sideLimit},"(the published sideward limit)");
        std::printf("  (published sideward limit %.1f m/s = %.0f kt)\n",r.sideLimit,r.sideLimit/heliaero::kKt);
        f.side=s.Across();
        Sim b(c,1.0f,false);
        b.Hold(-1.0f,0.0f,0.0f,30.0f);
        bad+=Row("S held 30 s: backwards speed",-b.Along(),"m/s",{0.8f*r.sideLimit,1.6f*r.sideLimit},"(tail first, a full tilt)");
    }
    // Stores weighing it 1.3: no faster, slower to speed.
    {
        Sim s(c,1.3f,false);
        const Sprint w=Accelerate(s,120.0f);
        std::printf("  (x1.3: %.0f kg flown, hover %.0f %% of the drive)\n",heliaero::Mass(r,1.3f),
                    heliaero::RotorPower(r,0.0f,heliaero::Mass(r,1.3f))/avail*100.0f);
        bad+=Row("stores x1.3: top speed",w.top*3.6f,"km/h",{0.7f*s0.top*3.6f,s0.top*3.6f+0.5f},"(the power: no faster)");
        bad+=Row("  ... 0 -> 100 km/h",w.to100,"s",{0.97f*s0.to100,60.0f},"(no quicker: the tilt, not the power, at first)");
        f.heavy=w.top;
    }
    out=f;
    return bad;
}

// The four side by side (the PR's table).
void Summary(const Figures* f,int n) noexcept {
    std::printf("\nprototype         published  model  flown  Vne   0-100  0-200  0-90%%  coast/2  to 10 m/s     S stop  turn left  "
                "climb  dive   side   x1.3\n");
    for(int i=0;i<n;++i) {
        const Figures& x=f[i];
        std::printf("%-17s %5.0f     %5.0f  %5.0f  %4.0f  %5.1f  %5.1f  %5.1f  %6.1f   %5.1f %5.0f m  %5.1f  %6.0f %%   %4.0f%%  %4.0f   %4.1f   %4.0f\n",
                    x.r->type,x.r->published*3.6f,x.model*3.6f,x.flown*3.6f,x.r->vne*3.6f,x.to100,x.to200,x.to90,x.half,x.coast,
                    x.dist,x.stop,x.turnLeft,x.climb,x.dive,x.side,x.heavy*3.6f);
    }
    std::printf("(km/h but: 0-100 / 0-200 / 0-90%% / coast / S stop in s, turn left / climb in %% of the top, side in m/s)\n\n");
}

// The coordinated bank: flying forward (W, the flight mode), the mouse swept right: the roll the attitude is asked is the
// way a slide to the right rolls it (the lateral's +), level flight none.
bool Banks() noexcept {
    Sim s(k506,1.0f,false);
    float level=0.0f;
    s.Hold(1.0f,0.0f,0.0f,8.0f,0.0f,0,[&]{ return true; });
    level=std::fabs(s.p.tilt.right/kMaxTilt);
    float roll=0.0f;
    s.Hold(1.0f,0.0f,0.0f,1.0f,1.0f,20,[&]{ roll=std::fmax(roll,s.p.tilt.right/kMaxTilt);return true; });
    const bool ok=level<0.05f && roll>0.3f;
    std::printf("%-28s %-36s roll input %.2f (a right slide's sign +), level flight %.2f  %s\n",
                "forward, mouse swept right","banks into the turn",roll,level,ok ? "ok" : "WRONG");
    return ok;
}

// The mouse swept right and kept going (1 unit a frame for 4 s, aim::kPerUnit 0.05 rad a unit), held at the screen's
// edge as the game does, the heli at a hover: the turn rate it keeps from 2 s to 4 s. The user (2026-10-06): "the mouse
// moves and nothing changes, it does not follow the mouse"; their log had the 506 turning 5-17 deg/s. Pushed on, the
// heading must turn at kFollowShare of the requested player turn rate or more.
constexpr float kFollowShare=0.8f;
float SweepRate() noexcept {
    Heli h=Hovering(50.0f,kYawMost,false);
    Pilot p=Fresh(kHover);
    const Hand sweep{0,0,0,0,0,1.0f,0,0,240};
    float at2=0.0f;
    const int frames=static_cast<int>(4/kDt);
    for(int f=0;f<frames;++f) {
        if(f==frames/2)at2=h.a;
        Step(h,Fly(p,h,sweep,static_cast<float>(f)*kDt,f));
    }
    return -(h.a-at2)/2.0f;   // rad/s, + to the right
}
bool FollowsTheMouse() noexcept {
    const float now=SweepRate(),want=kFollowShare*kYawMost;
    const bool ok=now>=want;
    std::printf("%-28s %-36s turns %.1f deg/s (want >= %.0f, its most %.0f); native lag/spring  %s\n","mouse swept right 4 s",
                "the heading follows the mouse",now*180.0f/kPi,want*180.0f/kPi,kYawMost*180.0f/kPi,ok ? "ok" : "WRONG");
    return ok;
}

// The rotor that holds the height (aim::HoverRotor) from the SGOs' lift as it is in memory (heli_movement[0][1] / 60):
// the 506 / 409 / 410 (34) at the NPC's learned 0.424, the 602 (70) near what the NPC learned flying it (0.23-0.26
// climbing), never pinned at the clamp's 1.0 (the old guess: the 602 climbed on full throttle).
bool HoverRotors() noexcept {
    const float h506=aim::HoverRotor(34.0f/60.0f,1.0f),h602=aim::HoverRotor(70.0f/60.0f,1.0f);
    const bool ok=std::fabs(h506-0.424f)<0.005f && h602>0.18f && h602<0.26f;
    std::printf("%-28s %-36s 506 %.3f  602 %.3f  %s\n","hover rotor","from the lift as it is in memory",h506,h602,ok ? "ok" : "WRONG");
    return ok;
}

// Keyboard pitch is independent of an extreme mouse aim and narrow native tilt limits.
bool KeyboardPitch() noexcept {
    bool ok=true;
    const float aim[3]={0,0.98f,0.2f},nose[3]={0,0,1},pos[3]={0,50,0},vel[3]={0,0,0};
    const float tilts[]={0.02f,0.04f,0.35f};
    for(float tilt : tilts) {
        aim::Hold hold{};float pitch=0;
        auto w=aim::Instructor(hold,aim,nose,pos,vel,0,0,30,6,tilt,false,false,50,1,&pitch);
        ok=ok && pitch<0 && std::fabs(pitch+tilt)<1e-6f && hold.speed>29.9f && w.climb==0;
        w=aim::Instructor(hold,aim,nose,pos,vel,0,0,30,6,tilt,false,false,50,-1,&pitch);
        ok=ok && pitch>0 && std::fabs(pitch-tilt)<1e-6f && hold.speed< -8.9f && w.climb==0;
        w=aim::Instructor(hold,aim,nose,pos,vel,0,0,30,6,tilt,false,false,50,0,&pitch);
        ok=ok && pitch==0 && hold.speed==0 && w.climb==0;
        w=aim::Instructor(hold,aim,nose,pos,vel,1,0,30,6,tilt,false,false,50,0,&pitch);
        ok=ok && pitch==0 && w.climb>0;
        w=aim::Instructor(hold,aim,nose,pos,vel,-1,0,30,6,tilt,false,false,50,0,&pitch);
        ok=ok && pitch==0 && w.climb<0;
    }
    Heli h=Hovering(0,kYawMost,false);h.rotor=kIdle;Pilot p=Fresh(kHover);
    const Hand onlyW{1,0,0,0,2,0,0,0,0};
    for(int f=0;f<120;++f)Step(h,Fly(p,h,onlyW,f*kDt,f));
    ok=ok && h.pos[1]==0 && std::fabs(h.pos[2])<0.01f;
    std::printf("keyboard pitch / narrow-tilt models / independent collective: %s\n",ok ? "ok" : "WRONG");
    return ok;
}

bool MovesPerAxis() noexcept {
    // A plain projection: the camera at the origin looking +z, row vectors, clip (x, y, 0, z): screen x / z, y / z.
    const float vp[16]={1,0,0,0, 0,1,0,0, 0,0,0,1, 0,0,0,0};
    const float pos[3]={0.0f,0.0f,0.0f},dir[3]={0.0f,0.0f,1.0f};
    const float edge=std::atan(0.84f);
    float a[3]={-std::sin(edge),0.0f,std::cos(edge)};   // at the edge's side (x = -0.84 on the screen)
    const float before=a[1];
    const float mx=-a[0]>0.0f ? 1.0f : -1.0f;   // the turn that takes it on past the edge (heliaim.h RightOf: right lowers x)
    aim::MoveOnScreen(vp,pos,a,mx,1.0f,aim::kPerUnit,dir,800.0f,0.85f);
    const bool on=aim::OnScreen(vp,pos,a,800.0f,0.85f),ok=a[1]>before+0.03f && on;
    std::printf("%-28s %-36s elevation %+.3f -> %+.3f, on screen %d  %s\n","mouse up and out at the edge","moves aim (axis by axis)",
                before,a[1],on ? 1 : 0,ok ? "ok" : "WRONG");
    return ok;
}
}  // namespace

int main() {
    // A unit of mouse a frame is aim::kPerUnit (0.05 rad): 7 frames take the aim ~20 deg.
    //                                              fore side vert from to   mx    my   mouseAt frames  s     fwd right up turn
    const Scenario scenarios[]={
        {"nothing",                "hovers where it is",              {0, 0, 0, 0,0,     0, 0, 0,0},   10, {0, 0, 0, 0}, kYawMost},
        {"mouse down 20 deg",      "aim only, holds level",          {0, 0, 0, 0,0,     0,-1, 0,7},   10, {0, 0, 0, 0}, kYawMost},
        {"mouse up 20 deg",        "aim only, holds level",          {0, 0, 0, 0,0,     0, 1, 0,7},   10, {0, 0, 0, 0}, kYawMost},
        {"mouse down 2 deg",       "within the dead zone: hovers",    {0, 0, 0, 0,0,     0,-1, 0,1},   10, {0, 0, 0, 0}, kYawMost},
        {"W 3 s",                  "nose down, forward",              {1, 0, 0, 0,3,     0, 0, 0,0},   10, {1, 0, 0, 0}, kYawMost},
        {"S 3 s",                  "nose up, reverse",            {-1,0, 0, 0,3,     0, 0, 0,0},   10, {-1,0, 0, 0}, kYawMost},
        {"mouse right 57 deg",     "turns right onto the aim",        {0, 0, 0, 0,0,     1, 0, 0,20},  10, {2, 2, 0, 1}, kYawMost},
        {"mouse left 57 deg",      "turns left onto the aim",         {0, 0, 0, 0,0,    -1, 0, 0,20},  10, {2, 2, 0,-1}, kYawMost},
        {"D 3 s",                  "sidesteps right",                 {0, 1, 0, 0,3,     0, 0, 0,0},   6,  {0, 1, 0, 0}, kYawMost},
        {"A 3 s",                  "sidesteps left",                  {0,-1, 0, 0,3,     0, 0, 0,0},   6,  {0,-1, 0, 0}, kYawMost},
        {"Space 3 s",              "climbs, then holds",              {0, 0, 1, 0,3,     0, 0, 0,0},   10, {0, 0, 1, 0}, kYawMost},
        {"brake key 3 s",          "descends, then holds",            {0, 0,-1, 0,3,     0, 0, 0,0},   10, {0, 0,-1, 0}, kYawMost},
        {"mouse right, max yaw < 0","turns right onto the aim (its sign)",{0, 0, 0, 0,0,   1, 0, 0,20},  10, {2, 2, 0, 1},-kYawMost},
        {"mouse left, max yaw < 0", "turns left onto the aim (its sign)", {0, 0, 0, 0,0,  -1, 0, 0,20},  10, {2, 2, 0,-1},-kYawMost},
    };
    int bad=0;
    for(const auto& sc:scenarios)bad+=Run(sc) ? 0 : 1;
    // On the ground, W held 1.2 s with the aim pitched down: it lifts off straight up (the collective spins the rotor up,
    // no horizontal stick within kLiftOffSec), not sliding along the ground into whatever is ahead.
    Heli g=Hovering(0.0f,kYawMost,false);
    g.rotor=kIdle;
    Pilot q=Fresh(kHover);q.groundAt=0.0f;
    const Hand lift{1,0,1,0,1.2f,0,-1,0,7};
    float setMost=0.0f;
    for(int f=0;f<static_cast<int>(1.5f/kDt);++f) {
        Step(g,Fly(q,g,lift,static_cast<float>(f)*kDt,f));
        setMost=std::fmax(setMost,q.hold.speed);
    }
    const bool still=g.pos[1]>0.5f && setMost==0.0f && std::fabs(g.pos[2])<0.5f;
    std::printf("%-28s %-36s up %+.1f m, fwd %+.1f m, most speed set %.1f m/s  %s\n","Space + W from the ground","lifts straight, no slide",
                g.pos[1],g.pos[2],setMost,still ? "ok" : "WRONG");
    bad+=still ? 0 : 1;
    bad+=CollectiveSteps() ? 0 : 1;
    Figures figs[4]{};
    const Craft* crafts[]={&k506,&k409,&kHeron,&k410};
    for(int i=0;i<4;++i)bad+=WarThunder(*crafts[i],figs[i]);
    Summary(figs,4);
    bad+=Banks() ? 0 : 1;
    bad+=FollowsTheMouse() ? 0 : 1;
    bad+=HoverRotors() ? 0 : 1;
    bad+=MovesPerAxis() ? 0 : 1;
    bad+=KeyboardPitch() ? 0 : 1;
    std::printf("%s\n",bad ? "SOME CHECKS FAILED" : "heli_aim_check: all passed");
    return bad ? 1 : 0;
}
