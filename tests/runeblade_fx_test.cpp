// The Rune Blade's effects, the pure part (src/runeblade_fx_logic.h): every look in the ether colours, every life finite,
// the hit runes' sizes, the M2 charge levels, M5's lines, R1's line hit and the rune steps' placement.
#include "runeblade_fx_logic.h"
#include <cmath>
#include <cstdio>

namespace rb=crew::runeblade;
namespace fx=crew::runeblade::fx;
namespace sh=crew::gpufx::shapes;
namespace {
int checks=0,failed=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok) { ++failed; std::printf("FAIL %s\n",what); }
}
bool Near(float a,float b,float eps=1e-3f) { return std::fabs(a-b)<=eps*(std::fabs(b)+1.0f); }
bool Finite(const sh::Envelope& e) { return std::isfinite(e.life) && e.life>0.0f && e.life<120.0f && e.fadeOut>=0.0f; }
bool Ether(const float c[3]) { return Near(c[0],fx::kEther[0]) && Near(c[1],fx::kEther[1]) && Near(c[2],fx::kEther[2]); }
bool Edge(const float c[3]) { return Near(c[0],fx::kEdge[0]) && Near(c[1],fx::kEdge[1]) && Near(c[2],fx::kEdge[2]); }
rb::Hit HitOf(rb::Effect e,float radius) { return rb::Hit{{1.0f,2.0f,3.0f},radius,10.0f,rb::Arm::daybreak,e,0u}; }

void Hits() {
    Check(Near(fx::HitRuneRadius(HitOf(rb::Effect::slash,4.0f)),2.0f),"a plain hit: a small rune (half the hit)");
    Check(Near(fx::HitRuneRadius(HitOf(rb::Effect::smash,6.0f)),6.0f),"the shock wave: a ring as wide as its hit");
    Check(Near(fx::HitRuneRadius(HitOf(rb::Effect::burst,5.0f)),4.0f),"a burst: 0.8 of its hit");
    Check(fx::HitRuneRadius(HitOf(rb::Effect::iaido,5.0f))==0.0f,"the cleave's hits: no rune (its lines are its look)");
    const sh::RuneDisc d=fx::HitRune(HitOf(rb::Effect::slash,4.0f));
    Check(Ether(d.color) && Edge(d.core) && Finite(d.env),"a hit's rune: ether, whitish core, finite");
    Check(Near(d.center[1],2.0f),"a hit's rune: at the hit");
    const sh::RuneDisc g=fx::HitRune(HitOf(rb::Effect::smash,4.0f));
    Check(g.center[1]>2.0f && Near(g.normal[1],1.0f),"the shock wave: lying just above the ground");
    Check(Finite(fx::HitGlow(HitOf(rb::Effect::burst,4.0f)).env),"a hit's glow: finite");
}

void Slashes() {
    for(int stage=1;stage<=3;++stage) {
        const sh::Arc a=fx::SlashArc({0.0f,0.0f,0.0f},0.0f,stage);
        Check(Ether(a.color) && Edge(a.core) && Finite(a.env),"M1: a cut's arc, ether, finite");
        Check(std::isfinite(a.normal[0]) && std::isfinite(a.startDir[0]),"M1: a cut's frame finite");
    }
    Check(fx::SlashArc({},0.0f,1).sweep*fx::SlashArc({},0.0f,2).sweep<0.0f,"M1: stage 2 cuts the other way");
    Check(fx::SlashArc({},0.0f,3).radius>fx::SlashArc({},0.0f,1).radius,"M1: stage 3 is wide");
    rb::Strike s;s.arm=rb::Arm::daybreak;s.effect=rb::Effect::trail;s.from={0.0f,1.0f,0.0f};s.dir={0.0f,0.0f,1.0f};s.length=8.0f;
    const sh::Arc t=fx::TrailArc(s,0.0f);
    Check(Near(t.env.life,static_cast<float>(rb::kTrailDelay+rb::kTrailFrames)/60.0f),"M1: stage 3's trail stays its waves' time");
    Check(t.env.life>=0.5f,"M1: stage 3's trail lingers at least 0.5 s");
}

