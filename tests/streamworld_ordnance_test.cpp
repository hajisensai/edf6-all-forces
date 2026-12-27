// Drive the production focus collector with synthetic live lists. The
// real scheduler, trajectory predictor, shifted windows and core layouts
// are used. No calls into the game and no dummy physics conversion.
#include "streamworld_fringe.h"
#include <array>
#include <chrono>
#include <cstdio>

namespace edf {
void PrefetchReadable(const void* const*,std::size_t,int) noexcept {}
}
namespace crew {
namespace {
namespace sw=streamworld;
using ULONGLONG=std::uint64_t;
constexpr unsigned kBulletSystem=32;
constexpr std::size_t kSystemSentinel=8,kNodeCore=0x10,kBulletCore=0x140,kCorePos=0xB80,kCoreVel=0xB90,kCoreAcc=0xBA0;
constexpr std::size_t kCoreFlags=0xAF4,kCoreBurst=0x788,kCoreBlast=0xA20;
constexpr std::size_t kCoreDamage=0x780,kCoreDemolition=0x790,kObjectFlags=0x18;
constexpr std::uint32_t kObjectDeleted=0x10;
constexpr int kMostWalked=4096,kMostShells=24;
constexpr double kShellRadius=48.0,kShellTime=30.0,kFarRadius=20.0,kFarDamage=100000.0;
struct Terrain final : sw::Terrain {
    double At(double,double) const noexcept override{return 0;}
};
auto edits=std::make_shared<sw::Edits>();
alignas(16) unsigned char image[0x17A1C10+8]{};
alignas(16) unsigned char sysBlock[32]{},head[32]{},entryBlock[64]{},control[32]{};
const void* unreadable=nullptr;
template<class T> T At(const unsigned char* at,std::size_t off) noexcept {
    T value;std::memcpy(&value,at+off,sizeof(value));return value;
}
template<class T> void Put(unsigned char* at,std::size_t off,T value) noexcept {
    std::memcpy(at+off,&value,sizeof(value));
}
bool Readable(const void* p,std::size_t){return p && p!=unreadable;}
bool Bursts(const unsigned char* core) {return At<float>(core,kCoreBurst)>0;}
struct RoundFixture {
    alignas(16) unsigned char node[32]{},body[0x1600]{};
    void Place(float x,float y,float z,float vx,float vy,float vz) noexcept {
        auto* p=body+kBulletCore;
        Put(p,kCorePos,x);Put(p,kCorePos+4,y);Put(p,kCorePos+8,z);
        Put(p,kCoreVel,vx);Put(p,kCoreVel+4,vy);Put(p,kCoreVel+8,vz);
        Put(p,kCoreBurst,24.f);Put(p,kCoreDamage,5800.f);Put(p,kCoreDemolition,std::uint16_t(4));
    }
    void Lock(float x,float z) noexcept {
        Put(body,0,image+0x17A1C10);
        Put(body,0xB10,entryBlock);Put(body,0xB18,control);
        Put(entryBlock,0x10,x);Put(entryBlock,0x18,z);
        entryBlock[0x29]=1;Put(control,8,std::int32_t(1));
    }
};
std::vector<RoundFixture> fixtures;
sw::Origin origin{},shiftTo{};
bool shiftDue=false;
double windowHalf=65636,frameTime=1./60;
struct Room {sw::Origin Where() const noexcept {return origin;}} room;
struct Probe {int stage=0,result=0;double p[3]{},v[3]{},a[3]{};} farProbe;
int lastRounds=0;
unsigned mapLoads=0;
sw::Window CurrentWindow() noexcept {return {origin,windowHalf,100};}
std::shared_ptr<const sw::fringe::Landscape> landscape;
bool PlacedAt(double x,double z) noexcept {return landscape && landscape->Native(x,z);}
void NativeTerrain(bool inlet=false) {
    sw::fringe::Profile p;
    p.x0=p.z0=-1890.;p.x1=p.z1=1890.;
    p.cols=p.rows=190;p.core.resize(p.cols*p.rows);
    if(inlet) {
        p.mask.assign(p.core.size(),1);
        for(unsigned i=95;i<p.cols;++i)p.mask[96*p.cols+i]=0;
    }
    landscape=std::make_shared<sw::fringe::Landscape>(std::move(p));
}
double ShellTick() noexcept {return frameTime;}
struct Stats {bool debug=true;} cfg;
Stats Cfg() noexcept {return cfg;}
void Log(const char*,...) {}
ULONGLONG clockMs=100;
ULONGLONG GameMs() noexcept {return clockMs;}
double NowMs() noexcept {return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();}
int taken=0,failures=0,checks=0;
std::vector<sw::Focus> props;
void StreamWorldPropsImpact(double x,double z,double radius) noexcept {
    props.push_back({x,z,radius,sw::kShell});
}
void Check(bool ok,const char* name) {
    ++checks;
    if(!ok && ++failures<20)std::fprintf(stderr,"FAIL %s\n",name);
}
void TakeShell(unsigned char* bullet,const sw::Impact& im,float radius,float damage,std::uint16_t flags) {
    ++taken;
    Check(im.hit && !PlacedAt(im.x,im.z) && !sw::LandsInside(CurrentWindow(),im.x,im.z),"only a real far impact is taken");
    if(!bullet)return;
    Check(radius==24.f && damage==5800.f && flags==4,"stock damage payload forwarded exactly");
    Put(bullet,kObjectFlags,kObjectDeleted);
}
#include "streamworld_ordnance.inc"

void Reset(std::size_t count) {
    ++mapLoads;
    origin={};shiftDue=false;shiftTo={};unreadable=nullptr;taken=0;landscape.reset();
    frameTime=1./60;windowHalf=65636;
    fixtures.assign(count,{});
    Put(image,kBulletSystem,sysBlock);Put(sysBlock,kSystemSentinel,head);
    auto* previous=head;
    for(auto& f:fixtures) {
        Put(previous,0,f.node);Put(f.node,kNodeCore,f.body+kBulletCore);
        f.Place(100,50,350,550,-10,0);
        previous=f.node;
    }
    Put(previous,0,head);
}
std::vector<sw::Focus> Collect() {
    std::vector<sw::Focus> list;
    clockMs+=16;props.clear();AddShells(list);
    return list;
}
bool Includes(const std::vector<sw::Focus>& list,double x,double z) {
    const auto key=sw::BlockOf(x,z);
    for(const auto& f:list) {
        if(f.priority!=sw::kShell)continue;
        if(sw::detail::NearestDistance(f,key)<=f.radius)return true;
    }
    return false;
}
void Salvo() {
    Reset(75);
    windowHalf=2148;
    for(auto& f:fixtures)f.Place(2140,4,300,1000,-10,0);
    const auto list=Collect();
    Check(lastRounds==75 && taken==75 && volley::totals.urgent==75,"whole salvo checked before crossing");
    Check(list.size()<5,"duplicate boundary tiles combined");
    Collect();Check(taken==75,"expired or deleted rounds never retaken");
    Reset(2);windowHalf=2148;
    fixtures[0].Place(2140,4,300,1000,-10,0);
    shiftDue=true;shiftTo.x=1024;Collect();
    Check(taken==0,"next origin retains native in-window impact");
    Reset(1);windowHalf=2148;
    fixtures[0].Place(1700,4,300,1000,-10,0);Collect();
    Check(taken==0,"late out-of-window impact remains a live round");
    Reset(1);windowHalf=2148;
    fixtures[0].Place(2051,.01f,300,1,-10,0);Collect();
    Check(taken==1,"landed outside physical tile cover this step");
}
void Sweep() {
    Reset(37);
    for(unsigned i=0;i<fixtures.size();++i)fixtures[i].Place(100,50,400+1024.f*i,550,-10,0);
    const auto start=Collect(),second=Collect();
    for(unsigned i=0;i<fixtures.size();++i) {
        const double z=400.+1024.*i;
        Check(Includes(start,100,z),"immediate path not delayed by projection budget");
        Check(Includes(start,2850,z)||Includes(second,2850,z),"late salvo forecast receives a turn");
    }
    Check(volley::totals.forecasts==48 && taken==0,"per-step forecast limit and no gameplay takeover");
    Reset(3);Collect();Check(volley::totals.forecasts==3,"shorter new mission resets cursor");
    Reset(1);NativeTerrain();fixtures[0].Place(900,2,200,0,-1,0);
    Check(Collect().empty() && !taken,"inner-zone terrain never replaced");
    fixtures[0].Lock(1888,400);
    Collect();Check(Includes(props,1910,400),"a strike centred inside the native rim can still reach outer buildings");
    fixtures[0].Place(1800,45,250,420,-3,0);
    Check(Includes(Collect(),2090,250),"authored perimeter crossed");
    Reset(1);NativeTerrain(true);
    fixtures[0].Place(102,20,0,0,-30,0);
    Check(PlacedAt(102,0) && !PlacedAt(110,30) && Includes(Collect(),110,30),
          "an irregular rim includes a streamed inlet between the centre and corners");
    Reset(1);fixtures[0].Place(-975,5,-975,-460,-1,-620);
    Put(fixtures[0].body+kBulletCore,kCoreAcc,1400.f);
    const auto p=Collect();
    for(int i=0;i<=80;++i) {
        const double t=i*.01;
        Check(Includes(p,-975-460*t+700*t*t,-975-620*t),"swept cells cover diagonal and reversal");
    }
    Reset(1);
    fixtures[0].Place(1280,10,1280,0,-10,0);
    Put(fixtures[0].body+kBulletCore,kCoreBurst,245.f);
    Check(!Includes(Collect(),900,1280),"blast outside adjacent tile");
    fixtures[0].Place(1250,10,1280,0,-10,0);
    Put(fixtures[0].body+kBulletCore,kCoreBurst,245.f);
    Check(Includes(Collect(),900,1280),"large blast touches adjacent tile");
}
void Homing() {
    Reset(39);
    auto& f=fixtures.back();
    f.Lock(-11200,12350);
    auto list=Collect();
    Check(Includes(props,-11200,12350),"missile lock also selects real building tiles");
    Check(Includes(list,-11200,12350) && volley::totals.locked==1,"missile behind first 24 has valid turning lock");
    Put(f.body+kBulletCore,kCoreBurst,0.f);
    Check(Includes(Collect(),-11200,12350) && !taken,"delayed arming prefetches without creating a burst");
    Put(f.body+kBulletCore,kCoreBurst,24.f);
    Put(control,8,std::int32_t(0));
    Check(!Includes(Collect(),-11200,12350),"expired weak reference ignored");
    f.Lock(-11200,12350);unreadable=entryBlock;
    Check(!Includes(Collect(),-11200,12350),"unreadable aim ignored");
    unreadable=nullptr;entryBlock[0x29]=0;
    Check(!Includes(Collect(),-11200,12350),"released lock ignored");
    f.Lock(-11200,12350);Put(f.body,0,image);
    Check(!Includes(Collect(),-11200,12350),"non-missile memory is not interpreted as lock data");
    Reset(1);
    fixtures[0].Lock(-11200,12350);
    const auto before=Collect();
    origin.x=-8192;origin.z=16384;
    fixtures[0].Place(8292,50,-16034,550,-10,0);fixtures[0].Lock(-3008,-4034);
    const auto after=Collect();
    Check(Includes(before,-11200,12350) && Includes(after,-11200,12350) && Includes(after,100,350),
          "launch and target stay in world space across rebase");
    Put(fixtures[0].body+kBulletCore,kCoreVel,std::numeric_limits<float>::infinity());
    Check(Collect().empty() && !taken,"malformed velocity ignored");
    Put(fixtures[0].body+kBulletCore,kCoreVel,1.e30f);
    Check(Collect().empty() && !taken,"corrupt finite speed cannot start an unbounded prediction");
    Reset(1);unreadable=fixtures[0].body;
    Check(Collect().empty() && !taken,"unreadable body does not expose lock or damage fields");
    Reset(1);unreadable=fixtures[0].node;
    Check(Collect().empty() && !taken,"unreadable node terminates scan");
    Reset(1);fixtures[0].Place(18000,480,12200,0,-120,0);
    Collect();Check(Includes(props,18000,12200),"vertical shell requests its destination's roofs");
    Reset(1);fixtures[0].Place(14000,65,15200,254,0,0);
    Collect();Check(Includes(props,14254,15200) && props.size()==1,"level flight requests a limited low approach");
    Reset(0);Check(Collect().empty() && !lastRounds,"empty list");
    Reset(1);Put(fixtures[0].node,0,fixtures[0].node);
    Collect();Check(lastRounds==kMostWalked && volley::totals.truncated==1,"cyclic list stops at the safety limit and reports it");
}
void IndexAndReach() {
    Reset(0);
    origin={-512.*1024.,0.,961.*1024.};
    std::vector<sw::Focus> list;
    volley::Requests all(list,CurrentWindow());
    const auto before=volley::totals.excess;
    for(int n=0;n<2;++n)for(int row=-64;row<64;++row)for(int col=-64;col<64;++col) {
        const double x=origin.x+(col+.5)*sw::kBlock,z=origin.z+(row+.5)*sw::kBlock;
        all.Capsule(x,z,x,z,48.);
    }
    Check(all.used==16384 && list.size()==all.used && all.reused==all.used && all.outside.empty() &&
          volley::totals.excess==before,"every tile in the full rebased window exactly once, including all aliases");
    std::set<sw::BlockKey> keys;
    for(const auto& f:list)keys.insert(sw::BlockOf(f.x,f.z));
    Check(keys.size()==16384,"actual scheduler requests contain no duplicate terrain keys");
    Reset(0);list.clear();props.clear();
    windowHalf=130148.;
    volley::Requests extended(list,CurrentWindow());
    for(int n=0;n<2;++n)for(int z=-127;z<127;++z)for(int x=-127;x<127;++x) {
        const double px=(x+.5)*sw::kBlock,pz=(z+.5)*sw::kBlock;
        extended.Capsule(px,pz,px,pz,1.);
    }
    Check(extended.used==254u*254u && extended.reused==extended.used && extended.outside.empty(),
          "expanded battle covers every ordnance tile without aliasing or overflow");
    Reset(0);list.clear();props.clear();
    volley::Requests merge(list,CurrentWindow());
    merge.Target(33,47,48);merge.Target(34,45,40);merge.Target(33,47,128);
    merge.Target(33+4096,47,48);
    Check(props.size()==3 && merge.merged==1 && props[1].radius==128.,"only redundant building requests coalesce; larger and aliased targets survive");
    list.clear();
    volley::Requests diagonal(list,CurrentWindow());
    diagonal.Capsule(144.,700.,628.,700.,48.);
    Check(list.size()==1 && Includes(list,330.,700.),"fast horizontal round never requests a parallel row");
    list.clear();
    volley::Requests corner(list,CurrentWindow());
    corner.Capsule(800.,800.,1250.,1250.,48.);
    Check(list.size()==4,"diagonal crossing includes both side blocks at the corner");
    std::uint32_t seed=813402;
    const auto u=[&](){seed=1664525u*seed+1013904223u;return double(seed)/4294967296.;};
    for(int n=0;n<1800;++n) {
        const double p[3]={u()*32000.-16000.,0.,u()*32000.-16000.};
        const double v[3]={u()*6400.-3200.,0.,u()*6400.-3200.};
        const double a[3]={u()*1720.-860.,0.,u()*1720.-860.};
        const double radius=48.+u()*208.;
        list.clear();volley::Requests needs(list,CurrentWindow());
        needs.Path(p,v,a,radius);
        bool ok=true;
        for(int j=0;j<=20 && ok;++j) {
            const double t=j*.04;
            const double x=p[0]+t*(v[0]+.5*t*a[0]),z=p[2]+t*(v[2]+.5*t*a[2]);
            for(int angle=0;angle<16 && ok;++angle) {
                const double dir=angle*(6.283185307179586/16.);
                ok=Includes(list,x+radius*std::cos(dir),z+radius*std::sin(dir));
            }
        }
        Check(ok,"the current ballistic swept disc is covered through the entire near look-ahead");
    }
}
void Truth() {
    Reset(1);windowHalf=2148;
    std::vector<sw::Focus> list;volley::Requests demand(list,CurrentWindow());
    std::uint32_t seed=123456789;
    const auto uniform=[&](){seed=1664525u*seed+1013904223u;return double(seed)/4294967296.;};
    for(int i=0;i<16000;++i) {
        const double tick=.001+uniform()*.249;
        const double p[3]={uniform()*4300.-2150.,uniform()*50.,uniform()*4300.-2150.};
        const double v[3]={uniform()*1200.-600.,uniform()*450.-350.,uniform()*1200.-600.};
        const double a[3]={uniform()*100.-50.,-10.,uniform()*100.-50.};
        const auto im=sw::PredictImpact(*edits,p,v,a,kShellTime,.25);
        const auto decision=sw::FarShellCall(CurrentWindow(),p,v,im,tick);
        const bool edge=demand.AtEdge(p,v,a,tick);
        Check(decision!=sw::FarCall::kTake || edge,"broad phase retains every stock takeover");
        const auto shortImpact=edge ? volley::DueImpact(CurrentWindow(),p,p,v,a,tick) : sw::Impact{};
        const auto shortened=sw::FarShellCall(CurrentWindow(),p,v,shortImpact,tick);
        Check((decision==sw::FarCall::kTake)==(shortened==sw::FarCall::kTake),"short horizon retains every far-round action");
        if(decision==sw::FarCall::kTake)Check(im.t==shortImpact.t && im.x==shortImpact.x && im.y==shortImpact.y && im.z==shortImpact.z,
                                             "handoff time and coordinates unchanged");
    }
}
void Run() {
    edits->SetBase(std::make_shared<Terrain>());
    Salvo();Sweep();Homing();IndexAndReach();Truth();
}
} // namespace
} // namespace crew

int main() {
    crew::Run();
    std::printf("streamworld ordnance %d checks, %d failures\n",crew::checks,crew::failures);
    return crew::failures ? 1 : 0;
}
