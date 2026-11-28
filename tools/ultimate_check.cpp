// The ultimate strike's show without the game (src/ultimate_plan.h as the plugin replays it; docs/plan-2026-10-19-ultimate.md):
//  - the timeline: the phases in order, each frame in exactly one, every ring inside the cannon phase;
//  - the replay: the same seed gives the same bolts, rings and fires on any frame whatever was replayed before it (a late
//    joiner starts mid-show), another seed another storm;
//  - the area: every bolt and fire lands inside it, the rings reach its edge, each ring closed (its blasts touch);
//  - the rays from the circles: the aims leave the sky circles' rims (on their height) onto the edge and close in on the
//    centre, growing; the bolts leave the lowest sky circle's disc; the gather's rays are only in the gather, the bolts stop;
//  - the shock waves: each runs out before the show ends, the great one past the area's edge with the last ring;
//  - the load: bolts a frame and objects alive at once (a bolt's rounds live kBoltFrames) printed, under a ceiling;
//  - the looks (LooksAt): each on its burst, the frame's list room enough, all within the show (no count, size or light
//    cap: the maintainer, 2026-11-28, 「加的特效预算上限（烟火 ≤12、光 ≤5）删掉」); and the damage dealt (the rounds and
//    their shares) the same as before the looks were reworked (2026-10-31);
//  - the rune column (src/ultimate_runes.h, Small Magic's "Explosion" look): the layers stack up from the ground in order
//    (each higher one larger and brighter, its own colour, turn and glyphs), whole before the gather, drawn together by it,
//    crashing down in the slam onto the impact with the sky circles; the pillar is the main beam's; the impact's flash, the
//    waves' rune rings, the seal and the crater in their time.
//
//   cmake --build build --target ultimate_check && build\ultimate_check.exe        exit code 0: every check passed
#include "../src/ultimate_plan.h"
#include "../src/ultimate_runes.h"
#include <cmath>
#include <cstdio>

