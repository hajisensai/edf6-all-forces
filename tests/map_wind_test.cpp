// End-to-end: persistent pressure and heat domain -> actual per-aperture
// pressure -> local camera mask. No listeners are used to drive the solve.
#include "map_wind.h"
#include "gpufx/gpufx_boundary.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
using namespace crew;
using namespace crew::windflow;

namespace {
int tests=0;
void Check(bool result,const char* why) {
    ++tests;
    if(!result){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
bool Near(float a,float b,float e=.0004f){return std::fabs(a-b)<=e;}
std::shared_ptr<const Snapshot> Advance(Solver& solver,Input& in,int steps=1) {
    std::shared_ptr<const Snapshot> out;
    for(int i=0;i<steps;++i){
        ++in.serial;in.seconds+=in.dt;
        out=solver.Step(in);
        Check(bool(out) && out->grid && out->grid->Valid(),"valid immutable solution");
        Check(out->grid->serial==in.serial,"new publication");
        Check(out->stats.divergenceAfter<=out->stats.divergenceBefore*1.1f+.00001f,"residual divergence is bounded");
        in.forces.clear();
    }
    return out;
}
Input Start() {
    Input i{};i.dt=.175f;i.bounds={-160,-160,320,320,0,40,40};i.mission=1;return i;
}
void Field() {
    Solver solver;
    Input i=Start(),invalid=i;
    invalid.bounds.width=0;invalid.serial=1;
    Check(!solver.Step(invalid),"invalid domain rejected");
    const auto still=Advance(solver,i);
    Check(still->stats.peakSpeed==0 && still->stats.maxHeat==0,"no wind from nothing");
    i.inflow={6,0,0,0};++i.mission;
    const auto outside=Advance(solver,i,4);
    const auto left=outside->At(-140,2,0),right=outside->At(140,2,0);
    Check(left.flow.x>5.7f && right.flow.x>5.7f,"field extends to distant edges");
    Check(outside->At(140,380,0).flow.x>right.flow.x,"altitude-dependent shear");
    Check(still->stats.peakSpeed==0 && still->At(0,0,0).flow.x==0,"previous publication cannot be mutated");
    Check(!outside->At(std::numeric_limits<float>::infinity(),0,0).flow.x,"bad coordinates do not index a cell");
    i.dt=0;Check(solver.Step(i)==outside,"pause freezes publication");
    i.dt=.175f;
    auto terrain=std::make_shared<windground::Map>();
    terrain->nx=terrain->nz=40;terrain->revision=1;terrain->cells.resize(1600);
    for(unsigned z=0;z<40;++z)for(unsigned x=0;x<40;++x)
        terrain->cells[z*40+x]={x>20 ? 12.f : 0.f,x<12 ? .95f : 0.f,true};
    i.ground=terrain;
    const auto ridge=Advance(solver,i,4);
    Check(ridge->stats.known==1600,"real terrain applied across the whole map");
    Check(ridge->At(4,4,36).flow.y>.8f && Near(ridge->At(-52,4,36).flow.y,0,.4f),"air follows the ridge");
    Check(ridge->At(-108,2,4).flow.x<ridge->At(100,14,4).flow.x,"rough surface slows flow");
    i=Start();i.mission=10;
    i.forces.push_back({{126,3,125},20,{0,0,0,15},0});
    const auto hot=Advance(solver,i);
    const auto far=hot->At(126,3,125);
    Check(far.flow.heat>4.f && far.flow.y>0,"heat lifts the air far from the world origin");
    Check(hot->At(0,3,0).flow.heat==0,"unrelated cells not heated");
    Check(hot->stats.divergenceAfter<hot->stats.divergenceBefore,"pressure reduces a plume's divergence");
    const auto cool=Advance(solver,i,6);
    Check(cool->At(126,3,125).flow.heat>0 && cool->At(126,3,125).flow.heat<far.flow.heat,"source stops, temperature persists and decays");
    i.forces.push_back({{0,2,0},30,{0,0,0,0},7});
    const auto shock=Advance(solver,i);
    Check(shock->At(12,2,4).flow.x>0 && shock->At(-12,2,4).flow.x<0,"blast pushes both sides");
    ++i.mission;const auto empty=Advance(solver,i);
    Check(empty->stats.maxHeat==0 && empty->stats.peakSpeed==0,"new mission discards residual heat and flow");
}
void Elevation() {
    // A heat source at 8 km may have a local Y of 2 m or 8002 m.
    // The terrain reference and the atmospheric datum must add up once.
    const auto rise=[](float datum,float terrain) {
        auto in=Start();in.datum=datum;
        auto ground=std::make_shared<windground::Map>();
        ground->nx=ground->nz=40;ground->revision=1;
        ground->cells.assign(1600,windground::Cell{terrain,0.f,true});
        in.ground=ground;
        in.forces.push_back({{4,terrain+2,4},19,{0,0,0,30},0});
        Solver solver;
        const auto field=Advance(solver,in);
        Check(field->grid->datum==datum,"wind grid retains its own altitude datum");
        return field->At(4,terrain+2,4).flow.y;
    };
    const float sea=rise(0,0),summit=rise(8000,0);
    Check(summit>sea*1.1f && sea>0,"same local heating rises faster in the high mountain atmosphere");
    Check(Near(summit,rise(0,8000),.00001f) && Near(summit,rise(7000,1000),.00001f) &&
          Near(sea,rise(8000,-8000),.00001f),"terrain relief and spawn datum agree");
    std::printf("map plume sea %.6f m/s, 8 km %.6f m/s\n",double(sea),double(summit));
}
void Facade() {
    Input in=Start();in.inflow={5.f,0,0,0};
    auto map=std::make_shared<buildingair::Scene>();
    map->stamp=4;map->revision=1;map->geometryRevision=1;
    map->blocks={{10,1,{0,6,0},{4,6,7}}};
    map->openings={{10,1,{-4,2,0},{-1,0,0},2,2,true,false},
                   {10,1,{4,2,0},{1,0,0},2,2,true,false},
                   {10,1,{4,2,5},{1,0,0},2,2,false,false}};
    in.buildings=map;
    Solver solve;
    const auto before=Advance(solve,in,4);
    Check(before->stats.open==2 && before->stats.flowing==2,"paired apertures exchange air");
    Check(before->stats.intake>0.01 && before->stats.outflow>0.01,"ventilated rooms couple both faces to the outer cells");
    Check(std::abs(before->stats.intake-before->stats.outflow)<.001,"isothermal room has equal inward and outward volume");
    Check(before->stats.obstructed>0 && before->stats.buildings==1,"volume acknowledges the structure");
    Check(before->At(-4,2,0).whistle>0 && before->At(4,2,5).whistle==0,"localised whistle excludes closed aperture");
    Check(before->vents.size()==4 && before->stats.maxImbalance<.001f,"balanced mass");
    const float offset[]{-200,8,161},cam[]{-204,10,161};
    Ventilation views{};
    before->Nearby(cam,offset,views);
    Check(views.jets.size()==4 && views.jets[0].center[0]==-204 && views.jets[0].center[2]==161,"origin shift and distance order");
    auto crowded=*before;
    const auto one=crowded.vents.front();
    crowded.vents.assign(193,one);
    for(auto& start:crowded.starts)start=start ? 193u : 0u;
    Ventilation tower{};
    crowded.Nearby(cam,offset,tower);
    Check(tower.jets.size()==193 && tower.jets.back().center[0]==one.jet.center[0]+offset[0],"all local jets retained");
    crowded.Nearby(nullptr,offset,tower);
    Check(tower.jets.empty(),"invalid view clears previous openings");
    gpufx::boundary::Mask mask{};
    for(int j=0;j<3;++j)mask.base[j]=cam[j]-float(j==1 ? 6 : 16);
    for(int y=0;y<16;++y)for(int z=0;z<32;++z) {
        mask.Mark(16,y,z);mask.Mark(19,y,z);
    }
    const unsigned old=mask.count;
    const auto cleared=mask.Open(views);
    Check(cleared && mask.count+cleared==old && !mask.Solid(16,6,16),"only open cross section is unmasked");
    Check(mask.Solid(19,6,16) && mask.Solid(16,6,21),"preserve next wall and neighbouring panel");
    Check(mask.Open(views)==0,"mask updates idempotent");
    const float entry[]={cam[0]-2.f,cam[1],cam[2]},past[]={cam[0]+2.f,cam[1],cam[2]};
    const float farSide[]={cam[0]+4.f,cam[1],cam[2]};
    Check(mask.ClearSegment(entry,past) && mask.ClearSegment(past,entry) && !mask.ClearSegment(entry,farSide) &&
          !mask.ClearSegment(farSide,entry),"GPU ear interpolation respects the open throat and next closed wall");
    gpufx::boundary::Mask corner{};corner.Mark(4,3,3);
    const float a[]={3,3,3},b[]={5,5,5},c[]={5,3,3},d[]={3,5,5};
    Check(!corner.ClearSegment(a,b) && !corner.ClearSegment(b,a) && !corner.ClearSegment(a,c) &&
          corner.ClearSegment(a,d),"corner supercover and one-cell wall prevent a diagonal leak");
    const float wallPoint[]={4,3,3},bad[]={std::numeric_limits<float>::infinity(),0,0};
    Check(!corner.ClearSegment(wallPoint,wallPoint) && corner.ClearSegment(a,a) && !corner.ClearSegment(a,bad),
          "same-cell and invalid residual queries terminate safely");
    const float move[]={32768,-128,-16384};
    float sample[3]{},through[3]{},beyond[3]{};
    mask.MoveOrigin(move);
    for(int k=0;k<3;++k){sample[k]=entry[k]+move[k];through[k]=past[k]+move[k];beyond[k]=farSide[k]+move[k];}
    Check(mask.ClearSegment(sample,through) && !mask.ClearSegment(sample,beyond),
          "moving an ear, an open window and a solid wall together preserves visibility");
    auto shut=std::make_shared<buildingair::Scene>(*map);
    for(auto& w:shut->openings)w.open=false;
    ++shut->revision;in.buildings=shut;
    const auto closed=Advance(solve,in);
    Check(closed->structureRevision==2 && closed->stats.intake==0. && closed->stats.outflow==0.,
          "closure publishes a new scene while retaining unchanged flow geometry");
    Check(closed->stats.open==0 && closed->vents.empty() && !closed->At(4,2,0).whistle,"closing seals immediately on publication");
    auto rubble=std::make_shared<buildingair::Scene>();rubble->stamp=4;rubble->revision=3;in.buildings=rubble;
    Check(Advance(solve,in)->stats.obstructed==0,"destroyed structure clears its obstruction");
}
void HeatExchange() {
    // Identical outdoor heating in both scenes. Only ventilation can
    // change the published outdoor solution after the first step.
    auto room=std::make_shared<buildingair::Scene>();
    room->stamp=900;room->revision=3;
    room->blocks={{25,0,{0,4,0},{4,4,4}}};
    room->openings={{25,1,{-4,2,0},{-1,0,0},2,3,true,false},
                    {25,2,{4,2,0},{1,0,0},2,3,true,false}};
    auto sealed=std::make_shared<buildingair::Scene>(*room);
    for(auto& p:sealed->openings)p.open=false;
    Solver open,closed;
    Input a=Start();a.buildings=room;a.inflow.x=7;
    a.forces.push_back({{0,2,0},3.5f,{0,0,0,20},0});
    Input b=a;b.buildings=sealed;
    const auto first=Advance(open,a),control=Advance(closed,b);
    Check(first->grid->values.size()==control->grid->values.size() &&
          std::memcmp(first->grid->values.data(),control->grid->values.data(),first->grid->values.size()*sizeof(Value))==0,
          "room pressure never modifies an already projected publication");
    const float initial=first->At(4,2,0,false).flow.heat;
    const auto opened=Advance(open,a,3),shut=Advance(closed,b,3);
    const float exhaust=opened->At(4,2,0,false).flow.heat,unventilated=shut->At(4,2,0,false).flow.heat;
    Check(exhaust>unventilated+.0001f,"warm exhaust changes the exterior grid with point jets disabled");
    Check(first->At(4,2,0,false).flow.heat==initial,"published outdoor temperatures are immutable");
}
void IndexedCity() {
    // More than a thousand actual aperture jets occupy four cells of the
    // 131 km map. An exact index must return the same contributions and
    // tie order as walking that coarse grid, also at negative coordinates.
    Input in=Start();in.bounds={-65536,-65536,131072,131072,0,96,96};in.inflow={8,0,2,0};
    auto city=std::make_shared<buildingair::Scene>();city->stamp=371;
    for(unsigned i=0;i<576;++i) {
        const float x=float(int(i%24)-12)*27.5f,z=float(int(i/24)-12)*25.5f;
        city->blocks.push_back({i+1,0,{x,3,z},{4,3,5}});
        city->openings.push_back({i+1,0,{x-4,2,z},{-1,0,0},2,2,true,false});
        city->openings.push_back({i+1,1,{x+4,2,z},{1,0,0},2,2,true,false});
    }
    in.buildings=city;Solver solver;
    const auto indexed=Advance(solver,in);
    Check(indexed->ventCells && indexed->vents.size()==2304,"street-level vent index built");
    auto flat=*indexed;flat.ventCells.reset();
    const float moved[]={-16384,10,32768};
    Ventilation a{},b{};
    for(int i=0;i<192;++i) {
        const float x=float((i*83)%660)-330.f,z=float((i*67)%632)-316.f;
        const auto j=indexed->At(x,2,z),k=flat.At(x,2,z);
        Check(std::memcmp(&j.flow,&k.flow,sizeof(Value))==0 && j.whistle==k.whistle,"exact near-field flow and whistle");
        const float view[]={x+moved[0],2+moved[1],z+moved[2]};
        indexed->Nearby(view,moved,a);flat.Nearby(view,moved,b);
        Check(a.jets.size()==b.jets.size() && (a.jets.empty() || !std::memcmp(a.jets.data(),b.jets.data(),a.jets.size()*sizeof(Jet))),
              "identical camera jet order after rebase");
    }
    const auto measure=[](const Snapshot& field) {
        using Clock=std::chrono::steady_clock;
        const auto begin=Clock::now();
        float total=0;
        for(int i=0;i<4096;++i)total+=field.At(float((i*83)%660)-330.f,2,float((i*67)%632)-316.f).whistle;
        return std::make_pair(std::chrono::duration<double,std::micro>(Clock::now()-begin).count(),total);
    };
    const auto slow=measure(flat),fast=measure(*indexed);
    Check(slow.second>0 && slow.second==fast.second,"nonzero checksum for both sampling paths");
    std::printf("4096 queries / 2304 jets: coarse %.2f us, indexed %.2f us\n",slow.first,fast.first);
}
void PressureRows() {
    Solver solver;Input in=Start();in.inflow={4,0,2,0};
    in.forces.push_back({{76,2,76},15,{0,0,0,19},0});
    auto clear=Advance(solver,in);
    Check(clear->stats.varyingRows==0 && clear->stats.coefficientBytes<1024,
          "a free column shares the same ten pressure factors across the domain");
    const auto bytes=clear->stats.coefficientBytes;
    auto house=std::make_shared<buildingair::Scene>();
    house->stamp=1;house->revision=1;house->blocks={{8,0,{4,8,4},{4,8,4}}};
    in.buildings=house;
    auto built=Advance(solver,in);
    Check(built->stats.varyingRows==3 && built->stats.obstructed>0 &&
          built->stats.coefficientBytes>bytes && built->At(4,2,4).flow.x==0.f,
          "an intact wall changes only its row and both neighbours");
    auto removed=std::make_shared<buildingair::Scene>();removed->stamp=1;removed->revision=2;
    in.buildings=removed;auto gone=Advance(solver,in);
    Check(gone->stats.varyingRows==0 && gone->stats.coefficientBytes==bytes &&
          gone->At(4,2,4).flow.x>0.f && built->At(4,2,4).flow.x==0.f,
          "a collapsed wall releases the extra coefficients and reopens its cells");
    Check(gone->At(76,2,76).flow.heat>0 && gone->stats.maxHeat<clear->stats.maxHeat,
          "a change of coefficient storage never clears the continuing atmosphere");
    in.buildings=house;auto rebuilt=Advance(solver,in);
    Check(rebuilt->stats.varyingRows==3 && rebuilt->At(4,2,4).flow.x==0.f,
          "rebuilding restores all the affected levels");
    auto edge=std::make_shared<buildingair::Scene>(*house);edge->revision=3;
    edge->blocks[0].center[0]=edge->blocks[0].center[2]=-156.f;
    in.buildings=edge;auto corner=Advance(solver,in);
    Check(corner->stats.varyingRows==2 && corner->At(-156,2,-156).flow.x==0,
          "an edge wall has one adjacent physical row and an open halo");
    in.bounds={-65536,-65536,131072,131072,0,96,96};
    auto tiny=std::make_shared<buildingair::Scene>();
    tiny->stamp=2;tiny->blocks={{8,0,{500,2,500},{.5f,2,.5f}}};
    in.buildings=tiny;auto fraction=Advance(solver,in);
    Check(fraction->stats.obstructed==0 && fraction->stats.varyingRows==3,
          "sub-threshold but nonzero fractional coverage retains exact factors");
}
void PressureTails() {
    // Symmetry places a scalar remainder across from a vector lane.
    // Lateral pressure at both open halos and all vertical levels must
    // agree even when the row is shorter than the native vector width.
    for(unsigned nx:{2u,3u,4u,5u,6u,7u,31u,64u,95u,96u}) {
        Input in=Start();in.bounds={0,0,8.f*nx,72,0,nx,9};in.inflow={0,.8f,0,0};
        auto house=std::make_shared<buildingair::Scene>();
        house->stamp=1;house->blocks={{5,0,{4.f*nx,8,36},{2,8,3}}};
        for(unsigned variant=0;variant<2;++variant) {
            // Begin from identical constant air, before a second advection
            // interpolates the mirrored positions in opposite float order.
            Solver solver;
            if(variant)in.buildings=house;
            const auto field=Advance(solver,in);
            const auto* data=field->grid->values.data()+nx*9;
            bool mirror=true;
            for(unsigned r=0;r<9*kLevels;++r)for(unsigned x=0;x<nx/2;++x) {
                const auto& a=data[r*nx+x];const auto& b=data[r*nx+nx-1-x];
                mirror&=a.x==-b.x && a.y==b.y && a.z==b.z;
            }
            Check(mirror && field->stats.divergenceBefore>0 && field->stats.varyingRows==3*variant,
                  "four-column projection preserves the opposite scalar tail in open and obstructed air");
        }
    }
}
// Independent direct quadrature on the physical segment. Each interval
// between cell-kernel corners is at most quadratic, so two Gaussian
// samples integrate it exactly. No primitive from the shader is used.
double SegmentIntegral(double x,double z,double nx,double nz,double half) {
    const double tx=nz,tz=-nx;
    const bool alongX=std::abs(tx)>std::abs(tz);
    const double major=std::abs(alongX ? tx : tz);
    const double ratio=std::abs(alongX ? tz : tx)/major;
    std::array<double,12> cuts{-half,half};
    unsigned n=2;
    const auto split=[&](double d,double t) {
        if(!t)return;
        for(double k:{-1.,-.5,0.,.5,1.}) {
            const double a=(d-k)/t;
            if(a>-half && a<half)cuts[n++]=a;
        }
    };
    split(x,tx);split(z,tz);
    std::sort(cuts.begin(),cuts.begin()+n);
    const auto value=[&](double s) {
        const double a=std::abs(x-tx*s),b=std::abs(z-tz*s);
        const double u=alongX ? a:b,v=alongX ? b:a;
        const double box=u<.5 ? 1.:0.;
        return ((1.-ratio)*box+ratio*(std::max)(0.,1.-u))*(std::max)(0.,1.-v);
    };
    double sum=0;
    for(unsigned i=1;i<n;++i) {
        const double center=.5*(cuts[i-1]+cuts[i]),radius=.5*(cuts[i]-cuts[i-1]);
        const double offset=radius/std::sqrt(3.);
        sum+=radius*(value(center-offset)+value(center+offset));
    }
    return sum;
}
void ObliqueWindows() {
    using gpufx::boundary::WindowWidth;
    const float origins[][2]={{0,0},{.375f,.375f},{.25f,.75f},{.5f,.125f},{.5f,.5f}};
    double maxError=0,loss=0,oldMin=1,oldMax=1;
    unsigned tested=0;
    for(double angle:{0.,.00001,1.,5.,15.,30.,44.9,45.,45.1,53.,60.,80.,89.99,90.,100.,130.,175.,220.,275.,355.}) {
        const double yaw=angle*3.141592653589793/180.;
        const float nx=angle==90. ? 0.f:float(std::cos(yaw)),nz=float(std::sin(yaw));
        for(float width:{.26f,.41f,1.f,2.f,4.f,8.f,12.f,32.f})for(const auto& center:origins) {
            double sum=0,old=0;
            const int extent=int(std::ceil(width*.5f))+2;
            for(int i=-extent;i<=extent;++i)for(int j=-extent;j<=extent;++j) {
                const float x=float(i)-center[0],z=float(j)-center[1];
                const float w=WindowWidth(x,z,nx,nz,.5f*width);
                const auto ref=SegmentIntegral(x,z,nx,nz,.5*width);
                maxError=(std::max)(maxError,std::abs(w-ref));
                if(!(std::isfinite(w) && w>=0 && w<=1 && w==WindowWidth(x,z,-nx,-nz,.5f*width)))
                    Check(false,"changing the orientation of a face preserves each bounded cell weight");
                const float side=std::clamp((std::min)(width,.5f*width+.5f-std::abs(x*nz-z*nx)),0.f,1.f);
                const auto previous=side*std::clamp(1.f-std::abs(x*nx+z*nz),0.f,1.f);
                if((nx==0 || nz==0) && w!=previous)Check(false,"axial legacy weight agrees bit for bit");
                sum+=w;old+=previous;
            }
            ++tested;
            loss=(std::max)(loss,std::abs(sum/width-1.));
            Check(std::abs(sum/width-1.)<.00001,"all unmasked cells integrate to the full unobstructed width");
            if(angle==45. && width==.41f) {
                oldMin=(std::min)(oldMin,old/width);oldMax=(std::max)(oldMax,old/width);
            }
        }
    }
    Check(maxError<.00001 && oldMin<.60 && oldMax>1.35,"independent segment quadrature and old diagonal failure");
    WindowProbe probe;
    auto walls=std::make_shared<gpufx::boundary::Mask>();
    walls->base[0]=-16;walls->base[1]=-7;walls->base[2]=-16;probe.walls=walls;
    probe.target.normal[0]=1.f;probe.target.halfHeight=.125f;probe.target.halfWidth=.5f;
    probe.target.speed=4;probe.target.reach=6;
    auto second=probe.target;second.center[1]=.25f;second.speed=-2;
    probe.local.jets={probe.target,second};
    auto response=gpufx::boundary::Response(probe);
    Check(response.auditable && response.contributing==2 && response.gain==.5f && response.target==1.f,
          "the two projected half-windows predict one signed probe response");
    probe.local.jets[1].normal[0]=0;probe.local.jets[1].normal[2]=1;
    Check(!gpufx::boundary::Response(probe).auditable,"a crossing stream cannot be certified from one scalar");
    probe.local.jets.resize(1);walls->Mark(17,7,16);
    Check(!gpufx::boundary::Response(probe).auditable,"a blocked positive face needs a different reference");
    WindowProbe local;local.player=true;
    auto mask=std::make_shared<gpufx::boundary::Mask>();local.walls=mask;
    mask->base[0]=200;mask->base[1]=10;mask->base[2]=-320;
    auto far=probe.target;far.center[0]=1000;
    local.local.jets.assign(4096,far);
    auto here=probe.target;
    here.center[0]=225;here.center[1]=13;here.center[2]=-316;
    local.local.jets.push_back(here);
    auto choice=gpufx::boundary::PlayerWindow(*mask,local.local);
    Check(choice.jet==&local.local.jets.back() && choice.cell[0]==25 && choice.cell[1]==3 && choice.cell[2]==4,
          "the actual primary eye can observe an off-centre cell past 4096 distant openings");
    auto sequence=local.local;
    auto weak=here;weak.speed=.25f;weak.center[0]-=3;
    sequence.jets.push_back(weak);
    std::size_t cursor=0;
    for(unsigned i=0;i<6;++i)
        Check(gpufx::boundary::PlayerWindow(*mask,sequence,&cursor).jet==&sequence.jets[4096+i%2],
              "rotate observable jets despite unequal strength and distant candidates");
    sequence.jets.clear();
    Check(!gpufx::boundary::PlayerWindow(*mask,sequence,&cursor).jet,"empty survey between views");
    sequence.jets.push_back(here);
    Check(gpufx::boundary::PlayerWindow(*mask,sequence,&cursor).jet==&sequence.jets.front(),"cursor after removal");
    local.target=*choice.jet;std::copy_n(choice.cell,3,local.cell);
    response=gpufx::boundary::Response(local);
    Check(response.auditable && response.contributing==1 && response.gain==.25f && response.target==4.f,
          "the control uses the selected primary cell and ordinary real window list");
    mask->Mark(26,3,4);
    Check(!gpufx::boundary::PlayerWindow(*mask,local.local).jet && !gpufx::boundary::Response(local).auditable,
          "a workgroup overlap without an open face cannot pass as a live player hit");
    mask->Mark(25,3,4);
    Check(!gpufx::boundary::PlayerWindow(*mask,local.local).jet,"a blocked aperture is not a primary observation");
    local.cell[0]=32;
    Check(!gpufx::boundary::Response(local).auditable,"the reference rejects out-of-grid probe addresses");
    std::printf("aperture poses %u, worst cell %.9g, relative integral %.9g; old diagonal %.5g..%.5g\n",
                tested,maxError,loss,oldMin,oldMax);
}
// Independent interval clipping of the exact finite segment against
// each cell slab. A point contact does not constitute an open area.
bool IntersectsCell(const Jet& j,double x,double y,double z) {
    if(std::abs(y-j.center[1])>=.5+j.halfHeight)return false;
    double low=-j.halfWidth,high=j.halfWidth;
    const auto clip=[&](double p,double direction) {
        if(direction==0)return std::abs(p)<=.5;
        double a=(p-.5)/direction,b=(p+.5)/direction;
        if(a>b)std::swap(a,b);
        low=(std::max)(low,a);high=(std::min)(high,b);
        return low<high;
    };
    return clip(x-j.center[0],j.normal[2]) && clip(z-j.center[2],-j.normal[0]);
}
void VoxelOpening() {
    gpufx::boundary::Mask closed{};
    closed.base[0]=-16;closed.base[1]=-7;closed.base[2]=-16;
    for(int z=10;z<=22;++z)for(int x=10;x<=22;++x)for(int y=5;y<=9;++y)closed.Mark(x,y,z);
    int extra=0,missed=0,matched=0,poses=0;
    Ventilation vents;vents.jets.resize(1);
    auto& jet=vents.jets.front();
    jet.speed=3;jet.reach=4;
    for(double angle:{0.,5.,15.,30.,39.5,45.,60.,75.,85.,90.}) {
        const double theta=angle*.0174532925199433;
        jet.normal[0]=angle==90 ? 0.f : float(std::cos(theta));
        jet.normal[2]=angle==0 ? 0.f : float(std::sin(theta));
        for(float w:{.205f,.5f,.9f,1.55f,2.75f})for(float x:{-.41f,-.2f,-.03f,.19f,.4f,.5f})
            for(float z:{-.37f,-.175f,.01f,.215f,.42f,.5f}) {
                jet.halfWidth=w;jet.halfHeight=.5f;jet.center[0]=x;jet.center[2]=z;
                jet.center[1]=x==.5f ? .005f : 0.f;
                auto mask=closed;
                const auto cleared=mask.Open(vents);
                if(mask.count+cleared!=closed.count || mask.Open(vents))Check(false,"opening twice must be idempotent");
                ++poses;
                for(int iz=10;iz<=22;++iz)for(int ix=10;ix<=22;++ix)for(int iy=5;iy<=9;++iy) {
                    const bool hit=IntersectsCell(jet,ix-16.,iy-7.,iz-16.);
                    const bool opened=!mask.Solid(ix,iy,iz);
                    if(hit && opened)++matched;
                    else if(hit)++missed;
                    else if(opened)++extra;
                }
            }
    }
    std::printf("voxel poses %d, exact intersections %d, extra %d, missed %d\n",poses,matched,extra,missed);
    Check(matched>4000 && !missed && !extra,"oblique aperture opens only its finite intersected cells");
    // A rotated parking structure from NW_JYOUSUICITY. Mark the entire
    // layer solid so the check does not assume a camera actually hit a
    // particular wall. The frame corners are outside the finite segment.
    gpufx::boundary::Mask layer;
    layer.base[0]=-32;layer.base[2]=-70;
    for(int z=0;z<32;++z)for(int x=0;x<32;++x)layer.Mark(x,10,z);
    jet.center[0]=-16.614071f;jet.center[1]=9.851562f;jet.center[2]=-53.290779f;
    jet.normal[0]=-.771625f;jet.normal[2]=-.636078f;
    jet.halfWidth=2.75f;jet.halfHeight=.8515625f;
    const auto original=layer;
    Check(layer.Open(vents)==8 && layer.Solid(15,10,16) && layer.Solid(17,10,14) && !layer.Solid(16,10,17),
          "the measured angled portal keeps both frame corners solid");
    jet.normal[0]*=-1;jet.normal[2]*=-1;
    auto shifted=original;
    const float move[]={32768,128,-65536};
    shifted.MoveOrigin(move);vents.MoveOrigin(move);
    Check(shifted.Open(vents)==8 && !std::memcmp(shifted.bits,layer.bits,sizeof(layer.bits)),
          "reversing the normal and moving the local origin keep the same opening cells");
}
void OverlappingJets() {
    Snapshot field;
    auto grid=std::make_shared<Grid>();
    grid->serial=1;grid->nx=grid->nz=16;grid->minX=grid->minZ=-16;grid->dx=grid->dz=2;
    grid->values.resize(256*(kLevels+1));field.grid=grid;
    std::fill(grid->values.begin()+256,grid->values.end(),Value{-2,.5f,7,3});
    const auto assign=[&](std::vector<Released> jets) {
        field.vents=std::move(jets);
        field.starts.assign(257,unsigned(field.vents.size()));field.starts.front()=0;
    };
    Released first{};auto& a=first.jet;
    a.center[1]=2;a.normal[0]=1;a.halfHeight=a.halfWidth=1;a.reach=6;a.speed=5;a.heat=12;
    assign({first});
    const auto single=field.At(3,2,0);
    Check(Near(single.flow.x,1.5f) && Near(single.flow.z,7) && Near(single.flow.heat,7.5f),
          "one half-strength plume retains the original ambient component");
    assign(std::vector<Released>(4097,first));
    const auto repeated=field.At(3,2,0);
    Check(!std::memcmp(&single.flow,&repeated.flow,sizeof(Value)) && single.whistle==repeated.whistle,
          "duplicating identical weak samples neither lengthens the jet nor adds heat");
    auto second=first;second.jet.speed=-5;second.jet.heat=-2;
    assign({first,second});
    const auto still=field.At(0,2,0);
    Check(!still.flow.x && still.flow.z==7 && still.flow.heat==5 && still.whistle>0,
          "opposing jets cancel their momentum and share their temperature without losing sound");
    second.jet.normal[0]=0;second.jet.normal[2]=1;
    assign({first,second});
    auto crossing=field.At(0,2,0).flow;
    Check(Near(crossing.x,5) && Near(crossing.z,-5) && crossing.y==.5f && crossing.heat==5,
          "orthogonal apertures impose independent signed velocities");
    assign({second,first});auto reversed=field.At(0,2,0).flow;
    Check(!std::memcmp(&crossing,&reversed,sizeof(Value)),"crossing jets do not pick the first opening as a winner");
    first.jet.center[2]=-1;second.jet.center[2]=1;second.jet.normal[0]=1;second.jet.normal[2]=0;
    assign({first,second});
    const auto left=field.At(0,2,-.00001f),right=field.At(0,2,.00001f);
    std::printf("two opposing plumes at +/- 0.01 mm: velocity gap %.8f, heat gap %.8f\n",
                double(left.flow.x-right.flow.x),double(left.flow.heat-right.flow.heat));
    Check(std::abs(left.flow.x-right.flow.x)<.001f && std::abs(left.flow.heat-right.flow.heat)<.001f,
          "the dominance crossover is continuous across competing windows");
    first.jet.center[2]=second.jet.center[2]=0;
    first.jet.normal[0]=second.jet.normal[0]=std::sqrt(1.f-.0001f);
    first.jet.normal[2]=.01f;second.jet.normal[2]=-.01f;
    first.jet.speed=36;second.jet.speed=-36;
    std::vector<Released> tower;
    for(unsigned i=0;i<4096;++i)tower.push_back(i%2 ? first : second);
    assign(std::move(tower));
    const auto bounded=field.At(0,2,0).flow;
    Check(std::abs(bounded.x)<.001 && bounded.z>7 && bounded.z<8 && Near(bounded.heat,5),
          "near-parallel opposed directions cannot amplify the weak transverse velocity");
}
void MaskedResponse() {
    using namespace gpufx::boundary;
    WindowProbe probe;
    probe.target.halfHeight=.5f;probe.target.halfWidth=2;probe.target.reach=5;
    auto wall=std::make_shared<Mask>();
    wall->base[0]=-16;wall->base[1]=-7;wall->base[2]=-16;probe.walls=wall;
    unsigned samples=0;
    double worst=0,blind=0;
    for(int side:{0,2})for(double angle:{.004, .18, .55, .88, 1.3, 1.570796283083512})
        for(float direction:{1.f,-1.f})for(float target:{-3.f,1.5f}) {
            wall->count=0;std::memset(wall->bits,0,sizeof(wall->bits));
            wall->Mark(16+(side==0),7,16+(side==2));
            const float x=direction*float(std::cos(angle)),z=direction*float(std::sin(angle));
            probe.target.normal[0]=x;probe.target.normal[2]=z;probe.target.speed=target;
            probe.local.jets={probe.target};
            const auto audit=Response(probe,true);
            Check(audit.auditable && audit.closedAxes==(side==0 ? 1u:2u) && audit.contributing==1 &&
                  !Response(probe).auditable,"only the reset secondary grid may use a blocked component");
            probe.player=true;
            Check(!Response(probe,true).auditable,"never infer primary advection history through a blocked face");
            probe.player=false;
            // Independent scalar reference for CsAdvect and CsProject:
            // open-face masking happens after injection. Pressure cannot
            // change the blocked component from zero before subtraction.
            const double ux=3.25,uz=-1.75;
            const double scale=WindowWidth(0,0,x,z,2)*(target-x*ux-z*uz);
            const double cx=side==0 ? 0 : ux,cz=side==2 ? 0 : uz;
            const double liveX=side==0 ? 0 : ux+x*scale,liveZ=side==2 ? 0 : uz+z*scale;
            const double rx=(side==0 ? 0 : cx-.4)-ux,rz=(side==2 ? 0 : cz+.7)-uz;
            const double measured=x*(liveX-cx)+z*(liveZ-cz);
            const double partial=x*cx+z*cz;
            const double full=partial-(side==0 ? x*rx : z*rz);
            const double expected=audit.gain*(audit.target-full);
            worst=(std::max)(worst,std::abs(measured-expected));
            blind=(std::max)(blind,std::abs(measured-audit.gain*(audit.target-partial)));
            ++samples;
        }
    wall->Mark(17,7,16);wall->Mark(16,7,17);
    Check(!Response(probe,true).auditable && worst<.000001 && blind>.5,
          "a fully hidden normal cannot pass the secondary gate");
    std::printf("partial-face samples %u, worst %.9g, missing blocked component %.7f m/s\n",samples,worst,blind);
}
void Wide() {
    Solver solver;Input in=Start();
    in.bounds={-65536,-65536,131072,131072,0,96,96};in.inflow={1,0,4,0};
    const auto full=Advance(solver,in);
    Check(full->stats.cells==92160,"full 131 km window covered");
    for(const float edge:{-65535.f,0.f,65535.f})Check(full->At(edge,10,edge).flow.z>3.f,"boundary cell coverage");
    in.inflow.y=.4f;
    const auto last=Advance(solver,in,4);
    Check(last->stats.divergenceBefore>1e-6f && last->stats.divergenceAfter<last->stats.divergenceBefore*.3f,
          "pressure projects vertical flow even with very wide surface cells");
    Check(std::isfinite(last->stats.peakSpeed) && last->stats.peakSpeed<15.f,"large-domain projection stays bounded");
    std::printf("wide divergence %.8g -> %.8g\n",last->stats.divergenceBefore,last->stats.divergenceAfter);
    std::printf("full grid %u cells, last solve %.3f ms, peak speed %.2f m/s, coefficient storage %zu bytes\n",
                last->stats.cells,last->stats.costMs,double(last->stats.peakSpeed),last->stats.coefficientBytes);
}
} // namespace

int main() {
    Field();Elevation();Facade();HeatExchange();IndexedCity();PressureRows();PressureTails();ObliqueWindows();VoxelOpening();OverlappingJets();MaskedResponse();Wide();
    std::printf("map wind: %d checks passed\n",tests);
    return 0;
}
