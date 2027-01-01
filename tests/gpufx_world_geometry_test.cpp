// No game, files, DXR device or physics engine needed. The projection
// consumes DSTR parts, independent draw/body bits and the current rigids.
#include "gpufx/gpufx_world_geometry.h"
#include "gpufx/gpufx_world_actors.h"
#include "gpufx/gpufx_rays_actors.h"
#include "gpufx/gpufx_rays_residency.h"
#include "gpufx/gpufx_stream_ground.h"
#include "gpufx/gpufx_world_mesh.h"
#include "gpufx_detail_fixture.h"
#include "gpufx/gpufx_boundary.h"
#include "map_wind_runtime.h"
#include "terrain_destruct_logic.h"
#include <atomic>
#include <mutex>
#include <cstdio>
#include <limits>
#include <vector>
#include <array>
#include <unordered_set>

// Exercise production parsing, capture limits, name binding and teardown
// against small synthetic CPU mesh records. No process memory is read.
namespace crew {
bool gpufx::worldgeo::ListName(const wchar_t* text,wchar_t (&key)[128]) noexcept {return NormalizeName(text,key);}
namespace {
constexpr std::size_t kMdbHeader=0x28;
std::array<unsigned char,40000> bytes{};
std::size_t readableBytes=148;
void (*duringCopy)()=nullptr;
int overlapHandle=0;
template<class T> T Rd(const unsigned char* data,std::size_t offset) {
    T v;std::memcpy(&v,data+offset,sizeof(v));return v;
}
bool Readable(const void* p,std::size_t n) {
    if(duringCopy && p==bytes.data()+40) {
        auto hook=duringCopy;
        duringCopy=nullptr;
        hook();
    }
    const auto at=reinterpret_cast<std::uintptr_t>(p);
    const auto start=reinterpret_cast<std::uintptr_t>(bytes.data());
    return at>=start && n<=readableBytes && at-start<=readableBytes-n;
}
struct Options {bool debug=false;};
Options Cfg(){return {};}
std::shared_ptr<terraindig::Destruct> observed;
std::shared_ptr<const terraindig::Destruct> CurrentDestruct() noexcept {return observed;}
void Log(const char*,...) {}
double timeMs=1;
double NowMs() {return timeMs;}
#include "gpufx/gpufx_world_cache.inc"
}
}

namespace crew::windflow::runtime {
WindowMode WindowProbeMode() noexcept {return WindowMode::off;}
std::shared_ptr<WindowProbe> ObserveWindow(const WindowProbe*,const Jet*) {return {};}
void View(const float* eye,unsigned slot,Environment& out) noexcept {
    auto& w=out.windows[slot];
    w.jets.resize(1);
    std::memcpy(w.jets[0].center,eye,sizeof(w.jets[0].center));
    w.jets[0].normal[2]=1.f;
    w.jets[0].halfWidth=w.jets[0].halfHeight=1.f;
}
}
// Exercise the production split-view collector under real calls to Step,
// substituting only two synthetic actors and their static scene.
namespace crew::gpufx {
void worldgeo::CollectActors(const float* eye,Actors& out) {
    rays::Actor item{};std::memcpy(item.centre,eye,sizeof(item.centre));out.push_back(item);
}
void worldgeo::Append(const float* eye,const std::shared_ptr<Mesh>& base,Details& details) noexcept {
    details.reset();
    rays::Triangle item{};std::memcpy(item.a,eye,sizeof(item.a));base->push_back(item);
}
namespace fixture {
struct Player {const void* control;float position[3];};
namespace edf {
constexpr std::size_t kSelfCtrl=offsetof(Player,control),kPosition=offsetof(Player,position);
}
std::atomic<bool> optAir{true};
Player primaryActor{},secondActor{};
bool primaryHere=true,secondHere=true;
unsigned char* PlayerHuman() {return primaryHere ? reinterpret_cast<unsigned char*>(&primaryActor) : nullptr;}
bool ListenerPosition(float* pos) {
    if(!primaryHere)return false;
    std::memcpy(pos,primaryActor.position,sizeof(primaryActor.position));return true;
}
int LocalPlayers(unsigned char** players,int) {
    players[0]=PlayerHuman();players[1]=reinterpret_cast<unsigned char*>(&secondActor);return secondHere ? 2 : 1;
}
bool Readable(const void* p,std::size_t n) {return p && n<=sizeof(Player);}
template<class T> T At(const unsigned char* p,std::size_t off) {T v;std::memcpy(&v,p+off,sizeof(v));return v;}
void AddOffset(float* pos,const float* delta) {for(int i=0;i<3;++i)pos[i]+=delta[i];}
bool MapRayReady() {return false;}
float MapFixedRayNormal(const float*,const float*,float*,float*) {return -1;}
wind::Vec FlightWind(const float* p) noexcept {return {p[0]*.01f,0.f,1.f};}
#include "gpufx/local_atmosphere.inc"
}
}

