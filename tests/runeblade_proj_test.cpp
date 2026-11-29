// The RuneBlade's plugin-flown projectiles, the pure part (src/runeblade_proj_logic.h; the M3 / R3 frames and the ZWRM
// seek / cues in src/runeblade_melee_logic.h, _net.h): R3's bolts arc out of the Dipper and home on a moving enemy, the
// ring's cuts, the looks' numbers, the v3 codec.
#include "runeblade_proj_logic.h"
#include "runeblade_melee_net.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace rb=crew::runeblade;
namespace pj=crew::runeblade::proj;
namespace {
int checks=0,failed=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok) { ++failed; std::printf("FAIL %s\n",what); }
}
bool Near(float a,float b,float eps=1e-3f) { return std::fabs(a-b)<=eps*(std::fabs(b)+1.0f); }
float Dist(rb::V3 a,rb::V3 b) { return rb::Len(rb::Add(a,rb::Mul(b,-1.0f))); }
bool Finite(rb::V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// Flies `b` toward `target` (moving by `vel` a frame) until it passes within kBoltReach; frames taken, -1 never.
int FlyTo(pj::Bolt& b,rb::V3 target,rb::V3 vel=rb::V3{}) {
    for(int i=0;i<pj::kBoltLife;++i) {
        const rb::V3 prev=pj::StepBolt(b,&target);
        if(pj::Touches(prev,b.pos,target,pj::kBoltReach))return i+1;
        if(!b.live)return -1;
        target=rb::Add(target,vel);
    }
    return -1;
}

void Launch() {
    const rb::V3 pos{10.0f,0.0f,-4.0f};
    for(int i=0;i<rb::kArraysMost;++i) {
        const rb::V3 from=rb::Add(pos,rb::ArrayOffset(i,0.3f));
        const rb::V3 d=pj::LaunchDir(i,from,0.3f,0.0f);
        Check(Finite(d) && Near(rb::Len(d),1.0f),"a launch is a direction");
        Check(d.y>0.3f,"each bolt leaves upward");
        const rb::V3 again=pj::LaunchDir(i,from,0.3f,0.0f);
        Check(Near(again.x,d.x) && Near(again.y,d.y) && Near(again.z,d.z),"the same numbers: the same launch (every machine)");
    }
    const rb::V3 l=pj::LaunchDir(0,rb::ArrayOffset(0,0.0f),0.0f,0.0f),r=pj::LaunchDir(6,rb::ArrayOffset(6,0.0f),0.0f,0.0f);
    Check(l.x<0.0f && r.x>0.0f,"the Dipper's ends fan out to their own sides");
}

void Homing() {
    // A target straight ahead: the bolt leaves upward and away, then bends round to it (an arc, not a line).
    const rb::V3 from{0.0f,2.5f,0.0f},target{0.0f,1.0f,60.0f};
    pj::Bolt b;pj::Launch(b,from,pj::LaunchDir(0,from,0.0f,0.0f));
    const rb::V3 first=b.dir;
    const int frames=FlyTo(b,target);
    Check(frames>0,"reaches a still enemy");
    Check(rb::Dot(first,rb::Unit(rb::Add(target,rb::Mul(from,-1.0f))))<0.9f,"it does not start along the line to it (the arc)");
    // A target that moves sideways at 20 m/s: the bolt still meets it (it homes in flight, not at the launch only).
    pj::Bolt c;pj::Launch(c,from,pj::LaunchDir(3,from,0.0f,0.0f));
    Check(FlyTo(c,{0.0f,1.0f,50.0f},{20.0f/60.0f,0.0f,0.0f})>0,"meets an enemy that moves");
    // Fixed aim at the launch would miss that one: a bolt steered at its first place only.
    pj::Bolt d;pj::Launch(d,from,rb::Unit(rb::Add(rb::V3{0.0f,1.0f,50.0f},rb::Mul(from,-1.0f))));
    rb::V3 t{0.0f,1.0f,50.0f};const rb::V3 aim=t;bool met=false;
    for(int i=0;i<pj::kBoltLife && d.live && !met;++i){const rb::V3 p=pj::StepBolt(d,&aim);t.x+=20.0f/60.0f;met=pj::Touches(p,d.pos,t,pj::kBoltReach);}
    Check(!met,"(the old fixed aim misses it)");
    // Behind: it still turns round.
    pj::Bolt e;pj::Launch(e,{0,0,0},{0.0f,0.0f,1.0f});
    Check(FlyTo(e,{0.0f,0.0f,-40.0f})>0,"turns round to an enemy behind");
    // No target: straight on, ends after its life.
    pj::Bolt n;pj::Launch(n,{0,0,0},{0.0f,0.0f,1.0f});
    int f=0;while(n.live && f<1000){pj::StepBolt(n,nullptr);++f;}
    Check(f==pj::kBoltLife && Near(n.pos.x,0.0f) && n.pos.z>100.0f,"no target: straight on, kBoltLife frames");
    Check(Near(n.speed,pj::kBoltTop),"sped up to its top");
    Check(pj::TurnRate(0)<pj::TurnRate(pj::kTurnRamp/2) && Near(pj::TurnRate(1000),pj::kTurnMax),"turns harder with age");
    const rb::V3 tt=pj::TurnToward({0,0,1},{1,0,0},0.1f);
    Check(Near(std::acos(tt.z),0.1f) && tt.x>0.0f,"turns by at most its rate");
}

void Ring() {
    // The cut: within kRingRadius of the frame's path (a fast frame does not jump over an enemy).
    Check(pj::Touches({0,0,0},{0,0,4},{0.5f,0,2},rb::kRingRadius),"the path passes it");
    Check(!pj::Touches({0,0,0},{0,0,4},{4.0f,0,2},rb::kRingRadius),"too far off it");
    // The logic: no strike of its own in flight (the runtime cuts each enemy once), its last place to test the path.
    rb::Machine m;rb::Frame f;f.inHand=rb::Arm::stars;f.base=100.0f;f.gauge={100.0f,100.0f,false};
    f.held=true;rb::Out o=rb::Step(m,f);
    Check(o.twin==1,"a press: a twin cut");
    bool ready=false;
    for(int i=0;i<rb::kRingHold+5;++i)ready|=rb::Step(m,f).ringReady;
    Check(ready,"held kRingHold: the ring formed");
    f.held=false;o=rb::Step(m,f);
    Check(o.ringThrown,"thrown");
    int strikes=0;bool back=false;float most=0.0f;
    for(int i=0;i<rb::kRingFrames+2 && !back;++i) {
        o=rb::Step(m,f);strikes+=o.strikes;back=o.ringBack;
        if(o.ringOut)most=std::fmax(most,Dist(o.ringPrev,o.ringAt));
    }
    Check(back && strikes==0,"its cuts are the runtime's, once an enemy");
    Check(most>0.0f && most<rb::kRingRadius*2.0f,"no frame's path longer than the cut is wide");
    f.held=true;o=rb::Step(m,f);
    Check(o.twin==2,"the next press: the mirrored cut");
}

void Looks() {
    const rb::V3 at{1,2,3};
    const auto a=pj::ArrayRune(at,0.0f,0),b=pj::ArrayRune(at,0.0f,1);
    Check(a.spin*b.spin<0.0f,"arrays turn in turn the other way");
    Check(Near(a.normal[2],1.0f),"an array faces the view");
    const auto turned=pj::ArrayRune(at,1.5707963f,0);
    Check(Near(turned.normal[0],rb::Flat(1.5707963f).x) && Near(turned.normal[2],rb::Flat(1.5707963f).z),"an array faces its yaw");
    Check(pj::BoltMark(at,0).env.life>=static_cast<float>(pj::kBoltMarkDelay)/60.0f,"a bolt's mark lasts to its burst");
    Check(pj::BoltHead(at).env.life>=static_cast<float>(pj::kBoltLife)/60.0f,"a bolt's head lives its flight");
    Check(pj::BoltTrail().persist>0.0f,"a bolt's trail");
    Check(pj::RingDisc(at).spin>10.0f && Near(pj::RingDisc(at).normal[1],1.0f),"the ring lies flat and turns fast");
    Check(pj::RingTrail().env.life>pj::kRingLife,"the ring's trail outlives its flight");
    Check(pj::RingMark(at,3).env.life>=static_cast<float>(rb::kRingFrames)/60.0f,"a ring mark lasts to its burst");
    const auto t1=pj::TwinArc(at,0.0f,1,0),t2=pj::TwinArc(at,0.0f,1,1);
    Check(t1.sweep*t2.sweep<0.0f,"the twin blades cross");
    // their rune circles' lines: the ether one (src/runeblade_fx_logic.h kRuneLine; were 0.03-0.06, the pattern lost)
    for(const auto& d:{pj::ArrayRune(at,0.0f,0),pj::RingDisc(at),pj::RingMark(at,0),pj::BoltMark(at,0),pj::RingForm(at,0.0f)})
        Check(Near(d.lineWidth,crew::runeblade::fx::kRuneLine) &&
              d.lineWidth<=crew::gpufx::shapes::kRuneLineMost,"an R3 rune circle: the ether line");
}

void Codec() {
    namespace z=crew::zwrb;
    unsigned char b[z::kWire];
    z::Msg s;s.kind=z::Kind::seek;crew::netref::MakePlayer(1,s.player);s.s.arm=rb::Arm::septenary;s.index=5;
    s.s.from={1.5f,2.5f,-3.5f};s.yaw=0.75f;s.pitch=-0.25f;
    unsigned char id[32]{};id[0]=0x31;id[8]=0x42;
    Check(crew::netref::MakeNative(id,s.target),"a target's reference");
    z::Msg d;
    Check(z::Encode(s,b,sizeof(b)) && z::Decode(b,sizeof(b),d) && d.kind==z::Kind::seek && d.index==5 && Near(d.yaw,0.75f) &&
          Near(d.pitch,-0.25f) && Near(d.s.from.z,-3.5f) && !std::memcmp(d.target,s.target,32),"round trip seek");
    z::Msg none=s;std::memset(none.target,0,32);
    Check(z::Encode(none,b,sizeof(b)) && z::Decode(b,sizeof(b),d) && crew::netref::IsNone(d.target),"a seek with no target");
    z::Msg bad=s;bad.index=rb::kArraysMost;
    Check(!z::Encode(bad,b,sizeof(b)),"an array past the seventh");
    bad=s;bad.s.arm=rb::Arm::stars;
    Check(!z::Encode(bad,b,sizeof(b)),"a seek is R3's");
    bad=s;crew::netref::MakePlayer(0,bad.target);
    Check(!z::Encode(bad,b,sizeof(b)),"a seek's target is an enemy");
    Check(z::Encode(s,b,sizeof(b)),"(again)");
    b[4]=2;
    Check(!z::Decode(b,sizeof(b),d),"a version 2 peer's message refused");
    z::Msg c;c.kind=z::Kind::cue;crew::netref::MakePlayer(2,c.player);c.cue=z::Cue::ringMark;c.value=120;c.s.arm=rb::Arm::stars;
    std::memcpy(c.target,s.target,32);
    Check(z::Encode(c,b,sizeof(b)) && z::Decode(b,sizeof(b),d) && d.cue==z::Cue::ringMark && d.value==120 &&
          !std::memcmp(d.target,c.target,32),"round trip ring mark");
    z::Msg tw;tw.kind=z::Kind::cue;crew::netref::MakePlayer(0,tw.player);tw.cue=z::Cue::twin;tw.value=2;tw.s.arm=rb::Arm::stars;
    tw.s.from={4,5,6};tw.s.length=1.5f;
    Check(z::Encode(tw,b,sizeof(b)) && z::Decode(b,sizeof(b),d) && d.cue==z::Cue::twin && d.value==2 && Near(d.s.length,1.5f),
          "round trip twin");
    z::Msg ar=tw;ar.cue=z::Cue::arrays;ar.value=7;
    Check(z::Encode(ar,b,sizeof(b)) && z::Decode(b,sizeof(b),d) && d.cue==z::Cue::arrays && d.value==7,"round trip arrays");
}
}  // namespace

int main() {
    Launch();Homing();Ring();Looks();Codec();
    std::printf("%d checks, %d failed\n",checks,failed);
    return failed ? 1 : 0;
}
