// A map's own buildings and their voxels (src/voxel_city.h) over memory laid out as the game leaves it: which are known again and which
// are not, what is held and when it is given back, what the stock does beside. Driven by tests/voxel_city_test.py, which bakes the
// file and lays out the map: GAME (a folder with Mods/MAP/VOXEL_STOCK.VXST) TOWN (that map's records and entries).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "voxel_city.h"
#include "voxel_stock_look.h"
#include "building_parts.h"
#include "building_structure_runtime.h"
#include "config.h"
#include "edf_layout.h"
#include "netprobe.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "step_objects_hook.h"
#include "streamworld_props.h"
#include "voxel_stock_look.h"
#include "voxel_world.h"
#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace crew;
using namespace crew::voxel;
using Byte=unsigned char;
namespace {
int failed=0,checks=0;
void Check(bool ok,const char* what) { ++checks;if(!ok){++failed;std::printf("FAIL %s\n",what);} }
std::vector<std::string> said;
Config config;
bool session=false,host=true;
std::map<BuildingKey,Placement> in;
std::vector<BuildingKey> out;
std::set<const void*> holds;
std::vector<const void*> linked,felled;
std::vector<int> obstacles;
std::vector<const Byte*> dropped;
struct Wrapper { alignas(16) Byte at[0x108]{}; };
std::vector<std::unique_ptr<Wrapper>> wrappers;
alignas(16) Byte context[0x60]{},physics[0x60]{},bodies[64*0xB0]{};
// A body at that place of the world's list, with that serial number; the record's wrapper has it, or (`stale`) had the one before it there.
void Embody(Byte* record,std::uint32_t place,std::uint32_t serial,bool stale) {
    Put<const Byte*>(context,0x58,physics);Put<const Byte*>(physics,0x38,bodies);Put<std::uint32_t>(physics,0x40,64);
    Put<std::uint32_t>(bodies+place*0xB0,0x50,serial<<24|place);Put<std::uint32_t>(bodies+place*0xB0,0x54,1);
    wrappers.push_back(std::make_unique<Wrapper>());
    Put<std::uint32_t>(wrappers.back()->at,0xF0,(stale ? serial-1 : serial)<<24|place);Put<const Byte*>(wrappers.back()->at,0x100,context);
    Put<const Byte*>(record,0x98,wrappers.back()->at);
}
std::set<const Byte*> bodied;                   // the records whose body is in the world
std::uintptr_t __fastcall Bodied(const Byte* record) { return 0x7FF600000000u|(bodied.count(record)!=0 ? 1u : 0u); }       // 0x17E7A0: al alone
struct Ctrl { void** table;std::int32_t uses,weak; };
struct Ref { Byte* object;Ctrl* ctrl; };
int freed=0;
bool world=true;                                // the scene's physics world is there
int orphans=0;                                  // Structures whose end came after it: the stock's destructor asks it (EDF+0x17E734)
std::vector<Ref*> scene;                        // what the scene's own lists hold
int Said(const char* what) { int n=0;for(const auto& s:said)n+=s.find(what)!=std::string::npos;return n; }

static_assert(offsetof(Ctrl,uses)==8 && offsetof(Ctrl,weak)==0xC);
void __fastcall Destroy(Byte*) { ++freed;orphans+=!world; }
void __fastcall Delete(Byte*) {}
void* ctrlTable[2]={reinterpret_cast<void*>(&Destroy),reinterpret_cast<void*>(&Delete)};
Ref* __fastcall Strong(Ref* o,const Ref* slot) {        // 0x113A70
    *o={};
    if(slot->ctrl && slot->ctrl->uses>0){++slot->ctrl->uses;*o=*slot;}
    return o;
}
void __fastcall Teardown(void*) {               // 0x11956C0: the lists first, then both worlds
    for(Ref* r:scene)if(r->ctrl!=nullptr){Ctrl* const c=r->ctrl;*r={};if(--c->uses==0)Destroy(nullptr);}
    world=false;
}
void __fastcall Linked(Byte* o,Byte* gdi) { linked.push_back(o);Check(At<std::uint16_t>(gdi,0x60)==0 || At<std::uint16_t>(gdi,0x60)==4,"a damage info"); }
void __fastcall Obstacle(Byte* nav,int record,bool) { Check(nav==image+0x100,"the map's own");obstacles.push_back(record); }

struct House {
    std::uint32_t record=0,start=0;
    std::vector<Byte> raw;
    alignas(16) Byte placed[32]{},object[0x200]{},preload[0x340]{};
    std::vector<Byte> parts;
    Ctrl ctrl{ctrlTable,1,1};
    Byte* Entry() { return raw.data()+start; }
    std::uint32_t Count() { return At<std::uint32_t>(Entry(),8); }
    Byte* Part(std::uint32_t i) { Byte* const at=Entry()+At<std::int32_t>(Entry(),4)+4*i;return at+At<std::int32_t>(at,0); }
    std::uint32_t Signs() { const auto to=At<std::int32_t>(Entry(),0x18);return to!=0 ? At<std::uint32_t>(Entry(),to+4) : 0; }
    std::uint32_t All() { return Count()+Signs(); }
    Byte* Sign(std::uint32_t i) { Byte* const head=Entry()+At<std::int32_t>(Entry(),0x18);Byte* const at=head+At<std::int32_t>(head,0)+4*i;return at+At<std::int32_t>(at,0); }
    void Lay() {
        parts.assign((All()+1)*0x120,0);
        Put<const Byte*>(object,0,image+0x176B818);Put<const Byte*>(object,0x190,preload);
        Put<const Byte*>(object,0x1B8,Entry());Put<const Byte*>(object,0x1C0,placed);Put<std::uint32_t>(object,0x1A8,record);
        for(int i=0;i<4;++i)Put<float>(object,0x60+20*i,1.0f);
        Put<float>(object,0x90,static_cast<float>(record)*100);
        Put<const Byte*>(preload,0x18,Entry());Put<std::uint32_t>(preload,0x3C,record);
        Put<const Byte*>(preload,0x300,parts.data());Put<const Byte*>(preload,0x310,parts.data());Put<std::uint64_t>(preload,0x320,All()+1);
        for(std::uint32_t i=0;i<All();++i){Put<const Byte*>(parts.data()+(i+1)*0x120,0x110,i<Count() ? Part(i) : Sign(i-Count()));Put<std::int32_t>(parts.data()+(i+1)*0x120,0x118,static_cast<std::int32_t>(i));}
    }
};
struct Town final : World {                     // of GameWorld, Player
    void Frame() noexcept override {}
    bool Host() const noexcept override { return true; }
    void Ground(float,GroundPoint* p,std::size_t n) noexcept override { for(std::size_t i=0;i<n;++i)p[i].is=crew::GroundKnown::nowhere; }
    bool Floor(float,float,float,float,float*) noexcept override { return false; }
    void Near(const float[3],const float[3],std::vector<Somebody>*) override {}
    bool Look(const Placement&,BodyLook*,std::string*) noexcept override { return false; }
    void Shed(const Placement&,std::uint32_t) noexcept override {}
    bool Invincible(const Placement&) const noexcept override { return false; }
    void Struck(BuildingKey,const float[3],float,float) noexcept override {}
    void Changed(const float[3],const float[3]) noexcept override {}
    void Gone(const Placement&) noexcept override {}
    void Fell(const Placement&) noexcept override {}
    void Nothing(BuildingKey) noexcept override {}
    bool Destroyed(const Placement&) const noexcept override { return false; }
    float Player(const float at[3]) const noexcept override { return at[0]; }
    bool Site(BuildingKey,Placement*) noexcept override { return false; }
    void Say(const std::string&) noexcept override {}
};
void Jump(std::size_t at,void* to) {
    const Byte jump[6]={0xFF,0x25,0,0,0,0};
    std::memcpy(image+at,jump,6);std::memcpy(image+at+6,&to,8);
}
}  // namespace