namespace {
using namespace crew::gpufx::worldgeo;
int checks=0,failures=0;
#define CHECK(x) do {++checks;if(!(x)){std::printf("FAIL line %d: %s\n",__LINE__,#x);++failures;}} while(false)
constexpr float bad=std::numeric_limits<float>::quiet_NaN();
buildingdata::Part Panel(float x=0) {
    return {{x-3,0,-.12f},{x+3,4,.12f},{x,2,0},5.f,1};
}
bool Close(float a,float b) {return std::fabs(a-b)<.0005f;}
using Bounds=std::array<Vec3,2>;
Bounds Box(const Mesh& m) {
    Vec3 low{1.e20f,1.e20f,1.e20f},high{-1.e20f,-1.e20f,-1.e20f};
    for(auto& t:m)for(const auto* p:{t.a,t.b,t.c}) {
        low.x=(std::min)(low.x,p[0]);low.y=(std::min)(low.y,p[1]);low.z=(std::min)(low.z,p[2]);
        high.x=(std::max)(high.x,p[0]);high.y=(std::max)(high.y,p[1]);high.z=(std::max)(high.z,p[2]);
    }
    return {low,high};
}
void Parts() {
    CHECK(LivePart(false,true,true));
    CHECK(!LivePart(true,true,true));      // decal without structural support
    CHECK(!LivePart(false,true,false));    // erased body, draw still in flight
    CHECK(!LivePart(false,false,true));    // hidden but collision lingers
    CHECK(!LivePart(false,false,false));
    CHECK(SolidPanel(Panel()));
    auto hollow=Panel();
    hollow.lo[2]=-10;hollow.hi[2]=10;
    CHECK(!SolidPanel(hollow));             // never close the whole apartment
    auto rail=Panel();rail.hi[1]=.2f;
    CHECK(!SolidPanel(rail));
    auto malformed=Panel();
    malformed.mass=bad;
    CHECK(!SolidPanel(malformed));
    malformed=Panel();malformed.hi[2]=bad;
    CHECK(!SolidPanel(malformed));
    const Vec3 eye{};
    const Placement p{{80,2,5},buildingmotion::Orientation({0,1.570796327f,0})};
    Mesh out;
    CHECK(AppendPart(Panel(),p,nullptr,eye,out,12));
    const auto bounds=Box(out);
    CHECK(Close(bounds[0].x,80-.12f*.988f) && Close(bounds[1].x,80+.12f*.988f));
    CHECK(Close(bounds[0].y,4-2*.988f) && Close(bounds[1].y,4+2*.988f));
    CHECK(Close(bounds[0].z,5-3*.988f) && Close(bounds[1].z,5+3*.988f));
    for(const auto& t:out) {
        const Vec3 a=Point(t.a),b=Point(t.b),c=Point(t.c);
        const Vec3 normal=Cross(b-a,c-a);
        CHECK(Dot(normal,a-Vec3{80,4,5})>0);
    }
    CHECK(!AppendPart(Panel(),p,nullptr,eye,out,23) && out.size()==12);
    CHECK(!AppendPart(Panel(),p,nullptr,{80,3,5},out,24));
    CHECK(!AppendPart(Panel(),p,nullptr,{2000,3,5},out,24));
    CHECK(!AppendPart(Panel(),{{0,0,bad},p.axes},nullptr,eye,out,24));
    auto move=RigidMove{{80,4,5},{20,10,20},buildingmotion::Attitude({0,-1.570796327f,0})};
    out.clear();
    CHECK(AppendPart(Panel(),p,&move,eye,out,12));
    const auto after=Box(out);
    CHECK(Close(after[0].x,20-3*.988f) && Close(after[1].x,20+3*.988f));
    CHECK(Close(after[0].z,20-.12f*.988f) && Close(after[1].z,20+.12f*.988f));
    out.resize(crew::gpufx::rays::kMaxExtra-5);
    CHECK(!AppendPart(Panel(),p,nullptr,eye,out,100000));
    CHECK(out.size()==crew::gpufx::rays::kMaxExtra-5);
}
void Lifecycle() {
    Mesh out;
    buildingdata::Model model;
    model.parts={Panel(),Panel(10.f),Panel(20.f),Panel(30.f)};
    model.visualOnly={0,0,1,0};
    const Placement p{{40,1,2},buildingmotion::Orientation({})};
    const auto pose=[](unsigned k,RigidMove& m){
        if(k!=1)return false;
        m.to={0,0,10};return true;
    };
    AppendBuilding({},p,model,3,{1,1,1,1},{1,1,1,1},pose,out,60);
    CHECK(out.size()==24);   // upper storey omitted at rebuild, fixture invisible
    CHECK(Box(out)[1].z<3.f);
    out.clear();
    AppendBuilding({},p,model,4,{1,1,1,1},{1,0,1,0},pose,out,60);
    CHECK(out.size()==24 && Box(out)[1].z>11.f && Box(out)[1].x<54.f);
    out.clear();
    AppendBuilding({},p,model,4,{0,0,0,0},{1,0,0,0},pose,out,60);
    CHECK(out.empty());
    AppendBuilding({},p,model,4,{1,1,1,1},{1,1,1,1},pose,out,60);
    CHECK(out.size()==36 && Box(out)[1].x>72.f);
    out.clear();
    AppendBuilding({},p,model,4,{1},{1,1,1,1},pose,out,60);
    CHECK(out.empty());
    AppendBuilding({},p,model,4,{1,1,1,1},{1,1,1,1},pose,out,23);
    CHECK(out.size()==12);
}
void Selection() {
    Candidates candidates;
    candidates.Offer(300,bad);
    candidates.Offer(400,-1.f);
    candidates.Offer(500,kReach*kReach+1);
    CHECK(candidates.count==0);
    for(unsigned i=100;i>0;--i)candidates.Offer(i,float(i/2));
    candidates.Order();
    CHECK(candidates.count==kCandidates);
    for(unsigned i=0;i<candidates.count;++i)CHECK(candidates.rows[i].record==i+1);
    using crew::gpufx::rays::kMaxExtra;
    CHECK(CandidateBudget(kMaxExtra)==0 && CandidateBudget(kMaxExtra+1)==0 && ExtraRoom(kMaxExtra+42)==0);
    CHECK(PartBudget(kMaxExtra-kBuildingFloor)==kParts);
    CHECK(NativeGroundBudget(kMaxExtra-kBuildingFloor-kGround)==kGround);
    CHECK(NativeGroundBudget(0)>kGround && CandidateBudget(0)>kCandidates);
    Candidates roomy(CandidateBudget(0)),exhausted(0);
    for(unsigned i=1;i<200;++i) {
        roomy.Offer(i,600.f*600.f);exhausted.Offer(i,0.f);
    }
    roomy.Order();
    CHECK(!exhausted.count && roomy.count==kRootCeiling && roomy.rows[0].record==1);
    CHECK(roomy.offered==199 && roomy.offered>roomy.count);
    CHECK(roomy.rows[roomy.count-1].record==kRootCeiling);
}
void Ownership() {
    std::unordered_map<unsigned,std::size_t> slots;
    ObserveSlot(slots,7,2,true);
    CHECK(slots.size()==1 && slots.at(7)==2);
    ObserveSlot(slots,7,2,false);
    CHECK(slots.empty());  // cannot evict a live candidate from the nearest 24
    ObserveSlot(slots,7,5,true);
    ObserveSlot(slots,7,2,false);
    CHECK(slots.size()==1 && slots.at(7)==5); // demolished slot scanned after its replacement
    ObserveSlot(slots,7,5,false);
    ObserveSlot(slots,7,5,true);
    CHECK(slots.at(7)==5);
    int primary=0,secondary=0,first=0,second=0,nextLife=0;
    const Focus a{&primary,&first},b{&secondary,&second},respawned{&secondary,&nextLife};
    const Vec3 old{2000,12,-4},now{2001,12,-3},shift{-2000,0,-1000};
    CHECK(!a.Changed(a,old,now));
    CHECK(a.Changed(b,old,old));
    CHECK(b.Changed(respawned,old,old));
    CHECK(b.Changed(b,old,old+Vec3{17,0,0}));
    CHECK(b.Changed(b,old,old+Vec3{12,0,12}));
    CHECK(!b.Changed(b,old+shift,now+shift)); // origin moves both samples
    CHECK(a.Changed({},old,old) && b.Changed(b,old,{bad,1,0}));
}
void SplitViews() {
    using namespace crew::gpufx::fixture;
    int owner1=0,owner2=0,newOwner=0;
    primaryActor={&owner1,{0,0,0}};secondActor={&owner2,{3,0,0}};
    localWeather=std::make_unique<LocalWeather>();
    auto& w=*localWeather;
    CHECK(LocalWeather::ReserveTriangles(0)==1024);
    CHECK(LocalWeather::ReserveTriangles(19196)==21595);
    CHECK(LocalWeather::ReserveTriangles(32000)==crew::gpufx::rays::kMaxExtra);
    w.Step(1.f,true);
    CHECK(w.count==1 && w.nearField[0].geometry && !w.nearField[1].geometry);
    const auto first=w.nearField[0].geometry;
    const auto firstPose=w.nearField[0].actors;
    CHECK(firstPose && firstPose->size()==1 && firstPose->front().centre[0]==0);
    secondActor.position[0]=80;
    w.Step(1.01f,true);
    CHECK(w.count==2 && w.nearField[0].geometry==first && w.nearField[1].geometry);
    const auto second=w.nearField[1].geometry;
    CHECK(w.nearField[0].actors!=firstPose && w.nearField[1].actors->front().centre[0]==80.f);
    CHECK(second && second->front().a[0]==80.f);
    secondActor.position[0]=200;
    w.Step(1.02f,true);
    CHECK(w.ambient.windows[0].jets.size()==1 && w.ambient.windows[1].jets.size()==1);
    CHECK(w.ambient.windows[0].jets[0].center[0]==0.f && w.ambient.windows[1].jets[0].center[0]==200.f);
    CHECK(w.nearField[1].geometry!=second && w.nearField[1].geometry->front().a[0]==200.f);
    CHECK(second->front().a[0]==80.f && w.nearField[0].geometry==first);
    CHECK(DistanceToEither(secondActor.position,primaryActor.position)==0.f);
    const auto beforeSpawn=w.nearField[1].geometry;
    secondActor.control=&newOwner;
    w.Step(1.03f,true);
    CHECK(w.nearField[1].geometry!=beforeSpawn);
    const float delta[]={-100,0,25};
    w.MoveOrigin(delta);AddOffset(primaryActor.position,delta);AddOffset(secondActor.position,delta);
    CHECK(!w.nearField[0].geometry && !w.nearField[1].geometry);
    CHECK(!w.nearField[0].actors && !w.nearField[1].actors);
    CHECK(w.ambient.windows[0].jets[0].center[0]==-100.f && w.ambient.windows[1].jets[0].center[0]==100.f);
    w.Step(1.04f,true);
    CHECK(w.nearField[0].geometry->front().a[0]==-100.f && w.nearField[1].geometry->front().a[0]==100.f);
    publishedWeather.Publish(&w);
    CHECK(publishedWeather.count==2 && publishedWeather.mesh[1] && publishedWeather.actors[1]);
    publishedWeather.MoveOrigin(delta);
    CHECK(!publishedWeather.actors[0] && !publishedWeather.actors[1]);
    CHECK(!publishedWeather.mesh[0] && !publishedWeather.mesh[1]);
    publishedWeather.Publish(&w);
    const auto inFlightMesh=publishedWeather.mesh[1];
    const auto inFlightPose=publishedWeather.actors[1];
    secondHere=false;w.Step(1.05f,true);
    publishedWeather.Publish(&w);
    CHECK(publishedWeather.count==1 && !publishedWeather.mesh[1] && !publishedWeather.actors[1]);
    CHECK(inFlightMesh.use_count()==1 && inFlightMesh->front().a[0]==100.f);
    CHECK(inFlightPose.use_count()==1 && inFlightPose->front().centre[0]==100.f);
    CHECK(!w.ambient.windows[1].jets.size());
    CHECK(!w.nearField[1].actors);
    CHECK(w.count==1 && !w.nearField[1].geometry && !w.nearField[1].focus.human);
    primaryHere=false;w.Step(1.06f,true);
    CHECK(!w.ambient.windows[0].jets.size() && !w.ambient.grid);
    CHECK(!w.count && !w.nearField[0].geometry && !w.nearField[0].focus.human);
    publishedWeather.Publish(&w);
    CHECK(!publishedWeather.count && !publishedWeather.mesh[0] && !publishedWeather.actors[0]);
    localWeather.reset();
    publishedWeather.Publish(nullptr);
    CHECK(!publishedWeather.count);
}
void ActorsTest() {
    using crew::gpufx::rays::Actor;
    using crew::gpufx::rays::kRankedInstances;
    PoseSelection select{};
    Actors result;
    float world[]{0.f,0.f,1.f,0.f,0.f,2.f,0.f,0.f,-1.f,0.f,0.f,0.f,40.f,12.f,32.f,1.f};
    float half[]{1.f,2.f,3.f},centre[]{1.f,2.f,3.f};
    CHECK(select.Bone({0,0,0},{40,12,32},1,world,half,centre));
    select.FinishActor();
    select.Publish(result);
    CHECK(result.size()==1 && result[0].material==1);
    const auto& pose=result.front();
    CHECK(Close(pose.centre[0],37) && Close(pose.centre[1],16) && Close(pose.centre[2],33));
    CHECK(Close(pose.axis[0][2],.83f) && Close(pose.axis[1][1],3.32f) && Close(pose.axis[2][0],-2.49f));
    float view[]{0.f,0.f,-1.f,0.f,0.f,1.f,0.f,0.f,1.f,0.f,0.f,0.f,-32.f,-12.f,40.f,1.f};
    float m[3][4]{};
    crew::gpufx::rays::InstanceTransform(pose,view,m);
    CHECK(Close(m[0][3],1) && Close(m[1][3],4) && Close(m[2][3],3));
    CHECK(Close(m[0][0],.83f) && Close(m[1][1],3.32f) && Close(m[2][2],2.49f));
    CHECK(!select.Bone({37,16,33},{40,12,32},0,world,half,centre));
    CHECK(!select.Bone({0,0,0},{900,0,0},0,world,half,centre));
    half[1]=0;CHECK(!select.Bone({},{},0,world,half,centre));half[1]=1;
    world[8]=0;CHECK(!select.Bone({},{},0,world,half,centre));world[8]=-1.f;
    world[12]=bad;CHECK(!select.Bone({},{},0,world,half,centre));
    select.FinishActor();
    CHECK(select.count==1 && select.represented==1);
    select.Clear();
    for(unsigned i=0;i<2*kRankedInstances;++i) {
        Actor a{};a.centre[0]=float(i);select.Offer(a,float(i+1));
    }
    select.Publish(result);
    CHECK(result.size()==kRankedInstances && select.seen==2*kRankedInstances);
    std::array<bool,kRankedInstances> unique{};
    for(const auto& item:result) {
        const auto id=static_cast<unsigned>(item.centre[0]);
        CHECK(id>=kRankedInstances && id<2*kRankedInstances);
        if(id>=kRankedInstances && id<2*kRankedInstances)unique[id-kRankedInstances]=true;
    }
    CHECK(std::all_of(unique.begin(),unique.end(),[](bool v){return v;}));
    select.Clear();
    for(unsigned i=0;i<2*kRankedInstances;++i) {
        Actor a{};a.material=i;select.Offer(a,1.f);
    }
    select.Publish(result);
    CHECK(std::all_of(result.begin(),result.end(),[](const Actor& a){return a.material<kRankedInstances;}));
    // At this camera a single near machine could fill every slot.
    // Its largest plate and all high-coverage limbs must survive when
    // the remaining (distant) characters join, including their torsos.
    select.Clear();
    float rig[]{1.f,0,0,0,0,1.f,0,0,0,0,1.f,0,0,0,50.f,1.f};
    float offset[]{0,0,0};
    for(unsigned i=0;i<kRankedInstances;++i) {
        const float radius=i==kRankedInstances-1 ? 10.f : 1.f+.001f*i;
        const float box[]{radius,radius,radius};
        CHECK(select.Bone({},{0,0,50},1,rig,box,offset));
    }
    select.FinishActor();
    Actors before;
    select.Publish(before);
    for(unsigned i=1;i<kActorRoots;++i) {
        rig[12]=float(i);rig[14]=240.f;
        for(float radius:{.05f,.4f,.12f}) {
            const float box[]{radius,radius,radius};
            CHECK(select.Bone({},{float(i),0,240},2,rig,box,offset));
        }
        select.FinishActor();
    }
    select.Publish(result);
    CHECK(result.priority==kRankedInstances+kActorRoots-1 && select.represented==kActorRoots);
    CHECK(result.size()==select.seen && result.requested==select.seen);
    CHECK(before.size()==kRankedInstances && result.size()>=before.size() &&
          !std::memcmp(result.data(),before.data(),before.size()*sizeof(Actor)));
    CHECK(select.seen==kRankedInstances+3*(kActorRoots-1));
    std::array<bool,kActorRoots> roots{};
    unsigned major=0;
    for(const auto& a:result) {
        if(a.material==1) {
            if(Close(a.axis[0][0],8.3f))roots[0]=true;
            CHECK(a.axis[0][0]>=.83f);
            ++major;
        } else {
            const unsigned root=static_cast<unsigned>(a.centre[0]);
            CHECK(root<kActorRoots);
            if(static_cast<std::size_t>(&a-result.data())<result.priority)CHECK(Close(a.axis[0][0],.72f*.4f));
            if(root<kActorRoots)roots[root]=true;
        }
    }
    CHECK(std::all_of(roots.begin(),roots.end(),[](bool included){return included;}));
    CHECK(major==kRankedInstances);
    // Equal scores use the original submission ordinal. The first
    // distant root wins an ordinary slot and needs no supplement.
    select.Clear();
    rig[12]=0.f;rig[14]=50.f;
    for(unsigned i=0;i<kRankedInstances+1;++i) {
        const float box[]{1.f,1.f,1.f};
        CHECK(select.Bone({},{0,0,50},i<kRankedInstances-1 ? 0u : i,rig,box,offset));
        if(i>=kRankedInstances-2)select.FinishActor();
    }
    select.Publish(result);
    CHECK(result.size()==kRankedInstances+1 && result.back().material==kRankedInstances);
    CHECK(std::count_if(result.begin(),result.end(),[](const Actor& a){return a.material==kRankedInstances-1;})==1);
    select.Clear();select.Publish(result);
    CHECK(result.empty() && !select.represented);
}
void ExpandedActors() {
    namespace rt=crew::gpufx::rays;
    constexpr unsigned other=2+rt::kPageInstances;
    unsigned reserved=0,attempts=0;
    const auto refuse=[&](unsigned){++attempts;return false;};
    auto plan=rt::PlaceActors(2351,rt::kMaxInstances,other,19196*sizeof(rt::Triangle),reserved,refuse);
    CHECK(plan.count==2351 && plan.tail && !attempts);
    CHECK(plan.offset>=rt::kTerrainOffset+19196*sizeof(rt::Triangle) &&
          plan.offset+(2351+other)*rt::kDescriptorBytes<=rt::kTerrainEnd);
    constexpr auto dense=rt::kMaxExtra*sizeof(rt::Triangle);
    plan=rt::PlaceActors(2351,rt::kMaxInstances,other,dense,reserved,refuse);
    CHECK(plan.count==rt::kBaseInstances && !reserved && attempts==1);
    plan=rt::PlaceActors(2351,rt::kMaxInstances,other,dense,reserved,[](unsigned){return true;});
    CHECK(plan.count==2351 && reserved==3072 && plan.external && !plan.tail);
    plan=rt::PlaceActors(8192,rt::kMaxInstances,other,dense,reserved,refuse);
    CHECK(plan.count==3072 && attempts==2);
    plan=rt::PlaceActors(8192,rt::kMaxInstances,other,dense,reserved,[](unsigned){return true;});
    CHECK(plan.count==8192 && reserved==8192 && plan.external && !plan.tail);
    plan=rt::PlaceActors(2351,rt::kBaseInstances,other,dense,reserved,refuse);
    CHECK(plan.count==rt::kBaseInstances && plan.offset==rt::kActorOffset);
    PoseSelection selected;
    const float centre[]{0,0,0};
    float matrix[]{1,0,0,0,0,1,0,0,0,0,1,0,0,0,60,1};
    for(unsigned n:{2351u,2770u,8192u}) {
        selected.Clear();
        for(unsigned i=0;i<n;++i) {
            const float width=.1f+float((i*17)%123)*.01f;
            const float half[]{width,width,width};
            if(!selected.Bone({},{0,0,60},i,matrix,half,centre)){CHECK(false);return;}
            if((i+1)*96/n>i*96/n)selected.FinishActor();
        }
        Actors delivered;
        selected.Publish(delivered);
        std::vector<unsigned> repeated(n);
        CHECK(delivered.size()==n && delivered.priority<=rt::kBaseInstances);
        for(const auto& a:delivered)if(a.material<n)++repeated[a.material];
        CHECK(std::all_of(repeated.begin(),repeated.end(),[](unsigned k){return k==1;}));
    }
    selected.Release();
    CHECK(!selected.seen && !selected.tail.capacity() && !selected.count && !selected.represented);
    rt::SceneLifetime lifetime;
    CHECK(lifetime.Current(17) && !lifetime.Current(0));
    lifetime.End(18);
    CHECK(!lifetime.Current(17) && !lifetime.Current(18) && lifetime.Current(19));
    CHECK(!lifetime.CanRelease(18,17) && !lifetime.CanRelease(18,UINT64_MAX));
    CHECK(lifetime.CanRelease(18,18) && !lifetime.CanRelease(19,20));
    lifetime.End(23);lifetime.End(21);
    CHECK(lifetime.CanRelease(19,23) && !lifetime.Current(23) && lifetime.Current(24));
    rt::ActorCoverage counts{};
    auto old=std::make_shared<Actors>();
    old->priority=1039;old->requested=2351;
    rt::ActorReceipt first,second;
    first.Submit(old,2351,2351,41,counts);
    auto fresh=std::make_shared<Actors>(*old);
    second.Submit(fresh,2351,1120,42,counts);
    first.Retire(40,counts);second.Retire(UINT64_MAX,counts);
    CHECK(!counts.completed && !fresh->confirmed.count.load());
    first.Retire(41,counts);
    CHECK(counts.completed==2351 && old->confirmed.count.load()==2351 && !fresh->confirmed.count.load());
    second.Retire(42,counts);second.Retire(43,counts);
    CHECK(fresh->confirmed.count.load()==1120 && counts.completed==3471 && counts.lost==1231 && counts.limited==1);
    CHECK(counts.expanded==1);
    first.Submit(old,2351,2351,44,counts);old.reset();first.Retire(44,counts);
    CHECK(counts.completed==5822 && fresh->confirmed.count.load()==1120 && counts.extra==counts.extraCompleted);
}
void AdaptiveActorScan() {
    namespace rt=crew::gpufx::rays;
    struct Root {
        float d2;unsigned order,id;
        bool operator<(const Root& b) const noexcept {return d2!=b.d2 ? d2<b.d2 : order<b.order;}
    };
    ActorFrontier<Root> frontier;
    // Insert the outer casters and farther roots first. Reversing insertion
    // must not allow them to displace any of the original 96 near rigs.
    for(unsigned i=116;i;--i) {
        const auto r=i>114 ? (i==116 ? 650.f : 421.f) : float(i+29);
        frontier.Offer({r*r,0,i},116);
    }
    frontier.Order();
    CHECK(frontier.count==96 && frontier.nearCount==114 && frontier.outerCount==2 && !frontier.dropped);
    for(unsigned i=0;i<96;++i)CHECK(frontier.first[i].id==i+1);
    for(unsigned i=0;i<20;++i)CHECK(frontier.pending[i].id==97+i);
    // Reproduce the measured counts of the 96 previously admitted
    // roots. Remaining rigs are synthetic and are verified separately.
    PoseSelection legacy{},expanded{};
    ActorScanBudget budget;
    const float half[]{.36f,.32f,.24f},zero[3]{};
    float matrix[]{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    for(unsigned i=0;i<96;++i) {
        const auto n=32u+(i<4 ? 1u : 0u);
        const auto valid=24u+(i<82 ? 1u : 0u);
        CHECK(budget.BeginRoot(true,expanded.Valid()) && !budget.extended);
        CHECK(budget.Take(n,expanded.Valid())==n);
        const Vec3 root{0,0,float(i+30)};matrix[14]=root.z;
        for(unsigned j=0;j<valid;++j) {
            const auto id=i*100+j;
            matrix[12]=float(j)*.01f;
            CHECK(legacy.Bone({},root,id,matrix,half,zero));
            CHECK(expanded.Bone({},root,id,matrix,half,zero,ActorPass::primary));
        }
        legacy.FinishActor();expanded.FinishActor();
    }
    CHECK(budget.primary==3076 && expanded.seen==2386);
    for(const auto& c:frontier.pending) {
        CHECK(budget.BeginRoot(false,expanded.Valid()) && budget.extended);
        const auto n=budget.Take(32,expanded.Valid());
        CHECK(n==32);
        matrix[12]=0;matrix[14]=std::sqrt(c.d2);
        for(unsigned j=0;j<n;++j)
            CHECK(expanded.Bone({},{0,0,matrix[14]},c.id*100+j,matrix,half,zero,ActorPass::supplement));
        expanded.FinishActor();
    }
    Actors before,after;legacy.Publish(before);expanded.Publish(after);
    CHECK(after.size()==before.size()+640 && after.requested==3026 && expanded.outer==64);
    CHECK(before.priority==after.priority && !std::memcmp(before.data(),after.data(),before.size()*sizeof(before[0])));
    CHECK(budget.metadata==20*kActorModelSlots && budget.extra==640 && budget.Inspected()==3716);
    // A limb crossing 420 m is appended only after the old ranking.
    expanded.Clear();
    matrix[14]=420.25f;
    CHECK(!expanded.Bone({},{0,0,419},1,matrix,half,zero));
    CHECK(expanded.Bone({},{0,0,419},1,matrix,half,zero,ActorPass::primary));
    matrix[14]=650.25f;
    CHECK(!expanded.Bone({},{0,0,649},2,matrix,half,zero,ActorPass::supplement));
    matrix[14]=20.f;
    CHECK(expanded.Bone({},{0,0,20},3,matrix,half,zero,ActorPass::primary));
    expanded.FinishActor();expanded.Publish(after);
    CHECK(after.size()==2 && after[0].material==3 && after[1].material==1);
    // A skeleton truncated inside the old 8192 limit resumes from its
    // next unread bone. The second allowance is never reclaimed again.
    ActorScanBudget partial;
    CHECK(partial.Take(8100,0)==8100 && partial.Take(500,2770)==92);
    CHECK(partial.Take(408,2800)==408 && partial.extended);
    CHECK(partial.BeginRoot(false,3000));
    CHECK(partial.Take(8192,3000)==8192-2800-408-kActorModelSlots);
    CHECK(!partial.BeginRoot(false,3000) && !partial.Take(1,3000));
    CHECK(partial.extra+partial.metadata==8192-2800);
    ActorScanBudget saturated;
    CHECK(saturated.Take(8192,0)==8192 && !saturated.BeginRoot(false,8192));
    CHECK(saturated.Take(1,8192)==0 && saturated.Inspected()==8192);
    ActorFrontier<Root> crowded;
    for(unsigned i=1200;i;--i)crowded.Offer({float(i),0,i},1200);
    crowded.Order();
    CHECK(crowded.count==kActorRoots && crowded.pending.size()==kWaitingRoots);
    CHECK(crowded.dropped==1200-kActorRoots-kWaitingRoots);
    for(unsigned i=0;i<kWaitingRoots;++i)CHECK(crowded.pending[i].id==kActorRoots+i+1);
}
void HistoryDecisions() {
    namespace rt=crew::gpufx::rays;
    using Verdict=rt::Composition;
    rt::Camera current{},previous{};
    CHECK(rt::ReviewHistory(false,nullptr,current)==Verdict::rejected);
    CHECK(rt::ReviewHistory(true,nullptr,current)==Verdict::noHistory);
    CHECK(rt::ReviewHistory(true,&previous,current)==Verdict::composed);
    current.time=.17999f;
    CHECK(rt::ReviewHistory(true,&previous,current)==Verdict::composed);
    current.time=.18f;
    CHECK(rt::ReviewHistory(true,&previous,current)==Verdict::expired);
    previous.time=.2f;
    CHECK(rt::ReviewHistory(true,&previous,current)==Verdict::clockReversed);
    previous.time=current.time;previous.originDelta[0]=-0.f;
    CHECK(rt::ReviewHistory(true,&previous,current)==Verdict::originChanged);
    previous.originDelta[0]=1024;
    CHECK(rt::ReviewHistory(true,&previous,current)==Verdict::originChanged);
    previous.time=bad;
    CHECK(rt::ReviewHistory(true,&previous,current)==Verdict::clockReversed);
}
void PackedActors() {
    using crew::gpufx::rays::Actor;
    using crew::gpufx::rays::kRankedInstances;
    static PoseSelection reference{},actual{};
    Actors left,right;
    constexpr float infinity=std::numeric_limits<float>::infinity();
    auto submit=[&](Vec3 eye,Vec3 root,unsigned material,const float* matrix,const float* half,const float* centre) {
        const auto accepted=reference.Bone<false>(eye,root,material,matrix,half,centre);
        CHECK(actual.Bone(eye,root,material,matrix,half,centre)==accepted);
    };
    // Strict half-axis, affine, camera and root boundaries. The small
    // arrays below deliberately contain just the three required floats.
    float identity[]={1.f,0,0,0,0,1.f,0,0,0,0,1.f,0,0,0,50.f,1.f};
    float extent[]{1.f,1.f,1.f},origin[3]{};
    for(float v:{bad,infinity,-infinity,-0.f,.025f,std::nextafter(.025f,1.f),120.f,
                 std::nextafter(120.f,0.f),.002f,240.f,420.f}) {
        for(unsigned i=0;i<16;++i) {
            const auto previous=identity[i];identity[i]=v;
            submit({},{0,0,50},1,identity,extent,origin);
            identity[i]=previous;
        }
        for(unsigned i=0;i<3;++i) {
            extent[i]=v;submit({},{0,0,50},1,identity,extent,origin);extent[i]=1.f;
            origin[i]=v;submit({},{0,0,50},1,identity,extent,origin);origin[i]=0.f;
        }
        submit({0,0,50.f-v},{0,0,50},1,identity,extent,origin);
        submit({},{0,0,50.f-v},1,identity,extent,origin);
    }
    // Repeated views, origin shifts and enough competing bones to
    // exercise heap replacement, ties and supplementary roots.
    for(float shift:{0.f,65536.f,-131072.f})for(float eyeX:{-2.f,2.f}) {
        reference.Clear();actual.Clear();
        for(unsigned i=0;i<kActorRoots;++i) {
            const Vec3 eye{shift+eyeX,3,shift},root{shift+float(i%5),5,shift+18.f+3.7f*i};
            for(unsigned j=0;j<84;++j) {
                // Native matrices may be unaligned. Keep data order
                // and the source stride independent of the implementation.
                alignas(16) float storage[17]{};
                auto* matrix=storage+(j&1);
                const auto axes=buildingmotion::Orientation({j*.21f,i*.03f,(i+j)*.017f});
                Store(matrix,axes.x);Store(matrix+4,axes.y);Store(matrix+8,axes.z);
                Store(matrix+12,root+Vec3{float(j%7),float(j%9)-4.f,float(j%5)});
                matrix[15]=1.f;
                float half[]{.11f+.02f*(j%12),.63f,.3f+.01f*i},centre[]{.125f,.5f,-.25f};
                switch(j%10) {
                    case 0:half[2]=0.f;break;
                    case 1:matrix[3]=.002f;break;
                    case 2:matrix[14]+=512.f;break;
                    case 3:Store(matrix+4,axes.x);break;
                    case 4:half[0]=bad;break;
                    case 5:centre[2]=infinity;break;
                }
                submit(eye,root,i%4,matrix,half,centre);
            }
            reference.FinishActor();actual.FinishActor();
        }
        CHECK(actual.seen==reference.seen && actual.seen>kRankedInstances);
        CHECK(actual.count==reference.count && actual.count==kRankedInstances);
        CHECK(actual.represented==reference.represented && actual.represented==kActorRoots);
        CHECK(!std::memcmp(reference.rows.data(),actual.rows.data(),actual.count*sizeof(PoseSelection::Row)));
        CHECK(!std::memcmp(reference.transforms.data(),actual.transforms.data(),actual.count*sizeof(Actor)));
        CHECK(!std::memcmp(reference.primaries.data(),actual.primaries.data(),actual.represented*sizeof(PoseSelection::Primary)));
        reference.Publish(left);actual.Publish(right);
        CHECK(left.size()>kRankedInstances && right.size()==left.size() &&
              !std::memcmp(left.data(),right.data(),left.size()*sizeof(Actor)));
    }
}
void StreamGround() {
    namespace sw=crew::streamworld;
    std::vector<std::uint16_t> samples(sw::kSamples*sw::kSamples,32000);
    Mesh mesh;
    const Vec3 eye{0,8,0};
    GroundPatch(eye,mesh,samples.data(),1024,0,0);
    CHECK(mesh.empty());
    for(int x=-1;x<=0;++x)for(int z=-1;z<=0;++z)
        GroundPatch(eye,mesh,samples.data(),float(x*1024),float(z*1024),40.f);
    const auto flatCount=mesh.size();
    CHECK(flatCount<4000 && flatCount>2000); // exact planar runs only
    bool left=false,right=false,back=false,ahead=false,thin=false;
    double area=0;
    for(const auto& tri:mesh) {
        const auto p=Point(tri.a),q=Point(tri.b),r=Point(tri.c);
        const auto cross=Cross(q-p,r-p);
        if(!(cross.y>0 && std::abs(p.y-40.f-sw::StoredLocal(32000))<.001)){CHECK(false);return;}
        area+=.5*cross.y;
        left|=p.x< -400;right|=p.x>400;back|=p.z< -400;ahead|=p.z>400;
        thin|=p.x==4 && p.z==4;
    }
    CHECK(left && right && back && ahead && thin);
    CHECK(area>540000 && area<548000);
    mesh.clear();
    samples[32*sw::kSamples+32]=31500;
    GroundPatch(eye,mesh,samples.data(),0,0,40.f);
    const auto pit=Box(mesh);
    CHECK(Close(pit[0].y,float(sw::StoredLocal(31500))+40.f));
    CHECK(Close(pit[1].y,float(sw::StoredLocal(32000))+40.f));
    // With no two adjacent heights equal, every old cell survives.
    for(std::size_t i=0;i<samples.size();++i)samples[i]=std::uint16_t(32000+i%17);
    mesh.clear();
    for(int x=-1;x<=0;++x)for(int z=-1;z<=0;++z)
        GroundPatch(eye,mesh,samples.data(),float(x*1024),float(z*1024),40.f);
    CHECK(mesh.size()>16000 && mesh.size()+2048+kParts*kBoxTriangles+kGround<crew::gpufx::rays::kMaxExtra);
    double mixedArea=0.;
    for(const auto& tri:mesh) {
        const auto p=Point(tri.a),q=Point(tri.b),r=Point(tri.c);
        mixedArea+=.5*Cross(q-p,r-p).y;
    }
    CHECK(mixedArea==area);
    std::printf("DXR ground flat=%zu uneven=%zu area=%.0f m2\n",flatCount,mesh.size(),area);
}
void Ground() {
    Mesh out;
    const float a[]={0.f,1.f,0.f},b[]={0.f,1.f,5.f},c[]={5.f,1.f,0.f};
    const Vec3 dirt{.23f,.16f,.08f};
    const auto place=[](const float* v){return Point(v)+Vec3{34,5,90};};
    CHECK(GroundFace({},a,b,c,place,dirt,out));
    CHECK(out.size()==1 && Close(out[0].a[1],6.f) && Close(out[0].b[2],95.f));
    CHECK(!GroundFace({},a,b,b,place,dirt,out));               // degenerate
    CHECK(!GroundFace({-600,0,0},a,b,c,place,dirt,out));      // out of range
    CHECK(GroundFace({},a,b,c,Point,dirt,out));                // world-space scar
    CHECK(out.size()==2 && Close(out[1].a[1],1.f));
    CHECK(!Triangle(out,{bad,0,0},Point(b),Point(c),dirt));
}
void IndexedModel() {
    // Two separated doorposts with a real opening, transformed as a
    // MAPO part. The mesh must not bridge their gap with an AABB face.
    const std::vector<Vec3> points{
        {-3,0,0},{-3,4,0},{-2,0,0},{-2,4,0},
        {2,0,0},{2,4,0},{3,0,0},{3,4,0}};
    constexpr std::uint16_t strip[]={0,1,2,3,0xffff,4,5,6,7};
    constexpr std::uint16_t list[]={0,1,2,2,1,3,4,5,6,6,5,7};
    Surface first{},second{};
    CHECK(first.Add(points,strip,std::size(strip),true));
    CHECK(second.Add(points,list,std::size(list),false));
    first.Finish();second.Finish();
    CHECK(first.faces.size()==4 && second.faces.size()==4);
    for(const auto& f:first.faces)
        CHECK(Cross(f.b-f.a,f.c-f.a).z<0);
    PartFrame frame{{0,0,12},buildingmotion::Attitude({0,1.570796327f,0})};
    CHECK(frame.Normalize());
    buildingdata::Part wall{{0,0,9},{0,4,15},{0,2,12},8,1};
    CHECK(Matches(first,frame,wall));
    wall.hi[1]+=.061f;
    CHECK(Matches(first,frame,wall)); // DSTR quantisation
    wall.hi[1]+=.1f;
    CHECK(!Matches(first,frame,wall));
    wall.hi[1]=4;
    Mesh out;
    const Placement transform{{8,0,-90},buildingmotion::Orientation({})};
    CHECK(ExactPart(first,frame,wall,transform,nullptr,{},out,100));
    CHECK(out.size()==4);
    for(const auto& face:out) {
        const float z=face.a[2]+78.f;
        CHECK(std::fabs(z)>1.99f && z*(face.b[2]+78.f)>0 && z*(face.c[2]+78.f)>0);
    }
    RigidMove moved{};moved.to={-2,5,8};
    out.clear();
    CHECK(ExactPart(second,frame,wall,transform,&moved,{},out,2));
    CHECK(out.size()==2 && Close(out.front().a[0],6.f));
    first.invalid=true;
    CHECK(!ExactPart(first,frame,wall,transform,nullptr,{},out,100));
    frame.attitude={0,0,0,0};CHECK(!frame.Normalize());
    constexpr std::uint16_t wrong[]={0,1,17};
    Surface none{};
    CHECK(!none.Add(points,wrong,std::size(wrong),false));
    CHECK(!none.Add(points,strip,std::size(strip)-1,false));
    CHECK(!none.Add(points,nullptr,8,true));
    auto corrupt=points;corrupt[2].x=bad;
    CHECK(!none.Add(corrupt,list,std::size(list),false));
    // Degenerate strip triangles never enter the acceleration structure.
    constexpr std::uint16_t degenerate[]={3,3,3,3,0xffff};
    CHECK(none.Add(points,degenerate,std::size(degenerate),true) && none.faces.empty());
}
void IndexedRefinement() {
    using crew::gpufx::worldgeo::fixture::Facade;
    static_assert(sizeof(Facet)==40); // unchanged stream-pack storage accounting
    Facade wall;
    CHECK(wall.Build());
    const auto original=wall.owner->physical.at(L"facade");
    const auto finish=[](const Details& ticket,const std::shared_ptr<Mesh>& base) {
        CompleteDetail(ticket,base);return true;
    };
    for(float range:{0.f,180.f,320.f}) {
        auto base=std::make_shared<Mesh>();
        DetailPlan plan;
        CHECK(wall.Place(*base,plan,0,{0,0,-range}));
        const unsigned primary=range<100.f ? 96u : range<220.f ? 48u : 24u;
        CHECK(base->size()==primary && plan.wanted==Facade::kTotal-primary);
        Details details;
        Refine(base,std::move(plan),details,finish);
        CHECK(details && details->ready.load());
        std::shared_ptr<const Mesh> current=base;
        CHECK(details->Promote(current) && !details->Promote(current));
        CHECK(current->size()==Facade::kTotal && base->size()==primary);
        CHECK(!std::memcmp(base->data(),current->data(),base->size()*sizeof(base->front())));
        unsigned frame=0;
        for(const auto& t:*current)if(t.a[0]>0) {
            const float x=(t.a[0]+t.b[0]+t.c[0])/3.f;
            const float y=(t.a[1]+t.b[1]+t.c[1])/3.f;
            CHECK(std::abs(x-9.f)>.5f || std::abs(y)>.5f);
            ++frame;
        }
        CHECK(frame==Facade::kFrame);
        auto identical=std::make_shared<Mesh>();
        DetailPlan unchanged;
        CHECK(wall.Place(*identical,unchanged,0,{0,0,-range}));
        Refine(identical,std::move(unchanged),details,[](const auto&,const auto&){return false;});
        std::shared_ptr<const Mesh> reused=identical;
        CHECK(details && details->Promote(reused) && reused==current && identical->size()==primary);
        // A new terrain sample may change the base, even when all the
        // static parts stayed exactly where they were.
        auto next=std::make_shared<Mesh>();
        DetailPlan same;
        CHECK(wall.Place(*next,same,0,{0,0,-range}));
        next->front().albedo[2]=.83f;
        Refine(next,std::move(same),details,[](const auto&,const auto&){return false;});
        CHECK(details && details->applied && next->size()==Facade::kTotal);
        CHECK(next->front().albedo[2]==.83f);
        auto moved=std::make_shared<Mesh>();
        DetailPlan changed;
        CHECK(wall.Place(*moved,changed,5.f,{0,0,-range}));
        Refine(moved,std::move(changed),details,[](const auto&,const auto&){return false;});
        CHECK(!details && moved->size()==primary);
    }
    // A held result must not replace a different eye or newly destroyed
    // building. The actor, the model and its native owner can be gone.
    Details deferred,view;
    auto base=std::make_shared<Mesh>();
    DetailPlan first;
    CHECK(wall.Place(*base,first));
    Refine(base,std::move(first),view,[&](const Details& ticket,const auto&){deferred=ticket;return true;});
    std::shared_ptr<const Mesh> current=base;
    CHECK(view && !view->Promote(current));
    auto later=std::make_shared<Mesh>();
    Refine(later,{},view,finish);
    CHECK(!view);
    CompleteDetail(deferred,base);
    CHECK(!view && current==base && deferred->resolved && deferred->resolved->size()==Facade::kTotal);
    // The last ten spare triangles are shared, without disturbing either
    // base representation or the measured terrain.
    auto full=std::make_shared<Mesh>(crew::gpufx::rays::kMaxExtra-2*Facade::kWing-10);
    DetailPlan capped;
    CHECK(wall.Place(*full,capped) && wall.Place(*full,capped,10));
    const auto before=full->size();
    const auto complete=capped.Build(*full);
    CHECK(complete && complete->size()==crew::gpufx::rays::kMaxExtra);
    CHECK(!std::memcmp(complete->data(),full->data(),before*sizeof(full->front())));
    unsigned left=0,right=0;
    for(auto i=before;i<complete->size();++i) {
        left+=complete->at(i).a[0]<12;
        right+=complete->at(i).a[0]>16;
    }
    CHECK(left==5 && right==5);
    const auto& restored=wall.owner->physical.at(L"facade");
    CHECK(restored.size()==original.size());
    for(unsigned i=0;i<original.size();++i) {
        CHECK(restored[i].indices==original[i].indices && restored[i].strip==original[i].strip);
        CHECK(restored[i].vertices.size()==original[i].vertices.size() &&
              !std::memcmp(restored[i].vertices.data(),original[i].vertices.data(),original[i].vertices.size()*sizeof(Vec3)));
    }
    // Repeated source triangles have independent original ordinals.
    // Only the 96 actually submitted copies are suppressed on replay.
    auto duplicate=std::make_shared<Shapes>();
    auto& piece=duplicate->physical[L"tiles"].emplace_back();
    for(unsigned i=0;i<100;++i)Facade::Tile(piece,-5,2,1);
    auto& skin=duplicate->names[L"tiles"];
    CHECK(skin.Add(piece.vertices,piece.indices.data(),piece.indices.size(),false));
    skin.Finish();
    CHECK(skin.faces.size()==kMeshFaces && skin.sourceFaces==200);
    Mesh tiled;
    const Placement at{{},buildingmotion::Orientation({})};
    const buildingdata::Part tiles{{-5,2,2},{-4,3,2},{-4.5f,2.5f,2},1,1};
    CHECK(ExactPart(skin,{},tiles,at,nullptr,{},tiled,1000));
    DetailPlan repeated;
    repeated.Include(duplicate,L"tiles",skin,{},at,tiled.size());
    const auto all=repeated.Build(tiled);
    CHECK(all && all->size()==200);
    // An ambiguous or missing indexed resource must leave the existing
    // low-detail geometry intact, never infer a closed wall.
    wall.owner->physical.clear();
    DetailPlan missing;
    Mesh plain;
    CHECK(wall.Place(plain,missing) && !missing.wanted && plain.size()==Facade::kWing);
}
void StaticPages() {
    namespace rt=crew::gpufx::rays;
    namespace ff=crew::gpufx::worldgeo::fixture;
    const auto primary=ff::City(false),city=ff::City(true);
    CHECK(primary && city && city->layer);
    if(!primary || !city || !city->layer)return;
    CHECK(primary->size()==rt::kMaxExtra && city->size()==primary->size());
    CHECK(!std::memcmp(primary->data(),city->data(),primary->size()*sizeof(rt::Triangle)));
    CHECK(city->layer->triangles==13257 && city->layer->instances==280);
    CHECK(city->layer->unique<200 && city->layer->pages.size()<=4);
    std::printf("DXR static city: primary %zu supplement %u unique %u pages %zu instances %u\n",
        city->size(),city->layer->triangles,city->layer->unique,city->layer->pages.size(),city->layer->instances);
    rt::PageCache cache;
    CHECK(cache.Select(city->layer) && cache.info.active==city->layer->pages.size());
    CHECK(cache.info.built==cache.info.active && cache.info.triangles==13257);
    CHECK(cache.Select(city->layer) && cache.info.built==0);
    const auto next=ff::City(true);
    CHECK(next && cache.Select(next->layer) && !cache.info.built);
    CHECK(cache.Select({}) && !cache.info.active);
    CHECK(cache.Select(city->layer) && !cache.info.built);
    const auto many=std::make_shared<rt::StaticLayer>();
    for(unsigned i=0;i<rt::kPageCount;++i) {
        auto page=std::make_shared<rt::Page>();
        page->faces.push_back(LocalTriangle({float(i),0,0},{float(i),1,0},{float(i),0,1}));
        page->poses.push_back(ModelPose({{},buildingmotion::Orientation({})},{}));
        many->Add(page);
    }
    for(unsigned n=0;n<rt::kPageCount;n+=rt::kPageWrites) {
        CHECK(cache.Select(many));
        CHECK(cache.info.built==rt::kPageWrites && cache.info.active==n+rt::kPageWrites);
    }
    for(unsigned lag:{0u,1u,2u,20u}) {
        rt::PageCache burst;
        const unsigned limit=lag==0 ? 16 : lag==1 ? 8 : 4;
        CHECK(burst.Select(many,lag) && burst.info.built==limit);
        CHECK(!rt::PageQuota::Streaming(burst,lag).remaining);
        while(burst.info.active<burst.info.planned) {
            CHECK(burst.Select(many,lag) && burst.info.built==limit);
            CHECK(!rt::PageQuota::Streaming(burst,lag).remaining);
        }
        CHECK(burst.Select(many,lag) && !burst.info.built);
        CHECK(rt::PageQuota::Streaming(burst,lag).remaining==limit*rt::kPageFaces);
    }
    rt::PageReceipt earlier,later;
    auto previous=std::make_shared<rt::Scene>();
    previous->layer=many;
    earlier.Submit(previous,4,7);later.Submit(previous,8,8);
    earlier.Retire(6);later.Retire(UINT64_MAX);
    CHECK(!previous->confirmed.count.load());
    later.Retire(8);
    CHECK(previous->confirmed.count.load()==8);
    earlier.Retire(9);
    CHECK(previous->confirmed.count.load()==8);
    // Different publication, deliberately sharing the very same pages.
    auto replacement=std::make_shared<rt::Scene>(*previous);
    CHECK(!replacement->confirmed.count.load() && replacement->layer==previous->layer);
    earlier.Submit(previous,12,10);
    earlier.Retire(10);
    CHECK(previous->confirmed.count.load()==12 && !replacement->confirmed.count.load());
    {
        auto expired=std::make_shared<rt::Scene>(*previous);
        later.Submit(expired,20,11);
    }
    later.Retire(11);
    CHECK(!later.signal && !replacement->confirmed.count.load());
    earlier.Submit(replacement,8,12);
    earlier.Retire(11);
    CHECK(!replacement->confirmed.count.load());
    earlier.Retire(12);
    CHECK(replacement->confirmed.count.load()==8 && previous->confirmed.count.load()==12);
    const auto reordered=std::make_shared<rt::StaticLayer>(*many);
    std::reverse(reordered->pages.begin(),reordered->pages.end());
    CHECK(cache.Select(reordered) && !cache.info.built && cache.info.active==rt::kPageCount);
    auto changed=std::make_shared<rt::StaticLayer>(*reordered);
    auto replace=std::make_shared<rt::Page>(*changed->pages.back());
    replace->faces.front().a[2]=3;
    changed->pages.back()=replace;
    CHECK(cache.Select(changed) && cache.info.built==1);
    auto badPage=std::make_shared<rt::StaticLayer>(*changed);
    badPage->pages.push_back({});
    CHECK(!cache.Select(badPage));
    CHECK(cache.Select({}) && !cache.info.active && !cache.info.instances);
    ff::Facade wall;
    CHECK(wall.Build());
    Mesh base(rt::kMaxExtra-ff::Facade::kWing);
    DetailPlan one;
    CHECK(wall.Place(base,one));
    auto full=one.Build(base);
    CHECK(full && full->layer && full->size()==base.size() && full->layer->triangles==ff::Facade::kFrame);
    CHECK(full && full->layer && full->layer->instances==1);
}
void FineOnlyFaces() {
    namespace ff=crew::gpufx::worldgeo::fixture;
    using Verdict=DetailPlan::FineResult;
    auto owner=std::make_shared<Shapes>();
    auto& sheet=owner->physical[L"slats"].emplace_back();
    sheet.strip=true;
    for(int y=0;y<12;++y)for(int x=0;x<12;++x)
        if(x<4 || x>=8 || y<4 || y>=8)ff::Facade::Tile(sheet,-1.5f+x*.25f,-1.5f+y*.25f,.25f);
    auto& surface=owner->names[L"slats"];
    FineFaces fine;
    CHECK(surface.Add(sheet.vertices,sheet.indices.data(),sheet.indices.size(),true,&fine));
    CHECK(surface.faces.empty() && surface.sourceFaces==256);
    surface.Finish(&fine);
    CHECK(surface.FineOnly() && surface.faces.size()==kBoxTriangles);
    const Placement placement{{},buildingmotion::Orientation({})};
    buildingdata::Part panel{{-1.5f,-1.5f,1.95f},{1.5f,1.5f,2.05f},{0,0,2},1,1};
    CHECK(SolidPanel(panel));
    DetailPlan plan;
    Mesh base;
    CHECK(plan.FinePart(owner,L"slats",surface,{},panel,panel,placement,nullptr,{},base,123)==Verdict::primary);
    CHECK(base.size()==12 && plan.deferredFaces==244 && !plan.wanted);
    const auto resolved=plan.Build(base);
    CHECK(resolved && resolved->layer && resolved->layer->extra && resolved->layer->extra->triangles==244);
    if(!resolved || !resolved->layer || !resolved->layer->extra)return;
    std::vector<std::array<float,6>> seen;
    const auto check=[&](const auto& f) {
        const auto x=(f.a[0]+f.b[0]+f.c[0])/3;
        const auto y=(f.a[1]+f.b[1]+f.c[1])/3;
        CHECK(std::abs(x)>.5f || std::abs(y)>.5f);
        CHECK(f.a[2]==2 && f.b[2]==2 && f.c[2]==2);
        seen.push_back({f.a[0],f.a[1],f.b[0],f.b[1],f.c[0],f.c[1]});
    };
    for(const auto& t:*resolved)check(t);
    for(const auto& page:resolved->layer->extra->pages)for(const auto& t:page->faces)check(t);
    std::sort(seen.begin(),seen.end());
    CHECK(seen.size()==256 && std::adjacent_find(seen.begin(),seen.end())==seen.end());
    DetailPlan hollow;Mesh empty;
    panel.mass=.01f;
    CHECK(!SolidPanel(panel));
    CHECK(hollow.FinePart(owner,L"slats",surface,{},panel,panel,placement,nullptr,{},empty,123)==Verdict::deferred);
    CHECK(empty.empty() && hollow.deferredFaces==256);
    RigidMove motion{};
    CHECK(hollow.FinePart(owner,L"slats",surface,{},panel,panel,placement,&motion,{},empty,123)==Verdict::rejected);
    auto ambiguous=std::make_shared<Shapes>(*owner);
    ambiguous->physical.clear();
    CHECK(hollow.FinePart(ambiguous,L"slats",ambiguous->names.at(L"slats"),{},panel,panel,
                          placement,nullptr,{},empty,123)==Verdict::rejected);
    panel.hi[0]+=1;
    CHECK(hollow.FinePart(owner,L"slats",surface,{},panel,panel,placement,nullptr,{},empty,123)==Verdict::rejected);
    CHECK(empty.empty() && hollow.deferredFaces==256);
    Surface mixed;
    FineFaces small;
    CHECK(mixed.Add(sheet.vertices,sheet.indices.data(),sheet.indices.size(),true,&small));
    const std::uint16_t ids[]{0,1,2};
    CHECK(mixed.Add({{0,0,0},{10,0,0},{0,10,0}},ids,3,false,&small));
    mixed.Finish(&small);
    CHECK(!mixed.FineOnly() && mixed.faces.size()==1);
}
void ObservedCasters() {
    namespace rt=crew::gpufx::rays;
    namespace air=crew::buildingair::geometry;
    namespace ff=crew::gpufx::worldgeo::fixture;
    ff::Facade wall;CHECK(wall.Build());
    const auto& surface=wall.owner->names.at(L"facade");
    const buildingdata::Part envelope{{-50,-6,2},{11,6,2},{-19.5f,0,2},30,1};
    const Placement placement{{45,5,2},buildingmotion::Orientation({})};
    constexpr unsigned record=73;
    auto observed=std::make_shared<air::Observation>();
    auto desc=std::make_shared<std::vector<air::Part>>(5);
    for(auto& part:*desc){part.name=L"facade";part.bounds=envelope;}
    desc->back().bounds.hi[0]+=2.f; // mismatched descriptor
    observed->parts=desc;observed->id=record+1;
    observed->present={3,1,2,0,3}; // live, removed, invisible, moving, mismatch
    auto makeOwner=[](unsigned id){
        auto owner=std::make_shared<rt::ObservedOwner>(rt::ObservationStamp::Read(id));
        owner->Confirm(100,true);return owner;
    };
    auto owner=makeOwner(record);
    CHECK(owner->Admit(2250) && !owner->Admit(2251) && owner->Current(2251));
    DetailPlan plan;
    plan.observedModels=wall.owner;plan.observedAt=100;
    plan.observed.push_back({observed,owner,placement});
    Mesh base(4);
    const auto only=plan.Build(base);
    CHECK(only && only->layer && only->layer->guard);
    if(!only || !only->layer || !only->layer->guard)return;
    CHECK(only->layer->observedRoots==1 && only->layer->observedParts==1);
    CHECK(only->layer->observedAdded==576 && only->layer->ExtraAt(100)->triangles==576);
    CHECK(!only->layer->ExtraAt(2600)); // owner observation expired
    owner=makeOwner(record);plan.observed.front().identity=owner;
    const Placement retained{{105,0,0},buildingmotion::Orientation({})};
    CHECK(plan.Defer(wall.owner,L"facade",surface,{},envelope,retained,{}));
    const auto both=plan.Build(base);
    CHECK(both && both->layer && both->layer->guard && both->layer->priorExtra);
    if(!both || !both->layer || !both->layer->priorExtra)return;
    CHECK(both->layer->priorExtra->triangles==576 && both->layer->ExtraAt(100)->triangles==1152);
    CHECK(both->layer->extra->pages.front()==both->layer->priorExtra->pages.front());
    owner->Confirm(2000,false);
    CHECK(both->layer->ExtraAt(3000)->triangles==1152);
    owner->Confirm(4300,false);
    CHECK(both->layer->ExtraAt(6099)->triangles==1152);
    CHECK(both->layer->ExtraAt(6100)->triangles==576); // owner alone cannot renew the pose
    auto fresh=makeOwner(record);
    plan.observed.front().identity=fresh;
    const auto frame=plan.Build(base);
    CHECK(frame->layer->ExtraAt(100)->triangles==1152);
    auto racing=rt::ObservationStamp::Read(record);
    rt::ObservationStamp::Revoke(record);
    CHECK(!racing.Replace() && !fresh->Current(100));
    CHECK(frame->layer->ExtraAt(100)==frame->layer->priorExtra);
    const auto afterDamage=plan.Build(base);
    CHECK(afterDamage && afterDamage->layer && !afterDamage->layer->guard &&
          afterDamage->layer->extra->triangles==576);
    // A known current owner still needs the correct record and map.
    plan.observed.front().identity=makeOwner(record+1);
    CHECK(plan.Build(base)->layer->extra->triangles==576);
    plan.observed.front().identity=makeOwner(record);
    plan.observed.front().placement.offset.x=900.f;
    CHECK(plan.Build(base)->layer->extra->triangles==576);
    plan.observed.front().placement=placement;
    const auto beforeShift=plan.Build(base);
    CHECK(beforeShift->layer->ExtraAt(100)->triangles==1152);
    rt::ObservationStamp::Reset();
    CHECK(beforeShift->layer->ExtraAt(100)==beforeShift->layer->priorExtra);
    auto oldPass=makeOwner(record);
    auto stamp=oldPass->stamp;CHECK(stamp.Replace());
    CHECK(!oldPass->Current(100) && stamp.Current());
    rt::ObservationStamp::Revoke(record+rt::ObservationStamp::kLanes);
    CHECK(!stamp.Current());
    // Dropped data cannot survive a mission transition or a late job.
    plan.observed.front().identity=makeOwner(record);
    auto source=std::make_shared<Mesh>(base);
    Details ticket;
    Refine(source,std::move(plan),ticket,[](const auto&,const auto&){return true;});
    rt::ObservationStamp::Reset();
    CompleteDetail(ticket,source);
    CHECK(ticket->resolved && ticket->resolved->layer && !ticket->resolved->layer->guard &&
          ticket->resolved->layer->extra->triangles==576);
}
void PerOwnerWithdrawal() {
    namespace rt=crew::gpufx::rays;
    namespace air=crew::buildingair::geometry;
    namespace ff=crew::gpufx::worldgeo::fixture;
    ff::Facade wall;CHECK(wall.Build());
    const buildingdata::Part envelope{{-50,-6,2},{11,6,2},{-19.5f,0,2},30,1};
    DetailPlan plan;
    plan.observedModels=wall.owner;plan.observedAt=100;
    for(unsigned i=0;i<3;++i) {
        auto owner=std::make_shared<rt::ObservedOwner>(rt::ObservationStamp::Read(600+i));
        owner->Confirm(100,true);
        auto data=std::make_shared<air::Observation>();
        auto desc=std::make_shared<std::vector<air::Part>>(1);
        desc->front().name=L"facade";desc->front().bounds=envelope;
        data->id=601+i;data->parts=desc;data->present={3};
        plan.observed.push_back({data,owner,{{float(30*i),0,0},buildingmotion::Orientation({})}});
    }
    auto source=std::make_shared<Mesh>(3);
    Details ticket;
    const auto complete=[](const auto& t,const auto& b){CompleteDetail(t,b);return true;};
    Refine(source,DetailPlan(plan),ticket,complete);
    CHECK(ticket && ticket->resolved && ticket->resolved->layer && ticket->resolved->layer->guard);
    if(!ticket || !ticket->resolved || !ticket->resolved->layer || !ticket->resolved->layer->guard)return;
    const auto layer=ticket->resolved->layer;
    const auto& page=*layer->extra->pages.front();
    CHECK(page.owners.size()==3 && page.poses.size()==3 && page.faces.size()==576);
    CHECK(rt::ExtraCache::Valid(*layer));
    rt::OwnerMask all,current;
    auto live=layer->guard->Live(100);
    for(unsigned i=0;i<3;++i)CHECK(page.Admit(i,live,all));
    CHECK(all.count()==3 && layer->guard->Covers(all,100));
    // A changed roster must retain exactly the two common, still-live
    // owners while the asynchronous replacement is being calculated.
    plan.observed.erase(plan.observed.begin()+1);
    auto provisional=std::make_shared<Mesh>(4);
    Refine(provisional,DetailPlan(plan),ticket,[](const auto&,const auto&){return true;});
    CHECK(provisional->layer==layer && provisional->suppressed.count()==1 && provisional->suppressed[1]);
    live&=~provisional->suppressed;
    CHECK(page.Admit(0,live,current) && !page.Admit(1,live,current) && page.Admit(2,live,current));
    rt::ObservationStamp::Revoke(601);
    CHECK(!layer->guard->Covers(all,100) && layer->guard->Covers(current,100));
    live=layer->guard->Live(100);
    rt::Page baked;baked.contributors=all;
    CHECK(!baked.Admit(0,live,current));
    CHECK(page.Admit(0,live,current) && !page.Admit(1,live,current) && page.Admit(2,live,current));
    CompleteDetail(ticket,provisional);
    CHECK(ticket->resolved && ticket->resolved->layer->observedAdded==2*ff::Facade::kTotal);
    rt::ObservationStamp::Reset();
    CHECK(!layer->guard->Covers(current,100) && !layer->guard->Live(100).any());
}
void RollingObservationHandoff() {
    namespace rt=crew::gpufx::rays;
    namespace air=crew::buildingair::geometry;
    namespace ff=crew::gpufx::worldgeo::fixture;
    ff::Facade wall;CHECK(wall.Build());
    const auto& surface=wall.owner->names.at(L"facade");
    const buildingdata::Part bounds{{-50,-6,2},{11,6,2},{-19.5f,0,2},30,1};
    DetailPlan plan;
    plan.observedModels=wall.owner;plan.observedAt=100;
    const Placement nearPart{{105,0,0},buildingmotion::Orientation({})};
    CHECK(plan.Defer(wall.owner,L"facade",surface,{},bounds,nearPart,{}));
    for(unsigned i=0;i<3;++i) {
        auto token=std::make_shared<rt::ObservedOwner>(rt::ObservationStamp::Read(1500+i));
        token->Confirm(100,true);
        auto data=std::make_shared<air::Observation>();
        auto parts=std::make_shared<std::vector<air::Part>>(1);
        parts->front().name=L"facade";parts->front().bounds=bounds;
        data->id=1501+i;data->parts=parts;data->present={3};
        plan.observed.push_back({data,token,{{200.f+float(i*20),0,0},buildingmotion::Orientation({})}});
    }
    auto original=std::make_shared<Mesh>(3);
    Details ticket;
    Refine(original,DetailPlan(plan),ticket,[](const auto& t,const auto& b) {
        CompleteDetail(t,b);return true;
    });
    CHECK(ticket && ticket->resolved && ticket->resolved->layer && ticket->resolved->layer->observationOnly);
    if(!ticket || !ticket->resolved || !ticket->resolved->layer || !ticket->resolved->layer->observationOnly)return;
    const auto previous=ticket->resolved->layer;
    CHECK(rt::ExtraCache::Valid(*previous) && rt::ExtraCache::Valid(*previous->observationOnly));
    rt::ExtraCache cache;
    cache.Select(previous->extra,32,4);
    CHECK(cache.built==2);
    // The near building changes, one distant record leaves the roster,
    // another changes its placement without replacing its pointer.
    plan.deferred.front().placement.offset.z=12;
    plan.observed.back().placement.offset.x+=4;
    plan.observed.erase(plan.observed.begin()+1);
    auto fresh=std::make_shared<Mesh>(8);
    fresh->front().albedo[0]=.79f;
    unsigned started=0;
    const auto hold=[&](const auto&,const auto&){++started;return true;};
    Refine(fresh,DetailPlan(plan),ticket,hold);
    CHECK(fresh->layer==previous->observationOnly && fresh->layer->pages.empty());
    CHECK(fresh->layer->extra->residentOnly && fresh->layer->extra->references.empty());
    CHECK(fresh->suppressed.count()==2 && fresh->suppressed[1] && fresh->suppressed[2]);
    const auto live=fresh->layer->guard->Live(101)&~fresh->suppressed;
    rt::OwnerMask used;
    const auto& repeated=*fresh->layer->extra->pages.front();
    CHECK(repeated.Admit(0,live,used) && !repeated.Admit(1,live,used) && !repeated.Admit(2,live,used));
    cache.Select(fresh->layer->extra,32,4);
    CHECK(cache.active==1 && !cache.built);
    rt::ExtraCache empty;
    empty.Select(fresh->layer->extra,32,4);
    CHECK(!empty.active && !empty.built);
    cache.Select(previous->extra,32,4);
    CHECK(cache.active==2 && !cache.built);
    auto pending=ticket;
    auto same=std::make_shared<Mesh>(8);
    same->front().albedo[0]=.79f;
    Refine(same,DetailPlan(plan),ticket,hold);
    CHECK(started==1 && ticket==pending && same->layer==fresh->layer && same->suppressed==fresh->suppressed);
    auto changed=std::make_shared<Mesh>(8);
    changed->front().albedo[0]=.80f;
    Refine(changed,DetailPlan(plan),ticket,hold);
    CHECK(started==2 && ticket!=pending);
    rt::ObservationStamp::Revoke(1500);
    CHECK(!fresh->layer->guard->Covers(used,102));
    CompleteDetail(pending,fresh);
    std::shared_ptr<const Mesh> active=changed;
    CHECK(!ticket->Promote(active) && active->front().albedo[0]==.80f);
    CompleteDetail(ticket,changed);
    CHECK(ticket->Promote(active) && active->front().albedo[0]==.80f);
    CHECK(active->layer && active->layer->observedRoots==1);
    rt::ObservationStamp::Reset();
}
void DeferredStandingParts() {
    namespace rt=crew::gpufx::rays;
    namespace ff=crew::gpufx::worldgeo::fixture;
    ff::Facade wall;
    CHECK(wall.Build());
    const auto& surface=wall.owner->names.at(L"facade");
    const buildingdata::Part envelope{{-50,-6,2},{11,6,2},{-19.5f,0,2},30,1};
    const Placement placement{{45,5,2},buildingmotion::Orientation({})};
    buildingdata::Model model;
    model.parts={Panel(),envelope,envelope,envelope,envelope,envelope};
    model.parts[5].hi[0]+=1;
    model.visualOnly={0,0,0,1,0,0};
    Mesh base(rt::kMaxExtra-12);
    DetailPlan plan;
    PartSurvey survey;
    unsigned probed=0;
    AppendBuilding({},placement,model,6,{1,1,0,1,1,1},{1,1,1,1,0,1},
        [&](unsigned,RigidMove&){++probed;return false;},base,rt::kMaxExtra,
        [](unsigned,const RigidMove*){return false;},[&](unsigned i) {
            return plan.Defer(wall.owner,L"facade",surface,{},model.parts[i],placement,{});
        },&survey);
    CHECK(base.size()==rt::kMaxExtra && survey.matched==6 && !probed);
    CHECK(survey.absent==1 && survey.visual==1 && survey.proxy==1 && survey.overflow==3);
    CHECK(survey.deferred==1 && survey.moving==1 && !survey.exact && !survey.noProxy);
    CHECK(!plan.wanted && plan.deferredFaces==ff::Facade::kTotal && plan.deferred.size()==1);
    CHECK(!plan.Defer(wall.owner,L"facade",surface,{},envelope,placement,{1000,0,0}));
    CHECK(!plan.Defer(wall.owner,L"missing",surface,{},envelope,placement,{}));
    auto previous=plan;
    CHECK(previous.Same(plan));
    previous.deferred.front().placement.offset.x+=1.f;
    CHECK(!previous.Same(plan));
    const auto result=plan.Build(base);
    CHECK(result && result->layer && result->layer->extra);
    if(!result || !result->layer || !result->layer->extra)return;
    CHECK(result->size()==base.size() && !std::memcmp(result->data(),base.data(),base.size()*sizeof(base.front())));
    CHECK(result->layer->pages.empty() && result->layer->extra->triangles==ff::Facade::kTotal);
    rt::PageReceipt receipt;
    receipt.Submit(result,0,15,ff::Facade::kTotal);
    receipt.Retire(14);CHECK(!result->extendedConfirmed.count.load());
    receipt.Retire(15);CHECK(result->extendedConfirmed.count.load()==ff::Facade::kTotal);
    // A previously admitted page cannot move back in the queue.
    auto kept=std::make_shared<rt::ExtraLayer>();
    auto page=std::make_shared<rt::Page>();
    page->faces.push_back(LocalTriangle({0,0,1},{1,0,1},{0,1,1}));
    page->poses.push_back(ModelPose(placement,{}));kept->Add(page);
    StaticIntervals delayed(std::vector<unsigned>{0});
    const auto expanded=BuildExtraLayer(plan.deferred,delayed,kept);
    CHECK(expanded && expanded->pages.size()==2 && expanded->pages[0]==page);
    CHECK(expanded && expanded->triangles==kept->triangles+plan.deferredFaces);
    // Erasing the original source must invalidate the previous ticket.
    Details ticket;
    auto shared=std::make_shared<Mesh>(base);
    Refine(shared,std::move(plan),ticket,[](const auto& t,const auto& b){CompleteDetail(t,b);return true;});
    CHECK(ticket && ticket->resolved && ticket->resolved->layer);
    Refine(shared,{},ticket,[](const auto&,const auto&){return false;});
    CHECK(!ticket && !shared->layer);
}
void ReuseIndexedRanges() {
    namespace rt=crew::gpufx::rays;
    namespace ff=crew::gpufx::worldgeo::fixture;
    // Sixteen independent owner meshes. Each has two retained LOD
    // suffixes and a distant copy which had no BLAS slot left. The two
    // resident suffixes overlap, so the distant copy may use only one.
    Mesh base;
    DetailPlan plan;
    for(unsigned model=0;model<16;++model) {
        ff::Facade facade;
        CHECK(facade.Build());
        for(unsigned i=0;i<7;++i) {
            CHECK(facade.Place(base,plan,float(i),{},float(model)));
            CHECK(facade.Place(base,plan,150.f+float(i),{},float(model)));
        }
        CHECK(facade.Place(base,plan,360.f,{},float(model)));
    }
    CHECK(plan.parts.size()==240 && plan.wanted==121728);
    base.resize(rt::kMaxExtra);
    const auto result=plan.Build(base);
    CHECK(result && result->layer && result->size()==base.size());
    if(!result || !result->layer)return;
    const auto& layer=*result->layer;
    CHECK(layer.pages.size()==rt::kPageCount && layer.unique==16128);
    CHECK(layer.reusedPoses==16 && layer.reusedFaces==8448);
    CHECK(layer.triangles==121344 && layer.instances==240);
    CHECK(layer.extra && layer.extra->triangles==384 && layer.extra->pages.size()==1);
    CHECK(layer.extra && layer.triangles+layer.extra->triangles==plan.wanted);
    CHECK(layer.triangles<=plan.wanted && !std::memcmp(base.data(),result->data(),base.size()*sizeof(rt::Triangle)));
    auto previous=std::make_shared<rt::StaticLayer>();
    for(const auto& page:layer.pages) {
        auto old=std::make_shared<rt::Page>(*page);
        if(page->faces.size()==528) {
            CHECK(old->poses.size()==8 && old->poses.back().centre[0]==360.f);
            old->poses.pop_back();
        } else CHECK(page->faces.size()==480 && page->poses.size()==7);
        previous->Add(old);
    }
    CHECK(previous->triangles==112896 && previous->unique==layer.unique);
    rt::PageCache cache;
    for(unsigned i=0;i<rt::kPageCount;i+=rt::kPageWrites)CHECK(cache.Select(previous));
    CHECK(cache.info.triangles==previous->triangles);
    CHECK(cache.Select(result->layer) && !cache.info.built && cache.info.triangles==layer.triangles);
    CHECK(cache.Select(previous) && !cache.info.built && cache.info.triangles==previous->triangles);
    // No admission is allowed to override a full TLAS placement count.
    StaticIntervals intervals(std::vector<unsigned>(plan.parts.size()));
    auto page=std::make_shared<rt::Page>(*layer.pages.front());
    intervals.Record(plan.parts.front().surface.get(),page,96,576);
    rt::StaticLayer full;
    full.instances=rt::kPageInstances;
    intervals.Reuse(plan.parts,full);
    CHECK(full.reusedPoses==0 && full.instances==rt::kPageInstances);
    std::printf("DXR shared ranges: %u -> %u placements, %u -> %u faces, %u unique, %zu pages\n",
        previous->instances,layer.instances,previous->triangles,layer.triangles,layer.unique,layer.pages.size());
}
void ElasticResidency() {
    namespace rt=crew::gpufx::rays;
    namespace ff=crew::gpufx::worldgeo::fixture;
    constexpr std::uint64_t mib=1ull<<20,stride=49152;
    CHECK(rt::PageAllowance(0,8*mib,0,stride).slots==0);
    CHECK(rt::PageAllowance(16,8192*mib,8192*mib,stride).pressure);
    CHECK(rt::PageAllowance(16,8192*mib,7999*mib,stride).pressure);
    const auto small=rt::PageAllowance(3,8192*mib,1024*mib,stride);
    CHECK(small.slots==3 && small.bytes==rt::LayerBytes(3,stride));
    const auto tight=rt::PageAllowance(400,4096*mib,3960*mib,stride);
    CHECK(tight.slots && tight.slots<400 && tight.bytes<=mib && rt::LayerBytes(tight.slots+1,stride)>mib);
    const auto large=rt::PageAllowance(10000,32768*mib,1024*mib,262144);
    CHECK(large.slots<=rt::kExtraPageLimit && large.bytes<=rt::kMaxExtraLocal);
    auto account=std::make_shared<rt::ResidencyAccount>();
    const auto starting=rt::ResidencyAccount::total.load();
    {
        auto submitted=std::make_shared<rt::ResidencyLease>();
        auto inFlight=submitted;
        CHECK(submitted->Acquire(account,40*mib));
        submitted.reset();
        rt::ResidencyLease replacement;
        CHECK(!replacement.Acquire(account,12*mib));
        CHECK(account->bytes.load()==40*mib);
        inFlight.reset();
        CHECK(replacement.Acquire(account,12*mib));
        CHECK(account->bytes.load()==12*mib && !replacement.Acquire(account,4*mib));
    }
    CHECK(!account->bytes.load() && rt::ResidencyAccount::total.load()==starting);
    const auto fail=[](unsigned){return false;};
    unsigned reserved=0;
    constexpr auto fullWorld=std::size_t(rt::kMaxExtra)*sizeof(rt::Triangle);
    const auto core=rt::PlaceActors(947,8192,514,fullWorld,reserved,fail);
    auto more=rt::AddStaticPoses(core,515,8192,514,fullWorld,reserved,fail);
    CHECK(more.count==rt::kBaseInstances && more.count>=core.count && !more.external);
    more=rt::AddStaticPoses(core,515,8192,514,fullWorld,reserved,[](unsigned){return true;});
    CHECK(more.count==1462 && more.external && reserved==2048);
    const auto saturated=rt::PlaceActors(8192,8192,514,fullWorld,reserved,[](unsigned){return true;});
    CHECK(rt::AddStaticPoses(saturated,500,8192,514,fullWorld,reserved,fail).count==8192);

    // Fill every guaranteed page and placement with 32 different model
    // owners. Each has three extra distant copies of the same rigid part.
    Mesh primary;
    DetailPlan plan;
    for(unsigned model=0;model<32;++model) {
        ff::Facade facade;
        CHECK(facade.Build());
        for(unsigned i=0;i<16;++i)CHECK(facade.Place(primary,plan,150.f+i,{},float(model)));
        for(unsigned i=0;i<3;++i)CHECK(facade.Place(primary,plan,350.f+i,{},float(model)));
    }
    primary.resize(rt::kMaxExtra);
    const auto published=plan.Build(primary);
    CHECK(published && published->layer && published->layer->extra);
    if(!published || !published->layer || !published->layer->extra)return;
    const auto& base=*published->layer;
    const auto& extra=*base.extra;
    CHECK(rt::ExtraCache::Valid(base));
    CHECK(base.pages.size()==32 && base.instances==512 && base.triangles==270336);
    CHECK(extra.references.size()==96 && extra.pages.size()==3 && extra.instances==99);
    CHECK(extra.unique==2304 && extra.triangles==52992 && base.triangles+extra.triangles==plan.wanted);
    CHECK(rt::DemandPages(base.extra,96)==0 && rt::DemandPages(base.extra,97)==1);
    CHECK(rt::DemandPages(base.extra,98)==2 && rt::DemandPages(base.extra,99)==3);
    CHECK(!std::memcmp(primary.data(),published->data(),primary.size()*sizeof(primary[0])));
    rt::PageCache stable;
    for(unsigned i=0;i<8;++i)CHECK(stable.Select(published->layer));
    CHECK(stable.info.triangles==base.triangles && stable.info.instances==512);
    rt::ExtraCache optional;
    optional.Select(base.extra,0,4);
    CHECK(!optional.active && !optional.built);
    optional.Select(base.extra,3,0);
    CHECK(!optional.active && !optional.built);
    optional.Select(base.extra,3,2);
    CHECK(optional.active==2 && optional.built==2);
    optional.Select(base.extra,3,4);
    CHECK(optional.active==3 && optional.built==1 && optional.instances==3);
    optional.Select(base.extra,3,4);
    CHECK(!optional.built);
    optional.Clear();
    CHECK(!optional.layer && !optional.active && !optional.instances && !optional.entries[0].page);
    rt::PageReceipt first,all;
    first.Submit(published,base.triangles,7,5000);
    first.Retire(6);CHECK(!published->extendedConfirmed.count.load());
    first.Retire(7);CHECK(published->extendedConfirmed.count.load()==5000);
    auto replacement=std::make_shared<rt::Scene>(*published);
    all.Submit(published,base.triangles,8,extra.triangles);all.Retire(8);
    CHECK(!replacement->extendedConfirmed.count.load() && published->extendedConfirmed.count.load()==extra.triangles);
    CHECK(published->confirmed.count.load()+published->extendedConfirmed.count.load()==plan.wanted);
    std::printf("DXR elastic residency: primary %u + optional %u, references %zu secondary pages %zu, %llu B\n",
        base.triangles,extra.triangles,extra.references.size(),extra.pages.size(),
        static_cast<unsigned long long>(small.bytes));
}
void ResidencyReviewAndIdentity() {
    namespace rt=crew::gpufx::rays;
    namespace ff=crew::gpufx::worldgeo::fixture;
    CHECK(rt::GrowthTarget(0)==0 && rt::GrowthTarget(97)>=108);
    CHECK(rt::GrowthTarget(rt::kExtraPageLimit)==rt::kExtraPageLimit);
    rt::ResidencyReview review;
    CHECK(review.Due(0,63,0));
    review.Arm(100,63,true);
    CHECK(!review.Due(349,109,63));
    CHECK(review.Due(350,109,63));
    CHECK(!review.Due(351,66,63));
    CHECK(!review.Due(351,109,111));
    review.Arm(100,320,true);
    CHECK(!review.Due(350,345,341) && !review.Due(420,341,341));
    CHECK(!review.Due(450,345,341) && !review.Due(549,345,341));
    CHECK(review.Due(550,345,341));
    review.Arm(400,109,false);
    CHECK(!review.Due(2399,400,63) && review.Due(2400,400,63));

    // The source is a real indexed list with a distinct depth for
    // each placement. Compare complete vertex triplets, never counts
    // alone. One full model is left beyond each of the 32 base pages.
    using Key=std::array<float,9>;
    const auto key=[](Vec3 a,Vec3 b,Vec3 c){return Key{a.x,a.y,a.z,b.x,b.y,b.z,c.x,c.y,c.z};};
    std::vector<Key> original,low,high;
    Mesh mesh;
    DetailPlan plan;
    for(unsigned n=0;n<35;++n) {
        auto shape=std::make_shared<Shapes>();
        auto& part=shape->physical[L"test"].emplace_back();
        for(unsigned i=0;i<560;++i)ff::Facade::Tile(part,.5f*(i%32),.5f*(i/32),.5f);
        auto& surface=shape->names[L"test"];
        CHECK(surface.Add(part.vertices,part.indices.data(),part.indices.size(),false));
        surface.Finish();
        const Placement place{{0,0,10.f+n},buildingmotion::Orientation({})};
        const buildingdata::Part envelope{{0,0,2},{16,9,2},{8,4.5f,2},30,1};
        const auto initial=mesh.size();
        CHECK(ExactPart(surface,{},envelope,place,nullptr,{},mesh,rt::kMaxExtra));
        CHECK(mesh.size()-initial==96);
        CHECK(plan.Include(shape,L"test",surface,{},place,mesh.size()-initial));
        for(std::size_t k=0;k<part.indices.size();k+=3) {
            const auto vertex=[&](unsigned j){return place.World(part.vertices[part.indices[k+j]]);};
            original.push_back(key(vertex(0),vertex(1),vertex(2)));
        }
    }
    for(const auto& t:mesh)low.push_back(key(Point(t.a),Point(t.b),Point(t.c)));
    mesh.resize(rt::kMaxExtra);
    const auto result=plan.Build(mesh);
    CHECK(result && result->layer && result->layer->extra);
    if(!result || !result->layer || !result->layer->extra)return;
    const auto materialize=[&](std::vector<Key>& output,const rt::Page& page) {
        for(const auto& pose:page.poses)for(const auto& face:page.faces) {
            const auto transform=[&](const float* v) {
                return Point(pose.centre)+Point(pose.axis[0])*v[0]+Point(pose.axis[1])*v[1]+Point(pose.axis[2])*v[2];
            };
            output.push_back(key(transform(face.a),transform(face.b),transform(face.c)));
        }
    };
    for(const auto& p:result->layer->pages)materialize(low,*p);
    constexpr std::uint64_t mib=1ull<<20;
    const auto& extra=result->layer->extra;
    CHECK(extra->pages.size()==3 && extra->references.empty());
    const auto pressure=rt::PageAllowance(3,4096*mib,4090*mib,49152);
    const auto spare=rt::PageAllowance(3,4096*mib,2048*mib,49152);
    rt::ExtraCache cache;
    cache.Select(extra,pressure.slots,4);
    CHECK(!cache.active && !cache.instances && low.size()==36128);
    high=low;
    cache.Select(extra,spare.slots,4);
    CHECK(cache.active==3);
    for(unsigned i=0;i<cache.planned;++i) {
        CHECK(cache.mapping[i]!=rt::ExtraCache::missing);
        materialize(high,*cache.entries[cache.mapping[i]].page);
    }
    std::sort(original.begin(),original.end());std::sort(low.begin(),low.end());std::sort(high.begin(),high.end());
    CHECK(original.size()==39200 && original==high);
    CHECK(std::adjacent_find(original.begin(),original.end())==original.end());
    CHECK(std::includes(original.begin(),original.end(),low.begin(),low.end()));
    CHECK(std::includes(high.begin(),high.end(),low.begin(),low.end()));
    std::printf("DXR exact source faces: low-budget %zu high-budget %zu original %zu\n",low.size(),high.size(),original.size());
}
void RollingTerrain() {
    namespace rt=crew::gpufx::rays;
    namespace ff=crew::gpufx::worldgeo::fixture;
    ff::Facade wall;CHECK(wall.Build());
    Details ticket;
    const auto collect=[&](const ff::Facade& source,unsigned room,float x,bool immediate) {
        auto mesh=std::make_shared<Mesh>(rt::kMaxExtra-room-ff::Facade::kWing);
        mesh->front().albedo[0]=float(room);
        DetailPlan plan;
        CHECK(source.Place(*mesh,plan,x));
        CHECK(mesh->size()==rt::kMaxExtra-room);
        Refine(mesh,std::move(plan),ticket,[&](const auto& current,const auto& base){
            if(immediate)CompleteDetail(current,base);
            return true;
        });
        return mesh;
    };
    std::shared_ptr<const Mesh> active=collect(wall,100,0,true);
    CHECK(ticket && ticket->Promote(active));
    CHECK(active->size()==rt::kMaxExtra && active->layer && active->layer->triangles==380);
    const auto prior=active;
    auto growing=collect(wall,70,0,false);
    CHECK(ticket->baseCount==rt::kMaxExtra-70 && !ticket->ready.load());
    CHECK(growing->size()==rt::kMaxExtra && growing->layer==prior->layer);
    CHECK(growing->front().albedo[0]==70 && prior->front().albedo[0]==100);
    CHECK(!std::memcmp(growing->data()+ticket->baseCount,prior->data()+rt::kMaxExtra-100,70*sizeof(rt::Triangle)));
    CompleteDetail(ticket,growing);
    CHECK(ticket->Promote(active) && active->size()==rt::kMaxExtra);
    CHECK(active->layer && active->layer->triangles==410 && active->front().albedo[0]==70);
    auto shrinking=collect(wall,160,0,false);
    CHECK(shrinking->layer==active->layer && shrinking->size()==rt::kMaxExtra-90);
    CompleteDetail(ticket,shrinking);
    CHECK(ticket->Promote(active) && active->layer && active->layer->triangles==320);
    CHECK(active->size()==rt::kMaxExtra && active->front().albedo[0]==160);
    auto moved=collect(wall,110,5,false);
    CHECK(!moved->layer && moved->size()==rt::kMaxExtra-110);
    CompleteDetail(ticket,moved);
    CHECK(ticket->Promote(active));
    ff::Facade replacement;CHECK(replacement.Build());
    const auto changed=collect(replacement,110,5,false);
    CHECK(!changed->layer && changed->size()==rt::kMaxExtra-110);
    auto late=ticket;
    auto destroyed=std::make_shared<Mesh>(200);
    Refine(destroyed,{},ticket,[](const auto&,const auto&){return false;});
    CompleteDetail(late,changed);
    CHECK(!ticket && !destroyed->layer && destroyed->size()==200);
}
void DecodeFailures() {
    namespace ff=crew::gpufx::worldgeo::fixture;
    Shapes shape;
    auto& blocked=shape.physical[L"blocked"].emplace_back();
    ff::Facade::Tile(blocked,1,1,2);
    auto& valid=shape.physical[L"valid"].emplace_back();
    ff::Facade::Tile(valid,0,0,.25f);
    auto& broken=shape.physical[L"broken"].emplace_back();
    ff::Facade::Tile(broken,0,0,.25f);
    broken.indices[1]=998;
    shape.physical[L"duplicate"]={};
    shape.names[L"blocked"].invalid=true;
    auto& large=shape.physical[L"large"].emplace_back();
    for(int i=0;i<20;++i)ff::Facade::Tile(large,float(i),0,.2f);
    shape.late=std::make_shared<DeferredSurfaces>();
    shape.late->roomVertices=8;shape.late->roomIndices=12;shape.late->roomPieces=2;
    DecodeDeferred(shape);
    CHECK(shape.late->names.size()==1 && shape.late->rejected==1 && shape.late->limited==1);
    CHECK(shape.Resolve(L"valid") && shape.Resolve(L"valid")->FineOnly());
    CHECK(!shape.Resolve(L"duplicate") && !shape.Resolve(L"broken") && !shape.Resolve(L"large"));
    CHECK(shape.Resolve(L"blocked")==&shape.names.at(L"blocked") && shape.names.at(L"blocked").invalid);
    CHECK(shape.physical.at(L"large").front().indices.size()==120);
    CHECK(shape.late->vertices==8 && shape.late->indices==12);
}
void BoundedPageUploads() {
    namespace rt=crew::gpufx::rays;
    const auto page=[](unsigned n,unsigned id) {
        auto p=std::make_shared<rt::Page>();
        p->faces.resize(n);p->faces.back().a[0]=float(id);
        p->poses.push_back(ModelPose({{},buildingmotion::Orientation({})},{}));
        return p;
    };
    auto first=std::make_shared<rt::StaticLayer>();
    auto more=std::make_shared<rt::ExtraLayer>();
    for(unsigned i=0;i<4;++i)first->Add(page(i+1,i));
    for(unsigned i=0;i<20;++i)more->Add(page(i+1,i));
    rt::PageCache core;
    CHECK(core.Select(first) && core.info.built==4);
    rt::ExtraCache added;
    added.Select(more,20,rt::PageQuota::After(core,false));
    CHECK(!added.built);
    added.Select(more,20,rt::PageQuota::After(core,true));
    CHECK(added.built==12 && added.active==12);
    rt::PageStaging batch;
    for(unsigned i=0;i<core.info.built;++i)
        CHECK(batch.Add(i+1,batch.primary[i]));
    for(unsigned i=0;i<added.built;++i) {
        CHECK(batch.Add(i+1,batch.extra[i]));
        CHECK(batch.extra[i]%16==0);
    }
    CHECK(batch.Size()<=4096*sizeof(rt::LocalFace));
    CHECK(core.Select(first) && !core.info.built);
    added.Select(more,20,rt::PageQuota::After(core,true));
    CHECK(added.built==8 && added.active==20);
    auto full=std::make_shared<rt::ExtraLayer>();
    for(unsigned i=0;i<12;++i)full->Add(page(1024,i));
    added.Select(full,12,rt::PageQuota::After(core,true));
    CHECK(added.built==4 && added.active==4);
    for(unsigned lag:{0u,1u,2u,3u}) {
        auto quota=rt::PageQuota::Streaming(core,lag);
        rt::PageStaging staged;
        unsigned count=0,at=0;
        while(quota.Consume(rt::kPageFaces)) {
            CHECK(staged.Add(rt::kPageFaces,at));
            ++count;
        }
        CHECK(count==(lag==0 ? 16u : lag==1 ? 8u : 4u));
        if(!lag)CHECK(!staged.Add(1,at));
    }
    for(unsigned n=1;n<=1024;++n) {
        rt::PageStaging upload;
        auto budget=rt::PageQuota::After(core,true);
        unsigned used=0;
        while(budget.Consume(n)) {
            unsigned offset=0;
            CHECK(upload.Add(n,offset) && offset%16==0);
            CHECK(offset+std::size_t(n)*sizeof(rt::LocalFace)<=rt::kPageWrites*rt::kPageFaces*sizeof(rt::LocalFace));
            ++used;
        }
        CHECK(used>=4 && used<=rt::PageQuota::maxWrites);
    }
    unsigned offset=0;
    CHECK(!batch.Add(0,offset) && !batch.Add(1025,offset));
}
void CombinedTreeBudget() {
    namespace rt=crew::gpufx::rays;
    constexpr std::size_t world=rt::kMaxExtra*sizeof(rt::Triangle);
    const auto admit=[](unsigned){return true;};
    const auto decline=[](unsigned){return false;};
    // NW_HILLYCITY_LIGHT recorded 2890 actors and 6495 optional poses.
    // Do not charge them again for unused primary-page placement slots.
    constexpr unsigned actors=2890,poses=6495,others=275+2;
    constexpr auto wide=rt::TopGrowth(actors,poses,8192,others);
    static_assert(wide==9216);
    static_assert(rt::TopGrowth(actors,8192-actors+rt::kActorExtras-others,8192,others)==0);
    static_assert(rt::TopGrowth(8192,8192,8192,514)==16384);
    static_assert(rt::TopGrowth(8192,0,8192,514)==0);
    unsigned reserved=0;
    const auto core=rt::PlaceActors(actors,8192,others,world,reserved,admit);
    CHECK(core.count==actors && reserved==3072);
    const auto denied=rt::AddStaticPoses(core,poses,wide,others,world,reserved,decline);
    CHECK(denied.count>=actors && denied.count+others<=reserved+rt::kActorExtras);
    const auto normal=rt::AddStaticPoses(core,poses,8192,others,world,reserved,admit);
    CHECK(normal.count+others==8192+rt::kActorExtras);
    const auto expanded=rt::AddStaticPoses(core,poses,wide,others,world,reserved,admit);
    CHECK(expanded.count==actors+poses && reserved==wide);
    CHECK(expanded.count+others<=wide+rt::kActorExtras && expanded.external);
    std::printf("DXR combined: mandatory %u, supplementary %u -> %u, allocated %u entries\n",
        actors,normal.count-actors,expanded.count-actors,wide+rt::kActorExtras);
    for(unsigned n:{0u,1u,1096u,1120u,1536u,4100u,8000u,8192u})
        for(unsigned pages:{0u,1u,77u,512u})
            for(unsigned extra:{0u,42u,700u,7300u,8192u})
                for(std::size_t bytesUsed:{std::size_t(0),world/2,world}) {
                    const unsigned mandatory=pages+2;
                    const auto limit=(std::max)(8192u,rt::TopGrowth(n,extra,8192,mandatory));
                    unsigned held=0;
                    const auto base=rt::PlaceActors(n,8192,mandatory,bytesUsed,held,admit);
                    const auto check=[&](const rt::ActorLayout& layout) {
                        const auto end=layout.offset+std::size_t(layout.count+mandatory)*rt::kDescriptorBytes;
                        CHECK(layout.count>=n && layout.count<=n+extra);
                        CHECK(layout.count+mandatory<=limit+rt::kActorExtras);
                        if(layout.external)CHECK(end<=std::size_t(held+rt::kActorExtras)*rt::kDescriptorBytes);
                        else if(layout.tail)CHECK(end<=rt::kTerrainEnd && layout.offset>=rt::kTerrainOffset+bytesUsed);
                        else CHECK(end<=rt::kTerrainOffset);
                    };
                    check(rt::AddStaticPoses(base,extra,limit,mandatory,bytesUsed,held,decline));
                    const auto full=rt::AddStaticPoses(base,extra,limit,mandatory,bytesUsed,held,admit);
                    check(full);CHECK(full.count==n+extra);
                }
}
void AdaptiveSamples() {
    // Exhaust all possible vote combinations in an 8 x 8 group. These
    // are analytical upper bounds including secondary sun visibility.
    for(unsigned sun=0;sun<=64;++sun)for(unsigned gi=0;gi<=64;++gi) {
        const auto packed=sun+gi*256;
        const auto direct=64/(std::max)(1u,packed&255u);
        const auto indirect=64/(std::max)(1u,packed>>8);
        CHECK(sun*direct+2*gi*indirect<=192);
    }
    const auto disk=[](unsigned index) {
        const float k=float(index/2),angle=k*2.39996323f;
        const float t=.125f+k*.381966011f;
        const float r=((index&1) ? -1.f : 1.f)*std::sqrt(t-std::floor(t));
        return Vec3{r*std::cos(angle),r*std::sin(angle),0};
    };
    for(unsigned j=0;j<64;j+=2) {
        const auto a=disk(j),b=disk(j+1);
        CHECK(Dot(a,a)<1.f && a.x==-b.x && a.y==-b.y);
    }
    // Same projection and opaque targets as the --adaptive fixture.
    // The five original samples miss, the neighbour identifies an edge,
    // and the first additional sample hits the object itself.
    const auto atRail=[](unsigned y,float u,float v) {
        const float dz=11.955f/(.8f-.6f*v);
        const float x=.5f/18.f+(.6f+.8f*v)*dz;
        const float h=(179.5f-y)/18.f-u*dz;
        return x>8.98f && x<9.01f && h>-.09f && h<-.07f;
    };
    CHECK(!atRail(180,0.f,0.f) && atRail(181,0.f,0.f));
    for(float u:{-.0065f,.0065f})for(float v:{-.0065f,.0065f})CHECK(!atRail(180,u,v));
    CHECK(atRail(180,disk(0).x*.00919f,disk(0).y*.00919f));
    const auto d=disk(0);
    const float x=.5f/18.f-11.955f*d.x/std::sqrt(1-Dot(d,d));
    CHECK(x>-4.55f && x<-4.43f);
    static_assert(.5f/18.f<.07f && 1.5f/18.f>.07f && 1.5f/18.f<.095f);
}
void ExtendedCachePressure() {
    namespace rt=crew::gpufx::rays;
    auto make=[](unsigned pageCount,float bias) {
        auto layer=std::make_shared<rt::ExtraLayer>();
        for(unsigned i=0;i<pageCount;++i) {
            auto page=std::make_shared<rt::Page>();
            page->faces.reserve(rt::kPageFaces);
            for(unsigned j=0;j<rt::kPageFaces;++j) {
                const float x=float(j%32),y=float(j/32);
                page->faces.push_back(LocalTriangle({x,y,0},{x+1,y,0},{x,y+1,0}));
            }
            // Deliberately identical up to the final vertex.
            page->faces.back().c[2]=float(i)+bias;
            for(unsigned k=0;k<12;++k)
                page->poses.push_back(ModelPose({{float(k),0,0},buildingmotion::Orientation({})},{}));
            layer->Add(std::move(page));
        }
        return layer;
    };
    // The recorded 234 -> 304 page transition formerly had to fit
    // both whole pools in the 48 MiB allowance simultaneously.
    constexpr std::uint64_t stride=61440;
    CHECK(rt::LayerBytes(234,stride)+rt::LayerBytes(304,stride)>rt::kMaxExtraLocal);
    rt::BankLayout layout;
    std::uint64_t charged=0;
    for(unsigned desired:{109u,234u,304u,328u,340u,358u,364u}) {
        const auto add=desired-layout.PrefixForGrowth();
        charged+=rt::LayerBytes(add,stride);
        CHECK(layout.Append(add) && layout.slots==desired);
        CHECK(charged<=rt::kMaxExtraLocal);
        for(unsigned i=0;i<desired;++i) {
            const auto location=layout.locations[i];
            const auto tag=location.Instance()-rt::kExtraTag;
            CHECK((tag>>rt::kBankShift)==location.bank && (tag&0x7ffffu)==location.local*rt::kPageFaces);
            CHECK(location.bank<layout.count && location.local<layout.lengths[location.bank]);
        }
    }
    CHECK(!layout.Append(0) && !layout.Append(rt::kExtraPageLimit));
    rt::ResidencyWindow window;
    CHECK(!window.Shrink(109,358,100));
    CHECK(!window.Shrink(364,358,200));
    CHECK(!window.Shrink(109,358,5000));
    CHECK(!window.Shrink(109,358,10999) && window.Shrink(109,358,11000));
    {
        auto cold=make(3,0),more=make(7,0);
        rt::ExtraCache oldCache,newCache;
        oldCache.Select(cold,3,4);
        newCache.Inherit(oldCache,3);
        newCache.Select(more,7,4);
        CHECK(newCache.active==7 && newCache.built==4);
        for(unsigned i=0;i<3;++i)CHECK(newCache.mapping[i]==oldCache.mapping[i]);
    }
    std::printf("DXR bank replay 109 -> 364 in %u banks, retained bytes %llu\n",
        layout.count,static_cast<unsigned long long>(charged));
    auto before=make(64,0);
    CHECK(before->instances==768 && before->triangles==786432 && before->unique==65536);
    const auto& a=*before->pages[0];
    CHECK(a.geometryKey!=before->pages[1]->geometryKey);
    auto collision=*before->pages[1];
    collision.geometryKey=a.geometryKey;
    CHECK(!a.SameGeometry(collision));
    rt::ExtraCache cache;
    for(unsigned i=0;i<16;++i) {
        cache.Select(before,64,4);
        CHECK(cache.built==4 && cache.active==(i+1)*4);
    }
    cache.Select(before,64,4);
    CHECK(!cache.built && cache.instances==768);
    std::weak_ptr<const rt::Page> old=before->pages.back();
    before.reset();
    auto after=make(64,100);
    for(unsigned i=0;i<16;++i) {
        cache.Select(after,64,4);
        CHECK(cache.built==4 && cache.active==(i+1)*4);
    }
    CHECK(old.expired() && cache.instances==768);
    auto tight=make(12,100);
    cache.Select(tight,64,4);
    CHECK(cache.active==12 && !cache.built && cache.instances==144);
    cache.Select(after,64,0);
    CHECK(cache.active==64 && cache.instances==768 && !cache.built);
    cache.Select(tight,12,4);
    CHECK(cache.active==12 && cache.instances==144 && !cache.built);
    for(unsigned i=12;i<64;++i)CHECK(!cache.entries[i].page);
    cache.Clear();
    CHECK(!cache.layer && !cache.active && !cache.planned && !cache.instances && !cache.built);
    // Old, new and split-view allocations are charged until retirement.
    auto first=std::make_shared<rt::ResidencyAccount>();
    auto second=std::make_shared<rt::ResidencyAccount>();
    auto replacement=std::make_shared<rt::ResidencyAccount>();
    {
        auto submitted=std::make_shared<rt::ResidencyLease>();
        CHECK(submitted->Acquire(first,rt::kMaxExtraLocal));
        rt::ResidencyLease other,retry;
        CHECK(other.Acquire(second,rt::kMaxExtraLocal));
        CHECK(!retry.Acquire(replacement,65536) && !replacement->bytes.load());
        submitted.reset();
        CHECK(retry.Acquire(replacement,65536));
    }
    CHECK(!rt::ResidencyAccount::total.load() && !first->bytes.load() && !second->bytes.load() &&
          !replacement->bytes.load());
}
void StableModelTails() {
    namespace rt=crew::gpufx::rays;
    namespace ff=crew::gpufx::worldgeo::fixture;
    const auto owner=std::make_shared<Shapes>();
    auto& model=owner->physical[L"multi"].emplace_back();
    for(unsigned i=0;i<1072;++i)ff::Facade::Tile(model,.5f*(i%32),.5f*(i/32),.5f);
    auto& surface=owner->names[L"multi"];
    CHECK(surface.Add(model.vertices,model.indices.data(),model.indices.size(),false));
    surface.Finish();
    CHECK(surface.sourceFaces==2144 && surface.faces.size()==96);
    const buildingdata::Part envelope{{0,0,2},{16,17,2},{8,8.5f,2},30,1};
    auto collect=[&](bool close,bool distant) {
        Mesh primary;
        DetailPlan plan;
        std::vector<unsigned> counts;
        for(unsigned i=0;i<4;++i) {
            if((i<2 && !close) || (i>=2 && !distant))continue;
            const Placement pose{{(i>=2 ? 300.f : 0.f)+25.f*(i&1u),0,0},buildingmotion::Orientation({})};
            const auto before=primary.size();
            CHECK(ExactPart(surface,{},envelope,pose,nullptr,{},primary,rt::kMaxExtra));
            const auto emitted=primary.size()-before;
            CHECK(emitted==(i<2 ? 96 : 24));
            plan.Include(owner,L"multi",surface,{},pose,emitted);
            counts.push_back(static_cast<unsigned>(emitted));
        }
        return BuildStaticLayer(plan.parts,counts);
    };
    const auto close=collect(true,false),distant=collect(false,true);
    const auto both=collect(true,true);
    CHECK(close && distant && both);
    if(!close || !distant || !both)return;
    CHECK(close->pages.size()==2 && distant->pages.size()==3 && both->pages.size()==3);
    CHECK(both->sharedPages==2 && both->sharedFaces==2048 && both->unique==2120);
    CHECK(close->triangles==4096 && distant->triangles==4240 && both->triangles==8336);
    CHECK(both->instances==10 && !both->reusedPoses && !both->reusedFaces);
    CHECK(both->pages.front()->faces.size()==72 && both->pages.front()->poses.size()==2);
    CHECK(both->pages[1]->faces.size()==1024 && both->pages[1]->poses.size()==4);
    rt::PageCache cache;
    CHECK(cache.Select(close) && cache.info.built==2);
    CHECK(cache.Select(distant) && cache.info.built==1 && cache.info.triangles==4240);
    CHECK(cache.Select(both) && !cache.info.built && cache.info.triangles==8336);
    CHECK(cache.Select(close) && !cache.info.built && cache.info.triangles==4096);
    const auto singleton=[&](float dx) {
        DetailPlan lone;
        const Placement position{{dx,0,0},buildingmotion::Orientation({})};
        CHECK(lone.Defer(owner,L"multi",surface,{},envelope,position,{}));
        StaticIntervals omitted(std::vector<unsigned>{0});
        return BuildExtraLayer(lone.deferred,omitted);
    };
    rt::ExtraCache extra;
    const auto origin=singleton(0),shift=singleton(35);
    extra.Select(origin,3,4);
    CHECK(extra.active==3 && extra.built==3);
    extra.Select(shift,3,4);
    CHECK(extra.active==3 && extra.built==1);
    CHECK(shift->triangles==2144 && shift->unique==2144);
    std::printf("DXR LOD change: 2 shared pages, 1 new page, %u faces from %u unique triangles\n",
        both->triangles,both->unique);
}
void Bounded() {
    Surface a{},b{};
    a.bounds.Add({0,0,0});b.bounds.Add({1,0,0});
    for(unsigned i=0;i<1000;++i) {
        const float w=(i+1)*.1f;
        (i&1 ? a : b).Offer({{},{},{},w});
    }
    a.Include(b);
    a.Finish();
    CHECK(a.faces.size()==kMeshFaces);
    for(unsigned i=0;i<kMeshFaces;++i)CHECK(Close(a.faces[i].weight,(1000-i)*.1f));
}
void ReadModelNames() {
    constexpr std::size_t page=4096,n=page/sizeof(wchar_t);
    alignas(page) static wchar_t pages[2*n]{};
    auto* boundary=pages+n;
    wchar_t key[128]{};
    struct Query {const wchar_t* start;std::size_t length;};
    std::array<Query,4> seen{};
    std::size_t calls=0;
    bool first=true,second=false;
    auto validate=[&](const wchar_t* at,std::size_t length) noexcept {
        if(calls==seen.size())return false;
        seen[calls++]={at,length};
        if(at<boundary)return first && at>=pages && length<=std::size_t(boundary-at)*sizeof(wchar_t);
        return second && at==boundary && length<=page;
    };
    auto run=[&](const wchar_t* p){calls=0;return ReadName(p,key,validate);};
    CHECK(!run(nullptr) && !calls);
    constexpr wchar_t name[]=L"OFFICE.MdB";
    std::memcpy(pages,name,sizeof(name));
    CHECK(run(pages) && calls==1 && seen[0].length==sizeof(key) && !std::wcscmp(key,L"office"));
    // Last readable wide character is the NUL. The next page rejects all reads.
    auto* end=boundary-std::size(name);
    std::memcpy(end,name,sizeof(name));
    CHECK(run(end) && !std::wcscmp(key,L"office") && calls==1 && seen[0].length==sizeof(name));
    CHECK(!run(boundary-1) && calls==1); // an empty short name must not probe again
    first=false;CHECK(!run(end) && calls==1);
    first=true;
    auto* split=boundary-8;
    std::memcpy(split,name,sizeof(name));
    CHECK(!run(split) && calls==2 && seen[0].start==split && seen[0].length==8*sizeof(wchar_t));
    CHECK(seen[1].start==boundary && seen[1].length==sizeof(key)-seen[0].length);
    second=true;
    CHECK(run(split) && calls==2 && !std::wcscmp(key,L"office"));
    // Replacing a previously checked byte on the second query cannot
    // change the saved prefix: no read overlaps an earlier segment.
    CHECK(ReadName(split,key,[&](const wchar_t* p,std::size_t) noexcept {
        if(p==boundary)split[0]=L'X';
        return true;
    }) && !std::wcscmp(key,L"office"));
    std::fill_n(split,129,L'Z');split[128]=0;
    CHECK(!run(split) && calls==2 && seen[0].length+seen[1].length==sizeof(key));
    split[127]=0;
    CHECK(run(split) && calls==2 && key[126]==L'z' && !key[127]);
    std::fill_n(pages,128,L'N');
    CHECK(!run(pages) && calls==1);
}

void Capture() {
    using namespace crew;
    auto settle=[](unsigned id) {
        timeMs+=101;
        return raycache::Snapshot(id);
    };
    auto put=[](std::size_t offset,const auto& data){std::memcpy(bytes.data()+offset,&data,sizeof(data));};
    put(12,40);put(16,std::uint16_t(12));put(18,std::uint16_t(1));
    put(20,3);put(28,80);put(32,3);put(36,116);
    put(40,terraindig::mdb::kFloat3);put(52,16);put(56,"POSITION");
    const float vertices[]={0,0,0, 1,0,0, 0,1,0};
    constexpr std::uint16_t indices[]={0,1,2};
    put(80,vertices);put(116,indices);
    int handle=1;
    raycache::Begin(37);
    raycache::Capture(&handle,bytes.data());
    raycache::Name(&handle,L"WALL.MDB");
    CHECK(!raycache::Snapshot(38));
    CHECK(!raycache::Snapshot(37));
    const auto first=settle(37);
    CHECK(first && first->names.count(L"wall")==1);
    if(first && !first->names.empty())CHECK(first->names.begin()->second.faces.size()==1);
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"LATE.mdb");
    CHECK(!first->names.count(L"late"));
    // A real place has no static city snapshot. Simulate its independent
    // pack loads, the model's later name binding and the scene unloading.
    const auto memoryBefore=StreamCapture::Total();
    std::shared_ptr<const Shapes> pack;
    StreamNames request;request.render=true;
    CHECK(request.Want(L"Office.MDB"));
    {
        StreamCapture capture(&request);
        int other=8;
        raycache::Capture(&handle,bytes.data());
        raycache::Capture(&other,bytes.data());
        raycache::Name(&other,L"office_hk.mdb");
        raycache::Name(&handle,L"OFFICE.mdb");
        pack=capture.Finish();
        CHECK(pack && pack->names.size()==1 && pack->physical.size()==1 && pack->names.count(L"office"));
        CHECK(capture.ignored==1 && !capture.rejected && capture.Retained()>0);
        CHECK(!first->names.count(L"office")); // independent of static capture
    }
    CHECK(StreamCapture::Total()>memoryBefore && !streamedLoad);
    auto air=pack;
    pack.reset();
    CHECK(air->physical.at(L"office").front().indices.size()==3);
    air.reset();CHECK(StreamCapture::Total()==memoryBefore);
    {
        request.render=false;
        StreamCapture capture(&request);
        raycache::Capture(&handle,bytes.data());
        raycache::Drop(&handle);raycache::Name(&handle,L"office.mdb");
        raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"office.mdb");
        const auto physical=capture.Finish();
        CHECK(physical && physical->physical.at(L"office").size()==1 && physical->names.empty());
        CHECK(capture.noDraft==1 && capture.dropped==1 && !capture.unbound);
        CHECK(!std::strcmp(capture.MissingWhy(L"office"),"no_draft"));
    }
    {
        StreamCapture capture(&request);
        for(int i=0;i<2;++i) {
            raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"Office.mdb");
        }
        const auto ambiguous=capture.Finish();
        CHECK(ambiguous && ambiguous->physical.at(L"office").empty() && !ambiguous->names.count(L"office"));
        CHECK(capture.ambiguous==1 && !std::strcmp(capture.MissingWhy(L"office"),"ambiguous"));
    }
    {
        StreamCapture capture(&request);
        raycache::Capture(&handle,bytes.data());
        put(20,std::uint32_t(kResourceVertices+1));
        raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"office.mdb");
        put(20,3);
        CHECK(capture.Finish()->physical.empty()); // never interpret an incomplete surface as a hole
    }
    {
        StreamCapture capture(&request);
        raycache::Capture(&handle,bytes.data());
        raycache::Capture(&handle,bytes.data()+bytes.size()-1);
        raycache::Name(&handle,L"office.mdb");
        CHECK(capture.Finish()->physical.empty() && capture.badHeader==1);
        CHECK(!std::strcmp(capture.MissingWhy(L"office"),"incomplete"));
    }
    {
        StreamCapture capture(&request);
        raycache::Capture(&handle,bytes.data());
        capture.FailedBuild(&handle);raycache::Name(&handle,L"office.mdb");
        CHECK(capture.Finish()->physical.empty() && capture.failedBuild==1);
    }
    {
        StreamCapture capture(&request);
        raycache::Capture(&handle,bytes.data());
        raycache::Name(&handle,L"");raycache::Name(nullptr,L"office.mdb");
        CHECK(capture.Finish()->physical.empty() && capture.unbound==1 && capture.badName==1 && capture.nullHolder==1);
    }
    CHECK(StreamCapture::Total()==memoryBefore && !streamedLoad);
    raycache::Begin(39);
    raycache::Capture(&handle,bytes.data());
    raycache::Drop(&handle);raycache::Name(&handle,L"OLD.mdb");
    const auto next=settle(39);
    CHECK(next && next->names.empty() && !raycache::Snapshot(37));
    CHECK(first->names.count(L"wall")==1);  // an existing draw stays immutable
    raycache::Begin(40);
    for(int i=0;i<2;++i) {
        raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"wall.mdb");
    }
    const auto ambiguous=settle(40);
    CHECK(ambiguous && !ambiguous->names.empty() && ambiguous->names.begin()->second.invalid);
    raycache::Begin(140);
    const float slat[]={0,0,0,.25f,0,0,0,.25f,0};
    put(80,slat);
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"slat.mdb");
    const auto small=settle(140);
    CHECK(small && small->names.count(L"slat") && small->names.at(L"slat").FineOnly());
    CHECK(small && small->physical.count(L"slat") && small->physical.at(L"slat").front().indices.size()==3);
    put(80,vertices);
    // A high copy cost can exhaust the 65 ms foreground budget even
    // though the physically checked immutable vertices are already held.
    {
    raycache::Begin(141);
    const auto lateBuild=std::atomic_load(&raycache::collecting);
    lateBuild->copyMs=65;
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"late.mdb");
    const auto late=settle(141);
    CHECK(lateBuild->capSkips==1 && late && late->names.empty() && late->physical.size()==1);
    CHECK(late && late->late && !late->Resolve(L"late"));
    if(late && late->late) {
        DecodeDeferred(*late);
        const auto* shape=late->Resolve(L"late");
        CHECK(shape && shape->sourceFaces==1 && !late->Resolve(L"late",false));
        CHECK(late->late->vertices==3 && late->late->indices==3 && !late->late->limited);
        auto previous=late->physical.at(L"late").front();
        const buildingdata::Part bound{{0,0,0},{1,1,0},{.5f,.5f,0},1,1};
        DetailPlan fallback;Mesh mesh;
        CHECK(shape && fallback.FinePart(late,L"late",*shape,{},bound,bound,{{},buildingmotion::Orientation({})},
            nullptr,{},mesh,100)==DetailPlan::FineResult::deferred);
        CHECK(fallback.deferredFaces==1 && mesh.empty() && late->physical.at(L"late").front().indices==previous.indices);
    }
    raycache::Begin(142);
    CHECK(late && late->late && late->late->retired.load() && !late->Resolve(L"late"));
    const auto cancelled=std::atomic_load(&raycache::collecting);
    cancelled->copyMs=66;
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"another.mdb");
    const auto previousMap=settle(142);
    raycache::Begin(41);
    if(previousMap && previousMap->late) {
        DecodeDeferred(*previousMap);
        CHECK(!previousMap->HasLate() && previousMap->late->names.empty());
    } else CHECK(false);
    }
    put(28,130); // position buffer extends beyond the supplied bytes
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"bad.mdb");
    const auto corrupt=settle(41);
    CHECK(corrupt && corrupt->names.empty());
    // Large ground buffers arrive before the named building resources.
    // A matching terrain signature must not consume the building budget.
    put(28,80);
    observed=std::make_shared<terraindig::Destruct>();
    observed->hash=42;
    observed->meshes.push_back({0,0,2048,3588,12,4,{},{},{}});
    raycache::Begin(42);
    put(20,2048);put(32,3588);
    raycache::Capture(&handle,bytes.data());
    raycache::Name(&handle,L"field.mdb");
    const auto build=std::atomic_load(&raycache::collecting);
    CHECK(build && build->skippedGround==1 && !build->vertices && !build->indices && !build->submitted);
    put(20,3);put(32,3);
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"building.mdb");
    CHECK(build->vertices==3 && build->indices==3 && build->submitted==1);
    // A resource that exceeds its own limit on a later piece must
    // not register its valid prefix or crowd out the next resource.
    raycache::Capture(&handle,bytes.data());
    put(20,65535);
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"oversize.mdb");
    CHECK(build->oversized==1 && build->vertices==3);
    put(20,3);
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"later.mdb");
    const auto filtered=settle(42);
    CHECK(filtered && filtered->names.size()==2 && filtered->names.count(L"building") && filtered->names.count(L"later"));
    // A signature from the previous map is not authoritative on another.
    raycache::Begin(43);
    const auto changed=std::atomic_load(&raycache::collecting);
    CHECK(changed && changed->terrain.empty());
    ++changed->working;
    CHECK(!raycache::Snapshot(43));
    --changed->working;
    CHECK(!settle(43));
    timeMs+=1500;
    CHECK(raycache::Snapshot(43)!=nullptr);
    observed.reset();
    // In the city preload, unrelated geometry can arrive before the
    // map's first holder callback. Keep the bulk of the budget unused.
    raycache::Begin(44);
    readableBytes=bytes.size();
    put(20,3312);
    int anonymous[453]{};
    for(auto& resource:anonymous)raycache::Capture(&resource,bytes.data());
    const auto stage=std::atomic_load(&raycache::collecting);
    CHECK(!stage->namesSeen && !stage->vertices && !stage->submitted);
    CHECK(stage->copiedVertices==453*3312 && stage->copiedMeshes==453);
    CHECK(stage->pending.size()==453 && !stage->pending.begin()->second.pieces.empty());
    CHECK(!raycache::Snapshot(44)); // first render request, before the archive's warm pass
    put(20,3);
    int walls[256]{};
    for(auto& wall:walls)raycache::Capture(&wall,bytes.data());
    CHECK(!stage->vertices && !stage->holders);
    for(int i=0;i<256;++i) {
        const auto name=std::to_wstring(i)+L".mdb";
        raycache::Name(&walls[i],name.c_str());
    }
    CHECK(stage->firstHolderMeshes==709 && stage->holders==256 && stage->vertices==768);
    raycache::Drop(&anonymous[450]);
    CHECK(stage->retired==1 && !stage->pending.count(&anonymous[450]));
    CHECK(!raycache::Snapshot(44));
    const auto late=settle(44);
    CHECK(late && late->names.size()==256 && late->names.count(L"255"));
    // Hitting the temporary copy ceiling on the second mesh rejects the
    // complete model. An address reused by another model starts fresh.
    raycache::Begin(46);
    const auto capped=std::atomic_load(&raycache::collecting);
    capped->copiedVertices=kStageVertices-3;
    raycache::Capture(&handle,bytes.data());raycache::Capture(&handle,bytes.data());
    raycache::Name(&handle,L"tail.mdb");
    CHECK(capped->stageSkips==1 && capped->shapes->names.empty());
    capped->copiedVertices=0;
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"after.mdb");
    const auto after=settle(46);
    CHECK(after && after->names.size()==1 && after->names.count(L"after"));
    // A deterministic overlap. Suspend the copy after the slot has
    // been claimed and inject the other loader's calls at that point.
    raycache::Begin(47);
    duringCopy=[]() {
        raycache::Name(&overlapHandle,L"ready.mdb");
        std::atomic_load(&raycache::collecting)->firstRequest=0;
        CHECK(!raycache::Snapshot(47));
    };
    raycache::Capture(&overlapHandle,bytes.data());
    const auto overlap=settle(47);
    CHECK(overlap && overlap->names.size()==1 && overlap->names.count(L"ready"));
    raycache::Begin(48);
    duringCopy=[]() {
        raycache::Name(&overlapHandle,L"gone.mdb");
        raycache::Drop(&overlapHandle);
        raycache::Capture(&overlapHandle,bytes.data());
        raycache::Name(&overlapHandle,L"reused.mdb");
    };
    raycache::Capture(&overlapHandle,bytes.data());
    const auto reuse=settle(48);
    CHECK(reuse && reuse->names.size()==1 && reuse->names.count(L"reused"));
    // Preserve the 1.5M hard cap while protecting late small structures
    // from an expensive run of early named scenery. Count entire models
    // even when each piece would individually fit.
    CHECK(!LargeBurst(0,kBurstVertices,3,3000,3));
    CHECK(LargeBurst(0,kBurstVertices+1,3,3000,3));
    CHECK(LargeBurst(0,3,kBurstVertices*3+1,3,kSmallVertices*3+1));
    CHECK(!LargeBurst(1,kBurstVertices+1,3,3000,3));
    CHECK(!LargeBurst(0,kBurstVertices+1,3,kSmallVertices,3));
    raycache::Begin(45);
    const auto burst=std::atomic_load(&raycache::collecting);
    raycache::Name(&handle,L"start.mdb");
    burst->vertices=kBurstVertices;
    put(20,1100);
    raycache::Capture(&handle,bytes.data());
    raycache::Capture(&handle,bytes.data());
    raycache::Name(&handle,L"large.mdb");
    CHECK(burst->burstSkips==1 && burst->holders==1 && burst->vertices==kBurstVertices);
    put(20,3);
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"small.mdb");
    raycache::Name(&handle,L"duplicated.mdb");
    CHECK(burst->holders==2);
    put(20,3200);
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"still.large.mdb");
    CHECK(burst->burstSkips==2);
    raycache::Capture(&handle,bytes.data());raycache::Name(&handle,L"large.again.mdb");
    const auto balanced=settle(45);
    CHECK(balanced && balanced->names.size()==2 && balanced->names.count(L"small") && balanced->names.count(L"large.again"));
    readableBytes=148;
    raycache::Begin(0);
    CHECK(!raycache::Snapshot(45));
}
} // namespace
int main() {
    Parts();Lifecycle();Selection();Ownership();SplitViews();ActorsTest();ExpandedActors();AdaptiveActorScan();HistoryDecisions();PackedActors();StreamGround();Ground();IndexedModel();IndexedRefinement();StaticPages();FineOnlyFaces();ObservedCasters();PerOwnerWithdrawal();RollingObservationHandoff();DeferredStandingParts();ReuseIndexedRanges();ElasticResidency();ResidencyReviewAndIdentity();RollingTerrain();DecodeFailures();BoundedPageUploads();CombinedTreeBudget();AdaptiveSamples();ExtendedCachePressure();StableModelTails();Bounded();ReadModelNames();Capture();
    std::printf("DXR world geometry: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
