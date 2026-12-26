// src/blast_physics_logic.h offline: Kinney-Graham's free field against its published values, the table against the
// formulas, the Friedlander waveform (its impulse, its negative phase), Rankine-Hugoniot's wind and dynamic pressure,
// the yield a stock radius is, the damage calibration (the stock damage at half the stock radius), the push.
#include "../src/blast_physics_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}
bool Within(double v,double want,double rel) { return std::fabs(v-want)<=std::fabs(want)*rel; }
}  // namespace

int main() {
    using namespace crew::blast;
    // Kinney & Graham 1985 table 7.1 / eq. 7.2 (Ps / P0 at Z): Z 1 -> 9.96, Z 2 -> 2.05, Z 5 -> 0.289, Z 10 -> 0.0986.
    Check(Within(KgOverpressurePa(1.0)/kP0,9.96,0.01),"Ps(Z 1) = 9.96 P0");
    Check(Within(KgOverpressurePa(2.0)/kP0,2.05,0.01),"Ps(Z 2) = 2.05 P0");
    Check(Within(KgOverpressurePa(5.0)/kP0,0.289,0.01),"Ps(Z 5) = 0.289 P0");
    Check(Within(KgOverpressurePa(10.0)/kP0,0.0986,0.01),"Ps(Z 10) = 0.0986 P0");
    // The stock radius's Z is the 50 kPa contour (about: 55.6 kPa), and Ps falls with Z.
    Check(Within(KgOverpressurePa(kStockZ),55.6e3,0.02),"Ps(Z 3.6) about 55.6 kPa");
    for(double z=0.3;z<60.0;z*=1.1)Check(KgOverpressurePa(z*1.1)<KgOverpressurePa(z),"Ps falls with Z");
    // Impulse (eq. 7.3) and duration (eq. 7.5) at Z 1.8 (half the stock radius): 0.925 bar ms, 1.06 ms per kg^(1/3).
    Check(Within(KgImpulse(1.8),92.5,0.01),"i(Z 1.8) = 92.5 Pa s / kg^(1/3)");
    Check(Within(KgDuration(1.8),1.058e-3,0.01),"td(Z 1.8) = 1.06 ms / kg^(1/3)");

    // The table agrees with the formulas between its rows; the arrival grows with Z, slower than sound near, at sound far.
    const Table& t=Tables();
    for(double z=0.35;z<55.0;z*=1.07) {
        const ScaledWave w=t.At(z);
        Check(Within(w.ps,KgOverpressurePa(z),0.005),"table Ps = formula");
        Check(Within(w.impulse,KgImpulse(z),0.005),"table i = formula");
        Check(Within(w.td,KgDuration(z),0.005),"table td = formula");
        Check(t.At(z*1.07).ta>w.ta,"the arrival grows with Z");
    }
    {
        const double near=t.At(2.0).ta-t.At(1.0).ta,far=t.At(41.0).ta-t.At(40.0).ta;
        Check(near<1.0/kC0,"near the charge the shock outruns sound");
        Check(Within(far,1.0/kC0,0.02),"far out it travels at the speed of sound");
    }

    // The yield: W = (R0 / 3.6)^3; half the stock radius is Z 1.8 for every charge.
    Check(Within(YieldKg(3.6),1.0,1e-9) && Within(YieldKg(36.0),1000.0,1e-9),"W = (R0/3.6)^3");
    Check(Within(10.0*0.5/CubeRootYield(10.0),kCalibZ,1e-9),"half the stock radius is Z 1.8");

    // The Friedlander waveform: its positive impulse is Kinney-Graham's where the decay fits; it turns negative after td.
    {
        const Wave w=FreeField(5.0,10.0);   // R0 10 m (W 21 kg), at 5 m: Z 1.8
        Check(w && Within(w.ps,KgOverpressurePa(1.8),0.005),"Ps at Z 1.8");
        Check(Within(ImpulseTo(w,w.ta+w.td),w.impulse,0.01),"the positive phase carries the Kinney-Graham impulse");
        Check(Pressure(w,w.ta-1e-6)==0.0,"nothing before the arrival");
        Check(Within(Pressure(w,w.ta),w.ps,1e-9),"the peak at the arrival");
        Check(Pressure(w,w.ta+1.5*w.td)<0.0,"the negative phase after td");
        double least=0.0;
        for(int i=0;i<=400;++i)least=std::min(least,Pressure(w,w.ta+w.td*(1.0+3.0*i/400.0)));
        Check(least<0.0 && -least<0.14*w.ps,"the suction is a small part of the peak (b >= 1: at most e^-2)");
        Check(ImpulseTo(w,TailEnd(w))<ImpulseTo(w,w.ta+w.td),"the suction takes some impulse back");
    }
    // The far wave (Z 10): the decay is held at 1, the impulse a little short (documented), still positive.
    {
        const Wave w=FreeField(27.8,10.0);
        Check(Within(w.decay,kLeastDecay,1e-9),"far out b is held at its least");
        Check(ImpulseTo(w,w.ta+w.td)>0.6*w.impulse && ImpulseTo(w,w.ta+w.td)<w.impulse,"far impulse within a third");
    }

    // Rankine-Hugoniot: the wind and the dynamic pressure (gamma 1.4: at an overpressure of P0 the dynamic pressure is
    // 5/16 P0, the 14.7 psi -> 4.6 psi of the classic blast tables).
    Check(Within(DynamicPressure(kP0),0.3125*kP0,1e-9),"q(P0) = 5/16 P0");
    Check(Within(DynamicPressure(10.0e3),5.0*1e8/(2.0*(10.0e3+7.0*kP0)),1e-12),"q(10 kPa)");
    Check(DynamicPressure(-2.0e3)<0.0 && DynamicPressure(-2.0e3)>-20.0,"the suction's wind is back and weak (q of -2 kPa: ~14 Pa)");
    Check(Within(WindSpeed(kP0),5.0/7.0*kC0/std::sqrt(1.0+6.0/7.0),1e-9),"u(P0)");
    Check(Within(WindSpeed(1.0),1.0/(kRho0*kC0),0.01),"weak shock: u = P / (rho c)");
    Check(Within(ShockSpeed(0.0),kC0,1e-12) && ShockSpeed(kP0)>kC0,"the shock speed");
    // q = rho u^2 / 2 behind the shock: rho = rho0 U / (U - u).
    {
        const double p=2.0*kP0,u=WindSpeed(p),U=ShockSpeed(p),rho=kRho0*U/(U-u);
        Check(Within(DynamicPressure(p),0.5*rho*u*u,0.01),"q = rho u^2 / 2 with the shocked density");
    }

    // The damage calibration: in the free field at half the stock radius the stock damage, for every charge.
    for(double r0:{3.0,10.0,30.0,80.0}) {
        Check(Within(DamageRatio(FreeField(0.5*r0,r0),r0),1.0,1e-6),"stock damage at half the stock radius");
        Check(DamageRatio(FreeField(0.9*r0,r0),r0)<1.0,"less toward the edge");
        Check(DamageRatio(FreeField(0.9*r0,r0),r0)>0.2,"still a fair part at the edge");
        Check(DamageRatio(FreeField(0.0,r0),r0)<=kDamageMostRatio+1e-9 && DamageRatio(FreeField(0.1*r0,r0),r0)>1.0,
              "more near the centre, capped");
        Check(DamageRatio(Apply(FreeField(0.5*r0,r0),ShadowSample(0.5*r0,r0,Vec3{1,0,0})),r0)<0.6,"less behind cover");
    }

    // The cap near the centre: never past kDamageMostRatio times the stock damage, however close (the bare curve gives
    // about 26 times within 1 m); a small charge's centre, impulse-bound, may stay under it. Fragments add on their own.
    for(double r0:{2.0,10.0,40.0}) {
        for(double d=0.0;d<=0.5*r0;d+=0.01*r0) {
            const DamageParts p=BlastDamage(100.0,FreeField(d,r0),r0);
            Check(p.blast<=100.0*kDamageMostRatio+1e-9 && p.blast>0.0,"the blast damage near the centre stays under the cap");
        }
        const double centre=BlastDamage(100.0,FreeField(0.0,r0),r0).blast;
        Check(centre>100.0 && centre<=100.0*kDamageMostRatio+1e-9,"at the centre: more than stock, at most the cap");
    }
    {
        DamageParts p=BlastDamage(100.0,FreeField(5.0,10.0),10.0);
        Check(Within(TotalDamage(p),100.0,1e-6),"phase 1: the blast alone");
        p.fragments=40.0;
        Check(Within(TotalDamage(p),140.0,1e-6),"a fragment source adds on its own");
    }
    // The burst's whole damage on one target: blast and pieces together within kTotalMostRatio of the stock damage.
    {
        Check(kTotalMostRatio==1.4 && kDamageMostRatio==1.4,"the whole cap: 1.4x stock damage (2026-12-17)");
        const DamageParts both=TotalWithin(DamageParts{180.0,100.0},100.0,0.0);
        Check(Within(TotalDamage(both),140.0,1e-9) && Within(both.fragments,100.0,1e-9) && Within(both.blast,40.0,1e-9),
              "together over the cap: the pieces first, the blast the rest");
        const DamageParts under=TotalWithin(DamageParts{80.0,40.0},100.0,0.0);
        Check(Within(under.blast,80.0,1e-9) && Within(under.fragments,40.0,1e-9),"under the cap: as they are");
        // The pieces settled ahead of the shock (120 of them dealt): the shock later takes only the 20 left.
        const DamageParts ahead=TotalWithin(DamageParts{0.0,120.0},100.0,0.0);
        const DamageParts later=TotalWithin(DamageParts{200.0,0.0},100.0,ahead.fragments);
        Check(Within(ahead.fragments+TotalDamage(later),140.0,1e-9) && Within(later.blast,20.0,1e-9),
              "the pieces ahead count against the cap: the shock takes what is left");
        Check(TotalDamage(TotalWithin(DamageParts{200.0,0.0},100.0,250.0))==0.0,"the cap spent: nothing more");
        Check(TotalDamage(TotalWithin(DamageParts{50.0,50.0},0.0,0.0))==0.0,"no stock damage: none");
        // The blast alone at the centre (kDamageMostRatio) already reaches the whole cap: pieces with it add nothing.
        const DamageParts point=BlastDamage(100.0,FreeField(0.0,10.0),10.0);
        const DamageParts all=TotalWithin(DamageParts{point.blast,100.0},100.0,0.0);
        Check(TotalDamage(all)<=140.0+1e-9,"point-blank, blast and pieces: at most 1.4x the stock damage");
    }

    // The propagation sample: the free one keeps the wave, the shadow weakens and delays it; Apply keeps both scales.
    {
        const Wave free=FreeField(5.0,10.0);
        const PropagationSample s=FreeSample(5.0,10.0,Vec3{1,0,0});
        const Wave a=Apply(free,s);
        Check(Within(a.ps,free.ps,1e-6) && Within(a.impulse,free.impulse,1e-6) && Within(a.ta,free.ta,1e-6),"free sample");
        PropagationSample p=s;p.pressure_scale=0.5f;p.impulse_scale=0.25f;
        const Wave b=Apply(free,p);
        Check(Within(b.ps,0.5*free.ps,1e-6) && Within(b.ps*b.td,0.25*free.ps*free.td,1e-6),"scales on Ps and on Ps td");
        Check(ShadowSample(5.0,10.0,Vec3{}).arrival_s>s.arrival_s,"the shadow arrives later");
    }

    // The push: a man at half the radius of a 21 kg charge (266 kPa) is thrown a few m/s (the reflection on his front
    // and the drag); a 40 t tank under 1 m/s; split windows add up; nothing outside the wave; less further out.
    {
        const Wave w=FreeField(5.0,10.0);
        const Body man=HumanBody(100.0f);
        const double dv=PushDv(w,man,0.0,1.0);
        Check(dv>1.0 && dv<8.0,"a man thrown a few m/s at Z 1.8 of 21 kg");
        Check(Within(PushDv(w,man,0.0,w.ta+0.5*w.td)+PushDv(w,man,w.ta+0.5*w.td,1.0),dv,1e-3),"split windows add up");
        Check(PushDv(w,man,0.0,w.ta)==0.0 && PushDv(w,man,TailEnd(w),1.0)==0.0,"nothing outside [ta, ta + 4 td]");
        const double tank=PushDv(w,MassBody(40000.0f,true),0.0,1.0);
        Check(tank>0.0 && tank<0.2*dv && tank<1.0,"a 40 t tank barely moves");
        Check(PushDv(FreeField(9.0,10.0),man,0.0,1.0)<dv,"less further out");
    }
    // The insect table: an r 1.5 m giant ant about a tonne, a spider of the same span lighter, the areas below the disc.
    {
        const Body ant=InsectBody(Shape::ant,1.5f),spider=InsectBody(Shape::spider,1.5f),bee=InsectBody(Shape::flyer,1.0f);
        Check(ant.kg>800.0f && ant.kg<1400.0f,"giant ant r 1.5: about 1.1 t");
        Check(spider.kg<ant.kg && spider.kg>300.0f,"giant spider lighter than the ant of its span");
        Check(bee.kg>150.0f && bee.kg<400.0f,"a flyer of r 1: about 280 kg");
        Check(ant.area<3.15f*1.5f*1.5f && ant.area>1.0f,"the ant's silhouette");
        Check(MassBody(0.0f,false).kg==0.0f && PushDv(FreeField(5.0,10.0),Body{},0.0,1.0)==0.0,"no mass: no push");
    }
    // The cap on blast push, by kind, and the redesigned human biomechanical translation model.
    {
        Check(HumanBody(100.0f).push==PushClass::human && SoldierBody(80.0f).push==PushClass::human &&
              InsectBody(Shape::ant,1.5f).push==PushClass::insect &&
              MassBody(40000.0f,true).push==PushClass::vehicle && MassBody(80.0f,false).push==PushClass::body,"the kinds");
        Check(Within(kMostDvHuman,13.5,1e-9),"a man: saturated whole-body translation ceiling 13.5 m/s");
        Check(Within(kMostDvInsect,2.0*15.0,1e-9),"an insect: 2 R at R 15 m (slot 47)");
        Check(kMostDvVehicle<kMostDvHuman && kMostDvBody>kMostDvHuman,"vehicle < human < insect/body");
        Check(MostPushDv(PushClass::human)==kMostDvHuman && MostPushDv(PushClass::vehicle)==kMostDvVehicle,"by kind");
        // Shocked density satisfies exact Rankine-Hugoniot identity q = 0.5 * rho * u^2 (within ISA constant rounding).
        for(double p:{10.0e3,kP0,5.0*kP0,20.0*kP0}) {
            const double u=WindSpeed(p);
            Check(Within(0.5*ShockedDensity(p)*u*u,DynamicPressure(p),1e-4),"ShockedDensity matches DynamicPressure");
        }
        Check(ShockedDensity(-5.0e3)==kRho0,"ambient density in suction phase");

        // SoldierBody: heavy armour/exoskeleton increases density far more than silhouette (Fencer much harder to push than Ranger).
        const Body wd=SoldierBody(70.0f),ranger=SoldierBody(80.0f),fencer=SoldierBody(260.0f);
        Check(wd.dragArea>0.0f && ranger.dragArea>0.0f && fencer.dragArea>0.0f,"soldiers use tumbling/boundary-layer drag area");
        Check(EffectiveDragArea(ranger)<ranger.area && EffectiveDragArea(ranger)>0.4f,"tumbling drag area smaller than upright silhouette");
        Check((fencer.area/fencer.kg)<0.5f*(ranger.area/ranger.kg),"Fencer area/mass less than half of Ranger's");
        Check((wd.area/wd.kg)>(ranger.area/ranger.kg),"Wing Diver lighter per area than Ranger");

        // Relative-velocity drag: never accelerates a body past peak wind speed, and shrinks when already moving with the wind.
        {
            const Wave w=FreeField(5.0,10.0);
            const Body light=Body{0.05f,1.0f,1.2f,0.0f,PushClass::body,1.0f};
            const double uPk=WindSpeed(w.ps);
            const double dvLight=PushStepDv(w,light,0.0,w.ta,w.ta+w.td);
            Check(dvLight>0.0 && dvLight<=uPk+1e-3,"relative-velocity drag never accelerates past wind speed");
            const double dvRest=PushStepDv(w,ranger,0.0,w.ta,w.ta+w.td);
            const double dvMoving=PushStepDv(w,ranger,30.0,w.ta,w.ta+w.td);
            Check(dvRest>dvMoving && dvMoving>0.0,"already moving with the wind reduces drag impulse");
            const double dvFaster=PushStepDv(w,light,uPk+50.0,w.ta,w.ta+w.td);
            Check(dvFaster<0.0,"moving faster than the wind brakes the body in pure drag");
            Check(PeakPushDv(w,fencer)<0.55*PeakPushDv(w,ranger),"Fencer takes far less impulse than Ranger");
        }

        // Launch direction shaping: ground-level blasts produce low-angle tumbling arcs, not 45-60 deg mortar launches.
        {
            const Vec3 steep=ShapeHumanLaunchDir(Vec3{0.6f,0.8f,0.0f});
            Check(steep.y>=0.14f-1e-5f && steep.y<=0.30f+1e-5f && steep.x>0.9f,"steep ground blast flattened to low tumble angle");
            const Vec3 flat=ShapeHumanLaunchDir(Vec3{1.0f,0.0f,0.0f});
            Check(flat.y>=0.14f-1e-5f && flat.y<=0.30f+1e-5f,"horizontal ground blast gets modest lift off boots");
            const Vec3 over=ShapeHumanLaunchDir(Vec3{0.6f,-0.8f,0.0f});
            Check(over.y<=0.08f+1e-5f && over.y>=-0.25f-1e-5f,"overhead airburst pushes outward/downward, never skyward");
        }

        // 3-tier human biomechanical response: brace -> grounded horizontal shove -> soft-saturated low-angle knockdown.
        {
            const Vec3 dir{0.8f,0.6f,0.0f};
            const HumanPushPlan t0=PlanHumanPush(1.0,dir,true,false,false);
            Check(t0.tier==HumanTier::brace && !t0.requestKnockdown && t0.vel.x==0.0f && t0.slideVel.x==0.0f,"Tier 0: braced holds ground");

            const HumanPushPlan t1=PlanHumanPush(3.2,dir,true,false,false);
            Check(t1.tier==HumanTier::shove && !t1.requestKnockdown && t1.slideVel.y==0.0f &&
                  t1.slideVel.x>0.5f && t1.slideVel.x<=static_cast<float>(kHumanShoveMaxSpeed)+1e-5f,
                  "Tier 1 grounded: horizontal friction stagger, no knockdown");

            const HumanPushPlan t1Air=PlanHumanPush(3.2,dir,false,false,false);
            Check(t1Air.tier==HumanTier::shove && !t1Air.requestKnockdown && t1Air.vel.x>0.5f &&
                  t1Air.vel.x<=static_cast<float>(kHumanAirNudgeMax)+1e-5f && std::fabs(t1Air.vel.y)<=2.0f+1e-5f,
                  "Tier 1 airborne: bounded midair nudge");

            const HumanPushPlan t2=PlanHumanPush(12.0,dir,true,false,false);
            const double t2Spd=std::sqrt(t2.vel.x*t2.vel.x+t2.vel.y*t2.vel.y+t2.vel.z*t2.vel.z);
            Check(t2.tier==HumanTier::knockdown && t2.requestKnockdown &&
                  t2Spd>6.0 && t2Spd<=kMostDvHuman+1e-5 && t2.vel.y>0.5f && t2.vel.y<=static_cast<float>(kHumanMaxUpSpeed)+1e-5f,
                  "Tier 2: requests native ragdoll knockdown with bounded low-angle speed");

            // Even a massive R0=100m point-blank blast saturates cleanly (no orbital launches).
            const Wave huge=FreeField(15.0,100.0);
            const HumanPushPlan tHuge=PlanHumanPush(PeakPushDv(huge,ranger),Vec3{0.7f,0.7f,0.0f},true,false,false);
            const double hSpd=std::sqrt(tHuge.vel.x*tHuge.vel.x+tHuge.vel.y*tHuge.vel.y+tHuge.vel.z*tHuge.vel.z);
            Check(tHuge.tier==HumanTier::knockdown && hSpd<=kMostDvHuman+1e-4 && tHuge.vel.y<=static_cast<float>(kHumanMaxUpSpeed)+1e-4f,
                  "R0=100m close blast saturates cleanly within human bounds");
            // Ballistic air distance + ground tumble stays realistic (~10-13 m, never 50+ m).
            const double vh=std::sqrt(tHuge.vel.x*tHuge.vel.x+tHuge.vel.z*tHuge.vel.z);
            const double tAir=(tHuge.vel.y+std::sqrt(tHuge.vel.y*tHuge.vel.y+2.0*14.7*0.7))/14.7;
            Check(vh*tAir<12.0,"max airborne horizontal carry stays under 12 m");

            // Already downed ragdoll does not re-request knockdown and stays bounded.
            const HumanPushPlan downed=PlanHumanPush(8.0,dir,false,true,false);
            Check(downed.tier==HumanTier::knockdown && !downed.requestKnockdown && downed.vel.x>3.0f,"downed ragdoll pushed without re-request");
        }

        // Multi-blast target-velocity saturation: 10 overlapping blasts do not stack velocity.
        {
            Vec3 vel{0.0f,0.0f,0.0f};
            const HumanPushPlan hit=PlanHumanPush(25.0,Vec3{0.8f,0.6f,0.0f},true,false,false);
            for(int i=0;i<10;++i) {
                const Vec3 dv=BoundHumanBlastDv(vel,hit.vel);
                vel.x+=dv.x;vel.y+=dv.y;vel.z+=dv.z;
            }
            const double vh=std::sqrt(vel.x*vel.x+vel.z*vel.z);
            Check(vh<=kMostDvHuman+1e-4 && vel.y<=static_cast<float>(kHumanMaxUpSpeed)+1e-4f,
                  "10 overlapping blasts saturate within human speed ceiling");
            // Opposite blast brakes/reverses naturally.
            const Vec3 opp=BoundHumanBlastDv(vel,Vec3{-10.0f,2.0f,0.0f});
            Check(opp.x<-5.0f,"opposite blast brakes outward motion");
            // Pre-existing faster flight (e.g. 22 m/s Wing Diver) is not accelerated past 22 nor snapped down.
            const Vec3 fast{22.0f,0.0f,0.0f};
            const Vec3 nudge=BoundHumanBlastDv(fast,Vec3{3.0f,0.0f,0.0f},kHumanAirNudgeMax,2.0);
            Check(std::fabs(nudge.x)<1e-4f,"faster pre-existing flight in same direction is untouched by weaker nudge");
        }

        // Grounded slide merge and friction decay: total slide distance stays <= ~1.13 m.
        {
            Vec3 slide{};
            for(int i=0;i<5;++i)slide=MergeHumanSlide(slide,Vec3{4.0f,0.0f,0.0f});
            Check(slide.x<=static_cast<float>(kHumanShoveMaxSpeed)+1e-4f,"overlapping shoves saturate within max slide speed");
            double dist=0.0;
            for(int step=0;step<60;++step) {
                dist+=slide.x*(1.0/60.0);
                slide=DecayHumanSlide(slide,1.0/60.0);
            }
            Check(slide.x==0.0f && dist>0.5 && dist<1.3,"grounded stagger slides ~0.9-1.1 m and stops cleanly");
        }

        // CapPushDv and BoundTargetPushDv still bound per-burst and multi-burst non-human pushes.
        const Wave w=FreeField(1.0,30.0);
        const Body man=HumanBody(100.0f);
        Check(PushDv(w,man,0.0,1.0)>kMostDvHuman,"uncapped, a man at 1 m of a 30 m blast exceeds the cap");
        double given=0.0;
        float sum=0.0f;
        for(int i=0;i<200;++i) {
            const double t0=i*0.005,t1=t0+0.005;
            const Vec3 v=CapPushDv(Vec3{static_cast<float>(PushDv(w,man,t0,t1)),0.0f,0.0f},MostPushDv(man.push),&given);
            sum+=v.x;
        }
        Check(Within(sum,kMostDvHuman,1e-3) && Within(given,kMostDvHuman,1e-9),"capped: the burst's whole push is the cap");
        double g2=0.0;
        const Vec3 small=CapPushDv(Vec3{3.0f,4.0f,0.0f},kMostDvHuman,&g2);
        Check(small.x==3.0f && small.y==4.0f && Within(g2,5.0,1e-9),"under the cap: as it is");
        double g3=kMostDvHuman;
        const Vec3 none=CapPushDv(Vec3{3.0f,4.0f,0.0f},kMostDvHuman,&g3);
        Check(none.x==0.0f && none.y==0.0f,"the cap spent: nothing more");
        // Non-human multi-burst velocity bound.
        Vec3 antV{0.0f,0.0f,0.0f};
        for(int i=0;i<5;++i) {
            const Vec3 dv=BoundTargetPushDv(antV,Vec3{20.0f,0.0f,0.0f},kMostDvInsect);
            antV.x+=dv.x;antV.y+=dv.y;antV.z+=dv.z;
        }
        Check(Within(antV.x,kMostDvInsect,1e-4),"5 overlapping blasts on an insect cap at kMostDvInsect");
    }
    std::printf("blast_physics_logic: %d checks passed\n",checks);
    return 0;
}
