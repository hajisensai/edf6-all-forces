// The black hole call's pure parts (src/blackhole_plan.h, src/blackhole_net_protocol.h; src/blackhole.cpp plays them):
//  - the timeline: phases in order, the core grows / breathes / collapses, the pull ramps to its strongest and stops at the
//    burst, the pulses and crushes on their beats, the damage shared out to exactly the call's;
//  - the seeded parts: a frame's streaks the same whichever frames were played before it, another seed others; the disc's
//    tilt within its bounds;
//  - the reach within what gravity::net::Radial sends (gravity_net_protocol.h kMostRadial / kMostRadialSpeed);
//  - the wire: a round trip of every field, each kind, what is refused; the keep a state message, the others not;
//  - the shows: several at once, a full table, an ended show's late keep never starting it again;
//  - the ticks: a hitch played out, a late join sought to, an end winding a show down past its burst.
#include "../src/blackhole_net_protocol.h"
#include "../src/blackhole_plan.h"
#include "../src/gravity_net_protocol.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
using namespace crew;
using namespace crew::blackhole;
int failures=0;
void Check(bool ok,const char* what) {
    std::printf("%s  %s\n",ok ? "ok  " : "FAIL",what);
    if(!ok)++failures;
}

void TimelineChecks() {
    Check(kOpenEnd>0 && kOpenEnd<kPullEnd && kPullEnd<kBurstAt && kBurstAt<kAfterEnd,"open, pull, collapse, after in order");
    Check((kPullEnd-kOpenEnd)>=8*kFps && (kPullEnd-kOpenEnd)<=10*kFps,"the pull lasts 8..10 s");
    Check(PhaseAt(0)==Phase::open && PhaseAt(kOpenEnd)==Phase::pull && PhaseAt(kPullEnd)==Phase::collapse &&
          PhaseAt(kBurstAt)==Phase::after && PhaseAt(kAfterEnd)==Phase::over,"each phase from its first frame");
    Check(CoreScale(0)==0.0f && CoreScale(kOpenEnd/2)>0.2f && CoreScale(kOpenEnd/2)<0.8f,"the core grows in the open");
    bool breath=true;
    for(int f=kOpenEnd;f<kPullEnd;++f)breath=breath && CoreScale(f)>0.9f && CoreScale(f)<1.1f;
    Check(breath,"the core at its full while it pulls (a breath within 10 %)");
    Check(CoreScale(kBurstAt-1)<0.15f && CoreScale(kBurstAt)==0.0f,"it collapses to a speck, none at the burst");
    Check(PullSpeed(0)==0.0f && PullSpeed(kBurstAt)==0.0f && PullSpeed(kAfterEnd-1)==0.0f,"no pull before it opens, none after the burst");
    bool inward=true,ramps=true;
    for(int f=kOpenEnd;f<kBurstAt;++f)inward=inward && PullSpeed(f)<0.0f;
    for(int f=kOpenEnd-30;f<kOpenEnd+120;++f)ramps=ramps && PullSpeed(f+1)<=PullSpeed(f)+1e-5f;
    Check(inward,"every pull of the pull and the collapse is inward (negative)");
    Check(ramps && PullSpeed(kOpenEnd+200)==kPullMost && PullSpeed(kPullEnd)<kPullMost,"it ramps to kPullMost, the collapse harder");
    int pulses=0,crushes=0;
    for(int f=0;f<kAfterEnd;++f){pulses+=PulseAt(f) ? 1 : 0;crushes+=CrushAt(f) ? 1 : 0;}
    Check(pulses==(kBurstAt-(kOpenEnd-30)+kPullGap-1)/kPullGap,"a pulse every kPullGap frames from the open's end-30 to the burst");
    Check(crushes==CrushCount() && crushes>=15,"a crush every kCrushGap frames (CrushCount)");
    for(int f=0;f<kAfterEnd;++f)if(PulseAt(f) && !(PullSpeed(f)<=0.0f)){Check(false,"a pulse with no pull");break;}
    const float d=9000.0f;
    Check(std::fabs(CrushDamage(d)*static_cast<float>(CrushCount())+BurstDamage(d)-d)<0.5f,"the crushes and the burst deal the call's damage");
    Check(CrushDamage(-1.0f)==0.0f && BurstDamage(std::nanf(""))==0.0f,"no damage of a damage that is none");
    Check(CircleShown(0)==1.0f && CircleShown(kBurstAt-1)==1.0f && CircleShown(kAfterEnd-1)<0.05f && CircleShown(kAfterEnd)==0.0f,
          "the circle shown to the burst, gone by the end");
    Check(kReach<=gravity_net::kMostRadial && kFlingReach<=gravity_net::kMostRadial,"the reaches within GRVT's radial");
    Check(-kPullMost*1.5f<=gravity_net::kMostRadialSpeed && kFlingSpeed<=gravity_net::kMostRadialSpeed,"the speeds within GRVT's radial");
    Check(kCore>kHover,"the crush round the core reaches the ground under it (buildings there)");
    Check(kPulls==gravmath::kRadialAll && gravmath::RadialMaskOk(kPulls),"it pulls the enemies, the corpses and the vehicles");
}

