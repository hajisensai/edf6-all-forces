// The game behind the voxel buildings (src/voxel_world.cpp) over a game that is not there: who is where. Both the players and what moves are
// looked up once a frame; the worlds are moved within one, people and all, and from then on nobody is where he was found.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "voxel_world.h"
#include "voxel_city.h"
#include "voxel_movers.h"
#include "blast_effects.h"
#include "collision_group_native.h"
#include "config.h"
#include "edf_layout.h"
#include "firstperson.h"
#include "map_packs.h"
#include "net_object_resolve.h"
#include "netprobe.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "plugin_net.h"
#include "scene.h"
#include "streamworld.h"
#include "streamworld_props.h"
#include "support_net.h"
#include "terrain_destruct.h"
#include <Windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <vector>

namespace {
using Byte=unsigned char;
int failures=0,checks=0;
void Check(bool ok,const char* what) noexcept { ++checks;if(!ok){++failures;std::printf("FAILED %s\n",what);} }
#define CHECK(x) Check((x),#x)

ULONGLONG frame=1;
bool room=false;                                 // in a session
constexpr int kSoldiers=2;
alignas(16) Byte soldiers[kSoldiers][0x2000]{};
constexpr int kSlot=3;                           // of the second one, in the room
int resolved=0;                                  // times the room was asked who is where

template<class T> void Put(void* p,std::size_t at,const T& v) noexcept { std::memcpy(static_cast<Byte*>(p)+at,&v,sizeof v); }
void Stand(int who,float x,float y,float z) noexcept {
    const float at[3]={x,y,z};
    std::memcpy(soldiers[who]+crew::kPosition,at,sizeof at);
}
// Of the test alone: what it calls none of must not be reached.
[[noreturn]] void Unasked(const char* what) noexcept { std::printf("FAILED %s was called\n",what);std::fflush(stdout);std::_Exit(1); }
}  // namespace

