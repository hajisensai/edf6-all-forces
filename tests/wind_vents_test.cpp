// Synthetic facade tests, using the production full-map sampler and the
// same wind, pressure and room-temperature exchange as the game.
#include "wind_vents.h"
#include "building_airflow_compile.h"
#include "atmosphere.h"
#include "wind_listener_fields.inc"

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
void SourceIsolation() {
    SourceBatch batch;
    const float moved[]={1024,-64,4096};
    const float left[]={1025.875f,-62,4096},right[]={1026.125f,-62,4096};
    const float direction[]={1,0,0};
    const float bad[]={0,std::numeric_limits<float>::infinity(),0};
    batch.Add(left,moved,3,bad,1,30,0);
    batch.Add(bad,moved,3,direction,1,30,0);
    Check(batch.data.empty(),"non-finite source cannot contaminate a later injection");
    // Both points were previously assigned to the same 5 x 4 x 5 m
    // source bucket. The wall at x=2 leaves them 12.5 cm on each side.
    batch.Add(left,moved,3,direction,2,45,0);
    batch.Add(right,moved,2,nullptr,0,-15,0);
    Check(batch.data.size()==2 && batch.data[0].point[0]==1.875f && batch.data[1].point[0]==2.125f &&
          batch.data[0].radius==3 && batch.data[1].radius==2 && batch.data[0].impulse.x==2 &&
          batch.data[1].impulse.x==0,"subcell source positions and radii survive rebase");
    Fixture wall;wall.scene->blocks.push_back(Box(2,3,0,0,3,5,9));
    wall.in.forces=batch.data;wall.Update();
    Check(wall.out.stats.pressureRooms==2 && wall.JetAt(1).heat>0 && wall.JetAt(2).heat<0 &&
          wall.JetAt(1).speed>0 && wall.JetAt(3).speed<0,"coplanar wall keeps opposed thermal impulses separate");
    batch.data.clear();
    const float low[]={1025,-61.125f,4096},high[]={1025,-60.875f,4096};
    batch.Add(low,moved,2,nullptr,0,45,0);
    batch.Add(high,moved,2,nullptr,0,-15,0);
    Fixture floor;floor.scene->blocks.push_back(Box(0,3,0,5,0,5,9));
    floor.scene->openings[0].center[1]=1.5f;floor.scene->openings[1].center[1]=4.5f;
    floor.in.forces=batch.data;floor.Update();
    Check(floor.out.stats.pressureRooms==2 && floor.JetAt(1).heat>0 && floor.JetAt(2).heat<0,
          "coplanar slab keeps upper and lower sources separate");
    Fixture alone;alone.scene->blocks={Box(-5,3,0,0,3,5,9)};
    alone.Atmosphere({6,0,0,0});alone.Update();
    Check(alone.out.stats.pressureRooms==1 && alone.out.stats.flowing==2,
          "one surviving facade cannot reduce the room to zero volume");
    batch.data.clear();
    for(unsigned i=0;i<4096;++i) {
        const float far[]={2048+float(i)*10,-61,4096};
        batch.Add(far,moved,3,nullptr,0,2,0);
    }
    batch.Add(right,moved,3,nullptr,0,45,8);
    Fixture barrage;barrage.in.forces.swap(batch.data);barrage.Update();
    Check(batch.skipped==0 && barrage.out.stats.flowing==2 && barrage.JetAt(1).heat>0,
          "a late indoor blast survives 4096 simultaneous remote sources");
}
void SourceDistrict(bool timing) {
    Fixture f;f.scene->blocks.clear();f.scene->openings.clear();
    const auto add=[&](Block block,Opening w) {
        block.building=w.building=f.scene->blocks.size()+1;
        f.scene->blocks.push_back(block);f.scene->openings.push_back(w);
    };
    // Equal volume, same centre, different footprints. The original
    // order selects the broad building over the compact one only on ties.
    add(Box(0,3,0,100,3,.25f),Window(100,2,0,1,0));
    add(Box(0,3,0,5,3,5),Window(5,2,0,1,0));
    add(Box(-400,3,0,120,3,4),Window(-280,2,0,1,0));
    auto rotated=Box(32800,3,-512,35,3,35);
    rotated.axisX[0]=rotated.axisZ[2]=.8f;rotated.axisX[2]=.6f;rotated.axisZ[0]=-.6f;
    add(rotated,Window(32828,2,-491,.8f,.6f));
    for(unsigned i=0;i<1024;++i) {
        const float x=128+float(i%32)*32,z=128+float(i/32)*32;
        add(Box(x,3,z,5,3,5),Window(x+5,2,z,1,0));
    }
    f.in.forces={{{0,2,0},3,{0,0,0,10},0},{{-290,2,0},3,{0,0,0,10},0},
                 {{32847.6f,2,-518.8f},3,{0,0,0,10},0}};
    f.Update();
    Check(f.out.vents.size()==2056 && f.JetAt(1).heat>0 && f.JetAt(3).heat==0 &&
          f.JetAt(5).heat>0 && f.JetAt(7).heat>0,
          "ordinary, rotated and wide room footprints retain exact containment and overlap order");
    std::vector<Force> shots;
    for(unsigned i=0;i<4096;++i)
        shots.push_back({{128+float(i%32)*32,2,128+float((i/32)%32)*32},3,{0,0,0,10},0});
    using Clock=std::chrono::steady_clock;
    std::vector<double> costs;
    for(unsigned n=0;n<(timing ? 13u : 1u);++n) {
        f.in.forces=shots;
        const auto start=Clock::now();f.Update();
        costs.push_back(std::chrono::duration<double,std::micro>(Clock::now()-start).count());
    }
    for(std::size_t i=9;i<f.out.vents.size();i+=2)
        Check(f.JetAt(i).heat>0,"an impulse reached every intended room");
    if(timing) {
        std::sort(costs.begin(),costs.end());
        std::printf("4096 sources, 1028 rooms including pressure exchange, median %.2f us\n",costs[6]);
    }
}
void RampNetwork() {
    const auto decks=[](Fixture& f,float width) {
        f.scene->blocks={Box(0,3.5f,0,5,3.5f,5)};
        f.scene->openings={Window(-5,1.5f,0,-1,0),Window(5,5.5f,0,1,0)};
        f.scene->ramps={{1,0,0,3,4,7,width,3,8,0,0,1,0}};
    };
    Fixture f;decks(f,4);f.Update();
    const auto& d=f.out.stats;
    Check(d.deckZones==2 && d.rampLinks==1 && d.pressureRooms==2 && !d.indoorLinks && !d.sealedHalls &&
          !f.out.chambers && !d.rampMass && !d.flowing && f.out.vents.size()==4,
          "open storeys neither manufacture rooms nor draw a window jet on the ramp");
    Check(std::abs(d.rampArea-12.*8./std::hypot(8.,4.))<1.e-6,
          "the ramp throat area is perpendicular to the actual incline");
    f.Atmosphere({6,0,0,0});f.Update();
    const double forward=d.rampMass;
    Check(f.JetAt(0).speed<0 && f.JetAt(2).speed>0 && forward>0 && d.maxImbalance<.0001f &&
          std::abs(forward+f.JetAt(0).speed*4.*atmo::Density(1.5f)*f.in.dt)<.00001,
          "all intake from the lower window reaches the upper exhaust through the ramp");
    Check(f.out.ramps.size()==1 && f.out.ramps[0].lowOpen==1 && f.out.ramps[0].highOpen==1 &&
          f.out.ramps[0].up==forward && !f.out.ramps[0].down && f.out.ramps[0].area==d.rampArea,
          "the reported positive mass is directed up the incline");
    Fixture narrow;decks(narrow,.5f);narrow.Atmosphere({6,0,0,0});narrow.Update();
    Check(narrow.out.stats.rampMass>0 && narrow.out.stats.rampMass<forward*.75,
          "narrower measured clearance throttles the two-storey exchange");
    f.Atmosphere({-6,0,0,0});f.Update();
    Check(f.JetAt(0).speed>0 && f.JetAt(2).speed<0 && d.rampMass>0 && d.maxImbalance<.0001f,
          "a reversed exterior gradient reverses both ramp endpoints");
    Check(f.out.ramps.size()==1 && f.out.ramps[0].down==d.rampMass && !f.out.ramps[0].up,
          "the reversed mass carries no remnant of the old direction");
    f.Atmosphere({6,0,0,0});f.Pulse(1.5f,28.f);f.Update();f.Update();
    Check(f.JetAt(2).heat>0 && f.JetAt(2).heat<28 && d.maxImbalance<.0001f,
          "an indoor pulse reaches the other storey only through the same mass flow");
    Fixture blocked;decks(blocked,4);
    auto foreign=Box(0,3.5f,0,1,2,1);foreign.building=9;
    blocked.scene->blocks.push_back(foreign);blocked.Update();
    Check(!blocked.out.stats.rampLinks && !blocked.out.stats.deckZones && blocked.out.ramps.empty(),
          "a separate object intruding into the route withdraws the claim");
    blocked.Change();
    blocked.scene->ramps.push_back({1,0,4,7,8,11,4,3,8,24,0,1,0});blocked.Update();
    Check(!blocked.out.stats.deckZones && !blocked.out.stats.rampLinks,
          "an orphaned lower deck is not silently merged with a surviving upper pair");
    blocked.Change();blocked.scene->ramps.pop_back();
    blocked.scene->blocks.pop_back();blocked.scene->geometryRevision=5;
    blocked.Atmosphere({6,0,0,0});blocked.Update();
    Check(blocked.out.stats.rampLinks==1 && blocked.out.stats.rampMass>0,"removing the obstruction restores the route");
    blocked.Change();blocked.scene->openings[1].open=false;blocked.Update();
    Check(blocked.out.stats.rampLinks==1 && blocked.out.stats.open==1 &&
          blocked.out.stats.rampMass<.000001 && !blocked.out.stats.flowing,
          "a collision-only window closure keeps the real ramp but removes forced flow");
    blocked.Change();blocked.scene->openings[1].open=true;blocked.Update();
    Check(blocked.out.stats.rampLinks==1 && blocked.out.stats.rampMass>0,
          "a collision-only refresh does not duplicate or lose a ramp");
}
void RampField() {
    double worst=0;
    for(float sign:{-1.f,1.f})for(float wind:{-6.f,6.f}) {
        Fixture f;
        f.scene->blocks={Box(0,3.5f,0,5,3.5f,5)};
        f.scene->openings={Window(-5,1.5f,0,-1,0),Window(5,5.5f,0,1,0)};
        f.scene->ramps={{1,0,0,3,4,7,4,3,8,0,0,.8f,.6f,sign}};
        f.Atmosphere({wind,0,0,0});f.Update();
        const auto path=f.out.ramps[0];
        const double length=std::hypot(8.,4.);
        const auto point=[&](double side,double height,double along) {
            return std::array<float,3>{float(1.6*side-2.4*along*sign),float(3.5+2*along+1.5*height),
                                       float(1.2*side+3.2*along*sign)};
        };
        const auto sample=[&](double u,double h,double v,bool active=true) {
            const auto p=point(u,h,v);
            return f.out.At(p[0],p[1],p[2],active).flow;
        };
        const auto axial=[&](Value v) {return (8*sign*(.8*v.z-.6*v.x)+4*v.y)/length;};
        const auto center=sample(0,0,0);
        Check(center.y*wind>0 && center.x*wind*sign<0 && center.z*wind*sign>0 &&
              Near(center.y,.5f*sign*(.8f*center.z-.6f*center.x),.00001f),
              "the centre follows the real rising tangent and reverses with the pressure gradient");
        Check(sample(0,0,0,false).x==wind && sample(0,0,0,false).y==0,
              "the ambient sampler never receives a second copy of the ramp flux");
        const auto a=point(0,-.1,0),b=point(.02,-.2,.1),c=point(0,.1,0),d=point(1.1,-.2,.1);
        Check(f.out.SharesAir(a.data(),b.data()) && !f.out.SharesAir(a.data(),c.data()) &&
              !f.out.SharesAir(a.data(),d.data()),"a stale ear sample cannot cross a deck, side wall or half stream");
        // Test the integral against a non-uniform three-component
        // outdoor flow. Integrate both halves independently, through
        // three vertical cuts normal to the horizontal run.
        for(unsigned i=256;i<f.grid->values.size();++i) {
            const float x=float(i%16)-8.f,z=float((i/16)%16)-8.f;
            f.grid->values[i]={wind+.13f*x,.7f-.22f*z,.18f*x+.11f*z,.5f*x};
        }
        for(double v:{-.45,0.,.45})for(int k=0;k<2;++k) {
            constexpr int n=44;
            double x=0,y=0,z=0;
            for(int j=0;j<=n;++j)for(int i=0;i<=n;++i) {
                const auto rule=[](int q){return q==0 || q==n ? 1 : (q&1) ? 4 : 2;};
                const double factor=rule(i)*rule(j)/(9.*n*n);
                const auto q=sample(2.*i/n-1.,double(j)/n+k-1.,v);
                x+=q.x*factor;y+=q.y*factor;z+=q.z*factor;
            }
            const double target=path.speed[k]/length;
            const auto error=(std::max)({std::abs(x+target*4.8*sign),std::abs(y-target*4),std::abs(z-target*6.4*sign)});
            worst=(std::max)(worst,error);
            Check(error<.000025,"background and ramp do not double-count any signed section component");
        }
        const auto close=[](Value p,Value q) {
            return Near(p.x,q.x,.002f) && Near(p.y,q.y,.002f) && Near(p.z,q.z,.002f) && Near(p.heat,q.heat,.002f);
        };
        for(const double side:{-1.,1.}) {
            const auto in=side*.99999,out=side*1.00001;
            Check(close(sample(in,.2,0),sample(out,.2,0)) && close(sample(.4,in,0),sample(.4,out,0)) &&
                  close(sample(.3,.2,in),sample(.3,.2,out)),"the clear passage rejoins local conditions at all six edges");
            Check(close(sample(out,.2,0),sample(out,.2,0,false)) && close(sample(.3,out,0),sample(.3,out,0,false)),
                  "samples immediately behind the wall or above the roof remain exterior");
        }
        Check(close(sample(.2,-.00001,.1),sample(.2,.00001,.1)),"unequal half velocities meet continuously");
        f.Change();for(auto& opening:f.scene->openings)opening.open=false;
        f.Atmosphere({});f.Pulse(1.5f,30.f);f.Update();
        const auto& exchange=f.out.ramps[0];
        Check(f.out.vents.empty() && exchange.up>0 && exchange.down>0 &&
              axial(sample(0,-.5,0))*axial(sample(0,.5,0))<0 && close(sample(0,-.00001,0),sample(0,.00001,0)) &&
              sample(0,.5,0).heat>sample(0,-.5,0).heat,
              "an internal heated ramp supports continuous counterflow without an exterior jet");
    }
    std::printf("ramp section worst vector error %.9g m/s\n",worst);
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
    // Area 4 m², separation 5 m and room volume 300 m³. Each
    // through-flow contributes U*4*5/300 to its room's volume mean.
    Check(f.out.roomAir.size()==2 && Near(f.out.roomAir[0].x,expected/15.f) && Near(f.out.roomAir[1].x,expected/15.f) &&
          Near(f.out.At(-2,2,4,false).flow.x,6.f),"door and facade volume moments recover the through-flow");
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
    Fixture planar;planar.scene->blocks.push_back(Box(0,3,0,0,3,5,7));
    planar.scene->openings.push_back(Window(0,2,0,1,0,7));
    planar.Atmosphere({6,0,0,0});planar.Update();
    Check(planar.out.stats.indoorLinks==1 && Near(planar.JetAt(4).speed,expected),
          "verified doorway through a planar partition uses the same pressure law");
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
double Section(const Snapshot& field,float x) {
    // Midpoint quadrature resolves each 1 m tall half opening with two
    // samples. The chamber cross section is 6 m tall and 10 m wide.
    double volume=0;
    for(int y=0;y<12;++y)for(int z=0;z<20;++z)
        volume+=.25*field.At(x,.25f+.5f*y,-4.75f+.5f*z).flow.x;
    return volume;
}
double Divergence(const Snapshot& field,float x,float y,float z) {
    const float h=.01f;
    return ((field.At(x+h,y,z).flow.x-field.At(x-h,y,z).flow.x)+
            (field.At(x,y+h,z).flow.y-field.At(x,y-h,z).flow.y)+
            (field.At(x,y,z+h).flow.z-field.At(x,y,z-h).flow.z))/(2.*h);
}
void Shell(Fixture& f,float depth=5.f) {
    f.scene->blocks={Box(-5,3,0,0,3,depth,0),Box(5,3,0,0,3,depth,1),
                     Box(0,3,-depth,5,3,0,2),Box(0,3,depth,5,3,0,3)};
}
void SpatialRooms() {
    Fixture f;
    f.scene->blocks.push_back(Box(0,3,0,.1f,3,5,7));
    f.scene->openings.push_back(Window(0,2,0,1,0,7));
    f.Atmosphere({6,0,0,0});f.Update();
    Check(f.out.stats.spatialRooms==2 && f.out.stats.spatialFaces==8 && !f.out.stats.irregularRooms,
          "one door contributes two signed half openings on each side");
    const auto speed=f.JetAt(4).speed;
    const float listener[]={-.1f,1.5f,0},within[]={-.8f,1.5f,0},across[]={.1f,1.5f,0};
    Check(f.out.SharesAir(listener,within) && !f.out.SharesAir(listener,across) &&
          !f.out.SharesAir(across,listener),"a nearby ear cannot borrow another pressure zone");
    const auto axis=f.out.At(-2.5f,1.5f,0).flow,edge=f.out.At(-2.5f,1.5f,4).flow;
    Check(axis.x>f.out.roomAir[0].x && edge.x<f.out.roomAir[0].x && edge.x>0 && axis.x<speed,
          "a through jet peaks on the window axis and spreads near the wall");
    Check(Near(f.out.At(-5,1.5f,0).flow.x,speed) && f.out.At(-5,1.5f,4).flow.x==0 &&
          f.out.At(-2,0,0).flow.y==0 && f.out.At(-2,6,0).flow.y==0 &&
          f.out.At(-2,1.5f,-5).flow.z==0 && f.out.At(-2,1.5f,5).flow.z==0,
          "both facades, floor, ceiling and lateral walls satisfy the prescribed normal velocity");
    double worst=0;
    for(float x:{-5.f,-4.75f,-2.5f,-.25f,0.f,.25f,2.5f,4.75f,5.f}) {
        const double error=std::abs(Section(f.out,x)-4.*speed);
        worst=(std::max)(worst,error);
        Check(error<.00001,"the same volume rate crosses the whole building and the shared door");
    }
    for(float x:{-4.5f,-3.f,-1.f,1.f,3.f,4.5f})for(float z:{.3f,2.3f,4.2f})
        Check(std::abs(Divergence(f.out,x,1.4f,z))<.0001,"no artificial local volume source in steady cross flow");
    std::printf("two-room through-flow %.7f m3/s, worst section error %.9f m3/s, centre/edge %.4f/%.4f m/s\n",
                4.*speed,worst,double(axis.x),double(edge.x));
    f.Atmosphere({-6,0,0,0});f.Update();
    Check(Near(f.out.At(-2.5f,1.5f,0).flow.x,-axis.x),"wind reversal changes the indoor flow direction");
    f.Change();f.scene->openings[2].open=false;f.Update();
    Check(!f.out.At(-2.5f,1.5f,0).flow.x && !f.out.At(2.5f,1.5f,0).flow.x,
          "a shut middle wall stops through-flow on both sides");
    f.Change();f.scene->openings[2].open=true;
    for(auto& b:f.scene->blocks) {
        const float x=b.center[0];b.center[0]=-b.center[2]+8000;b.center[2]=x-4000;
        b.axisX[0]=b.axisZ[2]=0;b.axisX[2]=1;b.axisZ[0]=-1;
    }
    for(auto& o:f.scene->openings) {
        const float x=o.center[0],nx=o.normal[0];
        o.center[0]=-o.center[2]+8000;o.center[2]=x-4000;
        o.normal[0]=-o.normal[2];o.normal[2]=nx;
    }
    f.scene->origin[0]=8000;f.scene->origin[2]=-4000;
    f.Atmosphere({0,0,6,0});f.Update();
    Check(Near(f.out.At(0,1.5f,-2.5f).flow.z,axis.x) && Near(f.out.At(-4,1.5f,-2.5f).flow.z,edge.x),
          "room coordinates rotate with intact walls and survive shifts of the mission origin");
    Fixture corner;Shell(corner);corner.scene->openings[1]=Window(0,2,5,0,1,3);
    corner.Atmosphere({8,0,0,0});corner.Update();
    const auto a=corner.out.At(-4.5f,1.5f,0).flow,b=corner.out.At(0,1.5f,4.5f).flow;
    Check(corner.out.stats.spatialRooms==1 && a.x>std::fabs(a.z) && b.z>std::fabs(b.x),
          "a complete single storey turns the flow between perpendicular openings");
    Check(std::abs(Divergence(corner.out,-2,1.7f,2))<.0001 &&
          !corner.out.At(5,2,0).flow.x && !corner.out.At(0,2,-5).flow.z,
          "turning flow cannot cross the two solid opposite walls");
    corner.Change();corner.scene->openings[1].normal[0]=.6f;corner.scene->openings[1].normal[2]=.8f;corner.Update();
    Check(corner.out.stats.irregularRooms==1 && !corner.out.stats.spatialFaces && corner.out.vents.size()==4,
          "an off-axis outlet retains the complete original jet sampler");
    corner.Change();corner.scene->blocks.pop_back();corner.Update();
    Check(corner.out.roomAir.empty() && !corner.out.stats.spatialRooms,
          "a broken facade alone cannot certify a rectangular room");
    Fixture hot;Shell(hot);hot.scene->openings.resize(1);
    hot.Pulse(2,40.f);hot.Update();
    const double net=2.*(hot.JetAt(0).speed+hot.JetAt(1).speed);
    const auto air=atmo::LayerAt(3.f);
    const double mass=2.*(air.rho*hot.JetAt(0).speed+air.DensityAt(hot.JetAt(1).heat)*hot.JetAt(1).speed);
    Check(std::abs(mass)<.00001 && net>0 && std::abs(Section(hot.out,-5)+net)<.00001 &&
          std::abs(Divergence(hot.out,-2,1.3f,.2f)-net/600.)<.00002,
          "thermal exchange balances mass and distributes the real expansion rate over the room");
}
void ManyFaces(bool timing) {
    constexpr int pairs=2049;
    Fixture f;Shell(f,.5f*pairs);f.scene->openings.clear();
    for(int i=0;i<pairs;++i)for(int side:{-1,1}) {
        auto w=Window(5.f*side,2,float(i-pairs/2),float(side),0,side<0 ? 0u : 1u);
        w.width=.75f;f.scene->openings.push_back(w);
    }
    f.Atmosphere({6,0,0,0});f.Update();
    Check(f.out.stats.spatialFaces==4*pairs && f.out.stats.open==2*pairs && f.out.stats.maxImbalance<.0001f,
          "every matching opening contributes two halves without a fixed count cutoff");
    const auto first=f.out.At(0,1.5f,-1024).flow,last=f.out.At(0,1.5f,1024).flow;
    Check(Near(first.x,last.x) && last.x>f.out.At(0,1.5f,1023.5f).flow.x,
          "the last inlet and outlet carry the same flow as the first pair");
    Fixture direct;
    direct.scene=std::make_shared<Scene>(*f.scene);direct.in.buildings=direct.scene;direct.Atmosphere({6,0,0,0});
    std::swap(direct.scene->openings[0],direct.scene->openings[2]);direct.Update();
    for(float u:{-5.f,-4.2f,0.f,3.f,5.f})for(float y:{.75f,1.f,1.5f,2.f,2.5f,3.f,4.25f})
        for(float z:{-1024.5f,-1024.375f,-1024.0f,-100.125f,-.5f,-.375f,0.f,.375f,.5f,16.625f,1023.75f,1024.5f}) {
            const auto a=f.out.At(u,y,z).flow,b=direct.out.At(u,y,z).flow;
            Check(Near(a.x,b.x,.000002f) && Near(a.y,b.y,.000002f) && Near(a.z,b.z,.000002f),
                  "a regular profile row equals the same unordered full set at walls, corners and interior");
        }
    if(timing) {
        using Clock=std::chrono::steady_clock;
        const auto measure=[&](const Snapshot& snapshot,const char* kind) {
            constexpr int batch=64;
            std::vector<double> times;double checksum=0;
            for(int i=0;i<61;++i) {
                const auto start=Clock::now();
                for(int j=0;j<batch;++j)checksum+=snapshot.At(.25f,1.5f,float((i*batch+j)*31%pairs-pairs/2)).flow.x;
                times.push_back(std::chrono::duration<double,std::micro>(Clock::now()-start).count()/batch);
            }
            std::sort(times.begin(),times.end());
            std::printf("%zu indoor faces, %s sample median %.3f us, p95 %.3f us, sum %.5f\n",
                        snapshot.stats.spatialFaces,kind,times[30],times[57],checksum);
            return checksum;
        };
        const auto ordered=measure(f.out,"regular"),unordered=measure(direct.out,"unordered");
        Check(std::abs(ordered-unordered)<.0001,"the full pressure query benchmark has the same velocity checksum");
    }
}
void RowBoundaries() {
    // Reversed input order and exactly touching edges. Compare with the
    // same geometry deliberately interleaved to force the direct solver.
    for(bool reverse:{false,true}) {
        Fixture row,reference;Shell(row,32.f);row.scene->openings.clear();
        for(int i=0;i<64;++i)for(int side:{-1,1}) {
            auto w=Window(5.f*side,2,(reverse ? -1.f:1.f)*(float(i)-31.5f),float(side),0);
            w.width=1.f;row.scene->openings.push_back(w);
        }
        reference.scene=std::make_shared<Scene>(*row.scene);
        reference.in.buildings=reference.scene;
        std::swap(reference.scene->openings[0],reference.scene->openings[2]);
        row.Atmosphere({-6,0,0,0});reference.Atmosphere({-6,0,0,0});
        const auto compare=[&]() {
            row.Update();reference.Update();
            Check(row.out.stats.spatialFaces==2u*row.out.stats.open && row.out.stats.spatialFaces>0 &&
                  row.out.stats.spatialFaces==reference.out.stats.spatialFaces &&
                  row.out.stats.maxImbalance==reference.out.stats.maxImbalance,
                  "a compressed representation never changes the pressure network");
            for(int i=-128;i<=128;++i)for(float y:{1.f,1.5f,2.f,2.5f,3.f}) {
                const auto a=row.out.At(-1.5f,y,.25f*i).flow,b=reference.out.At(-1.5f,y,.25f*i).flow;
                Check(Near(a.x,b.x,.000002f) && Near(a.y,b.y,.000002f) && Near(a.z,b.z,.000002f),
                      "shared boundaries count both half supports, including at reversed pitch");
            }
        };
        compare();
        // One last opening narrows, then it closes. Any partial match
        // must fall back to evaluating all irregularly positioned faces.
        row.Change();reference.Change();
        row.scene->openings.back().width=reference.scene->openings.back().width=.375f;
        compare();
        row.Change();reference.Change();
        row.scene->openings.back().open=reference.scene->openings.back().open=false;
        compare();
    }
}
void ThroughFlow() {
    Fixture f;
    f.scene->blocks={Box(0,3,0,14,3,5)};
    f.scene->openings={Window(-13,2,0,-1,0,7),Window(13,2,0,1,0,7)};
    f.scene->openings[0].opposite=2;f.scene->openings[1].opposite=1;
    f.scene->geometryRevision=100;
    f.Atmosphere({6,0,0,0});f.Update();
    const auto speed=f.JetAt(2).speed;
    Check(f.out.stats.alignedPairs==1 && f.out.stats.clearPairs==1 && f.out.roomAir.empty() &&
          !f.out.stats.spatialRooms,"an open passage does not certify an enclosed room");
    const float inside[]={0,1.5f,0},nearby[]={1,1.5f,.3f},outside[]={0,1.5f,1.1f},upper[]={0,2.1f,0};
    Check(f.out.SharesAir(inside,nearby) && !f.out.SharesAir(inside,outside) &&
          !f.out.SharesAir(outside,inside) && !f.out.SharesAir(inside,upper),
          "a sub-cell verified through-flow rejects exterior and reverse-layer residuals");
    Check(f.out.stats.throughPairs==1 &&
          std::abs(f.out.stats.throughMassRate-4.*speed*atmo::LayerAt(3).rho)<.00001,
          "a verified pair reports the common mass transfer once");
    Check(!WindowFlow(f.JetAt(0),0,1.5f,0).whistle && Near(f.out.At(0,1.5f,0).flow.x,speed) &&
          Near(f.out.At(0,1.5f,2).flow.x,6) && Near(f.out.At(0,1.5f,0,false).flow.x,6),
          "a verified corridor carries air beyond free jet reach without changing nearby outdoor air");
    for(float x:{-13.f,-9.f,0.f,9.f,13.f}) {
        Check(Near(f.out.At(x,1.5f,0).flow.x,speed) && Near(f.out.At(x,2.5f,0).flow.x,speed),
              "equal paired openings transport equal flux through every section");
    }
    f.Atmosphere({-6,0,0,0});f.Update();
    Check(Near(f.out.At(0,1.5f,0).flow.x,-speed),"the verified passage is reversible");
    f.Change();f.scene->openings[1].open=false;f.Update();
    Check(!f.out.stats.clearPairs && !f.out.stats.throughPairs && !f.out.stats.throughMassRate &&
          Near(f.out.At(0,1.5f,0).flow.x,-6.f),
          "a stale open result at just one end cannot activate a through-flow");
    f.Change();f.scene->openings[1].open=true;f.Atmosphere({});f.Pulse(2,40,32);f.Update();
    const auto left=f.out.At(-13,1.5f,0).flow,right=f.out.At(13,1.5f,0).flow;
    Check(Near(left.x,-f.JetAt(0).speed) && Near(right.x,f.JetAt(2).speed) &&
          f.out.stats.clearPairs==1,"a compression pulse honours both opposing mouth speeds");
    Check(f.out.stats.clearPairs==1 && !f.out.stats.throughPairs && !f.out.stats.throughMassRate,
          "two outlets do not report fictitious through-flow");
    const float kelvin=crew::atmo::LayerAt(3).kelvin;
    auto mass=[&](float x,float z,bool across) {
        const auto a=f.out.At(x,1.5f,z).flow;
        return double(across ? a.z : a.x)*kelvin/(kelvin+a.heat);
    };
    const auto balance=[&]() {
        for(float x:{-9.f,0.f,9.f}) {
            const float h=.02f;
            const double div=(mass(x+h,.25f,false)-mass(x-h,.25f,false)+mass(x,.25f+h,true)-mass(x,.25f-h,true))/(2*h);
            Check(std::abs(div)<.0001,"the mass flux through open sides balances unequal end flows");
        }
    };
    balance();
    ++f.in.mission;f.Atmosphere({6,0,0,0});f.Pulse(2,40);f.Update();
    const auto cold=f.out.At(-13,1.5f,0).flow,mid=f.out.At(0,1.5f,0).flow,hot=f.out.At(13,1.5f,0).flow;
    Check(cold.heat<mid.heat && mid.heat<hot.heat && f.out.stats.throughPairs==1,
          "different endpoint densities retain a spatial temperature profile");
    balance();
    f.Change();++f.scene->geometryRevision;f.scene->openings[1].opposite=0;
    f.Update();Check(!f.out.stats.alignedPairs && !f.out.stats.clearPairs,
                     "association must survive validation in both directions");
}
void VerifiedRoute() {
    // Feed indexed jambs and a separate solid door through the production
    // assembly, collision confirmation, pressure solve and listener paths.
    namespace g=crew::buildingair::geometry;
    using g::Vec3;
    auto models=std::make_shared<g::geo::Shapes>();
    auto& shell=models->physical[L"hall"];auto& door=models->physical[L"door"];
    const auto quad=[](g::geo::PhysicalModel& model,float lo,float hi,float bottom,float top,float z) {
        g::geo::IndexedPiece p;
        p.vertices={{lo,bottom,z},{hi,bottom,z},{hi,top,z},{lo,top,z}};
        p.indices={0,1,2,0,2,3};model.push_back(std::move(p));
    };
    for(float z:{-13.f,13.f}) {
        quad(shell,-3,-1,0,4,z);quad(shell,1,3,0,4,z);
        quad(shell,-1,1,0,1,z);quad(shell,-1,1,3,4,z);
    }
    quad(door,-1,1,1,3,-13);
    auto parts=std::make_shared<std::vector<g::Part>>();
    for(const auto* key:{L"hall",L"door"}) {
        g::Part part{};part.name=key;
        const auto profile=g::Inspect(key,models->physical.at(key));
        g::Store(part.bounds.lo,profile.bounds.low);g::Store(part.bounds.hi,profile.bounds.high);
        parts->push_back(part);
    }
    const auto state=[&](bool closed) {
        auto owner=std::make_shared<g::Observation>();owner->id=71;owner->parts=parts;
        owner->present={3,static_cast<unsigned char>(closed ? 3 : 0)};
        owner->world.axes=buildingmotion::Orientation({0,0,0});
        return std::make_shared<const g::Job::Records>(g::Job::Records{owner});
    };
    Fixture f;f.Atmosphere({0,0,6,0});
    g::Compiler compiler;g::Job job{};job.models=models;job.epoch=4;job.stamp=25;
    job.records=state(false);
    auto publish=[&]() {
        ++job.revision;
        auto view=compiler.Build(job,[]{return false;});
        f.in.buildings=view->scene;f.Update();return view;
    };
    auto view=publish();
    Check(view->probes.size()==2 && f.out.stats.alignedPairs==1 && !f.out.stats.clearPairs,
          "visible opposing frames remain shut until independently confirmed");
    enum class Collision { clear,missingJamb,pane,corner };
    const auto confirm=[&](Collision condition) {
        unsigned passed=0;
        for(const auto& ref:view->probes) {
            const auto& opening=view->scene->openings[ref.index];
            const auto hit=[&](Vec3 a,Vec3 b,Vec3& point) {
                // Cast the short, vertical-facade test segment against
                // rectangular collision patches in fixed mission space.
                const auto mid=(a+b)*.5f;
                const auto p=mid-job.shift;
                point=mid;
                if(std::abs(p.x)>=1.f)return !(condition==Collision::missingJamb && p.z<0 && p.x<0);
                if(p.z>=0)return false;
                if(condition==Collision::pane)return true;
                return condition==Collision::corner && p.x>.6f && p.y>2.6f;
            };
            const auto result=g::InspectPassage(opening,job.shift-g::Point(view->scene->origin),hit);
            ref.check->last=result;ref.check->clear=result==g::Passage::clear;
            if(result==g::Passage::clear)++passed;
            else Check((condition==Collision::missingJamb && result==g::Passage::jambMissing) ||
                       (condition==Collision::pane && result==g::Passage::center) ||
                       (condition==Collision::corner && result==g::Passage::corner),
                       "collision status distinguishes missing support, glass and a blocked quadrant");
        }
        view=publish();
        return passed;
    };
    for(const auto condition:{Collision::missingJamb,Collision::pane,Collision::corner})
        Check(confirm(condition)==1 && !f.out.stats.clearPairs && !f.out.stats.throughPairs &&
              !f.out.stats.throughMassRate,"one unconfirmed mouth cannot transfer air through the beam");
    Check(confirm(Collision::clear)==2 && f.out.stats.clearPairs==1 && f.out.stats.throughPairs==1 &&
          f.out.stats.throughMassRate>0,"each endpoint passed both jambs, centres and quadrants");
    // The production map step reorders jets by cell. The channel
    // publication owns the solved values and must not double the nearby
    // speed or keep offsets into that old order.
    Input scene=f.in;scene.serial=1;scene.bounds={-64,-64,128,128,0,16,16};scene.inflow={0,0,6,0};
    Solver mapSolver;
    const auto indexed=mapSolver.Step(scene);
    Check(indexed && indexed->stats.clearPairs==1 && indexed->starts.size()==257,"the full map indexes the paired jets");
    for(float z:{-13.f,-12.9f,-12.5f,0.f,12.5f,12.9f,13.f}) {
        Value solved{};
        const auto sample=indexed->At(.25f,1.5f,z);
        Check(ThroughVelocity(*indexed,.25f,1.5f,z,solved) && !std::memcmp(&sample.flow,&solved,sizeof(Value)),
              "the near-window profile does not double or replace the resolved channel flow");
        if(std::abs(z)==13.f)Check(sample.whistle>0,"a paired mouth retains the verified local acoustic cue");
    }
    const Snapshot before=f.out;
    const auto old=before.At(.25f,1.5f,0).flow;
    Check(old.z>0 && old.z<6,"the middle of the 26 m opening pair receives transferred motion");
    for(const auto shift:{Vec3{32768,-128,-16384},Vec3{-65536,256,8192},Vec3{}}) {
        job.shift=shift;view=publish();
        Check(confirm(Collision::clear)==2 && f.out.stats.clearPairs==1,"both supports survive the origin shift");
        for(const float z:{-13.f,-6.5f,0.f,6.5f,13.f})for(const float y:{1.5f,2.5f}) {
            const Vec3 original{.25f,y,z};
            const Vec3 local=original+shift;
            const Vec3 world=local-job.shift;
            const auto expected=before.At(original.x,original.y,original.z).flow;
            const auto actual=f.out.At(world.x,world.y,world.z).flow;
            Check(!std::memcmp(&expected,&actual,sizeof(Value)) &&
                  before.stats.throughMassRate==f.out.stats.throughMassRate,
                  "rebased endpoint, interior and both half-stream samples remain bit identical");
        }
    }
    // A separate placement in the middle can lie beyond both short
    // collision probes. A blocked beam is no longer a through route,
    // while each endpoint still has its independent verified pressure.
    const auto owner=job.records->front();
    auto barrier=std::make_shared<g::Observation>();
    barrier->id=97;barrier->parts=parts;barrier->world=owner->world;
    barrier->world.offset.z=13;barrier->present={0,3};
    job.records=std::make_shared<const g::Job::Records>(g::Job::Records{owner,barrier});
    view=publish();
    Check(confirm(Collision::clear)==2 && !f.out.through && !f.out.stats.alignedPairs &&
          !f.out.stats.clearPairs && !f.out.stats.throughPairs && !f.out.stats.throughMassRate &&
          f.out.stats.open==2 && f.out.stats.flowing==2 && f.out.vents.size()==before.vents.size() &&
          f.out.stats.maxImbalance<.0001f && Near(f.out.At(.25f,1.5f,0).flow.z,6),
          "a foreign obstruction cancels the measured channel without closing the verified exterior windows");
    for(std::size_t i=0;i<f.out.vents.size();++i)
        Check(!std::memcmp(&before.vents[i].jet,&f.out.vents[i].jet,sizeof(Jet)),
              "every single-window flux survives withdrawal of an obstructed path");
    job.records=std::make_shared<const g::Job::Records>(g::Job::Records{owner});
    view=publish();
    Check(f.out.stats.throughPairs==1 && f.out.stats.throughMassRate==before.stats.throughMassRate &&
          Near(f.out.At(.25f,1.5f,0).flow.z,old.z),"stream-out restores the host's unobstructed channel");
    // The former add-then-subtract conversion moved real submillimetre
    // aperture edges in ruined city maps, even without losing the pair.
    auto movedBuilding=std::make_shared<g::Observation>(*state(false)->front());
    movedBuilding->world.offset={.00123457f,-.0123456f,.012345f};
    job.records=std::make_shared<const g::Job::Records>(g::Job::Records{movedBuilding});
    view=publish();Check(confirm(Collision::clear)==2,"fractional aperture probe points in the native frame");
    const auto fractional=f.out;
    for(const auto shift:{Vec3{32768,-128,-16384},Vec3{-65536,256,8192},Vec3{}}) {
        job.shift=shift;view=publish();
        Check(confirm(Collision::clear)==2 && f.out.stats.clearPairs==1 &&
              f.out.stats.throughMassRate==fractional.stats.throughMassRate,
              "submillimetre placement retains constant through-passage mass after rebasing");
        Check(f.out.vents.size()==fractional.vents.size(),"rebased aperture count unchanged");
        for(std::size_t i=0;i<f.out.vents.size();++i)
            Check(!std::memcmp(&fractional.vents[i].jet,&f.out.vents[i].jet,sizeof(Jet)),
                  "all aperture positions and signed velocities stay bitwise stable");
    }
    job.records=state(true);view=publish();
    scene.buildings=view->scene;scene.seconds+=scene.dt;++scene.serial;
    const auto closed=mapSolver.Step(scene);
    Check(closed && !closed->through && !closed->stats.clearPairs && indexed->through,
          "closing the physical door replaces the live spatial field only");
    Check(view->probes.size()==1 && !f.out.stats.alignedPairs && !f.out.stats.clearPairs &&
          !f.out.stats.throughPairs && !f.out.stats.throughMassRate &&
          Near(f.out.At(.25f,1.5f,0).flow.z,6) && Near(before.At(.25f,1.5f,0).flow.z,old.z),
          "a real indexed door invalidates the channel without altering a prior publication");
}
void SealedSources() {
    Fixture f;
    f.scene->blocks.clear();f.scene->openings.clear();
    f.scene->enclosures.push_back({5,1,0,0,2,-1,1,0,3,4});
    f.Update();
    const auto closed=f.out;
    const float a[]{-1,1,0},b[]{3,1,0},c[]{3,1,1},d[]{-1,1,1};
    const float e[]{1,4,0},g[]{1,-1,0},corner[]{1,1,2};
    Check(!closed.SharesAir(a,b) && !closed.SharesAir(b,a) && !closed.SharesAir(e,g) &&
          closed.SharesAir(c,d) && closed.SharesAir(a,corner),
          "a complete shell rejects an intervening floor or wall between two outside cells, excluding grazing contact");
    // Face pressure remains in the network. Only a free jet's local
    // effect beyond the next confirmed solid hall is hidden.
    auto exterior=std::make_shared<Scene>(*f.scene);
    exterior->blocks.push_back(Box(-3.5f,2,0,2.5f,2,3));
    exterior->openings={Window(-6,2,0,-1,0),Window(-1,2,0,1,0,1)};
    for(auto& w:exterior->openings)w.width=4.f;
    Input in=f.in;in.bounds={-64,-64,128,128,0,16,16};in.serial=1;in.buildings=exterior;
    in.inflow={18,0,0,0};
    Solver map;const auto plume=map.Step(in);
    Check(plume && plume->stats.open==2 && plume->stats.flowing==2 && plume->stats.sealedHalls==1,
          "the full map indexes the verified windows alongside the closed hall");
    const auto& j=plume->vents.back().jet;
    Check(WindowFlow(j,3,j.center[1],0).whistle && !plume->At(3,j.center[1],0).whistle &&
          plume->At(-.5f,j.center[1],0).whistle && plume->At(3,j.center[1],1.25f).whistle,
          "a hall clips the blocked portion of a wide plume but leaves the uncovered part and the near side intact");
    using gpufx::Listen;
    for(float delta:{0.f,32768.f,-516000.f})for(bool rotor:{false,true}) {
        for(auto endpoints:{std::pair<float,float>{.5f,2.5f},{2.5f,.5f},{-.5f,2.5f},{2.5f,-.5f}}) {
            const auto blocked=Listen(closed,endpoints.first,endpoints.second,delta,rotor);
            Check(!blocked.sampled && !blocked.air.Speed() && !blocked.wake.Speed() && !blocked.blast.Speed() &&
                  !blocked.fire && !blocked.fireDirection.Speed(),
                  "neither a delayed GPU row, wake, rotor, blast nor fire source crosses a complete shell");
            if(endpoints.first==.5f)Check(blocked.roof==1 && !blocked.rain && !blocked.drips && !blocked.foliage,
                  "outside weather samples cannot reintroduce precipitation or foliage inside a sealed hall");
        }
        const auto own=Listen(closed,.25f,1.5f,delta,rotor);
        const auto cue=wind::Resolve({},own);
        Check(!own.sampled && own.wake.Speed()>0 && own.blast.Speed()>0 && own.fire>0 && cue.fireSide>.99f &&
              cue.pressure>0 && cue.blastSide>.99f,"a local source in the same room retains its level and direction");
        const auto outside=Listen(closed,2.25f,3.5f,delta,rotor);
        Check(outside.sampled && outside.air.z>0 && outside.wake.Speed()>0 && outside.blast.Speed()>0 &&
              outside.fire>0 && outside.roof==.125f && outside.rain==.75f && outside.drips==.25f && outside.foliage==.5f,
              "outside sounds use the true wake source instead of the displaced acceleration bound");
    }
    f.Change();f.scene->enclosures.clear();f.Update();
    const auto opened=Listen(f.out,-.5f,2.5f);
    Check(opened.sampled && opened.wake.Speed()>0 && opened.blast.Speed()>0 && opened.fire>0 &&
          !Listen(closed,-.5f,2.5f).sampled,"demolition restores all local paths without modifying the last snapshot");
    f.Change();
    for(unsigned i=0;i<96;++i) {
        const float x=32.f*i;
        f.scene->enclosures.push_back({100+i,1,0,x,x+2,-1,1,0,3,1});
    }
    f.Update();
    for(unsigned i=0;i<96;++i) {
        const float x=32.f*i;
        const float left[]{x-10,1,0},right[]{x+3,1,0},miss[]{x-7,1,1};
        Check(f.out.BlockedByHall(left,right) && !f.out.BlockedByHall(left,miss),
              "an indexed segment includes every crossed room, including distant buckets");
    }
    const float far[]{8192,1,0};
    Check(f.out.BlockedByHall(a,far),"long paths exceeding the local search radius still check every shell");
}
void SealedHall() {
    // One hollow, two-course shell. Neither its solid wall sections nor
    // its independent floor and ceiling are separate DSTR room proxies.
    namespace g=crew::buildingair::geometry;
    using Mesh=g::geo::PhysicalModel;
    using g::Vec3;
    const auto rectangle=[](Mesh& body,int axis,float plane,float a,float b,float c,float d,int sign) {
        const auto point=[&](float u,float v) {
            return axis==0 ? Vec3{plane,u,v} : axis==1 ? Vec3{u,plane,v} : Vec3{u,v,plane};
        };
        g::geo::IndexedPiece part;
        part.vertices={point(a,b),point(c,b),point(c,d),point(a,d)};
        part.indices={0,1,2,0,2,3};
        if((axis==1 ? -1 : 1)!=sign)std::reverse(part.indices.begin(),part.indices.end());
        body.push_back(std::move(part));
    };
    auto models=std::make_shared<g::geo::Shapes>();
    auto& wall=models->physical[L"shell"];
    rectangle(wall,0,-4,0,-3,1,3,-1);rectangle(wall,0,-4,2,-3,3,3,-1);
    rectangle(wall,0,-4,1,-3,2,-1,-1);rectangle(wall,0,-4,1,1,2,3,-1);
    rectangle(wall,0,4,0,-3,3,3,1);
    rectangle(wall,2,-3,-4,0,4,3,-1);rectangle(wall,2,3,-4,0,4,3,1);
    rectangle(wall,0,-4.125f,1,-1,2,1,-1); // glass, set back from the jamb
    rectangle(wall,1,1,-4.125f,-1,-4,1,1);rectangle(wall,1,2,-4.125f,-1,-4,1,-1);
    rectangle(wall,2,-1,-4.125f,1,-4,2,1);rectangle(wall,2,1,-4.125f,1,-4,2,-1);
    auto partial=wall;partial.pop_back();
    Check(g::Inspect(L"missing jamb",partial).courses.empty(),
          "a projected pane with a missing edge cannot seal a room");
    partial=wall;partial.erase(partial.begin()+7);
    Check(g::Inspect(L"missing pane",partial).courses.empty(),"an uncovered real window is never a sealed panel");
    partial=wall;partial[7].indices={0,1,2,0,1,2};
    Check(g::Inspect(L"overlap",partial).courses.empty(),"duplicate triangles cannot replace missing pane area");
    const auto original=g::Inspect(L"shell",wall);
    Check(original.courses.size()==1 && original.courses[0].panes==1,
          "all four wall planes have exact edge coverage including the fitted pane");
    rectangle(models->physical[L"ground"],1,0,-4,-3,4,3,1);
    rectangle(models->physical[L"cover"],1,0,-4,-3,4,3,-1);
    rectangle(models->physical[L"obstacle"],0,0,1,-1,2,1,1);
    auto make=[&](unsigned mask,float seam) {
        auto parts=std::make_shared<std::vector<g::Part>>();
        const auto add=[&](const wchar_t* key,float height) {
            const auto surface=g::Inspect(key,models->physical.at(key));
            g::Part p{};p.name=key;p.frame.local.y=height;
            g::Store(p.bounds.lo,p.frame.Place(surface.bounds.low));g::Store(p.bounds.hi,p.frame.Place(surface.bounds.high));
            parts->push_back(p);
        };
        add(L"ground",0);add(L"shell",0);add(L"shell",3+seam);add(L"cover",6);add(L"obstacle",0);
        auto b=std::make_shared<g::Observation>();b->id=72;b->parts=parts;
        b->world.axes=buildingmotion::Orientation({0,.6f,0});b->world.offset={32,4,-48};
        for(unsigned k=0;k<parts->size();++k)b->present.push_back((mask&(1u<<k)) ? 3 : 0);
        return b;
    };
    g::Compiler compiler;g::Job job{};job.epoch=9;job.stamp=51;job.models=models;
    const auto compile=[&](unsigned mask,float gap=0.f,bool intrusion=false) {
        ++job.revision;
        auto list=std::make_shared<g::Job::Records>();list->push_back(make(mask,gap));
        if(intrusion){auto b=make(16,0);b->id=73;list->push_back(b);}
        job.records=list;return compiler.Build(job,[]{return false;})->scene;
    };
    for(unsigned mask:{7u,13u,11u,14u,31u})
        Check(compile(mask)->enclosures.empty(),"missing cap, broken course or interior obstruction is rejected");
    Check(compile(15,.00048828125f)->enclosures.empty(),"even a submillimetre open seam invalidates closure");
    Check(compile(15,0,true)->enclosures.empty(),"an overlapping placement prevents a false empty volume");
    Fixture f;f.Atmosphere({8,0,2,0});
    f.in.buildings=compile(15);
    Check(f.in.buildings->enclosures.size()==1 && f.in.buildings->openings.empty(),
          "a full physical shell is independently measurable without an open window");
    f.in.forces={{{32,6,-48},3,{0,0,0,40},6}};
    f.in.bounds={-128,-128,256,256,0,32,32};f.in.serial=1;f.in.seconds=1;f.in.inflow={8,0,2,0};
    Solver map;const auto resolved=map.Step(f.in);
    Check(resolved && resolved->stats.sealedHalls==1 && resolved->stats.sealedPanes==2 &&
          std::abs(resolved->stats.sealedVolume-288.)<.001 && !resolved->stats.maxHeat &&
          resolved->At(32,6,-48).isolated && resolved->At(32,6,-48).flow.heat>0,
          "only the sealed hall receives its heat; no duplicate outside injection");
    f.Update();
    const auto inside=f.out.At(32,6,-48);
    Check(inside.isolated && !inside.flow.x && !inside.flow.z && inside.flow.heat>0 &&
          !f.out.At(32,11,-48).isolated && f.out.At(32,11,-48).flow.x==8 &&
          f.out.At(32,6,-48,false).flow.x==8,"indoor temperature and shielding use only certified bounds");
    job.shift={32768,-128,-16384};f.in.buildings=compile(15);f.Update();
    const auto still=f.out.At(32,6,-48);
    Check(still.isolated && still.flow.heat>0 && still.flow.heat<inside.flow.heat,
          "an origin shift retains the cooling state in the same physical room");
    f.in.buildings=compile(7);f.Update();
    Check(!f.out.At(32,6,-48).isolated && f.out.At(32,6,-48).flow.x==8 && !f.out.stats.sealedHalls,
          "losing a roof removes the enclosure immediately");
    f.in.buildings=compile(15);f.Update();
    Check(f.out.At(32,6,-48).isolated && !f.out.At(32,6,-48).flow.heat,
          "a replacement shell cannot resurrect discarded thermal history");
}
void LongThermalPath() {
    // A pressure-driven series of full doors has a triangular thermal
    // system. Solve its exact recurrence directly from the published
    // signed volume rates, independently of the iterative network.
    constexpr double cp=atmo::kGamma*atmo::kRAir/(atmo::kGamma-1.);
    double worst=0,energy=0;
    for(const float direction:{-1.f,1.f})for(const float dt:{.175f,.35f,1.f,2.f})
    for(const unsigned count:{49u,64u,128u}) {
        Fixture f;f.in.dt=dt;f.Atmosphere({direction*55.f,0,0,50});
        constexpr float pitch=1.25f,width=2.4f,height=3.f;
        const float extent=.5f*pitch*count;
        f.grid->minX=-extent-2.f;f.grid->dx=(2*extent+4)/16.f;
        f.scene->blocks={Box(0,height*.5f,0,extent,height*.5f,width*.5f)};
        f.scene->openings={Window(-extent,1.5f,0,-1,0),Window(extent,1.5f,0,1,0,1)};
        for(unsigned i=1;i<count;++i) {
            const float x=pitch*i-extent;
            f.scene->blocks.push_back(Box(x,1.5f,0,.05f,1.5f,width*.5f,1+i));
            f.scene->openings.push_back(Window(x,1.5f,0,1,0,1+i));
        }
        for(auto& o:f.scene->openings){o.width=width-.3f;o.height=height-.5f;}
        for(unsigned i=0;i<f.pressure.size();++i)f.pressure[i]=direction*(i%16<8 ? 300.f : -300.f);
        f.Update();
        Check(f.out.stats.indoorLinks==count-1 && f.out.stats.pressureRooms==count &&
              f.out.stats.maxImbalance<.0001f && f.out.vents.size()==2*(count+1),
              "every doorway of a long pressure path carries its own two balanced fluxes");
        const auto layer=atmo::LayerAt(1.5f);
        std::vector<double> incoming(count);
        double supplied=0,stored=0,outside=0;
        for(const auto& v:f.out.vents) {
            const auto& j=v.jet;
            const auto to=j.speed>0 ? v.positive:v.negative,from=j.speed>0 ? v.negative:v.positive;
            const double mass=dt*4.*j.halfWidth*j.halfHeight*std::abs(j.speed)*layer.DensityAt(j.heat);
            if(to)incoming.at(to-1)+=mass;
            if(!from)supplied+=mass*j.heat;
            else if(!to)outside+=mass*f.out.roomAir.at(from-1).heat;
            else Check(int(to)-int(from)==int(direction),"one-way heat advances in the measured flow direction");
        }
        double expected=50;
        for(unsigned i=0;i<count;++i) {
            const unsigned k=direction>0 ? i : count-1-i;
            const double mass=double(layer.rho)*f.out.chambers->at(k).volume;
            expected*=incoming[k]/(mass+incoming[k]);
            const auto t=f.out.roomAir[k].heat;
            stored+=mass*t;
            worst=(std::max)(worst,std::abs(expected-t));
            Check(t>=0 && t<=50 && std::abs(expected-t)<.00001,
                  "the implicit solution reaches every resolved room without a 48-step truncation");
        }
        const double imbalance=cp*std::abs(supplied-outside-stored);
        energy=(std::max)(energy,imbalance);
        Check(supplied>0 && imbalance<cp*supplied*1.e-6,"each internal energy transfer cancels at the building boundary");
    }
    std::printf("long thermal paths worst %.9g K, %.6g J imbalance\n",worst,energy);
}
void WindowInterval() {
    for(const float elapsed:{.00025f,.175f,.35f,.5f,1.75f,2.f,4.f}) {
        Fixture f;f.scene->blocks.clear();
        f.in.dt=elapsed;f.in.bounds={-64,-64,128,128,0,16,16};
        f.in.inflow={12,0,0,0};f.in.serial=1;f.in.seconds=elapsed;
        Solver map,local;
        const auto field=map.Step(f.in);
        Check(field && field->stats.flowing==2 && field->vents.size()==4,"two verified exterior openings at every tested cadence");
        double entered=0,exited=0;
        for(const auto& r:field->vents) {
            const auto& j=r.jet;
            const double volume=4.*j.halfWidth*j.halfHeight*std::abs(j.speed)*(std::min)(2.f,elapsed);
            (j.speed>0 ? exited:entered)+=volume;
        }
        Solver::Refinement detail;detail.vents=&field->vents;
        const auto fine=local.Step(f.in,&detail);
        for(const auto* p:{field.get(),fine.get()})Check(p && std::abs(p->stats.intake-entered)<1.e-6*entered &&
              std::abs(p->stats.outflow-exited)<1.e-6*exited,
              "both exterior levels integrate the exact volume for the interval solved by the room");
    }
    Check(!VentSolver::Interval(-1.f) && !VentSolver::Interval(std::numeric_limits<float>::infinity()),
          "invalid elapsed time does not exchange indoor air");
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
void RefreshOpenings() {
    Fixture a,b;
    for(auto* f:{&a,&b}) {
        f->scene->blocks.push_back(Box(0,3,0,.1f,3,5,7));
        f->scene->openings.push_back(Window(0,2,0,1,0,7));
        f->Atmosphere({6,0,0,0});
    }
    b.scene->geometryRevision=1;
    for(int k=0;k<24;++k) {
        const auto old=b.out.chambers;
        for(auto* f:{&a,&b}) {
            f->Change();f->scene->openings[2].open=(k%3)!=0;f->scene->openings[0].open=(k%5)!=0;
            if(k==8)f->scene->blocks.pop_back();
            if(k==12)f->scene->blocks.push_back(Box(0,3,0,.1f,3,5,7));
            if(k%7==0)f->in.forces.push_back({{-2,2,0},3,{0,0,0,8},4});
        }
        if(k==8 || k==12)b.scene->geometryRevision=b.scene->revision;
        a.Update();b.Update();
        Check(a.out.vents.size()==b.out.vents.size() && a.out.stats.indoorLinks==b.out.stats.indoorLinks &&
              a.out.stats.pressureRooms==b.out.stats.pressureRooms,"probe refresh matches a full layout rebuild");
        if(k>0 && k!=8 && k!=12)Check(old==b.out.chambers,"unchanged openings reuse chamber planes");
        else Check(old!=b.out.chambers,"a changed partition replaces its bounds");
        for(std::size_t i=0;i<a.out.vents.size();++i)
            Check(!std::memcmp(&a.JetAt(i),&b.JetAt(i),sizeof(Jet)),"probe-only pressure and heat agree bit for bit");
    }
}
void RoomSamples() {
    Fixture rooms;
    rooms.scene->blocks.push_back(Box(0,3,0,.1f,3,5,7));
    for(auto& o:rooms.scene->openings)o.open=false;
    rooms.Atmosphere({8,1,3,5});
    rooms.in.forces.push_back({{-2,2,0},4,{0,0,0,40},0});
    rooms.Update();
    const Snapshot warm=rooms.out;
    const auto left=warm.At(-2,2,4),right=warm.At(2,2,4);
    const auto outside=warm.At(-2,2,4,false);
    Check(warm.vents.empty() && left.flow.heat>10 && !right.flow.heat &&
          !left.flow.x && !left.flow.y && !left.flow.z && !left.whistle,
          "sealed room contains its own heat even away from every window");
    Check(outside.flow.x==8 && outside.flow.y==1 && outside.flow.heat==5 && warm.At(6,2,4).flow.x==8,
          "ambient-only and outside samples still resolve the outdoor field");
    rooms.Update();
    Check(rooms.out.At(-2,2,4).flow.heat<left.flow.heat && warm.At(-2,2,4).flow.heat==left.flow.heat,
          "room cooling does not mutate an older read-only snapshot");
    rooms.Change();rooms.scene->blocks.pop_back();rooms.Update();
    Check(rooms.out.roomAir.empty() && rooms.out.At(-2,2,4).flow.x==8,
          "removing the last certified partition discards its indoor sample bounds");
    // More than 64 rooms selects the same indexed path as a district.
    Fixture district;district.scene->blocks.clear();district.scene->openings.clear();
    district.Atmosphere({8,0,0,0});
    for(unsigned i=0;i<72;++i) {
        const float x=4096+float(i)*32;
        auto b=Box(x,3,-1200,5,3,5),wall=Box(x,3,-1200,.1f,3,5,7);
        auto w=Window(x-5,2,-1200,-1,0);w.open=false;
        b.building=wall.building=w.building=1+i;
        district.scene->blocks.push_back(b);district.scene->blocks.push_back(wall);
        district.scene->openings.push_back(w);
        district.in.forces.push_back({{x-1,2,-1200},3,{0,0,0,35},0});
    }
    district.Update();
    for(unsigned i=0;i<72;++i) {
        const float x=4096+float(i)*32;
        Check(district.out.At(x-2,2,-1200).flow.heat>0 && district.out.At(x+2,2,-1200).flow.heat==0 &&
              district.out.At(x+12,2,-1200).flow.x==8,"indexed room sampling keeps each district wall intact");
    }
}
void JetBoundaries() {
    Fixture f;
    f.in.bounds={-64,-64,128,128,0,16,16};
    f.in.inflow={25,0,0,0};f.in.serial=1;f.in.seconds=.1;
    f.scene->blocks.push_back(Box(0,3,0,.1f,3,5,7));
    f.scene->openings[1]=Window(-2,2,-5,0,-1,1);
    Solver world;
    auto field=world.Step(f.in);
    Check(field && field->stats.pressureRooms==2 && field->stats.flowing==2,"wind enters the left chamber");
    auto inlet=std::find_if(field->vents.begin(),field->vents.end(),
                           [](const Released& r){return !r.part;});
    Check(inlet!=field->vents.end(),"published inlet can be sampled");
    const auto& jet=inlet->jet;
    Check(WindowFlow(jet,1,jet.center[1],0).whistle>0 && field->At(-1,jet.center[1],0).whistle>0,
          "the free jet has enough reach to hit the partition");
    Check(field->At(1,jet.center[1],0).whistle==0,"sealed partition stops an exterior inlet jet");
    f.Change();f.scene->blocks.pop_back();++f.in.serial;f.in.seconds+=.1;
    auto merged=world.Step(f.in);
    Check(merged->At(1,jet.center[1],0).whistle>0 && field->At(1,jet.center[1],0).whistle==0,
          "demolition opens the passage without changing an older publication");
    f.Change();f.scene->blocks.push_back(Box(0,3,0,5,.15f,5,2));
    ++f.in.serial;f.in.seconds+=.1;
    auto slab=world.Step(f.in);
    Check(slab->At(-1,2.9f,0).whistle>0 && slab->At(-1,3.1f,0).whistle==0,
          "the spreading jet stops at the next storey");
    f.Change();f.scene->blocks.pop_back();
    f.scene->blocks.push_back(Box(0,3,0,.1f,3,5,7));
    f.scene->blocks.push_back(Box(2.5f,3,0,.1f,3,5,8));
    f.scene->openings[1]=Window(1.25f,2,-5,0,-1,1);
    f.scene->openings.push_back(Window(.1f,2,0,1,0,7));
    ++f.in.serial;f.in.seconds+=.1;
    auto inter=world.Step(f.in);
    Check(inter->stats.indoorLinks==1 && inter->stats.pressureRooms==3 &&
          inter->At(.1f,1.5f,0).whistle>0 && inter->At(1.5f,1.5f,0).whistle>0 &&
          inter->At(3,1.5f,0).whistle==0,"an offset door feeds its two neighbours but not the third room");
    f.Change();f.scene->openings[2].normal[0]=-1;
    ++f.in.serial;f.in.seconds+=.1;
    auto reversed=world.Step(f.in);
    Check(reversed->At(.1f,1.5f,0).whistle>0 && reversed->At(1.5f,1.5f,0).whistle>0 &&
          reversed->At(3,1.5f,0).whistle==0,"wall containment is independent of doorway winding");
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
    Pressure();Elevation();Thermal();Buildings();Partitions();SourceIsolation();SourceDistrict(timing);RampNetwork();RampField();DoorNetwork();SpatialRooms();ManyFaces(timing);RowBoundaries();ThroughFlow();VerifiedRoute();SealedHall();SealedSources();LongThermalPath();WindowInterval();NetworkStress(timing ? 20000 : 1000);RefreshOpenings();RoomSamples();JetBoundaries();Coupled();Stress(64,timing);Stress(800,timing);Stress(13058,timing);
    std::printf("wind_vents: %u checks passed\n",tests);
    return 0;
}