void SeedChecks() {
    const std::uint64_t seed=0x1234ABCDull;
    const Streak a=StreakBorn(seed,200,3),b=StreakBorn(seed,200,3),c=StreakBorn(seed^1,200,3),e=StreakBorn(seed,201,3);
    Check(!std::memcmp(&a,&b,sizeof(a)),"a frame's streak the same every time (a late joiner sees it)");
    Check(std::memcmp(&a,&c,sizeof(a))!=0 && std::memcmp(&a,&e,sizeof(a))!=0,"another seed or frame: another streak");
    bool within=true;
    for(int f=0;f<200;++f)for(int j=0;j<kStreaks;++j) {
        const Streak s=StreakBorn(seed,f,j);
        const float l=std::sqrt(s.from[0]*s.from[0]+s.from[1]*s.from[1]+s.from[2]*s.from[2]);
        within=within && l<=kReach && s.width>0.0f && std::isfinite(l);
    }
    Check(within,"every streak starts within the reach");
    Check(StreakAlong(0)==0.0f && StreakAlong(kStreakLife)==1.0f && StreakAlong(kStreakLife/2)<0.5f,"a streak speeds up into the core");
    bool tilted=true;
    for(std::uint64_t s=1;s<200;++s) {
        float n[3];DiskNormal(s*0x9E3779B97F4A7C15ull,n);
        const float l=std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
        tilted=tilted && std::fabs(l-1.0f)<1e-4f && n[1]>=std::cos(36.0f*0.0174533f) && n[1]<=std::cos(14.0f*0.0174533f);
    }
    Check(tilted,"the disc tilted 15..35 degrees, a unit normal");
}