namespace crew {
unsigned char* image=nullptr;
void Log(const char* format,...) noexcept {
    char line[600];
    va_list a;va_start(a,format);vsnprintf(line,sizeof line,format,a);va_end(a);
    said.push_back(line);
}
const Config& Cfg() noexcept { return config; }
bool InSession() noexcept { return session; }
bool OnlineHostOnly() noexcept { return host; }
void StreamWorldPropFell(unsigned char* object,const float[3]) noexcept { felled.push_back(object); }
void DropBuildingPart(unsigned char*,unsigned char* record) noexcept { dropped.push_back(record);bodied.erase(record); }
bool ObjectUpdateWorkersReady() noexcept { return false; }
void ReloadConfigIfChanged() noexcept {}
void BodyQualityFrame() noexcept {}
namespace voxel {
void VoxelBuildingsWorldOver() noexcept { CityClear(); }        // voxel_runtime.cpp's Clear, of which this is what holds the stock's
bool fracturePack=true;
bool HasFracturePack() noexcept { return fracturePack; }
World& GameWorld() noexcept { static Town t;return t; }
void BuildingIn(const Placement& p) noexcept { in[p.building]=p; }
void BuildingOut(BuildingKey k,bool) noexcept { in.erase(k);out.push_back(k); }
bool VoxelHolds(const void* o) noexcept { return holds.count(o)!=0; }
bool VoxelStands(BuildingKey) noexcept { return false; }
}
}

