// Synthetic facade tests, using the production full-map sampler and the
// same wind, pressure and room-temperature exchange as the game.
#include "wind_vents.h"
#include "atmosphere.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace {
using namespace crew;
using namespace crew::windflow;
using namespace crew::buildingair;
unsigned tests=0;
void Check(bool ok,const char* name) {
    ++tests;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",name);std::exit(1);}
}
bool Near(float a,float b,float e=.0002f) noexcept {return std::fabs(a-b)<=e;}
Opening Window(float x,float y,float z,float nx,float nz,unsigned part=0) noexcept {
    return {1,part,{x,y,z},{nx,0,nz},2.f,2.f,true,false};
}
Block Box(float x,float y,float z,float hx,float hy,float hz,unsigned part=0) noexcept {
    return {1,part,{x,y,z},{hx,hy,hz}};
}
struct Fixture {
    VentSolver solver;
    Input in;
    std::vector<float> pressure;
    std::shared_ptr<Scene> scene=std::make_shared<Scene>();
    std::shared_ptr<Grid> grid=std::make_shared<Grid>();
    Snapshot out{};
    Fixture() {
        in.mission=1;in.dt=.1f;in.buildings=scene;
        grid->nx=grid->nz=16;grid->minX=grid->minZ=-16.f;grid->dx=grid->dz=2.f;
        grid->serial=1;grid->values.resize(256*(1+kLevels));
        pressure.assign(256*kLevels,0);
        out.grid=grid;
        scene->blocks={Box(0,3,0,5,3,5)};
        scene->openings={Window(-5,2,0,-1,0),Window(5,2,0,1,0,1)};
    }
    void Atmosphere(Value value) {
        std::fill(grid->values.begin()+256,grid->values.end(),value);
    }
    void Update() {
        in.seconds+=in.dt;solver.Step(in,pressure,out);
        in.forces.clear();
    }
    void Change() {
        scene=std::make_shared<Scene>(*scene);
        ++scene->revision;in.buildings=scene;
    }
    const Jet& JetAt(std::size_t index) const {return out.vents.at(index).jet;}
    void Pulse(float y,float dT,float expansion=0.f) {
        in.forces.push_back({{0,y,0},5,{0,0,0,dT},expansion});
    }
};
void Pressure() {
    Fixture f;
    f.Update();
    Check(f.out.vents.size()==4 && f.out.stats.open==2 && f.out.stats.flowing==0,
          "calm openings remain available for wall masks");
    for(const auto& w:f.out.vents)Check(w.jet.speed==0.f,"no pressure from thin air");
    f.Atmosphere({6,0,0,0});f.Update();
    Check(f.JetAt(0).speed<0 && f.JetAt(2).speed>0,"windward intake, leeward outlet");
    Check(f.out.stats.flowing==2 && f.out.stats.apertures==2 && f.out.stats.maxImbalance<.0001f,
          "balanced double opening");
    const float expected=.62f*6.f*std::sqrt((.72f+.35f)*.5f);
    Check(Near(f.JetAt(2).speed,expected) && Near(f.JetAt(0).speed,-expected),"orifice law at common height");
    Check(Near(f.JetAt(0).center[1],1.5f) && Near(f.JetAt(1).center[1],2.5f) &&
          Near(f.JetAt(0).halfHeight,.5f) && Near(f.JetAt(0).halfWidth,1.f),"half-opening geometry");
    f.Atmosphere({-6,0,0,0});f.Update();
    Check(Near(f.JetAt(2).speed,-expected) && Near(f.JetAt(0).speed,expected),"wind reversal");
    f.Atmosphere({0,0,5.f,0});f.Update();
    Check(f.out.stats.maxWindowSpeed<.0001f,"equal tangential pressures do not create through-flow");
    f.Atmosphere({});
    for(unsigned n=0;n<f.pressure.size();++n)f.pressure[n]=(n%16<8 ? 5.f : -5.f);
    f.Update();
    Check(f.JetAt(2).speed>1.f && f.JetAt(0).speed< -1.f,"outdoor pressure alone forces cross-flow");
    std::fill(f.pressure.begin(),f.pressure.end(),11.f);f.Update();
    Check(f.out.stats.flowing==0,"constant pressure drop cancels");
    std::fill(f.pressure.begin()+256,f.pressure.end(),31.f);f.Update();
    Check(f.JetAt(0).speed>0 && f.JetAt(1).speed<0,"pressure interpolation between altitude layers");
    f.pressure.clear();
    f.Atmosphere({6,0,0,0});
    f.Change();f.scene->openings[0].width=.5f;f.Update();
    Check(Near(-.5f*f.JetAt(0).speed,2.f*f.JetAt(2).speed) && f.out.stats.maxImbalance<.00001f,
          "unequal areas balance mass rather than velocity");
    const double magnitude=f.JetAt(0).speed;
    f.Change();
    for(auto& o:f.scene->openings){o.center[0]+=2048;o.center[1]-=150;o.center[2]+=768;}
    for(auto& b:f.scene->blocks){b.center[0]+=2048;b.center[1]-=150;b.center[2]+=768;}
    f.scene->origin[0]=2048;f.scene->origin[1]=-150;f.scene->origin[2]=768;
    f.Update();
    Check(std::fabs(f.JetAt(0).speed-magnitude)<1.e-5 && f.JetAt(0).center[0]==-5 &&
          f.JetAt(0).center[1]==1.5f && f.JetAt(0).center[2]==0,"room coordinates stable through rebase");
    f.Change();f.scene->openings[0].open=false;f.scene->openings[0].broken=true;f.Update();
    Check(f.out.vents.size()==2 && f.out.vents[0].part==1 && f.out.stats.flowing==0,
          "a broken fitting over a sealed wall stays sealed");
    f.Change();f.scene->openings[0].open=true;f.Update();
    Check(f.out.vents.size()==4 && f.out.stats.flowing==2,"verified broken opening carries pressure");
    f.Change();f.scene->openings.clear();f.Update();
    Check(f.out.vents.empty() && !f.out.stats.open && !f.out.stats.maxWindowSpeed,"destruction clears prior jets");
    f.in.buildings.reset();f.Update();Check(f.out.vents.empty(),"no map no ventilation");
}
void Elevation() {
    auto wind=[](float datum,float floor) {
        Fixture f;f.in.datum=datum;
        for(auto& b:f.scene->blocks)b.center[1]+=floor;
        for(auto& o:f.scene->openings)o.center[1]+=floor;
        for(unsigned i=0;i<256;++i)f.grid->values[i].x=floor;
        for(unsigned i=0;i<f.pressure.size();++i)f.pressure[i]=(i%16<8 ? 5.f : -5.f);
        f.Update();
        return f.JetAt(2).speed;
    };
    const float sea=wind(0,0),hill=wind(8053,0);
    Check(hill>sea*1.4f && Near(hill,wind(0,8053)) && Near(sea,wind(8053,-8053)),
          "same pressure drop uses absolute altitude density, including low valleys");
}
void Thermal() {
    Fixture f;f.scene->openings.resize(1);
    f.Pulse(2,60);f.Update();
    Check(f.out.stats.open==1 && f.JetAt(0).speed<0 && f.JetAt(1).speed>0,"stack effect within one window");
    const float hot=f.JetAt(1).heat;
    Check(hot>10.f && f.JetAt(0).heat==0.f && f.out.stats.maxImbalance<.00001f,"intake and exhaust temperatures");
    const auto air=atmo::LayerAt(3.f);
    const float mass=air.rho*f.JetAt(0).speed+air.DensityAt(hot)*f.JetAt(1).speed;
    Check(std::fabs(mass)<.00001f,"mass conservation with different densities");
    const float peak=f.out.stats.maxWindowSpeed;
    for(int k=0;k<80;++k)f.Update();
    Check(f.JetAt(1).heat>0 && f.JetAt(1).heat<hot && f.out.stats.maxWindowSpeed<peak,"warm room mixes and cools");
    f.Change();f.scene->openings[0].open=false;f.Update();
    Check(f.out.vents.empty(),"closed even with indoor heat");
    f.Change();f.scene->openings[0].open=true;f.Update();
    Check(f.JetAt(1).heat>0,"room keeps heat over a geometry revision");
    ++f.in.mission;f.Update();
    Check(!f.out.stats.flowing,"new mission does not inherit a hot facade");
    f.Pulse(2,-25.f);f.Update();
    Check(f.JetAt(0).speed>0 && f.JetAt(1).speed<0 && f.JetAt(0).heat<0,"cold zone reverses stack effect");
    f.in.seconds=0;f.Update();
    Check(f.out.stats.maxWindowSpeed==0,"rewinding the mission clock resets room state");
    f.Pulse(2,0,35);f.Update();
    Check(f.JetAt(0).speed>0 && f.JetAt(1).speed>0 && f.out.stats.maxImbalance<.0001f,
          "a pressure pulse in a room vents stored air");
    const auto pulse=f.out.stats.maxWindowSpeed;
    f.Update();Check(f.out.stats.maxWindowSpeed<pulse,"impulse is not reapplied");
    for(int k=0;k<100;++k)f.Update();
    Check(f.out.stats.flowing==0,"overpressure relaxes");
    f.in.dt=0;f.Pulse(2,30.f,30.f);f.Update();
    Check(f.out.stats.flowing==0,"paused solve does not inject power again");
}
void Buildings() {
    Fixture f;
    f.scene->blocks.push_back(Box(0,3,0,5,.15f,5,2));
    f.scene->openings[1].center[1]=4.5f;
    f.scene->openings[0].center[1]=1.5f;
    f.Atmosphere({5,0,0,0});f.Update();
    Check(f.out.stats.flowing==0,"a spanning slab separates storeys");
    f.Pulse(1.6f,50);f.Update();
    Check(f.out.stats.flowing==1 && f.JetAt(1).heat>0 && f.JetAt(3).heat==0,"separate temperatures on each storey");
    f.Change();f.scene->blocks.pop_back();f.Update();
    Check(f.out.stats.flowing==2 && f.JetAt(3).heat>0,"collapsed slab connects pressure and thermal volumes");
    f.Change();f.scene->blocks.push_back(Box(0,3,0,1.25f,.1f,5,3));f.Update();
    Check(f.out.stats.flowing==2,"a beam is not a complete slab");
    Fixture shared;
    shared.scene->openings[1].building=2;
    auto block=Box(0,3,0,7,3,7);
    block.building=2;shared.scene->blocks.push_back(block);
    shared.Atmosphere({8,0,0,0});shared.Update();
    Check(shared.out.stats.flowing==0,"unrelated buildings do not share pressure");
    shared.Pulse(3,60,40);shared.Update();
    Check(shared.out.stats.flowing==1 && shared.JetAt(2).speed==0.f,
          "overlap assigns the source to exactly one room");
    Fixture bad;bad.scene->openings[0].normal[0]=0.f;bad.scene->openings[1].height=-1.f;
    bad.Update();Check(!bad.out.stats.open && bad.out.vents.empty(),"invalid apertures cannot open");
    Fixture empty;empty.scene->blocks.clear();empty.Atmosphere({0,0,10,0});
    empty.scene->openings={Window(0,2,-5,0,-1),Window(0,2,5,0,1)};
    empty.Update();Check(empty.out.stats.flowing==2 && empty.JetAt(0).speed<0,
          "actual open geometry does not depend on optional hull proxies");
}
void Partitions() {
    Fixture f;
    f.scene->blocks.push_back(Box(0,3,0,.1f,3,5,7));
    f.Atmosphere({6,0,0,0});f.Update();
    Check(f.out.stats.flowing==0,"full interior wall separates pressure");
    f.in.forces.push_back({{-2,2,0},3,{0,0,0,50},24});
    f.Update();
    Check(f.out.stats.flowing==1 && f.JetAt(1).heat>0 && f.JetAt(3).heat==0,
          "indoor blast does not cross sealed wall");
    f.Change();f.scene->blocks.pop_back();f.Update();
    Check(f.out.stats.flowing==2 && f.JetAt(3).heat>0,"demolition merges volumes and transfers heat");
    Fixture gap;gap.scene->blocks.push_back(Box(0,3,0,.1f,3,3,7));
    gap.Atmosphere({6,0,0,0});gap.Update();
    Check(gap.out.stats.flowing==2,"partial partition retains passage");
}
void DoorNetwork() {
    Fixture f;
    f.scene->blocks.push_back(Box(0,3,0,.1f,3,5,7));
    f.scene->openings.push_back(Window(0,2,0,1,0,7));
    f.Atmosphere({6,0,0,0});f.Update();
    Check(f.out.stats.indoorLinks==1 && f.out.stats.pressureRooms==2 && f.out.stats.flowing==3,
          "two rooms share one verified door, two exterior windows");
    const float expected=.62f*6.f*std::sqrt((.72f+.35f)/3.f);
    Check(f.out.vents.size()==6 && !f.out.vents[0].internal && !f.out.vents[2].internal && f.out.vents[4].internal &&
          Near(f.JetAt(0).speed,-expected) && Near(f.JetAt(2).speed,expected) && Near(f.JetAt(4).speed,expected),
          "three equal apertures in series divide the pressure drop in thirds");
    Check(f.out.stats.maxImbalance<.0001f && f.out.stats.interRoomMass>0.,"door mass balances on both sides");
    f.Atmosphere({-6,0,0,0});f.Update();
    Check(Near(f.JetAt(4).speed,-expected),"door direction reverses with the exterior");
    f.Change();f.scene->openings[2].open=false;f.Update();
    Check(!f.out.stats.indoorLinks && !f.out.stats.flowing && f.out.vents.size()==4,"closing the door separates the rooms");
    f.Change();f.scene->openings[2].open=true;f.scene->openings[2].normal[0]=-1;
    f.scene->openings[2].width=.5f;f.Update();
    Check(f.JetAt(4).speed>0 && Near(f.JetAt(4).speed,-4.f*f.JetAt(2).speed),"reverse normal and narrow doorway");
    f.Change();
    for(auto& o:f.scene->openings){o.center[0]+=4000;o.center[2]-=12000;}
    for(auto& b:f.scene->blocks){b.center[0]+=4000;b.center[2]-=12000;}
    f.scene->origin[0]=4000;f.scene->origin[2]=-12000;f.Update();
    Check(f.out.stats.indoorLinks==1 && Near(f.JetAt(4).center[0],0.f) && f.JetAt(4).speed>0,"door survives rebase");
    Fixture isolated;
    isolated.scene->blocks.push_back(Box(0,3,0,.1f,3,5,7));
    isolated.scene->openings={Window(0,3,0,1,0,7)};
    isolated.in.forces.push_back({{-2,2,0},4,{0,0,0,50},0});
    isolated.Update();
    Check(isolated.out.vents.size()==2 && isolated.JetAt(0).speed<0 && isolated.JetAt(1).speed>0 &&
          isolated.out.stats.maxImbalance<.0001f,"a hot sealed room pair exchanges through one door");
    isolated.Update();
    Check(isolated.JetAt(0).heat>0 && isolated.JetAt(1).heat>isolated.JetAt(0).heat,"room-to-room enthalpy transfer");
    isolated.in.forces.push_back({{-2,2,0},4,{0,0,0,0},55});
    isolated.Update();
    Check(isolated.out.stats.maxImbalance<.0001f && isolated.out.stats.interRoomMass>0.,
          "implicit compression conserves the mass of the sealed pair");
    Fixture annexe;
    annexe.scene->blocks.push_back(Box(0,3,0,.1f,3,5,7));
    annexe.scene->openings={Window(0,3,0,1,0,7)};
    annexe.in.bounds={-64,-64,128,128,0,16,16};
    annexe.in.serial=1;annexe.in.seconds=.1;
    annexe.in.forces.push_back({{-2,2,0},4,{0,0,0,50},20});
    Solver map;
    auto result=map.Step(annexe.in);
    Check(result && result->stats.interRoomMass>0 && !result->stats.intake && !result->stats.outflow,
          "internal door cannot inject duplicate mass into the outdoor domain");
    Fixture corridor;
    for(unsigned k=0;k<8;++k) {
        const float x=float(k)-3.5f;
        corridor.scene->blocks.push_back(Box(x,3,0,.05f,3,5,100+k));
        corridor.scene->openings.push_back(Window(x,2,0,1,0,100+k));
    }
    corridor.Atmosphere({6,0,0,0});corridor.Update();
    const float slow=.62f*6.f*std::sqrt((.72f+.35f)/10.f);
    Check(corridor.out.stats.indoorLinks==8 && corridor.out.stats.pressureRooms==9 &&
          corridor.out.stats.maxImbalance<.0001f && Near(corridor.JetAt(0).speed,-slow),
          "long corridor transports the same amount through every room");
}
void NetworkStress(int trials) {
    unsigned seed=22551;
    const auto random=[&]() {seed=seed*1664525u+1013904223u;return float(seed>>8)/16777216.f;};
    double largest=0;
    for(int n=0;n<trials;++n) {
        Fixture f;
        const unsigned doors=1u+n%8;
        for(unsigned i=0;i<doors;++i) {
            const auto x=float(i)-3.5f;
            f.scene->blocks.push_back(Box(x,3,0,.05f,3,5,100+i));
            auto p=Window(x,1.5f+random()*3,0,1,0,100+i);
            p.width=.26f+random()*8.f;p.height=.26f+random()*2.f;
            f.scene->openings.push_back(p);
        }
        for(auto& v:f.pressure)v=random()*8000-4000;
        for(auto& v:f.grid->values)v={random()*145.f-70.f,0,random()*145.f-70.f,random()*90.f-30.f};
        f.Atmosphere({random()*145.f-70.f,0,random()*145.f-70.f,random()*90.f-30.f});
        if(n%3==0)f.in.forces.push_back({{.5f,3.f,0.f},3,{0,0,0,random()*90.f-30.f},random()*90.f});
        if(n%5==0)f.scene->openings[0].open=f.scene->openings[1].open=false;
        f.Update();
        largest=(std::max)(largest,double(f.out.stats.maxImbalance));
        Check(f.out.stats.indoorLinks==doors && std::isfinite(f.out.stats.maxImbalance) && f.out.stats.maxImbalance<.0001f,
              "random saturated pressure and thermal network closes the mass balance");
    }
    std::printf("pressure networks %d, worst %.8f kg/s\n",trials,largest);
}
void Coupled() {
    // Exercise the actual mission solver, vent index and the transition to
    // the local wind grids. An opening is visible even to a distant camera.
    Fixture f;
    f.in.bounds={-64,-64,128,128,0,16,16};
    f.in.inflow={5,0,1,0};
    f.in.serial=1;f.in.seconds=.1;
    Solver world;
    auto field=world.Step(f.in);
    Check(field && field->stats.open==2 && field->vents.size()==4,"global solver includes both windows");
    Check(field->stats.flowing==2 && field->stats.maxImbalance<.0001f,"coarse and aperture pressure couple");
    if(field->vents.empty())return;
    const auto& jet=field->vents.front().jet;
    const auto& point=jet.center;
    const auto nearby=field->At(point[0],point[1],point[2]);
    Check(nearby.whistle>0 && Near(nearby.flow.x*jet.normal[0]+nearby.flow.z*jet.normal[2],jet.speed),
          "window pressure reaches the local sound and velocity query");
    Check(field->At(point[0],point[1],point[2],false).whistle==0,"background sampler excludes subgrid jet");
    Ventilation windows;
    const float offset[]={1024,-64,2048};
    const float shifted[]={point[0]+offset[0],point[1]+offset[1],point[2]+offset[2]};
    field->Nearby(shifted,offset,windows);
    Check(windows.jets.size()==4 && Near(windows.jets[0].center[0],shifted[0]) &&
          Near(windows.jets[0].center[1],shifted[1]),"local forcing tracks the shifted room origin");
    f.Change();
    for(auto& o:f.scene->openings)o.open=false;
    ++f.in.serial;f.in.seconds+=.1;
    auto closed=world.Step(f.in);
    Check(closed && closed->vents.empty() && !closed->At(point[0],point[1],point[2]).whistle,"closing replaces the old field");
    Check(field->vents.size()==4,"previous snapshot remains immutable");
}
void Stress(unsigned count,bool timing) {
    Fixture f;
    f.scene->blocks.clear();f.scene->openings.clear();
    unsigned state=1;
    const auto random=[&](){state=state*1664525u+1013904223u;return float(state>>8)/16777216.f;};
    for(unsigned i=0;i<count;++i) {
        auto w=Window(i%2 ? -5.f:5.f,1.f+random()*7,random()*8-4,i%2 ? -1.f:1.f,0.f,i);
        w.building=1+i/17;w.width=.45f+random()*1.7f;w.height=.6f+random()*1.8f;
        w.broken=i%7==0;w.open=i%9!=0;f.scene->openings.push_back(w);
    }
    for(auto& v:f.pressure)v=random()*35.f-15.f;
    for(auto& v:f.grid->values)v={random()*24.f-12.f,0,random()*18.f-9.f,random()*42.f-12.f};
    f.Update();
    Check(f.out.stats.apertures==count && f.out.stats.open==count-(count+8)/9,"one count per aperture");
    Check(f.out.vents.size()==2ull*f.out.stats.open,"one flux per half-aperture");
    Check(f.out.stats.maxImbalance<.0001f && f.out.stats.maxWindowSpeed<=36.f,"bounded network solve");
    for(const auto& w:f.out.vents)if(!(w.jet.reach<=16.f && w.jet.reach>=1.f && std::isfinite(w.jet.speed)))
        Check(false,"finite bounded jet");
    if(!timing)return;
    using Clock=std::chrono::steady_clock;
    std::vector<double> measured;
    for(unsigned i=0;i<21;++i) {
        f.pressure[i]=random()*3.f;
        const auto t=Clock::now();f.Update();
        const auto w=std::chrono::duration<double,std::micro>(Clock::now()-t).count();
        measured.push_back(w);
    }
    std::sort(measured.begin(),measured.end());
    std::printf("%u windows, %u open, %u flowing, error %.8f kg/s, median %.3f us p95 %.3f us\n",
                count,f.out.stats.open,f.out.stats.flowing,double(f.out.stats.maxImbalance),measured[10],measured[19]);
}
} // namespace
int main(int argc,char** argv) {
    const bool timing=argc==2 && std::strcmp(argv[1],"--timing")==0;
    Pressure();Elevation();Thermal();Buildings();Partitions();DoorNetwork();NetworkStress(timing ? 20000 : 1000);Coupled();Stress(64,timing);Stress(800,timing);Stress(13058,timing);
    std::printf("wind_vents: %u checks passed\n",tests);
    return 0;
}