namespace crew::voxel { int VoxelWorking(unsigned long*,int) noexcept { return 0; } }     // src/voxel_runtime.cpp: nobody at work
namespace crew {
unsigned char* image=nullptr;
void Log(const char*,...) noexcept {}
const Config& Cfg() noexcept { static const Config c;return c; }
ULONGLONG GameFrame() noexcept { return frame; }
bool InSession() noexcept { return room; }
bool OnlineHostOnly() noexcept { return true; }
unsigned char* PlayerHuman() noexcept { return soldiers[0]; }
int LocalPlayers(unsigned char** out,int) noexcept { out[0]=soldiers[0];return 1; }
bool ResolveNetRefs(const unsigned char* const* refs,const NetLife*,unsigned n,NetResolved* out) noexcept {
    ++resolved;
    Byte mine[netref::kBytes];
    netref::MakePlayer(kSlot,mine);
    for(unsigned i=0;i<n;++i) {
        out[i].found=!std::memcmp(refs[i],mine,sizeof mine);
        out[i].obj.obj=out[i].found ? soldiers[1] : nullptr;
    }
    return true;
}
bool SenderOwnsSlot(int slot,const char*) noexcept { return slot==kSlot; }
const char* SupportPeerPuid(std::uint32_t) noexcept { return "peer"; }
void BlastEffectsStruck(const float*,float,float) noexcept { Unasked("BlastEffectsStruck"); }
bool StreamWorldDugGround(float,float,float*) noexcept { return false; }
void StreamWorldPropFell(unsigned char*,const float*) noexcept { Unasked("StreamWorldPropFell"); }
void StreamWorldPropGone(std::uint64_t) noexcept { Unasked("StreamWorldPropGone"); }
bool StreamWorldPropSite(std::uint64_t,float*,float*,std::shared_ptr<const voxel::Origin>*) noexcept { return false; }
void TerrainBuildingGround(float,GroundPoint*,std::size_t) noexcept {}
bool TerrainGroundUnder(float,float,float,float,float&) noexcept { return false; }
namespace mappacks {
int Ensure(const Name*,int) noexcept { return -1; }
LeaseState PollLease(int) noexcept { return LeaseState::kFailed; }
void ReleaseLease(int) noexcept {}
int PackNumber(Kind,const wchar_t*) noexcept { return -1; }
}
namespace plugin_net {
std::uint32_t HostPeer() noexcept { return 0; }
bool Send(std::uint32_t,const void*,std::size_t) noexcept { return false; }
std::uint32_t Broadcast(const void*,std::size_t) noexcept { return 0; }
bool SendHost(const void*,std::size_t) noexcept { return false; }
std::uint32_t BroadcastState(std::uint32_t,const void*,std::size_t) noexcept { return 0; }
}
namespace voxel {
namespace {
struct EmptyPort final : Port {                  // nothing has fallen
    ShapeHandle MakeShape(const std::vector<Block>&) noexcept override { return {}; }
    void Release(ShapeHandle) noexcept override {}
    BodyHandle MakeStatic(ShapeHandle,const Pose&,const BodyLook&) noexcept override { return {}; }
    BodyHandle MakeDynamic(ShapeHandle,const Pose&,const Mass&,const BodyLook&,bool) noexcept override { return {}; }
    bool SetShape(BodyHandle,ShapeHandle) noexcept override { return false; }
    void Destroy(BodyHandle) noexcept override {}
    bool Read(BodyHandle,Pose*,Motion*) noexcept override { return false; }
    void SetMotion(BodyHandle,const Motion&) noexcept override {}
    void SetMass(BodyHandle,const Mass&) noexcept override {}
    void Freeze(BodyHandle,const Pose&) noexcept override {}
    void Harden(BodyHandle) noexcept override {}
    bool Fallen(BodyHandle) const noexcept override { return false; }
    void Keyframe(BodyHandle,const Pose&,float) noexcept override {}
    bool ShowStock(const BodyLook&,bool) noexcept override { return false; }
    bool Stock(const BodyLook&,std::vector<StockBody>*) noexcept override { return false; }
    bool Ray(const float*,const float*,RayMet*) noexcept override { return false; }
    void SetOwner(BodyHandle,void*) noexcept override {}
    void WakeNear(const float*,const float*) noexcept override {}
};
}
Port& GamePort() noexcept { static EmptyPort p;return p; }
bool StockLook(void*,const std::shared_ptr<const StockParts>&,BodyLook*,std::string*) noexcept { return false; }
bool CitySite(BuildingKey,Placement*) noexcept { return false; }
void CityGone(const Placement&) noexcept {}
void CityFell(const Placement&) noexcept {}
void CityShed(const Placement&,std::uint32_t) noexcept {}
bool RenderReady() noexcept { return false; }
std::uint32_t RenderDevice() noexcept { return 0; }
bool PublishDraws(std::shared_ptr<const DrawTable>) noexcept { return false; }
Readback StockModelOf(const void*,const Pose&,const std::shared_ptr<const StockParts>&,std::shared_ptr<const std::vector<StockMesh>>*) noexcept { return Readback::refused; }
bool FractureLayout(VertexLayout*) noexcept { return false; }
void QueueBuild(BuildJob&&) noexcept {}
void GrowCull(const void*,const float*,const float*) noexcept {}
std::uint32_t Surface::BuiltVersion() const noexcept { return 0; }
std::uint32_t Surface::FailedVersion() const noexcept { return 0; }
void Surface::Flip() noexcept {}
std::shared_ptr<const SurfaceDraws> Surface::Shown() const noexcept { return nullptr; }
std::uint32_t net::PoseKeys::Of(BuildingKey,std::uint32_t) { return 1; }
}
}  // namespace crew