blackhole_net::Msg Sample() {
    blackhole_net::Msg m;
    m.kind=blackhole_net::Kind::start;m.origin=0xA1B2C3D4u;m.serial=3;m.frame=77;m.seed=0x0123456789ABCDEFull;m.damage=8000.0f;
    m.at[0]=-1234.5f;m.at[1]=42.25f;m.at[2]=987.0f;
    netref::MakePlayer(2,m.caller);
    return m;
}
bool Same(const blackhole_net::Msg& a,const blackhole_net::Msg& b) {
    return a.kind==b.kind && a.origin==b.origin && a.serial==b.serial && a.frame==b.frame && a.seed==b.seed && a.damage==b.damage &&
           !std::memcmp(a.at,b.at,sizeof(a.at)) && !std::memcmp(a.caller,b.caller,32);
}
bool Refused(void (*change)(blackhole_net::Msg&)) {
    blackhole_net::Msg m=Sample();
    change(m);
    unsigned char b[blackhole_net::kWire];
    return !blackhole_net::Encode(m,b,sizeof(b));
}
void WireChecks() {
    using namespace blackhole_net;
    unsigned char b[kWire];
    const Msg m=Sample();
    Check(Encode(m,b,sizeof(b)),"a show's start encodes");
    Msg out;
    Check(Decode(b,sizeof(b),out) && Same(m,out),"and decodes to the same, every field");
    Check(Owned(b,sizeof(b)) && !std::memcmp(b,"BHOL",4),"its magic reads BHOL");
    Check(!KeepState(b,sizeof(b)),"a start goes reliable");
    {Msg n=m;n.kind=Kind::keep;Check(Encode(n,b,sizeof(b)) && KeepState(b,sizeof(b)) && Decode(b,sizeof(b),out) && out.kind==Kind::keep,
                                     "a keep round trips, a state message");}
    {Msg n=m;n.kind=Kind::end;n.frame=kAfterEnd;Check(Encode(n,b,sizeof(b)) && !KeepState(b,sizeof(b)) && Decode(b,sizeof(b),out) &&
                                                      out.frame==kAfterEnd,"an end at the last frame round trips, reliable");}
    Check(!Encode(m,b,sizeof(b)-1),"no room: not encoded");
    Check(Refused([](Msg& x){x.frame=-1;}) && Refused([](Msg& x){x.frame=kAfterEnd+1;}),"a frame outside the show: refused");
    Check(Refused([](Msg& x){x.damage=-1.0f;}) && Refused([](Msg& x){x.damage=2.0e9f;}),"a damage no call has: refused");
    Check(Refused([](Msg& x){x.origin=0;}) && Refused([](Msg& x){x.serial=0;}),"no key: refused");
    Check(Refused([](Msg& x){std::memset(x.caller,0,32);}),"no caller: refused");
    Check(Refused([](Msg& x){x.at[1]=std::nanf("");}),"a centre not finite: refused");
    Check(Refused([](Msg& x){x.kind=static_cast<Kind>(9);}),"an unknown kind: refused");
    Encode(m,b,sizeof(b));
    unsigned char c[kWire];
    std::memcpy(c,b,kWire);c[0]='X';Check(!Decode(c,kWire,out) && !Owned(c,kWire),"another magic: not this channel's");
    std::memcpy(c,b,kWire);const std::uint32_t v=2;std::memcpy(c+4,&v,4);Check(!Decode(c,kWire,out),"another version: dropped");
    Check(!Decode(b,kWire-4,out),"another size: dropped");
    Check(kMagic!=0x53544C55u && kMagic!=gravity_net::kGrabMagic && kMagic!=gravity_net::kGunMagic,"its magic not ULTS / GRVT / FGUN");
}

void ShowChecks() {
    Table t;
    const Key a{5,1},b{5,2},c{9,1};
    Check(t.Receive(a,false)==Act::begin && t.Claim(a,false)>=0,"a show not played here begins");
    Check(t.Receive(a,false)==Act::follow && t.Receive(a,true)==Act::stop,"its keep follows, its end stops it");
    Check(t.Claim(b,false)>=0 && t.Claim(c,true)>=0 && t.Count()==3,"a second call while one plays is a second show");
    Check(t.Claim(Key{9,2},true)>=0 && t.Claim(Key{9,3},true)<0,"the most at once, then refused");
    const int i=t.Find(a);
    t.Release(i);
    Check(t.Find(a)<0 && t.Receive(a,false)==Act::none,"an ended show's late keep never starts it again");
    Check(t.Receive(Key{7,7},true)==Act::none,"an end of a show never played does nothing");
    Check(t.Receive(Key{},false)==Act::none && t.Claim(Key{0,1},false)<0,"no key: nothing");
    t.Reset();
    Check(t.Count()==0 && t.Receive(a,false)==Act::begin,"a reset forgets the shows and the ended keys");
}

void TickChecks() {
    TickPlan p=PlanTick(10,13);
    Check(!p.seek && p.from==11 && p.to==13,"a hitch is played out frame by frame");
    p=PlanTick(10,10);
    Check(p.to<p.from,"no frame gone by: nothing");
    p=PlanTick(-1,400);
    Check(p.seek && p.from==400,"a late join seeks (the frames between dropped)");
    p=PlanTick(0,kAfterEnd+500);
    Check(p.seek && p.from==kAfterEnd,"never past the end");
    Check(StartFrame(100)==100+kLeadFrames && StartFrame(kAfterEnd)==kAfterEnd,"a peer's show starts where its caller is");
    Check(Behind(100,100+kResync) && !Behind(100,100),"behind by more than kResync: caught up");
    Check(EndSeek(200,300)==kBurstAt+1 && EndSeek(kBurstAt,kBurstAt)==-1 && EndSeek(50,kAfterEnd)==-1,
          "an end winds a show down past its burst (none past it already, none of a show that ran out)");
}
}  // namespace

int main() {
    TimelineChecks();
    SeedChecks();
    WireChecks();
    ShowChecks();
    TickChecks();
    std::printf(failures ? "%d FAILED\n" : "all passed\n",failures);
    return failures ? 1 : 0;
}
