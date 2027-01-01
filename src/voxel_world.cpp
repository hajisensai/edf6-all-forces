// The game behind the voxel buildings' seams (voxel_world.h; voxel_yard.h Screen, World, Wire).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "voxel_world.h"
#include "voxel_movers.h"
#include "voxel_city.h"
#include "voxel_runtime.h"
#include "blast_effects.h"
#include "collision_group_native.h"
#include "config.h"
#include "edf_layout.h"
#include "firstperson.h"
#include "gravity_logic.h"
#include "map_packs.h"
#include "map_spawn.h"
#include "memory.h"
#include "nav_changes.h"
#include "net_object_resolve.h"
#include "netprobe.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "plugin_net.h"
#include "scene.h"
#include "streamworld.h"
#include "streamworld_props.h"
#include "streamworld_shift_logic.h"
#include "support_net.h"
#include "terrain_destruct.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

namespace crew::voxel {
namespace {
using Byte=unsigned char;

// ---------------------------------------------------------------------------------------------------- the picture
int fractureLease=-1;

class GameScreenSide final : public Screen {
public:
    bool Ready() noexcept override { return RenderReady(); }
    Readback Fracture(VertexLayout* out) noexcept override {
        switch(fractureLease<0 ? mappacks::LeaseState::kFailed : mappacks::PollLease(fractureLease)) {
        case mappacks::LeaseState::kReady: return FractureLayout(out) ? Readback::ready : Readback::refused;
        case mappacks::LeaseState::kWaiting: return Readback::waiting;
        default: return Readback::refused;      // map_packs said why
        }
    }
    Readback Model(const Placement& at,std::shared_ptr<const std::vector<StockMesh>>* out) noexcept override {
        return StockModelOf(at.renderObject,at.pose,at.origin ? at.origin->Parts() : nullptr,out);
    }
    void Queue(std::shared_ptr<Surface> surface,SurfaceJob&& job) noexcept override { QueueBuild(BuildJob{std::move(surface),std::move(job)}); }
    std::uint32_t Device() noexcept override { return RenderDevice(); }
    std::uint32_t Built(const Surface& surface) noexcept override { return surface.BuiltVersion(); }
    std::uint32_t Failed(const Surface& surface) noexcept override { return surface.FailedVersion(); }
    std::shared_ptr<const SurfaceDraws> Flip(Surface& surface) noexcept override { surface.Flip();return surface.Shown(); }
    bool Publish(std::shared_ptr<const DrawTable> table) noexcept override { return PublishDraws(std::move(table)); }
    void GrowCull(const void* renderObject,const float low[3],const float high[3]) noexcept override { voxel::GrowCull(renderObject,low,high); }
};

// ---------------------------------------------------------------------------------------------------- the players
struct Player { int slot=-1;float at[3]{}; };
ULONGLONG playersOf=~0ull;                      // the frame Players is of
const std::vector<Player>& Players() noexcept {        // of the room (offline: this machine's), once a frame
    static std::vector<Player> found;
    if(playersOf==GameFrame())return found;
    playersOf=GameFrame();
    found.clear();
    const auto add=[&](const void* human,int slot) {
        if(human==nullptr || !Readable(human,kPosition+12))return;
        Player p;p.slot=slot;
        std::memcpy(p.at,static_cast<const Byte*>(human)+kPosition,sizeof p.at);
        found.push_back(p);
    };
    if(InSession()) {
        for(int first=0;first<netref::kPlayerSlots;first+=static_cast<int>(kMaxNetRefs)) {
            Byte bytes[kMaxNetRefs][netref::kBytes];
            const Byte* refs[kMaxNetRefs]{};
            NetLife lives[kMaxNetRefs]{};
            NetResolved out[kMaxNetRefs];
            unsigned n=0;
            for(;n<kMaxNetRefs && first+static_cast<int>(n)<netref::kPlayerSlots;++n) {
                netref::MakePlayer(first+static_cast<int>(n),bytes[n]);
                refs[n]=bytes[n];lives[n]=NetLife::present;
            }
            if(!ResolveNetRefs(refs,lives,n,out))break;
            for(unsigned i=0;i<n;++i)if(out[i].found)add(out[i].obj.obj,first+static_cast<int>(i));
        }
    }
    if(found.empty()) {
        Byte* humans[4]{};
        const int n=LocalPlayers(humans,4);
        for(int i=0;i<n;++i)add(humans[i],-1);
        if(n<=0)add(PlayerHuman(),-1);
    }
    return found;
}
float Apart(const float a[3],const float b[3]) noexcept { return std::hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2]); }