int wmain(int argc,wchar_t** argv) {
    if(argc<3)return 2;
    image=static_cast<Byte*>(VirtualAlloc(nullptr,0x20C0000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    if(image==nullptr)return 2;
    Jump(0x17E7A0,reinterpret_cast<void*>(&Bodied));Jump(0x113A70,reinterpret_cast<void*>(&Strong));Jump(0x1278F0,reinterpret_cast<void*>(&Linked));Jump(0xEC160,reinterpret_cast<void*>(&Obstacle));
    Put<Byte*>(image,0x20B2AB8,image+0x100);
    std::vector<std::unique_ptr<House>> town;
    {
        std::ifstream f(argv[2],std::ios::binary);
        std::uint32_t head[3];
        while(f.read(reinterpret_cast<char*>(head),12)) {
            auto h=std::make_unique<House>();
            h->record=head[0];h->start=head[1];h->raw.resize(head[2]);
            f.read(reinterpret_cast<char*>(h->placed),32);f.read(reinterpret_cast<char*>(h->raw.data()),head[2]);
            town.push_back(std::move(h));
        }
    }
    Check(town.size()==6,"the map");
    if(failed)return 1;
    // As the driver has them: 0 and 3 are baked; 6 has no voxels; 9 is another building than was baked; 12 comes late; 15 is not split.
    House &a=*town[0],&b=*town[1],&none=*town[2],&other=*town[3],&late=*town[4],&whole=*town[5];
    config.voxelBuildings=true;

    // ---- Its Preloads ----
    CityLoading(L"TOWN");
    Check(CityWants(0).count==0,"nothing is split where voxel buildings are not installed");
    CityOn((std::wstring(argv[1])+L"\\nowhere").c_str());CityLoading(L"TOWN");
    Check(CityWants(0).count==0 && Said("no file")==1,"nor without the installer's file, and it is said");
    CityOn(argv[1]);CityLoading(L"TOWN");
    fracturePack=false;
    CityLoading(L"TOWN");
    Check(!CityWants(0).count && Said("keep authored collision")==1,"a missing fracture material cannot split stock collision");
    fracturePack=true;
    CityLoading(L"TOWN");
    const CityModes modes=CityWants(0);
    Check(modes.count==a.Count() && modes.first[1]==1 && modes.first[2]==2,"each part's own mode, as the map has it");
    Check(CityWants(6).count==0 && CityWants(1).count==0,"not for one without voxels, nor one that is no building of theirs");
    config.voxelBuildings=false;
    Check(CityWants(0).count==0,"nor where they are off");
    session=true;host=false;
    Check(CityWants(0).count!=0,"but on a guest: it is the host's to say, later");
    session=false;host=true;config.voxelBuildings=true;
    for(auto& h:town) {
        h->Lay();
        const CityModes m=CityWants(h->record);
        for(std::uint32_t i=0;i<m.count;++i)Put<std::uint16_t>(h->Part(i),0,buildingdata::BodyMode(m.first[i],h.get()!=&whole));
    }

    // ---- Its buildings ----
    double now=0;
    const auto run=[&](int n) { for(int i=0;i<n;++i){now+=1.0/60;CityTick(now);CityAfter();} };
    run(5);
    Check(in.empty(),"no map yet");
    std::vector<Ref> refs(40);
    Byte mgr[0x200]{};
    Put<const Ref*>(mgr,0x140,refs.data());Put<std::uint64_t>(mgr,0x150,refs.size());
    Put<Byte*>(image,0x20B2990,mgr);
    for(House* h:{&a,&b,&none,&other,&whole})refs[h->record]={h->object,&h->ctrl};
    run(90);
    Check(in.size()==2 && in.count(CityKey(0)) && in.count(CityKey(3)),"the two that are what was baked");
    Check(a.ctrl.uses==2 && b.ctrl.uses==2,"held");
    Check(none.ctrl.uses==1 && other.ctrl.uses==1 && whole.ctrl.uses==1,"the others are not");
    Check(Said("record=6 stays the stock's: it has no voxels")==1 && Said("record=9 stays the stock's: another building stands there")==1 &&
          Said("record=15 stays the stock's: its parts have no bodies of their own")==1,"each said once, with the reason");
    const Placement p=in[CityKey(3)];
    Check(p.object==b.object && p.renderObject==b.preload+0xC0 && p.record==3 && p.pose.position[0]==300 && p.pose.rotation[3]==1 && !p.frail,"what is told of it");
    Check(p.origin && !p.origin->Same(*in[CityKey(0)].origin) && p.origin->Where().high[1]>5 && p.origin->Where().low[0]<p.origin->Where().high[0],"with a box of its own");
    Placement at;
    Check(CitySite(CityKey(3),&at) && at.origin==p.origin && at.pose.position[0]==300 && !CitySite(CityKey(6),&at),"where it stands, for one that asks");
    refs[late.record]={late.object,&late.ctrl};
    run(90);
    Check(in.size()==3 && in.count(CityKey(12)),"one that comes later is found when it is there");
    Check(Said("stays the stock's")==3,"and nothing is said again");

    // ---- What it is made of ----
    std::string why;
    Readback r=Readback::waiting;
    for(int i=0;i<60000 && (r=p.origin->Ask(&why))==Readback::waiting;++i)Sleep(1);
    Check(r==Readback::ready && p.origin->Ask(&why)==Readback::ready,"its cells, made on another thread");
    const auto source=p.origin->Take();
    Grid g;
    Check(source(&g,&why) && !g.cells.empty() && g.forms && g.origin.y==p.origin->Where().bottom,"whole, with what each cell holds");
    const auto parts=p.origin->Parts();
    Check(parts && parts->own.size()+parts->rest.size()==b.All() && !parts->rest.empty() && parts->rest[0].cells==Holding(g,parts->rest[0]) && parts->rest[0].cells>0,"and its parts, the grid's and the others");
    Check(p.origin->Ask(&why)!=Readback::refused && CitySaid().find("city=3/6")!=std::string::npos,"for the next time too");
    // The signs of the entry's other list (0x156E40) are the building's others like any: numbered after the parts.
    Check(b.Signs()==2 && parts->rest.size()>=2 && parts->rest[parts->rest.size()-2].part==b.Count() && parts->rest.back().part==b.Count()+1,"its signs too");
    Check(parts->rest[parts->rest.size()-2].cells>0,"and what holds a sign is known");
    std::vector<stock::Item> drawn;
    Check(stock::OthersItems(b.preload,parts.get(),&drawn) && std::count_if(drawn.begin(),drawn.end(),[](const stock::Item& i) { return i.group==1; })==2,"and drawn on");
    for(std::uint32_t i=0;i<=b.All();++i){bodied.insert(b.parts.data()+i*0x120);Embody(b.parts.data()+i*0x120,i,2,false);}
    CityShed(p,parts->rest[0].part);
    Check(dropped.size()==1 && dropped[0]==b.parts.data()+(parts->rest[0].part+1)*0x120,"one that comes down is its very record's");
    CityShed(p,b.Count());
    Check(dropped.size()==2 && dropped[1]==b.parts.data()+(b.Count()+1)*0x120,"a sign's as well");
    CityShed(p,World::kEveryPart);
    Check(dropped.size()==b.All()+1 && bodied.empty() && Said("a part nothing told of still stood")==static_cast<int>(b.All())-1,"with the last of them all that still stands goes, its root's too");
    CityShed(p,World::kEveryPart);
    Check(dropped.size()==b.All()+1,"once");
    bodied.insert(b.parts.data()+0x120);Embody(b.parts.data()+0x120,1,3,true);
    CityShed(p,World::kEveryPart);
    Check(dropped.size()==b.All()+1,"nor one whose place in the world's list is another body's by now");
    bodied.clear();

    // ---- What the stock does beside ----
    holds={a.object,b.object};
    a.object[0x188]=1;
    CityGone(in[CityKey(0)]);
    Check(linked.empty(),"not in the middle of the yard's frame");
    run(2);
    Check(linked.size()==1 && linked[0]==a.object && obstacles==std::vector<int>{0} && in.count(CityKey(0)) && a.ctrl.uses==2,"what is linked to it falls, its obstacle goes, and it stays for what is left of it");
    CityFell(in[CityKey(3)]);run(1);
    Check(felled.size()==1 && felled[0]==b.object && obstacles==std::vector<int>({0,3}),"the stock's own collapse");
    holds={a.object};                           // the stock's again
    b.object[0x188]=1;run(1);
    Check(out==std::vector<BuildingKey>{CityKey(3)} && b.ctrl.uses==1,"one the stock felled is let go");
    --late.ctrl.uses;                           // the scene's own
    run(1);
    Check(out.size()==2 && freed==1 && late.ctrl.uses==0,"nor does one stay that only this holds");
    --a.ctrl.uses;run(5);
    Check(a.ctrl.uses==1 && in.count(CityKey(0)),"but for what stands there still of ours");
    CityClear();
    Check(a.ctrl.uses==0 && freed==2,"till the mission is over");
    Check(!CitySite(CityKey(0),&at) && CitySaid().empty(),"then nothing is known of it");

    // ---- The world's end, by every way there is to it ----
    constexpr unsigned kWays[]={0x9B9F9,0x9BC3B,0x9D2D3,0x9E5BE,0x9E832,0x9EA82,0x9EB96,0x1B9947,0x1DDEFE,0x1DF10E,0x1F699B,0x21020C,0x2104E2,
                                0x214FBB,0x220B8B,0x222C89,0x22487D,0x2268C0,0x6B4778,0x6B48B8,0x70FE44,0x1192E37,0x1193417,0x11A312E,0x11D986B};
    const auto call=[&](unsigned site,unsigned target,Byte op) {
        const auto rel=static_cast<std::int32_t>(target)-static_cast<std::int32_t>(site+5);
        const Byte before[]={0x48,0x83,0xEC,0x28},after[]={0x48,0x83,0xC4,0x28,0xC3};
        std::memcpy(image+site-4,before,4);image[site]=op;std::memcpy(image+site+1,&rel,4);std::memcpy(image+site+5,after,5);
    };
    Jump(0x11956C0,reinterpret_cast<void*>(&Teardown));
    for(const unsigned w:kWays)call(w,0x11956C0,w==0x22487D ? 0xE9 : 0xE8);
    for(const unsigned w:{0x1198F71u,0x11959F8u,0x1196A0Du})call(w,0x1197680,0xE8);
    image[kWays[3]]=0x90;
    Check(!InstallStepObjects() && !TeardownsHooked(),"a way that is not known: it is said");
    image[kWays[3]]=0xE8;
    Check(InstallStepObjects() && TeardownsHooked(),"all of them are");
    for(const unsigned w:kWays) {
        holds.clear();in.clear();out.clear();scene.clear();
        world=true;freed=orphans=0;
        for(House* h:{&a,&b,&late}) {
            h->ctrl.uses=1;h->object[0x188]=0;refs[h->record]={h->object,&h->ctrl};
            scene.push_back(&refs[h->record]);
        }
        run(90);
        Check(in.size()==3 && a.ctrl.uses==2,"a mission more");
        // One came down whole, one has a hole, one is as it was.
        holds={a.object,b.object};a.object[0x188]=1;
        CityGone(in[CityKey(0)]);
        run(2);
        refs[0]={};--a.ctrl.uses;               // the stock has let that one go: it is there for ours alone
        Check(a.ctrl.uses==1 && b.ctrl.uses==2,"held for what stands and lies there");
        const Byte* const at_=image+(image[w]==0xE9 ? w : w-4);
        reinterpret_cast<void(__fastcall*)(void*)>(const_cast<Byte*>(at_))(nullptr);
        Check(!world && freed==3 && orphans==0,"each ends while its world is there");
        CityClear();                            // the scene's group, the game's own end: later, and nothing is left for them
        Check(freed==3 && orphans==0 && a.ctrl.uses==0 && b.ctrl.uses==0 && late.ctrl.uses==0,"once");
    }
    in.clear();world=true;

    // ---- Another map ----
    CityLoading(L"ELSEWHERE");
    Check(CityWants(0).count==0,"a map without any");
    said.clear();run(5);
    Check(in.empty() && said.empty(),"is left alone");
    CityLoading(L"TOWN");
    Check(CityWants(0).count==modes.count,"the first again");
    std::printf("voxel_city: %d checks, %d failed\n",checks,failed);
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(),failed ? 1u : 0u);              // the makers' threads are the plugin's: never joined
    return 1;
}
