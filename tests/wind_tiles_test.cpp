// Streaming domain tests. Real pressure, transport, opening and terrain
// survey paths. The only stand-in is the immutable terrain read callback.
#include "wind_tiles.h"
#include "wind_completions.h"
#include "atmosphere.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <set>

namespace {
using namespace crew;
using namespace crew::windflow;
unsigned checks=0,probes=0;
void Check(bool ok,const char* reason) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAILED %s\n",reason);std::exit(1);}
}
windground::Result Flat(double,double,windground::Cell& cell) noexcept {
    ++probes;cell={0.f,0.f,true};return windground::Result::found;
}
windground::Result Contour(double x,double z,windground::Cell& cell) noexcept {
    ++probes;cell={float((x-z)/256.),.35f,true};return windground::Result::found;
}
windground::Result Busy(double,double,windground::Cell&) noexcept {
    ++probes;return windground::Result::busy;
}
const float zero[3]{};
Input Base() {
    Input in{};
    in.bounds={-4096,-4096,8192,8192,0,32,32};in.dt=.175f;in.mission=1;
    in.inflow.x=10.f;
    return in;
}
void Tick(Input& in) {
    in.seconds+=in.dt;++in.serial;
}
void Survey(TileSurvey& survey,Input& in,const float* a,const float* b=nullptr,
            const float* moved=zero,TileProbe sample=Flat) {
    const auto prior=probes;
    survey.Update(a,b,moved,sample);survey.Prepare(in);
    Check(probes-prior<=48,"one bounded terrain sampling budget across both eyes");
}
std::shared_ptr<const Snapshot> Step(TileSolver& solver,Input& in) {
    Tick(in);
    auto result=solver.Step(in);
    Check(result && result->mission==in.mission && result->grid->serial==in.serial,"coherent publication");
    in.forces.clear();
    return result;
}
bool Same(const Grid& a,const Grid& b) {
    return a.values.size()==b.values.size() && a.nx==b.nx && a.nz==b.nz && a.minX==b.minX && a.minZ==b.minZ &&
        !std::memcmp(a.values.data(),b.values.data(),a.values.size()*sizeof(Value));
}
double Heat(const Grid& g) {
    double sum=0.;
    const unsigned surface=g.nx*g.nz;
    for(unsigned k=0;k<kLevels;++k)for(unsigned i=0;i<surface;++i)
        sum+=g.values[(k+1)*surface+i].heat*double(4u<<k)*g.dx*g.dz;
    return sum;
}
double Joules(const Grid& g,unsigned axis=0,double* centroid=nullptr) {
    // Independent integral against the ISA at each cell's absolute
    // altitude, without using the solver's atmosphere lookup table.
    constexpr double cp=atmo::kGamma*atmo::kRAir/(atmo::kGamma-1.);
    const auto plane=g.nx*g.nz;
    double joules=0,moment=0;
    for(unsigned k=0;k<kLevels;++k)for(unsigned i=0;i<plane;++i) {
        const auto t=g.values[(k+1)*plane+i].heat;
        if(t==0)continue;
        const float rho=atmo::Density(g.datum+g.values[i].x+AltitudeAboveGround(float(k)));
        const auto heat=cp*rho*g.dx*g.dz*double(4u<<k)*t;
        joules+=heat;
        if(centroid) {
            const double p=axis==0 ? g.minX+(i%g.nx+.5)*g.dx :
                           axis==1 ? AltitudeAboveGround(float(k)) : g.minZ+(i/g.nx+.5)*g.dz;
            moment+=heat*p;
        }
    }
    if(centroid)*centroid=joules ? moment/joules : 0.;
    return joules;
}
void ElevationEnergy() {
    for(unsigned axis=0;axis<3;++axis)for(float speed:{-30.f,30.f})for(float pulse:{-15.f,15.f}) {
        Input in=Base();in.datum=4200;in.bounds={0,0,2048,2048,0,32,32};
        in.inflow={axis==0 ? speed:0.f,axis==1 ? speed:0.f,axis==2 ? speed:0.f,0};
        auto ground=std::make_shared<windground::Map>();
        ground->revision=1;ground->nx=ground->nz=32;
        for(int z=0;z<32;++z)for(int x=0;x<32;++x)
            ground->cells.push_back({float(40*((axis==0 ? x : axis==2 ? z : 15)-15)),0,true});
        in.ground=ground;
        in.forces={{{992,8,992},8,{0,0,0,pulse},0}};
        Solver solver;Solver::Refinement detail;
        std::vector<unsigned char> received(1);
        detail.received=&received;
        double expected=0.,worst=0.,observed=0.,start=0.,finish=0.;
        for(int i=0;i<6;++i) {
            Tick(in);const auto s=solver.Step(in,&detail);
            Check(s && received[0],"test impulse reached a real receiving air cell");
            if(!i)expected=std::copysign(s->stats.appliedJ,pulse);
            else expected*=std::exp(-.041*in.dt);
            in.forces.clear();
            observed=Joules(*s->grid,axis,&finish);
            if(!i)start=finish;
            worst=(std::max)(worst,std::abs((observed-expected)/expected));
        }
        std::printf("elevated axis=%u wind=%.0f pulse=%.0f moved=%+.5f m drift=%+.8f worst=%.9f\n",
                    axis,double(speed),double(pulse),finish-start,(observed-expected)/expected,worst);
        Check(speed*(finish-start)>0,"hot and cold anomalies both move in the projected flow direction");
        Check(expected*pulse>0 && worst<.000002,"terrain and vertical transfer conserve signed sensible energy");
    }
}
void SaturatedTransport() {
    double worst=0;
    unsigned poses=0;
    for(float slope:{0.f,40.f})for(float wind:{-30.f,0.f,30.f})
        for(float heat:{-1000.f,500.f,1000.f})for(float expansion:{-5.f,0.f,20.f}) {
            auto in=Base();in.datum=4200;in.bounds={0,0,2048,2048,0,32,32};
            in.inflow={wind,0,0,0};
            auto ground=std::make_shared<windground::Map>();
            ground->revision=1;ground->nx=ground->nz=32;
            for(int z=0;z<32;++z)for(int x=0;x<32;++x)
                ground->cells.push_back({slope*(x-15),0,true});
            in.ground=ground;
            in.forces={{{992,8,992},128,{0,0,0,heat},expansion}};
            Solver solver;Solver::Refinement detail;
            std::vector<unsigned char> received(1);
            detail.received=&received;
            Tick(in);const auto field=solver.Step(in,&detail);
            Check(field && received[0] && field->stats.limitedJ>0 && field->stats.appliedJ>0,
                  "the emitter really did saturate the receiver at the source");
            const double target=std::copysign(field->stats.appliedJ,heat);
            const auto drift=std::abs((Joules(*field->grid)-target)/target);
            Check(drift<.000001,"heat accepted from the source is not clipped again during transport");
            worst=(std::max)(worst,drift);
            for(const auto& cell:field->grid->values)
                if(!(cell.heat>=-30 && cell.heat<=60))Check(false,"finite-volume temperature exceeded its bounds");
            // The pressure scratch arrays are reused after flux limiting.
            // A fresh workspace resuming this exact flow must be identical.
            ++poses;
            if(poses%9)continue;
            std::vector<Value> history(32u*32*kLevels);
            std::vector<float> age(32u*32,0.f);
            Check(solver.CopyFlow(0,0,32,history.data()),"copy the post-limit state");
            in.forces.clear();Tick(in);
            const auto follow=solver.Step(in,&detail);
            Solver other;detail.initial=&history;detail.timeAway=&age;
            const auto fresh=other.Step(in,&detail);
            Check(follow && fresh && Same(*follow->grid,*fresh->grid),
                  "heat limits cannot leak into the next pressure solve");
        }
    std::printf("saturated transport poses %u, maximum relative drift %.9g\n",poses,worst);
}
void AirLimit() {
    Input in=Base();in.datum=atmo::kAirTop;in.bounds={0,0,2048,2048,0,32,32};
    in.forces={{{992,8,992},8,{0,0,0,10},0}};
    Solver solver;Solver::Refinement detail;
    std::vector<unsigned char> received(1);
    detail.received=&received;
    Tick(in);auto empty=solver.Step(in,&detail);
    Check(empty && !received[0] && !empty->stats.appliedJ && !empty->stats.maxHeat &&
          !empty->stats.peakSpeed,"no heat or flow injected into airless cells");
    in.datum-=50;in.inflow={0,30,0,0};Tick(in);
    auto edge=solver.Step(in,&detail);
    Check(edge && received[0] && edge->stats.appliedJ>0 && edge->stats.maxHeat>0,
          "the last occupied layers still transport heat");
    for(unsigned k=0;k<kLevels;++k)if(AltitudeAboveGround(float(k))>=50.f) {
        const auto& g=*edge->grid;
        for(unsigned i=0;i<g.nx*g.nz;++i) {
            const auto v=g.values[(k+1)*g.nx*g.nz+i];
            if(v.x || v.y || v.z || v.heat)Check(false,"an airless layer acquired a nonzero velocity or heat");
        }
    }
}
void FixedAndOpenings() {
    Input in=Base();
    auto building=std::make_shared<buildingair::Scene>();
    building->stamp=5;building->revision=1;
    building->blocks={{19,1,{0,6,0},{4,6,7}}};
    building->openings={{19,1,{-4,2,0},{-1,0,0},2,2,true,false},
                        {19,1,{4,2,0},{1,0,0},2,2,true,false}};
    in.buildings=building;
    TileSolver wrapped;Solver control;
    TileSurvey survey;
    Tick(in);
    auto coarse=wrapped.Step(in);
    Check(!coarse->detail[0] && !coarse->stats.tileActive && ViewGrid(*coarse)==coarse->grid,
          "no extra domain on fixed maps");
    Check(Same(*coarse->grid,*control.Step(in)->grid),"original fixed map result unchanged");
    const float eye[]={30,3,20};
    Survey(survey,in,eye);
    for(unsigned i=0;i<4;++i) {
        Tick(in);
        in.forces={{{0,3,0},3.f,{0,0,0,15.f},1.f}};
        auto a=wrapped.Step(in),b=control.Step(in);
        Check(a->stats.open==2 && a->stats.flowing==2 && a->stats.outflow>0 &&
              a->stats.intake==b->stats.intake && a->stats.outflow==b->stats.outflow,
              "only the parent closes the mass and energy balance at openings");
        Check(Same(*a->grid,*b->grid),"nested terrain never perturbs parent");
        Check(a->At(4,2,0,true).whistle>0 && a->At(4,2,0,false).whistle==0,
              "common openings at both resolutions");
        Check(a->detail[0] && a->detail[0]->serial==a->grid->serial,"detail and parent published atomically");
    }
    auto blocked=std::make_shared<buildingair::Scene>(*building);
    for(auto& o:blocked->openings)o.open=false;
    ++blocked->revision;in.buildings=blocked;
    auto shut=Step(wrapped,in);
    Check(shut->vents.empty() && shut->At(4,2,0,true).whistle==0,"closed facade stops child airflow");
    survey.Reset();survey.Prepare(in);
    auto plain=Step(wrapped,in);
    Check(!plain->detail[0] && !plain->stats.tileActive,"leaving the stream drops its refinement");
}
void Crossing() {
    Input in=Base();
    TileSurvey survey;TileSolver solver;
    const float left[]={1018,2,224},right[]={1030,2,224};
    Survey(survey,in,left);
    // Last cell before x=1024. The 12 m source cannot directly touch
    // the next 64 m centre. Wind has to move heat across the seam.
    in.forces.push_back({{992,2,224},12,{0,0,0,24},0});
    const auto first=Step(solver,in);
    Check(first->stats.tileActive==9 && first->stats.tileRegions==1 && first->detail[0],
          "3 x 3 stream blocks around one eye");
    const auto& grid=*first->detail[0];
    Check(grid.dx==64.f && grid.nx==48 && grid.nz==48 && ViewGrid(*first)==first->detail[0],
          "the renderer sees one continuous refined grid");
    const double initial=Heat(grid);
    const auto upstream=first->At(992,2,224,false).flow;
    const auto downstream=first->At(1056,2,224,false).flow;
    Check(initial>1. && upstream.heat>1.f && downstream.heat>.001f,
          "projected flux carries heat to a neighbouring terrain block");
    Check(std::fabs(first->At(1024-.001f,2,224).flow.heat-first->At(1024+.001f,2,224).flow.heat)<.001f,
          "continuous interpolation over the shared face");
    const auto edge=first->At(-1024,2,4,false).flow;
    Check(edge.x==SampleGrid(*first->grid,-1024,2,4).x,"detail blends to global flow at the outer halo");
    const auto remote=first->At(-1700,2,4,false).flow;
    Check(remote.x==SampleGrid(*first->grid,-1700,2,4).x && remote.heat==0.f,
          "no clamped copy outside the child domain");
    Survey(survey,in,right);
    auto moved=Step(solver,in);
    Check(moved->stats.tileRetained==6 && moved->stats.tileAsleep==3 && moved->stats.tileRestored==0,
          "one block scroll preserves six existing tiles");
    Check(moved->At(992,2,224).flow.heat>1.f,"heat survives a moving eye");
    auto last=moved;
    for(unsigned i=1;i<10;++i)last=Step(solver,in);
    const double remaining=Heat(*last->detail[0]),expected=initial*std::exp(-.041*10.*in.dt);
    std::printf("thermal integral %.6f -> %.6f / %.6f expected after cooling\n",initial,remaining,expected);
    Check(std::fabs(remaining-expected)<.002*expected,"shared-face transport preserves heat apart from cooling");
    Check(first->At(992,2,224).flow.heat==upstream.heat,"immutable prior publication");
    Check(last->At(1056,2,224).flow.heat>downstream.heat,"heat is transported beyond the emitter");
    in.dt=0;
    Check(solver.Step(in)==last,"pause does not reset tiles");
    in.dt=.175f;
    Survey(survey,in,left);
    auto back=Step(solver,in);
    Check(back->stats.tileRestored==3 && back->stats.tileRetained==6,"return reuses recently parked tiles");
    Check(Heat(*back->detail[0])>expected*.94,"no loss across a round trip");
}
void Dormancy() {
    Input in=Base();in.inflow={};
    TileSurvey survey;TileSolver solver;
    const float here[]={32,2,32},away[]={22016,12,-29792};
    Survey(survey,in,here);
    in.forces={{{32,2,32},20,{2,0,0,20},0}};
    const auto start=Step(solver,in);
    const float peak=start->At(32,2,32).flow.heat;
    Survey(survey,in,away);
    auto remote=Step(solver,in);
    Check(!remote->stats.tileRetained && remote->stats.tileAsleep==9 && Heat(*remote->detail[0])==0.,
          "teleport parks state without mapping hot cells onto new ground");
    for(unsigned i=0;i<9;++i)Step(solver,in);
    Survey(survey,in,here);
    auto back=Step(solver,in);
    const auto resumed=back->At(32,2,32).flow;
    Check(back->stats.tileRestored==9 && resumed.heat>.65f*peak && resumed.heat<peak && resumed.x>0.f,
          "dormant thermal and velocity history is aged on reactivation");
    for(int i=1;i<=18;++i) {
        const float distant[]={8192.f*float(i),0,-10000.f};
        Survey(survey,in,distant);
        auto s=Step(solver,in);
        Check(s->stats.tileAsleep<=kWindSleepLimit,"bounded cache across a long flight");
    }
    Survey(survey,in,here);
    Check(!Step(solver,in)->stats.tileRestored,"inactive LRU history is bounded");
    ++in.mission;in.seconds=0;in.serial=0;
    auto fresh=Step(solver,in);
    Check(!fresh->stats.tileAsleep && !fresh->stats.tileRestored && Heat(*fresh->detail[0])==0.,
          "missions do not inherit physical history");
}
void JoinWarmMap() {
    Input in=Base();in.inflow={};
    in.forces={{{128,2,128},120,{0,0,0,12},0}};
    TileSurvey survey;TileSolver solver;
    const float eye[]={128,2,128};
    const auto world=Step(solver,in);
    const float heat=world->At(128,2,128).flow.heat;
    Survey(survey,in,eye);
    const auto joined=Step(solver,in);
    Check(heat>0 && joined->At(128,2,128).flow.heat>.5f*heat,"a late view inherits warm ambient air");
}
void Altitude() {
    TileSurvey survey;TileSolver solver;
    Input in=Base();in.datum=8053;
    const float here[]={2,0,3};
    in.forces={{{20003,4,6099},20,{0,0,0,23},0}};
    Survey(survey,in,here);auto high=Step(solver,in);
    Check(high->grid->datum==8053 && high->detail[0] && high->detail[0]->datum==8053 &&
          high->detail[2] && high->detail[2]->datum==8053,"nested solvers receive the parent altitude reference");
    in.datum=0;Survey(survey,in,here);auto sea=Step(solver,in);
    Check(!sea->detail[0]->datum && high->detail[0]->datum==8053 && !sea->stats.tileRestored &&
          Heat(*sea->detail[0])==0,"new altitude reference cannot reuse old thermal history");
}
void RemoteActivity() {
    Input in=Base();in.inflow={};in.bounds={-65536,-65536,131072,131072,0,96,96};
    TileSurvey survey;TileSolver solver;
    const float eye[]={32.f,2.f,32.f},target[]={131104.f,2.f,-16352.f};
    // First visit. Nothing is burning.
    Survey(survey,in,target);Step(solver,in);
    Survey(survey,in,eye);Step(solver,in);
    // A remote hit in the dormant region, beyond the initial map bounds.
    in.forces={{{131104,2,-16352},24,{0,0,0,16},0}};
    Survey(survey,in,eye);
    auto active=Step(solver,in);
    Check(active->stats.tileActive==13 && active->stats.tileRegions==2 && active->stats.tileRestored==4,
          "remote fire reactivates a bounded subset of dormant tiles");
    Check(active->detail[2] && Heat(*active->detail[2])>1000. && Heat(*active->grid)==0.,
          "out-of-bounds strike has an atmosphere beyond the 131 km mode");
    Check(active->At(131104,2,-16352).flow.heat>1. && ViewGrid(*active)==active->detail[0],
          "remote plume does not distract the local renderer");
    in.forces={{{-30000,2,-16352},24,{0,0,0,50},0}};
    Survey(survey,in,eye);
    const auto pair=Step(solver,in);
    Check(pair->At(131104,2,-16352).flow.heat>1.f,"hysteresis holds under a second detonation");
    Check(pair->detail[3] && Heat(*pair->detail[3])>0 && pair->stats.tileActive==17,
          "a second remote detonation has its own fine solver");
    const double before=Heat(*active->detail[2]);
    Survey(survey,in,target);
    auto back=Step(solver,in);
    Check(back->stats.tileActive==13 && !back->detail[2] && back->detail[3] && back->stats.tileRetained==4,
          "player takes over the already simulated tiles");
    const double received=Heat(*back->detail[0]);
    Check(received<before && received>.96*before,"emitter is neither lost nor applied twice after reactivation");
    in.forces={{{-16352,2,32},20,{0,0,0,14},0}};
    Survey(survey,in,target);Step(solver,in);
    in.seconds+=5.;
    Survey(survey,in,target);
    auto slept=Step(solver,in);
    Check(!slept->detail[2] && slept->stats.tileAsleep>=4,"quiet activity regions relinquish solver time");
    in.seconds+=100.;
    Survey(survey,in,eye);
    auto expired=Step(solver,in);
    Check(!expired->stats.tileRestored,"long-abandoned regions do not resurrect stale air");
}
void RemoteBurst() {
    Input in=Base();in.inflow={};in.bounds={-65536,-65536,131072,131072,0,96,96};
    TileSurvey survey;TileSolver solver;
    const float eye[]={32,2,32};
    for(int i=0;i<6;++i)in.forces.push_back({{131104+float(i),2,-16352},2,{.3f,0,0,.36f},0});
    Survey(survey,in,eye);
    auto active=Step(solver,in);
    Check(active->detail[2] && Heat(*active->detail[2])>0 && active->stats.tileRegions==2,
          "nearby small impulses collectively wake one remote region");
    Input reference=Base();reference.inflow={};
    const auto& g=*active->detail[2];
    reference.bounds={g.minX,g.minZ,g.dx*g.nx,g.dz*g.nz,0,g.nx,g.nz};
    for(int i=0;i<6;++i)reference.forces.push_back({{131104+float(i),2,-16352},2,{.3f,0,0,.36f},0});
    Solver direct;Solver::Refinement nested;
    Tick(reference);
    auto result=direct.Step(reference,&nested);
    Check(result && std::fabs(Heat(*result->grid)-Heat(g))<.0001,
          "ranking does not replace the individual thermal sources supplied to a refined solve");
}
double FineHeat(const Snapshot& snap) {
    double sum=0;
    std::set<std::pair<float,float>> occupied;
    const auto add=[&](const Grid& g) {
        Check(g.dx==64 && g.dz==64 && g.serial==snap.grid->serial,"overflow preserves the same grid and step");
        for(unsigned z=0;z<g.nz;z+=16)for(unsigned x=0;x<g.nx;x+=16)
            Check(occupied.emplace(g.minX+x*g.dx,g.minZ+z*g.dz).second,"a fine block has exactly one owner");
        sum+=Heat(g);
    };
    for(const auto& g:snap.detail)if(g)add(*g);
    for(const auto& g:snap.overflow)add(*g);
    Check(occupied.size()==snap.stats.tileActive,"published blocks equal the active count");
    return sum;
}
std::shared_ptr<const Snapshot> ReferenceHeat(const std::vector<Force>& sources,float x,float z) {
    auto state=Base();state.inflow={};state.forces=sources;
    state.bounds={x,z,2048,2048,0,32,32};Tick(state);
    Solver solver;Solver::Refinement detail;
    std::vector<unsigned char> received(sources.size());
    detail.received=&received;
    return solver.Step(state,&detail);
}
void SourceLow() {
    const Force warm{{32,2,32},64,{0,0,0,16.f},0};
    const Force pulse{{32,2,32},64,{0,0,0,.0000001f},0};
    const auto one=ReferenceHeat({warm},0,0);
    const auto two=ReferenceHeat({warm,pulse},0,0);
    const auto tiny=ReferenceHeat({pulse},0,0);
    const auto low=[](const Grid& g){double v=0;for(const auto& x:g.remainder)v+=x.savedJ;return v;};
    std::printf("source carry low=%.12g delta=%.12g expected=%.12g\n",low(*two->grid)-low(*one->grid),
                two->stats.appliedJ-one->stats.appliedJ,tiny->stats.sourceJ);
    Check(!two->grid->remainder.empty() && std::abs(low(*two->grid)-low(*one->grid)-tiny->stats.sourceJ)<1.e-5*(1.+tiny->stats.sourceJ) &&
          std::abs(two->stats.appliedJ-one->stats.appliedJ-tiny->stats.sourceJ)<1.e-5*(1.+tiny->stats.sourceJ),
          "a below-ULP source retains its energy in the actual published state");
    // Non-power-of-two baseline can promote a low word to the high float.
    // Account for both, never infer deposited energy from the low word alone.
    const Force hot{{32,2,32},64,{0,0,0,24.f},0};
    const Force weak{{32,2,32},64,{0,0,0,.0000004f},0};
    const auto base=ReferenceHeat({hot},0,0),added=ReferenceHeat({hot,weak},0,0),single=ReferenceHeat({weak},0,0);
    Check(std::abs(added->stats.appliedJ-base->stats.appliedJ-single->stats.sourceJ)<1.e-5*(1.+single->stats.sourceJ),
          "rounded source carry and high temperature together preserve the smaller impulse");
}
void Overflow() {
    SourceLow();
    Input in=Base();in.inflow={};
    TileSurvey survey;TileSolver solver;
    const float eye[]={32,2,32};
    // The fifth and later impulse sites are outside the entire parent
    // field, and one is below the normal ranking threshold.
    for(int i=0;i<8;++i) {
        const float x=float(131072+i*8192+416);
        in.forces.push_back({{x,2,-15968},20,{0,0,0,24},0});
    }
    in.forces.push_back({{-196192,2,416},2,{0,0,0,.1f},0});
    const auto original=in.forces;
    Survey(survey,in,eye);auto first=Step(solver,in);
    const auto& d=first->stats;
    Check(d.eligible==9 && d.extraSources==5 && d.extraBlocks==5 && first->overflow.size()==5 &&
          !d.uncovered && !d.noReceiver,"all distant sources beyond four slots have fine receivers");
    const auto unit=ReferenceHeat({original[0]},131072,-16384);
    const auto tiny=ReferenceHeat({original.back()},-196608,0);
    const double expected=8*Heat(*unit->grid)+Heat(*tiny->grid);
    const double referenceJ=8*unit->stats.sourceJ+tiny->stats.sourceJ;
    const double initial=FineHeat(*first);
    Check(std::abs(initial-expected)<.00001*expected && std::abs(d.sourceJ-referenceJ)<.000001*referenceJ &&
          std::abs(d.appliedJ-referenceJ)<.000001*referenceJ && !Heat(*first->grid),
          "distant fine heat agrees with isolated solves, without adding a parent copy");
    for(const auto& f:original)
        Check(first->At(f.point[0],2,f.point[2]).flow.heat>0,"each out-of-map plume is queryable");
    Survey(survey,in,eye);auto steady=Step(solver,in);
    Check(!steady->stats.sourceJ && !steady->stats.appliedJ && FineHeat(*steady)<initial &&
          FineHeat(*steady)>.98*initial,"steady overflow cools, without replaying an input");
    const auto& target=original.back();
    const auto prior=steady->At(target.point[0],2,target.point[2]).flow.heat;
    Survey(survey,in,target.point);auto joined=Step(solver,in);
    Check(joined->detail[0] && joined->stats.extraBlocks==4 && !joined->stats.sourceJ &&
          joined->At(target.point[0],2,target.point[2]).flow.heat>prior*.95f,
          "a camera takes over a spill block without a second injection");
    Check(FineHeat(*joined)<initial && FineHeat(*joined)>.95*initial,"crossing between residency classes conserves heat");
    const auto originalHeat=first->At(target.point[0],2,target.point[2]).flow.heat;
    in.seconds+=5.;Survey(survey,in,target.point);auto expired=Step(solver,in);
    Check(expired->overflow.empty() && expired->stats.tileAsleep>=4 &&
          first->At(target.point[0],2,target.point[2]).flow.heat==originalHeat,
          "expired spill domains release workspace and retain older snapshots unchanged");
    std::printf("distant source coverage %zu extra %zu blocks %zu, heat %.6f / %.6f J\n",
                d.eligible,d.extraSources,d.extraBlocks,d.appliedJ,referenceJ);
}
void SeamEnergy() {
    Input in=Base();in.inflow={};in.bounds={-1024,-1024,2048,2048,0,32,32};
    TileSurvey survey;TileSolver solver;
    const float eye[]={32,2,32};
    // The nominal radius is smaller than the distance to the edge.
    // Bilinear support still reaches a centre on either side of x=2048.
    in.forces={{{2058,2,544},2,{0,0,0,.35f},0},{{2040,2,544},2,{0,0,0,.25f},0}};
    const auto reference=ReferenceHeat(in.forces,1024,0);
    Survey(survey,in,eye);auto field=Step(solver,in);
    Check(field->stats.extraSources==2 && field->stats.extraBlocks==1 && !field->stats.uncovered &&
          !field->stats.noReceiver,"two overlapping kernels share one overflow block");
    const double observed=FineHeat(*field),expected=Heat(*reference->grid);
    Check(std::abs(observed-expected)<.0001*expected &&
          std::abs(field->stats.sourceJ-reference->stats.sourceJ)<.000001*field->stats.sourceJ,
          "parent-edge and spill cell heat equals the same two unsplit sources");
    Check(field->At(2048,2,544).flow.heat>0 &&
          std::abs(field->At(2047.999f,2,544).flow.heat-field->At(2048.001f,2,544).flow.heat)<.000001f,
          "air samples have no thermal hole at an overflow seam");
    in.forces={{{32,2,32},64,{0,0,0,500},0},{{32,2,32},64,{0,0,0,500},0}};
    Survey(survey,in,eye);auto hot=Step(solver,in);
    const auto& d=hot->stats;
    Check(d.sourceJ>d.appliedJ && d.limitedJ>0 &&
          std::abs(d.sourceJ-d.appliedJ-d.limitedJ)<1.e-6*d.sourceJ,"physical temperature limits are separately accounted");
}
double FineJoules(const Snapshot& s) {
    double sum=0;
    for(const auto& g:s.detail)if(g)sum+=Joules(*g);
    for(const auto& g:s.overflow)sum+=Joules(*g);
    return sum;
}
void CrossRegionTransport() {
    for(float strength:{.9f,1.5f})for(int axis=0;axis<3;++axis)for(float speed:{-30.f,30.f}) {
        Input in=Base();in.bounds={-1024,-1024,2048,2048,0,32,32};
        in.inflow={axis==1 ? 0.f : speed,0,axis==0 ? 0.f : speed,0};
        const float home[]={32,2,32},across[]={1536,2,1536};
        TileSurvey a,b;TileSolver separate,joined;
        double worst=0,exchange=0;
        for(unsigned step=0;step<10;++step) {
            if(!step)in.forces={{{axis==1 ? 544.f:2048.f,2,axis==0 ? 544.f:2048.f},2,
                                 {0,0,0,axis==1 ? -strength:strength},0}};
            Input control=in;
            Survey(a,in,home);Survey(b,control,across);
            auto x=Step(separate,in),y=Step(joined,control);
            const auto& d=x->stats;
            if(!step && axis<2) {
                Check((strength>1.f)==(x->detail[2]!=nullptr) && (strength>1.f)==x->overflow.empty(),
                      "the same shared boundary works for ranked and spill patches");
                const float u=axis==0 ? 2048.f:544.f,v=axis==1 ? 2048.f:544.f;
                Check(std::abs(x->At(u,2,v).flow.heat)>0,"no cold gap on a shared face");
            }
            Check(d.forwardJ>=0 && d.reverseJ>=0 &&
                  std::abs(d.forwardJ+d.reverseJ-d.exchangedJ)<.00001*(1.+d.exchangedJ),"signed face totals cover all completed transfers");
            Check(d.seamColumns>=16 && !d.uncovered && !d.noReceiver &&
                  d.exchangeErrorJ<=1.e-5*d.exchangedJ+.001,"adjacent domains debit and credit the same energy");
            const double sx=FineHeat(*x),sy=FineHeat(*y);
            const double jx=FineJoules(*x),jy=FineJoules(*y);
            worst=(std::max)(worst,std::abs((jx-jy)/jy));exchange+=d.exchangedJ;
            Check(std::abs(jx-jy)<.000001*std::abs(jy),"split pressure domains preserve the same joules");
            Check(std::abs(sx-sy)<=.00001*std::abs(sy),"a strong crosswind conserves the joined reference heat");
        }
        Check(exchange>0 && worst<.00001,"measurable transport across edges and corners without reinjection");
        std::printf("seam strength %.1f axis=%d wind %.0f relative %.9f exchanged %.3f J\n",
                    double(strength),axis,double(speed),worst,exchange);
    }
}
void WeakCrosswind() {
    // Two consecutive 26-step / seven-pulse windows, as in the 516 km
    // trace. The archive does not contain every per-cell temperature,
    // so explicitly control the crosswind and source here.
    double worst=0,largestProjection=0;
    for(float wind:{.1f,-.3f})for(float sign:{1.f,-1.f}) {
        Input in=Base();in.bounds={-260970,-260970,521940,521940,0,16,16};
        in.datum=38;in.dt=.19f;in.inflow={wind,0,.45f,0};
        const float eye[]={32,2,32};
        TileSurvey survey;TileSolver solver;
        double repaid=0;
        for(int batch=0;batch<2;++batch) {
            double q=0,raw=0,loss=0,leg=0,charged=0,received=0,compensation=0;
            std::size_t pulses=0,faces=0;
            for(int i=0;i<26;++i) {
                if(i%4==0)in.forces.push_back({{wind>0 ? 2018.f:2038.f,2,536+float(i%7)},21,{0,0,0,sign*6.4f},0});
                Survey(survey,in,eye);const auto frame=Step(solver,in);
                const auto& d=frame->stats;
                pulses+=d.eligible;faces+=d.transferCount;
                q+=d.exchangedJ;raw+=d.projectionErrorJ;loss+=d.exchangeErrorJ;
                leg+=d.chargeErrorJ;received+=d.creditedJ;charged+=d.debitedJ;compensation+=d.lowChangeJ;
                repaid+=d.returnedJ;
                double saved=0;
                const auto inspect=[&](const Grid& g) {
                    unsigned previous=0;
                    for(const auto& h:g.remainder) {
                        const auto layer=h.slot%kLevels,col=h.slot/kLevels;
                        if(h.slot<previous || col>=g.nx*g.nz)Check(false,"a precision term belongs to one actual cell");
                        previous=h.slot+1;
                        const auto temperature=g.values[(layer+1)*g.nx*g.nz+col].heat;
                        const auto next=std::nextafter(std::abs(temperature),std::numeric_limits<float>::infinity());
                        constexpr double cp=atmo::kGamma*atmo::kRAir/(atmo::kGamma-1.);
                        const auto altitude=g.datum+g.values[col].x+AltitudeAboveGround(float(layer));
                        const double cap=cp*atmo::Density(altitude)*g.dx*g.dz*double(4u<<layer);
                        if(!(std::isfinite(h.sampleJ+h.savedJ) && h.sampleJ==h.savedJ &&
                             std::abs(h.sampleJ)<=.50001*cap*(next-std::abs(temperature))))
                            Check(false,"the low word must be sub-ULP energy, never an arbitrary balancing number");
                        saved+=std::abs(h.savedJ);
                    }
                };
                for(const auto& g:frame->detail)if(g)inspect(*g);
                for(const auto& g:frame->overflow)inspect(*g);
                Check(saved==d.storedJ && !d.lowLimitJ && d.recoveryErrorJ<.00002,
                      "actual stored low words, recovery and range limits agree");
            }
            Check(pulses==7 && faces>0 && q>0 && raw>.00001*q+.026,
                  "the old independent float writes would reject this physically meaningful weak transfer");
            Check(loss<.00001*q+.026 && leg<.00001*q+.026 && std::abs(raw-compensation)<loss+.00001 &&
                  std::abs(received-q)<leg+.00001 && std::abs(charged-q)<leg+.00001 &&
                  std::abs(received-charged)<loss+.00001,
                  "both actual state changes match the requested signed flux at the original limit");
            worst=(std::max)(worst,(std::max)(loss,leg)/q);
            largestProjection=(std::max)(largestProjection,raw/q);
        }
        Check(repaid>0,"repeated sub-float transfers eventually change the stored float temperatures");
    }
    std::printf("weak shared faces, worst float-only residual %.9g, physical %.9g\n",largestProjection,worst);
}
void RecoverSubcellHeat() {
    // An isolated prior low word with no input or live exchange must
    // feed the solver, rather than merely reducing a diagnostic.
    for(double energy:{-36.5,42.75})for(float sleep:{0.f,7.f}) {
        Input in=Base();in.bounds={0,0,1024,1024,0,16,16};in.inflow={};in.dt=.19f;in.datum=38;
        Solver solver;Solver::Refinement detail;
        std::vector<Value> initial(256*kLevels);
        std::vector<float> age(256,sleep);
        Solver::ThermalPatch history;
        history[0].levels.assign(256,0.f);
        history[0].remainder.push_back({104*kLevels+3,energy});
        detail.initial=&initial;detail.timeAway=&age;detail.history=&history;
        Tick(in);const auto fresh=solver.Step(in,&detail);
        const auto expected=energy*std::exp(-.041*(sleep+in.dt));
        double actual=Joules(*fresh->grid);
        for(const auto& low:fresh->grid->remainder)actual+=low.sampleJ;
        Check(!fresh->stats.sourceJ && !fresh->stats.exchangedJ && !fresh->stats.lowLimitJ &&
              std::abs(actual-expected)<.000001*std::abs(expected) &&
              std::abs(fresh->stats.returnedJ-std::abs(expected))<.000001*std::abs(expected) &&
              fresh->grid->values[4*256+104].heat*energy>0,
              "a restored thermal correction cools once at the right cell and produces a measurable signed change");
    }
}
void RankedPair() {
    Input in=Base();in.bounds={-1024,-1024,2048,2048,0,32,32};in.inflow={30,0,0,0};
    // Two independent 2 x 2 hot domains meet along x=133120. A third
    // small source falls exactly between them. The control sees one grid.
    in.forces={{{132480,2,544},16,{0,0,0,.08f},0},{{133888,2,544},16,{0,0,0,.08f},0},
               {{133120,2,544},2,{0,0,0,.9f},0}};
    const float here[]={32,2,32},there[]={133120,2,544};
    TileSurvey a,b;TileSolver separate,joined;
    for(int i=0;i<10;++i) {
        Input control=in;
        Survey(a,in,here);Survey(b,control,there);
        auto split=Step(separate,in),one=Step(joined,control);
        Check(split->detail[2] && split->detail[3] && split->overflow.empty() &&
              split->stats.seamColumns==32 && split->stats.exchangedJ>0,
              "two existing ranked domains exchange across their full shared edge");
        const double expected=FineHeat(*one);
        Check(std::abs(FineHeat(*split)-expected)<1.e-5*expected &&
              std::abs(split->At(133120,2,544).flow.heat)>0,
              "ranked patches keep their common heat and do not blend across a fictitious exterior");
    }
}
windground::Result Valley(double,double,windground::Cell& c) noexcept {
    ++probes;c={-1024,0,true};return windground::Result::found;
}
void ColdSources() {
    const float home[]={32,2,32};
    for(unsigned count:{10u,54u}) {
        Input in=Base();in.inflow={};in.bounds={-65536,-65536,131072,131072,0,96,96};
        TileSurvey survey;TileSolver solver;
        for(unsigned i=0;i<count;++i)in.forces.push_back({{131488.f+8192*i,-1022,416},20,{0,0,0,22},0});
        const auto prime=[&](TileProbe probe) {
            const auto prior=probes;
            survey.Update(home,nullptr,zero,probe,true);survey.Prepare(in);
            Check(probes-prior<=48,"terrain seeding and ordinary survey share one bounded read budget");
            return Step(solver,in);
        };
        const auto initial=prime(Valley);
        const auto& first=initial->stats;
        Check(!first.uncovered && !first.noReceiver && first.eligible+first.deferred==count &&
              first.deferred==(count>48 ? count-48 : 0) && first.appliedJ>0,
              "low valleys receive a real elevation before heating");
        const auto follow=prime(Valley);
        const auto& later=follow->stats;
        Check(!later.uncovered && !later.noReceiver && !later.expired && !later.deferred &&
              later.replayed==first.deferred && later.eligible==first.deferred,
              "only the exact unsurveyed pulses resume once the next survey is ready");
        const auto joules=first.appliedJ/first.eligible;
        Check(std::abs(first.appliedJ+later.appliedJ-joules*count)<joules*1.e-5,
              "crossing the survey budget does not alter the total deposited heat");
        const auto quiet=prime(Valley);
        Check(!quiet->stats.appliedJ && !quiet->stats.replayed,"a resumed event cannot be heated again");
    }
    Input in=Base();in.inflow={};in.forces={{{131488,-1022,416},20,{0,0,0,22},0}};
    TileSurvey survey;TileSolver solver;
    Survey(survey,in,nullptr,nullptr,zero,Busy);
    auto blocked=Step(solver,in);
    Check(blocked->stats.deferred==1 && !blocked->stats.appliedJ,"a busy elevation lookup defers the intact pulse");
    Survey(survey,in,nullptr,nullptr,zero,Valley);
    auto free=Step(solver,in);
    Check(free->stats.replayed==1 && free->At(131488,-1022,416).flow.heat>0 &&
          !free->stats.noReceiver,"remote physics works even without a camera");
    in.forces={{{-300000,-1022,416},20,{0,0,0,22},0}};
    Survey(survey,in,nullptr,nullptr,zero,Busy);Step(solver,in);
    ++in.mission;Survey(survey,in,nullptr,nullptr,zero,Valley);
    auto fresh=Step(solver,in);
    Check(!fresh->stats.replayed && !fresh->stats.appliedJ,"a pending pulse cannot leak into another mission");
}
windground::Result Basin(double x,double z,windground::Cell& c) noexcept {
    ++probes;
    const auto edge=[](double p) {
        const double local=p-1024.*std::floor(p/1024.);
        return (std::min)(std::abs(local-96.),std::abs(local-160.));
    };
    c={float(std::hypot(edge(x),edge(z))*.125),0,true};
    return windground::Result::found;
}
void KernelSurvey() {
    for(float start:{-131072.f,131072.f})for(float heat:{.25f,8.f}) {
        Input in=Base();in.inflow={};
        in.forces={{{start+128,2,128},2,{0,0,0,heat},0}};
        const auto expected=ReferenceHeat(in.forces,start,0);
        TileSurvey survey;TileSolver solver;
        const float here[]={32,2,32};
        auto baseline=probes;
        survey.Update(here,nullptr,zero,Basin,true);
        survey.Prepare(in);const auto snapshot=Step(solver,in);
        const auto& d=snapshot->stats;
        std::printf("cold basin X=%.0f pulse=%.2f, %zu unreceived, %.5f of %.5f J, %u reads\n",
                    double(start),double(heat),d.noReceiver,d.appliedJ,expected->stats.appliedJ,probes-baseline);
        Check(probes-baseline<=48 && !d.deferred && d.eligible==1 && !d.uncovered && !d.noReceiver &&
              !d.rejected.serial && (d.extraSources==1)==(heat<1),
              "the receiver survey stays inside the existing budget for fixed and overflow hillsides");
        Check(std::abs(d.appliedJ-expected->stats.appliedJ)<.000001*expected->stats.appliedJ,
              "all four real receiving columns were sampled before the first heat pulse");
        // Targeted sampling cannot skip any of the other terrain cells.
        for(unsigned i=0;i<160;++i)Survey(survey,in,here,nullptr,zero,Basin);
        auto settled=Step(solver,in);
        Check(settled->stats.tileSurveyed==settled->stats.tileActive*256 && !settled->stats.appliedJ,
              "ordinary survey finishes every active block without replaying the pulse");
    }
}
void ReceiverEvidence() {
    const auto rejected=[](float y,float datum,bool obstructed,bool busy) {
        auto in=Base();in.inflow={};in.datum=datum;
        in.forces={{{131168,y,96},2,{0,0,0,.25f},0}};
        if(obstructed) {
            auto b=std::make_shared<buildingair::Scene>();
            b->stamp=1;b->blocks={{1,0,{131168,12,96},{32,12,32}}};in.buildings=b;
        }
        TileSurvey survey;TileSolver solver;
        Survey(survey,in,nullptr,nullptr,zero,busy ? Busy : Flat);
        auto result=Step(solver,in);
        if(busy) {
            Check(result->stats.deferred==1 && !result->stats.noReceiver,"busy first read waits for terrain");
            in.seconds+=5.;Survey(survey,in,nullptr,nullptr,zero,Busy);result=Step(solver,in);
            Check(result->stats.expired==1,"report expired terrain wait without lifting the source");
        }
        const auto& d=result->stats;
        const auto& m=d.rejected;
        Check(d.noReceiver==1 && d.eligible==1 && !d.uncovered && !d.appliedJ && m.serial==in.serial &&
              m.overflow && m.columns==1 && m.known==unsigned(!busy) && m.minimum==0 && m.maximum==0 &&
              m.pulse.point[0]==131168 && m.pulse.point[1]==y && m.pulse.point[2]==96,
              "a rejected source records its original mission position and actual receiving terrain");
        return m;
    };
    Check(rejected(-12,0,false,false).below==1,"genuinely buried pulses stay buried");
    Check(rejected(8000,0,false,false).above==1,"above-volume pulses stay outside the last layer");
    Check(rejected(2,atmo::kAirTop,false,false).vacuum==1,"no mass in a vacuum");
    Check(rejected(2,0,true,false).noOpenVolume==1,"an occupied air cell is not a missing horizontal region");
    Check(rejected(-12,0,false,true).below==1,"a failed survey remains distinguishable from measured ground");
}
void GrowDomain() {
    const Area small{-1024,-1024,2048,2048,0,32,32};
    const Area larger{-1831,-1413,3862,3353,0,32,32};
    const Area widest{-4300,-6700,9763,9978,0,32,32};
    Check(larger.Expands(small) && widest.Expands(larger) && !small.Expands(larger) && !small.Expands(small),
          "only genuine growth of a containing rectangle can retain air state");
    double worst=0;
    for(float heat:{-23.f,23.f})for(bool pair:{false,true}) {
        Solver solver;
        auto in=Base();in.bounds=small;in.streamed=true;in.datum=1350;in.inflow={};
        in.forces={{{-224,2,96},24,{0,0,0,heat},0}};
        if(pair)in.forces.push_back({{608,2,608},24,{0,0,0,-heat},0});
        Tick(in);auto before=solver.Step(in);
        const auto initial=before;
        const auto anchor=before->At(-224,2,96,false);
        in.forces.clear();
        for(const auto& area:{larger,widest}) {
            in.bounds=area;Tick(in);const auto grown=solver.Step(in);
            const auto& d=grown->stats;
            Check(d.grewFromWidth==before->grid->nx*before->grid->dx && d.carryAbsoluteJ>0 &&
                  !d.carryLimitedJ && std::abs(Joules(*before->grid)-d.carryInJ)<1.e-6*d.carryAbsoluteJ,
                  "the carry starts with the previous signed energy, even under cancellation");
            const auto error=std::abs(d.carryOutJ-d.carryInJ)/d.carryAbsoluteJ;
            worst=(std::max)(worst,error);
            Check(error<.000001 && grown->At(-224,2,96,false).flow.heat*heat>0 &&
                  !grown->At(area.minX+4,2,area.minZ+4,false).flow.heat,
                  "a physically stationary warm/cold pulse survives off-centre growth without filling new exterior");
            if(pair)Check(grown->At(608,2,608,false).flow.heat*heat<0,"opposite-signed anchors remain separate");
            Tick(in);before=solver.Step(in);
            Check(!before->stats.grewFromWidth && !before->stats.carryInJ,
                  "no remap or replay at an unchanged footprint");
        }
        Check(initial->At(-224,2,96,false).flow.heat==anchor.flow.heat,
              "resizing never writes into older published snapshots");
    }
    for(int scenario=0;scenario<6;++scenario) {
        Solver solver;auto in=Base();in.bounds=small;in.inflow={};
        in.streamed=scenario!=0;in.forces={{{-224,2,96},24,{0,0,0,23},0}};
        Tick(in);solver.Step(in);
        in.forces.clear();Tick(in);in.bounds=larger;
        if(scenario==1)++in.mission;
        if(scenario==2)in.datum=1600;
        if(scenario==3)in.bounds.minX=0; // grows but discards old ground
        if(scenario==4)++in.bounds.nx;
        if(scenario==5)in.seconds=0;
        const auto reset=solver.Step(in);
        Check(reset && !reset->stats.grewFromWidth && !reset->stats.maxHeat,
              "fixed maps, mission changes, datum changes, translations, resolution changes and rewinds reset");
    }
    {
        Solver moving;
        auto step=Base();step.streamed=true;step.bounds=small;step.inflow={6,0,0,0};
        Tick(step);moving.Step(step);
        step.bounds={-4096,-4096,8192,8192,0,32,32};step.inflow={-6,0,0,0};
        Tick(step);const auto front=moving.Step(step);
        Check(front->At(0,2,0,false).flow.x>0 && front->At(3900,2,0,false).flow.x<0,
              "the weather front retains existing momentum and fills only the new region with fresh inflow");
    }
    {
        Solver masked;auto step=Base();step.streamed=true;step.bounds=small;step.inflow={};
        step.forces={{{-224,2,96},2,{0,0,0,20},0}};
        Tick(step);masked.Step(step);
        auto sealed=std::make_shared<buildingair::Scene>();sealed->stamp=1;
        sealed->blocks={{13,0,{-224,64,96},{360,64,360}}};
        step.buildings=sealed;step.bounds=larger;step.forces.clear();Tick(step);
        const auto blocked=masked.Step(step);
        const auto& d=blocked->stats;
        Check(d.carryInJ>0 && d.carryOutJ==0 && std::abs(d.carryInJ-d.carryLimitedJ)<1.e-6*d.carryInJ,
              "a new solid has zero receiving volume and cannot leak stored heat into another location");
    }
    // A closed, subdivided storey keeps its own atmosphere independently
    // of resizing the outdoor pressure workspace.
    Solver building;
    auto scene=std::make_shared<buildingair::Scene>();scene->stamp=14;scene->revision=3;
    scene->blocks={{9,0,{0,3,0},{5,3,5}},{9,1,{0,3,0},{.1f,3,5}}};
    scene->openings={{9,2,{-5,2,0},{-1,0,0},2,2,false,false}};
    auto in=Base();in.bounds=small;in.streamed=true;in.inflow={};in.buildings=scene;
    in.forces={{{-2,2,1},3,{0,0,0,22},0}};
    Tick(in);auto b=building.Step(in);
    in.bounds=larger;in.forces.clear();Tick(in);const auto open=building.Step(in);
    Check(open->chambers && b->chambers==open->chambers && open->At(-2,2,1).flow.heat>0 &&
          open->At(-2,2,1).flow.heat<b->At(-2,2,1).flow.heat && !open->At(2,2,1).flow.heat,
          "unchanged room pressure and thermal history survive the exterior growth");
    std::printf("signed heat under expanding, off-centre domains: worst relative drift %.9g\n",worst);
}
void GrowFineTiles() {
    const float here[]={96,2,96},far[]={19616,2,96},offset[]={32768,0,-16384};
    const float shifted[]={here[0]+offset[0],here[1],here[2]+offset[2]};
    TileSurvey survey;TileSolver solver;
    auto in=Base();in.inflow={};in.bounds={-1024,-1024,2048,2048,0,32,32};
    for(unsigned i=0;i<100;++i)Survey(survey,in,here);
    in.forces={{{96,2,96},16,{0,0,0,22},0},{{5216,2,96},2,{0,0,0,.35f},0}};
    Survey(survey,in,here);auto prior=Step(solver,in);
    const auto plume=prior->At(5216,2,96).flow.heat;
    Check(plume>0 && prior->stats.extraSources==1,"a remote source lies outside the former world grid");
    in.bounds={-8192,-8192,16384,16384,0,32,32};
    Survey(survey,in,shifted,nullptr,offset);auto next=Step(solver,in);
    Check(next->stats.grewFromWidth==2048 && next->stats.tileSurveyed>=9*256 &&
          next->At(96,2,96).flow.heat>.95f*prior->At(96,2,96).flow.heat,
          "the same mission anchor and fine terrain stay warm across a local rebase and growth");
    Check(!next->stats.sourceJ && !next->stats.noReceiver && next->At(5216,2,96).flow.heat>.95f*plume &&
          !SampleGrid(*next->grid,5216,2,96).heat,
          "an old off-grid event survives in its original patch without becoming a second coarse injection");
    Survey(survey,in,far);auto sleeping=Step(solver,in);
    Check(sleeping->stats.tileAsleep>=9,"the old camera patch can sleep");
    in.bounds={-32768,-32768,65536,65536,0,32,32};
    in.forces={{{24096,2,96},16,{0,0,0,18},0}};
    Survey(survey,in,here);auto resumed=Step(solver,in);
    Check(resumed->stats.tileRestored>=9 && resumed->At(96,2,96).flow.heat>0 &&
          resumed->stats.eligible==1 && resumed->At(24096,2,96).flow.heat>0 &&
          resumed->stats.appliedJ>0 && !resumed->stats.noReceiver,
          "growth retains parked history and applies a new pulse beyond the prior boundary exactly once");
    in.forces={{{-300000,-1022,416},20,{0,0,0,22},0}};
    Survey(survey,in,here,nullptr,zero,Busy);auto cold=Step(solver,in);
    Check(cold->stats.deferred==1 && !cold->stats.sourceJ,"a pending low-valley pulse waits");
    in.bounds={-65536,-65536,131072,131072,0,32,32};
    Survey(survey,in,here,nullptr,zero,Valley);auto warm=Step(solver,in);
    Check(warm->stats.replayed==1 && warm->stats.eligible==1 && warm->stats.appliedJ>0 &&
          !warm->stats.noReceiver && warm->At(-300000,-1022,416).flow.heat>0,
          "a deferred off-grid event is not discarded when the parent grows");
}
void RevisingTerrain() {
    const auto ground=[](float y,unsigned version) {
        auto map=std::make_shared<windground::Map>();
        map->nx=map->nz=32;map->revision=version;map->cells.assign(32*32,{y,.1f,true});
        return map;
    };
    const auto setup=[&](float oldLevel,float delta) {
        auto in=Base();in.streamed=true;in.dt=.001f;in.inflow={};
        in.bounds={0,0,2048,2048,0,32,32};in.ground=ground(oldLevel,1);
        in.forces={{{992,oldLevel+2,992},2,{0,0,0,delta},0}};
        return in;
    };
    double worst=0;
    for(bool fine:{false,true})for(float pulse:{-12.f,12.f})for(float initial:{0.f,3210.f}) {
        Solver solver;
        Solver::Refinement nested;
        const auto* detail=fine ? &nested : nullptr;
        auto in=setup(initial,pulse);
        Tick(in);auto origin=solver.Step(in,detail);
        const auto original=Joules(*origin->grid);
        const double cooling=std::exp(-.041*in.dt);
        in.forces.clear();
        double expected=original;
        for(float next:{38.f,720.f,25.f,-135.f,initial}) {
            in.ground=ground(next,unsigned(in.serial+1));Tick(in);
            const auto measured=solver.Step(in,detail);
            expected*=cooling;
            const auto error=std::abs((Joules(*measured->grid)-expected)/expected);
            worst=(std::max)(worst,error);
            Check(error<.000002 && !measured->stats.grewFromWidth,
                  "successive terrain refinements preserve cold and hot sensible energy without a domain move");
        }
        Check(Joules(*origin->grid)==original,"recalibration does not alter the previous ground or its thermal state");
    }
    Solver partial;
    auto occupied=setup(0,15);
    auto wall=std::make_shared<buildingair::Scene>();wall->stamp=2;
    wall->blocks={{1,0,{992,8,992},{16,8,32}}};occupied.buildings=wall;
    Tick(occupied);auto before=partial.Step(occupied);
    occupied.forces.clear();occupied.ground=ground(50,2);Tick(occupied);auto after=partial.Step(occupied);
    const double available=.5*Joules(*before->grid)*std::exp(-.041*occupied.dt);
    Check(before->stats.obstructed && !after->stats.obstructed &&
          std::abs(Joules(*after->grid)-available)<.000002*available,
          "the old partial air volume cannot fill an open cell with twice its energy");
    for(float sign:{-1.f,1.f}) {
        Solver limits;auto in=setup(0,sign*100000.f);
        Tick(in);limits.Step(in);in.forces.clear();in.ground=ground(8000,2);Tick(in);
        const auto high=limits.Step(in);
        Check(high && high->stats.maxHeat<=(sign>0 ? 60.f:30.f) && high->stats.maxHeat>29.f,
              "a smaller mass still observes the absolute temperature range");
        in.ground=ground(atmo::kAirTop,3);Tick(in);
        const auto vacuum=limits.Step(in);
        Check(!vacuum->stats.maxHeat && !vacuum->stats.peakSpeed,"no mass remains to receive heat in a vacuum");
    }
    Solver baseline,revising;
    auto first=setup(100,15);
    Tick(first);baseline.Step(first);revising.Step(first);first.forces.clear();Tick(first);
    auto second=first;second.ground=ground(100,2);
    Check(Same(*baseline.Step(first)->grid,*revising.Step(second)->grid),
          "unchanged cells remain bit-identical after a survey publication");
    Solver buried;auto now=setup(0,15);
    now.forces.clear();Tick(now);buried.Step(now);
    now.ground=ground(50,2);now.forces={{{992,2,992},2,{0,0,0,15},0}};Tick(now);
    Check(!buried.Step(now)->stats.maxHeat,"ground refinement never lifts a newly injected underground impulse");
    std::printf("successive on-grid ground revisions: worst relative drift %.9g\n",worst);
}
windground::Result Steep(double x,double z,windground::Cell& c) noexcept {
    ++probes;
    c={float((std::min)(150.,std::hypot(x-131616.,z-544.)*.75)),0,true};
    return windground::Result::found;
}
windground::Result HighGround(double,double,windground::Cell& c) noexcept {
    ++probes;c={50,0,true};return windground::Result::found;
}
void RestoredCapacity() {
    double worst=0;
    for(float heat:{-.25f,.25f,-8.f,8.f}) {
        auto in=Base();in.inflow={30,0,0,0};in.forces={{{131616,2,544},2,{0,0,0,heat},0}};
        TileSurvey survey;TileSolver solver;
        double initial=0;
        for(int i=0;i<=6;++i) {
            survey.Update(nullptr,nullptr,zero,Steep,true);survey.Prepare(in);
            const auto field=Step(solver,in);
            const bool spill=std::abs(heat)<1;
            Check((field->overflow.size()==1)==spill && !field->stats.noReceiver,"same receiver in ranked and spill terrain");
            const double value=Joules(spill ? *field->overflow.front() : *field->detail[2]);
            if(!i)initial=value;
            const double expected=initial*std::exp(-.041*i*in.dt);
            const auto drift=std::abs(value/expected-1.);
            worst=(std::max)(worst,drift);
            Check(drift<.000002,"a plume entering a newly measured hillside retains the same energy in a reused solver");
        }
    }
    const auto warm=[](float t) {
        auto in=Base();in.inflow={};in.dt=.001f;
        in.forces={{{131616,2,544},2,{.1f,0,0,t},0}};return in;
    };
    auto cold=warm(0);TileSurvey empty;TileSolver neutral;
    Survey(empty,cold,nullptr);const auto normal=Step(neutral,cold);
    const auto bytes=normal->stats.extraStateBytes;
    Check(bytes && normal->stats.extraBlocks==1 && !normal->stats.appliedJ,"a momentum-only spill has no temperature history");
    auto heated=warm(.25f);TileSurvey survey;TileSolver solver;
    Survey(survey,heated,nullptr);const auto first=Step(solver,heated);
    Check(first->stats.extraStateBytes==bytes+256*sizeof(float),"a hot free tile stores just one height per column");
    auto solid=std::make_shared<buildingair::Scene>();solid->stamp=1;
    solid->blocks={{7,1,{131616,200,544},{300,200,300}}};heated.buildings=solid;
    Survey(survey,heated,nullptr);auto shut=Step(solver,heated);
    Check(shut->stats.extraStateBytes==bytes && !Joules(*shut->overflow[0]),
          "a cooled fully obstructed plume does not retain its warm history");
    heated.seconds+=5;Survey(survey,heated,nullptr);auto retired=Step(solver,heated);
    Check(retired->overflow.empty() && !retired->stats.extraStateBytes,"activity expiry drops the active allocation");
    auto parked=warm(.25f);TileSurvey watch;TileSolver traveller;
    auto body=std::make_shared<buildingair::Scene>();body->stamp=7;
    body->blocks={{14,2,{131616,8,544},{16,8,32}}};parked.buildings=body;
    parked.forces[0].impulse.x=0;
    Survey(watch,parked,nullptr);auto before=Step(traveller,parked);
    Check(before->stats.extraStateBytes>bytes+256*sizeof(float),"only the obstructed tile retains the sparse volume fractions");
    const double stored=.5*Joules(*before->overflow[0]);
    parked.seconds+=5;Survey(watch,parked,nullptr);auto asleep=Step(traveller,parked);
    Check(asleep->stats.tileAsleep==1,"park the hot block without any listener");
    const float arrive[]={131616,52,544};
    Survey(watch,parked,arrive,nullptr,zero,HighGround);auto awake=Step(traveller,parked);
    const double expected=stored*std::exp(-.041*(awake->seconds-before->seconds));
    Check(awake->stats.tileRestored==1 && !awake->stats.appliedJ && expected>0 &&
          std::abs(Joules(*awake->detail[0])-expected)<.000002*expected,
          "a new camera recovers both the old volume fraction and elapsed cooling before the next step");
    ++parked.mission;Survey(watch,parked,arrive,nullptr,zero,HighGround);auto fresh=Step(traveller,parked);
    Check(!fresh->stats.tileRestored && !Joules(*fresh->detail[0]),"a later mission cannot inherit parked heat");
    std::printf("thermal history on a 75-percent slope: worst drift %.9g, warm overhead %zu bytes\n",
                worst,first->stats.extraStateBytes-bytes);
}
void TravelGrowth() {
    // Successive actual outer extents of the 516 km Shinjuku flight.
    // Use a controlled, unchanged terrain and stationary mission-space
    // emitter to isolate remapping from combat and the camera motion.
    constexpr float spans[]={122580,188116,253652,259796,325332,390868,456404,521940};
    constexpr float shifts[]={0,-89088,-121856,-121856,-157696,-190464,-223232,-256000};
    TileSurvey survey;TileSolver solver;
    auto in=Base();in.inflow={};in.datum=38;in.streamed=true;
    const auto p=Force{{-82.38f,2,-336.98f},8,{0,0,0,6.4f},3.44f};
    double worst=0,cost=0;
    unsigned prior=0;
    float first=0;
    for(unsigned i=0;i<std::size(spans);++i) {
        const auto side=spans[i];
        in.bounds={-.5f*side,-.5f*side,side,side,0,96,96};
        const float delta[]={shifts[i],0,0},local[]={p.point[0]+shifts[i],2,p.point[2]};
        if(!i)in.forces={p};
        Survey(survey,in,local,nullptr,delta);
        const auto field=Step(solver,in);
        const auto& d=field->stats;
        const auto t=field->At(p.point[0],p.point[1],p.point[2]).flow.heat;
        if(!i)first=t;
        Check(t>0 && t>.65f*first && d.tileActive==9 && d.tileSurveyed>=prior &&
              d.eligible==unsigned(i==0) && !d.noReceiver && !d.uncovered && (d.appliedJ>0)==(i==0),
              "one pulse, one fixed anchor and steadily increasing fine coverage across the full travel sequence");
        prior=d.tileSurveyed;
        if(!i)continue;
        Check(d.grewFromWidth==spans[i-1] && d.grewFromDepth==spans[i-1] && d.carryInJ>0 &&
              d.carryAbsoluteJ>0 && d.carryOutJ>0 && !d.carryLimitedJ,
              "each grow step retains nonzero parent heat before ordinary advection");
        worst=(std::max)(worst,std::abs(d.carryInJ-d.carryOutJ)/d.carryAbsoluteJ);
        cost+=d.costMs;
    }
    Check(worst<.000001,"all seven real-size expansions retain signed heat");
    std::printf("seven growth steps, worst heat drift %.9g, mean total solve %.3f ms, surveyed %u\n",
                worst,cost/7,prior);
}
void SplitAndShift() {
    Input in=Base();
    TileSurvey survey;TileSolver solver;
    const float a[]={-32,5,-32},b[]={312,3,0},c[]={16416,5,8224};
    const auto before=probes;
    Survey(survey,in,a,b,zero,Busy);
    auto none=Step(solver,in);
    Check(probes-before==1 && none->stats.tileSurveyed==0,"a streaming lock miss does not stall a query");
    for(unsigned i=0;i<200;++i)Survey(survey,in,a,b,zero,Contour);
    auto merged=Step(solver,in);
    Check(merged->stats.tileActive==16 && merged->stats.tileSurveyed==4096 && merged->stats.tileRegions==1 &&
          merged->detail[0]->minX==-2048 && merged->detail[0]->minZ==-2048,"negative floor and one shared pressure region");
    Check(merged->detail[0]->values[4].x==1.f,"terrain sample is at the persistent cell centre");
    Check(ViewGrid(*merged)==merged->detail[0],"shared split view uses local volume");
    const float shift[]={-32768,100,65536};
    const float first[]={a[0]+shift[0],a[1]+shift[1],a[2]+shift[2]};
    const float second[]={b[0]+shift[0],b[1]+shift[1],b[2]+shift[2]};
    Survey(survey,in,second,first,shift,Contour);
    auto rebased=Step(solver,in);
    Check(!rebased->stats.tileAsleep && !rebased->stats.tileRestored && rebased->stats.tileSurveyed==4096 &&
          rebased->detail[0]->values[4].x==1.f,"rebasing and swapping eyes preserve the same terrain keys");
    Survey(survey,in,a,c,zero,Contour);
    in.forces={{{-32,0,-32},24,{0,0,0,16},0},{{16416,32,8224},24,{0,0,0,14},0}};
    auto split=Step(solver,in);
    Check(split->stats.tileRegions==2 && split->stats.tileActive==18 && split->stats.tileRetained==9 &&
          ViewGrid(*split)==split->grid,"separate regions use a shared display volume");
    Check(Heat(*split->detail[0])>1. && Heat(*split->detail[1])>1.,"a remote player outside the parent footprint has a live atmosphere");
    Check(split->At(-32,2,-32,false).flow.heat>0.f && split->At(16416,34,8224,false).flow.heat>0.f,
          "CPU air queries select the correct player region");
    const float bad[]={std::numeric_limits<float>::infinity(),0,0};
    Survey(survey,in,bad);
    Check(Step(solver,in)->stats.tileRegions==2,"temporary camera loss does not erase atmospheric state");
    Survey(survey,in,a,b,zero,Contour);
    Check(Step(solver,in)->stats.tileRegions==1,"merging views releases the separate volume");
}
void CompletedWhileBusy() {
    CompletedSteps pending;
    const auto result=[](std::uint64_t mission,std::uint64_t serial,double heat) {
        Snapshot s;s.mission=mission;
        auto g=std::make_shared<Grid>();g->serial=serial;g->nx=g->nz=96;
        g->dx=g->dz=64;g->minX=g->minZ=-3072;
        s.grid=g;s.stats.eligible=1;s.stats.sourceJ=heat;
        if(serial==2){s.stats.grewFromWidth=4096;s.stats.transferCount=2;s.stats.exchangedJ=86.5;}
        return s;
    };
    std::vector<CompletedSteps::Record> seen;
    const auto accept=[&](const auto& r){seen.push_back(r);};
    auto first=pending.Begin(1,1);
    auto a=result(1,1,3);first->Finish(a);
    pending.Observe(a,accept);
    auto second=pending.Begin(1,2),third=pending.Begin(1,3);
    std::weak_ptr<const Grid> released;
    {
        auto b=result(1,2,15);
        second->Finish(b);released=b.grid;
    }
    Check(released.expired(),"a skipped draw never pins its full wind volume for diagnostics");
    auto c=result(1,3,5);third->Finish(c);
    auto fourth=pending.Begin(1,4);
    auto d=result(1,4,7);fourth->Finish(d);
    pending.Observe(c,accept);
    Check(seen.size()==3 && seen[1].serial==2 && seen[2].serial==3 &&
          seen[1].stats.sourceJ+seen[2].stats.sourceJ==20 &&
          seen[1].bounds.width==6144 && seen[1].stats.grewFromWidth==4096 && seen[1].stats.exchangedJ==86.5,
          "two completed jobs retain their real heat and expansion while the consumer receives only the latest field");
    pending.Observe(a,accept);pending.Observe(c,accept);
    Check(seen.size()==3,"an older or repeated publication cannot double-charge the interval");
    pending.Observe(d,accept);
    Check(seen.size()==4 && seen.back().serial==4,"a concurrently completed newer field waits until observed");
    pending.Begin(1,5)->Failed();
    auto f=result(1,6,17);pending.Begin(1,6)->Finish(f);
    pending.Observe(f,accept);
    Check(seen.size()==5 && seen.back().serial==6 && seen.back().stats.sourceJ==17,
          "a failed job remains a real serial gap, not a fabricated solve");
    auto late=pending.Begin(1,7);
    pending.Clear();
    auto next=pending.Begin(2,8);
    auto retired=result(1,7,300);late->Finish(retired);pending.Observe(retired,accept);
    auto now=result(2,8,19);next->Finish(now);pending.Observe(now,accept);
    Check(seen.size()==6 && seen.back().mission==2 && seen.back().stats.sourceJ==19,
          "a late result from a retired mission cannot flow into its successor");
    pending.Begin(2,9)->Finish(result(2,12,100));
    pending.Observe(result(2,11,2),accept);
    Check(seen.size()==7 && seen.back().serial==11 && seen.back().stats.sourceJ==2,
          "an unmatched receipt cannot invent work when switching on debug after a gap");
}
void Cost() {
    Input in=Base();in.bounds={-65536,-65536,131072,131072,0,96,96};
    TileSurvey survey;TileSolver solver;
    const float a[]={1,2,3},b[]={8194,2,8194};
    for(int player=1;player<=2;++player) {
        const auto begin=std::chrono::steady_clock::now();
        for(unsigned i=0;i<200;++i)Survey(survey,in,a,player==1 ? nullptr : b);
        const auto us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count()/200.;
        double total=0,fine=0;
        for(unsigned j=0;j<9;++j) {
            auto snapshot=Step(solver,in);
            if(j>0){total+=snapshot->stats.costMs;fine+=snapshot->stats.tileMs;}
        }
        std::printf("players=%d survey %.3f us, solver %.3f ms (detail %.3f ms)\n",player,us,total/8.,fine/8.);
    }
}
} // namespace

int main() {
    ElevationEnergy();SaturatedTransport();AirLimit();FixedAndOpenings();Crossing();Dormancy();JoinWarmMap();Altitude();RemoteActivity();RemoteBurst();Overflow();SeamEnergy();CrossRegionTransport();WeakCrosswind();RecoverSubcellHeat();RankedPair();ColdSources();KernelSurvey();ReceiverEvidence();GrowDomain();GrowFineTiles();RevisingTerrain();RestoredCapacity();TravelGrowth();SplitAndShift();CompletedWhileBusy();Cost();
    std::printf("wind tiles: %u checks passed\n",checks);
    return 0;
}