// ---------------------------------------------------------------------------------------------------- the world
constexpr std::size_t kPhysics=0x20B2958,kPhysicsWorld=0x68;
constexpr std::size_t kLayerRows=0x24;                 // of the group filter (docs/re/havok-group-filter-re.md)

class GameWorldSide final : public World {
public:
    bool Host() const noexcept override { return OnlineHostOnly(); }
    void Ground(float about,GroundPoint* points,std::size_t count) noexcept override {
        TerrainBuildingGround(about,points,count);
        for(std::size_t i=0;i<count;++i)if(StreamWorldDugGround(points[i].x,points[i].z,&points[i].height)) {
            points[i].dug=true;                 // the streamed ground is over the foot of all that was put on it: under it is dug
            points[i].is=GroundKnown::yes;
        }
    }
    bool Floor(float x,float z,float low,float high,float* height) noexcept override {
        return StreamWorldDugGround(x,z,height) || TerrainGroundUnder(x,z,low,high,*height);
    }
    void Frame() noexcept override { asked_=false; }
    // Whatever moves and would be stopped by a wall, but for the blocks that fell: people, vehicles, corpses, containers. The world's moving
    // bodies are gone through once a tick, when the first asks.
    void Near(const float low[3],const float high[3],std::vector<Somebody>* out) override {
        if(!asked_){Gather();asked_=true;}
        for(const Somebody& s:movers_) {
            bool touch=true;
            for(int a=0;a<3;++a)touch=touch && s.low[a]<=high[a] && s.high[a]>=low[a];
            if(touch)out->push_back(s);
        }
    }
    bool Look(const Placement& at,BodyLook* out,std::string* why) noexcept override { return StockLook(at.object,at.origin ? at.origin->Parts() : nullptr,out,why); }
    void Struck(BuildingKey building,const float point[3],float kg,float speed) noexcept override {
        const float damage=gravmath::ImpactDamage(kg,speed,Cfg().gravityDamage);
        BlastEffectsStruck(point,kStruckRadius,damage);
        Log("VOXEL struck key=%llx at=%.1f,%.1f,%.1f kg=%.0f speed=%.1f damage=%.1f",static_cast<unsigned long long>(building),
            point[0],point[1],point[2],kg,speed,damage);
    }
    void Changed(const float low[3],const float high[3]) noexcept override { navchanges::Changed(low[0],low[2],high[0],high[2]); }
    // As the stock leaves one that is destroyed.
    void Gone(const Placement& at) noexcept override {
        auto* const object=static_cast<Byte*>(at.object);
        if(object==nullptr || !Readable(object,mapspawn::kObjSpan,true))return;
        object[mapspawn::kObjDestroyed]=1;
        const float none=0;
        std::memcpy(object+mapspawn::kObjHp,&none,sizeof none);
        if(OfCity(at.building))CityGone(at);
    }
    void Nothing(BuildingKey building) noexcept override { if(!OfCity(building))StreamWorldPropGone(building); }
    void Fell(const Placement& at) noexcept override {
        if(OfCity(at.building))CityFell(at);
        else StreamWorldPropFell(static_cast<Byte*>(at.object),at.pose.position);
    }
    void Shed(const Placement& at,std::uint32_t part) noexcept override { CityShed(at,part); }
    // As the stock's slot 17 (0x127020): no durability to begin with, by the mission's word (0x127950) or its class's; or the class that takes no hit.
    bool Invincible(const Placement& at) const noexcept override {
        constexpr std::size_t kMostHp=0x198,kClass=0x1C8;
        constexpr std::int32_t kGround=3;
        const auto* const object=static_cast<const Byte*>(at.object);
        if(object==nullptr || !Readable(object,mapspawn::kObjSpan))return false;
        const auto* const type=At<const std::int32_t*>(object,kClass);
        return !(At<float>(object,kMostHp)>0) || (Readable(type,sizeof *type) && *type==kGround);
    }
    bool Destroyed(const Placement& at) const noexcept override {
        const auto* const object=static_cast<const Byte*>(at.object);
        return object!=nullptr && Readable(object,mapspawn::kObjSpan) && object[mapspawn::kObjDestroyed]!=0;
    }
    float Player(const float at[3]) const noexcept override {
        float best=1e30f;
        for(const voxel::Player& p:Players())best=(std::min)(best,Apart(p.at,at));
        return best;
    }
    bool Site(BuildingKey building,Placement* at) noexcept override {
        if(OfCity(building))return CitySite(building,at);
        at->building=building;
        return StreamWorldPropSite(building,at->pose.position,at->pose.rotation,&at->origin);
    }
    int Working() const noexcept override { unsigned long threads[8];return VoxelWorking(threads,8); }
    void Say(const std::string& line) noexcept override { Log("%s",line.c_str()); }
private:
    void Gather() {
        movers_.clear();
        const Byte* const physics=At<const Byte*>(image,kPhysics);
        const Byte* const world=physics!=nullptr ? At<const Byte*>(physics,kPhysicsWorld) : nullptr;
        const Byte* const filter=static_cast<const Byte*>(collisiongroup::Filter());
        if(world==nullptr || filter==nullptr)return;
        const std::uint32_t stopped=At<std::uint32_t>(filter,kLayerRows+4*std::size_t{kStandingLayer});     // by a wall, a bit a layer
        movers::Gather(world,stopped,[&](const Somebody& s) { if(!GamePort().Fallen({s.body}))movers_.push_back(s); });
    }
    std::vector<Somebody> movers_;
    bool asked_=false;
    static constexpr float kStruckRadius=0.45f;        // m: whom the block is in, and nobody beside them
};

