// src/plume_logic.h / src/plume_material.h offline: the free jet decays along its axis, 80% throttle is cooler, slower
// and digs shallower than 100%, the contact area grows with the angle, the materials give way in a sensible order, the
// terrain's surface rules, and the event throttles.
#include "../src/plume_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}
using namespace crew::plume;

// Seconds a fresh patch of `surface` under the impact takes to lose `depth` m (heat and pressure), at most `limit`.
float SecondsToRemove(int surface,const Impact& im,float depth,float limit=600.0f) {
    const Material& m=MaterialOf(surface);
    Patch p;
    float removed=0.0f;
    const float dt=0.05f;
    for(float t=0.0f;t<limit;t+=dt) {
        removed+=Step(p,m,im.centre.tempK,im.heatCoeff,im.pressure,dt,4.0f,1.0f).removed;
        if(removed>=depth)return t+dt;
    }
    return limit;
}
// m removed from `surface` in `seconds` under the impact.
float RemovedIn(int surface,const Impact& im,float seconds) {
    const Material& m=MaterialOf(surface);
    Patch p;
    float removed=0.0f;
    for(float t=0.0f;t<seconds;t+=0.05f)removed+=Step(p,m,im.centre.tempK,im.heatCoeff,im.pressure,0.05f,4.0f,1.0f).removed;
    return removed;
}
}  // namespace