namespace {
// A physics world with one body that moves, on a layer a wall stops.
constexpr std::uint32_t kBody=5;
struct World {
    std::vector<Byte> world=std::vector<Byte>(0x400),bodies=std::vector<Byte>(crew::voxel::movers::kBodyStride*8),motions=std::vector<Byte>(crew::voxel::movers::kMotionStride*4),
                      physics=std::vector<Byte>(0x100),wrapper=std::vector<Byte>(0x20),filter=std::vector<Byte>(0x200);
    World() {
        namespace m=crew::voxel::movers;
        Put(world.data(),m::kBodies,bodies.data());Put(world.data(),m::kBodyCount,std::uint32_t{8});
        Put(world.data(),m::kMotions,motions.data());Put(world.data(),m::kMotionRoom,std::uint32_t{4});Put(world.data(),m::kMotionPeak,std::uint32_t{2});
        Byte* const b=bodies.data()+kBody*m::kBodyStride;
        Put(b,m::kId,kBody);Put(b,m::kFlags,std::uint32_t{2});Put(b,m::kMotion,std::uint32_t{1});Put(b,m::kNext,kBody);Put(b,m::kFilter,std::uint32_t{4});
        b[m::kInBroadphase]=1;
        Put(motions.data()+m::kMotionStride,m::kFirstBody,kBody);motions[m::kMotionStride+m::kInUse]=1;
        for(int layer=0;layer<32;++layer)Put(filter.data(),0x24+4*static_cast<std::size_t>(layer),~std::uint32_t{0});
        Put(physics.data(),0x68,world.data());
        Put(wrapper.data(),8,filter.data());
        Put(crew::image,0x20B2958,physics.data());
        Put(crew::image,crew::collisiongroup::kGroupFilterWrapper,wrapper.data());
    }
    void At(float x) noexcept {                    // its box, a metre each way
        const float raw[6]={x+1,2,1,-1,x-1,0};      // swshift::AabbOf
        Put(bodies.data()+kBody*crew::voxel::movers::kBodyStride,crew::voxel::movers::kAabb,raw);
    }
};
std::size_t NearIt(float x) {
    const float low[3]={x-2,-1,-2},high[3]={x+2,3,2};
    std::vector<crew::voxel::Somebody> who;
    crew::voxel::GameWorld().Near(low,high,&who);
    return who.size();
}
constexpr float kMove=32768.0f;

void Players() {
    crew::voxel::World& w=crew::voxel::GameWorld();
    const float house[3]={10,0,0},moved[3]={10-kMove,0,0};
    Stand(0,0,0,0);
    ++frame;
    CHECK(w.Player(house)==10.0f);
    // Within the frame the worlds move, he with them: the same house is as near as it was, from the very next question on.
    Stand(0,-kMove,0,0);
    crew::voxel::WorldMoved();
    CHECK(w.Player(moved)==10.0f);
    Stand(0,-kMove+4,0,0);
    CHECK(w.Player(moved)==10.0f);               // once a frame, else: whoever asks has the same answer
    ++frame;
    CHECK(w.Player(moved)==6.0f);
    // The same of the room's others.
    room=true;
    Stand(1,-kMove+30,0,0);
    ++frame;
    const int asked=resolved;
    CHECK(crew::voxel::GameWire().Distance(7,moved)==20.0f);
    CHECK(resolved>asked);
    Stand(1,30,0,0);
    crew::voxel::WorldMoved();
    CHECK(crew::voxel::GameWire().Distance(7,house)==20.0f);
    room=false;
}
void Movers() {
    World world;
    world.At(0);
    ++frame;
    crew::voxel::GameWorld().Frame();
    CHECK(NearIt(0)==1);
    CHECK(NearIt(-kMove)==0);
    // Moved with the world in the middle of a tick, after somebody asked: found where he is now, and nowhere else.
    world.At(-kMove);
    crew::voxel::WorldMoved();
    CHECK(NearIt(-kMove)==1);
    CHECK(NearIt(0)==0);
}
}  // namespace

int main() {
    crew::image=static_cast<Byte*>(VirtualAlloc(nullptr,0x20C0000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    if(crew::image==nullptr)return 2;
    Players();
    Movers();
    std::printf("voxel world: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