namespace {
using namespace crew::ultimate;
int failures=0;
void Check(bool ok,const char* what) {
    std::printf("%s  %s\n",ok ? "ok  " : "FAIL",what);
    if(!ok)++failures;
}

void TimelineChecks() {
    bool ordered=true;
    Phase last=Phase::charge;
    for(int f=0;f<=kAfterEnd;++f) {
        const Phase p=PhaseAt(f);
        if(static_cast<int>(p)<static_cast<int>(last) || static_cast<int>(p)>static_cast<int>(last)+1)ordered=false;
        last=p;
    }
    Check(ordered && PhaseAt(0)==Phase::charge && PhaseAt(kAfterEnd)==Phase::over,"phases come in order, one after another");
    int rings=0,lastRing=-1;
    for(int f=0;f<kCannonEnd-kStormEnd;++f) {
        const int k=RingAt(f);
        if(k<0)continue;
        if(k!=lastRing+1)rings=-1000;
        lastRing=k;++rings;
    }
    Check(rings==kRings,"every ring goes off once, in order, inside the cannon phase");
    Check(kSkyBackAt>=kCannonEnd && kSkyBackAt+static_cast<int>(kSkyBackSec*kFps)<=kAfterEnd,"the sky is back before the show ends");
}

bool SameBolts(std::uint64_t a,std::uint64_t b,int frame) {
    Bolt x[kMaxBoltsAFrame],y[kMaxBoltsAFrame];
    const int n=BoltsAt(a,frame,x),m=BoltsAt(b,frame,y);
    if(n!=m)return false;
    for(int k=0;k<n;++k)
        if(x[k].at[0]!=y[k].at[0] || x[k].at[1]!=y[k].at[1] || x[k].from[0]!=y[k].from[0])return false;
    return true;
}

void ReplayChecks() {
    constexpr std::uint64_t seed=0x1234ABCDull;
    bool same=true,differs=false;
    for(int f=0;f<kStormEnd-kChargeEnd;++f) {
        same=same && SameBolts(seed,seed,f);
        differs=differs || !SameBolts(seed,seed+1,f);
    }
    // backwards: a frame's bolts never depend on the frames replayed before it
    Bolt late[kMaxBoltsAFrame],early[kMaxBoltsAFrame];
    const int nl=BoltsAt(seed,200,late);
    for(int f=0;f<200;++f){Bolt tmp[kMaxBoltsAFrame];BoltsAt(seed,f,tmp);}
    const int ne=BoltsAt(seed,200,early);
    same=same && nl==ne && (nl==0 || late[0].at[0]==early[0].at[0]);
    Check(same,"one seed, one storm: every frame's bolts the same, whatever was replayed before");
    Check(differs,"another seed, another storm");
    float a[2],b[2];
    Check(FireAt(seed,kFireEvery,a) && FireAt(seed,kFireEvery,b) && a[0]==b[0] && a[1]==b[1],"the fires replay too");
    Check(RingOf(5,seed).phase==RingOf(5,seed).phase && RingOf(5,seed).phase!=RingOf(5,seed+7).phase,"the rings' turn replays");
}

void AreaChecks() {
    bool inside=true;
    int most=0,total=0,alive=0,peak=0;
    int window[kBoltFrames]{};
    for(std::uint64_t seed=1;seed<=20;++seed) {
        for(int f=0;f<kStormEnd-kChargeEnd;++f) {
            Bolt b[kMaxBoltsAFrame];
            const int n=BoltsAt(seed,f,b);
            for(int k=0;k<n;++k) {
                if(std::hypot(b[k].at[0],b[k].at[1])>BoltReach(f)+1e-3f)inside=false;
                const float fromR=std::hypot(b[k].from[0],b[k].from[1]);
                if(std::hypot(b[k].at[0],b[k].at[1])>kRadius+1e-3f ||
                   fromR>kRadius*kBoltFrom+kBoltLean+1e-3f || fromR>kModelRadius[static_cast<int>(CircleModel::sky)]*(1.0f-kSqueeze))
                    inside=false;
            }
            if(n>most)most=n;
            total+=n;
            alive+=n-window[f%kBoltFrames];window[f%kBoltFrames]=n;
            if(alive>peak)peak=alive;
        }
        for(int f=0;f<kAfterEnd-kCannonEnd;++f) {
            float at[2];
            if(FireAt(seed,f,at) && std::hypot(at[0],at[1])>kRadius)inside=false;
        }
    }
    Check(inside,"every bolt and fire lands in the area (a bolt in the disc spreading from the centre), every bolt leaves the lowest sky circle's disc (drawn in or not)");
    char line[200];
    std::snprintf(line,sizeof(line),"the storm: %.0f bolts on average, at most %d a frame, at most %d bolt beams alive at once",
                  total/20.0,most,peak);
    Check(most<=kMaxBoltsAFrame && peak<=kMaxBoltsAFrame*kBoltFrames,line);
    const Ring edge=RingOf(kRings-1,1);
    Check(std::fabs(edge.radius-kRadius)<1e-3f && RingOf(0,1).radius==0.0f && RingOf(0,1).count==1,"the rings run from the centre to the edge");
    bool closed=true;
    int blasts=0;
    for(int k=1;k<kRings;++k) {
        const Ring r=RingOf(k,1);
        blasts+=r.count;
        if(2.0f*kPi*r.radius/r.count>2.0f*kRingBlast)closed=false;   // neighbours' blasts overlap: a closed wall
    }
    std::snprintf(line,sizeof(line),"every ring a closed wall of %0.f m blasts (%d blasts in all)",kRingBlast,blasts+1);
    Check(closed,line);
}

void AimChecks() {
    bool ok=true,fromCircle=true;
    for(int i=0;i<kAims;++i) {
        const int start=AimStart(i);
        ok=ok && !AimAt(i,start-1).shown && AimAt(i,start).shown && !AimAt(i,kChargeEnd).shown;
        const Aim s=AimAt(i,start),e=AimAt(i,kChargeEnd-1);
        ok=ok && std::fabs(std::hypot(s.at[0],s.at[1])-kRadius)<1e-2f && std::hypot(e.at[0],e.at[1])<1.0f && s.size<e.size;
        float last=1e9f;
        for(int f=start;f<kChargeEnd;f+=10) {
            const Aim a=AimAt(i,f);
            const float r=std::hypot(a.at[0],a.at[1]);
            ok=ok && r<=last+1e-3f;
            last=r;
            const int c=kSkyLow+i%3;
            const CirclePose p=CircleAt(c,f);
            const float rim=kModelRadius[static_cast<int>(CircleModel::sky)]*p.scale*kAimRim;
            fromCircle=fromCircle && p.shown && std::fabs(std::hypot(a.from[0],a.from[2])-rim)<1e-2f &&
                       std::fabs(a.from[1]-p.lift)<1e-3f;
        }
    }
    Check(ok,"each aim beam comes out once its circle is open, onto the edge, closing in on the centre, growing");
    Check(fromCircle,"every aim beam leaves its sky circle's rune band, at the circle's height, turning with it");
    Check(BeamScale(0)>0.0f && BeamScale(kBeamGrow)==1.0f && BeamScale(kCannonEnd-kStormEnd)==0.0f &&
          BeamScale(kCannonEnd-kStormEnd-1)<0.1f,"the main beam grows in and thins away");
}
void GatherChecks() {
    bool only=true,sized=true;
    for(int k=0;k<kGatherRays;++k) {
        only=only && !GatherAt(k,kGatherAt-1).shown && GatherAt(k,kGatherAt).shown && !GatherAt(k,kStormEnd).shown;
        only=only && GatherAt(k,kSlamAt-1).shown && !GatherAt(k,kSlamAt).shown;
        sized=sized && GatherAt(k,kSlamAt-1).size>GatherAt(k,kGatherAt).size && CircleAt(GatherAt(k,kGatherAt).circle,kGatherAt).shown;
    }
    Check(only && sized,"the gather's rays: only in the gather before the slam, from circles that are there, growing");
    bool room=true;   // every ray longer than a pulse (the ground's plane up to kPlaneMost over the centre), its pulses ending on the centre
    for(int f=kGatherAt;f<kSlamAt;++f)
        for(int k=0;k<kGatherRays;++k) {
            const GatherRay g=GatherAt(k,f);
            float p[3];
            CirclePoint(g.circle,f,kGatherRim,g.angle,p);
            const float lift=kCircles[g.circle].sky ? p[1] : p[1]+kPlaneMost;
            const float d=std::hypot(std::hypot(p[0],p[2]),CircleAt(kSkyTop,f).lift-lift);
            room=room && d>kGatherReach+20.0f && g.slide>=0.0f && g.slide<1.0f;
        }
    Check(room,"every gather ray is longer than a pulse: each pulse runs from the rim and ends on the top circle's centre");
    int late=0;
    for(std::uint64_t seed=1;seed<=20;++seed)
        for(int f=kGatherAt-kChargeEnd+kBoltCalm;f<kStormEnd-kChargeEnd;++f){Bolt b[kMaxBoltsAFrame];late+=BoltsAt(seed,f,b);}
    Check(late==0,"the bolts have stopped for the gather's quiet");
    bool in=true;
    for(int i=0;i<kCircleCount;++i)
        in=in && CircleAt(i,kStormEnd-1).scale<CircleAt(i,kGatherAt-1).scale*(1.0f-kSqueeze*0.9f);
    Check(in,"every circle is drawn in by the gather");
}
void WaveChecks() {
    bool ends=true,grows=true;
    for(int w=0;w<kWaveCount;++w) {
        ends=ends && kWaves[w].at+WaveFrames(w)<=kAfterEnd && !WaveAt(w,kWaves[w].at-1).shown && WaveAt(w,kWaves[w].at).shown &&
             !WaveAt(w,kWaves[w].at+WaveFrames(w)).shown;
        grows=grows && WaveAt(w,kWaves[w].at+WaveFrames(w)-1).radius>WaveAt(w,kWaves[w].at+10).radius;
    }
    Check(ends && grows,"every shock wave runs out from the centre and is gone before the show ends");
    const WaveSpec& g=kWaves[kGreatWave];
    Check(g.at==kLastRing && g.reach>kRadius+kRingBlast,"the great shock wave goes with the last ring, out past the area's edge");
}
// The bursts (BurstsAt): the one list of every blast the show puts on the ground, as seen and as dealt (the user,
// 2026-10-25: 「天罚的伤害和实际落点是不是不一样啊，感觉外面的闪电爆炸没伤害」).
void BurstChecks() {
    bool bolts=true,rings=true,waves=true,dealt=true,fits=true,replay=true;
    int most=0,seen=0;
    for(std::uint64_t seed=1;seed<=8;++seed)
        for(int f=0;f<kAfterEnd;++f) {
            Burst b[kMaxBurstsAFrame+16],again[kMaxBurstsAFrame+16];
            const int n=BurstsAt(seed,f,b,kMaxBurstsAFrame+16);
            fits=fits && n<=kMaxBurstsAFrame;
            if(n>most)most=n;
            seen+=n;
            replay=replay && BurstsAt(seed,f,again,kMaxBurstsAFrame+16)==n;
            for(int k=0;k<n;++k) {
                // every burst deals damage over exactly the radius its round's charge bursts with
                dealt=dealt && b[k].share>0.0f && b[k].radius==BurstRadius(b[k].kind) && b[k].radius>0.0f;
                replay=replay && again[k].at[0]==b[k].at[0] && again[k].at[1]==b[k].at[1];
            }
            // the storm's bursts are its bolts' landings, one for one, at the same point
            Bolt bolt[kMaxBoltsAFrame];
            const int nb=PhaseAt(f)==Phase::storm ? BoltsAt(seed,f-kChargeEnd,bolt) : 0;
            int sparks=0;
            for(int k=0;k<n;++k)if(b[k].kind==BurstKind::spark) {
                bolts=bolts && sparks<nb && b[k].at[0]==bolt[sparks].at[0] && b[k].at[1]==bolt[sparks].at[1];
                ++sparks;
            }
            bolts=bolts && sparks==nb;
            // a ring's bursts are its blasts round it
            const int ring=PhaseAt(f)==Phase::cannon ? RingAt(f-kStormEnd) : -1;
            int blasts=0;
            for(int k=0;k<n;++k)if(b[k].kind==BurstKind::blast) {
                ++blasts;
                rings=rings && ring>=0 && std::fabs(std::hypot(b[k].at[0],b[k].at[1])-RingOf(ring,seed).radius)<1e-2f;
            }
            rings=rings && blasts==(ring>=0 ? RingOf(ring,seed).count : 0);
            // a wave's bursts are on a ground wave's front, never past kWaveBurstReach
            for(int k=0;k<n;++k)if(b[k].kind==BurstKind::wave) {
                const float r=std::hypot(b[k].at[0],b[k].at[1]);
                bool on=false;
                for(int w=0;w<kWaveCount;++w) {
                    const WavePose p=WaveAt(w,f);
                    on=on || (p.shown && !kWaves[w].sky && std::fabs(p.radius-r)<1e-2f);
                }
                waves=waves && on && r<=kWaveBurstReach+1e-3f;
            }
        }
    // each ground wave's front bursts on every kWaveEvery-th frame until kWaveBurstReach: no front seen without its bursts
    bool fronts=true;
    for(int w=0;w<kWaveCount;++w) {
        if(kWaves[w].sky)continue;
        for(int f=kWaves[w].at;f<kWaves[w].at+WaveFrames(w);f+=kWaveEvery) {
            float r;
            fronts=fronts && (WaveBursts(w,f,&r) || WaveAt(w,f).radius>kWaveBurstReach);
        }
    }
    char line[200];
    std::snprintf(line,sizeof(line),"every burst fits the frame's list (at most %d a frame, %d over 8 shows)",most,seen);
    Check(fits,line);
    Check(dealt,"every burst seen deals damage over its round's own blast radius");
    Check(bolts,"the storm's bursts are its bolts' landings, one for one, at the same points");
    Check(rings,"the cannon's bursts are each ring's blasts, round its radius");
    Check(waves && fronts,"the ground shock waves burst along their fronts out to kWaveBurstReach, and only there");
    Check(replay,"one seed, the same bursts on every machine");
}
// The looks (LooksAt) of whole shows, as src/ultimate.cpp draws them on top of the bursts' rounds: no caps on them (the
// maintainer, 2026-11-28: 「加的特效预算上限（烟火 ≤12、光 ≤5）删掉」), only that each is a real one in its time.
void LookChecks() {
    bool fits=true,linked=true,real=true;
    int most=0,lastFire=-1,lastLightEnd=-1;
    for(std::uint64_t seed=1;seed<=8;++seed)
        for(int f=0;f<kAfterEnd;++f) {
            Burst b[kMaxBurstsAFrame];
            const int nb=BurstsAt(seed,f,b,kMaxBurstsAFrame);
            Look l[kMaxLooksAFrame+16];
            const int n=LooksAt(seed,f,b,nb,l,kMaxLooksAFrame+16);
            fits=fits && n<=kMaxLooksAFrame;
            if(n>most)most=n;
            for(int k=0;k<n;++k) {
                const Look& x=l[k];
                // a burst's look is on its burst: a ring blast's explosion, the great wave's dust
                if(x.burst>=0)linked=linked && x.burst<nb && x.at[0]==b[x.burst].at[0] && x.at[1]==b[x.burst].at[1] &&
                                     (x.kind==LookKind::explosion ? b[x.burst].kind==BurstKind::blast :
                                      x.kind==LookKind::smoke && b[x.burst].kind==BurstKind::wave && b[x.burst].great);
                else linked=linked && x.kind!=LookKind::explosion;   // every explosion is a blast's
                real=real && x.size>0.0f;
                if(x.kind==LookKind::blaze)lastFire=f>lastFire ? f : lastFire;
                if(x.kind==LookKind::light) {
                    real=real && x.frames>=1;
                    lastLightEnd=f+x.frames>lastLightEnd ? f+x.frames : lastLightEnd;
                }
            }
        }
    char line[200];
    std::snprintf(line,sizeof(line),"a show's looks fit the frame's list (at most %d a frame, of %d)",most,kMaxLooksAFrame);
    Check(fits,line);
    Check(linked,"every burst's look is on its burst (a ring blast's explosion, the great wave's dust); no explosion of its own");
    Check(real,"every look has a size, every light a life");
    Check(lastFire>=0 && lastFire<kCannonEnd+kFireFor && lastLightEnd<=kAfterEnd,
          "the after's fires start in its first seconds, every light is out by the show's end");
    Check(kSkyBackAt+static_cast<int>(kSkyBackSec*kFps)<=kCannonEnd+5*kFps,"the sky is back within 5 s of the cannon's end");
}
// The damage dealt (the user's 「伤害」 unchanged by the looks, the rune column's 2026-11-28 rework too): every bolt's
// share, every burst's, the main beam's and its core's, a show's whole as a share of the weapon's damage, and the bursts by
// kind: as they were before the looks were reworked (2026-10-31, the plan before LooksAt: seeds 1 .. 8).
void DamageChecks() {
    constexpr int kBefore[8]={994,1006,994,1024,1007,1002,1013,1019};   // bolts (and as many spark bursts)
    constexpr double kShareBefore[8]={676.26,682.26,676.26,691.26,682.76,680.26,685.76,688.76};
    bool same=true;
    for(std::uint64_t seed=1;seed<=8;++seed) {
        int bolts=0,sparks=0,blasts=0,waves=0;
        double share=kBeamShare+kCoreShare;
        for(int f=0;f<kAfterEnd;++f) {
            Bolt b[kMaxBoltsAFrame];
            if(PhaseAt(f)==Phase::storm){const int n=BoltsAt(seed,f-kChargeEnd,b);bolts+=n;share+=n*kBoltShare;}
            Burst u[kMaxBurstsAFrame];
            const int n=BurstsAt(seed,f,u,kMaxBurstsAFrame);
            for(int k=0;k<n;++k) {
                share+=u[k].share;
                (u[k].kind==BurstKind::spark ? sparks : u[k].kind==BurstKind::blast ? blasts : waves)+=1;
            }
        }
        same=same && bolts==kBefore[seed-1] && sparks==bolts && blasts==148 && waves==624 &&
             std::fabs(share-kShareBefore[seed-1])<1e-3;
    }
    Check(same,"the damage as before the looks' rework: every bolt, spark, ring blast and wave burst, their shares' sum");
}
void CircleChecks() {
    bool inCharge=true,gone=true,bounded=true,smooth=true,shownWhole=true;
    for(int i=0;i<kCircleCount;++i) {
        const CircleSpec& c=kCircles[i];
        inCharge=inCharge && c.appear>=0 && c.appear+kCircleOpen<=kChargeEnd;
        gone=gone && !CircleAt(i,kAfterEnd-1).shown && !CircleAt(i,c.appear-1).shown && CircleAt(i,c.appear).shown;
        float lastAngle=CircleAt(i,c.appear).angle;
        for(int f=c.appear;f<kAfterEnd;++f) {
            const CirclePose p=CircleAt(i,f);
            if(!p.shown) {
                shownWhole=shownWhole && f>=CircleGoneAt(i);
                continue;
            }
            bounded=bounded && p.scale>0.0f && p.scale<=c.size*kPlaneReach && p.lift>=0.0f && p.lift<=c.lift+1e-3f;
            smooth=smooth && std::fabs(p.angle-lastAngle)<0.25f;   // never more than ~14 degrees a frame
            lastAngle=p.angle;
        }
    }
    Check(inCharge,"every circle opens out within the charge");
    Check(gone && shownWhole,"every circle is there from its frame until it has closed, and gone before the show ends");
    bool slam=true;   // the sky circles come down with the column: whole until the slam, landing on the impact, gone then
    for(int i=kSkyLow;i<=kSkyTop;++i) {
        slam=slam && CircleAt(i,kSlamAt-1).lift>=kCircles[i].lift-1e-3f && CircleAt(i,kStormEnd-1).lift<kCircles[i].lift*0.1f &&
             !CircleAt(i,kStormEnd).shown && CircleGoneAt(i)==kStormEnd;
        for(int f=kSlamAt+1;f<kStormEnd;++f)slam=slam && CircleAt(i,f).lift<CircleAt(i,f-1).lift;
    }
    for(int i=0;i<kGroundCircles;++i)slam=slam && CircleAt(i,kStormEnd).shown && CircleGoneAt(i)<=kAfterEnd;
    Check(slam,"the sky circles crash down in the slam and are gone on the impact; the ground's stay until they close");
    Check(bounded,"no circle grows past kPlaneReach of its size (the open's overshoot: its plane is clear of the ground that far) or rises past its height");
    Check(smooth,"the circles turn without jumps, the phases' paces joined");
    Check(std::fabs(SpinTime(kChargeEnd)-kChargeEnd/static_cast<float>(kFps))<1e-3f &&
          SpinTime(kStormEnd)>SpinTime(kChargeEnd),"the turn's time adds up phase by phase");
}
}  // namespace

