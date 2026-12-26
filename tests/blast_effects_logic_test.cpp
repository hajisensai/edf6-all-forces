// src/blast_effects_logic.h offline: the crater against the scaled height / burial (none in the air, a bowl on contact,
// the largest at the best burial, a mound then a camouflet deeper), its size with the yield and the ground, the lip's
// ridge depth against the dig's falloff, the dig work against terrain_destruct_logic.h's Excavate, the air blast a
// buried charge keeps, the ejecta (faster near the centre, steeper when buried, landing on a ballistic arc), the blocks
// and their damage threshold, the fireball sizes, the thermal's rise and its inflow, a building part's P-I break.
#include "../src/blast_effects_logic.h"
#include "../src/terrain_destruct_logic.h"
#include "../src/gpufx/gpufx_blastmodel.h"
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
    using namespace crew::blastfx;
    namespace blast=crew::blast;
    namespace plume=crew::plume;

    // ---- the crater by scaled height / burial (1 kg: the scaled offset is the offset)
    Check(CraterOf(1.0,0.6,Soil::soil).kind==CraterKind::none,"an airburst past 0.5 m/kg^(1/3) leaves no crater");
    Check(CraterOf(1.0,0.5,Soil::soil).kind==CraterKind::none,"none at 0.5 itself");
    const Crater contact=CraterOf(1.0,0.0,Soil::soil);
    Check(contact.kind==CraterKind::bowl && Within(contact.radius,0.45,1e-6),"a contact burst in soil: 0.45 m/kg^(1/3)");
    Check(Within(contact.depth,0.45*0.45,1e-6),"its depth 0.45 of its radius");
    Check(Within(contact.lipHeight,kLipRatio*contact.depth,1e-6) && Within(contact.lipRadius,kLipReach*contact.radius,1e-6),"its lip");
    Check(contact.collapse==0.0f && contact.burial==0.0f,"a contact burst collapses no cavities");
    for(double h=0.0;h<0.49;h+=0.02)Check(CraterOf(1.0,h+0.02,Soil::soil).radius<CraterOf(1.0,h,Soil::soil).radius,"the higher, the smaller");
    const Crater best=CraterOf(1.0,-kBestBurial,Soil::soil);
    Check(best.kind==CraterKind::bowl && Within(best.radius,0.95,1e-6),"the best burial's crater: 0.95 m/kg^(1/3)");
    Check(best.radius>1.9*contact.radius,"about twice the contact burst's");
    for(double d=0.0;d<kBestBurial-0.05;d+=0.05)Check(CraterOf(1.0,-(d+0.05),Soil::soil).radius>CraterOf(1.0,-d,Soil::soil).radius,"growing to the best burial");
    for(double d=kBestBurial;d<kVentBurial-0.1;d+=0.05)Check(CraterOf(1.0,-(d+0.05),Soil::soil).radius<CraterOf(1.0,-d,Soil::soil).radius,"shrinking past it");
    Check(best.collapse>best.radius,"a buried burst collapses cavities past its crater");
    const Crater mound=CraterOf(1.0,-2.0,Soil::soil);
    Check(mound.kind==CraterKind::mound && mound.depth>0.0f && mound.ejectaKg==0.0f,"deeper than the vent: a mound, nothing thrown");
    Check(mound.collapse>0.0f,"the mound's charge still collapses cavities");
    Check(CraterOf(1.0,-2.5,Soil::soil).depth<mound.depth,"the deeper, the lower the mound");
    const Crater cam=CraterOf(1.0,-3.5,Soil::soil);
    Check(cam.kind==CraterKind::camouflet && cam.radius==0.0f && cam.collapse>0.0f,"deeper still: a camouflet, cavities collapse");
    // ---- with the yield (cube-root scaling) and the ground
    const Crater t8=CraterOf(2.0,0.0,Soil::soil);
    Check(Within(t8.radius,2.0*contact.radius,1e-6) && Within(t8.depth,2.0*contact.depth,1e-6),"8 kg: twice the size");
    Check(Within(CraterOf(2.0,-1.4,Soil::soil).radius,2.0*best.radius,1e-6),"scaled burial scales");
    Check(CraterOf(1.0,0.0,Soil::rock).radius<0.5*contact.radius,"rock: under half of soil's");
    Check(CraterOf(1.0,0.0,Soil::pavement).radius<CraterOf(1.0,0.0,Soil::rock).radius,"pavement: smaller still");
    Check(CraterOf(1.0,0.0,Soil::sand).radius<contact.radius,"sand a little smaller");
    Check(CraterOf(1.0,0.0,Soil::none).kind==CraterKind::none,"water / metal: none");
    Check(SoilOf(plume::kGrass)==Soil::soil && SoilOf(plume::kConcrete)==Soil::pavement && SoilOf(plume::kWater)==Soil::none &&
          SoilOf(plume::kMetal)==Soil::none && SoilOf(plume::kIce)==Soil::rock,"the map's surfaces");
    Check(CraterOf(0.0,0.0,Soil::soil).kind==CraterKind::none && CraterOf(1.0,NAN,Soil::soil).kind==CraterKind::none,"no charge, no crater");
    Check(Within(contact.ejectaKg,0.8*0.5*kPi*0.45*0.45*contact.depth*1700.0,1e-5),"the ejecta: the bowl's material");

    // ---- the dig: WorkForDepth digs that deep (on average over the patches' costs)
    {
        using terraindig::Excavate;
        using terraindig::VoxelColumn;
        for(double depth:{0.25,1.0,2.5,5.0}) {
            double sum=0.0;int n=0;
            for(std::uint32_t key=0;key<4000;key+=7){const VoxelColumn c=Excavate(VoxelColumn{},key,static_cast<float>(WorkForDepth(depth)),200);sum+=c.Depth();++n;}
            Check(std::fabs(sum/n-depth)<0.25,"WorkForDepth digs that deep on average");
        }
        Check(WorkForDepth(0.0)==0.0 && WorkForDepth(-1.0)==0.0,"no depth, no work");
    }
    // ---- the lip's ridge: raised `lip` at the rim by Falloff(rim / reach)
    {
        const double d=RidgeDepth(0.2,1.0,1.6);
        const double t=1.0/1.6,u=1.0-t*t;
        Check(Within(d*u*u,0.2,1e-9),"the ridge raises the rim by the lip");
        Check(RidgeDepth(5.0,1.0,1.6)==kRidgeMost,"at most a metre (the event check's)");
        Check(RidgeDepth(0.2,2.0,1.6)==0.0 && RidgeDepth(0.0,1.0,1.6)==0.0,"none when the rim is past the reach or no lip");
    }

    // ---- the air blast of a buried charge
    Check(AirYieldFraction(1.0,0.0)==1.0 && AirYieldFraction(1.0,3.0)==1.0,"contact and above: the whole (the calibration point)");
    Check(AirYieldFraction(1.0,-0.3)<0.4 && AirYieldFraction(1.0,-0.3)>0.3,"a third at 0.3 m/kg^(1/3) burial");
    Check(AirYieldFraction(1.0,-2.0)==0.0,"nothing vents past the vent burial");
    for(double d=0.0;d<1.7;d+=0.1)Check(AirYieldFraction(1.0,-(d+0.1))<AirYieldFraction(1.0,-d),"less the deeper");
    {
        blast::PropagationSample s;s.pressure_scale=1.0f;s.impulse_scale=1.0f;
        const blast::PropagationSample same=CoupledSample(s,5.0,10.0,1.0);
        Check(same.pressure_scale==1.0f && same.impulse_scale==1.0f,"the whole yield: unchanged");
        const blast::PropagationSample part=CoupledSample(s,5.0,10.0,0.3);
        Check(part.pressure_scale<1.0f && part.pressure_scale>0.0f && part.impulse_scale<1.0f,"a part: weaker");
        Check(Within(blast::FreeField(5.0,10.0).ps*part.pressure_scale,blast::FreeField(5.0,10.0*std::cbrt(0.3)).ps,1e-5),"as the smaller charge's");
        const blast::PropagationSample none=CoupledSample(s,5.0,10.0,0.0);
        Check(none.pressure_scale==0.0f && none.impulse_scale==0.0f,"none: nothing");
    }

    // ---- ejecta
    {
        const Crater c=CraterOf(4.0,0.0,Soil::soil);   // 64 kg: R 1.8 m
        const Launch rim=EjectaLaunch(c,1.0,0.5,0.0),in=EjectaLaunch(c,0.0,0.5,0.0);
        Check(Within(rim.x,c.radius,1e-9) && Within(in.x,kEjectaInner*c.radius,1e-9),"from the inner jet to the rim");
        Check(Within(rim.speed,kEjectaC1*std::sqrt(kG*c.radius),1e-9),"the rim's speed: C1 sqrt(g R)");
        Check(in.speed>rim.speed,"faster near the centre");
        Check(Within(rim.elevation,50.0*kPi/180.0,1e-9),"a contact burst throws at about 50 degrees");
        const Crater b=CraterOf(4.0,-4.0*kBestBurial,Soil::soil);
        Check(EjectaLaunch(b,1.0,0.5,0.0).elevation>rim.elevation+0.4,"a buried one steeper");
        Check(EjectaLaunch(b,1.0,1.0,0.0).elevation-EjectaLaunch(b,1.0,0.0,0.0).elevation<
              EjectaLaunch(c,1.0,1.0,0.0).elevation-EjectaLaunch(c,1.0,0.0,0.0).elevation,"and narrower");
        Check(EjectaLaunch(CraterOf(1.0,1.0,Soil::soil),0.5,0.5,0.5).speed==0.0,"no crater, no ejecta");
        const double t=FlightTime(rim,0.0);
        Check(Within(t,2.0*rim.speed*std::sin(rim.elevation)/kG,1e-9),"a ballistic flight back to its level");
        Check(FlightTime(rim,5.0)>t && FlightTime(rim,-0.5)<t,"longer down a slope, shorter up one");
        Check(Within(ImpactSpeed(rim,t),rim.speed,1e-9),"landing at its launch speed on the level");
        Check(Within(LaunchRange(rim,t),c.radius+rim.speed*rim.speed*std::sin(2.0*rim.elevation)/kG,1e-9),"its range");
        for(int i=0;i<200;++i){const Launch l=EjectaLaunch(CraterOf(20.0,-1.0,Soil::soil),i/200.0,0.3,0.0);Check(l.speed<=kEjectaMostSpeed,"capped speed");}
        // blocks
        Check(ChunksOf(CraterOf(1.0,0.0,Soil::soil)).count==0,"a small crater throws only clods");
        const Chunks k=ChunksOf(CraterOf(10.0,-5.0,Soil::soil));   // 1 t at the best burial: R 9.5 m
        Check(k.count>0 && k.count<=kMostChunks,"a big one throws blocks");
        Check(k.half<0.5 && k.half>=0.05,"under half a metre (the stock capture's threshold)");
        Check(ChunkDamageRatio(1.0,10.0)==0.0,"50 J: harmless");
        Check(ChunkDamageRatio(1.0,13.0)>0.0,"85 J: hazardous");
        Check(ChunkDamageRatio(100.0,30.0)==kChunkMost,"a heavy fast block: the most");
        Check(ChunkDamageRatio(2.0,15.0)<ChunkDamageRatio(2.0,20.0),"more with its energy");
    }

    // ---- the fireball (plan §5)
    {
        const Fireball f=FireballOf(1.0,Charge::conventional),t=FireballOf(1.0,Charge::tnt),tb=FireballOf(1.0,Charge::thermobaric);
        Check(f.radius>=1.5 && f.radius<=2.0,"conventional 1.5-2 W^(1/3)");
        Check(f.duration>0.01 && f.duration<0.1,"tens of milliseconds");
        Check(t.radius>f.radius && t.radius<=2.2,"TNT's afterburn a little bigger");
        Check(tb.radius>1.4*t.radius && tb.duration>5.0*t.duration,"thermobaric: wider, much longer");
        Check(Within(FireballOf(10.0,Charge::tnt).radius,10.0*t.radius,1e-9),"cube-root scaling");
        Check(ThermobaricImpulseScale(0.0,tb.radius)>ThermobaricImpulseScale(3.0*tb.radius,tb.radius) &&
              ThermobaricImpulseScale(10.0*tb.radius,tb.radius)>1.0,"its pressure lasts longer: more impulse");
        Check(BurnSeconds(plume::kGrass)>BurnSeconds(plume::kConcrete) && BurnSeconds(plume::kWater)==0.0,"the burning area by its ground");
    }
    // ---- the thermal
    {
        Check(!HasThermal(999.0) && HasThermal(1000.0),"from about a tonne");
        const Fireball f=FireballOf(10.0,Charge::tnt);   // 1 t: R0 20 m
        const Thermal s0=ThermalAt(f,0.0);
        Check(s0.z==0.0 && Within(s0.radius,f.radius,1e-9),"starts as the fireball on the ground");
        const double b0=f.temperatureK/kAmbientK-1.0;
        Check(Within(s0.rise,kThermalC*std::sqrt(kG*f.radius*b0),1e-9),"rises at C sqrt(g R dT/T)");
        double lastZ=0.0,lastW=s0.rise;
        for(double t=0.5;t<=kThermalSeconds;t+=0.5) {
            const Thermal s=ThermalAt(f,t);
            Check(s.z>lastZ && s.rise<lastW,"rising, slowing");
            Check(Within(s.radius,f.radius+kThermalAlpha*s.z,1e-9),"growing with its height");
            Check(Within(s.rise,kThermalC*std::sqrt(kG*s.radius*s.buoyancy),1e-9),"w = C sqrt(g R dT/T) along the way");
            Check(Within(s.buoyancy*s.radius*s.radius*s.radius,b0*f.radius*f.radius*f.radius,1e-9),"its buoyancy kept");
            // dz/dt = w (the closed form against a step)
            const double dz=(ThermalAt(f,t+1e-3).z-ThermalAt(f,t-1e-3).z)/2e-3;
            Check(Within(dz,s.rise,1e-4),"dz/dt = w");
            lastZ=s.z;lastW=s.rise;
        }
        Check(ThermalAt(f,10.0).z>150.0,"hundreds of metres up in ten seconds");
        const Thermal s=ThermalAt(f,1.0);
        Check(InflowSpeed(s,0.5*s.radius)>InflowSpeed(s,2.0*s.radius) && InflowSpeed(s,2.0*s.radius)>0.0,"stronger near the foot");
        Check(InflowSpeed(s,kInflowReach*s.radius+1.0)==0.0,"none far away");
        Check(InflowSpeed(ThermalAt(f,8.0),s.radius)<InflowSpeed(s,s.radius),"fading as it rises");
        Check(InflowSpeed(s,s.radius)>2.0 && InflowSpeed(s,s.radius)<20.0,"a wind of metres a second");
        const blast::Body soldier=blast::HumanBody(80.0f);
        const double dv=InflowDv(10.0,soldier,1.0);
        Check(dv>0.0 && dv<1.0,"a soldier leans in a 10 m/s wind, he is not thrown");
        Check(InflowDv(10.0,blast::MassBody(30000.0f,true),1.0)<0.1*dv,"a tank barely moves");
        Check(Within(InflowDvRelative(10.0,0.0,soldier,1.0),dv,1e-9),"at rest: the drag of the whole wind");
        Check(InflowDvRelative(10.0,5.0,soldier,1.0)<dv,"moving with it: less");
        Check(InflowDvRelative(10.0,10.0,soldier,1.0)==0.0 && InflowDvRelative(10.0,12.0,soldier,1.0)==0.0,
              "at the wind's speed or past it: no more");
        const blast::Body feather=blast::HumanBody(0.5f);
        Check(InflowDvRelative(10.0,2.0,feather,1.0)<=8.0+1e-9,"never past the wind, however light");
        double v=0.0;
        for(int i=0;i<200;++i)v+=InflowDvRelative(10.0,v,soldier,0.2);
        Check(v<=10.0+1e-9 && v>5.0,"twenty seconds of it: drawn in at the wind's speed at most");
        // Standing booted soldier holds ground against normal thermal inflow (5-25 m/s), only shoves under extreme gale.
        const blast::Body stood=blast::SoldierBody(80.0f);
        Check(InflowGroundedShove(10.0,stood)==0.0 && InflowGroundedShove(25.0,stood)==0.0,
              "grounded soldier resists normal thermal surface inflow");
        const double gale=InflowGroundedShove(50.0,stood);
        Check(gale>0.0 && gale<=blast::kHumanShoveMaxSpeed,"extreme hurricane inflow shoves grounded soldier within bound");
    }

    // ---- a building part
    {
        const float lo[3]={0,0,0},hi[3]={4,3,0.2f};
        Check(Within(PartThickness(lo,hi,2.4f),0.2,1e-6),"a 4x3 m wall of 2.4 m^3: 0.2 m thick");
        Check(PartThickness(lo,hi,0.0f)==0.0,"an empty part: none");
        // 10 m stock radius (21 kg TNT): a 0.2 m wall breaks at 5 m, stands at 15 m.
        Check(PartBreaksAt(5.0,10.0,1.0,0.2),"a wall breaks at half the stock radius");
        Check(!PartBreaksAt(15.0,10.0,1.0,0.2),"stands at one and a half");
        Check(PartBreaksAt(5.0,10.0,1.0,0.1) && !PartBreaksAt(5.0,10.0,1.0,1.0),"a thin one breaks, a thick one stands");
        Check(!PartBreaksAt(5.0,10.0,0.0,0.2),"a contained burst breaks nothing");
        double lastBreak=0.0;
        for(double r=1.0;r<40.0;r+=0.25)if(PartBreaksAt(r,10.0,1.0,0.2))lastBreak=r;
        Check(lastBreak>5.0 && lastBreak<15.0,"its reach between");
        double bigBreak=0.0;
        for(double r=1.0;r<200.0;r+=0.5)if(PartBreaksAt(r,40.0,1.0,0.2))bigBreak=r;
        Check(bigBreak>3.0*lastBreak,"a big charge's reach scales up");
        Check(!PartBreaks(0.0,1.0,0.2) && !PartBreaks(1.0e5,0.0,0.2),"no load, no break");
    }

    // ---- the model's puffs (gpufx_blastmodel.h): the layer each kind is, its size the physics', LOD fewer and bigger
    {
        using namespace crew::gpufx;
        static Pool<512> pool;
        const LayerDescs l=RegisterLayers(pool);
        Check(l.Ready(),"the layers registered");
        Rng rng(7);
        ModelPuffEvent e;
        e.vel[0]=3.0f;e.vel[1]=12.0f;e.size=0.6f;e.count=4;e.kind=ModelPuff::clod;
        Check(ModelPuffLayer(l,ModelPuff::chunk)==l.debris && ModelPuffLayer(l,ModelPuff::cap)==l.black &&
              ModelPuffLayer(l,ModelPuff::inflow)==l.groundDust,"each kind its layer");
        Check(SpawnModelPuff(pool,l,rng,e,1.0f)==4,"every puff at full LOD");
        Check(pool.Live()==4,"live");
        const float viewer[3]={0.f,0.f,0.f};
        for(const auto kind:{ModelPuff::pollen,ModelPuff::amber,ModelPuff::crimson,ModelPuff::mist,ModelPuff::fleck}) {
            e.kind=kind;e.pos[0]=0.f;
            Check(SpawnModelPuff(pool,l,rng,e,1.f,viewer)==0,"no insect cards over the player");
            e.pos[0]=24.f;
            Check(SpawnModelPuff(pool,l,rng,e,1.f,viewer)==4,"the rest of the trail stays visible");
        }
        Check(CountModelPuff(e,0.25f)==1 && CountModelPuff(e,0.0f)==0,"fewer at a low LOD, none at none");
        e.size=NAN;
        Check(SpawnModelPuff(pool,l,rng,e,1.0f)==0,"a bad size: nothing");
    }

    std::printf("blast_effects_logic: %d checks passed\n",checks);
    return 0;
}
