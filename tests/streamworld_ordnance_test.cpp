// Drive the production focus collector with synthetic live lists. The
// real scheduler, trajectory predictor, shifted windows and core layouts
// are used. No calls into the game and no dummy physics conversion.
#include "streamworld_fringe.h"
#include "streamworld_impact.h"
#include "streamworld_island_route.h"
#include "streamworld_island_floor.h"
#include "streamworld_island_residence.h"
#include "fuze.h"
#include "terrain_blast_queue.h"
#include "streamworld_round_walk.h"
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
constexpr int kMostShells=24;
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
bool Bursts(const unsigned char* core) {
    return (At<std::uint32_t>(core,kCoreFlags)&fuze::kAreaOnHit) || At<float>(core,kCoreBurst)>0.f ||
           At<float>(core,kCoreBlast)>0.f;
}
// A held generation stands in for the native weak control block.
struct ObjRef {
    const void* object=nullptr;
    std::uint32_t generation=0;
    static ObjRef Of(const void* p) noexcept {
        return {p,At<std::uint32_t>(static_cast<const unsigned char*>(p),0x30)};
    }
};
struct WeakRef {
    ObjRef ref{};
    bool Is(const void* p) const noexcept {return p==ref.object && ObjRef::Of(p).generation==ref.generation;}
    explicit operator bool() const noexcept {return ref.object!=nullptr;}
};
bool fullyLoaded=true;
std::set<sw::BlockKey> resident;
bool KeyLive(sw::BlockKey key) noexcept {return fullyLoaded || resident.count(key);}
bool ContactLive(sw::BlockKey key) noexcept {return KeyLive(key);}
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
bool TakeShell(unsigned char* bullet,const sw::Impact& im,float radius,float damage,std::uint16_t flags) {
    ++taken;
    Check(im.hit && !PlacedAt(im.x,im.z) && (!sw::LandsInside(CurrentWindow(),im.x,im.z) ||
          (im.t==0. && !KeyLive(sw::BlockOf(im.x,im.z)))),"only unowned terrain hits are taken");
    if(!bullet)return true;
    Check(radius==24.f && damage==5800.f && flags==4,"stock damage payload forwarded exactly");
    Put(bullet,kObjectFlags,kObjectDeleted);
    return true;
}
#include "streamworld_ordnance.inc"