// ---------------------------------------------------------------------------------------------------- the room
net::PoseKeys poseKeys;                                // of the state messages; 0 is the switch's
static_assert(net::PoseKeys::kMost+1==plugin_net::kStateObjects);

class GameWireSide final : public Wire {
public:
    std::uint32_t HostPeer() const noexcept override { return plugin_net::HostPeer(); }
    bool Send(std::uint32_t peer,const net::Bytes& b) noexcept override { return plugin_net::Send(peer,b.data(),b.size()); }
    void Broadcast(const net::Bytes& b) noexcept override { plugin_net::Broadcast(b.data(),b.size()); }
    void BroadcastState(BuildingKey key,std::uint32_t part,const net::Bytes& b) noexcept override {
        plugin_net::BroadcastState(plugin_net::StateKey(plugin_net::StateStream::voxelPose,poseKeys.Of(key,part)),b.data(),b.size());
    }
    void SendHost(const net::Bytes& b) noexcept override { plugin_net::SendHost(b.data(),b.size()); }
    float Distance(std::uint32_t peer,const float at[3]) const noexcept override {
        const char* const puid=SupportPeerPuid(peer);
        float best=1e30f;
        if(puid!=nullptr)for(const Player& p:Players())if(p.slot>=0 && SenderOwnsSlot(p.slot,puid))best=(std::min)(best,Apart(p.at,at));
        return best;
    }
};
}  // namespace

Screen& GameScreen() noexcept { static GameScreenSide& s=*new GameScreenSide;return s; }
World& GameWorld() noexcept { static GameWorldSide& s=*new GameWorldSide;return s; }
void WorldMoved() noexcept { playersOf=~0ull;GameWorld().Frame(); }
Wire& GameWire() noexcept { static GameWireSide& s=*new GameWireSide;return s; }

bool HasFracturePack() noexcept {
    return mappacks::PackNumber(mappacks::Kind::kModel,kFractureModel)>=0;
}
void AskFracture() noexcept {
    if(fractureLease!=-1)return;
    const mappacks::Name name{mappacks::Kind::kModel,kFractureModel};
    if(!HasFracturePack()) {
        fractureLease=-2; // missing for this scene, retry on the next map
        Log("VOXEL FRACTURE no map pack has %ls: no building breaks into cells",kFractureModel);
    }
    else fractureLease=mappacks::Ensure(&name,1);
}
void DropFracture() noexcept {
    if(fractureLease>=0)mappacks::ReleaseLease(fractureLease);
    fractureLease=-1;
}
void SaySwitch(const void* bytes,std::size_t size) noexcept {
    plugin_net::BroadcastState(plugin_net::StateKey(plugin_net::StateStream::voxelPose,0),bytes,size);
}
void ForgetPeers() noexcept { poseKeys.Clear(); }

}  // namespace crew::voxel