void Lance() {
    Check(rb::LanceLevel(0)==1 && rb::LanceLevel(rb::kLanceMin-1)==1,"M2: below the dash's charge: level 1");
    Check(rb::LanceLevel(rb::kLanceMin)==2 && rb::LanceLevel(rb::kLanceFull-1)==2,"M2: from kLanceMin: level 2");
    Check(rb::LanceLevel(rb::kLanceFull)==3,"M2: full: level 3");
    const rb::V3 look{0.0f,0.0f,1.0f},tip=fx::SpearTip({0.0f,0.0f,0.0f},look);
    Check(tip.z>1.0f && tip.y>1.0f,"M2: the tip in front at the hands");
    float last=0.0f;
    for(int level=1;level<=3;++level) {
        const sh::RuneDisc r=fx::ChargeRing(tip,look,0,level);
        Check(std::fabs(r.spin)>last,"M2: each level turns its rings faster");
        last=std::fabs(r.spin);
        Check(Finite(r.env) && Ether(r.color),"M2: a ring ether, finite");
    }
    Check(fx::ChargeRing(tip,look,1,2).spin*fx::ChargeRing(tip,look,0,2).spin<0.0f,"M2: the middle ring turns the other way");
    Check(fx::ChargeRing(tip,look,2,1).center[2]>fx::ChargeRing(tip,look,0,1).center[2],"M2: the rings out along the spear");
    Check(Finite(fx::DashRibbon().env) && fx::DashRibbon().persist>0.3f,"M2: the dash's long ribbon, finite");
}

void Smash() {
    const sh::RuneDisc d=fx::SmashRune({0.0f,0.0f,0.0f},6.0f);
    Check(d.radius>6.0f && Finite(d.env),"M4: the landing's huge rune circle");
    const sh::GroundCrack c=fx::SmashCrack({0.0f,0.0f,0.0f},6.0f);
    Check(c.radius>=6.0f && Near(c.glowLife,fx::kCrackGlow) && Finite(c.env) && c.env.life>c.glowLife,"M4: the cracks cool, then fade");
    Check(Ether(c.color),"M4: the cracks glow ether");
    Check(fx::MeteorCore({}).radius<0.8f && fx::MeteorTrail().radius<0.5f && d.intensity<2,
          "impact effects leave the pilot and target visible");
    Check(Finite(fx::MeteorCore({}).env) && Finite(fx::MeteorTrail().env),"M4: the meteor finite");
}

void Iaido() {
    const sh::RuneDisc dial=fx::StanceDial({0.0f,0.0f,0.0f});
    Check(Finite(dial.env) && Near(dial.revealTime,static_cast<float>(rb::kDialTicks*rb::kStanceTick)/60.0f),"M5: the dial sweeps in over the charge");
    const sh::Beam line=fx::CleaveLine({0.0f,1.0f,0.0f},{1.0f,0.0f,0.0f},20.0f);
    Check(Near(line.to[0],20.0f) && line.intensity>=10.0f && Finite(line.env),"M5: the cut's bright line along the cut");
    Check(line.env.life>static_cast<float>(fx::kCleaveHold)/60.0f,"M5: the line outlasts the hold");
    const sh::Beam view=fx::CleaveView({0.0f,1.5f,0.0f},{0.0f,0.0f,1.0f},0.0f);
    const float dz=(view.from[2]+view.to[2])*0.5f;
    Check(Near(dz,4.0f) && std::fabs(view.to[1]-view.from[1])>0.1f,"M5: the line across the view: in front, slanted");
    const sh::RuneDisc m=fx::MarkDial({0.0f,1.0f,0.0f},3);
    Check(m.env.life>static_cast<float>(fx::kMarkFrames)/60.0f && Finite(m.env),"M5: a mark's dial lasts to the burst");
    Check(m.seed!=fx::MarkDial({0.0f,1.0f,0.0f},4).seed,"M5: each mark its own glyphs");
}