void Reset(std::size_t count) {
    ++mapLoads;
    fullyLoaded=true;resident.clear();
    origin={};shiftDue=false;shiftTo={};unreadable=nullptr;taken=0;landscape.reset();
    frameTime=1./60;windowHalf=65636;
    fixtures.assign(count,{});
    Put(image,kBulletSystem,sysBlock);Put(sysBlock,kSystemSentinel,head);
    Put(sysBlock,sw::kRoundListSize,static_cast<std::uint64_t>(count));
    auto* previous=head;
    for(auto& f:fixtures) {
        Put(previous,0,f.node);Put(f.node,kNodeCore,f.body+kBulletCore);
        Put(f.body+kBulletCore,kCoreFlags,std::uint32_t{0x610});
        Put(f.body+kBulletCore,volley::kContactStep,std::uint8_t{1});
        Put(f.body+kBulletCore,volley::kFlightLife,std::int32_t{2400});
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
void DeferredSweeps() {
    for(int fault=0;fault<14;++fault) {
        Reset(1);fullyLoaded=false;
        auto& f=fixtures.front();
        auto* core=f.body+kBulletCore;
        const auto step=[&](unsigned age,bool pending,float from,float to) {
            f.Place(float(100.+age*2.-origin.x),to,float(176.-origin.z),120,-240,0);
            Put(core,volley::kFlightAge,age);
            Put(core,volley::kContactStep,static_cast<unsigned char>(!pending));
            Put(core,volley::kLastCast,float((pending ? 100. : 100.+age*2.)-origin.x));
            Put(core,volley::kLastCast+4,from);
            Put(core,volley::kLastCast+8,float(176.-origin.z));
            Collect();
        };
        // Original 0x233BD0 and 0x235D50: age changes even when
        // +BC4 suppresses the cast, and a shift moves both endpoints.
        step(0,true,2.f,2.f);
        step(1,true,2.f,-2.f);
        Check(!taken && volley::totals.swept==0,"no speculative blast before the first native cast");
        origin={-24576.,0.,6144.};
        switch(fault) {
        case 1:Put(f.body,0x30,std::uint32_t{2});break;
        case 2:++mapLoads;break;
        case 3:Put(core,kCoreFlags,std::uint32_t{0x600});break;
        case 4:Put(core,volley::kIgnoreFlight,std::uint8_t{1});break;
        case 5:unreadable=core+volley::kLastCast;break;
        case 6:Put(core,kCoreFlags,std::uint32_t{0x8610});break;
        default:break;
        }
        step(fault==7 ? 5u : 2u,true,fault==8 ? 3.f : 2.f,-6.f);
        Check(!taken && volley::totals.swept==0,"a second deferred step cannot claim an untested contact");
        Put(core,kCoreFlags,std::uint32_t{0x610});
        Put(core,volley::kIgnoreFlight,std::uint8_t{0});unreadable=nullptr;
        if(fault==9)Put(core,0x6D8,std::uint64_t{1});
        if(fault==10)Put(core,0x7B8,std::uint64_t{1});
        if(fault==11)resident.insert({0,0});
        if(fault==12)Put(core,volley::kFlightKind,std::uint32_t{1});
        step(3,false,fault==13 ? -6.f : -10.f,-10.f);
        Check(taken==(fault ? 0 : 1),"only an issued same-generation completed cast is eligible");
        if(!fault)Check(volley::totals.swept==1,"the full three-step cast delivered a single terrain contact");
    }
    Reset(1);windowHalf=2148;fullyLoaded=false;
    auto* core=fixtures[0].body+kBulletCore;
    Put(core,volley::kContactStep,std::uint8_t{0});
    fixtures[0].Place(2140,4,300,1000,-10,0);
    std::memcpy(core+volley::kLastCast,core+kCorePos,12);
    Collect();
    Check(taken==0,"the outermost origin also waits for the native cast");
    fixtures[0].Place(2156,-2,300,1000,-10,0);
    Put(core,volley::kFlightAge,1);Collect();
    Check(taken==0,"an unresolved exterior sweep cannot create a crater early");
    fixtures[0].Place(2172,-4,300,1000,-10,0);
    std::memcpy(core+volley::kLastCast,core+kCorePos,12);
    Put(core,volley::kFlightAge,2);Put(core,volley::kContactStep,std::uint8_t{1});
    Collect();Collect();
    Check(taken==1 && volley::totals.recovered==1,"deferred exterior impact is taken exactly once after the cast");
}
void Fuzes() {
    for(const bool edge:{false,true}) {
        for(int type=0;type<17;++type) {
            Reset(1);windowHalf=2148;fullyLoaded=false;
            auto& f=fixtures.front();
            auto* core=f.body+kBulletCore;
            if(edge)f.Place(2140,4,300,1000,-10,0);
            else {f.Place(100,2,100,120,-240,0);Collect();Put(core,volley::kFlightAge,1);f.Place(102,-2,100,120,-240,0);}
            switch(type) {
            case 0:Put(core,kCoreFlags,fuze::HitFlags(0x610,true,false));break;
            case 1:Put(core,kCoreFlags,std::uint32_t{0x630});break;
            case 2:Put(core,kCoreFlags,std::uint32_t{0x620});break;
            case 3:Put(core,kCoreFlags,std::uint32_t{0x610});Put(core,0xB04,2);break;
            case 4:Put(core,0xB04,3);break;
            case 5:Put(core,0x6D8,std::uint64_t{1});break;
            case 6:Put(core,0x7B8,std::uint64_t{1});break;
            case 7:Put(core,0xB00,1);break;
            case 8:Put(core,kCoreDamage,NAN);break;
            case 9:Put(core,kCoreDamage,0.f);break;
            case 10:Put(core,kCoreBurst,NAN);break;
            case 11:Put(core,kCoreBurst,0.f);Put(core,kCoreBlast,24.f);break;
            case 12:Put(core,kCoreBurst,1001.f);break;
            case 13:Put(core,volley::kFlightLife,1);break;
            case 14:Put(core,volley::kFlightAge,-1);break;
            case 15:Put(core,0xB04,3);Put(core,kCoreFlags,std::uint32_t{0x650});break;
            default:break;
            }
            const auto before=f;
            Collect();
            Check(taken==(type>=15 ? 1 : 0),"only the native on-impact route receives a terrain delivery");
            if(type<15)Check(!std::memcmp(&before,&f,sizeof f) && !volley::flights.Size(),
                              "native timer, disarmed missile, prior contact and invalid state kept untouched");
        }
    }
    Reset(1);fullyLoaded=false;
    auto& f=fixtures[0];
    auto* core=f.body+kBulletCore;
    f.Place(100,2,100,120,-240,0);f.Lock(-11200,12350);
    Put(core,kCoreFlags,fuze::HitFlags(0x610,true,false));
    Check(Includes(Collect(),-11200,12350) && !volley::flights.Size(),"unarmed missile still requests the native target");
    Put(core,kCoreFlags,fuze::HitFlags(0x610,true,true));Put(core,volley::kFlightAge,1);
    f.Place(102,-2,100,120,-240,0);Collect();
    Check(!taken,"arming cannot retroactively claim an earlier unarmed sweep");
    Put(core,volley::kFlightLife,2);
    Check(volley::BeforeExpiry(core,0x610,1./60.) && !volley::BeforeExpiry(core,0x610,1.01/60.) &&
          volley::BeforeExpiry(core,0x410,1.),"last step reaches collision before expiry, disabled stock age remains native");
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
    Collect();Check(lastRounds==1 && volley::totals.truncated==1,"a short cycle cannot process the same node repeatedly");
    Reset(3);Put(sysBlock,sw::kRoundListSize,std::uint64_t{1000000000});
    Put(fixtures[2].node,0,fixtures[1].node);Collect();
    Check(lastRounds<10 && volley::totals.truncated==1,"cycle detection even when both link and count are corrupt");
    Reset(5);Put(sysBlock,sw::kRoundListSize,~std::uint64_t{});Collect();
    Check(!lastRounds && volley::totals.truncated==1,"invalid 64-bit roster is rejected");
    Reset(5000);fixtures.back().Lock(16420,-11200);
    Check(Includes(Collect(),16420,-11200) && lastRounds==5000 && !volley::totals.truncated,
          "a live missile beyond the old 4096-round cap still requests its battlefield");
    sw::RoundWalk wide(32768);
    std::vector<unsigned char> rows(32768);
    unsigned seen=0;
    for(const auto& row:rows)seen+=wide.Next(&row);
    Check(seen==32768 && !wide.Truncated(),"same walker allows every rebase beyond 16384 rounds");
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
    windowHalf=261220.;
    volley::Requests outer(list,CurrentWindow());
    for(int repeat=0;repeat<2;++repeat)for(int z=-255;z<255;++z)for(int x=-255;x<255;++x) {
        const double px=(x+.5)*sw::kBlock,pz=(z+.5)*sw::kBlock;
        outer.Capsule(px,pz,px,pz,1.);
    }
    Check(outer.used==510u*510u && outer.reused==outer.used && outer.outside.empty(),
          "all outer battle tiles address distinct request and resident bits");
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
void Unloaded() {
    const auto setup=[] {
        Reset(1);
        fullyLoaded=false;
        auto& f=fixtures[0];
        f.Place(100,2,100,120,-240,0);
        Put(f.body+kBulletCore,0xAF8,std::uint32_t{9});
        Collect();
    };
    const auto advance=[](std::uint32_t age=10){
        auto& f=fixtures[0];
        f.Place(102,-2,100,120,-240,0);
        Put(f.body+kBulletCore,0xAF8,age);
        Collect();
    };
    setup();advance();
    Check(taken==1 && volley::totals.recovered==1,"surviving round crossed a missing interior tile once");
    Collect();Check(taken==1 && !volley::flights.Size(),"expired shot releases the trace and cannot replay");
    setup();resident.insert({0,0});advance();
    Check(!taken,"floor completed before the sweep keeps its own collision");
    setup();Put(fixtures[0].body,kObjectFlags,kObjectDeleted);advance();
    Check(!taken && !volley::flights.Size(),"a real collision removed the projectile first");
    setup();Put(fixtures[0].body+kBulletCore,0x7B8,std::uint64_t{1});advance();
    Check(!taken && !volley::flights.Size(),"stock sub-hit wins even with a surviving projectile");
    setup();Put(fixtures[0].body+kBulletCore,kCoreFlags,std::uint32_t{1});advance();
    Check(!taken && !volley::flights.Size(),"native terminal core retained by a visible effect cannot be claimed");
    Reset(1);windowHalf=2148;fixtures[0].Place(2140,4,300,1000,-10,0);
    Put(fixtures[0].body+kBulletCore,kCoreFlags,std::uint32_t{1});Collect();
    Check(!taken,"a terminal core also stays native at the world edge");
    setup();Put(fixtures[0].body,0x30,std::uint32_t{9});advance();
    Check(!taken,"same allocation with a new control block is not the same shot");
    setup();advance(11);
    Check(!taken,"a missing intervening step cannot cut across a turn");
    setup();++mapLoads;advance();
    Check(!taken,"old mission control blocks are never replayed");
    setup();NativeTerrain();advance();
    Check(!taken,"authored ground owns all of its original hits");
    setup();Put(fixtures[0].body+kBulletCore,kCoreBurst,0.f);
    Put(fixtures[0].body+kBulletCore,0xAF8,std::uint32_t{10});Collect();advance(11);
    Check(!taken,"an inert fuze cannot inherit an armed contact");
    Reset(1);fullyLoaded=false;
    resident.insert({0,0});
    auto& f=fixtures[0];
    f.Place(1022,6,80,480,-480,0);
    Collect();
    origin.x=36864.;
    f.Place(1030-36864,-2,80,480,-480,0);Put(f.body+kBulletCore,0xAF8,std::uint32_t{1});
    Collect();
    Check(taken==1,"resident to missing across an origin shift uses a world segment");
    struct Tile {sw::BlockKey at;bool live;};
    const Tile tiles[]={{{0,0},true},{{1,0},false}};
    sw::FarShell shot{1027.,1028.,4.999,1.,10};
    Check(!sw::impact::TouchesLive(shot,tiles),"disc misses a corner even though its AABB overlaps");
    shot.radius=5.;
    Check(sw::impact::TouchesLive(shot,tiles),"a blast touching the resident corner still queries native actors");
    shot.x=1030.;shot.z=500.;
    Check(!sw::impact::TouchesLive(shot,tiles),"stale unoccupied slot is not a live target");
    Reset(1000);
    const auto bench=[&](bool covered) {
        fullyLoaded=covered;
        const double started=NowMs();
        for(unsigned tick=0;tick<64;++tick) {
            for(auto& round:fixtures) {
                Put(round.body+kBulletCore,0xAF8,tick);
                Put(round.body+kBulletCore,kCorePos,200.f+float(tick));
            }
            Collect();
        }
        return (NowMs()-started)*1000./64.;
    };
    const auto covered=bench(true);
    Check(!volley::flights.Size(),"no trace allocation on a resident gun line");
    const auto gap=bench(false);
    Check(!taken && volley::flights.Size()==1000,"all 1000 simultaneous surviving trajectories retained");
    for(auto& round:fixtures) {
        Put(round.body+kBulletCore,0xAF8,std::uint32_t{64});
        Put(round.body+kBulletCore,kCorePos+4,-10.f);
    }
    Collect();Collect();
    Check(taken==1000 && !volley::flights.Size(),"one delivery per shot without a pool limit");
    std::printf("collector  1000 shots, resident %.1f us, unloaded %.1f us (synthetic)\n",covered,gap);
}
void BlastDeliveries() {
    namespace batch=terraindig::blast;
    using R=batch::Result;
    batch::Recent recent;
    std::vector<unsigned> pending;
    unsigned char packet[144]{},inner[144]{};
    terraindig::Seen key{packet,{400.f,0.f,-12.f},200};
    terraindig::Seen other{inner,{400.f,0.f,-12.f},200};
    auto add=[&](const terraindig::Seen& hit,unsigned index){return batch::Record(pending,recent,index,hit);};
    for(unsigned i=0;i<1024;++i) {
        batch::Dispatch shot(packet); // same stack address, same centre, distinct real calls
        Check(add(key,i)==R::Added && shot.accepted,"new arrival atomically records its own crater");
        Check(add(key,i)==R::Duplicate,"a second callback of this one shot is not a new delivery");
    }
    Check(recent.Size()==0 && !batch::Dispatch::Current(packet) && pending.size()==1024,
          "no address of a returning dispatcher remains after its call");
    pending.clear();
    {
        batch::Dispatch outer(packet);
        Check(add(key,0)==R::Added,"outer impact");
        Check(add(other,1)==R::Added && add(other,1)==R::Duplicate,"unrelated native event still uses the stock key");
        {
            batch::Dispatch nested(inner);
            Check(add(other,2)==R::Added && add(key,0)==R::Duplicate,"nested effect preserves the outer identity");
            Check(add(other,2)==R::Duplicate,"nested receipt exact once");
        }
        Check(add(key,0)==R::Duplicate && !batch::Dispatch::Current(inner),"outer receipt restored");
    }
    Check(pending==std::vector<unsigned>({0,1,2}),"dispatch order and distinct nested effects");
    pending.clear();recent.clear();
    std::array<unsigned,2048> identities{};
    for(unsigned i=0;i<identities.size();++i) {
        key.gdi=&identities[i];key.centre[0]=float(i)*32.f;
        Check(add(key,i)==R::Added && add(key,i)==R::Duplicate,"ordinary same-frame duplicate removed after old 256 limit");
    }
    Check(recent.Size()==identities.size() && pending.size()==identities.size(),"no ordinary events trimmed to a fixed count");
    recent.Each([](terraindig::Seen& item){item.centre[0]-=24576.f;});
    key.centre[0]-=24576.f;
    Check(add(key,42)==R::Duplicate,"origin translation preserves duplicate identity");
    key.centre[2]+=1.f;
    Check(add(key,4333)==R::Added,"distinct stock contact on the same frame");
    ++key.frame;
    Check(add(key,4334)==R::Added,"identical point on next step retained");
    recent.Expire(201);
    Check(recent.Size()==2050 && add(key,99)==R::Duplicate,"adjacent step still available after expiry");
    recent.Expire(202);
    Check(recent.Size()==1 && add(key,99)==R::Duplicate,"old frame expired without disturbing the survivor");
    recent.Expire(203);
    Check(!recent.Size(),"no stale receipt after two frames");
    recent.clear();pending.clear();
    struct FailQueue:std::vector<unsigned> {
        void push_back(unsigned v) {std::vector<unsigned>::push_back(v);throw std::bad_alloc{};}
    } failed;
    Check(batch::Record(failed,recent,1u,key)==R::NoMemory && failed.empty() && !recent.Size(),
          "partial allocation rolls back queue and ordinary identity");
    {
        batch::Dispatch guard(key.gdi);
        Check(batch::Record(failed,recent,1u,key)==R::NoMemory && failed.empty() && !guard.accepted,
              "allocation failure does not reserve a returning receipt");
        Check(add(key,9)==R::Added && add(key,9)==R::Duplicate,"retry succeeds once without a stale claim");
    }
    pending.clear();recent.clear();
    Check(add(key,11)==R::Added && recent.Size()==1,"scene changed, addresses can safely recur");
    {
        batch::Dispatch missing(packet);
        Check(!missing.Handled(),"no callback leaves a terrain-only fallback available");
        missing.suppressed=true;key.gdi=packet;
        Check(missing.Handled() && add(key,12)==R::Duplicate,"a deliberate terrain mute must never be replayed");
    }
    // Project a full simultaneous salvo through the actual edit index.
    // The first shot cannot claim the next one's identical stack GDI.
    for(bool reuse:{false,true}) {
        pending.clear();recent.clear();
        sw::Edits ground;ground.SetBase(std::make_shared<Terrain>());
        for(unsigned i=0;i<1024;++i) {
            key.gdi=reuse ? static_cast<const void*>(packet) : static_cast<const void*>(&identities[i]);
            key.centre[0]=reuse ? 0.f : float(i)*32.f;
            batch::Dispatch scope(reuse ? packet : nullptr);
            Check(add(key,i)==R::Added && add(key,i)==R::Duplicate,"one recipient for every genuine arrival");
        }
        terraindig::Blast b{};b.radius=13.f;b.damage=40.f;b.demolitionFlags=1;
        const auto depth=terraindig::CentreDepth(b,{},0);
        const auto gap=[](sw::BlockKey){return false;};
        for(unsigned id:pending) {
            const double x=reuse ? 0. : double(id)*32.;
            Check(sw::impact::ReachesCold(ground,0.,x,0.,0.,b.radius,gap) &&
                  ground.Apply({id+1,0,x,0.,b.radius,depth}),"every measured ground contact delivered into the index once");
        }
        Check(ground.Count()==1024 && ground.Dig(reuse ? 0. : 1023.*32.,0.)>0.,"last contact beyond the old 256 ceiling reached the terrain");
    }
}
void ColdArrival() {
    struct Ground final:sw::Terrain {
        double At(double x,double z) const noexcept override{return 5824.+.02*x+.03*z;}
        bool Native(double x,double) const noexcept override{return x>=128.;}
        double BlockLift(const sw::BlockKey& key) const noexcept override{return key.x<0 ? 1664. : 2048.;}
    };
    sw::Edits ground;
    ground.SetBase(std::make_shared<Ground>());
    Check(ground.Apply({1,0,-4.,-4.,17.,4.}),"prior cold crater");
    struct Slot {sw::BlockKey at;bool live;const std::uint16_t* storage;float bodyY;};
    std::array<sw::BlockBuild,4> floor;
    std::vector<Slot> tiles;
    constexpr double datum=4050.5;
    for(int x=-1;x<=0;++x)for(int z=-1;z<=0;++z) {
        auto& block=floor[tiles.size()];
        sw::BuildBlock(ground,{x,z},datum,block);
        tiles.push_back({block.key,true,block.q.data(),float(sw::kBodyY+block.heightShift)});
    }
    const auto onlyCold=[](sw::BlockKey){return false;};
    const auto hot=[](sw::BlockKey){return true;};
    for(int i=-24;i<=24;++i)for(int j=-9;j<=9;++j)for(double r:{2.2,5.,38.}) {
        const double x=i*2.701,z=j*2.523,y=5824.+j*1.82;
        const bool real=sw::fringe::ReachesPool(tiles,nullptr,datum,x,y,z,r);
        Check(real==sw::impact::ReachesCold(ground,datum,x,y,z,r,onlyCold),
              "actual area reaches the same cold and built samples, including lift and edited seams");
    }
    Check(!sw::impact::ReachesCold(ground,datum,222.,5824.,22.,21.,onlyCold),"authored area is not claimed");
    Check(!sw::impact::ReachesCold(ground,datum,0.,5824.,0.,9.,hot),"a loaded blast does not receive a second delivery");
    Check(!sw::impact::ReachesCold(ground,datum,-4.,6000.,-4.,2.,onlyCold),"an elevated explosion has no ground contact");
    sw::FarShell timer{-4.,-4.,20.,1.,100,5824.,2.f,1};
    const sw::Origin rebased{32768.,datum,-24576.};
    float centre[4]{};
    sw::FarCentre(timer,rebased,centre);
    Check(sw::impact::ReachesCold(ground,datum,centre[0]+rebased.x,centre[1]+datum,centre[2]+rebased.z,timer.radius,onlyCold),
          "timer uses the actual world centre after an origin change");
    sw::FarQueue<sw::FarShell> due;
    Check(due.Push(timer) && due.Push(timer) && due.TakeDue(99).empty() && due.TakeDue(100).size()==2 &&
          due.TakeDue(100).empty(),"same-time distinct arrivals delivered once each");
    Check(due.Push(timer),"late arrival queued");
    due.Clear();Check(due.TakeDue(101).empty(),"mission exit cancels pending impacts");
}
void TerrainSweep() {
    namespace contact=sw::impact;
    struct TestLand final:sw::Terrain {
        double At(double x,double z) const noexcept override {
            return (x==0. ? 12. : 0.)+std::sin(x*.008)*4.+std::cos(z*.015)*3.;
        }
        bool Native(double x,double) const noexcept override {return x>=500.;}
    };
    sw::Edits index;
    index.SetBase(std::make_shared<TestLand>());
    Check(index.Apply({1,0,-128.,128.,33.,11.}),"crater at a leaf boundary");
    Check(index.Apply({2,sw::kRidge,-55.,-71.,11.,.8}),"ridge on the crossing");
    const auto gap=[](sw::BlockKey){return false;};
    const auto live=[](sw::BlockKey){return true;};
    const auto sweep=[&](const double* a,const double* b){
        return contact::Crossed(index,CurrentWindow(),a,b,gap);
    };
    Reset(0);
    const double l[3]={-20.,5.,0.},r[3]={20.,5.,0.};
    auto hit=sweep(l,r);
    Check(hit.hit && hit.x<0. && hit.x>-4. && std::abs(sw::SurfaceY(index,0.,hit.x,hit.z)-hit.y)<1.e-7,
          "narrow crest on the negative side even when both endpoints are above ground");
    Check(!contact::Crossed(index,CurrentWindow(),l,r,live).hit,"a real collider retains the contact");
    const double a[3]={502.,30.,0.},b[3]={502.,-30.,0.},c[3]={-10.,-25.,0.};
    Check(!sweep(a,b).hit,"authored terrain stays native");
    Check(!sweep(b,c).hit,"no invented hit on an underground trajectory");
    Check(!sweep(c,l).hit,"no hit coming out from below");
    Check(!sweep(l,l).hit,"no stationary duplicate");
    const double outer[3]={70000.,25.,0.},end[3]={70000.,-25.,0.};
    Check(!sweep(outer,end).hit,"outside the physics world stays on the existing far-shot path");
    std::uint32_t seed=87216;
    const auto random=[&](){seed=1664525u*seed+1013904223u;return double(seed)/4294967296.;};
    unsigned matched=0;
    for(int i=0;i<2500;++i) {
        const double p[3]={-1000.+random()*1112.,30.,random()*400.-200.};
        const double q[3]={p[0]+random()*48.-24.,-30.,p[2]+random()*48.-24.};
        auto imp=sweep(p,q);
        Check(imp.hit && imp.t>=0. && imp.t<=1. && std::abs(sw::SurfaceY(index,0.,imp.x,imp.z)-imp.y)<1.e-7,
              "exact folded quantized surface, including seams and prior craters");
        // Reference: a fine brute-force march followed by bisection.
        const auto clear=[&](double t) {
            const auto at=[&](int k){return p[k]+t*(q[k]-p[k]);};
            return at(1)-sw::SurfaceY(index,0.,at(0),at(2));
        };
        double low=0.,high=0.;
        do {low=high;high+=1./128.;}while(high<1. && clear(high)>0.);
        for(int k=0;k<35;++k) {
            const double mid=(low+high)*.5;
            if(clear(mid)>0.)low=mid;else high=mid;
        }
        Check(std::abs(high-imp.t)<1.e-7,"earliest contact equals fine reference");
        matched+=std::abs(high-imp.t)<1.e-7;
    }
    std::printf("sweep      %u/2500 first impacts matched dense reference\n",matched);
}
void FloorDelivery() {
    namespace region=sw::islands;
    sw::Window window{{0.,0.,0.},261220.,100.};
    std::array<region::Area,4> areas;
    for(unsigned i=0;i<4;++i) {
        areas[i].size=1;
        areas[i].x=i%2 ? 204800. : -204800.;
        areas[i].z=i>=2 ? 204800. : -204800.;
    }
    region::Residence staged;
    sw::FootingScan flat;
    sw::Occupancy excess;
    for(unsigned i=0;i<8192;++i) {
        const auto index=i%4;
        const auto& area=areas[index];
        const double x=area.x+(i%17)*sw::kBlock-(i%3==0 ? .015625 : 0.);
        const double z=area.z-(i%13)*sw::kBlock+(i%7==0 ? .015625 : 0.);
        const bool playing=i%67==0;
        const bool absent=i%37==0;
        flat.Add(excess,window,x,z,playing);
        staged.Push(window,x,z,playing,absent ? region::kLimit : index,absent ? nullptr : &area,i%13==0);
    }
    auto expected=excess;
    flat.Materialize(expected);
    Check(expected.actors.size()>64 && !expected.players.empty(),"crowd exercises the same overflow path");
    Check(staged.Commit(window,flat,excess) && staged.groups==4 && staged.plain && staged.riders &&
          staged.routed+staged.plain==8192,"all actor claims retain their source priority");
    flat.Materialize(excess);
    Check(expected.actors==excess.actors && expected.players==excess.players,"regional and ordinary physical occupancy agree");
    sw::FootingScan original;
    sw::Occupancy none;
    original.Add(none,window,-.125,0.,true);
    region::Residence changed;
    changed.Push(window,-.125,0.,false,0,&areas[0],false);
    Check(!changed.Commit(window,original,none) && changed.invalid && original.count==1 && original.rows[0].player,
          "never downgrade an occupied player's floor");
    region::Residence bad;
    auto shifted=areas[1];shifted.x+=.001;
    bad.Push(window,-.125,0.,true,1,&shifted,false);
    Check(!bad.Commit(window,original,none) && bad.invalid && original.rows[0].key.x==-1,"non-grid anchor refused");
    region::Residence empty;
    empty.Push(window,900000.,10.,true,3,&areas[3],false);
    Check(!empty.Commit(window,original,none) && original.count==1,"outside actor cannot displace an active resident");
}
void FloorChecks() {
    namespace hk=terraindig::hk;
    namespace ledger=sw::islands;
    using Reason=ledger::Floor;
    alignas(16) unsigned char arena[2048]{};
    auto *body=arena,*root=arena+256,*first=arena+384,*leaf=arena+640,*geometry=arena+896;
    const void* storage=arena+1024;
    const void* geometryTable=arena+1216;
    const std::uint32_t id=0xC4000005u;
    Put<std::uint32_t>(body,0x50,id);
    Put<std::uint32_t>(body,0x54,1);
    body[0x88]=1;
    Put<const void*>(body,0x78,root);
    const float at[]={-258048.f,-100.f,2048.f};
    std::memcpy(body+0x30,at,sizeof at);
    root[hk::kShapeType]=hk::kTypeCompound;
    root[hk::kShapeDispatch]=hk::kDispatchComposite;
    root[hk::kShapeKeyBits]=2;
    Put<std::int32_t>(root,hk::kCompoundCount,2);
    Put<std::int64_t>(root,hk::kCompoundRel,first-(root+hk::kCompoundRel));
    const auto instance=[&](unsigned index,unsigned flags) {
        auto* entry=first+index*hk::kInstanceSize;
        Put<std::uint16_t>(entry,hk::kInstanceFlags,static_cast<std::uint16_t>(flags));
        Put<std::int64_t>(entry,hk::kInstanceShape,leaf-(entry+hk::kInstanceShape));
    };
    instance(0,hk::kInstanceEnabled);
    instance(1,0);
    Put<const void*>(leaf,0x48,geometry);
    Put<const void*>(geometry,0,geometryTable);
    Put<const void*>(geometry,0x18,storage);
    const auto readable=[&](const void* p,std::size_t bytes){
        const auto* a=static_cast<const unsigned char*>(p);
        return a>=arena && a<arena+sizeof arena && bytes<=std::size_t(arena+sizeof arena-a);
    };
    const auto status=[&](const unsigned char* observed){
        return ledger::CheckFloor(body,id,observed,leaf,storage,geometryTable,at,readable);
    };
    Check(At<const void*>(body,0x78)!=leaf && status(root)==Reason::Valid,"resolved area owns its nested field");
    Check(status(leaf)==Reason::Root,"a leaf does not identify its enclosing body");
    instance(0,0);
    Check(status(root)==Reason::Leaf,"disabled shape is not a published floor");
    instance(0,hk::kInstanceEnabled|hk::kInstanceFree);
    Check(status(root)==Reason::Leaf,"retired instance");
    instance(0,hk::kInstanceEnabled);
    instance(1,hk::kInstanceEnabled);
    Check(status(root)==Reason::Leaf,"more than one possible physical tile");
    instance(1,0);
    instance(0,hk::kInstanceEnabled|hk::kInstanceTranslated);
    Put<float>(first,hk::kInstancePos,.054f);
    Check(status(root)==Reason::Transform,"sub-block offset cannot round away near the limit");
    instance(0,hk::kInstanceEnabled);
    Put<const void*>(geometry,0x18,arena+1026);
    Check(status(root)==Reason::Storage,"replaced field storage");
    Put<const void*>(geometry,0x18,storage);
    Put<std::uint32_t>(body,0x50,id^0x01000000u);
    Check(status(root)==Reason::Generation,"another generation in the same slot");
    Put<std::uint32_t>(body,0x50,id);
    Put<float>(body,0x30,at[0]+1024.f);
    Check(status(root)==Reason::Origin,"moved tile cannot answer its prior publication");
    Put<float>(body,0x30,at[0]);
    Put<const void*>(body,0x78,leaf);
    Check(status(leaf)==Reason::Valid,"the same direct field is also a valid root");
    const float park[]={-2560.f,-2400.f,-512.f};
    const float displaced[]={-3584.f,-2400.f,512.f};
    std::vector<std::uint16_t> cold(sw::kSamples*sw::kSamples,117);
    Check(ledger::Parked(park,park,0.,0.,cold.data(),117),"original cold physical slot");
    Check(ledger::Parked(displaced,park,1024.,-1024.,cold.data(),117),"physically shifted cold slot");
    Check(!ledger::Parked(displaced,park,0.,-1024.,cold.data(),117),"unexplained partial displacement");
    Check(!ledger::Parked(at,at,0.,0.,cold.data(),117),"a spawn-height body is no park");
    cold.back()=118;
    Check(!ledger::Parked(park,park,0.,0.,cold.data(),117),"even the last sample must be the untouched underlay");
}
void RouteChecks() {
    namespace route=sw::route;
    using Id=route::Id;
    route::Scratch scratch;
    constexpr sw::BlockKey base{-1,0};
    constexpr Id first=0xb0000001u;
    const auto domain=[](Id id,sw::BlockKey& target) {
        if(id<first || id>first+63)return false;
        target={-1+int((id-first)%4)*1000,0};
        return true;
    };
    const Id initial[]={first+1,first,first+2,first+1};
    unsigned calls=0;
    const auto tie=[&](sw::BlockKey key,const Id* ids,unsigned n,route::Hit& hit) {
        if(++calls==1)Check(key==base,"resolve the launcher first");
        Check((key.x==999 && n==2 && ids[0]==ids[1]) || (key.x!=999 && n==1),"duplicate bodies retained");
        hit={ids[0],0.5f};
        return true;
    };
    const auto tied=route::Closest(initial,4,base,scratch,domain,tie);
    Check(tied.complete && tied.domains==3 && tied.contacts==3 && tied.foreign==2 &&
          tied.closest.id==initial[0] && tied.ties==2 && tied.seen==4 && tied.destination.x==999,
          "earliest native ID on cross-domain exact fraction ties");
    const Id stale[]={first,first+0x1000000u};
    Check(!route::Closest(stale,2,base,scratch,domain,tie).complete && calls==3,
          "resolve every complete generation before a cast");
    Check(!route::Closest(initial,4,base,scratch,domain,[](sw::BlockKey,const Id*,unsigned,route::Hit&){
        return false;
    }).complete,"failed query is incomplete");
    for(const auto invalid:std::array<route::Hit,4>{{{first+48,.15f},{first,-.01f},{first,1.001f},{first,NAN}}})
        Check(!route::Closest(initial,4,base,scratch,domain,[&](sw::BlockKey,const Id*,unsigned,route::Hit& hit){
            hit=invalid;return true;
        }).complete,"foreign shape, invalid or non-finite fraction");
    // Compare to an unsplit first-hit scan. Deliberately include
    // unsorted duplicates, hits on cell edges, misses and exact ties.
    Id seed=77231;
    const auto random=[&](){seed=1664525u*seed+1013904223u;return seed;};
    for(unsigned pass=0;pass<1000;++pass) {
        std::array<Id,128> offered{};
        const unsigned n=1+(random()>>20)%128;
        for(unsigned i=0;i<n;++i)offered[i]=first+(random()>>20)%64;
        std::array<float,64> fractions{};
        for(auto& x:fractions)x=(pass%19==0 ? 2.f : float((random()>>20)%24)/16.f);
        const auto pick=[&](sw::BlockKey,const Id* ids,unsigned count,route::Hit& hit) {
            for(unsigned i=0;i<count;++i) {
                const float t=fractions[ids[i]-first];
                if(t<=1.f && t<hit.fraction)hit={ids[i],t};
            }
            return true;
        };
        route::Hit truth;
        pick(base,offered.data(),n,truth);
        const auto split=route::Closest(offered.data(),n,base,scratch,domain,pick);
        Check(split.complete && split.seen==n && split.closest.id==truth.id && split.closest.fraction==truth.fraction,
              "first impact agrees with native list order");
    }
}
void Run() {
    FloorDelivery();FloorChecks();RouteChecks();
    edits->SetBase(std::make_shared<Terrain>());
    Salvo();DeferredSweeps();Fuzes();Sweep();Homing();IndexAndReach();Truth();BlastDeliveries();ColdArrival();TerrainSweep();Unloaded();
}
} // namespace
} // namespace crew

int main() {
    crew::Run();
    std::printf("streamworld ordnance %d checks, %d failures\n",crew::checks,crew::failures);
    return crew::failures ? 1 : 0;
}