int main() {
    // ---- the exit follows the throttle
    const Exit full=ExitOf(Cycle::turbofan,1.0f,false,1.0f);
    const Exit eighty=ExitOf(Cycle::turbofan,0.8f,false,1.0f);
    const Exit burner=ExitOf(Cycle::turbofan,1.0f,true,1.0f);
    Check(full.tempK>eighty.tempK && burner.tempK>full.tempK,"exit temperature: 80% < 100% < afterburner");
    Check(full.speed>eighty.speed && burner.speed>full.speed,"exit speed: 80% < 100% < afterburner");
    Check(std::fabs(full.tempK-943.0f)<1.0f && std::fabs(full.speed-600.0f)<5.0f,"full military power: ~943 K, ~600 m/s");
    Check(burner.tempK>2000.0f && burner.tempK<2200.0f,"afterburner: ~2090 K");
    Check(std::fabs(eighty.thrust/full.thrust-0.64f)<0.01f,"thrust goes with throttle^2");
    Check(std::fabs(burner.thrust/full.thrust-kBurnerThrust)<0.01f,"the afterburner's thrust factor");
    const Exit wide=ExitOf(Cycle::turbofan,1.0f,false,2.0f);
    Check(std::fabs(wide.thrust/full.thrust-4.0f)<0.01f,"thrust goes with diameter^2");
    Check(wide.coreLength>full.coreLength*1.99f,"the core scales with the diameter");
    Check(burner.coreLength<full.coreLength,"a hotter (lighter) jet mixes out sooner");
    Check(full.reach>=eighty.reach && full.reach<=kMaxReach,"the reach never shrinks with the throttle, capped");
    Check(ExitOf(Cycle::turbofan,1.0f,false,0.2f).reach>ExitOf(Cycle::turbofan,0.8f,false,0.2f).reach,
          "a small nozzle's reach grows with the throttle");
    Check(ExitOf(Cycle::turbofan,0.0f,false,1.0f).reach==0.0f,"no throttle, no plume");
    Check(ExitOf(Cycle::rocket,1.0f,false,0.5f).tempK>burner.tempK,"a rocket runs hotter than an afterburner");

    // ---- along the axis: monotone decay, linear spread
    {
        float lastT=1e9f,lastU=1e9f,lastR=0.0f;
        bool tOk=true,uOk=true,rOk=true;
        for(float x=0.0f;x<=80.0f;x+=0.5f) {
            const Station s=At(full,x);
            tOk=tOk && s.tempK<=lastT+1e-3f;uOk=uOk && s.speed<=lastU+1e-3f;rOk=rOk && s.radius>=lastR-1e-6f;
            lastT=s.tempK;lastU=s.speed;lastR=s.radius;
        }
        Check(tOk && uOk && rOk,"temperature and speed never rise, the width never shrinks downstream");
        const Station a=At(full,2.0f*full.coreLength),b=At(full,4.0f*full.coreLength);
        Check(std::fabs(a.speed/b.speed-2.0f)<0.01f,"past the core the speed goes as 1/x");
        Check(std::fabs((a.tempK-kAirK)/(b.tempK-kAirK)-2.0f)<0.01f,"past its core the heat goes as 1/x");
        Check(At(full,0.5f*full.thermalCore).tempK==full.tempK,"inside the core: the exit's temperature");
        const Station c=At(full,full.coreLength+10.0f),d=At(full,full.coreLength+20.0f);
        Check(std::fabs((d.radius-c.radius)-10.0f*kSpread)<1e-3f,"the width spreads linearly");
        const Station o=Off(a,a.radius);
        Check(std::fabs((o.tempK-kAirK)/(a.tempK-kAirK)-0.5f)<1e-3f && std::fabs(o.speed/a.speed-0.5f)<1e-3f,
              "half the excess at the half width");
    }

    // ---- the impact: 80% vs 100% at the same distance
    for(float x:{3.0f,8.0f,20.0f}) {
        const Impact i80=ImpactAt(eighty,x,1.0f),i100=ImpactAt(full,x,1.0f);
        Check(i100.centre.tempK>i80.centre.tempK,"impact temperature 80% < 100%");
        Check(i100.pressure>i80.pressure && i100.force>i80.force,"impact pressure and momentum 80% < 100%");
        Check(i100.heatCoeff>i80.heatCoeff,"impact heat transfer 80% < 100%");
    }
    // ---- the contact area with the angle
    {
        float last=0.0f;
        bool grows=true;
        for(float deg=0.0f;deg<=89.0f;deg+=1.0f) {
            const float a=ContactArea(2.0f,std::cos(deg*3.14159265f/180.0f));
            grows=grows && a>=last;
            last=a;
        }
        Check(grows,"the contact area grows as the face tilts away from the axis");
        Check(std::fabs(ContactArea(2.0f,1.0f)-3.14159265f*4.0f)<1e-3f,"head on: pi r^2");
        Check(std::fabs(ContactArea(2.0f,0.5f)-2.0f*3.14159265f*4.0f)<1e-3f,"at 60 degrees: twice");
        Check(std::isfinite(ContactArea(2.0f,0.0f)),"grazing: held finite");
        const Impact head=ImpactAt(full,8.0f,1.0f),slant=ImpactAt(full,8.0f,0.5f);
        Check(slant.area>head.area && slant.pressure<head.pressure,"a slanted face: larger contact, less pressure");
    }

    // ---- the crater: 80% vs 100% on loose ground (pressure) and with the afterburner (heat)
    {
        const float x=4.0f;
        const float d80=RemovedIn(kSand,ImpactAt(eighty,x,1.0f),5.0f),d100=RemovedIn(kSand,ImpactAt(full,x,1.0f),5.0f);
        Check(d100>d80 && d80>0.0f,"sand: 100% digs deeper than 80% in the same time");
        const float s80=RemovedIn(kSoil,ImpactAt(eighty,x,1.0f),5.0f),s100=RemovedIn(kSoil,ImpactAt(full,x,1.0f),5.0f);
        Check(s100>s80,"soil: 100% digs deeper than 80%");
        const float sb=RemovedIn(kSoil,ImpactAt(burner,2.0f,1.0f),5.0f);
        Check(sb>RemovedIn(kSoil,ImpactAt(full,2.0f,1.0f),5.0f),"the afterburner melts soil the dry jet cannot");
        Check(RemovedIn(kRock,ImpactAt(full,x,1.0f),10.0f)==0.0f,"a dry jet does not melt rock (943 K < 1500 K)");
        Check(RemovedIn(kConcrete,ImpactAt(full,2.0f,1.0f),10.0f)>0.0f,"a dry jet close up spalls concrete");
        Check(RemovedIn(kSoil,ImpactAt(full,70.0f,1.0f),5.0f)==0.0f,"far off nothing happens");
    }

    // ---- the materials' order under the same hot plume (a rocket's, 2 m off)
    {
        const Impact hot=ImpactAt(ExitOf(Cycle::rocket,1.0f,false,1.0f),2.0f,1.0f);
        const float ice=SecondsToRemove(kIce,hot,kMeltLayer),sand=SecondsToRemove(kSand,hot,kMeltLayer);
        const float soil=SecondsToRemove(kSoil,hot,kMeltLayer),grass=SecondsToRemove(kGrass,hot,kMeltLayer);
        const float concrete=SecondsToRemove(kConcrete,hot,kMeltLayer),rock=SecondsToRemove(kRock,hot,kMeltLayer);
        const float metal=SecondsToRemove(kMetal,hot,kMeltLayer);
        std::printf("one layer (%.2f m) under a rocket 2 m off (%.0f K, %.0f kPa): ice %.2f s, sand %.2f, soil %.2f, grass %.2f, "
                    "concrete %.2f, rock %.2f, metal %.2f\n",static_cast<double>(kMeltLayer),static_cast<double>(hot.centre.tempK),
                    static_cast<double>(hot.pressure*1e-3f),static_cast<double>(ice),static_cast<double>(sand),
                    static_cast<double>(soil),static_cast<double>(grass),static_cast<double>(concrete),static_cast<double>(rock),
                    static_cast<double>(metal));
        Check(ice<sand,"ice gives way before sand");
        Check(sand<soil,"sand before soil");
        Check(soil<=grass,"bare soil before turf");
        Check(concrete<rock,"concrete (spalling) before rock");
        Check(soil<rock && grass<rock,"the loose grounds before rock");
        Check(rock<metal,"rock before metal (it leads the heat away)");
    }
    // ---- cooling: a heated patch cools back towards its ambient, the skin glows a while
    {
        const Material& m=MaterialOf(kRock);
        Patch p;
        const Impact hot=ImpactAt(burner,2.0f,1.0f);
        for(int k=0;k<100;++k)Step(p,m,hot.centre.tempK,hot.heatCoeff,0.0f,0.05f,4.0f,1.0f);
        const float heated=p.skinK;
        Check(heated>m.glowK,"rock under an afterburner 2 m off glows within 5 s");
        Step(p,m,kAirK,0.0f,0.0f,1.0f,4.0f,1.0f);
        Check(p.skinK<heated && p.skinK>m.glowK,"a second later: cooler, still glowing");
        Step(p,m,kAirK,0.0f,0.0f,600.0f,4.0f,1.0f);
        Check(p.skinK<400.0f,"ten minutes later: cool (one long implicit step is stable)");
        Check(SteadySkin(MaterialOf(kMetal),hot.centre.tempK,hot.heatCoeff,4.0f)<=MaterialOf(kMetal).removeK,"steady skin capped");
    }

    // ---- the terrain's surface rules
    Check(SurfaceFromTerrain(3,false,true)==kConcrete && SurfaceFromTerrain(0,true,true)==kConcrete,"a building's base: concrete");
    Check(SurfaceFromTerrain(3,true,false)==kPaving && SurfaceFromTerrain(1,true,false)==kGrass &&
          SurfaceFromTerrain(2,true,false)==kConcrete,"a city block's meshes: paving, green, plazas");
    Check(SurfaceFromTerrain(0,false,false)==kSand && SurfaceFromTerrain(1,false,false)==kGrass &&
          SurfaceFromTerrain(2,false,false)==kSoil && SurfaceFromTerrain(3,false,false)==kRock,"ground tiles by hardness");
    Check(&MaterialOf(-1)==&MaterialOf(kSoil) && &MaterialOf(99)==&MaterialOf(kSoil),"out of range: soil");
    Check(!MaterialOf(kMetal).terrain && !MaterialOf(kWater).terrain && !MaterialOf(kPaving).terrain &&
          MaterialOf(kSand).terrain,"only the diggable grounds change the terrain");

    // ---- the throttles
    Check(TraceDue(100,0) && !TraceDue(101,100) && !TraceDue(102,100) && TraceDue(103,100),"rays every 3rd frame");
    Check(!MeltDue(0.2f,0,1000),"less than a layer: not sent");
    Check(MeltDue(0.25f,0,1000) && !MeltDue(0.3f,1000,1400) && MeltDue(0.3f,1000,1500),"a layer, at most every 0.5 s per patch");
    {
        Bucket b;
        int sent=0;
        for(std::uint64_t ms=1000;ms<11000;ms+=10)sent+=b.Take(ms) ? 1 : 0;
        Check(sent>=80 && sent<=8+81,"the global bucket: ~8 events a second");
        Bucket c;
        int burst=0;
        for(int k=0;k<20;++k)burst+=c.Take(5000) ? 1 : 0;
        Check(burst==8,"a burst of at most 8");
    }
    {
        const float area=4.0f,r=CraterRadius(area);
        Check(std::fabs(3.14159265f*r*r/3.0f-area)<1e-3f && std::fabs(CraterDepth(0.25f,area,r)-0.25f)<1e-4f,
              "the crater keeps the patch's volume, its centre the patch's depth");
        const float small=0.5f,rs=CraterRadius(small);
        Check(rs==kMinCrater && std::fabs(CraterDepth(0.25f,small,rs)*3.14159265f*rs*rs/3.0f-0.25f*small)<1e-4f,
              "a narrow patch: the least crater, shallower, the same volume");
        Check(CraterDepth(10.0f,area,r)==kMeltMaxDepth && CraterDepth(0.0f,area,r)==0.0f,"the crater's depth capped");
    }

    // ---- who the stock area hits reach (docs/notes/plume-heat.md 5)
    Check(StockRelation(kTeamPlayer,kTeamFriend)==1 && StockRelation(kTeamPlayer,kTeamEnemy)==2 &&
          StockRelation(kTeamFriend,kTeamEnemy)==2 && StockRelation(kTeamDecoy,kTeamEnemy)==2 &&
          StockRelation(kTeamNeutral,kTeamNeutral)==1 && StockRelation(kTeamVehicle,kTeamPlayer)==0,"the stock relation table");
    for(int t=-1;t<=6;++t)
        Check(!AreaTakes(t,kBuildingTeam),"the building melt takes no game object of any team");
    Check(BreaksBuildings(kBuildingBlast),"the building melt carries the break-building bit (radius >= 3)");
    Check(kBuildingTeam!=-1,"the building melt's team is never -1 (unfiltered)");
    Check(std::fabs(BuildingDamage(kBuildingMeltM3)-225.0f)<1e-3f && BuildingDamage(10.0f)==kBuildingDamageMost && BuildingDamage(-1.0f)==0.0f,
          "the building melt's durability loss: 1500 a m^3, at most 1500 a hit");
    for(int owner:{kTeamPlayer,kTeamFriend}) {
        Check(!AreaTakes(kTeamPlayer,owner) && !AreaTakes(kTeamFriend,owner) && !AreaTakes(owner,owner),
              "a player / friendly plume's heat spares the owner, the player and the friends");
        Check(AreaTakes(kTeamEnemy,owner),"a player / friendly plume's heat burns the enemy");
    }
    Check(!AreaTakes(kTeamEnemy,kTeamEnemy) && AreaTakes(kTeamPlayer,kTeamEnemy) && AreaTakes(kTeamFriend,kTeamEnemy),
          "an enemy plume's heat spares its own, burns the player and the friends");
    Check(!BurnTeamOk(-1) && BurnTeamOk(kTeamPlayer) && BurnTeamOk(kTeamVehicle),"an owner of team -1: no heat damage");
    {
        bool under=true;
        for(float r=0.0f;r<=20.0f;r+=0.25f)
            for(float d=0.0f;d<=80.0f;d+=0.5f) {
                const float b=BurnRadius(r,d);
                under=under && !BreaksBuildings(b) && (b==0.0f || (b>=kDamageBlastLeast && b<=d-kSelfClear+1.0f));
            }
        Check(under,"the heat hit never breaks a structure and keeps off the nozzle's own body");
        Check(BurnRadius(10.0f,40.0f)==kDamageBlastMost && BurnRadius(0.2f,40.0f)==1.0f && BurnRadius(5.0f,3.5f)==0.0f,
              "the heat hit's radius: the impact's, 1 to 2.95 m, none too near the nozzle");
        Check(BurnDamage(kBurnFlux*0.99f,0.25f,1.0f)==0.0f && BurnDamage(1e5f,0.0f,1.0f)==0.0f &&
              BurnDamage(1e5f,0.25f,0.0f)==0.0f,"the heat hit: none under 20 kW/m^2, none for no time or scale 0");
        Check(std::fabs(BurnDamage(1e5f,0.25f,1.0f)-2.5f)<1e-4f && BurnDamage(2e5f,0.25f,1.0f)>BurnDamage(1e5f,0.25f,1.0f),
              "the heat hit: 2 m^2 exposed, 1 a 20 kJ, growing with the flux");
    }

    std::printf("plume_logic_test: %d checks passed\n",checks);
    return 0;
}