void Shots() {
    const rb::V3 from{0.0f,0.0f,0.0f},dir{0.0f,0.0f,1.0f};
    Check(Near(fx::AlongHit(from,dir,100.0f,{0.5f,0.0f,30.0f},2.0f),30.0f),"R1: an enemy on the line: hit where it is");
    Check(Near(fx::AlongHit(from,dir,100.0f,{5.0f,0.0f,30.0f},2.0f),100.0f),"R1: off the line: the full range");
    Check(Near(fx::AlongHit(from,dir,100.0f,{0.0f,0.0f,-3.0f},2.0f),100.0f),"R1: behind: not hit");
    Check(Near(fx::AlongHit(from,dir,100.0f,{0.0f,0.0f,130.0f},2.0f),100.0f),"R1: beyond the range: not hit");
    Check(Near(fx::kShotRange,144.0f),"R1: the beam's range is the round's (12 x 12)");
    const sh::Beam b=fx::ShotBeam(from,{0.0f,0.0f,30.0f});
    Check(Ether(b.color) && Edge(b.core) && Finite(b.env),"R1: the beam ether, finite");
    const sh::RuneDisc i=fx::ImpactRune({0.0f,0.0f,30.0f},dir);
    Check(Near(i.env.life,1.0f),"R1: the rune left where it hit stays 1 s");
    Check(Finite(fx::MuzzleRune(from,dir).env),"R1: the muzzle rune finite");
    const sh::Ribbon t=fx::FireflyTrail(1.0f);
    Check(Finite(t.env) && Edge(t.color)==false,"R2: the firefly trail finite");
    for(int k=0;k<fx::kFireflyDots;++k) {
        const sh::GlowSphere g=fx::FireflyDot({10.0f,0.0f,10.0f},k);
        Check(Finite(g.env) && std::fabs(g.center[0]-10.0f)<=1.0f,"R2: a dot near its end, finite");
    }
}

void Steps() {
    const sh::RuneDisc up=fx::StepRune(rb::Cue::takeoff,{0.0f,0.0f,0.0f},{0.0f,0.0f,1.0f});
    Check(Near(up.normal[1],1.0f) && up.center[1]<0.5f,"rune step: the takeoff's circle flat under the feet");
    const sh::RuneDisc air=fx::StepRune(rb::Cue::step,{0.0f,0.0f,0.0f},{0.0f,0.0f,10.0f});
    Check(Near(air.normal[2],1.0f) && air.center[2]<0.0f && air.center[1]>1.0f,"rune step: in the air, upright behind the back");
    Check(Finite(up.env) && Finite(air.env) && Ether(up.color),"rune step: ether, finite");
}
}  // namespace

// Every ether rune circle's lines one fraction of its radius, fine enough for the pattern to read (gpufx_shapes.h
// kRuneLineMost; 2026-11-30 「法阵特效的描边是不是太宽了……特别是这个法阵小」): the small ones no wider than the large.
void Lines() {
    Check(fx::kRuneLine>0.0f && fx::kRuneLine<=sh::kRuneLineMost,"the ether line within the pattern's widest");
    const rb::V3 o{0.0f,0.0f,0.0f},z{0.0f,0.0f,1.0f};
    const sh::RuneDisc small[]={fx::HitRune(HitOf(rb::Effect::slash,1.0f)),fx::HitRune(HitOf(rb::Effect::smash,4.0f)),
                                fx::HitRune(HitOf(rb::Effect::burst,3.0f)),fx::ChargeRing(o,z,0,3),fx::StanceDial(o),
                                fx::MarkDial(o,0),fx::MuzzleRune(o,z),fx::ImpactRune(o,z),
                                fx::StepRune(rb::Cue::takeoff,o,z),fx::StepRune(rb::Cue::step,o,z)};
    for(const sh::RuneDisc& d:small)
        Check(Near(d.lineWidth,fx::kRuneLine) && d.radius<8.0f,"a small ether circle: the ether line (as fine as a large one's)");
    const sh::RuneDisc big=fx::SmashRune(o,6.0f);
    Check(big.lineWidth>0.0f && big.lineWidth<=fx::kRuneLine,"M4's landing circle: no wider");
}

int main() {
    Hits();Slashes();Lance();Smash();Iaido();Shots();Steps();Lines();
    std::printf("runeblade_fx: %d checks, %d failed\n",checks,failed);
    return failed ? 1 : 0;
}
