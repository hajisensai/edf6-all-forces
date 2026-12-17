// src/blast_fragments_logic.h offline: the zone tables (the side spray's share and density), Gurney and Mott, the
// moving round's forward tilt and the proximity cone, the pieces' decay, the ballistic limit and Lambert-Jonas, the
// draw (deterministic, its mean the calibration), the armour against pieces and against the shock.
#include "../src/blast_fragments_logic.h"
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
using namespace crew::blastfrag;
using crew::blast::Vec3;

// The mean of Draw over many seeds.
struct Mean { double damage=0.0,pierced=0.0,stopped=0.0; };
Mean Average(const AmmoSpec& a,const Motion& m,const Aim& t,double stock,double ref,int runs) {
    Mean out;
    for(int i=0;i<runs;++i) {
        Rng r(0x1234567ull+static_cast<std::uint64_t>(i)*7919ull);
        const Strike s=Draw(a,m,t,stock,ref,r);
        out.damage+=s.damage;out.pierced+=s.pierced;out.stopped+=s.stopped;
    }
    out.damage/=runs;out.pierced/=runs;out.stopped/=runs;
    return out;
}
Aim Side(double range,double area,Armour armour) {
    Aim t;t.dir=Vec3{1.0f,0.0f,0.0f};t.range=range;t.area=area;t.armour=armour;
    return t;
}
}  // namespace