// The rune column (ultimate_runes.h).
void RuneChecks() {
    bool order=true,grows=true,apart=true;
    for(int i=0;i<kLayers;++i) {
        order=order && !LayerAt(i,LayerAppear(i)-1).shown && LayerAt(i,LayerAppear(i)).shown && !LayerAt(i,kStormEnd).shown;
        if(i>0) {
            order=order && LayerAppear(i)>LayerAppear(i-1);
            grows=grows && LayerLift(i)>LayerLift(i-1) && LayerRadius(i)>LayerRadius(i-1) && LayerIntensity(i)>LayerIntensity(i-1);
        }
        for(int j=0;j<i;++j) {
            const float* a=kLayerColor[i];const float* b=kLayerColor[j];
            apart=apart && (a[0]!=b[0] || a[1]!=b[1] || a[2]!=b[2]) && std::fabs(kLayerSpin[i])!=std::fabs(kLayerSpin[j]) &&
                  LayerSeed(1,i)!=LayerSeed(1,j);
        }
        if(i>0)apart=apart && (kLayerSpin[i]>0.0f)!=(kLayerSpin[i-1]>0.0f);
    }
    Check(order,"the layers stack up one after another from the ground, each there until the impact");
    Check(grows,"each layer higher than the one below, larger and brighter");
    Check(apart,"every layer its own colour, turn (the next the other way round) and glyphs");
    // a new layer rises from the stack's top to its place, never below the one under it
    bool stacks=true;
    for(int i=1;i<kLayers;++i) {
        const int a=LayerAppear(i);
        stacks=stacks && std::fabs(LayerAt(i,a).lift-LayerAt(i-1,a).lift)<1e-2f;
        for(int f=a;f<kSlamAt;++f)stacks=stacks && LayerAt(i,f).lift>=LayerAt(i-1,f).lift-1e-3f;
    }
    Check(stacks,"each new layer rises from the stack's top, none ever under the one below");
    bool whole=true;
    for(int i=0;i<kLayers;++i) {
        const LayerPose p=LayerAt(i,kGatherAt-1);
        whole=whole && p.shown && std::fabs(p.lift-LayerLift(i))<1e-2f && std::fabs(p.radius-LayerRadius(i))<1e-2f && p.glow>0.8f;
    }
    Check(whole,"the column is whole and lit before the gather");
    bool drawn=true;
    const float spanBefore=LayerAt(kLayers-1,kGatherAt).lift-LayerAt(0,kGatherAt).lift;
    const float spanAfter=LayerAt(kLayers-1,kSlamAt).lift-LayerAt(0,kSlamAt).lift;
    for(int i=0;i<kLayers;++i)
        drawn=drawn && LayerAt(i,kSlamAt).radius<LayerAt(i,kGatherAt).radius && LayerAt(i,kSlamAt).glow>LayerAt(i,kGatherAt).glow;
    Check(drawn && spanAfter<spanBefore*(1.0f-kGatherDraw*0.9f),"the gather draws the column together: closer, smaller, brighter");
    bool falls=true;
    for(int i=0;i<kLayers;++i) {
        for(int f=kSlamAt+1;f<kStormEnd;++f)falls=falls && LayerAt(i,f).lift<LayerAt(i,f-1).lift;
        falls=falls && LayerAt(i,kStormEnd-1).lift<LayerHeightAt(i,kSlamAt)*0.1f;
    }
    // accelerating: the last frame's drop larger than the first's
    const float first=LayerAt(kLayers-1,kSlamAt).lift-LayerAt(kLayers-1,kSlamAt+1).lift;
    const float last=LayerAt(kLayers-1,kStormEnd-2).lift-LayerAt(kLayers-1,kStormEnd-1).lift;
    Check(falls && last>4.0f*first,"the slam takes the whole column down, accelerating, every layer landing on the impact");
    bool axis=AxisAt(kGatherAt).shown && !AxisAt(kGatherAt-1).shown && !AxisAt(kStormEnd).shown && AxisAt(kSlamAt).from>kColumnTop;
    Check(axis,"the axis beam through the gathering column, the slam's from the sky");
    Check(PillarAt(kStormEnd)>0.0f && PillarAt(kStormEnd+kBeamGrow)==kPillarRadius && PillarAt(kStormEnd-1)==0.0f &&
          PillarAt(kCannonEnd)==0.0f,"the pillar is the main beam's: from the impact, its size, gone with it");
    Check(!ImpactAt(kStormEnd-1).shown && ImpactAt(kStormEnd).shown && ImpactAt(kStormEnd+kImpactFrames/2).radius>ImpactAt(kStormEnd+1).radius &&
          !ImpactAt(kStormEnd+kImpactFrames).shown,"the impact's flash on the cannon's first frame, swelling and gone");
    bool rings=true;
    for(int w=0;w<kWaveCount;++w)
        rings=rings && WaveRuneGlow(w,kWaves[w].at)>WaveRuneGlow(w,kWaves[w].at+WaveFrames(w)/2) &&
              WaveRuneGlow(w,kWaves[w].at-1)==0.0f && WaveRuneGlow(w,kWaves[w].at+WaveFrames(w))==0.0f;
    Check(rings,"a rune ring on every shock wave's front, fading as it runs out");
    Check(SealGlow(kStormEnd-1)==0.0f && SealGlow(kStormEnd)>SealGlow(kCannonEnd) && SealGlow(kAfterEnd)==0.0f &&
          CraterLifeAt(kStormEnd-1)==0.0f && CraterLifeAt(kStormEnd)==kCraterLife && CraterLifeAt(kAfterEnd)>kCraterHeat,
          "the seal burnt in from the impact to the show's end; the crater made on it, outliving the show");
}

int main() {
    TimelineChecks();
    ReplayChecks();
    AreaChecks();
    AimChecks();
    GatherChecks();
    WaveChecks();
    BurstChecks();
    LookChecks();
    DamageChecks();
    CircleChecks();
    RuneChecks();
    std::printf(failures ? "\n%d FAILED\n" : "\nall passed\n",failures);
    return failures ? 1 : 0;
}