int main() {
    // The tables: the side spray (70-110 degrees) holds seven to eight tenths of a cylinder's pieces; its peak zone about
    // three times the uniform density per steradian; a grenade's about the sphere's 34 %; the proximity ring all in it.
    for(const Casing c:{Casing::smallCalibre,Casing::shell,Casing::rocket,Casing::bomb}) {
        const ZoneTable t=Zones(c,AmmoKind::he);
        const double side=SideSprayShare(t);
        Check(side>=0.70-1e-9 && side<=0.80+1e-9,"a cylinder's side spray holds 70-80 % of its pieces");
        Check(Within(ShareSum(t),100.0,1e-9),"a table's shares sum to 100");
        const double peak=t.share[8]/ShareSum(t)/(ZoneSolidAngle(80.0*kDeg,90.0*kDeg)/(4.0*kPi));
        Check(peak>2.5 && peak<6.0,"the side spray's peak is several times the uniform density");
        Check(t.mass[0]>t.mass[8],"the nose's pieces are heavier than the side wall's");
    }
    {
        const ZoneTable g=Zones(Casing::grenade,AmmoKind::he);
        Check(Within(SideSprayShare(g),(std::cos(70.0*kDeg)-std::cos(110.0*kDeg))/2.0/0.98,0.03),"a grenade is near uniform");
        const ZoneTable p=Zones(Casing::smallCalibre,AmmoKind::proximity);
        Check(Within(SideSprayShare(p),(std::cos(70.0*kDeg)-std::cos(110.0*kDeg))/2.0,1e-6),"the spun-out pellets spread every way (static)");
    }

    // Gurney: a 155 mm-like shell (M/C 5.45) about 1000 m/s, a grenade (M/C 1.2, sphere) about 1800 m/s.
    Check(Within(GurneyCylinder(5.45),1000.0,0.03),"Gurney: a howitzer shell's pieces about 1 km/s");
    Check(Within(GurneySphere(1.2),1819.0,0.01),"Gurney: a grenade's about 1.8 km/s");
    Check(GurneyCylinder(2.0)>GurneyCylinder(5.0),"a lighter case throws faster");
    // Mott: a 155 mm-like wall (23.5 mm on 120 mm) gives Mk of grams; the bins carry the whole count and twice Mk.
    {
        const double mk=MottMk(0.0235,0.12);
        Check(mk>3.0e-3 && mk<10.0e-3,"Mott: a howitzer shell's Mk is a few grams");
        double share=0.0,mass=0.0;
        for(int k=0;k<kMassBins;++k){const MassBin b=MottBin(k,mk);share+=b.share;mass+=b.share*b.mass;Check(b.mass>0.0,"a bin has a mass");}
        Check(Within(share,1.0,1e-9),"Mott's bins hold every piece");
        Check(Within(mass,2.0*mk,1e-6),"Mott's mean piece is 2 Mk");
        for(int k=1;k<kMassBins;++k)Check(MottBin(k,mk).mass>MottBin(k-1,mk).mass,"the bins rise in mass");
    }

    // The default specs: the charge the stock radius is, the case its ratio; the pieces' mass is the case's.
    for(const Casing c:{Casing::smallCalibre,Casing::shell,Casing::rocket,Casing::grenade,Casing::bomb}) {
        for(const AmmoKind k:{AmmoKind::he,AmmoKind::heFrag,AmmoKind::proximity}) {
            const AmmoSpec a=DefaultSpec(c,k,8.0);
            Check(static_cast<bool>(a),"every casing and kind has pieces");
            Check(Within(a.chargeKg,crew::blast::YieldKg(8.0),1e-9),"the charge is the stock radius's yield");
            Check(a.eject>100.0 && a.eject<3000.0,"the ejection speed is a fragment's");
            Check(MeanPiece(a)>1e-5 && MeanPiece(a)<5.0,"the pieces weigh grams to kilograms");
            const ZoneTable t=Zones(a.casing,a.kind);
            double weighted=0.0;
            for(int j=0;j<kZones;++j)weighted+=t.share[j]*t.mass[j];
            const double count=(a.caseKg-a.basePlate)/(MeanPiece(a)*weighted);
            double kg=0.0;
            for(int j=0;j<kZones;++j)for(int b=0;b<BinCount(a);++b)kg+=count*t.share[j]*Bin(a,b).share*Bin(a,b).mass*t.mass[j];
            Check(Within(kg+a.basePlate,a.caseKg,1e-6),"the pieces and the base plate weigh the case");
        }
    }
    Check(!DefaultSpec(Casing::none,AmmoKind::he,8.0),"no case: no pieces");
    Check(DefaultSpec(Casing::shell,AmmoKind::heFrag,8.0).caseKg>DefaultSpec(Casing::shell,AmmoKind::he,8.0).caseKg,
          "HE-FRAG's case is heavier");

    // The moving round: at rest the zones are the static ones; moving, the side spray tilts forward and speeds up
    // ahead; a proximity carrier at 1000 m/s throws its pellets into a cone of about 10 degrees.
    {
        const LabZone still=DynamicZone(8,1000.0,0.0);
        Check(Within(still.lo,80.0*kDeg,1e-6) && Within(still.hi,90.0*kDeg,1e-6),"at rest a zone is its static band");
        const LabZone moving=DynamicZone(8,1000.0,600.0);
        Check(moving.hi<70.0*kDeg,"a moving round's side spray tilts forward");
        Check(moving.speed>still.speed,"and its pieces fly faster");
        const AmmoSpec p=DefaultSpec(Casing::smallCalibre,AmmoKind::proximity,3.0);
        double widest=0.0;
        for(int j=0;j<kZones;++j)widest=(std::max)(widest,DynamicZone(j,p.eject,1000.0).hi);
        Check(widest<15.0*kDeg && widest>5.0*kDeg,"the proximity pellets' forward cone is about 10 degrees");
        Check(DynamicZone(0,p.eject,1000.0).lo<1e-6,"and it is filled to its axis");
        const LabZone fold=DynamicZone(3,300.0,1000.0);   // V past u: the map folds; the band stays a real band
        Check(fold.lo>=0.0 && fold.hi<=kPi && fold.hi>fold.lo && fold.solid>0.0,"a folded zone is still a band");
    }

    // The flight: a 5 g steel piece's speed falls by e in about 50 m; a heavier piece flies further.
    Check(Within(DecayLength(0.005,kSteelAreaFactor),51.7,0.02),"a 5 g piece's decay length about 52 m");
    Check(DecayLength(0.05,kSteelAreaFactor)>DecayLength(0.005,kSteelAreaFactor),"heavier pieces keep their speed longer");
    Check(Within(SpeedAt(1000.0,51.7,51.7),1000.0/std::exp(1.0),1e-9),"v = v0 e^(-r/lambda)");
    Check(Within(FlightTime(1000.0,10.0,1.0e9),0.01,1e-6),"no drag: r / v0");
    Check(FlightTime(1000.0,10.0,20.0)>0.01,"drag makes the flight longer");

    // The ballistic limit (de Marre): a 1.1 g piece against 1.2 mm about 400 m/s, against 6.35 mm about 1300 m/s; it
    // rises with the plate and falls with the piece. Lambert-Jonas below and past it.
    Check(Within(BallisticLimit(0.0011,kSteelAreaFactor,1.2e-3),400.0,0.02),"v50(1.1 g, 1.2 mm) about 400 m/s");
    Check(Within(BallisticLimit(0.0011,kSteelAreaFactor,6.35e-3),1286.0,0.03),"v50(1.1 g, 6.35 mm) about 1300 m/s");
    Check(BallisticLimit(0.0011,kSteelAreaFactor,ArmourOf(Armour::soft).steel)<80.0,"skin stops only slow pieces");
    Check(BallisticLimit(0.01,kSteelAreaFactor,3e-3)<BallisticLimit(0.001,kSteelAreaFactor,3e-3),"a heavier piece holes more");
    Check(ResidualSpeed(300.0,400.0)==0.0 && Within(ResidualSpeed(500.0,400.0),300.0,1e-9),"Lambert-Jonas, p 2");

    // The draw: the same seed the same pieces; Poisson's mean.
    {
        const AmmoSpec a=DefaultSpec(Casing::rocket,AmmoKind::he,7.0);
        const Motion m{};
        const Aim t=Side(5.0,0.8,Armour::human);
        Rng r1(42),r2(42);
        const Strike s1=Draw(a,m,t,100.0,ReferenceEnergy(a,7.0),r1),s2=Draw(a,m,t,100.0,ReferenceEnergy(a,7.0),r2);
        Check(s1.damage==s2.damage && s1.pierced==s2.pierced && s1.stopped==s2.stopped && s1.at==s2.at,"the draw is deterministic");
        for(const double mean:{0.3,3.0,25.0,200.0}) {
            Rng r(7);
            double sum=0.0;
            constexpr int kRuns=20000;
            for(int i=0;i<kRuns;++i)sum+=Poisson(mean,r);
            Check(Within(sum/kRuns,mean,0.03),"Poisson's mean");
        }
        const float c[3]={1.0f,2.0f,3.0f},p[3]={4.0f,5.0f,6.0f},q[3]={4.0f,5.0f,6.5f};
        Check(Seed(c,p,1)==Seed(c,p,1) && Seed(c,p,1)!=Seed(c,q,1) && Seed(c,p,1)!=Seed(c,p,2),"the seed is the burst and the target");
    }

    // The calibration: the reference man broadside at half the stock radius takes kFragShare of the stock damage on
    // average (before the caps, which stay out of the way there); nearer more, further less; a target off the side
    // spray (at the nose) far less than one in it.
    for(const Casing c:{Casing::smallCalibre,Casing::shell,Casing::rocket,Casing::grenade}) {
        const double r0=c==Casing::smallCalibre ? 2.5 : 9.0;
        const AmmoSpec a=DefaultSpec(c,AmmoKind::he,r0);
        const double ref=ReferenceEnergy(a,r0);
        Check(ref>0.0,"the calibration energy");
        const double half=crew::blast::kCalibZ*crew::blast::CubeRootYield(r0);
        const Motion m{};
        const Mean calib=Average(a,m,Side(half,kReferenceArea,Armour::human),1000.0,ref,400);
        Check(Within(calib.damage,1000.0*kFragShare,0.1),"the man at half the stock radius takes kFragShare of the stock damage");
        Check(calib.pierced>3.0,"he takes several pieces there");
        const Mean far=Average(a,m,Side(r0,kReferenceArea,Armour::human),1000.0,ref,400);
        Check(far.damage<calib.damage,"further: less");
        if(c!=Casing::grenade) {
            Aim nose=Side(r0,kReferenceArea,Armour::human);   // at the stock radius: the man a few degrees across
            nose.dir=Vec3{0.0f,1.0f,0.0f};
            const Mean ahead=Average(a,m,nose,1000.0,ref,400);
            Check(ahead.damage<far.damage*0.5,"a cylinder's nose throws far less than its side");
        }
    }
    // The caps: point-blank, a piece's damage and the whole burst's are bounded.
    {
        const AmmoSpec a=DefaultSpec(Casing::shell,AmmoKind::he,9.0);
        Rng r(3);
        const Strike s=Draw(a,Motion{},Side(0.3,kReferenceArea,Armour::human),1000.0,ReferenceEnergy(a,9.0),r);
        Check(s.damage<=1000.0*kFragMost+1e-6,"the burst's pieces at most kFragMost of the stock damage");
        Check(s.pierced>0,"point-blank the pieces hole");
        Check(kPieceMost==0.5,"a piece at most half the stock damage (unchanged)");
        // With the blast, the burst's whole damage on the target: at most twice the stock damage (2026-12-16).
        const crew::blast::DamageParts d=crew::blast::TotalWithin(crew::blast::DamageParts{2000.0,s.damage},1000.0,0.0);
        Check(crew::blast::TotalDamage(d)<=1000.0*crew::blast::kTotalMostRatio+1e-6,"pieces and blast within twice the stock");
    }

    // The armour: a soft target is holed where a hard one only takes hits; nearer, faster pieces hole the medium hull
    // that further ones only strike.
    {
        const double r0=9.0;
        const AmmoSpec a=DefaultSpec(Casing::shell,AmmoKind::he,r0);
        const double ref=ReferenceEnergy(a,r0);
        const Mean soft=Average(a,Motion{},Side(r0,2.0,Armour::soft),1000.0,ref,200);
        const Mean hard=Average(a,Motion{},Side(r0,2.0,Armour::vehicle),1000.0,ref,200);
        Check(soft.damage>0.0 && soft.pierced>0.0,"a soft target is holed");
        // A shell of this yield throws pieces of tens of grams at 1 km/s: the heavy ones hole 10 mm (as a howitzer's
        // do light armour near it), the rest are stopped.
        Check(hard.damage<soft.damage*0.7 && hard.stopped>soft.stopped,"a vehicle's armour stops the lighter pieces");
        Check(hard.stopped>0.0,"the stopped pieces still hit (they interrupt)");
        const AmmoSpec small=DefaultSpec(Casing::smallCalibre,AmmoKind::he,2.5);
        const double sref=ReferenceEnergy(small,2.5);
        const Mean nearHull=Average(small,Motion{},Side(0.8,2.0,Armour::medium),1000.0,sref,200);
        const Mean farHull=Average(small,Motion{},Side(60.0,2.0,Armour::medium),1000.0,sref,200);
        const double nearShare=nearHull.pierced/(nearHull.pierced+nearHull.stopped+1e-9);
        const double farShare=farHull.pierced+farHull.stopped>0.0 ? farHull.pierced/(farHull.pierced+farHull.stopped) : 0.0;
        Check(nearShare>farShare,"the pieces that hole a hull near only strike it far off");
    }
    // The proximity round: its pellets go ahead of it, not behind.
    {
        const AmmoSpec a=DefaultSpec(Casing::smallCalibre,AmmoKind::proximity,3.0);
        const double ref=ReferenceEnergy(a,3.0);
        Motion m;m.axis=Vec3{1.0f,0.0f,0.0f};m.speed=1000.0;
        Aim ahead=Side(8.0,0.8,Armour::soft);
        Aim behind=ahead;behind.dir=Vec3{-1.0f,0.0f,0.0f};
        Check(ExpectedEnergy(a,m,ahead)>0.0 && ExpectedEnergy(a,m,behind)==0.0,"proximity pellets go ahead");
        (void)ref;
    }

    // The shock against a hull: soft and human as the blast is; a hard hull takes a part near and nothing further.
    {
        const double r0=9.0;
        const crew::blast::Wave calib=crew::blast::FreeField(crew::blast::kCalibZ*crew::blast::CubeRootYield(r0),r0);
        const crew::blast::Wave nearW=crew::blast::FreeField(0.5,r0);
        const crew::blast::Wave farW=crew::blast::FreeField(r0,r0);
        Check(Within(LoadShare(calib,r0),1.0,1e-6),"the calibration load share is 1");
        Check(BlastFactor(Armour::soft,farW,r0)==1.0 && BlastFactor(Armour::human,nearW,r0)==1.0,"soft targets: the blast as it is");
        Check(Within(BlastFactor(Armour::hard,calib,r0),1.0-ArmourOf(Armour::hard).blastShare,1e-6),"a hard hull at the calibration point");
        Check(BlastFactor(Armour::hard,nearW,r0)>BlastFactor(Armour::hard,calib,r0),"nearer, more of the blast passes the hull");
        Check(BlastFactor(Armour::vehicle,farW,r0)==0.0,"at the stock radius a vehicle takes no blast damage");
        Check(BlastFactor(Armour::medium,calib,r0)>BlastFactor(Armour::hard,calib,r0),"the harder the hull, the less");
    }

    // Absolute P-I overpressure (2026-12-17): separates small-calibre HE from heavy artillery, keeping kBlastNoPenFloor
    // on close high-pressure hits and 0 further out.
    {
        Check(kFragMost==1.4,"fragment cap lowered to 1.4x stock");
        Check(IsSoftArmour(Armour::soft) && IsSoftArmour(Armour::human) && !IsSoftArmour(Armour::medium),"soft helper");
        Check(CanRicochetArmour(Armour::hard) && CanRicochetArmour(Armour::vehicle) && CanRicochetArmour(Armour::vehicleHeavy) &&
              !CanRicochetArmour(Armour::soft) && !CanRicochetArmour(Armour::hardLight),"ricochet helper");
        const auto w20=crew::blast::FreeField(0.0,0.6);
        const auto w30=crew::blast::FreeField(0.0,1.2);
        const auto w120=crew::blast::FreeField(0.0,8.0);
        const auto w155=crew::blast::FreeField(0.0,28.0);
        const auto w380=crew::blast::FreeField(0.0,40.0);
        const auto wFar=crew::blast::FreeField(8.0,8.0);
        Check(AbsoluteBlastFactor(Armour::soft,w20.ps,w20.impulse)==1.0,"20 mm HE hits soft for full blast");
        Check(Within(AbsoluteBlastFactor(Armour::hard,w20.ps,w20.impulse),kBlastNoPenFloor,1e-9),"20 mm HE direct hits hard at floor");
        Check(Within(AbsoluteBlastFactor(Armour::vehicleHeavy,w30.ps,w30.impulse),kBlastNoPenFloor,1e-9),"30 mm HE direct hits MBT at floor");
        Check(AbsoluteBlastFactor(Armour::hard,w120.ps,w120.impulse)>kBlastNoPenFloor &&
              AbsoluteBlastFactor(Armour::hard,w120.ps,w120.impulse)<0.6,"120 mm HE is reduced against heavy armour");
        Check(AbsoluteBlastFactor(Armour::vehicleHeavy,w155.ps,w155.impulse)>0.4,"155 mm overpressures heavy armour");
        Check(AbsoluteBlastFactor(Armour::vehicleHeavy,w380.ps,w380.impulse)>AbsoluteBlastFactor(Armour::vehicleHeavy,w155.ps,w155.impulse),
              "380 mm overpressures heavy armour more than 155 mm");
        Check(AbsoluteBlastFactor(Armour::vehicleHeavy,wFar.ps,wFar.impulse)==0.0,"distant low-pressure wave has no floor on MBT");
    }

    std::printf("blast_fragments_logic: %d checks passed\n",checks);
    return 0;
}
