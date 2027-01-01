// The streamed world's terrain blocks at run time (streamworld.h; docs/re/streamworld-re.md §1.2, §1.3, §9.4, §9.7, §9.8).
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
//
// The pool: up to 144 Preload_Fmex placed by the installer's records (pylib/streamworld.py) at their STREAM parking places,
// each a flat 1024 m render piece of 8 x 8 leaves (chunks) and one static body whose shape is a compound of one
// 257 x 257 height field. A block is moved and re-shaped, never made or freed:
//  - collision: the field's u16 storage (geom +0x18) written, updateRegion 0xE3C530(shape, 0, 0, 256, 256), the body
//    moved by SetPosition 0x11B1A00(Body*, float4*) (static bodies may move: the broadphase is updated and the bodies
//    around woken, §1.2), its caches dropped by RebuildBody 0xE4F1D0 (write interface slot 47);
//  - render: each leaf's world matrix L+0x100 (the draw's own), its model box L+0x10 / +0x20, the umbra box L+0xB0 by
//    fieldshare's CopyChunk formula, placed by 0x11B30C0(L+0x30, box) once umbra has it (*(L+0x30+0x10) != 0, the test
//    of 0x11B2870); the leaf's vertices drawn from a copy G of the chunk with a vertex buffer of its own (VbBuild
//    0x115F970 on the device FieldRender's build ran with), L+0xF8 -> G in the frame seam after the render thread drains,
//    the old G held kRetireFrames from that publication; the ground's index buffer is the chunk's own (the grid's triangles never change);
//  - what covers it (streamworld_surface.h; docs/re/streamworld-re.md section 13): G's meshes are ours: the ground with a splat of
//    the block's own, then its water, its roads and their paint, each with an index buffer of its own over G's vertices.
// The pool's last surface::kFarTiles blocks are never planned: their leaves draw the ground past the others on coarse cells
// (FarTick), their bodies stay parked.
// A map with the pool has no ground of its own (the installer takes the test range's plain, its rims, its rocks and its far
// pieces out: pylib/streamworld.py): the pool's blocks are its only ground.
// The work: a worker thread builds a block's samples and vertices (streamworld::BuildBlock: base ground plus the edits,
// pure); the game thread (the tick, outside the physics step) plans, publishes at most kPublishPerFrame blocks a frame
// and logs. Everything the game owns is touched only on the game thread under `lock` (the attach / destructor hooks
// take it too: they may run on the loader's threads).
#include "streamworld.h"
#include "campaign_field.h"
#include "frame_pacing.h"
#include "frame_seam.h"
#include "render_landing.h"
#include "world_altitude.h"
#include "wind_ground_stream.h"
#include "streamworld_packs.h"
#include "streamworld_logic.h"
#include "streamworld_update.h"
#include "streamworld_deck_cache.h"
#include "streamworld_impact.h"
#include "streamworld_island_probe.h"
#include "streamworld_island_route.h"
#include "streamworld_island_plan.h"
#include "streamworld_island_cast.h"
#include "streamworld_island_tree.h"
#include "streamworld_island_precision.h"
#include "streamworld_island_dispatch.h"
#include "streamworld_island_residence.h"
#include "streamworld_island_floor.h"
#include "terrain_blast_queue.h"
#include "streamworld_spare.h"
#include "streamworld_round_walk.h"
#include "gpufx/gpufx_stream_ground.h"
#include "streamworld_site.h"
#include "streamworld_manifest.h"
#include "room_pack.h"
#include "streamworld_atlas.h"
#include "stream_navigation.inc"
#include "plume_logic.h"
#include "streamworld_surface.h"
#include "streamworld_net.h"
#include "streamworld_props.h"
#include "streamworld_origin.h"
#include "streamworld_point.h"
#include "streamworld_origin_limits.h"
#include "streamworld_journey.h"
#include "streamworld_motion.h"
#include "streamworld_outer.h"
#include "ai_obstacle.h"
#include "aistep_probe_logic.h"
#include "streamworld_shift.h"
#include "streamworld_shift_logic.h"
#include "terrain_props.h"
#include "streamworld_turn_logic.h"
#include "support_net.h"
#include "objref.h"
#include "nav_changes.h"
#include "origin_shift.h"
#include "blast_wave.h"
#include "config.h"
#include "debug_spawn.h"
#include "debug_spawn_api.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "fuze.h"
#include "game_message.h"
#include "heli.h"
#include "sidecar.h"
#include "hud.h"
#include "map.h"
#include "mapcmd_logic.h"
#include "mapbounds.h"
#include "memory.h"
#include "edf/patch.h"
#include "edf/walk_trail.h"
#include "edf/wstr.h"
#include "netprobe.h"
#include "object_update_mt.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "perf_census.h"
#include "plugin_net.h"
#include "scene.h"
#include "scene_object.h"
#include "layout.h"
#include "soldier_identity.h"
#include "step_ab.h"
#include "team_walk.h"
#include "thread_watch.h"
#include "heap_census.h"
#include "heap_trace.h"
#include "voxel_runtime.h"
#include "world.h"
#include <Windows.h>
#include "map_spawn.h"
#include "streamworld_earth_win.h"
#include <malloc.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdarg>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <deque>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace crew {
namespace {
namespace sw=streamworld;

// --- Havok (terrain_destruct.cpp, streamworld_shift.cpp have the same layout) ------------------------------------------
constexpr std::size_t kHavokGlobal=0x20B2958,kHolder=0x68;
constexpr std::size_t kWriteIface=0x18,kWorldIface=0x20,kWriteVtbl=0x18BC740,kWorldVtbl=0x18BC9C0,kHolderSpan=0x580;
constexpr std::size_t kBodies=0x38,kBodyCount=0x40,kBodySize=0xB0,kBodyPos=0x30,kBodyId=0x50,kBodyFlags=0x54,kBodyShape=0x78;
constexpr std::uint32_t kMostBodies=1u<<20;
constexpr unsigned kSetPosition=0x11B1A00,kRebuildBody=0xE4F1D0,kUpdateRegion=0xE3C530;
const unsigned char kSetPositionSig[]={0x40,0x55,0x48,0x83,0xEC,0x70,0x48,0x8D,0x6C,0x24,0x40,0x48,0x83,0xE5,0xE0,0x48};
const unsigned char kRebuildBodySig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x55,0x48,0x8D,0xAC,0x24,0x60,0xF8,0xFF,0xFF};
const unsigned char kUpdateRegionSig[]={0x48,0x8B,0xC4,0x48,0x81,0xEC,0x08,0x01,0x00,0x00};
// The game's Body (the Preload_Fmex's havok_Body list's entries, +0x80 a shared_ptr<Body>): +0xF0 its Havok id, +0x100
// its world holder's owner (+0x58 the holder) — SetPosition's own reads.
constexpr std::size_t kGameBodyId=0xF0,kGameBodyOwner=0x100,kOwnerHolder=0x58;
// The height field (terrain_destruct.cpp): hknpDefaultHeightFieldGeometry.
constexpr std::size_t kFieldGeomVtbl=0x18BBB00,kShapeGeom=0x48,kShapeIntSizeX=0x58,kShapeIntToFloat=0x80,
                      kGeomStorage=0x18,kGeomStorageSize=0x20,kGeomResX=0x3C,kGeomResZ=0x40,kGeomScale=0x44,kGeomOffset=0x48;
// --- the render pieces -----------------------------------------------------------------------------------------------
// havok_Body (ctor 0x17C9F0) at Fmex +0x1240: its first body info inline at +0x18 (0x90 bytes: 0x13F400 -> 0x17E6D0 ->
// 0x17D180 fills it, one per model however many cinfos: two or more make one compound body), any further infos in the
// std::list at +0xA8 (head; node 0xA0 bytes, the info at +0x10). The attach 0x17DD40 makes the inline info's body
// (0x17D2A0 on hb+0x18), then each node's; an info's body is at info +0x80 (0x17F3C0 tests hb+0x98 = 0x18 + 0x80).
constexpr std::size_t kFmexMatrix=0x1200,kHavokBody=0x1240,kFirstInfo=0x18,kBodyList=0xA8,kListNodeEntry=0x10,kFmexEntryBody=0x80,
                      kFieldRender=0x10D8;
constexpr std::size_t kChunkSize=0x190,kChunkBox=0x10,kChunkRender=0x30,kRenderLive=0x10,kChunkObb=0xB0,kChunkSelf=0xF8,
                      kChunkWorld=0x100,kChunkVb=0x140;
static_assert(kChunkBox==0x10 && kChunkObb==0xB0 && kChunkWorld==0x100); // landing::Look
// A chunk's meshes: a vector at +0x168 (its elements +0x170, their count +0x180) of kMeshSize each: the index buffer's wrapper,
// the splat grid's cell size, cells a side and corner (model x, z), two flag bytes and the shader's index by the layers a cell
// blends, the splat's and the layer lists' wrappers (0x10D8A0 makes them out of the FMB; docs/re/streamworld-re.md section 13).
constexpr std::size_t kChunkMeshes=0x170,kChunkMeshCount=0x180,kMeshSize=0xA0,kMeshIb=0x08,kMeshCell=0x30,kMeshCells=0x38,
                      kMeshCorner=0x40,kMeshFlags=0x48,kMeshShader=0x4C,kMeshSplat=0x50,kMeshLists=0x78,kWrapper=0x28,kBuffer=0x20;
constexpr std::uint32_t kFlags4=0x404,kFlags8=0x808,kShader4=3,kShader8=4;   // four / eight layers a cell
constexpr float kRoadCell=1.0e5f;         // pylib/streamworld_layers.py ROAD_CELL: a cell of one material as wide as any block
constexpr std::size_t kRenderDevice=0x2136FF0;                               // what 0x10D8A0 hands the structured buffers
constexpr unsigned kStructuredBuild=0x1116820,kStructuredInit=0x1116740,kIbBuild=0x115FDC0,kIbInit=0x115FCE0,kVbInit=0x115F850;
const unsigned char kStructuredBuildSig[]={0x40,0x53,0x55,0x56,0x57,0x41,0x56,0x48,0x83,0xEC,0x60};
const unsigned char kStructuredInitSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0xE8,0xA2,0x99,0x04,0x00,0x48,0x8D,0x05};
const unsigned char kIbBuildSig[]={0x4C,0x8B,0xDC,0x48,0x83,0xEC,0x68};
const unsigned char kIbInitSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0xE8,0x72,0xF4,0xFD,0xFF,0x48,0x8D,0x05};
const unsigned char kVbInitSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0xE8,0x02,0xF9,0xFD,0xFF,0x48,0x8D,0x05};
using WrapperInitFn=void*(__fastcall*)(void*);
using IbBuildFn=void(__fastcall*)(void*,void*,int,const void*);
using StructuredBuildFn=void(__fastcall*)(void*,void*,int,int,const void*);
constexpr unsigned kVbBuild=0x115F970,kWrapperFree=0x113F4B0,kUmbraPlace=0x11B30C0,kObbW=0x1765B90;
const unsigned char kVbBuildSig[]={0x40,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x55};
const unsigned char kWrapperFreeSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x83,0x79,0x18,0x00,0x48,0x8B,0xD9,0x74,0x1A,0x48,0x8B,0x01};
const unsigned char kUmbraPlaceSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x55,0x48,0x8D,0x68,0xA1,0x48,0x81,0xEC,0x90,0x00,0x00,0x00};
using SetPositionFn=void(__fastcall*)(void*,const float*);
using RebuildFn=void(__fastcall*)(void*,std::uint32_t,int);
using UpdateRegionFn=void(__fastcall*)(void*,int,int,int,int);
using VbBuildFn=void(__fastcall*)(void*,void*,int,int,const void*);
using WrapperFreeFn=void(__fastcall*)(void*);
using UmbraPlaceFn=void(__fastcall*)(void*,const float*);
// --- the shells (blastsound.cpp): the bullet system's list, the explosive classes' vtables ------------------------------
constexpr unsigned kBulletSystem=0x20B32F0;
constexpr std::size_t kSystemSentinel=8,kNodeCore=0x10,kBulletCore=0x140,kCorePos=0xB80,kCoreVel=0xB90,kCoreAcc=0xBA0;
constexpr std::size_t kCoreFlags=0xAF4,kCoreBurst=0x788,kCoreBlast=0xA20;   // blastsound.cpp's: the hit's flags, the radii
// The round's GameDamageInfo is core+0x730 (docs/re/drill-re.md §3, docs/re/decoy-blast-re.md §1.2): +0x50 damage, +0x58 the area
// radius (kCoreBurst), +0x60 the demolition flags (u16): what 0x542860 gets when it bursts (terrain_destruct.cpp's blast).
constexpr std::size_t kCoreDamage=0x780,kCoreDemolition=0x790;
constexpr std::size_t kObjectFlags=0x18;          // a scene object's: bit 4 set by 0x118A1B0 (edf41classes.cpp DeleteObject)
constexpr std::uint32_t kObjectDeleted=0x10;
constexpr int kMostShells=24;
// --- the scene's objects (streamworld_shift.cpp): the update list, the vehicle cast ------------------------------------
constexpr unsigned kCast=0x12DA7AA,kSceneObjectType=0x2006450,kVehicleType=0x2006480;
using CastFn=void*(*)(void*,std::int32_t,void*,void*,std::int32_t);
constexpr std::size_t kUpdateList=0x448,kUpdateCount=0x458,kHumanVehicle=kHumanVehicleCtrl-sizeof(void*);
constexpr std::uint64_t kMostObjects=1u<<16;

// --- the runtime's own -----------------------------------------------------------------------------------------------
constexpr double kWindowMargin=100.0;     // m a live block keeps from the Havok world's side
constexpr double kAreaRoom=100.0;         // m the move area reaches past the lowest / highest ground
constexpr double kPlayerRadius=1536.0;    // m: the 5 x 5 ring's reach round the player (§2)
constexpr double kLookAheadS=3.0;         // s the player / vehicle's motion is looked ahead
// m in one tick: past it a mover jumped (a warp, a respawn, a ride's end, a script's teleport), not moved: no velocity is
// read from it (its look-ahead would be thousands of metres off) and the block under where it is now is laid that tick
// (LayStanding), as the player's at the map's start. 400 m/s at 4 frames a second is 100 m.
constexpr double kJumpM=100.0;
constexpr double kShellRadius=48.0,kShellTime=30.0;
constexpr double kCameraRadius=512.0,kCameraReach=8000.0;   // m round the ground a shown view looks at; m its sight is followed
constexpr std::size_t kMostHolds=64;
constexpr ULONGLONG kUnmetSayMs=10000;    // an over-budget line at most this often
constexpr int kMaxOpsPerFrame=2,kPublishPerFrame=1;
constexpr ULONGLONG kRetireFrames=3;
constexpr ULONGLONG kLayWaitMs=30000;     // the pool's blocks must all be attached by then
constexpr int kMostLogs=48;

// A leaf's drawn picture: G and its meshes. Its buffers are made on whichever thread built the block (the device's calls are
// free-threaded: the game's own loaders make them so) and released on the game thread only.
namespace surface=sw::surface;
struct SplatBuffer {             // one a block, shared by its leaves
    alignas(8) unsigned char wrapper[kWrapper];
    ~SplatBuffer();
};
// Geometry can last for many edits. Do not retain an old block-sized
// material buffer with each reused leaf: every image binds this batch's
// splat and owns only its geometry across render retirement fences.
struct Geometry {
    alignas(8) unsigned char vb[kWrapper];
    alignas(8) unsigned char ib[surface::kMeshKinds][kWrapper];
    bool has[surface::kMeshKinds]={};
    ~Geometry();
};
struct Image {
    alignas(16) unsigned char chunk[kChunkSize];   // G: L's bytes and our vertex buffer once it is bound (Bind)
    alignas(16) unsigned char mesh[(1+surface::kMeshKinds)*kMeshSize];
    std::shared_ptr<Geometry> geometry;
    landing::Link<Image> retirement;
    bool bound=false;
    bool mixed=false;
    float cell=0;
    std::uint32_t cells=0;
    std::shared_ptr<SplatBuffer> splat;
};
// A block's or a far tile's build with its buffers. Destroyed on the game thread only.
struct Built {
    sw::BlockBuild ground;
    sw::update::Source source;
    bool deckUsed=false,deckHit=false;
    std::shared_ptr<SplatBuffer> splat;   // kept for the game thread even if an upload fails
    surface::FarTile tile;       // a far one's
    bool ok=false;
    double ms=0;                 // what the build took
    std::unique_ptr<Image> image[sw::kLeaves];
};
struct Leaf {
    unsigned char* chunk=nullptr;
    unsigned char* parked=nullptr;  // original geometry, pinned by FieldRender
    float box0[8]={},world0[16]={},obb0[16]={};   // as the game made them (parked)
    landing::Look look;    // latest game-thread transform, including edits not drawn yet
    std::unique_ptr<Image> pub; // current game image; a previous one may still be drawn
};
struct Block {
    unsigned char* fmex=nullptr;
    bool resolved=false,looksDue=false;
    unsigned char* body=nullptr;    // the game's Body
    std::uint32_t bodyId=0;
    const unsigned char* rootShape=nullptr; // owner shape; identity only, may be a compound
    unsigned char* shape=nullptr;   // the height field shape (updateRegion's this)
    float rayLift=0,bodyY=static_cast<float>(sw::kBodyY);
    sw::update::Pending pendingGeometry;
    std::uint16_t* storage=nullptr;
    std::vector<Leaf> leaves;       // kLeaves once resolved (on the heap: up to 144 blocks of 64 leaves are no static table)
    bool live=false;                // shows `at` (else parked)
    sw::BlockKey at,target;         // where it is / where it is to be
    std::uint32_t gen=0,pubGen=0;   // build asked / published
    std::unique_ptr<Built> ready;
    std::uint32_t readyGen=0;
    unsigned assigned=0;            // times moved to a new key (the probe's recycling count)
    unsigned publishes=0;           // Publish calls that took (Lay's first block counts one): 0 = its first is to come
    double pubAt=0;                 // NowMs() of the last one (the drop checks pick the newest)
};

enum class Phase : std::uint8_t { kOff,kWaiting,kLive,kRefused };

// Under `lock`: what the hooks see (any thread) and everything the tick does.
SRWLOCK lock=SRWLOCK_INIT;
std::shared_ptr<const sw::StreamFile> stream;   // this map's STREAM, null: not streamed
std::wstring mapName;
std::shared_ptr<const sw::fringe::Landscape> landscape;
sw::manifest::Metadata footprint;
bool atlasReady=false;
bool PlacedAt(double wx,double wz) noexcept {
    return landscape && landscape->Native(wx,wz);
}
bool MissionExtent(sw::Extent& out) noexcept {
    if(!landscape)return false;
    out.Add(footprint.x0,footprint.z0);out.Add(footprint.x1,footprint.z1);
    return true;
}
std::wstring placeBase;                   // a place's base map (its STREAM's), empty on every other map
bool globalGround=false;                 // complete ETOPO index and retained pack reader
bool coreDue=false;                       // a place's core blocks are still to be laid (the first live tick)
int poolCount=0;   // installed STREAM count, protected by lock
// A real place's ground (streamworld_site.h), read by a thread of its own from the map's preload on; Lay waits for it.
enum class PlaceData : std::uint8_t { kNone,kReading,kReady,kFailed };
PlaceData placeData=PlaceData::kNone;    // kNone: the test range's ground
std::shared_ptr<const sw::Terrain> placeGround;               // the water's bed taken out of it (SurfaceTerrain)
std::shared_ptr<const surface::Surface> placeSurface;         // what covers it; null: the test range
std::string placeWhy;                    // kFailed's reason
unsigned mapLoads=0;                     // the map the reading thread was started for is still the one loaded
CONDITION_VARIABLE placeRead=CONDITION_VARIABLE_INIT;   // with `lock`: placeData is no longer kReading, or another map is loading
constexpr DWORD kPlaceSayMs=5000;   // a wait for it says so this often
std::atomic<unsigned> seatedActors{0};  // Script-owned single-actor poses on the geographic range
std::atomic<unsigned> spawnsPut{0};   // since the map loaded: what the scripts created, put on the ground by SpawnGround
double mapOriginY=sw::kRangeOriginY;     // the world height of the scene's y = 0: one for every machine of the room
unsigned char* poolFmex[sw::kFleetPoolSlots]={};
// These hold the game's render buffers: on the heap for good, so that the process's end runs no release into a gone renderer.
landing::Retirement<Image>& retired=*new landing::Retirement<Image>;
std::atomic<bool> looksDue{false}; // only a hint, all leaf accesses under lock
bool hasImages=false;              // game thread: have we published since the last drain?
std::array<Block,sw::kFleetPoolSlots>& blocks=*new std::array<Block,sw::kFleetPoolSlots>;
// GroundHit can run inside the streaming lock. Publish just the parked IDs for that path.
constexpr std::uint32_t kNoParkedBody=0xFFFFFFFFu;
static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
std::atomic<std::uint32_t> parkedBody[sw::kFleetPoolSlots];
[[maybe_unused]] const bool parkedInitialized=[] {
    for(auto& id:parkedBody)id.store(kNoParkedBody,std::memory_order_relaxed);
    return true;
}();
std::atomic<bool> farStale{true};
void NoteParked(int slot) noexcept {   // writer holds lock
    const Block& b=blocks[slot];
    parkedBody[slot].store(b.resolved && !b.live ? b.bodyId : kNoParkedBody,std::memory_order_release);
    farStale.store(true,std::memory_order_release);
}
// Writer holds the streaming lock when publishing. Readers confirm the
// current slot and key under that lock. Recycled slots and hash collisions
// only cost a scan, and never make stale geometry appear to be live.
static_assert(sw::kFleetPoolSlots<=256);
unsigned char liveHint[256]{};
unsigned HintIndex(sw::BlockKey k) noexcept {
    return (static_cast<unsigned>(k.x)&15u)|((static_cast<unsigned>(k.z)&15u)<<4);
}
Phase phase=Phase::kOff;
std::atomic<int> livePhase{0};   // 0 off, 1 waiting, 2 live (StreamWorldPlayArea / TakesBlasts read it lock-free)
char refusedWhy[512]="";         // the last refusal's reason (the probe's stop line says it)

// Refuses the streamed ground for this mission (under `lock`): one STREAMWORLD refused line, the reason kept.
void Refuse(const char* format,...) noexcept {
    va_list a;
    va_start(a,format);
    std::vsnprintf(refusedWhy,sizeof refusedWhy,format,a);
    va_end(a);
    Log("STREAMWORLD refused: %s",refusedWhy);
    phase=Phase::kRefused;livePhase=0;SetWorldDatum(0.f);
}
std::atomic<void*> device{nullptr};
bool installed=false;
int logs=0;

// Game thread only.
sw::Origin origin;
// The room's origin shift (streamworld_origin.h, docs/re/streamworld-re.md §14). originEpoch: `origin` is this shift's. The room
// says where to (NetEnv::Origin: the host's own decision, or what a guest heard); it is done at the start of the next tick.
std::uint32_t originEpoch=0,battleBlocks=0;
bool shiftDue=false;
sw::OriginEpoch shiftTo;
double shiftFrom=sw::kShiftFrom;       // the straight flight's probe lowers it
ULONGLONG noRoomSaidAt=0;
int lastRounds=0;                      // the last tick's rounds in flight (AddShells)
struct Field { sw::Extent players;int others=0;bool complete=false;sw::Extent actors,previousPlayers;unsigned playerCount=0; };
bool playerPut=false;                  // this tick's ShiftOrigin put the player somewhere else (sw::Reading::put)
Field field;                           // the last tick's (AddUnits)
std::shared_ptr<const sw::GroundState> edits=std::make_shared<sw::GroundState>();
std::uint64_t streamHash=0;              // the loaded STREAM file's FNV-1a (the room's messages carry it: streamworld_net.h)
ULONGLONG lastHashRound=0;
std::vector<sw::Focus> extraFoci;
std::vector<int> activeSlots;          // the slots the planner may use (the probe caps it)
std::vector<sw::Slot> planSlots(sw::kFleetPoolSlots);
ULONGLONG waitingSince=0;
double layAt=0.0;                      // NowMs the player's block was laid
bool filled=false;                     // the first ring all live (logged once)
std::map<sw::BlockKey,double> entered; // a focus's block not live yet: NowMs it was first wanted under a focus
bool flushed=false;                    // this frame's object updates flushed before the first Havok write
double lastFrameMs=0.0,windowMaxMs=0.0;
double frameWalkMs=0.0;   // of this frame: the probe's own reading of the heap (LapMemory), no part of windowMaxMs
int windowPublishes=0;
bool guestSaid=false;
struct Motion { bool have=false; double x=0,z=0; ULONGLONG ms=0; double vx=0,vz=0;sw::motion::Trail trail; };
Motion playerMotion,vehicleMotion;
// The blocks the player (on foot or in its vehicle) stands on this tick, and the points a warp put it on: laid this tick when
// they are not live (LayStanding: built here, not by the worker), before the physics step that would let it fall.
std::vector<sw::BlockKey> standing;
unsigned syncLays=0;              // the blocks LayStanding laid since the map loaded
unsigned stepLays=0;              // of them, laid before a physics step (BeforeStep: a warp since the last tick)
double playerRadius=kPlayerRadius;
// The last tick's plan inputs, for a physics step's own plan (BeforeStep): every focus, and the blocks not to be recycled.
std::vector<sw::Focus> lastFoci;
std::set<sw::BlockKey> lastHeld;
// The places a support call will need ground at (StreamWorldHoldLocal: world, until GameMs).
struct Hold { double x=0,z=0,radius=0; ULONGLONG until=0; };
std::vector<Hold> holds;
// The shells taken over past the window (§7.4, §11.14): their craters due (dug by the host, StreamWorldFarShells), counts.
// Own only the original attacker's weak control block and the scalar
// fields of its GameDamageInfo. The projectile's hit list and body are
// released by the game at handoff; they cannot safely cross an epoch.
struct ReturningShot : sw::FarShell {
    WeakRef owner;
    std::int32_t team=-1,kind=0;
    std::uint8_t useSourceSide=0,sourceSide=0;
    float impulse[4]{0,0,0,1},size=0,ratio=.5f,shield=1.f;
    bool real=false,native=false;
};
sw::FarQueue<ReturningShot> farShells;
// Separate, explicit projectile-control fixture. Never used by the passive
// garrison test. One armed trajectory is over a live tile, one over a gap.
struct RoundPair {
    struct Test {
        WeakRef shot;
        double before=0.,after=0.;
        unsigned captures=0,samples=0,seq=0;
        std::uint32_t firstBody=sw::kNoBodyId,westBody=sw::kNoBodyId;
        double westBefore=0.,westAfter=0.;
    } test[2];
    int stage=0,returning=0;
    bool fire=false,warp=false;
    ULONGLONG since=0;
    std::uint32_t head=0;
} roundPair;
unsigned farTaken=0,farQueued=0,farDug=0,farFull=0;
double shellTickSeconds=1./60.;
ULONGLONG shellTickMs=0;      // the last AddShells (its step: FarShellCall's tick)
ULONGLONG farCallMs=0;        // the last StreamWorldFarShells (terrain_destruct's tick): the frame a crater is dug in
// Over budget (Plan's unmet): how many ticks, the last line's GameMs.
unsigned unmetTicks=0;
ULONGLONG unmetSaidAt=0;
std::size_t lastUnits=0;          // the blocks the last tick's living units stood on
// The minute's summary (outside the probe).
ULONGLONG summaryAt=0;
unsigned movedCount=0,rebuiltCount=0;
struct EditWork {
    unsigned kept=0,refreshed=0,identical=0,full=0,baseJobs=0,baseHits=0;
    std::uint64_t samples=0;
} editWork;
double worstMs=0.0;

// --- the worker --------------------------------------------------------------------------------------------------------
struct Job {
    int slot; std::uint32_t gen; sw::BlockKey key; double originY; std::shared_ptr<const sw::GroundState> edits;
    std::shared_ptr<const surface::Surface> cover;
    bool isFar=false; surface::FarTile tile{};
    sw::update::Source source{};
};
struct Done { int slot; std::uint32_t gen; std::unique_ptr<Built> build; };
SRWLOCK jobLock=SRWLOCK_INIT;
CONDITION_VARIABLE jobWake=CONDITION_VARIABLE_INIT;
std::deque<Job> jobs;
std::vector<Done>& done=*new std::vector<Done>;   // as `blocks`

void BuildBuffers(Built& b,const surface::Dressing& d);
// A block's (or a far tile's) ground, what covers it and its buffers; `ok` when all of it is there. Any thread.
void BuildAll(const Job& j,Built& b,surface::UploadScratch& work,sw::DeckCache* cache=nullptr) noexcept {
    LARGE_INTEGER f,t0,t1;
    QueryPerformanceFrequency(&f);QueryPerformanceCounter(&t0);
    try {
        b.source=j.source;
        auto d=std::make_unique<surface::Dressing>();
        work.Exchange(b.ground,*d);
        const auto faults=sw::site::Earth::Failures();
        // The immutable terrain follows its queued build, including a
        // build still finishing while the next mission is preloaded.
        const auto* fringe=dynamic_cast<const sw::fringe::Landscape*>(j.edits->BaseTerrain().get());
        if(j.isFar) {
            b.tile=j.tile;
            surface::BuildFar(*j.edits,j.cover.get(),j.tile,j.originY,b.ground,*d,fringe);
        } else {
            // Only cache immutable generated landscapes on the worker.
            // Read the latest edits every time. A cold move, a changed
            // base or an allocation failure takes the ordinary path.
            const auto* deck=cache && fringe && j.source.mask!=sw::update::kAll
                ? cache->Read(j.edits->BaseTerrain(),j.key,b.deckHit) : nullptr;
            b.deckUsed=deck!=nullptr;
            sw::BuildBlock(*j.edits,j.key,j.originY,b.ground,work.samples,deck);
            surface::Dress(*j.edits,j.cover.get(),j.key,j.originY,b.ground,*d,fringe,&work.samples);
            surface::Cover3(b.ground,*d);
            if(fringe)StreamWorldPropsPrime(fringe,j.key.x,j.key.z);
        }
        if(faults==sw::site::Earth::Failures())BuildBuffers(b,*d);
        else {
            b.ok=false;
            Log("STREAMWORLD global elevation tile failed validation, refusing block (%d,%d)",j.key.x,j.key.z);
        }
        work.Exchange(b.ground,*d);
    } catch(...) { b.ok=false; }
    QueryPerformanceCounter(&t1);
    b.ms=static_cast<double>(t1.QuadPart-t0.QuadPart)*1000.0/static_cast<double>(f.QuadPart);
}
void BuildAll(const Job& j,Built& b) noexcept {
    surface::UploadScratch once;
    BuildAll(j,b,once);
}

std::atomic<bool> workerBusy{false};   // from a block asked for to nothing left to build (thread_watch.h)
DWORD WINAPI Worker(void*) {
    threadwatch::watch.Standing(threadwatch::kGround,workerBusy);
    surface::UploadScratch work;
    sw::DeckCache cache;
    for(;;) {
        // Not below the game's threads: a block's arrays are large, and the heap's lock is held over each (thread_watch.h Level).
        SetThreadPriority(GetCurrentThread(),threadwatch::LevelOf(threadwatch::kGround));
        AcquireSRWLockExclusive(&jobLock);
        while(jobs.empty()) {
            workerBusy.store(false,std::memory_order_release);
            SleepConditionVariableSRW(&jobWake,&jobLock,INFINITE,0);
        }
        Job j=std::move(jobs.front());
        jobs.pop_front();
        ReleaseSRWLockExclusive(&jobLock);
        auto b=std::make_unique<Built>();
        BuildAll(j,*b,work,&cache);   // a failed one goes back too: its buffers are the game thread's to release
        AcquireSRWLockExclusive(&jobLock);
        done.push_back(Done{j.slot,j.gen,std::move(b)});
        ReleaseSRWLockExclusive(&jobLock);
    }
}
// `urgent`: a block under a focus now (none live there): built before the queue (the ring's look-ahead can wait).
void Enqueue(int slot,const sw::BlockKey& key,bool urgent=false,sw::update::Leaves touched=sw::update::kAll) {
    Block& b=blocks[slot];
    ++b.gen;
    b.pendingGeometry.Add(b.live && b.at==key,touched);
    const sw::update::Source source{b.pendingGeometry.mask,b.pubGen};
    AcquireSRWLockExclusive(&jobLock);
    // an older build of the slot still queued is of no use
    jobs.erase(std::remove_if(jobs.begin(),jobs.end(),[slot](const Job& j){ return j.slot==slot; }),jobs.end());
    Job next{slot,b.gen,key,origin.y,edits,placeSurface,false,{},source};
    if(urgent)jobs.push_front(std::move(next));
    else jobs.push_back(std::move(next));
    workerBusy.store(true,std::memory_order_release);
    ReleaseSRWLockExclusive(&jobLock);
    WakeConditionVariable(&jobWake);
}
void EnqueueFar(int slot,const surface::FarTile& tile) {
    Block& b=blocks[slot];
    ++b.gen;
    AcquireSRWLockExclusive(&jobLock);
    jobs.erase(std::remove_if(jobs.begin(),jobs.end(),[slot](const Job& j){ return j.slot==slot; }),jobs.end());
    jobs.push_back(Job{slot,b.gen,{},origin.y,edits,placeSurface,true,tile});
    workerBusy.store(true,std::memory_order_release);
    ReleaseSRWLockExclusive(&jobLock);
    WakeConditionVariable(&jobWake);
}
// The pool's slots the planner has; the far tiles have the rest.
int GroundSlots() noexcept { return (std::max)(poolCount-surface::kFarTiles,0); }
void DropJobs() {
    AcquireSRWLockExclusive(&jobLock);
    jobs.clear();
    std::vector<Done> gone;
    gone.swap(done);
    ReleaseSRWLockExclusive(&jobLock);
}

// --- the game's objects ------------------------------------------------------------------------------------------------
double NowMs() noexcept {
    static LARGE_INTEGER f{};
    if(!f.QuadPart)QueryPerformanceFrequency(&f);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart)*1000.0/static_cast<double>(f.QuadPart);
}
unsigned char* Holder() noexcept {
    const auto g=At<unsigned char*>(image,kHavokGlobal);
    if(!g || !Readable(g+kHolder,8))return nullptr;
    unsigned char* const h=At<unsigned char*>(g,kHolder);
    if(!h || !Readable(h,kHolderSpan))return nullptr;
    return At<const void*>(h,kWriteIface)==image+kWriteVtbl && At<const void*>(h,kWorldIface)==image+kWorldVtbl ? h : nullptr;
}
const unsigned char* HkBody(const unsigned char* h,std::uint32_t id) noexcept {
    const std::uint32_t i=id&0xFFFFFFu;
    const auto bodies=At<const unsigned char*>(h,kBodies);
    const std::uint32_t n=At<std::uint32_t>(h,kBodyCount);
    if(!bodies || i>=n || n>kMostBodies)return nullptr;
    const unsigned char* const b=bodies+std::size_t{i}*kBodySize;
    if(!Readable(b,kBodySize) || !(At<std::uint32_t>(b,kBodyFlags)&3u) || (At<std::uint32_t>(b,kBodyId)&0xFFFFFFu)!=i)return nullptr;
    return b;
}
// The Fmex's body infos (see kFirstInfo): the inline one when it holds a body info (its first qword set), then the list's.
struct FmexBodies {
    std::size_t infos=0;                  // body infos found (the inline one, the list's)
    std::vector<unsigned char*> bodies;   // their bodies made (info +0x80, set and readable)
};
FmexBodies BodiesOf(unsigned char* fmex) noexcept {
    FmexBodies out;
    unsigned char* const hb=fmex+kHavokBody;
    if(!Readable(hb,kBodyList+16))return out;
    const auto take=[&](unsigned char* info) {
        ++out.infos;
        unsigned char* const body=At<unsigned char*>(info,kFmexEntryBody);
        if(body && Readable(body,kGameBodyOwner+8))out.bodies.push_back(body);
    };
    if(At<const void*>(hb,kFirstInfo))take(hb+kFirstInfo);
    unsigned char* const head=At<unsigned char*>(hb,kBodyList);
    const std::size_t n=At<std::size_t>(hb,kBodyList+8);
    if(!head || n>4096 || !Readable(head,16))return out;
    unsigned char* node=At<unsigned char*>(head,0);
    for(std::size_t k=0;node && node!=head && k<n;++k) {
        if(!Readable(node,kListNodeEntry+kFmexEntryBody+16))break;
        take(node+kListNodeEntry);
        node=At<unsigned char*>(node,0);
    }
    return out;
}
// The body's Havok id when it is in world 0 now (SetPosition writes through its own holder).
bool BodyLive(unsigned char* body,const unsigned char* h,std::uint32_t* id) noexcept {
    if(!body || !Readable(body,kGameBodyOwner+8))return false;
    const auto owner=At<unsigned char*>(body,kGameBodyOwner);
    if(!owner || !Readable(owner+kOwnerHolder,8) || At<const unsigned char*>(owner,kOwnerHolder)!=h)return false;
    // RETRY keeps the Fmex but clears the pending-add table (+138).
    // 17E720 falls through to that table when the body has left the world.
    // Only accept the live case (DAC150), including the generation and in-world byte.
    *id=At<std::uint32_t>(body,kGameBodyId);
    const auto hk=HkBody(h,*id);
    return hk && At<std::uint32_t>(hk,kBodyId)==*id && hk[0x88]!=0;
}
// One Havok body for a refusal line: its id, place, shape (vtable RVA) and broadphase box (hkAabb16 at +0x40, grid units).
void LogHkBody(const char* what,int slot,const unsigned char* hk,const float* park) noexcept {
    const float* p=reinterpret_cast<const float*>(hk+kBodyPos);
    const auto shape=At<const unsigned char*>(hk,kBodyShape);
    const auto vt=shape && Readable(shape,8) ? At<const unsigned char*>(shape,0) : nullptr;
    const auto* q=reinterpret_cast<const std::uint16_t*>(hk+0x40);
    const double d=std::sqrt(static_cast<double>((p[0]-park[0])*(p[0]-park[0])+(p[1]-park[1])*(p[1]-park[1])+(p[2]-park[2])*(p[2]-park[2])));
    Log("STREAMWORLD refused block %d %s: Havok body %u at (%.2f, %.2f, %.2f) %.1f m from its parking place, shape %p vtable "
        "0x%llX, box16 (%u %u %u)..(%u %u %u)",slot,what,At<std::uint32_t>(hk,kBodyId)&0xFFFFFFu,static_cast<double>(p[0]),
        static_cast<double>(p[1]),static_cast<double>(p[2]),d,static_cast<const void*>(shape),
        vt ? static_cast<unsigned long long>(vt-image) : 0ull,q[0],q[1],q[2],q[4],q[5],q[6]);
}
// What a refused block holds and what world 0 has near its parking place: the Fmex's infos and bodies, then the 3 nearest.
void ExplainRefusal(int slot,unsigned char* fmex,const float* park) noexcept {
    unsigned char* const h=Holder();
    const FmexBodies f=fmex ? BodiesOf(fmex) : FmexBodies{};
    const float* m=fmex && Readable(fmex+kFmexMatrix,64) ? reinterpret_cast<const float*>(fmex+kFmexMatrix) : nullptr;
    Log("STREAMWORLD refused block %d: Fmex %p at (%.2f, %.2f, %.2f), %zu body infos, %zu bodies made",slot,static_cast<void*>(fmex),
        m ? static_cast<double>(m[12]) : 0.0,m ? static_cast<double>(m[13]) : 0.0,m ? static_cast<double>(m[14]) : 0.0,f.infos,f.bodies.size());
    if(!h)return;
    for(unsigned char* body:f.bodies) {
        std::uint32_t id=0;
        if(BodyLive(body,h,&id))LogHkBody("its body",slot,HkBody(h,id),park);
        else Log("STREAMWORLD refused block %d its body: game body %p, not in world 0",slot,static_cast<void*>(body));
    }
    const auto all=At<const unsigned char*>(h,kBodies);
    const std::uint32_t n=At<std::uint32_t>(h,kBodyCount);
    if(!all || n>kMostBodies)return;
    std::pair<double,const unsigned char*> nearest[3]={{1e30,nullptr},{1e30,nullptr},{1e30,nullptr}};
    for(std::uint32_t i=0;i<n;++i) {
        const unsigned char* const b=HkBody(h,i);
        if(!b)continue;
        const float* p=reinterpret_cast<const float*>(b+kBodyPos);
        const double d=static_cast<double>((p[0]-park[0])*(p[0]-park[0])+(p[1]-park[1])*(p[1]-park[1])+(p[2]-park[2])*(p[2]-park[2]));
        if(!(d<nearest[2].first))continue;
        nearest[2]={d,b};
        std::sort(std::begin(nearest),std::end(nearest),[](const auto& a,const auto& c){ return a.first<c.first; });
    }
    for(const auto& e:nearest)if(e.second)LogHkBody("near",slot,e.second,park);
}
void Flush() noexcept {
    if(flushed)return;
    FlushObjectUpdates();   // the workers' queued bone -> proxy writes in before the plugin writes Havok
    flushed=true;
}
void MoveBody(unsigned char* body,unsigned char* h,std::uint32_t id,const float* to) noexcept {
    Flush();
    alignas(16) const float p[4]={to[0],to[1],to[2],0.0f};
    reinterpret_cast<SetPositionFn>(image+kSetPosition)(body,p);
    reinterpret_cast<RebuildFn>(image+kRebuildBody)(h+kWriteIface,id,0);
}
// The chunks of a Preload_Fmex (FieldRender +8 an array of {chunk, control} 16 bytes, count +0x18).
std::vector<unsigned char*> ChunksOf(unsigned char* fmex) noexcept {
    std::vector<unsigned char*> out;
    unsigned char* const fr=fmex+kFieldRender;
    if(!Readable(fr,0x20))return out;
    unsigned char* const arr=At<unsigned char*>(fr,8);
    const std::size_t n=At<std::size_t>(fr,0x18);
    if(!arr || !n || n>0x100000 || !Readable(arr,n*16))return out;
    for(std::size_t i=0;i<n;++i) {
        unsigned char* const c=At<unsigned char*>(arr,i*16);
        if(!c || !Readable(c,kChunkSize,true))continue;
        const int type=At<int>(c,0);
        if(type==1 || type==2)out.push_back(c);
    }
    return out;
}
const float* ObbW() noexcept { return reinterpret_cast<const float*>(image+kObbW); }
void PlaceUmbra(unsigned char* chunk) noexcept {
    unsigned char* const obj=chunk+kChunkRender;
    if(At<const void*>(obj,kRenderLive))   // 0x11B2870: umbra has it (else its queued registration reads L+0xB0)
        reinterpret_cast<UmbraPlaceFn>(image+kUmbraPlace)(obj,reinterpret_cast<const float*>(chunk+kChunkObb));
}
void ReleaseWrapper(unsigned char* w) noexcept {   // terrain_destruct.cpp's
    reinterpret_cast<WrapperFreeFn>(image+kWrapperFree)(w);
    auto* cb=*reinterpret_cast<unsigned char**>(w+0x10);
    if(!cb)return;
    *reinterpret_cast<unsigned char**>(w+0x10)=nullptr;
    *reinterpret_cast<unsigned char**>(w+0x08)=nullptr;
    void** vt=*reinterpret_cast<void***>(cb);
    if(InterlockedDecrement(reinterpret_cast<volatile LONG*>(cb+8))==0) {
        reinterpret_cast<void(__fastcall*)(void*)>(vt[0])(cb);
        if(InterlockedDecrement(reinterpret_cast<volatile LONG*>(cb+0xC))==0)reinterpret_cast<void(__fastcall*)(void*)>(vt[1])(cb);
    }
}
SplatBuffer::~SplatBuffer() { ReleaseWrapper(wrapper); }
Geometry::~Geometry() {
    ReleaseWrapper(vb);
    for(int k=0;k<surface::kMeshKinds;++k)if(has[k])ReleaseWrapper(ib[k]);
}
bool HasBuffer(const unsigned char* wrapper) noexcept { return At<const void*>(wrapper,kBuffer)!=nullptr; }
// Every leaf's vertex buffer, its own meshes' index buffers and the block's splat.
void BuildBuffers(Built& b,const surface::Dressing& d) {
    void* const dev=device.load(std::memory_order_acquire);
    if(!dev)return;
    auto& splat=b.splat;
    splat=std::make_shared<SplatBuffer>();
    reinterpret_cast<WrapperInitFn>(image+kStructuredInit)(splat->wrapper);
    reinterpret_cast<StructuredBuildFn>(image+kStructuredBuild)(splat->wrapper,image+kRenderDevice,static_cast<int>(surface::kSplatRecord),
                                                                d.cells*d.cells,d.splat.data());
    bool ok=HasBuffer(splat->wrapper);
    std::vector<terraindig::Vertex> verts;
    for(int k=0;k<sw::kLeaves && ok;++k) {
        auto& im=b.image[k];
        im=std::make_unique<Image>();
        im->splat=splat;im->mixed=d.mixed[k];im->cell=static_cast<float>(d.cell);im->cells=static_cast<std::uint32_t>(d.cells);
        if(!(b.source.mask&sw::update::Leaf(k)))continue;
        im->geometry=std::make_shared<Geometry>();
        Geometry& g=*im->geometry;
        reinterpret_cast<WrapperInitFn>(image+kVbInit)(g.vb);
        const surface::LeafMesh& m=d.leaf[k];
        const terraindig::Vertex* v=b.ground.verts.data()+static_cast<std::size_t>(k)*sw::kLeafVerts;
        std::size_t n=sw::kLeafVerts;
        if(!m.verts.empty()) {
            verts.assign(v,v+sw::kLeafVerts);
            verts.insert(verts.end(),m.verts.begin(),m.verts.end());
            v=verts.data();n=verts.size();
        }
        reinterpret_cast<VbBuildFn>(image+kVbBuild)(g.vb,dev,static_cast<int>(n),static_cast<int>(sizeof(terraindig::Vertex)),v);
        ok=HasBuffer(g.vb);
        for(int q=0;q<surface::kMeshKinds && ok;++q) {
            const std::vector<std::uint16_t>& ix=m.index[q];
            if(ix.empty())continue;
            reinterpret_cast<WrapperInitFn>(image+kIbInit)(g.ib[q]);
            g.has[q]=true;
            reinterpret_cast<IbBuildFn>(image+kIbBuild)(g.ib[q],dev,static_cast<int>(ix.size()),ix.data());
            ok=HasBuffer(g.ib[q]);
        }
    }
    b.ok=ok;
}
// The leaf's picture made of its chunk: L's bytes with our vertex buffer, meshes after L's own first (Resolve: its only one).
void Bind(Image& im,const Leaf& leaf) noexcept {
    const auto* chunk=leaf.chunk;
    std::memcpy(im.chunk,chunk,kChunkSize);
    unsigned char* const g=im.chunk;
    const unsigned char* const own=At<const unsigned char*>(leaf.parked,kChunkMeshes);
    const auto put=[](unsigned char* at,const auto& v) { std::memcpy(at,&v,sizeof v); };
    put(g+kChunkSelf,g);
    const Geometry& geometry=*im.geometry;
    std::memcpy(g+kChunkVb,geometry.vb,kWrapper);
    std::uint64_t n=0;
    const auto add=[&]() { unsigned char* const m=im.mesh+n++*kMeshSize;std::memcpy(m,own,kMeshSize);return m; };
    const auto splat=[&](unsigned char* m) {
        const float cell[2]={im.cell,im.cell},corner[2]={};
        const std::uint32_t cells[2]={im.cells,im.cells};
        put(m+kMeshCell,cell);put(m+kMeshCells,cells);put(m+kMeshCorner,corner);
        put(m+kMeshFlags,im.mixed ? kFlags8 : kFlags4);put(m+kMeshShader,im.mixed ? kShader8 : kShader4);
        std::memcpy(m+kMeshSplat,im.splat->wrapper,kWrapper);
    };
    splat(add());
    for(int q=0;q<surface::kMeshKinds;++q) {
        if(!geometry.has[q])continue;
        unsigned char* const m=add();
        std::memcpy(m+kMeshIb,geometry.ib[q],kWrapper);
        if(q==surface::kMeshSplat){splat(m);continue;}
        // the FMB's own splat: a row of one-material cells, asphalt, paint, dirt (streamworld_layers.py ROAD_LOOK); the corner
        // puts the whole block in the one wanted
        const int at=q==surface::kMeshAsphalt ? 0 : q==surface::kMeshPaint ? 1 : 2;
        const float corner[2]={(-0.5f-static_cast<float>(at))*kRoadCell,-0.5f*kRoadCell};
        put(m+kMeshCorner,corner);
    }
    put(g+kChunkMeshes,&im.mesh[0]);put(g+kChunkMeshCount,n);
    im.bound=true;
}
// Do not capture a pointer to a Leaf for the frame callback. A loader can
// destroy or replace its Fmex under lock before the game reaches the seam.
void MarkLooks(Block& b) noexcept {
    b.looksDue=true;
    looksDue.store(true,std::memory_order_release);
}
void Retire(std::unique_ptr<Image>& im) noexcept {
    if(!im)return;
    retired.Hold(im);
    looksDue.store(true,std::memory_order_release);
}
// Exceptional ownership transfer. The native destructor is about to
// destroy L, possibly on a loader thread. Only detach its published pointer.
// Even a parked pending leaf (pub null) might still display an older G.
void UnpublishNow(Leaf& l) noexcept {
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(l.chunk+kChunkSelf),l.parked);
    l.look.due=false;
    Retire(l.pub);
}
// Game thread after the queue drained. No simulation-side frame count
// alone can prove the render thread has stopped reading a displaced G.
void LandLooks() noexcept {
    for(Block& b:blocks)if(b.looksDue) {
        b.looksDue=false;
        if(!b.resolved)continue;
        for(Leaf& l:b.leaves)if(l.look.due) {
            auto* draw=l.parked;
            l.look.CopyTo(l.chunk);
            if(l.look.visible && l.pub) {
                if(!l.pub->bound)Bind(*l.pub,l);
                else l.look.CopyTo(l.pub->chunk);
                draw=l.pub->chunk;
                hasImages=true;
            }
            InterlockedExchangePointer(reinterpret_cast<void* volatile*>(l.chunk+kChunkSelf),draw);
            PlaceUmbra(l.chunk);
            l.look.due=false;
        }
    }
    retired.Landed(GameFrame());
    looksDue.store(false,std::memory_order_release);
}
void SeamLand() noexcept {
    if(!looksDue.load(std::memory_order_acquire))return;
    AcquireSRWLockExclusive(&lock);
    LandLooks();
    ReleaseSRWLockExclusive(&lock);
}
void LandWithoutSeam() noexcept {
    // An occupied seam still has the regular render fence. Drain only on
    // a publication, outside lock: servicing window messages may re-enter.
    if(!FrameSeamReady() && looksDue.load(std::memory_order_acquire) && WaitRenderFence())SeamLand();
}

// --- resolving the pool and the map's own ground ----------------------------------------------------------------------
bool Resolve(int slot,const sw::StreamSlot& s,const char** why) noexcept {
    Block& b=blocks[slot];
    const auto fail=[&](const char* w){ *why=w;return false; };
    if(b.resolved)return true;
    unsigned char* const h=Holder();
    if(!h)return fail("world 0 is not a live hknpWorld");
    const FmexBodies found0=BodiesOf(b.fmex);
    const std::vector<unsigned char*>& bodies=found0.bodies;
    if(found0.infos!=1 || bodies.size()!=1) {
        static char text[96];
        std::snprintf(text,sizeof text,"not exactly one body (%zu body infos, %zu bodies made)",found0.infos,bodies.size());
        return fail(text);
    }
    std::uint32_t id=0;
    if(!BodyLive(bodies[0],h,&id))return fail("its body is not in world 0");
    const unsigned char* const hk=HkBody(h,id);
    const float* pos=reinterpret_cast<const float*>(hk+kBodyPos);
    for(int k=0;k<3;++k)if(!(std::fabs(pos[k]-s.park[k])<0.05f))return fail("its body is not at its parking place");
    // The height field: the body's only leaf shape, at the body's own place, 257 x 257 on 4 m, the runtime's quantisation.
    terraindig::hk::Pose pose;
    std::memcpy(pose.t,pos,12);
    int found=0;
    unsigned char* shape=nullptr;
    std::uint16_t* storage=nullptr;
    const auto readable=[](const void* q,std::size_t n){ return Readable(q,n); };
    const auto* rootShape=At<const unsigned char*>(hk,kBodyShape);
    terraindig::hk::FindLeaves(rootShape,pose,readable,[&](const unsigned char* leaf,const terraindig::hk::Pose& at) {
        auto* sh=const_cast<unsigned char*>(leaf);
        if(!Readable(sh,0xC0))return;
        auto* geom=At<unsigned char*>(sh,kShapeGeom);
        if(!geom || !Readable(geom,0x50) || At<const unsigned char*>(geom,0)!=image+kFieldGeomVtbl)return;
        const float* sc=reinterpret_cast<const float*>(sh+kShapeIntToFloat);
        auto* st=At<std::uint16_t*>(geom,kGeomStorage);
        if(At<std::int32_t>(geom,kGeomResX)!=sw::kSamples || At<std::int32_t>(geom,kGeomResZ)!=sw::kSamples ||
           At<std::int32_t>(sh,kShapeIntSizeX)+1!=sw::kSamples || At<std::int32_t>(geom,kGeomStorageSize)!=sw::kSamples*sw::kSamples ||
           sc[0]!=static_cast<float>(sw::kCell) || sc[2]!=static_cast<float>(sw::kCell) || std::fabs(sc[1]-1.0f)>1e-4f ||
           std::fabs(At<float>(geom,kGeomScale)-sw::kHeightScale)>1e-6f*sw::kHeightScale || std::fabs(At<float>(geom,kGeomOffset)-sw::kHeightOffset)>1e-3f || at.scaled ||
           std::fabs(at.t[0]-pos[0])>0.05f || std::fabs(at.t[1]-pos[1])>0.05f || std::fabs(at.t[2]-pos[2])>0.05f ||
           !st || !Readable(st,static_cast<std::size_t>(sw::kSamples)*sw::kSamples*2,true))return;
        ++found;shape=sh;storage=st;
    });
    if(found!=1)return fail("its body has no single 257 x 257 height field of the runtime's quantisation at its place");
    // The leaves: 64 chunks of 128 m, by their model boxes; each drawn from itself, upright at the parking place, its
    // umbra box the CopyChunk formula's (else this does not read the chunk right).
    std::vector<Leaf> leaves(sw::kLeaves);
    int seen=0;
    for(unsigned char* c:ChunksOf(b.fmex)) {
        const float* box=reinterpret_cast<const float*>(c+kChunkBox);
        const int k=sw::LeafOf(box[0],box[2],box[4],box[6]);
        if(k<0)continue;
        if(leaves[k].chunk)return fail("two chunks on one leaf");
        auto* const parked=At<unsigned char*>(c,kChunkSelf);
        if(parked!=c && (!parked || !SharedPoolLeaf(b.fmex+kFieldRender,c,parked) || !Readable(parked,kChunkSize)))
            return fail("unowned parking geometry");
        const auto* const mesh=At<const unsigned char*>(parked,kChunkMeshes);
        if(At<std::uint64_t>(parked,kChunkMeshCount)!=1 || !mesh || !Readable(mesh,kMeshSize) || At<float>(mesh,kMeshCell)!=kRoadCell ||
           At<std::uint32_t>(mesh,kMeshFlags)!=kFlags4 || At<std::uint32_t>(mesh,kMeshShader)!=kShader4)
            return fail("a leaf's mesh has not this version's materials (install the test range again)");
        Leaf& l=leaves[k];
        l.chunk=c;l.parked=parked;
        std::memcpy(l.box0,c+kChunkBox,sizeof l.box0);std::memcpy(l.world0,c+kChunkWorld,sizeof l.world0);
        std::memcpy(l.obb0,c+kChunkObb,sizeof l.obb0);
        l.look.Stage(l.box0,l.world0,l.obb0,false);
        l.look.due=false;
        const float* w=l.world0;
        const bool upright=std::fabs(w[0]-1.0f)<1e-4f && std::fabs(w[5]-1.0f)<1e-4f && std::fabs(w[10]-1.0f)<1e-4f &&
                           std::fabs(w[1])+std::fabs(w[2])+std::fabs(w[4])+std::fabs(w[6])+std::fabs(w[8])+std::fabs(w[9])<1e-4f;
        if(!upright || std::fabs(w[12]-s.park[0])>0.05f || std::fabs(w[13]-s.park[1])>0.05f || std::fabs(w[14]-s.park[2])>0.05f)
            return fail("a leaf is not upright at the parking place");
        float obb[16];
        if(!sw::ObbOf(l.box0,l.box0+4,l.world0,ObbW(),obb))return fail("a leaf's umbra box is not finite");
        for(int i=0;i<16;++i)
            if(!(std::fabs(obb[i]-l.obb0[i])<=1e-3f*(1.0f+std::fabs(l.obb0[i]))))return fail("a leaf's umbra box is not CopyChunk's formula");
        ++seen;
    }
    if(seen!=sw::kLeaves)return fail("not 64 leaves of 128 m");
    b.body=bodies[0];b.bodyId=id;b.rootShape=rootShape;b.shape=shape;b.storage=storage;
    b.leaves=std::move(leaves);
    b.resolved=true;
    NoteParked(slot);
    return true;
}

// --- a block's publication ---------------------------------------------------------------------------------------------
sw::Window CurrentWindow() noexcept {
    sw::Window w;
    w.origin=origin;w.half=static_cast<double>(HavokHalf());w.margin=kWindowMargin;
    return w;
}
// Where the probe's own warps go: the ground round the origin, however wide the window is.
sw::Window ProbeWindow() noexcept { sw::Window w=CurrentWindow();w.half=(std::min)(w.half,6000.0);return w; }
namespace reservefloor {
void Promote(sw::BlockKey key) noexcept;
void Mark(const sw::Event* event) noexcept;
bool Supported(sw::BlockKey key) noexcept;
bool Owns(std::uint32_t id) noexcept;
void Sweep(bool all,bool retire) noexcept;
}
// The block at `key` with `build`'s ground: the field written and moved, each leaf moved and drawn from its new vertices.
// Takes `built`'s pictures.
bool Publish(int slot,Built& built) noexcept {
    const sw::BlockBuild& build=built.ground;
    Block& b=blocks[slot];
    unsigned char* const h=Holder();
    std::uint32_t id=0;
    if(!b.resolved || !h || !BodyLive(b.body,h,&id) || id!=b.bodyId)return false;
    if(!sw::InWindow(CurrentWindow(),build.key)) {
        if(logs++<kMostLogs)Log("STREAMWORLD refused: block (%d,%d) is outside the physics window",build.key.x,build.key.z);
        return false;
    }
    const float x=static_cast<float>(sw::BlockOriginX(build.key)-origin.x),z=static_cast<float>(sw::BlockOriginZ(build.key)-origin.z);
    const float y=static_cast<float>(sw::kBodyY+build.heightShift);
    const bool same=b.live && b.at==build.key && b.rayLift==static_cast<float>(build.heightShift);
    unsigned kept=0;
    if(built.source.mask!=sw::update::kAll) {
        bool valid=built.source.Valid(same,b.pubGen);
        for(int k=0;k<sw::kLeaves && valid;++k)if(!built.image[k]->geometry) {
            const auto& old=b.leaves[k].pub;
            valid=old && old->geometry;
            if(valid){built.image[k]->geometry=old->geometry;++kept;}
        }
        if(!valid) {
            // A synchronous floor publication or re-assignment won the
            // slot since the job was made. Never mix two ground epochs.
            Built full;
            BuildAll(Job{slot,b.gen,build.key,origin.y,edits,placeSurface},full);
            return full.ok && Publish(slot,full);
        }
    }
    // Every leaf's box first: a wild one (NaN, past 1e6) refuses the whole block before anything is written.
    float boxes[sw::kLeaves][8],worlds[sw::kLeaves][16],obbs[sw::kLeaves][16];
    for(int k=0;k<sw::kLeaves;++k) {
        const Leaf& l=b.leaves[k];
        std::memcpy(boxes[k],l.box0,sizeof boxes[k]);
        const float lo=build.lo[k],hi=build.hi[k];
        boxes[k][1]=0.5f*(lo+hi);boxes[k][5]=(std::max)(0.5f*(hi-lo),0.05f);
        std::memcpy(worlds[k],l.world0,sizeof worlds[k]);
        worlds[k][12]=x;worlds[k][13]=y;worlds[k][14]=z;
        if(!sw::ObbOf(boxes[k],boxes[k]+4,worlds[k],ObbW(),obbs[k])) {
            if(logs++<kMostLogs)Log("STREAMWORLD refused: block (%d,%d) leaf %d's umbra box is not finite or past 1e6",build.key.x,build.key.z,k);
            return false;
        }
    }
    // Collision: the samples, the field's tree over them, then the body to its place.
    Flush();
    // A burst of explosions is one final grid and one native update at
    // publication. Compare against live storage, never a worker snapshot.
    const auto region=sw::update::Changed(b.storage,build.q.data(),same);
    if(region.Any()) {
        region.Write(b.storage,build.q.data());
        reinterpret_cast<UpdateRegionFn>(image+kUpdateRegion)(b.shape,region.x0,region.z0,region.x1,region.z1);
    }
    const float to[3]={x,y,z};
    const auto* const hk=same ? HkBody(h,id) : nullptr;
    const auto* const p=hk ? reinterpret_cast<const float*>(hk+kBodyPos) : nullptr;
    if(!p || p[0]!=x || p[1]!=y || p[2]!=z)MoveBody(b.body,h,id,to);
    else if(region.Any())reinterpret_cast<RebuildFn>(image+kRebuildBody)(h+kWriteIface,id,0);
    if(same) {
        editWork.kept+=kept;
        editWork.baseJobs+=built.deckUsed;
        editWork.baseHits+=built.deckHit;
        editWork.refreshed+=sw::kLeaves-kept;
        editWork.identical+=!region.Any();
        editWork.full+=region.Samples()==sw::kSamples*sw::kSamples;
        editWork.samples+=region.Samples();
    }
    if(!same)reservefloor::Promote(build.key);
    // Collision is already live. Publish only the final visual state at
    // the frame boundary, even if a second step edits this block again.
    for(int k=0;k<sw::kLeaves;++k) {
        Leaf& l=b.leaves[k];
        l.look.Stage(boxes[k],worlds[k],obbs[k],true);
        Retire(l.pub);
        l.pub=std::move(built.image[k]);
    }
    MarkLooks(b);
    if(!b.live || b.at!=build.key) {
        ++movedCount;
        // streamworld_props.cpp's merge point: the block's props follow it (queued; its tick takes them)
        if(b.live)StreamWorldPropsBlockOut(b.at.x,b.at.z);
        StreamWorldPropsBlockIn(build.key.x,build.key.z,origin.x,origin.y,origin.z);
    } else ++rebuiltCount;
    b.rayLift=static_cast<float>(build.heightShift);b.bodyY=y;
    b.live=true;b.at=build.key;
    NoteParked(slot);
    b.pendingGeometry.Published();
    liveHint[HintIndex(b.at)]=static_cast<unsigned char>(slot);
    return true;
}
// The block back on its parking place, flat, drawn from its own geometry.
void Park(int slot) noexcept {
    Block& b=blocks[slot];
    if(!b.resolved)return;
    const auto s=stream;
    if(!s)return;
    unsigned char* const h=Holder();
    std::uint32_t id=0;
    const bool attached=h && BodyLive(b.body,h,&id) && id==b.bodyId;
    // RETRY detaches the body but retains the map's height field. Restore
    // its samples before the spawn ray can hit a parked block's old hills.
    // FmexGone invalidates the block under this same lock.
    const auto geom=Readable(b.shape,0xC0) ? At<unsigned char*>(b.shape,kShapeGeom) : nullptr;
    constexpr int count=sw::kSamples*sw::kSamples;
    if(geom && Readable(geom,0x50) && At<const void*>(geom,0)==image+kFieldGeomVtbl &&
       At<int>(geom,kGeomStorageSize)==count && At<std::uint16_t*>(geom,kGeomStorage)==b.storage &&
       Readable(b.storage,count*sizeof(*b.storage),true)) {
        if(attached)Flush();
        std::fill(b.storage,b.storage+count,s->flatQ);
        reinterpret_cast<UpdateRegionFn>(image+kUpdateRegion)(b.shape,0,0,sw::kCells,sw::kCells);
        if(attached)MoveBody(b.body,h,id,s->slots[static_cast<std::size_t>(slot)].park);
    }
    for(Leaf& l:b.leaves) {
        l.look.Stage(l.box0,l.world0,l.obb0,false);
        Retire(l.pub);
    }
    MarkLooks(b);
    if(b.live)StreamWorldPropsBlockOut(b.at.x,b.at.z);   // streamworld_props.cpp's merge point
    b.live=false;
    NoteParked(slot);
}

// --- the ground past the blocks -----------------------------------------------------------------------------------------
// Far tile n in slot GroundSlots()+n: its leaves placed like a block's, on the tile's coarse cells, each hidden (at its parking
// place, drawn from itself) while finer ground lies over it. No collision.
struct FarSlot {
    bool asked=false,have=false;
    surface::FarTile want,at;                      // asked for / shown
    float box[sw::kLeaves][8],world[sw::kLeaves][16],obb[sw::kLeaves][16];
    bool shown[sw::kLeaves]={};
    unsigned builds=0;
};
FarSlot farSlots[surface::kFarTiles];
bool farCentred=false;
double farX=0,farZ=0;                              // where the tiles were last asked for round
constexpr double kFarDrift=0.75*surface::kFarSnap; // m the player may go from their centre: half a step and as much again to spare
bool ShowFar(int n,int k,bool show) noexcept {
    FarSlot& f=farSlots[n];
    auto& b=blocks[GroundSlots()+n];
    Leaf& l=b.leaves[static_cast<std::size_t>(k)];
    if(f.shown[k]==show || !l.pub)return false;
    f.shown[k]=show;
    if(show)l.look.Stage(f.box[k],f.world[k],f.obb[k],true);
    else l.look.Stage(l.box0,l.world0,l.obb0,false);
    MarkLooks(b);
    return true;
}
bool PublishFar(int n,Built& built) noexcept {
    FarSlot& f=farSlots[n];
    Block& b=blocks[GroundSlots()+n];
    if(!b.resolved)return false;
    const float at[3]={static_cast<float>(built.tile.x*sw::kBlock-origin.x),static_cast<float>(sw::kBodyY),static_cast<float>(built.tile.z*sw::kBlock-origin.z)};
    const auto leaf=static_cast<float>(built.tile.cell*sw::kLeafCells);
    float box[sw::kLeaves][8],world[sw::kLeaves][16],obb[sw::kLeaves][16];
    for(int k=0;k<sw::kLeaves;++k) {
        const Leaf& l=b.leaves[static_cast<std::size_t>(k)];
        std::memcpy(box[k],l.box0,sizeof box[k]);
        const float lo=built.ground.lo[k],hi=built.ground.hi[k];
        box[k][0]=(static_cast<float>(k%sw::kLeavesPerSide)+0.5f)*leaf;box[k][1]=0.5f*(lo+hi);box[k][2]=(static_cast<float>(k/sw::kLeavesPerSide)+0.5f)*leaf;
        box[k][4]=box[k][6]=0.5f*leaf;box[k][5]=(std::max)(0.5f*(hi-lo),0.05f);
        std::memcpy(world[k],l.world0,sizeof world[k]);
        for(int a=0;a<3;++a)world[k][12+a]=at[a];
        if(!sw::ObbOf(box[k],box[k]+4,world[k],ObbW(),obb[k])) {
            if(logs++<kMostLogs)Log("STREAMWORLD far tile %d (%d,%d): leaf %d's umbra box is not finite",n,built.tile.x,built.tile.z,k);
            return false;
        }
    }
    for(int k=0;k<sw::kLeaves;++k)ShowFar(n,k,false);
    std::memcpy(f.box,box,sizeof box);std::memcpy(f.world,world,sizeof world);std::memcpy(f.obb,obb,sizeof obb);
    for(int k=0;k<sw::kLeaves;++k) {
        Leaf& l=b.leaves[static_cast<std::size_t>(k)];
        Retire(l.pub);
        l.pub=std::move(built.image[k]);
    }
    f.at=built.tile;f.have=true;++f.builds;
    farStale.store(true,std::memory_order_release);
    return true;
}
bool KeyLive(const sw::BlockKey& k) noexcept;
int ShowFarLeaves() noexcept;
// The far tiles round the player: asked for when it has gone far enough, taken when built, each leaf shown where no finer
// ground is. `px`, `pz` world.
void FarTick(double px,double pz) noexcept {
    const int first=GroundSlots();
    if(poolCount<=surface::kFarTiles)return;
    if(!farCentred || std::fabs(px-farX)>kFarDrift || std::fabs(pz-farZ)>kFarDrift) {
        farCentred=true;
        const surface::FarTile t=surface::FarAt(0,px,pz);
        farX=(t.x+8)*sw::kBlock;farZ=(t.z+8)*sw::kBlock;
        for(int n=0;n<surface::kFarTiles;++n) {
            FarSlot& f=farSlots[n];
            const surface::FarTile want=surface::FarAt(n,px,pz);
            if(f.asked && f.want==want)continue;
            f.asked=true;f.want=want;
            EnqueueFar(first+n,want);
        }
    }
    for(int n=0;n<surface::kFarTiles;++n) {   // one a frame
        Block& b=blocks[first+n];
        if(!b.ready)continue;
        if(b.ready->tile==farSlots[n].want && PublishFar(n,*b.ready)) {
            b.pubGen=b.readyGen;++b.publishes;b.pubAt=NowMs();
            if(logs<kMostLogs) {
                ++logs;
                Log("STREAMWORLD far tile %d: corner (%d,%d), %d m cells, built in %.1f ms",n,farSlots[n].at.x,farSlots[n].at.z,farSlots[n].at.cell,b.ready->ms);
            }
        }
        b.ready.reset();
        break;
    }
    if(farStale.exchange(false,std::memory_order_acq_rel) || !(Cfg().slot5Work && stepab::On(stepab::Item::slot5)))ShowFarLeaves();
    else if(Cfg().debug) {
        static int skipped=0;
        if(++skipped==60) {
            skipped=0;
            const int changed=ShowFarLeaves();
            if(changed && logs<kMostLogs){++logs;Log("STREAMWORLD far cover stale: %d leaves",changed);}
        }
    }
}
int ShowFarLeaves() noexcept {
    int changed=0;
    // the blocks a 32 m tile shows (its leaves, a block each), whatever covers them in turn
    const auto finer=[&](const sw::BlockKey& k) {
        for(int n=0;n<surface::kFarMid;++n) {
            const FarSlot& f=farSlots[n];
            if(f.have && k.x>=f.at.x && k.z>=f.at.z && k.x<f.at.x+sw::kLeavesPerSide && k.z<f.at.z+sw::kLeavesPerSide)return true;
        }
        return false;
    };
    static std::vector<sw::BlockKey> live;   // sorted, its room kept: asked for every leaf's blocks below
    live.clear();
    for(const Block& b:blocks)if(b.live)live.push_back(b.at);
    std::sort(live.begin(),live.end());
    for(int n=0;n<surface::kFarTiles;++n) {
        const FarSlot& f=farSlots[n];
        if(!f.have)continue;
        const int side=f.at.LeafBlocks();
        for(int k=0;k<sw::kLeaves;++k) {
            const sw::BlockKey a=f.at.Leaf(k);
            bool covered=true;
            for(int j=0;j<side && covered;++j)
                for(int i=0;i<side && covered;++i) {
                    const sw::BlockKey q{a.x+i,a.z+j};
                    covered=std::binary_search(live.begin(),live.end(),q) || (n>=surface::kFarMid && finer(q));
                }
            if(ShowFar(n,k,!covered))++changed;
        }
    }
    return changed;
}
void FarForget() noexcept {
    for(FarSlot& f:farSlots)f=FarSlot{};
    farCentred=false;
    farStale.store(true,std::memory_order_release);
}

// Everything back as the map made it: blocks parked, the plan and the builds dropped.
void PutBackAll(const char* why) noexcept {
    reservefloor::Sweep(true,true);
    int parked=0;
    for(int s=0;s<poolCount;++s)
        if(blocks[s].resolved && (blocks[s].live || blocks[s].leaves[0].pub)){Park(s);++parked;}
    DropJobs();
    for(int slot=0;slot<sw::kFleetPoolSlots;++slot) {
        Block& b=blocks[slot];
        b.ready.reset();b.live=false;
        NoteParked(slot);
    }
    FarForget();
    for(sw::Slot& s:planSlots)s=sw::Slot{};
    if(parked || phase==Phase::kLive)Log("STREAMWORLD %s: %d blocks parked",why,parked);
}

// --- the edits ---------------------------------------------------------------------------------------------------------
// The voxel buildings over it look whether they still stand on something (queued there: any lock may be held here).
std::map<std::uint32_t,sw::Event> priorDigs;
void TellDug(const sw::Event& e) noexcept {
    const auto at=[](double v,double o) noexcept { return static_cast<float>(v-o); };
    voxel::OnGroundChanged(at(e.x-e.radius-sw::kCell,origin.x),at(e.z-e.radius-sw::kCell,origin.z),
                           at(e.x+e.radius+sw::kCell,origin.x),at(e.z+e.radius+sw::kCell,origin.z));
}
// Room has already validated the sequence and inserted the event. Keep
// the complete wire ledger there. Publish only its spatial projection to
// the workers, with the map's immutable height field attached.
const sw::GroundState& RoomGround() noexcept;
void ApplyEvent(const sw::Event& e) noexcept {
    reservefloor::Mark(&e);
    auto next=std::make_shared<sw::GroundState>(RoomGround());
    next->SetBase(edits->BaseTerrain());
    edits=std::move(next);
    priorDigs[e.seq]=e;
    TellDug(e);
    for(int s=0;s<poolCount;++s) {
        if(!planSlots[static_cast<std::size_t>(s)].used)continue;
        const sw::BlockKey& k=planSlots[static_cast<std::size_t>(s)].key;
        if(const auto mask=sw::update::Affected(k,e))Enqueue(s,k,false,mask);
    }
    for(int n=0;n<surface::kFarTiles;++n)
        if(farSlots[n].asked && surface::FarTouched(farSlots[n].want,e))EnqueueFar(GroundSlots()+n,farSlots[n].want);
}
// The whole table replaced (a guest's table from its host, a new run): every planned block rebuilt.
void ReplaceEdits(const sw::Edits& all) noexcept {
    reservefloor::Mark(nullptr);
    auto next=std::make_shared<sw::GroundState>(all);
    next->SetBase(edits->BaseTerrain());   // the ground is the map's, the table the room's
    for(const auto& kv:priorDigs)if(!all.Has(kv.first))TellDug(kv.second);
    for(const auto& kv:all.All())TellDug(kv.second);
    priorDigs=all.All();
    edits=std::move(next);
    for(int s=0;s<poolCount;++s)
        if(planSlots[static_cast<std::size_t>(s)].used)Enqueue(s,planSlots[static_cast<std::size_t>(s)].key);
    for(int n=0;n<surface::kFarTiles;++n)if(farSlots[n].asked)EnqueueFar(GroundSlots()+n,farSlots[n].want);
}
// The block state events' handlers (StreamWorldRegisterState) and what the room handed over under `lock`, delivered after it
// (DeliverStates: a handler may post again).
struct StateHandler { StreamStateFn apply=nullptr; StreamStatesClearFn clear=nullptr; };
std::map<std::uint16_t,StateHandler> stateHandlers;
struct StateNote { bool clear=false; sw::net::State st; };
std::vector<StateNote> stateNotes;
// Game thread, `lock` not held.
void DeliverStates() noexcept {
    std::vector<StateNote> notes;
    AcquireSRWLockExclusive(&lock);
    notes.swap(stateNotes);
    ReleaseSRWLockExclusive(&lock);
    for(const StateNote& n:notes) {
        if(n.clear) {
            for(const auto& kv:stateHandlers)if(kv.second.clear)kv.second.clear();
            continue;
        }
        const auto it=stateHandlers.find(n.st.channel);
        if(it!=stateHandlers.end() && it->second.apply)it->second.apply(n.st.seq,n.st.x,n.st.z,n.st.data.data(),n.st.data.size());
    }
}
// The room's edit table (streamworld_net.h): the host numbers every dig, a guest's come from it. Under `lock` (the tick, the
// channel's callbacks: game thread).
class NetEnv final : public sw::net::Env {
public:
    bool Host() const override { return OnlineHostOnly(); }
    std::uint32_t HostPeer() const override { return plugin_net::HostPeer(); }
    bool Online() const override { return plugin_net::Ready(); }
    std::uint64_t Data() const override { return streamHash; }
    bool Send(std::uint32_t peer,const sw::net::Bytes& b) override { return plugin_net::Send(peer,b.data(),b.size()); }
    void Broadcast(const sw::net::Bytes& b) override { plugin_net::Broadcast(b.data(),b.size()); }
    bool SendHost(const sw::net::Bytes& b) override { return plugin_net::SendHost(b.data(),b.size()); }
    void Apply(const sw::Event& e) override { ApplyEvent(e); }
    void Replace(const sw::Edits& all) override { ReplaceEdits(all); }
    void ApplyState(const sw::net::State& st) override { try { stateNotes.push_back(StateNote{false,st}); } catch(...) {} }
    void Origin(const sw::OriginEpoch& o) override { shiftTo=o;shiftDue=true; }
    void ClearStates() override { try { stateNotes.push_back(StateNote{true,{}}); } catch(...) {} }
};
NetEnv netEnv;
sw::net::Room room(netEnv);
const sw::GroundState& RoomGround() noexcept {return room.Table();}
bool KeyLive(const sw::BlockKey& k) noexcept {
    const auto& candidate=blocks[liveHint[HintIndex(k)]];
    if(candidate.live && candidate.at==k)return true;
    for(const Block& b:blocks)if(b.live && b.at==k)return true;
    return false;
}
bool ContactLive(const sw::BlockKey& key) noexcept {return KeyLive(key) || reservefloor::Supported(key);}
bool LiveAt(double wx,double wz) noexcept { return ContactLive(sw::BlockOf(wx,wz)); }

// --- foci --------------------------------------------------------------------------------------------------------------
void Track(Motion& m,double x,double z,ULONGLONG ms) noexcept {
    const double dt=m.have && ms>=m.ms ? static_cast<double>(ms-m.ms)*.001 : -1.;
    const bool fast=m.trail.confirmed;
    if(!m.trail.Push(x-m.x,z-m.z,dt,m.vx,m.vz) && m.have) {
        const double step=std::hypot(x-m.x,z-m.z);
        if(step>kJumpM) {
            if(logs<kMostLogs){++logs;Log("STREAMWORLD a focus jumped %.0f m to (%.1f, %.1f)",step,x,z);}
        } else if(sw::motion::Ordinary(step,dt,fast)) {
            m.vx=(x-m.x)/dt;m.vz=(z-m.z)/dt;
        }
    }
    m.have=true;m.x=x;m.z=z;m.ms=ms;
}
void AddMover(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned,const float* p,Motion& m,double radius,int priority) {
    const double wx=p[0]+origin.x,wz=p[2]+origin.z;
    Track(m,wx,wz,GameMs());
    foci.push_back(sw::Focus{wx,wz,radius,priority});
    const double ax=wx+m.vx*kLookAheadS,az=wz+m.vz*kLookAheadS;
    if(m.trail.confirmed && radius>0.) {
        sw::motion::Lead(wx,wz,m.vx,m.vz,CurrentWindow(),[&](const auto& key,unsigned rank) {
            foci.push_back({sw::BlockCentreX(key),sw::BlockCentreZ(key),0.,sw::kCamera+1+static_cast<int>(rank)});
        });
    } else if(std::fabs(ax-wx)+std::fabs(az-wz)>1.0)
        foci.push_back(sw::Focus{ax,az,(std::min)(radius,512.0),sw::kLive});
    pinned.insert(sw::BlockOf(wx,wz));
    if(priority==sw::kPlayer) {
        standing.push_back(sw::BlockOf(wx,wz));
        foci.push_back({wx,wz,0.0,sw::kFooting});
    }
}
// A warp's destination (world): the player stands there before this tick's physics step, so its block is wanted, pinned and
// laid this tick (LayStanding).
void Arrive(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned,double wx,double wz) {
    foci.push_back(sw::Focus{wx,wz,playerRadius,sw::kPlayer});
    foci.push_back({wx,wz,0.0,sw::kFooting});
    pinned.insert(sw::BlockOf(wx,wz));
    standing.push_back(sw::BlockOf(wx,wz));
}
unsigned char* PlayerVehicle(const unsigned char* human) noexcept {
    const auto ctrl=At<const unsigned char*>(human,kHumanVehicleCtrl);
    if(!ctrl || !Readable(ctrl,0x10) || At<std::int32_t>(ctrl,8)==0)return nullptr;
    unsigned char* const v=At<unsigned char*>(human,kHumanVehicle);
    return v && Readable(v,kPosition+12) ? v : nullptr;
}
// A round that bursts where it lands, whatever its class (blastsound.cpp's rule: the area damage on its hit, core+0xAF4 0x10, or
// a burst / blast radius): its burst digs the ground there (terrain_destruct.cpp 0x542860), so the ground must be there. A round
// that only hits (a rifle's, a laser's, a flame's) digs nothing and is not looked ahead: a block for every bullet in the air
// would take the pool from the ground the soldiers stand on, and a bullet missing a block not laid yet changes nothing.
bool Bursts(const unsigned char* core) noexcept {
    const float burst=At<float>(core,kCoreBurst),blast=At<float>(core,kCoreBlast);
    return (At<std::uint32_t>(core,kCoreFlags)&fuze::kAreaOnHit) || (std::isfinite(burst) && burst>0.0f) || (std::isfinite(blast) && blast>0.0f);
}
// The probe's far shot (`probe streamworld far`, and the racetrack's before its flight): a shell of its own, stepped here
// as the game steps a round, through the same FarShellCall; taken, its crater must be in the edit table when it lands
// and in its block's build (what the block will be when it is laid), with no game round needed.
struct FarProbe {
    int stage=0;                 // 0 none, 1 flying, 2 taken (waiting for its crater)
    int result=0;                // the last shot's: 1 passed, -1 failed, 0 none yet
    bool racetrack=false;        // the racetrack's: the flight follows
    double p[3]{},v[3]{},a[3]{}; // world
    double target[2]{};
    ULONGLONG lastMs=0,since=0,due=0;
    ULONGLONG dugMs=0,dugFrameMs=0;   // when StreamWorldFarShells dug its crater; that tick's frame (since its previous call)
    double ix=0,iz=0,radius=20.0,depth=0,before=0,tookAt=0;
    std::uint16_t qBefore=0;
};
FarProbe farProbe;
constexpr double kFarRadius=20.0,kFarDamage=100000.0;
constexpr ULONGLONG kFarMostMs=40000,kFarDugMs=1000;
// The sample of block `k` nearest (wx, wz) in its build: what its height field will hold there when it is laid.
std::uint16_t BuiltAt(const sw::BlockKey& k,double wx,double wz) {
    sw::BlockBuild b;
    sw::BuildBlock(*edits,k,origin.y,b);
    const int i=static_cast<int>(std::lround((wx-sw::BlockOriginX(k))/sw::kCell)),j=static_cast<int>(std::lround((wz-sw::BlockOriginZ(k))/sw::kCell));
    const int n=sw::kSamples;
    const std::size_t row=static_cast<std::size_t>(n);
    if(i<0 || j<0 || i>=n || j>=n || b.q.size()!=row*row)return 0;
    return b.q[static_cast<std::size_t>(j)*row+static_cast<std::size_t>(i)];
}
// A bursting shell landing past the window taken over (FarShellCall kTake): its game round (`bullet`; none for the probe's)
// deleted before it leaves the Havok world or flies on through where there is no ground, its crater queued for when it would
// have landed. The host's alone (offline too): a guest deletes its copy, the host's copy of the same round digs it and its
// event digs here. The host resolves prop damage separately from crater depth.
bool TakeShell(unsigned char* bullet,const sw::Impact& im,float radius,float damage,std::uint16_t flags) noexcept {
    terraindig::Blast b{};
    b.radius=radius;b.damage=damage;b.demolitionFlags=flags;
    terraindig::Params params;
    params.scale=Cfg().terrainDestructScale;params.damageRef=Cfg().terrainDestructDamageRef;
    const double depth=terraindig::CentreDepth(b,params,0);
    const ULONGLONG now=GameMs();
    const ULONGLONG due=now+static_cast<ULONGLONG>(std::llround((std::max)(0.0,im.t)*1000.0));
    const bool host=OnlineHostOnly();
    bool queued=false;
    if(host && radius>0 && (depth>0.0 || (bullet && damage>0))) {
        ReturningShot shot{};
        static_cast<sw::FarShell&>(shot)={im.x,im.z,static_cast<double>(radius),depth,due,im.y,bullet ? damage : 0.f,flags};
        if(bullet) {
            const auto* core=bullet+kBulletCore;
            const auto* gdi=core+0x730;
            shot.real=true;
            // 0x547C30 takes the ownership side from +2 when +1 is
            // present. Keep that launch-time choice for room impacts.
            shot.useSourceSide=gdi[1];shot.sourceSide=gdi[2];
            shot.kind=At<std::int32_t>(gdi,0x20);
            shot.team=At<std::int32_t>(gdi,0x24);
            shot.owner=ObjRef{At<const void*>(gdi,0x10),At<const void*>(gdi,0x18)};
            const auto finite=[](float v,float alt){return std::isfinite(v) ? v : alt;};
            shot.size=finite(At<float>(gdi,0x54),0.f);
            shot.ratio=finite(At<float>(gdi,0x64),.5f);
            shot.shield=finite(At<float>(gdi,0x68),1.f);
            const double scale=finite(At<float>(core,0xA38),0.f);
            for(int i=0;i<3;++i) {
                const double speed=At<float>(core,kCoreVel+4*i)+im.t*At<float>(core,kCoreAcc+4*i);
                shot.impulse[i]=finite(static_cast<float>(speed*scale),0.f);
            }
        }
        try {queued=farShells.Push(std::move(shot));} catch(...) {queued=false;}
        if(queued)++farQueued;
        else {
            if(!farFull++)Log("SWFAR capture failed, retaining native ownership");
            return false;  // never delete a valid projectile before taking ownership
        }
    }
    ++farTaken;
    if(bullet && roundPair.stage==2)for(int i=0;i<2;++i) {
        auto& test=roundPair.test[i];
        if(test.shot.Is(bullet)) {
            ++test.captures;
            Log("SWPAIR takeover index=%d queued=%d live=%d x=%.4f z=%.4f due=%.4f captures=%u",
                i,queued ? 1 : 0,LiveAt(im.x,im.z) ? 1 : 0,im.x,im.z,im.t,test.captures);
        }
    }
    if(bullet)edf41c::DeleteObject(bullet);
    if(!bullet || logs<kMostLogs) {
        if(bullet)++logs;
        Log("SWFAR take x=%.2f z=%.2f t=%.2f radius=%.2f depth=%.3f host=%d queued=%d%s",im.x,im.z,im.t,static_cast<double>(radius),depth,
            host ? 1 : 0,queued ? 1 : 0,bullet ? "" : " probe=1");
    }
    if(!bullet && farProbe.stage==1) {
        farProbe.stage=2;
        farProbe.ix=im.x;farProbe.iz=im.z;farProbe.depth=depth;farProbe.due=due;farProbe.tookAt=farProbe.p[0]-origin.x;
        farProbe.before=edits->Sample(im.x,im.z);
        farProbe.qBefore=BuiltAt(sw::BlockOf(im.x,im.z),im.x,im.z);
    }
    return true;
}
// The step FarShellCall judges a shell over: since the last AddShells (a stall or the first: one 60th).
double ShellTick() noexcept {
    const ULONGLONG ms=GameMs();
    const ULONGLONG gap=shellTickMs && ms>shellTickMs ? ms-shellTickMs : 17;
    shellTickMs=ms;
    shellTickSeconds=(std::min)(0.25,static_cast<double>(gap)*0.001);
    return shellTickSeconds;
}
// The bursting rounds' landing points (their ballistic path against the final ground): the ground is there when they hit. A
// guided missile's path is not ballistic: its tangent is looked ahead each frame, closing on the real point as it comes in.
// One landing past the window's ground is taken over (TakeShell) once it lands or would leave the Havok world.
#include "streamworld_ordnance.inc"
// The probe's far shot started (sw::LobPast). False: refused, said.
bool FarStart(double dist,bool racetrack) noexcept {
    if(farProbe.stage!=0){Log("SWFAR refused: a shot is out");return false;}
    if(!OnlineHostOnly()){Log("SWFAR refused: a guest (the host digs the far craters)");return false;}
    const unsigned char* const h=PlayerHuman();
    if(!h){Log("SWFAR refused: no player");return false;}
    const float* q=reinterpret_cast<const float*>(h+kPosition);
    FarProbe f;
    f.racetrack=racetrack;
    const sw::FarLob lob=sw::LobPast(*edits,CurrentWindow(),q[0]+origin.x,q[2]+origin.z,dist);
    if(!lob.ok){Log("SWFAR refused: no path from x=%.1f z=%.1f comes down past the window's ground",lob.p[0],lob.p[2]);return false;}
    std::memcpy(f.p,lob.p,sizeof f.p);std::memcpy(f.v,lob.v,sizeof f.v);std::memcpy(f.a,lob.a,sizeof f.a);
    std::memcpy(f.target,lob.target,sizeof f.target);
    f.stage=1;f.since=GameMs();
    farProbe=f;
    Log("SWFAR start from x=%.1f z=%.1f y=%.1f to x=%.1f z=%.1f (%.0f m) in %.0f s, the window's half %.0f m",f.p[0],f.p[2],f.p[1],
        f.target[0],f.target[1],f.target[0]-f.p[0],sw::kFarFlightS,static_cast<double>(HavokHalf()));
    return true;
}
// The probe's far shot judged once its crater was dug (StreamWorldFarShells: the first terrain tick at or past its landing
// time, so in the frame it would have burst in: late by at most that frame; not dug kFarDugMs past it fails): its crater (a
// host's event at the landing point) in the edit table, the ground there lowered by half its depth at least, the block's build there lower too
// (what it holds when it is laid: the crater is still there when the window comes to it), the block outside the window.
void FarStep() noexcept {
    if(farProbe.stage==0)return;
    const ULONGLONG ms=GameMs();
    if(ms-farProbe.since>kFarMostMs) {
        Log("SWFAR fail: %s within %llu s (TerrainDestruction on? the far craters are dug by its tick)",
            farProbe.stage==1 ? "not taken" : "its crater not in the edit table",static_cast<unsigned long long>(kFarMostMs/1000));
        farProbe.stage=0;farProbe.result=-1;
        return;
    }
    if(farProbe.stage!=2)return;
    if(!farProbe.dugMs) {
        if(ms<farProbe.due+kFarDugMs)return;
        Log("SWFAR fail: its crater not dug within %llu ms of its landing (TerrainDestruction on? the far craters are dug by its tick)",
            static_cast<unsigned long long>(kFarDugMs));
        farProbe.stage=0;farProbe.result=-1;
        return;
    }
    const sw::BlockKey k=sw::BlockOf(farProbe.ix,farProbe.iz);
    std::uint32_t seq=0;
    if(const std::vector<sw::Event>* evs=room.Table().EventsIn(k))
        for(const sw::Event& e:*evs)if(std::fabs(e.x-farProbe.ix)<0.5 && std::fabs(e.z-farProbe.iz)<0.5)seq=e.seq;
    const double after=edits->Sample(farProbe.ix,farProbe.iz);
    std::uint16_t qAfter=0;
    try { qAfter=BuiltAt(k,farProbe.ix,farProbe.iz); } catch(...) { qAfter=0; }
    const bool inside=sw::InWindow(CurrentWindow(),k);
    const ULONGLONG late=farProbe.dugMs-farProbe.due;   // dug at or past due (TakeDue)
    const bool sameFrame=late<=farProbe.dugFrameMs;
    const bool ok=seq && after<=farProbe.before-0.5*farProbe.depth && qAfter && qAfter<farProbe.qBefore && !inside && sameFrame;
    Log("SWFAR done ok=%d seq=%u x=%.2f z=%.2f key=(%d,%d) in_window=%d taken_at_x=%.1f depth=%.3f before=%.4f after=%.4f q_before=%u q_after=%u "
        "late_ms=%llu frame_ms=%llu same_frame=%d",ok ? 1 : 0,seq,farProbe.ix,farProbe.iz,k.x,k.z,inside ? 1 : 0,farProbe.tookAt,farProbe.depth,
        farProbe.before,after,static_cast<unsigned>(farProbe.qBefore),static_cast<unsigned>(qAfter),static_cast<unsigned long long>(late),
        static_cast<unsigned long long>(farProbe.dugFrameMs),sameFrame ? 1 : 0);
    farProbe.stage=0;farProbe.result=ok ? 1 : -1;
}
// The team's actual actors, including remote riders, infantry without a lock
// point and enemies which temporarily disable lock-on. Never transfer ownership
// or spawn/delete an actor when a player changes blocks. Stock AI, projectiles
// and online damage attribution keep running in the same mission.
constexpr unsigned kBattleManager=0x20B2978,kBattleWalk=0x5E0C80;
constexpr unsigned char kBattleSignature[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x56,0x57,0x41,0x56,0x48,0x83};
struct BattleScan {
    sw::Window window;
    sw::Occupancy ground;
    sw::FootingScan footing;
    std::unique_ptr<sw::islands::Residence> groups;
    const islandprobe::Observer* dispatcher=nullptr;
    bool onlyFooting=false;
    // Classification is a property of the vtable during this locked
    // walk. Player/rider status is always tested per actor.
    struct Class {const void* vt=nullptr;bool soldier=false;};
    Class classes[32]{};
    bool Soldier(const unsigned char* actor) noexcept {
        const auto* vt=At<const void*>(actor,0);
        auto& item=classes[(reinterpret_cast<std::uintptr_t>(vt)>>5)&31u];
        if(!vt || item.vt!=vt)item={vt,IsPlayerClassSoldier(actor)};
        return item.soldier;
    }
    const unsigned char* local=nullptr;
    unsigned players=0,foes=0,allies=0;
    sw::Extent where;            // the players and what they ride (world)
    sw::Extent actors;           // live combatants can approach an edge while players stay still
    double foeHp=0,allyHp=0;
    std::vector<unsigned char*>* living=nullptr;   // wanted: the foes alive
    std::vector<StreamBody>* bodies=nullptr;       // wanted: where each stands (StreamWorldBodies)
    bool hasOutsideBody=false;                     // a non-player body was added outside `actors`
    bool failed=false;
};
template<bool grouped> void BattlePoint(BattleScan& scan,const unsigned char* o,bool playerActor) {
    const auto p=reinterpret_cast<const float*>(o+kPosition);
    const double wx=p[0]+origin.x,wz=p[2]+origin.z;
    scan.footing.Add(scan.ground,scan.window,wx,wz,playerActor);
    if constexpr(grouped)scan.dispatcher->claim(*scan.groups,scan.window,o,wx,wz,playerActor);
    if(playerActor)scan.where.Add(wx,wz);
    const bool inHalf=!scan.onlyFooting && std::abs(p[0])<=scan.window.half && std::abs(p[2])<=scan.window.half;
    if(inHalf)scan.actors.Add(wx,wz);
    if(scan.bodies && std::isfinite(p[0]+p[1]+p[2]) && (o!=scan.local || PlayerVehicle(o))) {
        scan.bodies->push_back({wx,p[1]+origin.y,wz,const_cast<unsigned char*>(o),playerActor});
        if(!playerActor && !inHalf)scan.hasOutsideBody=true;
    }
}
template<bool grouped> void BattleVisitInline(BattleScan& scan,const unsigned char* o) {
    if(!o)return;
    if(o[scene::kObjFlags]&scene::kObjDeleted)return;
    const bool participant=o==scan.local || (scan.Soldier(o) &&
        (edf::IsAnyPlayer(o) || At<const void*>(o,0x1ED0)));
    if(o[kDead]) {   // no unit; but what a dead player lies in is still theirs, not an empty one to be moved (StreamWorldBodies)
        const auto* v=participant && scan.bodies ? PlayerVehicle(o) : nullptr;
        const auto* p=v ? reinterpret_cast<const float*>(v+kPosition) : nullptr;
        if(p && std::isfinite(p[0]+p[1]+p[2]))
            scan.bodies->push_back({p[0]+origin.x,p[1]+origin.y,p[2]+origin.z,const_cast<unsigned char*>(v),true});
        return;
    }
    BattlePoint<grouped>(scan,o,participant);
    if(participant) {
        ++scan.players;
        if(const auto* v=PlayerVehicle(o))BattlePoint<grouped>(scan,v,true);
    } else if(!scan.onlyFooting) {
        const int team=At<int>(o,kTeam);
        const float hp=At<float>(o,kHp);
        if(team==1){++scan.foes;if(std::isfinite(hp))scan.foeHp+=hp;if(scan.living && hp>0.0f)scan.living->push_back(const_cast<unsigned char*>(o));}
        if(team==0 || team==kTeamFriend){++scan.allies;if(std::isfinite(hp))scan.allyHp+=hp;}
    }
}
// Exact in-order traversal of BattleManager's per-team std::set trees (0x5E0C80: rows at mgr+0x38, stride 0x38,
// node {left +0, parent +8, right +0x10, isNil +0x19, object +0x20}). Running directly under ScanBattle's single
// lock + outer SEH frame avoids 1,500+ nested SEH prologues, indirect virtual dispatches, and reentrant CS enters.
// Last walk's nodes and objects, as hints of what comes next (edf/walk_trail.h).
using BattleTrail=edf::WalkTrail<2>;
BattleTrail battleTrail;
template<bool grouped> void WalkBattleTrees(const unsigned char* rowBase,std::uint64_t rows,BattleScan& scan) {
    constexpr std::size_t kStride=0x38,kMaxNodes=1u<<20;
    std::size_t visited=0;
    for(std::uint64_t r=0;r<rows;++r) {
        const auto* head=At<const unsigned char*>(rowBase,static_cast<std::size_t>(r)*kStride);
        if(!head)continue;
        const auto* node=At<const unsigned char*>(head,0);
        while(node!=head) {
            if(!node || ++visited>kMaxNodes){scan.failed=true;return;}
            battleTrail.Ahead(visited-1,[](const BattleTrail::Row& row) noexcept {
                edf::Fetch(row.link[0]);
                edf::Fetch(row.link[1]);edf::Fetch(row.link[1],kPosition);edf::Fetch(row.link[1],kDead);
                edf::Fetch(row.link[1],kTeam);edf::Fetch(row.link[1],scene::kObjFlags);
            });
            const auto* obj=At<const unsigned char*>(node,0x20);
            battleTrail.Met(visited-1,{{node,obj}});
            BattleVisitInline<grouped>(scan,obj);
            const auto* right=At<const unsigned char*>(node,0x10);
            if(!right){scan.failed=true;return;}
            if(!right[0x19]) {
                node=right;
                for(;;) {
                    const auto* left=At<const unsigned char*>(node,0);
                    if(!left){scan.failed=true;return;}
                    if(left[0x19])break;
                    node=left;
                }
            } else {
                const auto* parent=At<const unsigned char*>(node,8);
                while(parent && !parent[0x19] && node==At<const unsigned char*>(parent,0x10)) {
                    node=parent;
                    parent=At<const unsigned char*>(parent,8);
                }
                if(!parent){scan.failed=true;return;}
                node=parent;
            }
        }
    }
}
bool ScanBattle(BattleScan& scan) noexcept {
    scan.local=PlayerHuman();
    auto* mgr=At<unsigned char*>(image,kBattleManager);
    if(!mgr || !Readable(mgr,0x50))return false;
    const std::uint64_t rows=team_walk::WalkRows(mgr);
    if(!rows || !Matches(kBattleWalk,kBattleSignature,sizeof kBattleSignature))return false;
    if((scan.onlyFooting || scan.bodies) && islandprobe::installed.load(std::memory_order_acquire)) {
        scan.dispatcher=islandprobe::observer.load(std::memory_order_acquire);
        if(scan.dispatcher && scan.dispatcher->residency())scan.groups.reset(new(std::nothrow) sw::islands::Residence);
    }
    auto* guard=reinterpret_cast<CRITICAL_SECTION*>(mgr+8);
    if(!TryEnterCriticalSection(guard))return false;
    const auto* rowBase=At<const unsigned char*>(mgr,0x38);
    const bool grouped=scan.groups!=nullptr;
    __try {
        if(grouped)WalkBattleTrees<true>(rowBase,rows,scan);
        else WalkBattleTrees<false>(rowBase,rows,scan);
    } __except(EXCEPTION_EXECUTE_HANDLER){scan.failed=true;}
    LeaveCriticalSection(guard);
    const bool valid=!scan.failed && At<void*>(image,kBattleManager)==mgr;
    if(valid && scan.groups && scan.dispatcher==islandprobe::observer.load(std::memory_order_acquire))
        scan.dispatcher->commit(*scan.groups,scan.window,scan.footing,scan.ground,scan.onlyFooting);
    return valid;
}
sw::Occupancy lastGround;
ULONGLONG lastBattleLog=0;
void SeeUnit(void* ctx,const void*,const float* aim) {
    auto& scan=*static_cast<BattleScan*>(ctx);
    scan.footing.Add(scan.ground,scan.window,aim[0]+origin.x,aim[2]+origin.z,false);
}
std::vector<StreamBody> bodiesNow,bodiesNext;
void AddUnits(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& held) {
    BattleScan scan{};
    bodiesNext.clear();
    if(bodiesNext.capacity()<bodiesNow.size())bodiesNext.reserve(bodiesNow.size()+16);
    scan.bodies=&bodiesNext;
    scan.window=CurrentWindow();
    const bool complete=ScanBattle(scan);
    if(complete)bodiesNow.swap(bodiesNext);
    else for(StreamBody& u:bodiesNow)u.object=nullptr;   // the last ones' places: what they were may be gone
    bodiesNext.clear();
    VisitLockPoints(&SeeUnit,&scan); // multi-part targets may span a block edge
    scan.footing.Materialize(scan.ground);
    if(!complete) {
        scan.ground.actors.insert(lastGround.actors.begin(),lastGround.actors.end());
        scan.ground.players.insert(lastGround.players.begin(),lastGround.players.end());
    }
    field=Field{scan.where,static_cast<int>(scan.foes+scan.allies),complete,scan.actors,
                field.complete ? field.players : sw::Extent{},scan.players};
    scan.ground.Append(foci,held,standing);
    const sw::Extent* actorBounds=complete && !scan.hasOutsideBody ? &scan.actors : nullptr;
    streamnav::Approaches(bodiesNow,scan.window,scan.ground,foci,GameMs(),actorBounds);
    lastGround=std::move(scan.ground);
    lastUnits=held.size();
    if(Cfg().debug && GameMs()-lastBattleLog>=2000) {
        lastBattleLog=GameMs();
        const auto* h=PlayerHuman();
        const auto* p=h ? reinterpret_cast<const float*>(h+kPosition) : nullptr;
        Log("SWBATTLE complete=%d players=%u blocks=%zu player=(%.0f,%.0f) allies=%u hp=%.1f enemies=%u hp=%.1f",
            complete ? 1 : 0,scan.players,lastUnits,p ? p[0] : 0.0,p ? p[2] : 0.0,scan.allies,scan.allyHp,scan.foes,scan.foeHp);
    }
}
// The view the map's camera hook shows in place of the soldier's (the M map, the Tempest's TV, the camcorder's free flight:
// map.cpp MapShownView): the ground it looks at is wanted (kCamera, the lowest), so what the view shows far off is laid.
void AddCamera(std::vector<sw::Focus>& foci) noexcept {
    float eye[3],look[3];
    if(!MapShownView(eye,look))return;
    const double p[3]={eye[0]+origin.x,eye[1]+origin.y,eye[2]+origin.z};
    double d[3]={static_cast<double>(look[0])-eye[0],static_cast<double>(look[1])-eye[1],static_cast<double>(look[2])-eye[2]};
    const double len=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    if(!(len>1e-3))return;
    for(double& c:d)c/=len;
    const double a[3]={0.0,0.0,0.0};
    // the line of sight (1 m/s for kCameraReach s) against the final ground; none within reach: the point looked at
    const sw::Impact im=sw::PredictImpact(*edits,p,d,a,kCameraReach,16.0);
    if(im.hit)foci.push_back(sw::Focus{im.x,im.z,kCameraRadius,sw::kCamera});
    else foci.push_back(sw::Focus{look[0]+origin.x,look[2]+origin.z,kCameraRadius,sw::kCamera});
}
// The support calls' places (StreamWorldHoldLocal) until their time is up.
void AddHolds(std::vector<sw::Focus>& foci) noexcept {
    const ULONGLONG now=GameMs();
    holds.erase(std::remove_if(holds.begin(),holds.end(),[now](const Hold& h){ return h.until<=now; }),holds.end());
    for(const Hold& h:holds)foci.push_back(sw::Focus{h.x,h.z,h.radius,sw::kShell});
}

// --- the probe (the autopilot's `probe streamworld ...`) ----------------------------------------------------------------
SRWLOCK requestLock=SRWLOCK_INIT;
sw::ProbeRequest queued;
std::atomic<bool> pending{false};
enum class Run : std::uint8_t { kIdle,kAway,kFill,kHold,kDrop,kJump,kFar,kFly,kPlace,kFind,kSettle,kStraight,kWin };
// A warp check: the soldier warped onto the window's block not laid nor wanted farthest from it (kJumps in turn), watched kJumpWatchMs:
// its block live the tick after the warp (laid before the physics step), the soldier standing on the streamed surface and
// never more than kJumpDrop m under where it was put.
struct JumpCheck {
    sw::BlockKey key;
    double x=0,z=0,from=0;          // world; from: m from where the soldier was
    int stage=0,liveBefore=0,liveNext=-1;
    unsigned laysBefore=0;
    ULONGLONG since=0;
    float put[3]{},lowest=0.0f;
};
// A rigid-body drop check: a tank let go kDropHeight m over a live block's flattest spot (lap 0: before the flight, after the
// reference drop on the airfield; else at that lap's start), its block pinned meanwhile; judged once it is still: its origin
// over the streamed surface against the ride height the reference measured. Not still kDropMostMs after it appeared (rocked
// by something, 2026-12-14 seventh run's reference: 6 cm over 0.5 s at 10 s): judged all the same when all it does is turn on the
// spot, as an empty tank does (streamworld_turn_logic.h: its poses over the last kDropTurnMs); else not, the tank deleted and
// dropped again, kDropTries times at most (then a SWDROP fail).
struct DropCheck {
    sw::BlockKey key;
    int lap=0,slot=-1,stage=0;      // stage: 0 place, 1 find, 2 watch
    int tries=0;                    // drops not still in time, dropped again
    double x=0,z=0,movedMs=0;       // movedMs: from its block's last publish to the drop
    ULONGLONG since=0,lastSample=0;
    float place[3]{};
    std::vector<const void*> before;
    unsigned char* obj=nullptr;
    bool ref=false;                 // the reference: on the rear airfield's level area (flat, y 12)
    double cosine=1.0,resid=0.0;    // the ground plane fitted round the point: its slope's cosine, the worst sample off it
    double rayOff=NAN;              // the collision's ground (MapFixedRay) under the drop point less SurfaceY there
    struct At { ULONGLONG ms; float p[3]; };
    std::deque<At> path;            // its position over the last kDropStillMs
    std::deque<swturn::Pose> poses; // its body, world, over the last kDropTurnMs (a sample each kDropSampleMs)
};
struct Dig { std::uint32_t seq=0; double x=0,z=0,s=0; bool said=false; int pubSlot=-1; std::uint32_t pubGen=0; float before=NAN;
             double lastS=0; bool gone=false; int visits=0,moves=0; };
// A dig whose block is live or held when its time comes (a living unit stands in it, the player, a hold: §11.12) would never
// see its block recycled, and the run could not tell a crater laid again from the table from one never taken down: it is
// moved on along the track by kDigMoveM, at most kDigMoves times (8 km of the lap's 10.8), to a block nothing keeps.
constexpr double kDigMoveM=512.0;
constexpr int kDigMoves=16;
struct RearObservation {
    WeakRef object;
    double x=0,z=0;
    float hp=0;
    bool original=false;
};
struct Probe {
    Run run=Run::kIdle;
    sw::ProbeRequest req;
    struct Pressure {
        unsigned stage=0;
        int asked=0;
        ULONGLONG since=0;
        std::uint32_t id[2]{},again=0;
        std::uint16_t centre[2]{};
    } pressure;
    double s=0;                 // m flown
    ULONGLONG lastMs=0,lastSample=0,since=0;
    double fx=0,fz=0;           // the focus, world
    std::vector<Dig> digs;
    int digsDone=0;
    float place[3]{};
    std::vector<const void*> before;
    unsigned char* tank=nullptr;
    bool tankSaid=false;        // its first sample checked against where it was placed
    int samples=0;
    bool win=false;             // WinStep due this tick
    ULONGLONG nudge=0;          // AwayStep: which walk after the return, from 1 (kNudges + 1: said)
    unsigned walkedFrom=0,stood=0,nudgeTicks=0;   // ProbeWalked then; of its ticks, those it stood on the ground
    float nudgeFrom[3]{};
    double nudged=0;            // m, the farthest any of them got it
    sw::WinWaves<WeakRef> waves;
    double waveHp=0;            // of the foes coming
    // memory: committed MB when the ring was filled, at the hold's end, at each lap's end; publishes since the start; the
    // settling window (its first reading and when)
    double memFilled=0,memHeld=0,memLap=0,memWin=0;
    ULONGLONG lapMs=0,winMs=0;
    int lap=0;
    unsigned pubs=0,lapPubs=0;
    std::deque<DropCheck> drops;    // the front one runs
    std::deque<JumpCheck> jumps;    // the front one runs
    float home[3]{};                // local: where the soldier stood before the jumps (warped back after, not towed)
    double ride=NAN;                // the tank's origin over flat streamed ground at rest (the reference drop)
    // tow=1: 0 at the track's start, 1 round it, 2 down to the ground; when that stage began, the last state row
    int towStage=0;
    ULONGLONG towAt=0,towStateAt=0;
    float towPut[3]{};              // local: where the last warp put the soldier
    double towWarpS[2]{};           // the track's s of the last two warps (the newest first)
    std::uint32_t viewFrom=0;       // ViewSerial at the warp to the start: the view before it is of kilometres away
    bool viewSaid=false;
    // the longest tick (GameMs between FlySteps) since the last sample and over the two sample spans before: the camera
    // and the soldier's read position trail by a tick or two, so their offsets scale with it
    ULONGLONG tickNow=0,tickBefore[2]{};
    // straight: the start (world), its stage (0 the tank placed, 1 found, 2 at rest: the flight, 3 down), the tank's world place
    double fromX=0,fromZ=0,left[3]{};
    int stage=0;
    std::uint32_t shiftsFrom=0;   // the origin's number when it began
    std::map<const void*,RearObservation> rear;
    sw::journey::Roster<WeakRef> journeyRoots;
    WeakRef traveller;
    WeakRef tankIdentity;
    bool rearHit=false,hitTried=false,noHitSaid=false;
    bool returning=false,rearSeeded=false;
    struct RoundSync {
        WeakRef identity;
        unsigned epoch=0,attempts=0;
        ULONGLONG retry=0,applied=0;
        int age=-1,life=0;
        double x=0.,z=0.;
        bool verified=false;
    } sync;
    double backX=0.,backZ=0.,backLength=0.,backSpeed=0.;
    ULONGLONG supportedSince=0;
    unsigned supportTicks=0,landTicks=0;
};
Probe probe;
const char kTankRow[]="VEHICLE403_TANK_MISSION";
constexpr ULONGLONG kFillMs=20000;   // the focus's first ring must be live by then
// Settled memory before the flight: under kSettleMb committed over a kSettleWinMs window, and kLeastHoldMs since the hold
// began at least (the game's own loading after the first frame runs ~65 MB/s for a minute: 2026-12-14 fourth run; the
// seventh settled by the old 16 MB / 5 s in 10.7 s, the earlier ones in 36..43 s); the flight starts unsettled after
// kMostSettleMs, said so.
constexpr double kSettleMb=8.0;
constexpr ULONGLONG kSettleWinMs=15000,kLeastHoldMs=30000,kMostSettleMs=180000;
constexpr float kMostTankSlide=2.0f; // m the tank may be off where it was placed, sideways, at its first sample
constexpr int kJumps=4;                 // warps checked before the flight
constexpr ULONGLONG kJumpWatchMs=2000;
constexpr double kJumpDrop=0.1,kJumpStand=0.1;   // m: under where it was put at most; its feet off the surface at the end
constexpr int kDropsBefore=3;           // blocks dropped on before the flight (the newest published first)
constexpr float kDropHeight=3.0f;       // m over the surface it is let go
// At rest: its path over the last kDropStillMs within kDropStillM (its suspension rings ~1.1 s a cycle and is still by ~5 s:
// the 2026-12-14 fifth run's tank), waited for kDropMostMs at most, dropped again if not (kDropTries in all). Its origin over
// the ground at rest is the tank's ride height, not a gap: the reference drop on flat streamed ground measures it this run
// and it must lie in [kRideLo, kRideHi] (no seam between the body and the field: the same row on the stock ground rested
// at 0.144, SWSHIFT tank_h 2026-12-14 17:30; streamed, 0.139..0.164 over the runs so far); the others are dropped where the
// ground is a plane round the point (PlaneSpot) and must rest at that measured ride / cos(slope) within kDropTol plus the
// plane's own misfit.
constexpr double kDropStillM=0.005,kRideLo=0.12,kRideHi=0.17,kDropTol=0.03;
constexpr ULONGLONG kDropStillMs=500,kDropMostMs=20000,kDropFindMs=30000,kDropLiveMs=20000;
constexpr ULONGLONG kDropSampleMs=50,kDropTurnMs=10000;
constexpr int kDropTries=3;
constexpr double kRefX=200.0,kRefZ=-1280.0;   // world: inside sw::kLevelAreas[0] (the rear airfield, y 12)
// tow=1: the soldier put on the track point every frame by the stock warp (sidecar.cpp WarpHuman: 0x11B9870 on the
// controller), its walk controller velocity (+0x6B0, m/s) set along the track so the game's own state agrees. Writing
// the velocity alone does not tow: the 2026-12-14 fifth run's soldier, commanded up to 600 m/s, moved 212 m/s at most
// (p50 212.06, p90 212.17 over 1118 samples: the body's speed cap; vehicles' shared Havok preset is capped at 200 m/s
// the same way, jetprops.cpp), and fell 1.7 km behind. The carried push and the damage shove are zeroed. At the end it
// comes down at kTowSink m/s by the velocity (kTowLandMs at most). SWTOW state rows once a second: where the game left
// it since the last warp (`drift`, the game's own motion over that frame) and the velocity it read.
constexpr std::size_t kHumanVel=0x6B0,kHumanSupport=0x711,kHumanFlags=0x380,kWalkPush=0x1210,kDamageShove=0x11F0;
constexpr std::uint32_t kRiding=0x80;
constexpr double kTowSink=30.0;
constexpr ULONGLONG kTowLandMs=20000,kTowStateMs=1000;
const char* RunName(Run r) noexcept {
    switch(r) {
    case Run::kIdle: return "idle";
    case Run::kAway: return "away";
    case Run::kFill: return "fill";
    case Run::kHold: return "hold";
    case Run::kDrop: return "drop";
    case Run::kJump: return "jump";
    case Run::kFly: return "fly";
    case Run::kStraight: return "straight";
    case Run::kWin: return "win";
    case Run::kPlace: case Run::kFind: case Run::kSettle: return "tank";
    }
    return "?";
}

std::uint32_t RayBody(const float* a,const float* b,float* hit) noexcept {
    std::uint32_t body=0xFFFFFFFFu;
    if(MapFixedRayBody(a,b,hit,&body)<0.0f)return 0xFFFFFFFFu;
    return body;
}
// The fixed ground under world (wx, wz): its world y and whether a pool block holds it (else NaN / the map's own).
// Global terrain may stand several kilometres above or below the spawn.
// Cast independently of the predicted surface, including on a high pass.
float ProbeSky() noexcept {return globalGround ? 10000.f : 1200.f;}
float ProbeBed() noexcept {return globalGround ? -10000.f : -2000.f;}
float GroundY(double wx,double wz,bool* pool) noexcept {
    const float lx=static_cast<float>(wx-origin.x),lz=static_cast<float>(wz-origin.z);
    const float a[3]={lx,ProbeSky(),lz},b[3]={lx,ProbeBed(),lz};
    float hit[3];
    const std::uint32_t id=RayBody(a,b,hit);
    if(pool)*pool=false;
    if(id==0xFFFFFFFFu)return NAN;
    if(pool) {
        *pool=reservefloor::Owns(id);
        for(const Block& k:blocks)*pool=*pool || (k.resolved && k.bodyId==id);
    }
    return static_cast<float>(static_cast<double>(hit[1])+origin.y);
}
#include "streamworld_spare.inc"
#include "streamworld_pressure.inc"
// What stands over the streamed ground at (wx, wz), a ray from the sky having met a body that is no pool block: the body, its box (the
// expanded one, local) and whether it is a fixed one, the object nearest that box (its vtable names its class; `object_box` m off it,
// 0 inside: the body's own object stands in it) and how far it is from the hit, and what the ray meets under it, the bodies that are
// no pool block passed one after another: the ground itself is still to be there. `grown`: what the map's ground piece grew that owns
// the body, by the game's own table of them, and its root (world); none: no plant's.
constexpr std::size_t kWorldBodies=0x38,kWorldBodyCount=0x40,kBodyStride=0xB0,kBodyBox=0x60,kBodyFlagsAt=0x54;
constexpr int kMostOver=8;
void SayOver(double wx,double wz) noexcept {
    const float lx=static_cast<float>(wx-origin.x),lz=static_cast<float>(wz-origin.z);
    float a[3]={lx,ProbeSky(),lz},hit[3]{};
    const float b[3]={lx,ProbeBed(),lz};
    std::uint32_t first=0xFFFFFFFFu,id=0xFFFFFFFFu;
    float top=NAN;
    int over=0;
    bool pool=false;
    for(;over<=kMostOver;++over) {
        id=RayBody(a,b,hit);
        if(id==0xFFFFFFFFu)break;
        for(const Block& k:blocks)pool=pool || (k.resolved && k.bodyId==id);
        if(pool)break;
        if(!over){first=id;top=hit[1];}
        a[1]=hit[1]-0.05f;   // from inside it: a convex body, and a mesh's back, are not met again
    }
    float lo[3]={NAN,NAN,NAN},hi[3]={NAN,NAN,NAN};
    std::uint32_t flags=0;
    std::uintptr_t vt=0;
    float away=INFINITY,apart=INFINITY;
    __try {
        const auto* const g=At<const unsigned char*>(image,0x20B2958);
        const auto* const h=g && Readable(g,0x70) ? At<const unsigned char*>(g,0x68) : nullptr;
        const auto index=first&0xFFFFFFu;
        if(h && Readable(h,kWorldBodyCount+8) && index<At<std::uint32_t>(h,kWorldBodyCount)) {
            const auto* const body=At<const unsigned char*>(h,kWorldBodies)+static_cast<std::size_t>(index)*kBodyStride;
            if(Readable(body,kBodyStride) && At<std::uint32_t>(body,kBodyId)==first) {
                flags=At<std::uint32_t>(body,kBodyFlagsAt);
                swshift::AabbOf(reinterpret_cast<const float*>(body+kBodyBox),lo,hi);
            }
        }
        const auto* const sys=static_cast<const unsigned char*>(scene::ObjectManager());
        if(sys && Readable(sys+kUpdateList,0x18)) {
            const auto list=At<unsigned char* const*>(sys,kUpdateList);
            const auto count=At<std::uint64_t>(sys,kUpdateCount);
            if(list && count<=kMostObjects && Readable(list,static_cast<std::size_t>(count)*8))for(std::uint64_t i=0;i<count;++i) {
                const unsigned char* const o=list[i];
                if(!o || !Readable(o,kPosition+12))continue;
                const float* const p=reinterpret_cast<const float*>(o+kPosition);
                const float d=std::hypot(p[0]-lx,std::hypot(p[1]-top,p[2]-lz));
                const auto out=[&](int k){return (std::max)(0.0f,(std::max)(lo[k]-p[k],p[k]-hi[k]));};
                const float e=std::isfinite(lo[0]) ? std::hypot(out(0),std::hypot(out(1),out(2))) : INFINITY;   // no box read: none is its own
                if(e<apart || (e==apart && d<away)){apart=e;away=d;vt=At<std::uintptr_t>(o,0)-reinterpret_cast<std::uintptr_t>(image);}
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    float root[3]={NAN,NAN,NAN};
    const char* const grown=first==0xFFFFFFFFu ? nullptr : terrainprops::GrownOf(first,root);
    int slot=-1;   // a pool block after all, its body not (or no longer) held as resolved
    for(std::size_t k=0;k<std::size(blocks);++k)if(first!=0xFFFFFFFFu && blocks[k].bodyId==first)slot=static_cast<int>(k);
    Log("SWOVER x=%.2f z=%.2f slot=%d body=%u flags=0x%X fixed=%d top=%.4f box=(%.2f,%.2f,%.2f..%.2f,%.2f,%.2f) object=0x%llX object_off=%.2f object_box=%.2f bodies=%d under=%.4f under_pool=%d grown=%s root_x=%.2f root_y=%.4f root_z=%.2f",
        wx,wz,slot,first,flags,(flags&3u) && !(flags&1u) ? 0 : 1,static_cast<double>(top)+origin.y,lo[0],lo[1],lo[2],hi[0],hi[1],hi[2],static_cast<unsigned long long>(vt),away,apart,over,
        id==0xFFFFFFFFu ? NAN : static_cast<double>(hit[1])+origin.y,pool ? 1 : 0,grown ? grown : "none",
        root[0]+origin.x,root[1]+origin.y,root[2]+origin.z);
}
template<class F> void ForEachVehicle(F&& f) noexcept {
    const auto sys=static_cast<const unsigned char*>(scene::ObjectManager());
    if(!sys || !Readable(sys+kUpdateList,0x18))return;
    const auto list=At<unsigned char* const*>(sys,kUpdateList);
    const auto count=At<std::uint64_t>(sys,kUpdateCount);
    if(!count || count>kMostObjects || !list || !Readable(list,static_cast<std::size_t>(count)*8))return;
    for(std::uint64_t i=0;i<count;++i) {
        unsigned char* const o=list[i];
        if(!o || !Readable(o,kPosition+12,true) || (At<unsigned char>(o,scene::kObjFlags)&scene::kObjDeleted))continue;
        void* cast=nullptr;
        __try { cast=reinterpret_cast<CastFn>(image+kCast)(o,0,image+kSceneObjectType,image+kVehicleType,0); }
        __except(EXCEPTION_EXECUTE_HANDLER) { cast=nullptr; }
        if(cast==o)f(o);
    }
}
void DropsGone() noexcept;
heaptrace::Trace allocations;
void StopTrace() noexcept;
// The probe as if none had run. The one way to clear it, mid-flight too (the mission's or the scene's end): what a run left on in the
// process goes with it.
void NewProbe() noexcept { StopTrace();probe=Probe{}; }
void ProbeStop(const char* why) noexcept {
    reservefloor::Clear();
    roundPair={};
    probe.journeyRoots.Clear();
    probe.traveller.Reset();
    if(why)Log("SWRUN stop: %s",why);
    StopTrace();
    DropsGone();
    probe.run=Run::kIdle;
    shiftFrom=sw::kShiftFrom;
    activeSlots.clear();
    for(int s=0;s<GroundSlots();++s)activeSlots.push_back(s);
    coreDue=!placeBase.empty();
    playerRadius=kPlayerRadius;
}
void Status() noexcept {
    AcquireSRWLockShared(&jobLock);
    const std::size_t queuedJobs=jobs.size();
    ReleaseSRWLockShared(&jobLock);
    Log("STREAMWORLD status: phase %d, origin (%.2f, %.2f, %.2f), %zu edits, last frame %.3f ms, %zu jobs queued, %zu retired images, "
        "%u laid at once (%u before a physics step), %zu units' blocks, %zu holds, %u ticks over budget; shells past the window: %u taken, "
        "%u queued (%u refused, the queue full), %u dug, %zu due",
        static_cast<int>(phase),origin.x,origin.y,origin.z,edits->Count(),lastFrameMs,queuedJobs,retired.Size(),syncLays,stepLays,lastUnits,
        holds.size(),unmetTicks,farTaken,farQueued,farFull,farDug,farShells.Size());
    for(int s=0;s<poolCount;++s) {
        const Block& b=blocks[s];
        Log("STREAMWORLD slot %2d %s at (%d,%d) target (%d,%d) gen %u published %u moved %u",s,!b.resolved ? "unresolved" :
            b.live ? "live  " : "parked",b.at.x,b.at.z,planSlots[static_cast<std::size_t>(s)].key.x,
            planSlots[static_cast<std::size_t>(s)].key.z,b.gen,b.pubGen,b.assigned);
    }
    if(unsigned char* const human=PlayerHuman()) {
        const float* p=reinterpret_cast<const float*>(human+kPosition);
        const double wx=p[0]+origin.x,wz=p[2]+origin.z;
        bool pool=false;
        const float ray=GroundY(wx,wz,&pool);
        const double sample=edits->Sample(wx,wz),surf=sw::SurfaceY(*edits,origin.y,wx,wz);
        Log("STREAMWORLD under the player (%.2f, %.2f): ray %.4f (%s) sample %.4f surface %.4f: ray-sample %.4f ray-surface %.4f "
            "(half a step %.4f); the player's feet %.4f",wx,wz,static_cast<double>(ray),pool ? "a pool block" : "not a pool block",sample,surf,
            static_cast<double>(ray)-sample,static_cast<double>(ray)-surf,sw::kHalfStep,static_cast<double>(p[1])+origin.y);
    }
}
// A dig made here: the host's (offline too) numbered and sent to the room, its seq; a guest's asked of its host (0).
std::uint32_t DigAt(double x,double z,double radius,double depth,std::uint8_t shape=0) noexcept {
    if(sw::fringe::WhollyNative(landscape.get(),x,z,radius))return 0;
    return room.Dig(shape,x,z,radius,depth);
}
#include "streamworld_journey.inc"
void Begin(const sw::ProbeRequest& r) noexcept {
    // The tick hands a request over only once the ground has said (live, refused or off), never while it waits.
    if(phase==Phase::kRefused){Log("SWRUN refused: the streamed ground refused: %s",refusedWhy);return;}
    if(phase!=Phase::kLive){Log("SWRUN refused: the streamed ground is off on this map (phase %d)",static_cast<int>(phase));return;}
    if(r.kind==sw::ProbeRequest::kStatus){Status();return;}
    if(r.kind==sw::ProbeRequest::kDig) {
        const double before=sw::SurfaceY(*edits,origin.y,r.x,r.z);
        const std::uint32_t seq=DigAt(r.x,r.z,r.radius,r.depth);
        Log("SWDIG seq=%u x=%.2f z=%.2f radius=%.2f depth=%.2f live=%d surf_before=%.4f surf_after=%.4f",seq,r.x,r.z,r.radius,r.depth,
            LiveAt(r.x,r.z) ? 1 : 0,before,sw::SurfaceY(*edits,origin.y,r.x,r.z));
        return;
    }
    if(r.kind==sw::ProbeRequest::kFar){FarStart(r.dist,false);return;}
    if(r.kind==sw::ProbeRequest::kStop) {
        if(probe.run==Run::kIdle)Log("SWRUN idle");
        else ProbeStop("asked");
        return;
    }
    if(probe.run!=Run::kIdle){Log("SWRUN refused: a run is going");return;}
    if(InSession()){Log("SWRUN refused: a session is on (the probe runs alone)");return;}
    // The track inside the move area (Lay grew it to the window; a script may have set it since): else every vehicle on it
    // is put back on the area's edge, under the ground there.
    float areaLo[3],areaHi[3];
    if(!MoveAreaBox(areaLo,areaHi)){Log("SWRUN refused: the move area cannot be read");return;}
    if(areaLo[0]>origin.x-r.xh || areaHi[0]<origin.x+r.xh || areaLo[2]>origin.z-r.zh || areaHi[2]<origin.z+r.zh) {
        Log("SWRUN refused: the track (x +-%.0f z +-%.0f) is not inside the move area (x %.0f..%.0f z %.0f..%.0f)",r.xh,r.zh,areaLo[0],
            areaHi[0],areaLo[2],areaHi[2]);
        return;
    }
    if(r.kind==sw::ProbeRequest::kStraight) {
        if(r.journey && (!OnlineHostOnly() || !globalGround || !placeBase.empty() || landscape || battleBlocks ||
                         mapName!=L"AF_STREAM_RANGE")) {
            Log("SWRUN refused: journey needs a fresh Earth range without rear combatants");
            return;
        }
        if((r.pressure || r.projectiles) && (!Cfg().debug || !OnlineHostOnly() || !globalGround || !reservefloor::residents.empty())) {
            Log("SWRUN refused: this probe needs a clean offline geographic map");
            return;
        }
        unsigned char* const h=PlayerHuman();
        if(!h || PlayerVehicle(h) || (At<std::uint32_t>(h,kHumanFlags)&kRiding)){Log("SWRUN refused: straight wants the player on foot");return;}
        const float* const p=reinterpret_cast<const float*>(h+kPosition);
        if(!placeBase.empty() && !globalGround) {   // regional-only packs still require a fixed origin
            const double in=static_cast<double>(HavokHalf())-kWindowMargin-sw::kBlock;
            if(r.engage || std::abs(p[0]+r.dirX*r.dist)>in || std::abs(p[2]+r.dirZ*r.dist)>in) {
                Log("SWRUN refused: this crossing requires the complete global height pack");
                return;
            }
        } else if(!StreamWorldShiftReady() || !WideWorld()){Log("SWRUN refused: the origin does not move on this map");return;}
        NewProbe();probe.req=r;probe.run=Run::kStraight;probe.since=probe.lastMs=GameMs();
        probe.fromX=p[0]+origin.x;probe.fromZ=p[2]+origin.z;probe.shiftsFrom=originEpoch;
        if(r.terrainOnly) {
            // In a campaign there is no test range object service. Keep
            // the mission intact and inspect only the traversed terrain.
            probe.stage=2;
            Log("SWLINE terrain-only crossing, no test vehicle requested");
        }
        shiftFrom=r.shiftAt;
        Log("SWRUN straight start dist=%.0f speed=%.0f alt=%.0f shiftat=%.0f x=%.3f z=%.3f epoch=%u half=%.0f engage=%d hit=%d landing_v=2 reserve=%d pressure=%d projectiles=%d seam=%d angle=%u dir_x=%.9f dir_z=%.9f return=%d roundsync=%d journey=%d",
            r.dist,r.speed,r.alt,r.shiftAt,probe.fromX,probe.fromZ,originEpoch,static_cast<double>(HavokHalf()),r.engage ? 1 : 0,r.hit ? 1 : 0,r.reserve ? 1 : 0,r.pressure ? 1 : 0,r.projectiles ? 1 : 0,r.seam ? 1 : 0,r.angle,r.dirX,r.dirZ,r.returnTrip ? 1 : 0,r.roundSync ? 1 : 0,r.journey ? 1 : 0);
        if(r.journey) {
            probe.traveller=ObjRef::Of(h);
            if(!objref::ExistsHeld(probe.traveller) || !JourneyPresence(false)) {
                ProbeStop("journey: original player, empty roster or geographic origin not verified");
                return;
            }
        }
        if(r.projectiles){roundPair={};roundPair.stage=1;}
        if(r.reserve && !reservefloor::Begin())ProbeStop("reserve: native shape or body creation failed");
        return;
    }
    if(r.kind==sw::ProbeRequest::kAway) {
        if(!Cfg().debug)return;
        NewProbe();probe.run=Run::kAway;probe.since=GameMs();
        Log("SWBATTLE offline departure armed");
        return;
    }
    if(r.kind==sw::ProbeRequest::kWin) {
        if(!Cfg().debug)return;
        NewProbe();probe.run=Run::kWin;
        Log("SWWIN armed");
        return;
    }
    if(r.slots>GroundSlots()){Log("SWRUN refused: %d slots requested, %d of the installed %d are the ground's",r.slots,GroundSlots(),poolCount);return;}
    if(r.tow) {
        unsigned char* const h=PlayerHuman();
        if(!h || PlayerVehicle(h) || (At<std::uint32_t>(h,kHumanFlags)&kRiding)){Log("SWRUN refused: tow wants the player on foot");return;}
    }
    NewProbe();
    probe.req=r;
    probe.run=Run::kFill;
    allocations.Reserve();   // its rows are in the commit before the flight's first reading
    probe.lastMs=probe.since=GameMs();
    // The capped pool: the slots that hold the player's block first (it must not go), then the rest in order; the others parked.
    std::set<sw::BlockKey> keep;
    if(unsigned char* const human=PlayerHuman()) {
        const float* p=reinterpret_cast<const float*>(human+kPosition);
        keep.insert(sw::BlockOf(p[0]+origin.x,p[2]+origin.z));
    }
    activeSlots.clear();
    for(int s=0;s<GroundSlots();++s)if(blocks[s].live && keep.count(blocks[s].at))activeSlots.push_back(s);
    for(int s=0;s<GroundSlots() && static_cast<int>(activeSlots.size())<r.slots;++s)
        if(std::find(activeSlots.begin(),activeSlots.end(),s)==activeSlots.end())activeSlots.push_back(s);
    for(int s=0;s<GroundSlots();++s)
        if(std::find(activeSlots.begin(),activeSlots.end(),s)==activeSlots.end()) {
            Park(s);
            planSlots[static_cast<std::size_t>(s)]=sw::Slot{};
            ++blocks[s].gen;   // a build in flight for it is stale
        }
    playerRadius=r.tow ? r.r : 0.0;   // towed: the player's own focus and look-ahead are the run's
    // The digs: on the track, spread round it, each made when the focus is half a lap away (its block most likely not live).
    const double lap=4.0*(r.xh+r.zh);
    for(int i=0;i<r.digs;++i) {
        Dig d;
        d.s=lap*(0.3+0.5*static_cast<double>(i)/(std::max)(1,r.digs));
        double lx,lz;
        sw::TrackAt(r.xh,r.zh,d.s,&lx,&lz);
        d.x=lx+origin.x;d.z=lz+origin.z;
        probe.digs.push_back(d);
    }
    LogMemory("streamworld racetrack start");
    Log("SWRUN start dist=%.0f speed=%.0f alt=%.0f xh=%.0f zh=%.0f r=%.0f slots=%d digs=%d hold=%.0f lap=%.0f origin_y=%.4f half_step=%.5f",
        r.dist,r.speed,r.alt,r.xh,r.zh,r.r,r.slots,r.digs,r.hold,lap,origin.y,sw::kHalfStep);
    Log("SWRUN mode tow=%d",r.tow);
}
int SlotHolding(const sw::BlockKey& k) noexcept {
    for(int s=0;s<poolCount;++s)if(blocks[s].live && blocks[s].at==k)return s;
    return -1;
}
// The drop checks. QueueDrops: `n` live blocks of the run's slots, the newest published first, not already queued.
// The ground round (x, z) as a plane: a least-squares fit of SurfaceY on a 5 x 5 grid 4 m apart (the tank's footprint and
// more), its slope's cosine and the worst sample off it.
void FitPlane(double x,double z,double* cosine,double* resid) noexcept {
    double h[5][5],sum=0,sx=0,sz=0;
    for(int i=0;i<5;++i)for(int j=0;j<5;++j){h[i][j]=sw::SurfaceY(*edits,origin.y,x+(i-2)*4.0,z+(j-2)*4.0);sum+=h[i][j];}
    for(int i=0;i<5;++i)for(int j=0;j<5;++j){sx+=h[i][j]*(i-2)*4.0;sz+=h[i][j]*(j-2)*4.0;}
    const double norm=5.0*(4.0+1.0+0.0+1.0+4.0)*16.0;   // sum over the grid of ((i-2) 4)^2
    const double a=sx/norm,b=sz/norm,c=sum/25.0;
    double worst=0;
    for(int i=0;i<5;++i)for(int j=0;j<5;++j)worst=(std::max)(worst,std::fabs(h[i][j]-(c+a*(i-2)*4.0+b*(j-2)*4.0)));
    *cosine=1.0/std::sqrt(1.0+a*a+b*b);*resid=worst;
}
// The point of block k where the ground is most nearly a plane (a 64 m grid, 64 m in from its edges).
void PlaneSpot(const sw::BlockKey& k,DropCheck& d) noexcept {
    double best=1e9;
    for(double u=64.0;u<=sw::kBlock-64.0;u+=64.0)for(double w=64.0;w<=sw::kBlock-64.0;w+=64.0) {
        double c,r;
        const double x=sw::BlockOriginX(k)+u,z=sw::BlockOriginZ(k)+w;
        FitPlane(x,z,&c,&r);
        if(r<best){best=r;d.x=x;d.z=z;d.cosine=c;d.resid=r;}
    }
}
void QueueRefDrop() noexcept {
    DropCheck d;
    d.ref=true;d.key=sw::BlockOf(kRefX,kRefZ);d.x=kRefX;d.z=kRefZ;
    FitPlane(d.x,d.z,&d.cosine,&d.resid);
    probe.drops.push_back(std::move(d));
}
void QueueDrops(int n,int lap) noexcept {
    std::vector<int> order;
    for(int s:activeSlots)if(blocks[s].live)order.push_back(s);
    std::sort(order.begin(),order.end(),[](int a,int b){ return blocks[a].pubAt>blocks[b].pubAt; });
    const double now=NowMs();
    for(int s:order) {
        if(n<=0)break;
        const sw::BlockKey k=blocks[s].at;
        if(std::any_of(probe.drops.begin(),probe.drops.end(),[&](const DropCheck& d){ return d.key==k && !d.ref; }))continue;
        DropCheck d;
        d.key=k;d.lap=lap;d.slot=s;d.movedMs=now-blocks[s].pubAt;
        PlaneSpot(k,d);
        probe.drops.push_back(std::move(d));
        --n;
    }
}
void DropOver(DropCheck& d,const char* fail) noexcept {
    if(fail)Log("SWDROP fail key=(%d,%d) lap=%d: %s",d.key.x,d.key.z,d.lap,fail);
    bool alive=false;   // still on the update list (the scene may have gone with it)
    if(d.obj)ForEachVehicle([&](unsigned char* o){ alive=alive || o==d.obj; });
    if(alive)edf41c::DeleteObject(d.obj);
    probe.drops.pop_front();
}
void DropsGone() noexcept {
    while(!probe.drops.empty())DropOver(probe.drops.front(),nullptr);
}
// The front drop: its block pinned and wanted (radius 0) till it is over; placed, found, watched kDropRestMs, judged in one
// SWDROP row and the tank deleted.
void DropStep(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned) noexcept {
    if(probe.drops.empty())return;
    DropCheck& d=probe.drops.front();
    foci.push_back(sw::Focus{d.x,d.z,0.0,sw::kPlayer});
    pinned.insert(d.key);
    const ULONGLONG ms=GameMs();
    if(!d.since)d.since=ms;
    if(d.stage==0) {
        if(!KeyLive(d.key)) {
            if(ms-d.since>kDropLiveMs)DropOver(d,"its block is not live");
            return;
        }
        int row=-1;
        for(int i=0;i<debugspawn::kEntryCount;++i)if(std::strcmp(debugspawn::kEntries[i].id,kTankRow)==0){row=i;break;}
        if(row<0 || !RangePlaceOn()){DropOver(d,"no tank row or the range's placing is off (ini RangePlace=1)");return;}
        const float lx=static_cast<float>(d.x-origin.x),lz=static_cast<float>(d.z-origin.z);
        const float a[3]={lx,ProbeSky(),lz},b[3]={lx,ProbeBed(),lz};
        float hit[3];
        if(MapFixedRay(a,b,hit)<0.0f){DropOver(d,"no ground under its centre");return;}
        d.rayOff=static_cast<double>(hit[1])+origin.y-sw::SurfaceY(*edits,origin.y,d.x,d.z);
        hit[1]+=kDropHeight;
        std::memcpy(d.place,hit,12);
        d.before.clear();
        ForEachVehicle([&](unsigned char* o){ d.before.push_back(o); });
        wchar_t note[96]{};
        const int st=PlaceRow(row,hit,note,96);
        if(st!=kDebugSpawnDone && st!=kDebugSpawnLoading){DropOver(d,"the tank could not be placed (see DEBUGSPAWN)");return;}
        d.stage=1;d.since=ms;
        return;
    }
    if(d.stage==1) {
        unsigned char* best=nullptr;
        float bestD=15.0f*15.0f;
        ForEachVehicle([&](unsigned char* o) {
            for(const void* k:d.before)if(k==o)return;
            for(const DropCheck& e:probe.drops)if(e.obj==o)return;
            if(o==probe.tank)return;
            const float* p=reinterpret_cast<const float*>(o+kPosition);
            const float dx=p[0]-d.place[0],dz=p[2]-d.place[2],dd=dx*dx+dz*dz;
            if(dd<bestD){bestD=dd;best=o;}
        });
        if(!best){if(ms-d.since>kDropFindMs)DropOver(d,"the tank did not appear within 30 s");return;}
        d.obj=best;d.stage=2;d.since=ms;d.lastSample=0;
        return;
    }
    bool alive=false;
    ForEachVehicle([&](unsigned char* o){ alive=alive || o==d.obj; });
    if(!alive){d.obj=nullptr;DropOver(d,"the tank is gone");return;}
    const float* p=reinterpret_cast<const float*>(d.obj+kPosition);
    if(ms-d.lastSample>=kDropSampleMs) {
        d.lastSample=ms;
        double at[3];
        float yaw=0.0f;
        if(StreamWorldCarPose(d.obj,at,&yaw))d.poses.push_back({at[0]+origin.x,at[2]+origin.z,static_cast<double>(yaw)});
        while(d.poses.size()>kDropTurnMs/kDropSampleMs)d.poses.pop_front();
        d.path.push_back(DropCheck::At{ms,{p[0],p[1],p[2]}});
        while(!d.path.empty() && ms-d.path.front().ms>kDropStillMs)d.path.pop_front();
    }
    // still: its path over the last kDropStillMs (a full window) within kDropStillM every way
    double moved=0;
    for(const DropCheck::At& q:d.path)
        moved=(std::max)(moved,static_cast<double>(std::sqrt((q.p[0]-p[0])*(q.p[0]-p[0])+(q.p[1]-p[1])*(q.p[1]-p[1])+(q.p[2]-p[2])*(q.p[2]-p[2]))));
    const bool full=!d.path.empty() && ms-d.path.front().ms>=kDropStillMs-60;
    const bool still=full && moved<kDropStillM;
    if(!still && ms-d.since<kDropMostMs)return;
    const swturn::Turn turn=swturn::Fit(d.poses.begin(),d.poses.end());
    const bool turning=!still && swturn::OnTheSpot(turn,d.cosine);
    if(!still && !turning) {   // going somewhere: not a reading of the ride height; the tank deleted, dropped again
        const swturn::Pose none{NAN,NAN,NAN};
        const swturn::Pose& from=d.poses.empty() ? none : d.poses.front();
        const swturn::Pose& to=d.poses.empty() ? none : d.poses.back();
        Log("SWDROP retry key=(%d,%d) lap=%d ref=%d try=%d: not still after %llu ms (moved %.4f m over %llu ms) cos=%.5f poses=%zu from=(%.4f,%.4f) "
            "to=(%.4f,%.4f) turned=%.4f pivot_right=%.4f pivot_ahead=%.4f pivot_off=%.4f most_off=%.4f",d.key.x,d.key.z,
            d.lap,d.ref ? 1 : 0,d.tries+1,static_cast<unsigned long long>(ms-d.since),moved,static_cast<unsigned long long>(kDropStillMs),
            d.cosine,d.poses.size(),from.x,from.z,to.x,to.z,turn.turned,turn.right,turn.ahead,turn.off,swturn::MostOff(d.cosine));
        if(d.tries+1>=kDropTries){DropOver(d,"never at rest");return;}
        edf41c::DeleteObject(d.obj);   // on the update list: checked above this tick
        d.obj=nullptr;d.stage=0;d.since=ms;d.lastSample=0;d.path.clear();d.poses.clear();d.before.clear();++d.tries;
        return;
    }
    const double wx=p[0]+origin.x,wz=p[2]+origin.z,y=p[1]+origin.y,surf=sw::SurfaceY(*edits,origin.y,wx,wz);
    bool pool=false;
    GroundY(wx,wz,&pool);
    const double gap=y-surf;
    // the collision's ground right under it at rest: gap less rayGap is a seam between the body and the field
    double rayGap=NAN;
    {
        const float a[3]={p[0],p[1]+50.0f,p[2]},b[3]={p[0],p[1]-50.0f,p[2]};
        float hit[3];
        if(MapFixedRay(a,b,hit)>=0.0f)rayGap=static_cast<double>(p[1]-hit[1]);
    }
    double expect=NAN;
    bool ok=pool && sw::BlockOf(wx,wz)==d.key;
    if(d.ref) {   // this run's ride height: the others' expectation, itself only bounded
        probe.ride=gap;
        ok=ok && gap>=kRideLo-d.resid && gap<=kRideHi+d.resid;
    } else {
        expect=probe.ride/d.cosine;
        ok=ok && std::isfinite(expect) && std::fabs(gap-expect)<kDropTol+d.resid;
    }
    Log("SWDROP key=(%d,%d) lap=%d ref=%d slot=%d moved_ms=%.0f placed_y=%.4f x=%.2f z=%.2f y=%.4f surf=%.4f gap=%.4f expect=%.4f "
        "cos=%.5f resid=%.4f ray_off=%.4f ray_gap=%.4f still=%d settle_ms=%llu moved=%.4f pool=%d tries=%d ride_lo=%.3f ride_hi=%.3f "
        "turning=%d turned=%.4f pivot_right=%.4f pivot_ahead=%.4f pivot_off=%.4f most_off=%.4f ok=%d",d.key.x,d.key.z,d.lap,d.ref ? 1 : 0,d.slot,d.movedMs,
        static_cast<double>(d.place[1])+origin.y,wx,wz,y,surf,gap,expect,d.cosine,d.resid,d.rayOff,rayGap,still ? 1 : 0,
        static_cast<unsigned long long>(ms-d.since),moved,pool ? 1 : 0,d.tries+1,kRideLo,kRideHi,
        turning ? 1 : 0,turn.turned,turn.right,turn.ahead,turn.off,swturn::MostOff(d.cosine),ok ? 1 : 0);
    DropOver(d,nullptr);
}
// Before the flight: the focus still at the track's start until every block it wants is live (LiveTick moves the run on to
// kHold then: the flight never starts over ground not laid yet), then `hold` s at least with nothing moving and until the
// memory has settled (under kSettleMb over kSettleWinMs): the laps' memory is then the streaming's, not the game's loading.
// kJumps warps; each picks its block when it runs (the soldier's ring fills round every arrival).
void QueueJumps() noexcept {
    probe.jumps.assign(static_cast<std::size_t>(kJumps),JumpCheck{});
    if(unsigned char* const h=PlayerHuman())std::memcpy(probe.home,h+kPosition,12);
}
// The window's block that is not live and not wanted by the plan, the farthest from (px, pz); false: none.
bool FarUnlaid(double px,double pz,sw::BlockKey* out) noexcept {
    double lo[2],hi[2];
    if(!sw::WindowRect(ProbeWindow(),lo,hi))return false;
    const sw::BlockKey a=sw::BlockOf(lo[0]+origin.x+1.0,lo[1]+origin.z+1.0),b=sw::BlockOf(hi[0]+origin.x-1.0,hi[1]+origin.z-1.0);
    double best=-1.0;
    for(int x=a.x;x<=b.x;++x)for(int z=a.z;z<=b.z;++z) {
        const sw::BlockKey k{x,z};
        if(KeyLive(k))continue;
        bool planned=false;
        for(int sl:activeSlots)planned=planned || (planSlots[static_cast<std::size_t>(sl)].used && planSlots[static_cast<std::size_t>(sl)].key==k);
        if(planned)continue;
        const double d=std::hypot(sw::BlockCentreX(k)-px,sw::BlockCentreZ(k)-pz);
        if(d>best){best=d;*out=k;}
    }
    return best>=0.0;
}
// The front warp check; the soldier warped home after the last (not towed: TowStep warps it to the track's start).
void JumpStep(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned) noexcept {
    unsigned char* const h=PlayerHuman();
    if(!h || PlayerVehicle(h) || (At<std::uint32_t>(h,kHumanFlags)&kRiding)){ProbeStop("jump: the player is gone or aboard something");return;}
    const float* p=reinterpret_cast<const float*>(h+kPosition);
    float* const vel=reinterpret_cast<float*>(h+kHumanVel);
    const ULONGLONG ms=GameMs();
    if(probe.jumps.empty())return;
    JumpCheck& j=probe.jumps.front();
    if(j.stage==0) {
        if(!FarUnlaid(p[0]+origin.x,p[2]+origin.z,&j.key)){ProbeStop("jump: every block of the window is live or wanted");return;}
        j.x=sw::BlockCentreX(j.key);j.z=sw::BlockCentreZ(j.key);
        j.from=std::hypot(p[0]+origin.x-j.x,p[2]+origin.z-j.z);
        j.liveBefore=KeyLive(j.key) ? 1 : 0;j.laysBefore=syncLays;
        j.put[0]=static_cast<float>(j.x-origin.x);j.put[2]=static_cast<float>(j.z-origin.z);
        j.put[1]=static_cast<float>(sw::SurfaceY(*edits,origin.y,j.x,j.z)-origin.y+0.05);
        Arrive(foci,pinned,j.x,j.z);
        if(!WarpHuman(h,j.put)){ProbeStop("jump: the stock warp is not as read (SIDECAR)");return;}
        vel[0]=vel[1]=vel[2]=0.0f;
        j.lowest=j.put[1];j.since=ms;j.stage=1;
        return;
    }
    if(j.liveNext<0)j.liveNext=KeyLive(j.key) ? 1 : 0;   // the tick after the warp: a physics step since
    j.lowest=(std::min)(j.lowest,p[1]);
    if(ms-j.since<kJumpWatchMs)return;
    const double wx=p[0]+origin.x,wz=p[2]+origin.z,y=p[1]+origin.y,surf=sw::SurfaceY(*edits,origin.y,wx,wz);
    bool pool=false;
    GroundY(wx,wz,&pool);
    const double drop=static_cast<double>(j.put[1]-j.lowest);
    const bool ground=h[kHumanSupport]!=0;
    const bool ok=j.liveNext==1 && drop<kJumpDrop && ground && pool && std::fabs(y-surf)<kJumpStand;
    Log("SWJUMP key=(%d,%d) from=%.0f live_before=%d live_next=%d laid_now=%u x=%.2f z=%.2f y=%.4f surf=%.4f drop=%.4f ground=%d pool=%d ok=%d",
        j.key.x,j.key.z,j.from,j.liveBefore,j.liveNext,syncLays-j.laysBefore,wx,wz,y,surf,drop,ground ? 1 : 0,pool ? 1 : 0,ok ? 1 : 0);
    probe.jumps.pop_front();
    if(probe.jumps.empty() && !probe.req.tow) {
        Arrive(foci,pinned,static_cast<double>(probe.home[0])+origin.x,static_cast<double>(probe.home[2])+origin.z);
        WarpHuman(h,probe.home);
        vel[0]=vel[1]=vel[2]=0.0f;
    }
}
void HoldStep(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned) noexcept {
    const ULONGLONG ms=GameMs();
    if(!probe.req.tow) {   // towed: the soldier stands where it is, its own focus (LiveTick) the ring
        double lx,lz,ax,az;
        sw::TrackAt(probe.req.xh,probe.req.zh,0.0,&lx,&lz);
        sw::TrackAt(probe.req.xh,probe.req.zh,probe.req.speed*kLookAheadS,&ax,&az);
        probe.fx=lx+origin.x;probe.fz=lz+origin.z;
        foci.push_back(sw::Focus{probe.fx,probe.fz,probe.req.r,sw::kPlayer});
        foci.push_back(sw::Focus{ax+origin.x,az+origin.z,(std::min)(probe.req.r,512.0),sw::kLive});
        pinned.insert(sw::BlockOf(probe.fx,probe.fz));
    }
    if(probe.run==Run::kFill) {
        if(ms-probe.since>kFillMs)ProbeStop("the focus's first ring was not live within 20 s");
        return;
    }
    if(probe.run==Run::kDrop) {
        DropStep(foci,pinned);
        if(!probe.drops.empty())return;
        QueueJumps();
        probe.run=Run::kJump;
        return;
    }
    if(probe.run==Run::kJump) {
        JumpStep(foci,pinned);
        if(probe.run!=Run::kJump || !probe.jumps.empty())return;
        // a shot past the window (SWFAR) before the flight
        if(!FarStart(5000.0,true)){ProbeStop("the far shot could not start (see SWFAR)");return;}
        probe.run=Run::kFar;
        return;
    }
    if(probe.run==Run::kFar) {
        if(farProbe.stage!=0)return;
        if(farProbe.result<0){ProbeStop("the far shot failed (see SWFAR)");return;}
        // the flight: its memory counted from here (the drops' tank loaded by now)
        probe.run=Run::kFly;
        probe.lastMs=probe.since=probe.lapMs=ms;probe.lastSample=0;
        probe.memLap=CommittedMb();probe.pubs=probe.lapPubs=0;probe.lap=0;
        probe.towStage=0;probe.towAt=ms;probe.towStateAt=0;
        if(!probe.req.tow)QueueDrops(1,1);   // towed: once it is at the start (TowStep)
        return;
    }
    const double m=CommittedMb();
    if(!probe.winMs || std::fabs(m-probe.memWin)>=kSettleMb){probe.memWin=m;probe.winMs=ms;}
    const bool steady=ms-probe.winMs>=kSettleWinMs,late=ms-probe.since>=kMostSettleMs;
    const double least=(std::max)(probe.req.hold*1000.0,static_cast<double>(kLeastHoldMs));
    if(static_cast<double>(ms-probe.since)<least || (!steady && !late))return;
    probe.memHeld=m;
    Log("SWMEM phase=hold secs=%.2f commit=%.1f grew=%.1f pubs=%u settled=%d window_mb=%.1f window_secs=%.1f",
        static_cast<double>(ms-probe.since)*0.001,probe.memHeld,probe.memHeld-probe.memFilled,probe.pubs,steady ? 1 : 0,m-probe.memWin,
        static_cast<double>(ms-probe.winMs)*0.001);
    probe.run=Run::kDrop;
    QueueRefDrop();   // first: the ride height the others are judged by
    QueueDrops(kDropsBefore,0);
}
// The heap's blocks by size, and which kinds have grown since the lap kCensusFrom (the laps before still fill caches): a kind is a size
// and, for one that begins with a vtable, that vtable (EDF+ / plugin+ its offset).
constexpr int kCensusFrom=4;
// The kind that grows the most, from the lap it is first told on: whose it is (heap_trace.h). SWMEM leak: a stack's blocks at least one
// whole lap old and still there.
void StopTrace() noexcept { allocations.Stop(); }
void LapTrace(HANDLE heap,const heapcensus::Kind& most) noexcept {
    if(!allocations.On()) {
        if(most.tag || most.n<100 || most.bytes>heapcensus::kExact || allocations.Bytes())return;
        allocations.Lap(probe.lap);
        const bool on=allocations.Start(most.bytes);
        Log("SWMEM trace n=%d bytes=%u on=%d imports=%d",probe.lap,most.bytes,on ? 1 : 0,allocations.Slots());
        return;
    }
    heaptrace::Said kept[8];
    std::uint32_t unnoted=0;
    const int n=allocations.Kept(heap,probe.lap-1,kept,8,unnoted);
    allocations.Lap(probe.lap);
    Log("SWMEM traced n=%d bytes=%zu stacks=%d unnoted=%u lost=%u",probe.lap,allocations.Bytes(),n,unnoted,allocations.Lost());
    for(int i=0;i<n;++i) {
        char first[200],by[640];
        const void* begins[4];
        for(int k=0;k<4;++k)begins[k]=reinterpret_cast<const void*>(kept[i].first[k]);
        heaptrace::NamesOf(begins,4,first,sizeof first);
        heaptrace::NamesOf(kept[i].by,static_cast<int>(kept[i].n),by,sizeof by);
        Log("SWMEM leak n=%d bytes=%zu blocks=%u first=%s by=%s",probe.lap,allocations.Bytes(),kept[i].blocks,first,by);
    }
}
void LapCensus(HANDLE heap) noexcept {
    static heapcensus::Census now,since;
    static int sinceLap=0;
    static const auto of=[](const unsigned char* at) noexcept {
        const auto* const dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(at);
        return heapcensus::Module{at,reinterpret_cast<const IMAGE_NT_HEADERS*>(at+dos->e_lfanew)->OptionalHeader.SizeOfImage};
    };
    HMODULE own=nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(&LapCensus),&own);
    const heapcensus::Module modules[2]={of(image),own ? of(reinterpret_cast<const unsigned char*>(own)) : heapcensus::Module{}};
    if(!now.Take(heap,modules)){Log("SWMEM sizes n=%d not walked to its end",probe.lap);return;}
    char busy[320]{},free[320]{};
    int b=0,f=0;
    for(int i=0;i<heapcensus::kBands;++i) {
        const heapcensus::Band& at=now.At(i);
        const auto put=[&](char (&to)[320],int& n,std::uint64_t count,std::uint64_t bytes) {
            const int k=std::snprintf(to+n,sizeof to-static_cast<std::size_t>(n),"%s%s:%llu/%.2f",i ? "," : "",heapcensus::kBandName[i],
                                      static_cast<unsigned long long>(count),static_cast<double>(bytes)/1048576.0);
            if(k>0 && n+k<static_cast<int>(sizeof to))n+=k;
        };
        put(busy,b,at.busyN,at.busyBytes);
        put(free,f,at.freeN,at.freeBytes);
    }
    Log("SWMEM sizes n=%d busy=%s free=%s lost=%u",probe.lap,busy,free,now.Lost());
    if(probe.lap<kCensusFrom)return;
    if(probe.lap==kCensusFrom || !since.Whole() || sinceLap>=probe.lap){now.Swap(since);sinceLap=probe.lap;return;}
    heapcensus::Kind top[12];
    const int n=now.Grown(since,top,12);
    for(int i=0;i<n;++i) {
        const std::uint32_t rva=top[i].tag&0x7FFFFFFFu;
        Log("SWMEM grown n=%d since=%d bytes=%u begins=%s%X blocks=%u kb=%.1f",probe.lap,sinceLap,top[i].bytes,
            top[i].tag&0x80000000u ? "plugin+" : top[i].tag ? "EDF+" : "",rva,top[i].n,static_cast<double>(top[i].bytes)*top[i].n/1024.0);
    }
    if(n)LapTrace(heap,top[0]);
}
// One SWMEM row: the memory committed since the last (a lap, or what was flown of the last one).
void LapMemory(const char* what,ULONGLONG ms) noexcept {
    const double m=CommittedMb();
    // On a run with the props' probe, once a lap: what is allocated in the game's malloc heap apart from what the heap keeps committed. A
    // block freed is not given back to the system: a growth of the second alone is room to spare, of the first something kept. The walk
    // (and LapCensus's, of every block) holds the heap's lock for some hundred ms, so never in play nor on a run whose frames alone are asked about.
    char heap[96]="";
    if(StreamWorldPropsProbed()) {
        HEAP_SUMMARY hs{};
        hs.cb=sizeof hs;
        LARGE_INTEGER f,a,b;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        const bool told=HeapSummary(GetProcessHeap(),0,&hs)!=FALSE;
        LapCensus(GetProcessHeap());
        QueryPerformanceCounter(&b);
        frameWalkMs=static_cast<double>(b.QuadPart-a.QuadPart)*1000.0/static_cast<double>(f.QuadPart);
        StreamWorldPropsWalked(frameWalkMs);
        if(told) {
            std::snprintf(heap,sizeof heap," heap=%.1f heap_commit=%.1f walk_ms=%.0f",static_cast<double>(hs.cbAllocated)/1048576.0,
                          static_cast<double>(hs.cbCommitted)/1048576.0,static_cast<double>(b.QuadPart-a.QuadPart)*1000.0/static_cast<double>(f.QuadPart));
        }
    }
    Log("SWMEM phase=%s n=%d secs=%.2f s=%.0f commit=%.1f grew=%.1f pubs=%u%s",what,probe.lap,static_cast<double>(ms-probe.lapMs)*0.001,
        probe.s,m,m-probe.memLap,probe.pubs-probe.lapPubs,heap);
    if(heap[0])StreamWorldPropsHolds(probe.lap);
    probe.memLap=m;probe.lapMs=ms;probe.lapPubs=probe.pubs;
}
// Runs 10 and 14 of 2026-12-23 each had one sample without a camera, both at x=1700 z=714..716: the ray was then taken by the inverse of
// the view-projection, in floats (screen_view.h Ray has it now). The matrix such a sample has is said, with the step that way ends at.
int InverseRayFails(const float* vp) noexcept {
    float inv[16];
    if(!mapcmd::Invert4(vp,inv))return 1;
    float at[3],ahead[3],look=0.0f,w=vp[15];
    const float aheadW=0.5f*inv[11]+inv[15];
    if(!(std::fabs(inv[11])>=1e-9f) || !(std::fabs(aheadW)>=1e-9f))return 2;
    for(int k=0;k<3;++k){at[k]=inv[8+k]/inv[11];ahead[k]=(0.5f*inv[8+k]+inv[12+k])/aheadW-at[k];look+=ahead[k]*ahead[k];}
    look=std::sqrt(look);
    if(!(look>1e-6f) || !std::isfinite(look))return 3;
    for(int k=0;k<3;++k)w+=(at[k]+ahead[k]/look*100.0f)*vp[4*k+3];
    return w>0.0f && std::isfinite(at[0]+at[1]+at[2]) ? 0 : 4;
}
void SayView() noexcept {
    float vp[16],eye[3],dir[3];
    const bool drawn=LastViewProj(vp);
    const int step=drawn ? InverseRayFails(vp) : -1;
    const bool ray=drawn && CameraRay(eye,dir);
    if(ray && !step)return;
    char m[300]="";
    for(int i=0,n=0;drawn && i<16;++i)n+=std::snprintf(m+n,sizeof m-static_cast<std::size_t>(n),"%s%.9g",i ? "," : "",static_cast<double>(vp[i]));
    Log("SWTOW view ray=%d drawn=%d inverse_step=%d view=%u vp=%s",ray ? 1 : 0,drawn ? 1 : 0,step,ViewSerial(),m);
}
// tow=1: the soldier warped onto the track point `s` (stage 1; the start at stage 0, once), or let down (2). False: the run
// is over (stopped) or still coming down (no sample, no lap).
bool TowStep(ULONGLONG ms,std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned) noexcept {
    unsigned char* const h=PlayerHuman();
    if(!h || PlayerVehicle(h) || (At<std::uint32_t>(h,kHumanFlags)&kRiding)){ProbeStop("tow: the player is gone or aboard something");return false;}
    float* const vel=reinterpret_cast<float*>(h+kHumanVel);
    const float* p=reinterpret_cast<const float*>(h+kPosition);
    const bool ground=h[kHumanSupport]!=0;
    float* const push=reinterpret_cast<float*>(h+kWalkPush);
    float* const shove=reinterpret_cast<float*>(h+kDamageShove);
    push[0]=push[2]=shove[0]=shove[2]=0.0f;
    if(probe.towStage==2) {
        vel[0]=vel[2]=0.0f;vel[1]=static_cast<float>(-kTowSink);
        if((ground && ms-probe.towAt>500) || ms-probe.towAt>kTowLandMs) {
            Log("SWTOW down %s after %.1f s",ground ? "on the ground" : "(not yet on the ground)",static_cast<double>(ms-probe.towAt)*0.001);
            playerRadius=0.0;   // the tank's part as before: its own focus
            probe.run=Run::kPlace;probe.since=ms;
        }
        return false;
    }
    double tx,tz,nx,nz;
    sw::TrackAt(probe.req.xh,probe.req.zh,probe.s,&tx,&tz);
    sw::TrackAt(probe.req.xh,probe.req.zh,probe.s+1.0,&nx,&nz);
    const double ty=sw::SurfaceY(*edits,origin.y,tx+origin.x,tz+origin.z)+probe.req.alt;
    if(probe.towStage && ms-probe.towStateAt>=kTowStateMs) {
        probe.towStateAt=ms;
        const double drift=std::sqrt(static_cast<double>((p[0]-probe.towPut[0])*(p[0]-probe.towPut[0])+(p[1]-probe.towPut[1])*(p[1]-probe.towPut[1])+
                                                         (p[2]-probe.towPut[2])*(p[2]-probe.towPut[2])));
        const double lag=std::sqrt((p[0]-tx)*(p[0]-tx)+(p[2]-tz)*(p[2]-tz));
        Log("SWTOW state t=%.2f s=%.1f x=%.2f y=%.2f z=%.2f vel=(%.2f,%.2f,%.2f) speed=%.2f drift=%.3f lag=%.2f ground=%d",
            static_cast<double>(ms-probe.since)*0.001,probe.s,p[0]+origin.x,p[1]+origin.y,p[2]+origin.z,vel[0],vel[1],vel[2],
            std::sqrt(static_cast<double>(vel[0]*vel[0]+vel[1]*vel[1]+vel[2]*vel[2])),drift,lag,ground ? 1 : 0);
    }
    const float at[3]={static_cast<float>(tx),static_cast<float>(ty-origin.y),static_cast<float>(tz)};
    Arrive(foci,pinned,tx+origin.x,tz+origin.z);
    if(!WarpHuman(h,at)){ProbeStop("tow: the stock warp is not as read (SIDECAR)");return false;}
    std::memcpy(probe.towPut,at,12);
    probe.towWarpS[1]=probe.towStage ? probe.towWarpS[0] : probe.s;probe.towWarpS[0]=probe.s;
    const double speed=probe.towStage ? probe.req.speed : 0.0;
    vel[0]=static_cast<float>((nx-tx)*speed);vel[1]=0.0f;vel[2]=static_cast<float>((nz-tz)*speed);
    probe.fx=tx+origin.x;probe.fz=tz+origin.z;
    if(probe.towStage==0) {
        Log("SWTOW at the start after %.1f s",static_cast<double>(ms-probe.towAt)*0.001);
        probe.towStage=1;
        probe.viewFrom=ViewSerial();
        probe.lastMs=probe.since=probe.lapMs=ms;probe.lastSample=0;probe.towStateAt=0;
        probe.memLap=CommittedMb();probe.pubs=probe.lapPubs=0;
        QueueDrops(1,1);
        return false;
    }
    return true;
}
void FlyStep(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned) noexcept {
    const ULONGLONG ms=GameMs();
    if(probe.req.tow && !TowStep(ms,foci,pinned)) {
        if(probe.run==Run::kFly)DropStep(foci,pinned);
        return;
    }
    const double dt=(std::min)(0.1,static_cast<double>(ms-probe.lastMs)*0.001);
    probe.tickNow=(std::max)(probe.tickNow,ms-probe.lastMs);
    probe.lastMs=ms;
    probe.s+=probe.req.speed*dt;
    const double lap=4.0*(probe.req.xh+probe.req.zh);
    if(static_cast<int>(probe.s/lap)>probe.lap && probe.s<probe.req.dist) {
        ++probe.lap;
        LapMemory("lap",ms);
        QueueDrops(1,probe.lap+1);   // one block a lap: the newest published
    }
    DropStep(foci,pinned);
    double lx,lz;
    sw::TrackAt(probe.req.xh,probe.req.zh,probe.s,&lx,&lz);
    probe.fx=lx+origin.x;probe.fz=lz+origin.z;
    if(!probe.req.tow) {   // the virtual focus and its look-ahead; towed, LiveTick's own of the player
        double ax,az;
        sw::TrackAt(probe.req.xh,probe.req.zh,probe.s+probe.req.speed*kLookAheadS,&ax,&az);
        foci.push_back(sw::Focus{probe.fx,probe.fz,probe.req.r,sw::kPlayer});
        foci.push_back(sw::Focus{ax+origin.x,az+origin.z,(std::min)(probe.req.r,512.0),sw::kLive});
        pinned.insert(sw::BlockOf(probe.fx,probe.fz));
    } else {
        unsigned char* const h=PlayerHuman();
        const float* p=reinterpret_cast<const float*>(h+kPosition);
        probe.fx=p[0]+origin.x;probe.fz=p[2]+origin.z;
    }
    // The digs, half a lap ahead of the focus.
    for(Dig& d:probe.digs) {
        if(!d.seq && std::fmod(probe.s,lap)>=std::fmod(d.s+0.5*lap,lap)-1.0 && std::fmod(probe.s,lap)<std::fmod(d.s+0.5*lap,lap)+50.0) {
            const sw::BlockKey dk=sw::BlockOf(d.x,d.z);
            const bool liveNow=LiveAt(d.x,d.z),heldNow=lastHeld.count(dk)!=0;
            if((liveNow || heldNow) && d.moves<kDigMoves) {
                double mx,mz;
                d.s+=kDigMoveM;++d.moves;
                sw::TrackAt(probe.req.xh,probe.req.zh,d.s,&mx,&mz);
                Log("SWDIG moved %d: block (%d,%d) %s; on to x=%.2f z=%.2f",d.moves,dk.x,dk.z,heldNow ? "held (a unit, the player or a hold)" :
                    "live",mx+origin.x,mz+origin.z);
                d.x=mx+origin.x;d.z=mz+origin.z;
                continue;
            }
            bool pool=false;
            d.before=LiveAt(d.x,d.z) ? GroundY(d.x,d.z,&pool) : NAN;
            const double surfBefore=sw::SurfaceY(*edits,origin.y,d.x,d.z);
            d.seq=DigAt(d.x,d.z,probe.req.radius,probe.req.depth);
            const sw::BlockKey k=sw::BlockOf(d.x,d.z);
            d.pubSlot=SlotHolding(k);
            d.pubGen=d.pubSlot>=0 ? blocks[d.pubSlot].gen : 0;
            d.lastS=probe.s;
            Log("SWDIG seq=%u x=%.2f z=%.2f radius=%.2f depth=%.2f live=%d ray_before=%.4f surf_before=%.4f surf_after=%.4f",d.seq,d.x,d.z,
                probe.req.radius,probe.req.depth,d.pubSlot>=0 ? 1 : 0,static_cast<double>(d.before),surfBefore,sw::SurfaceY(*edits,origin.y,d.x,d.z));
            if(d.pubSlot<0)d.said=true;
        }
        // The dug block published (it was live when dug): the ray after.
        if(d.seq && !d.said && d.pubSlot>=0 && blocks[d.pubSlot].pubGen>=d.pubGen) {
            bool pool=false;
            Log("SWDIGPUB seq=%u ray_after=%.4f surf=%.4f pool=%d",d.seq,static_cast<double>(GroundY(d.x,d.z,&pool)),
                sw::SurfaceY(*edits,origin.y,d.x,d.z),pool ? 1 : 0);
            d.said=true;
        }
        // Its block recycled since (no block holds it): the next pass finds it laid again from the table.
        if(d.seq && !LiveAt(d.x,d.z))d.gone=true;
        // Passing over it again, half a lap or more since the last time.
        if(d.seq && probe.s-d.lastS>0.5*lap && std::hypot(probe.fx-d.x,probe.fz-d.z)<probe.req.speed*0.2+5.0) {
            d.lastS=probe.s;
            ++d.visits;
            bool pool=false;
            const float ray=GroundY(d.x,d.z,&pool);
            Log("SWREVISIT seq=%u visit=%d x=%.2f z=%.2f ray=%.4f surf=%.4f height=%.4f pool=%d recycled=%d",d.seq,d.visits,d.x,d.z,
                static_cast<double>(ray),sw::SurfaceY(*edits,origin.y,d.x,d.z),edits->Base(d.x,d.z),pool ? 1 : 0,d.gone ? 1 : 0);
            d.gone=false;
        }
    }
    // A sample every 100 ms.
    if(ms-probe.lastSample>=100) {
        probe.lastSample=ms;
        bool pool=false;
        const float ray=GroundY(probe.fx,probe.fz,&pool);
        const double surf=sw::SurfaceY(*edits,origin.y,probe.fx,probe.fz);
        int live=0;
        for(const Block& b:blocks)live+=b.live;
        double py=NAN,psurf=NAN,lag=NAN,cam=NAN,lead=NAN;
        const ULONGLONG tick=(std::max)(probe.tickNow,(std::max)(probe.tickBefore[0],probe.tickBefore[1]));
        probe.tickBefore[1]=probe.tickBefore[0];probe.tickBefore[0]=probe.tickNow;probe.tickNow=0;
        if(unsigned char* const human=PlayerHuman()) {
            const float* p=reinterpret_cast<const float*>(human+kPosition);
            py=p[1]+origin.y;psurf=sw::SurfaceY(*edits,origin.y,p[0]+origin.x,p[2]+origin.z);
            // towed: how far behind the track point the soldier is, and the camera's eye from it (it follows a real object)
            float eye[3],dir[3];
            // (after the warp to the start the last view is the one drawn before it: none to compare until the second new one,
            // the first being in the drawing while the warp was made)
            const bool viewNew=!probe.req.tow || ViewSerial()-probe.viewFrom>=2;
            if(viewNew && probe.req.tow && !probe.viewSaid) {
                probe.viewSaid=true;
                Log("SWTOW view after_ms=%llu samples=%d",ms-probe.since,probe.samples);
            }
            if(viewNew && probe.req.tow)SayView();
            if(viewNew && CameraRay(eye,dir))cam=std::hypot(static_cast<double>(eye[0]-p[0]),static_cast<double>(eye[2]-p[2]));
            if(probe.req.tow) {
                double tx,tz;
                sw::TrackAt(probe.req.xh,probe.req.zh,probe.s,&tx,&tz);
                lag=std::hypot(tx+origin.x-(p[0]+origin.x),tz+origin.z-(p[2]+origin.z));
                lead=probe.s-probe.towWarpS[1];   // the track ahead of the older warp: the read position may be its
            }
        }
        Log("SWPROBE t=%.2f s=%.1f x=%.2f z=%.2f y=%.2f ray=%.4f surf=%.4f height=%.4f sample=%.4f pool=%d live=%d ms=%.3f pubs=%d "
            "player_y=%.4f player_surf=%.4f commit=%.1f tow_lag=%.1f lead=%.1f cam=%.1f tick_ms=%llu",static_cast<double>(ms-probe.since)*0.001,probe.s,probe.fx,probe.fz,surf+probe.req.alt,
            static_cast<double>(ray),surf,edits->Base(probe.fx,probe.fz),edits->Sample(probe.fx,probe.fz),pool ? 1 : 0,live,windowMaxMs,
            windowPublishes,py,psurf,CommittedMb(),lag,lead,cam,static_cast<unsigned long long>(tick));
        if(!pool && std::isfinite(ray))SayOver(probe.fx,probe.fz);
        windowMaxMs=0.0;windowPublishes=0;
        ++probe.samples;
    }
    if(probe.s>=probe.req.dist) {
        ++probe.lap;
        LapMemory("flown",ms);
        allocations.Stop();
        Log("SWRUN flown %.0f m in %.1f s, %d samples",probe.s,static_cast<double>(ms-probe.since)*0.001,probe.samples);
        if(probe.req.tow){probe.towStage=2;probe.towAt=ms;}   // down first (TowStep), then the tank
        else{probe.run=Run::kPlace;probe.since=ms;}
    }
}
// Probe only. Compare consecutive observations using retained native
// control blocks so that a new actor at an old address cannot count as
// movement, damage or a surviving member of the original garrison.
double RearThreshold() noexcept {return probe.req.dist>=320000. ? 300000. : 145000.;}
void RearSample(double wx,double wz) {
    if(!field.complete)return;
    std::map<const void*,RearObservation> next;
    unsigned allies=0,foes=0,common=0,original=0,moving=0,damaged=0,footing=0,outside=0;
    unsigned enemyLosses=0;
    double distance=0,nearest=INFINITY,damage=0,enemyLoss=0,low=INFINITY,high=-INFINITY;
    std::set<sw::BlockKey> tiles;
    unsigned verified=0;
    for(const auto& body:bodiesNow) {
        auto* const o=body.object;
        if(!o || body.player || std::abs(body.x-probe.fromX)>12000. || std::abs(body.z-probe.fromZ)>12000. ||
           !Readable(o,kTeam+4) || next.count(o))continue;
        const auto team=At<int>(o,kTeam);
        if(team!=1 && team!=0 && team!=kTeamFriend)continue;
        const auto hp=At<float>(o,kHp);
        if(!(hp>0.f) || !std::isfinite(hp))continue;
        WeakRef ref(ObjRef::Of(o));
        if(!ref || !objref::Alive(ref))continue;
        const double apart=std::hypot(wx-body.x,wz-body.z);
        distance=(std::max)(distance,apart);
        nearest=(std::min)(nearest,apart);
        if(team==1)++foes;else ++allies;
        const bool onPool=LiveAt(body.x,body.z),supported=onPool || PlacedAt(body.x,body.z);
        footing+=supported;
        const auto key=sw::BlockOf(body.x,body.z);
        const double y=body.y-sw::SurfaceY(*edits,origin.y,body.x,body.z);
        low=(std::min)(low,y);high=(std::max)(high,y);
        outside+=std::abs(body.y-origin.y)>HavokTop() || std::abs(body.x-origin.x)>HavokHalf() || std::abs(body.z-origin.z)>HavokHalf();
        // Test the actual live collision under the rear sector. A body
        // may have been kept on the wrong side of a shift despite its
        // slot looking live. Cast just through the heightfield, away
        // from vehicle bodies and structures over it.
        if(onPool && tiles.insert(key).second)for(int i=0;i<3;++i) {
            const double x=sw::BlockOriginX(key)+123.5+255.*i,z=sw::BlockOriginZ(key)+583.25-132.*i;
            const double wanted=sw::SurfaceY(*edits,origin.y,x,z)-origin.y;
            const float a[3]={static_cast<float>(x-origin.x),static_cast<float>(wanted+1.),static_cast<float>(z-origin.z)};
            const float b[3]={a[0],static_cast<float>(wanted-1.),a[2]};
            float hit[3];
            const auto id=RayBody(a,b,hit);
            const int slot=SlotHolding(key);
            if(id!=0xFFFFFFFFu && ((slot>=0 && blocks[slot].bodyId==id) || reservefloor::Owns(key,id)) &&
               std::abs(hit[1]-wanted)<.12) {
                ++verified;break;
            }
        }
        // A newly spawned actor at the old address can never enter the
        // original roster, even on the last kilometres of the return leg.
        bool kept=!probe.returning && !probe.rearSeeded && probe.s<8192.;
        const auto old=probe.rear.find(o);
        if(old!=probe.rear.end() && old->second.object.Is(o)) {
            ++common;
            const auto& prev=old->second;
            kept=prev.original;
            moving+=std::hypot(prev.x-body.x,prev.z-body.z)>.125;
            if(prev.hp>hp) {
                ++damaged;damage+=prev.hp-hp;
                if(team==1 && apart>RearThreshold()){++enemyLosses;enemyLoss+=prev.hp-hp;}
            }
            if(probe.req.hit && !probe.hitTried && !probe.rearHit && team==1 && apart>RearThreshold() &&
               kept && hp>20.f && supported)probe.rearHit=true;
        }
        original+=kept;
        next.emplace(o,RearObservation{std::move(ref),body.x,body.z,hp,kept});
    }
    probe.rear.swap(next);
    if(original)probe.rearSeeded=true;
    Log("SWBACK s=%.1f half=%.0f players=%d friends=%u foes=%u retained=%u original=%u moving=%u damaged=%u loss=%.3f supported=%u separation=%.1f "
        "tiles=%zu rays=%u outside=%u low=%.2f high=%.2f nearest=%.1f enemy_hurt=%u enemy_loss=%.3f",
        probe.s,static_cast<double>(HavokHalf()),field.players.any ? 1 : 0,allies,foes,common,original,moving,damaged,damage,footing,distance,
        tiles.size(),verified,outside,low,high,nearest,enemyLosses,enemyLoss);
}

#include "streamworld_pressure_probe.inc"
#include "streamworld_projectile_probe.inc"
// A successful translation alone cannot show that the native projectile
// continued to fly. Read its own next step in the new epoch. A round
// that hit something or expired naturally remains an unverified attempt.
void RoundResume(ULONGLONG ms) noexcept {
    auto& mark=probe.sync;
    if(!mark.applied || ms<=mark.applied)return;
    ShiftRound seen;
    const auto identity=objref::Identity(mark.identity);
    const bool current=mark.epoch==originEpoch && objref::ExistsHeld(mark.identity);
    const bool same=current && StreamWorldReadFlying(mark.identity.Obj(),seen) && mark.identity.Is(seen.object);
    if(same && seen.age==mark.age && ms-mark.applied<200)return;
    const double travel=same ? std::hypot(seen.x+origin.x-mark.x,seen.z+origin.z-mark.z) : 0.;
    mark.verified=same && seen.life==mark.life && seen.age>mark.age && travel>.01 &&
        std::abs(seen.x)<=HavokHalf() && std::abs(seen.z)<=HavokHalf();
    const bool retained=identity==objref::Life::present || identity==objref::Life::removed;
    const auto* raw=retained && Readable(mark.identity.Obj(),kBulletCore+kCorePos+0x40) ?
        mark.identity.Obj()+kBulletCore : nullptr;
    Log("SWROUND resumed epoch=%u attempt=%u elapsed_ms=%llu same=%d age=%d life=%d travelled=%.4f "
        "damage=%.5f speed=%.4f verified=%d identity=%u current=%d terminal=%d raw_age=%d raw_flags=%u mode=%u sweep=%.5f",
        mark.epoch,mark.attempts,static_cast<unsigned long long>(ms-probe.towAt),
        same ? 1 : 0,seen.age,seen.life,travel,seen.damage,seen.speed,mark.verified ? 1 : 0,
        static_cast<unsigned>(identity),current ? 1 : 0,raw ? int(At<std::uint32_t>(raw,kCoreFlags)&1u) : -1,
        raw ? At<int>(raw,0xAF8) : -1,raw ? At<std::uint32_t>(raw,kCoreFlags) : 0u,seen.mode,seen.sweep);
    mark.identity.Reset();mark.applied=0;mark.epoch=0;mark.retry=ms+1000;
}
// The straight flight (`probe streamworld straight`): out along the requested heading, the origin
// moved under it by the players' own rule. A SWLINE row each 250 ms: where the soldier is and was put (world), the ground it
// draws and the ground the rays hit; SWORIGIN (ShiftOrigin) at each shift; the tank left at the start read at the end.
// On a place: the same without a shift, down onto its ground.
void StraightStep(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned) noexcept {
    const ULONGLONG ms=GameMs();
    unsigned char* const h=PlayerHuman();
    if(!h || PlayerVehicle(h) || (At<std::uint32_t>(h,kHumanFlags)&kRiding)){ProbeStop("straight: the player is gone or aboard something");return;}
    const float* const p=reinterpret_cast<const float*>(h+kPosition);
    if(probe.req.journey && (!objref::ExistsHeld(probe.traveller) || !probe.traveller.Is(h) || h[kDead] ||
        (field.complete && (field.playerCount!=1 || field.others!=0)))) {
        ProbeStop("journey: original player lost or another participant entered");
        return;
    }
    if(probe.req.projectiles) {
        try {
            if(probe.stage==4){projectiletest::Return(h,foci,pinned);return;}
            if(!projectiletest::Step(foci,pinned)){ProbeStop("projectiles: failed live/absent control comparison");return;}
        } catch(...) {ProbeStop("projectiles: fixture allocation failed");return;}
    }
    if(probe.req.pressure) {
        try {if(!pressuretest::Step(foci,pinned)){ProbeStop("pressure: failed body, origin or state checks");return;}}
        catch(...){ProbeStop("pressure: test allocations failed");return;}
    }
    if(probe.req.reserve && !reservefloor::Step()){ProbeStop("reserve: physical identity, ray or release mismatch");return;}
    // Where the tank left at the start stands in the world, and which way it points: it turns on the spot by itself, as an empty tank
    // does (docs/re/streamworld-re.md §14.9), so its place alone does not say whether a shift moved it.
    float yaw=NAN;
    const auto tank=[&](double* at) {
        at[0]=at[1]=at[2]=NAN;yaw=NAN;
        if(probe.req.terrainOnly)return false;
        bool there=false;
        ForEachVehicle([&](unsigned char* o){ there=there || o==probe.tank; });
        if(!there || !probe.tankIdentity.Is(probe.tank) || !objref::Alive(probe.tankIdentity) ||
           !StreamWorldCarPose(probe.tank,at,&yaw))return false;
        at[0]+=origin.x;at[1]+=origin.y;at[2]+=origin.z;
        return there;
    };
    if(probe.stage==0) {
        int row=-1;
        for(int i=0;i<debugspawn::kEntryCount;++i)if(std::strcmp(debugspawn::kEntries[i].id,kTankRow)==0){row=i;break;}
        const float a[3]={p[0],ProbeSky(),p[2]+20.0f},b[3]={p[0],ProbeBed(),p[2]+20.0f};
        float hit[3];
        if(row<0 || !RangePlaceOn()){ProbeStop("no tank row or the range's 摆放 is off (ini RangePlace=1)");return;}
        // The streamed ground itself: a block laid this tick is hit from the next physics step on; until then the ray goes through it to
        // whatever is parked under the world, and a tank put there falls once that slot is taken (run 19 of 2026-12-22).
        const double surf=sw::SurfaceY(*edits,origin.y,p[0]+origin.x,p[2]+20.0f+origin.z);
        const bool found=MapFixedRay(a,b,hit)>=0.0f;
        if(!found || hit[1]+origin.y<surf-1.0) {
            if(ms-probe.since<=30000)return;
            Log("SWLINE no ground beside the player: the ray hit y=%.3f, the streamed ground is %.3f",found ? hit[1]+origin.y : NAN,surf);
            ProbeStop("no streamed ground 20 m beside the player within 30 s");
            return;
        }
        std::memcpy(probe.place,hit,12);
        ForEachVehicle([&](unsigned char* o){ probe.before.push_back(o); });
        wchar_t note[96]{};
        const int st=PlaceRow(row,hit,note,96);
        if(st!=kDebugSpawnDone && st!=kDebugSpawnLoading){ProbeStop("the tank could not be placed (see DEBUGSPAWN)");return;}
        probe.stage=1;probe.since=ms;
        return;
    }
    if(probe.stage==1) {
        if(!probe.tank) {
            ForEachVehicle([&](unsigned char* o) {
                for(const void* k:probe.before)if(k==o)return;
                const float* q=reinterpret_cast<const float*>(o+kPosition);
                if(std::hypot(q[0]-probe.place[0],q[2]-probe.place[2])<15.0f){probe.tank=o;probe.tankIdentity=ObjRef::Of(o);probe.since=ms;}
            });
            if(!probe.tank && ms-probe.since>30000)ProbeStop("the tank did not appear within 30 s");
            return;
        }
        if(ms-probe.since<8000)return;   // it settles on its springs
        if(!tank(probe.left)){ProbeStop("the tank is gone");return;}
        Log("SWLINE left x=%.3f y=%.3f z=%.3f yaw=%.4f surf=%.3f",probe.left[0],probe.left[1],probe.left[2],yaw,
            sw::SurfaceY(*edits,origin.y,probe.left[0],probe.left[2]));
        probe.stage=2;probe.since=probe.lastMs=ms;probe.lastSample=0;
    }
    float* const vel=reinterpret_cast<float*>(h+kHumanVel);
    // The passive test reaches the destination before the incoming
    // wave contacts the squad. Observe at normal native step cadence,
    // without changing combatants, targets, timing or damage.
    const ULONGLONG kObserveMs=probe.returning ? 3000 : 50000;
    const bool settle=probe.req.engage || probe.req.journey;
    const bool observing=probe.stage==3 && settle && ms-probe.towAt<kObserveMs;
    if(probe.req.roundSync && !probe.returning)RoundResume(ms);
    if(probe.stage==3 && settle) {
        const double wx=p[0]+origin.x,wz=p[2]+origin.z;
        const double gap=p[1]+origin.y-sw::SurfaceY(*edits,origin.y,wx,wz);
        // Handoff the last four metres to EDF. Injecting another downward
        // impulse on every transient loss of support bounces a stationary
        // character off a sloping facet for the entire observation.
        if(!probe.supportTicks && gap>4. && !h[kHumanSupport]) {
            vel[0]=vel[2]=0.f;vel[1]=static_cast<float>(-kTowSink);
        }
        ++probe.landTicks;
        if(h[kHumanSupport]) {
            ++probe.supportTicks;
            if(!probe.supportedSince)probe.supportedSince=ms;
        } else probe.supportedSince=0;
    }
    if(!observing && probe.stage==3) {
        if(!settle){vel[0]=vel[2]=0.f;vel[1]=static_cast<float>(-kTowSink);}
        const double wx=p[0]+origin.x,wz=p[2]+origin.z;
        const auto stable=probe.supportedSince ? ms-probe.supportedSince : 0;
        const auto waited=ms-probe.towAt-(settle ? kObserveMs : 0);
        bool ground=h[kHumanSupport]!=0;
        const double surface=sw::SurfaceY(*edits,origin.y,wx,wz);
        bool pool=false;
        const double ray=settle ? GroundY(wx,wz,&pool) : NAN;
        if(settle)ground=ground && stable>=80 && pool && std::abs(ray-surface)<=.12 && std::abs(p[1]+origin.y-ray)<=.15;
        if(!(ground && ms-probe.towAt>3000) && waited<kTowLandMs)return;
        if(settle)Log("SWLAND raw=%d supported=%u ticks=%u stable_ms=%llu waited_ms=%llu pool=%d ray=%.5f gap=%.5f",
            h[kHumanSupport] ? 1 : 0,probe.supportTicks,probe.landTicks,static_cast<unsigned long long>(stable),
            static_cast<unsigned long long>(waited),pool ? 1 : 0,ray,p[1]+origin.y-ray);
        double now[3];
        const bool there=tank(now);
        Log("SWLINE landed ground=%d x=%.3f z=%.3f y=%.4f surf=%.4f",ground ? 1 : 0,wx,wz,p[1]+origin.y,sw::SurfaceY(*edits,origin.y,wx,wz));
        if(!probe.req.terrainOnly)Log("SWLINE tank there=%d x=%.3f y=%.3f z=%.3f yaw=%.4f surf=%.3f",there ? 1 : 0,now[0],now[1],now[2],yaw,
            there ? sw::SurfaceY(*edits,origin.y,now[0],now[2]) : NAN);
        if(probe.req.returnTrip) {
            if(!ground){ProbeStop("return: unsupported landing");return;}
            if(!probe.returning) {
                // Return from where the native character actually settled.
                // Starting at the intended target would teleport a player
                // who slid down a hillside during the observation.
                probe.backLength=std::hypot(wx-probe.fromX,wz-probe.fromZ);
                if(!(std::abs(probe.backLength-probe.req.dist)<1024.)) {
                    ProbeStop("return: observer did not stay at the destination");return;
                }
                probe.backX=(wx-probe.fromX)/probe.backLength;
                probe.backZ=(wz-probe.fromZ)/probe.backLength;
                probe.backSpeed=(std::min)(probe.req.speed,8000./(std::max)(std::abs(probe.backX),std::abs(probe.backZ)));
                probe.returning=true;probe.stage=2;probe.s=probe.backLength;
                probe.fx=wx;probe.fz=wz;
                probe.landTicks=probe.supportTicks=0;probe.supportedSince=0;
                probe.lastMs=probe.lastSample=ms;probe.tickNow=0;
                Log("SWRETURN start epoch=%u x=%.3f z=%.3f length=%.3f dir_x=%.9f dir_z=%.9f speed=%.3f",
                    originEpoch,wx,wz,probe.backLength,probe.backX,probe.backZ,probe.backSpeed);
                return;
            }
            if(probe.req.journey && !JourneyPresence(true)) {
                ProbeStop("journey: incomplete return roster");
                return;
            }
            Log("SWRETURN done epoch=%u x=%.3f z=%.3f origin_x=%.0f origin_z=%.0f gap=%.5f",
                originEpoch,wx,wz,origin.x,origin.z,std::hypot(wx-probe.fromX,wz-probe.fromZ));
        }
        if(probe.req.projectiles) {
            if(!ground || roundPair.stage!=4 || originEpoch==probe.shiftsFrom){ProbeStop("projectiles: no verified cold sites after rebase");return;}
            probe.stage=4;roundPair.warp=true;
            return;
        }
        if(probe.req.pressure && probe.pressure.stage!=7){ProbeStop("pressure: no full handback cycle");return;}
        if(probe.req.reserve && !reservefloor::run.finished){ProbeStop("reserve: no complete release cycle");return;}
        Log("SWRUN straight done flown=%.0f shifts=%u epoch=%u samples=%d returned=%.3f",probe.req.dist,originEpoch-probe.shiftsFrom,originEpoch,probe.samples,probe.backLength);
        ProbeStop(nullptr);
        return;
    }
    const double dt=(std::min)(0.1,static_cast<double>(ms-probe.lastMs)*0.001);
    probe.tickNow=(std::max)(probe.tickNow,ms-probe.lastMs);
    probe.lastMs=ms;
    if(probe.samples && ms-probe.lastSample>=250) {   // before this tick's warp: what the last one's frame left
        probe.lastSample=ms;
        const double wx=p[0]+origin.x,wz=p[2]+origin.z;
        bool pool=false;
        const float ray=GroundY(wx,wz,&pool);
        int live=0;
        for(const Block& b:blocks)live+=b.live;
        double left[3];
        tank(left);
        if(probe.req.battle) {
            try {RearSample(wx,wz);} catch(...) {ProbeStop("battle: failed to sample rear actors");return;}
        }
        Log("SWLINE t=%.2f s=%.1f x=%.3f y=%.3f z=%.3f put_x=%.3f put_z=%.3f lx=%.1f lz=%.1f epoch=%u ray=%.4f surf=%.4f pool=%d live=%d ms=%.3f "
            "tick_ms=%llu commit=%.1f left_x=%.3f left_z=%.3f left_yaw=%.4f supported=%d",static_cast<double>(ms-probe.since)*0.001,probe.s,wx,p[1]+origin.y,wz,probe.fx,probe.fz,p[0],p[2],originEpoch,
            static_cast<double>(ray),sw::SurfaceY(*edits,origin.y,wx,wz),pool ? 1 : 0,live,windowMaxMs,static_cast<unsigned long long>(probe.tickNow),
            CommittedMb(),left[0],left[2],yaw,h[kHumanSupport] ? 1 : 0);
        windowMaxMs=0.0;probe.tickNow=0;
        ++probe.samples;
    }
    if(observing)return;
    if(!probe.samples){probe.samples=1;probe.lastSample=ms;windowMaxMs=0.0;probe.tickNow=0;}
    const double speed=probe.returning ? -probe.backSpeed : probe.req.speed;
    const double dirX=probe.returning ? probe.backX : probe.req.dirX;
    const double dirZ=probe.returning ? probe.backZ : probe.req.dirZ;
    probe.s+=speed*dt;
    if(probe.returning ? probe.s<=0. : probe.s>=probe.req.dist) {
        probe.s=probe.returning ? 0. : probe.req.dist;probe.stage=3;probe.towAt=ms;
        if(!settle)return;
        Log("%s observe ms=%llu hit=0 home=%d",probe.req.journey ? "SWJOURNEY" : "SWBACK",
            static_cast<unsigned long long>(kObserveMs),probe.returning ? 1 : 0);
    }
    float* const push=reinterpret_cast<float*>(h+kWalkPush);
    float* const shove=reinterpret_cast<float*>(h+kDamageShove);
    push[0]=push[2]=shove[0]=shove[2]=0.0f;
    probe.fx=probe.fromX+probe.s*dirX;
    probe.fz=probe.fromZ+probe.s*dirZ;
    if((probe.req.battle || probe.req.journey) && (!sw::InWindow(CurrentWindow(),sw::BlockOf(probe.fx,probe.fz)) ||
       !sw::limits::CanStand({originEpoch,origin.x,origin.z,battleBlocks},HavokHalf(),probe.fx,probe.fz))) {
        Log("SWLIMIT s=%.1f origin_x=%.1f origin_z=%.1f half=%.0f epoch=%u held=%zu slots=%d",
            probe.s,origin.x,origin.z,HavokHalf(),originEpoch,lastHeld.size(),GroundSlots());
        ProbeStop("straight: refused to move a player outside the protected physics window");
        return;
    }
    const float at[3]={static_cast<float>(probe.fx-origin.x),
                       static_cast<float>(sw::SurfaceY(*edits,origin.y,probe.fx,probe.fz)+probe.req.alt-origin.y),static_cast<float>(probe.fz-origin.z)};
    Arrive(foci,pinned,probe.fx,probe.fz);
    if(!WarpHuman(h,at)){ProbeStop("straight: the stock warp is not as read (SIDECAR)");return;}
    vel[0]=probe.stage==3 ? 0.f : static_cast<float>(speed*dirX);
    vel[1]=0.f;vel[2]=probe.stage==3 ? 0.f : static_cast<float>(speed*dirZ);
}
// The tank parked by the first dig (its block rebuilt by now), 10 s: it must rest on the streamed surface.
void TankStep(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned) noexcept {
    const double tx=(probe.digs.empty() ? probe.fx : probe.digs[0].x)+40.0,tz=probe.digs.empty() ? probe.fz : probe.digs[0].z;
    foci.push_back(sw::Focus{tx,tz,probe.req.r,sw::kPlayer});
    pinned.insert(sw::BlockOf(tx,tz));
    const ULONGLONG ms=GameMs();
    DropStep(foci,pinned);
    if(probe.run==Run::kPlace) {
        if(!probe.drops.empty()){probe.since=ms;return;}   // the last lap's drop first
        if(!LiveAt(tx,tz)) {
            if(ms-probe.since>20000)ProbeStop("the tank's block never came live");
            return;
        }
        int row=-1;
        for(int i=0;i<debugspawn::kEntryCount;++i)if(std::strcmp(debugspawn::kEntries[i].id,kTankRow)==0){row=i;break;}
        if(row<0 || !RangePlaceOn()){ProbeStop("no tank row or the range's 摆放 is off (ini RangePlace=1)");return;}
        const float lx=static_cast<float>(tx-origin.x),lz=static_cast<float>(tz-origin.z);
        const float a[3]={lx,ProbeSky(),lz},b[3]={lx,ProbeBed(),lz};
        float hit[3];
        if(MapFixedRay(a,b,hit)<0.0f){ProbeStop("no ground where the tank goes");return;}
        std::memcpy(probe.place,hit,12);
        probe.before.clear();
        ForEachVehicle([&](unsigned char* o){ probe.before.push_back(o); });
        wchar_t note[96]{};
        const int st=PlaceRow(row,hit,note,96);
        if(st!=kDebugSpawnDone && st!=kDebugSpawnLoading){ProbeStop("the tank could not be placed (see DEBUGSPAWN)");return;}
        probe.run=Run::kFind;probe.since=ms;
        return;
    }
    if(probe.run==Run::kFind) {
        unsigned char* best=nullptr;
        float bestD=15.0f*15.0f;
        ForEachVehicle([&](unsigned char* o) {
            for(const void* k:probe.before)if(k==o)return;
            const float* p=reinterpret_cast<const float*>(o+kPosition);
            const float dx=p[0]-probe.place[0],dz=p[2]-probe.place[2],d=dx*dx+dz*dz;
            if(d<bestD){bestD=d;best=o;}
        });
        if(!best){if(ms-probe.since>30000)ProbeStop("the tank did not appear within 30 s");return;}
        probe.tank=best;probe.run=Run::kSettle;probe.since=ms;probe.lastSample=0;
        Log("SWTANK found %.1f m from where it was placed px=%.2f pz=%.2f py=%.4f psurf=%.4f",std::sqrt(bestD),
            static_cast<double>(probe.place[0])+origin.x,static_cast<double>(probe.place[2])+origin.z,static_cast<double>(probe.place[1])+origin.y,
            sw::SurfaceY(*edits,origin.y,static_cast<double>(probe.place[0])+origin.x,static_cast<double>(probe.place[2])+origin.z));
        return;
    }
    bool alive=false;
    ForEachVehicle([&](unsigned char* o){ alive=alive || o==probe.tank; });
    if(!alive){ProbeStop("the tank is gone");return;}
    if(ms-probe.lastSample>=100) {
        probe.lastSample=ms;
        const float* p=reinterpret_cast<const float*>(probe.tank+kPosition);
        const double wx=p[0]+origin.x,wz=p[2]+origin.z;
        Log("SWTANK t=%.2f x=%.2f z=%.2f y=%.4f surf=%.4f",static_cast<double>(ms-probe.since)*0.001,wx,wz,p[1]+origin.y,
            sw::SurfaceY(*edits,origin.y,wx,wz));
        if(!probe.tankSaid) {
            probe.tankSaid=true;
            const float slide=std::hypot(p[0]-probe.place[0],p[2]-probe.place[2]);
            if(slide>kMostTankSlide)Log("SWTANK moved %.1f m sideways from where it was placed before its first sample (the move area's "
                                        "clamp?)",static_cast<double>(slide));
        }
    }
    if(ms-probe.since>=12000) {
        LogMemory("streamworld racetrack end");
        Log("SWRUN done");
        ProbeStop(nullptr);
    }
}

// --- the tick's parts ------------------------------------------------------------------------------------------------------
// The player stood on the ground as it is laid. The game does it when the script creates them (CreatePlayer's ray, 0x1DC870), but on a
// streamed map there is nothing to stand on yet: they are where the script's point is, or have fallen from it since.
void StandPlayer(unsigned char* human) noexcept {
    if(PlayerVehicle(human) || (At<std::uint32_t>(human,kHumanFlags)&kRiding))return;
    const float* const p=reinterpret_cast<const float*>(human+kPosition);
    if(PlacedAt(p[0]+origin.x,p[2]+origin.z))return;
    const double y=sw::StandOnLaid(p[1]+origin.y,sw::SurfaceY(*edits,origin.y,p[0]+origin.x,p[2]+origin.z));
    if(!std::isfinite(y))return;
    const float was=p[1],at[3]={p[0],static_cast<float>(y-origin.y),p[2]};
    const bool put=WarpHuman(human,at);
    if(put) {
        float* const vel=reinterpret_cast<float*>(human+kHumanVel);
        vel[0]=vel[1]=vel[2]=0.0f;
    }
    Log("STREAMWORLD the player %s the ground laid under them: y %.3f -> %.3f",put ? "put on" : "could not be put on (SIDECAR) ",
        static_cast<double>(was),static_cast<double>(at[1]));
}
// Once a map, a second after its ground is live: where the player and every actor stand against it (judged by bigworld_analyze.py).
constexpr double kStartMs=1000.0,kSunkUnit=50.0;   // m under the ground: no burrow, a floor under the world
bool startSaid=true;
void SayStart() noexcept {
    if(startSaid || NowMs()-layAt<kStartMs)return;
    const unsigned char* const human=PlayerHuman();
    if(!human)return;
    startSaid=true;
    const float* const p=reinterpret_cast<const float*>(human+kPosition);
    int sunk=0;
    double lowest=0.0;
    for(const StreamBody& b:bodiesNow) {
        const double over=b.y-sw::SurfaceY(*edits,origin.y,b.x,b.z);
        lowest=(std::min)(lowest,over);
        sunk+=over<-kSunkUnit;
    }
    Log("STREAMWORLD start: x=%.1f z=%.1f y=%.3f surf=%.3f units=%d sunk=%d lowest=%.1f put=%u",p[0]+origin.x,p[2]+origin.z,p[1]+origin.y,
        sw::SurfaceY(*edits,origin.y,p[0]+origin.x,p[2]+origin.z),static_cast<int>(bodiesNow.size()),sunk,lowest,spawnsPut.load());
}
bool Lay() noexcept {
    std::uint64_t fences=0;
    // Scene teardown and retry need the independent drain even when
    // normal publication has its end-of-frame callback.
    if(!RenderFencesPassed(fences)) {
        Refuse("unverified render fence for terrain release");
        return false;
    }
    const auto s=stream;
    if(!s)return false;
    unsigned char* const human=PlayerHuman();
    if(!human){waitingSince=0;return false;}   // loading: the wait counts from the player's first frame
    if(!waitingSince)waitingSince=GameMs();
    if(placeData==PlaceData::kFailed){Refuse("%ls: %s",mapName.c_str(),placeWhy.c_str());return false;}
    if(placeData==PlaceData::kReading) {
        if(GameMs()-waitingSince>kLayWaitMs)Refuse("%ls: its heights were not read within %llu s",mapName.c_str(),kLayWaitMs/1000);
        return false;
    }
    if(edits->BaseTerrain()!=placeGround) {   // the table is new each mission start, the ground each map
        auto next=std::make_shared<sw::GroundState>(*edits);
        next->SetBase(placeGround);
        edits=std::move(next);
    }
    int attached=0;
    for(int k=0;k<poolCount;++k)attached+=poolFmex[k]!=nullptr;
    if(attached<poolCount || !human || !MapRayReady() || !device.load()) {
        if(GameMs()-waitingSince>kLayWaitMs) {
            Refuse("%d of the pool's %d blocks placed, player %s, map rays %s, render device %s within %llu s: the "
                "streamed ground is not installed whole (reinstall with the test range's streamed terrain)",attached,poolCount,
                human ? "yes" : "no",MapRayReady() ? "yes" : "no",device.load() ? "seen" : "not seen",kLayWaitMs/1000);
        }
        return false;
    }
    // A made body may still be in the pending-add table: it enters the world a physics step later. BodyLive takes only
    // the live case, so the whole pool (30, 100 or 144 blocks) is waited for; past the wait Resolve refuses, naming the block.
    if(GameMs()-waitingSince<=kLayWaitMs) {
        const auto h=Holder();
        for(int k=0;k<poolCount;++k) {
            const auto found=BodiesOf(poolFmex[k]);
            std::uint32_t id=0;
            if(!h || (found.bodies.size()==1 && !BodyLive(found.bodies[0],h,&id)))return false;
        }
    }
    for(int k=0;k<poolCount;++k) {
        blocks[k].fmex=poolFmex[k];
        const char* why="";
        if(!Resolve(k,s->slots[static_cast<std::size_t>(k)],&why)) {
            const sw::StreamSlot& slot=s->slots[static_cast<std::size_t>(k)];
            ExplainRefusal(k,blocks[k].fmex,slot.park);
            Refuse("pool block %d (%s at %.0f %.0f %.0f): %s",k,slot.model,static_cast<double>(slot.park[0]),
                   static_cast<double>(slot.park[1]),static_cast<double>(slot.park[2]),why);
            return false;
        }
    }
    sw::Window w=CurrentWindow();
    double lo[2],hi[2];
    if(!sw::WindowRect(w,lo,hi)){Refuse("the physics world (half %.0f m) holds no block",w.half);return false;}
    // Do not derive the vertical origin from a peer's current position, or an
    // edited spawn crater. The range defines its spawn at y=.8 on the level apron, a place its STREAM's origin height.
    const float* p=reinterpret_cast<const float*>(human+kPosition);
    origin=sw::Origin{0.0,0.0,0.0};
    origin.y=mapOriginY;
    // The player's block, built and laid here and now (the player must not fall); the rest of the ring follows from the
    // worker a block a frame (LiveTick), the player's first.
    const sw::BlockKey under=sw::BlockOf(p[0],p[2]);
    const double t0=NowMs();
    {
        Built b;
        BuildAll(Job{0,0,under,origin.y,edits,placeSurface},b);
        Block& k=blocks[0];
        ++k.gen;
        if(!b.ok || !Publish(0,b)) {
            PutBackAll("refused");
            Refuse("the player's block (%d,%d) could not be laid",under.x,under.z);
            return false;
        }
        k.pubGen=k.gen;++k.assigned;++k.publishes;k.pubAt=NowMs();
        planSlots[0]=sw::Slot{true,under};
    }
    // The move area over the whole window: the map's own (the test range +-999 m) clamps every vehicle and NPC back
    // onto its edge (0x5A9E50), so one placed on a live block past it was put back 35 m under the ground beside it and fell
    // (third racetrack run, SWTANK at x 995 for a placing at 1580). Its height from the lowest ground to the highest.
    float areaLo[3],areaHi[3];
    if(!MoveAreaBox(areaLo,areaHi)){PutBackAll("refused");Refuse("the move area cannot be read");return false;}
    {
        const float wantLo[3]={static_cast<float>(lo[0]),static_cast<float>(sw::kBodyY+static_cast<double>(sw::kHeightOffset)+(std::min)(0.0,edits->HeightShift())-kAreaRoom),static_cast<float>(lo[1])};
        const float wantHi[3]={static_cast<float>(hi[0]),(std::max)(areaHi[1],static_cast<float>(sw::StoredLocal(65535)+edits->HeightShift()+(globalGround ? 7000. : 0.)+kAreaRoom)),
                               static_cast<float>(hi[1])};
        if(!CoverMoveArea(wantLo,wantHi)) {
            Refuse("the move area (x %.0f..%.0f z %.0f..%.0f) could not be grown to the window (x %.0f..%.0f z %.0f..%.0f)",areaLo[0],
                   areaHi[0],areaLo[2],areaHi[2],lo[0],hi[0],lo[1],hi[1]);
            PutBackAll("refused");
            return false;
        }
    }
    float nowLo[3],nowHi[3];
    if(!MoveAreaBox(nowLo,nowHi)){PutBackAll("refused");Refuse("the move area cannot be read");return false;}
    activeSlots.clear();
    for(int k=0;k<GroundSlots();++k)activeSlots.push_back(k);
    // Publish only once the new ground is installed. Preloading can run
    // before the previous scene exits, and horizontal rebases leave Y alone.
    SetWorldDatum(globalGround || !placeBase.empty() ? static_cast<float>(origin.y) : 0.f);
    phase=Phase::kLive;livePhase=2;
    coreDue=!placeBase.empty();
    layAt=NowMs();filled=false;startSaid=false;
    Log("STREAMWORLD live on %ls: the player's block (%d,%d) laid in %.1f ms under (%.1f, %.1f), origin y %.3f; the window x %.0f..%.0f "
        "z %.0f..%.0f (physics half %.0f); the move area x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f (was x %.0f..%.0f y %.0f..%.0f "
        "z %.0f..%.0f); the rest of the ring a block a frame",mapName.c_str(),under.x,under.z,layAt-t0,
        static_cast<double>(p[0]),static_cast<double>(p[2]),origin.y,lo[0],hi[0],lo[1],hi[1],w.half,nowLo[0],nowHi[0],nowLo[1],
        nowHi[1],nowLo[2],nowHi[2],areaLo[0],areaHi[0],areaLo[1],areaHi[1],areaLo[2],areaHi[2]);
    StandPlayer(human);
    LogMemory("streamworld laid");
    return true;
}

// The blocks the player stands on (standing) that are not live: laid now, on the game thread, outside the per-frame cap
// (the worker's build used when it is done, else built here, ~15 ms), the slot the plan gave the block. A block no slot could
// be freed for (every slot pinned) is logged.
void LayStanding() noexcept {
    for(const sw::BlockKey& k:standing) {
        if(KeyLive(k))continue;
        int slot=-1;
        for(int s:activeSlots)if(planSlots[static_cast<std::size_t>(s)].used && planSlots[static_cast<std::size_t>(s)].key==k){slot=s;break;}
        if(slot<0) {
            if(static_cast<int>(activeSlots.size())==GroundSlots() && reservefloor::Ensure(k))continue;
            if(logs<kMostLogs){++logs;Log("STREAMWORLD the block (%d,%d) under the player has no slot this tick (every slot pinned)",k.x,k.z);}
            continue;
        }
        Block& b=blocks[slot];
        const double t0=NowMs();
        std::unique_ptr<Built> own;
        Built* build=nullptr;
        if(b.ready && b.readyGen==b.gen && b.ready->ground.key==k)build=b.ready.get();
        else {
            if(reservefloor::WaitForMesh(k,lastFoci))continue;
            own=std::make_unique<Built>();
            BuildAll(Job{slot,b.gen,k,origin.y,edits,placeSurface},*own);
            if(!own->ok){Log("STREAMWORLD the block (%d,%d) under the player could not be built",k.x,k.z);continue;}
            build=own.get();
            AcquireSRWLockExclusive(&jobLock);   // the worker's build of it is of no use now
            jobs.erase(std::remove_if(jobs.begin(),jobs.end(),[slot](const Job& j){ return j.slot==slot; }),jobs.end());
            ReleaseSRWLockExclusive(&jobLock);
        }
        const bool built=own!=nullptr,first=b.publishes==0;
        if(!Publish(slot,*build))continue;
        b.pubGen=b.gen;++b.publishes;b.pubAt=NowMs();b.ready.reset();
        ++syncLays;++windowPublishes;
        if(probe.run!=Run::kIdle)++probe.pubs;
        if(probe.run!=Run::kIdle || logs<kMostLogs) {
            if(probe.run==Run::kIdle)++logs;
            Log("STREAMWORLD laid now: block (%d,%d) under the player in slot %d, %.1f ms (%s)%s",k.x,k.z,slot,NowMs()-t0,
                built ? "built here" : "the worker's build",first ? ", the slot's first" : "");
        }
    }
}

// Offline autopilot only. Use the native warp and the normal immediate floor
// path. Never move a soldier in a room, and never intervene in the fight. The long way out and back, then, all standing again
// round home, out and back within a second: what stood there must still stand (streamworld_props.cpp `SWPROP return`).
constexpr ULONGLONG kAwayLegMs[]={14000,30000,20000,1000};   // before each leg
constexpr const char* kAwayLeg[]={"departure","return","quick out","quick back"};
// The first two seconds after the long way back: walked each way in turn by its own move stick (sidecar.cpp ProbeWalk), it must get
// somewhere: no building was put up round it. Not by its controller's velocity (+0x6B0): that is what it carries through the air, the
// stock's walk clears it on the ground (docs/re/streamworld-re.md), so a soldier that stood free moved 0.08 m, a tick's worth.
constexpr ULONGLONG kNudgeMs=500,kNudges=4;
void NudgeStep(unsigned char* h,ULONGLONG ms) noexcept {
    const float* const p=reinterpret_cast<const float*>(h+kPosition);
    if(probe.nudge)probe.nudged=(std::max)(probe.nudged,std::hypot(static_cast<double>(p[0]-probe.nudgeFrom[0]),static_cast<double>(p[2]-probe.nudgeFrom[2])));
    const ULONGLONG k=ms/kNudgeMs+1;
    if(!probe.nudge)probe.walkedFrom=ProbeWalked();
    if(k!=probe.nudge){probe.nudge=k;std::memcpy(probe.nudgeFrom,p,12);}
    ++probe.nudgeTicks;
    probe.stood+=h[kHumanSupport] ? 1 : 0;
    if(k>kNudges) {
        probe.nudge=kNudges+1;
        Log("SWBATTLE nudge moved=%.2f ms=%llu walked=%u ticks=%u ground=%u flags=%08X at=(%.2f,%.2f,%.2f)",probe.nudged,ms,
            ProbeWalked()-probe.walkedFrom,probe.nudgeTicks,probe.stood,At<std::uint32_t>(h,kHumanFlags),p[0],p[1],p[2]);
        return;
    }
    const float way=k>2 ? -1.0f : 1.0f;
    if(!ProbeWalk(h,k%2 ? way : 0.0f,k%2 ? 0.0f : way)){probe.nudge=kNudges+1;Log("SWBATTLE nudge refused: the stock's move stick is not as read (SIDECAR)");}
}
// Offline excursion diagnostics. Compare the skinned world transforms to
// their own root, independently of camera, clip distances and texture LOD.
void TraceOutfitPose(const unsigned char* h,ULONGLONG ms) noexcept {
    if(!h || !Cfg().debug)return;
    static ULONGLONG last=0;
    if(ms>=last && ms-last<300)return;
    last=ms;
    __try {
        const auto* m=h+0x860;
        const auto* sk=m+0xA0;
        const auto count=At<std::uint64_t>(sk,0x20);
        const auto* records=At<const unsigned char*>(sk,0x10);
        const auto* poses=At<const float*>(sk,0x30);
        const auto* sim=At<const unsigned char*>(m,0x298);
        if(!records || count<2 || count>1024 || !Readable(records,count*0x110))return;
        const auto* root=reinterpret_cast<const float*>(records+0xE0);
        const auto* here=reinterpret_cast<const float*>(h+kPosition);
        double reach=0,poseReach=0,chain[4]{};
        unsigned farthest=0,farPose=0;
        const bool drawn=poses && Readable(poses,count*64);
        for(unsigned i=1;i<count;++i) {
            double sum=0,submitted=0;
            for(unsigned j=0;j<3;++j) {
                const double d=At<float>(records+i*0x110,0xE0+j*4)-root[j];
                sum+=d*d;
                if(drawn) {
                    const double v=poses[i*16+12+j]-poses[12+j];
                    submitted+=v*v;
                }
            }
            if(sum>reach) {reach=sum;farthest=i;}
            if(submitted>poseReach) {poseReach=submitted;farPose=i;}
            if(i>=70 && i<=73)chain[i-70]=std::sqrt(sum);
        }
        const bool readable=sim && Readable(sim,0x205);
        Log("SWPOSE bones=%llu active=%d parts=%llu drawn=%u at=(%.2f,%.2f,%.2f) root=(%.2f,%.2f,%.2f) far=%u:%.3f palette=%u:%.3f chain=%.3f/%.3f/%.3f/%.3f",
            static_cast<unsigned long long>(count),readable ? int(sim[0x204]) : -1,
            readable ? static_cast<unsigned long long>(At<std::uint64_t>(sim,0x88)) : 0ull,
            unsigned(m[0x4D1]),here[0],here[1],here[2],root[0],root[1],root[2],
            farthest,std::sqrt(reach),farPose,std::sqrt(poseReach),chain[0],chain[1],chain[2],chain[3]);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
void AwayStep(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned) noexcept {
    auto* h=PlayerHuman();
    if(!h || InSession() || PlayerVehicle(h) || h[kDead]){ProbeStop("away: player unavailable");return;}
    const auto now=GameMs();
    TraceOutfitPose(h,now);
    const auto leg=static_cast<std::size_t>(probe.samples);
    const bool back=leg%2!=0;
    if(leg==std::size(kAwayLegMs)) {
        // All the ways gone: over once what stands round it is said (at most kJumpWindowMs, streamworld_props.cpp) and the fight was
        // counted once more. The first tick after the warp is not asked: the props may not have seen the jump yet.
        if(++probe.nudgeTicks<=2 || StreamWorldPropsReturning() || lastBattleLog<=probe.since)return;
        Log("SWBATTLE over");
        ProbeStop(nullptr);
        return;
    }
    if(leg==2 && probe.nudge<=kNudges)NudgeStep(h,now-probe.since);
    if(now-probe.since<kAwayLegMs[leg])return;
    float dst[3]{};
    if(!back) {
        std::memcpy(probe.home,h+kPosition,12);
        double lo[2],hi[2];
        auto window=ProbeWindow();
        // The offline local OSM verification must cross the 6144 m
        // retention boundary. Keep every other departure unchanged.
        if(globalGround && edits && placeBase.empty()) {
            const auto* source=surface::WorldData(*edits);
            if(source && source->earthOnly && source->local) {
                window=CurrentWindow();
                window.half=(std::min)(window.half,8192.);
            }
        }
        if(!sw::WindowRect(window,lo,hi)){ProbeStop("away: no window");return;}
        dst[0]=static_cast<float>(hi[0]-400.0);dst[2]=static_cast<float>(hi[1]-400.0);
    } else std::memcpy(dst,probe.home,12);
    const double x=dst[0]+origin.x,z=dst[2]+origin.z;
    dst[1]=static_cast<float>(sw::SurfaceY(*edits,origin.y,x,z)-origin.y+0.1);
    Arrive(foci,pinned,x,z);
    if(!WarpHuman(h,dst)){ProbeStop("away: warp failed");return;}
    auto* vel=reinterpret_cast<float*>(h+kHumanVel);
    vel[0]=vel[1]=vel[2]=0;
    Log("SWBATTLE %s to (%.1f,%.1f,%.1f)",kAwayLeg[leg],dst[0],dst[1],dst[2]);
    probe.samples=static_cast<decltype(probe.samples)>(leg+1);probe.since=now;probe.nudgeTicks=0;
}

// Offline autopilot only (tests/autopilot/bigworld_run.py): the place's mission played to its end by its own script. Each
// wave (WinWaves) stands kWinWaveMs, then its foes are given the stock's death (SendMessage 0x1DA480, a GameDamageInfo with the
// forced flag 0x40, as commander.cpp KillLocalPlayer) once a second until none of them is left: the stock counts them and the
// script decides. The soldier is kept at full HP meanwhile. Ends with the mission.
constexpr ULONGLONG kWinWaveMs=20000,kWinHitMs=1000,kWinQuietMs=500;   // a transport's first drop: over 700 ms after its wave
constexpr std::size_t kSendMessage=0x1DA480;
const unsigned char kSendMessageHead[]={0x48,0x89,0x5C,0x24,0x18,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x01,0x48,0x8B,0xF9};
// Explicit offline --battle-hit diagnostic only. A single nonlethal input
// to the game's damage dispatcher; ordinary crossings never write damage.
constexpr unsigned kReturningArea=0x542670;
constexpr unsigned char kReturningAreaHead[]={0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57};
constexpr unsigned kRearOwner=0x108260;
constexpr unsigned char kRearOwnerHead[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x05};
const void* RearBodyOwner(std::uint32_t id) noexcept {
    using Owner=const void*(__fastcall*)(std::uint32_t);
    __try {return reinterpret_cast<Owner>(image+kRearOwner)(id);}
    __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}
std::uint8_t ResolveReturning(const ReturningShot& f,const sw::Origin& datum,bool* handled=nullptr) noexcept;
void RearHitStep() noexcept {
    if(!std::exchange(probe.rearHit,false) || probe.hitTried || !probe.req.hit || probe.req.engage || probe.run!=Run::kStraight ||
       InSession() || !OnlineHostOnly())return;
    auto* const shooter=PlayerHuman();
    if(!shooter || shooter[kDead])return;
    if(!Matches(kReturningArea,kReturningAreaHead,sizeof(kReturningAreaHead)) ||
       !Matches(kRearOwner,kRearOwnerHead,sizeof(kRearOwnerHead))) {
        ProbeStop("battle hit: the native area or body dispatcher differs");
        return;
    }
    // A humanoid root is between the feet. A single ray to its root
    // need not hit any part, and its stock scale function (0x4704B0)
    // requires the individual bodies. Select a live body near a retained
    // enemy's lock point, then let EDF collect its actual sub-hits.
    unsigned present=0,nearby=0,linked=0,owned=0,eligible=0,tagged=0;
    const auto* const world=Holder();
    if(!world)return;
    const auto count=At<std::uint32_t>(world,kBodyCount);
    if(count>kMostBodies)return;
    float best=INFINITY;
    WeakRef target;
    HavokBody chosen{};
    double distance=0.;
    for(std::uint32_t slot=0;slot<count;++slot) {
        const auto* hk=HkBody(world,slot);
        if(!hk)continue;
        HavokBody body{};
        body.id=sw::ActiveBodyId(slot,At<std::uint32_t>(hk,kBodyId),At<std::uint32_t>(hk,kBodyFlags),hk[0x88]!=0);
        if(body.id==sw::kNoBodyId)continue;
        ++present;
        std::memcpy(body.at,hk+kBodyPos,sizeof body.at);
        body.filter=At<std::uint32_t>(hk,0x8C);
        if(!std::isfinite(body.at[0]+body.at[1]+body.at[2]) ||
           std::abs(body.at[1])>=HavokTop() || std::abs(body.at[0]+origin.x-probe.fromX)>12000. ||
           std::abs(body.at[2]+origin.z-probe.fromZ)>12000.)continue;
        ++nearby;
        tagged+=body.id!=slot;
        const auto* owner=RearBodyOwner(body.id);
        if(!owner)continue;
        ++linked;
        const auto it=probe.rear.find(owner);
        if(it==probe.rear.end() || !it->second.original || !objref::ExistsHeld(it->second.object))continue;
        ++owned;
        const auto* o=it->second.object.Obj();
        if(!Readable(o,0x398) || o[kDead] || At<int>(o,kTeam)!=1)continue;
        const float hp=At<float>(o,kHp);
        const double apart=std::hypot(body.at[0]+origin.x-probe.fx,body.at[2]+origin.z-probe.fz);
        if(!(hp>20.f && std::isfinite(hp) && apart>RearThreshold()))continue;
        ++eligible;
        float aim[3];
        const auto* pos=reinterpret_cast<const float*>(o+kPosition);
        if(!edf41c::AimPoint(o,aim) || std::abs(aim[0]-pos[0])+std::abs(aim[2]-pos[2])>100.f)std::memcpy(aim,pos,12);
        const float d=std::hypot(aim[0]-body.at[0],aim[1]-body.at[1],aim[2]-body.at[2]);
        if(!(d<100.f))continue;
        const float score=d+((At<std::uint32_t>(o,0x380)&0x801u) ? 1000.f : 0.f);
        if(score<best && HavokBodyAdded(body.id)) {
            target=it->second.object;chosen=body;distance=apart;best=score;
        }
    }
    if(!objref::Alive(target)) {
        if(!probe.noHitSaid)Log("SWBACK no contact registered=%zu bodies=%u added=%u nearby=%u tagged=%u linked=%u owned=%u eligible=%u",
            probe.rear.size(),count,present,nearby,tagged,linked,owned,eligible);
        probe.noHitSaid=true;
        return;
    }
    auto* const o=target.Obj();
    char cls[64]{},sgo[96]{};
    perfcensus::NameObject(o,cls,sizeof cls,sgo,sizeof sgo);
    const float hp=At<float>(o,kHp),scale=At<float>(o,0x394);
    const auto flags=At<std::uint32_t>(o,0x380);
    ReturningShot shot;
    shot.owner=ObjRef::Of(shooter);shot.team=At<int>(shooter,kTeam);
    shot.x=chosen.at[0]+origin.x;shot.y=chosen.at[1]+origin.y;shot.z=chosen.at[2]+origin.z;
    shot.radius=2.;shot.damage=1.f;shot.real=true;
    // The small contact in ammo_ballistics has no blast, terrain,
    // forced-damage or armour-bypass flags. Resolve it only once.
    probe.hitTried=true;
    BlastWaveNotBlastBegin();
    const auto resultBits=ResolveReturning(shot,origin);
    BlastWaveNotBlastEnd();
    const bool same=objref::Alive(target);
    const float after=same ? At<float>(o,kHp) : 0.f;
    Log("SWBACK hit separation=%.1f before=%.4f after=%.4f same=%d body=%u target=%s sgo=%s multiplier=%.4f flags=0x%X layer=%u "
        "bodies=%u added=%u nearby=%u tagged=%u linked=%u owned=%u eligible=%u result_bits=%u score=%.3f",
        distance,hp,after,same ? 1 : 0,chosen.id,cls,sgo,scale,flags,chosen.filter&31u,
        count,present,nearby,tagged,linked,owned,eligible,static_cast<unsigned>(resultBits),best);
}
void WinStep() {
    auto* const h=PlayerHuman();
    if(InSession()){ProbeStop("win: online");return;}
    if(!Matches(kSendMessage,kSendMessageHead,sizeof kSendMessageHead)){ProbeStop("win: the stock SendMessage is not as read");return;}
    if(h && !h[kDead])Put<float>(h,kHp,At<float>(h,kHpMax));
    BattleScan scan{};
    std::vector<unsigned char*> living;
    scan.window=CurrentWindow();
    scan.living=&living;
    if(!ScanBattle(scan))return;   // the actor lists held by another thread: the next tick
    std::vector<unsigned char*> came,targets;
    decltype(probe.waves)::Arrival over;
    const bool closed=probe.waves.Look(GameMs(),kWinWaveMs,kWinQuietMs,kWinHitMs,living,[](unsigned char* o){return WeakRef{ObjRef::Of(o)};},came,targets,over);
    for(const unsigned char* o:came)probe.waveHp+=At<float>(o,kHp);
    if(closed) {
        Log("SWWIN %swave=%d foes=%zu hp=%.1f allies=%u",over.landed ? "landed " : "",over.wave,over.foes,probe.waveHp,scan.allies);
        probe.waveHp=0;
    }
    if(targets.empty())return;
    for(unsigned char* o:targets) {
        alignas(16) unsigned char gdi[0x90]{};
        alignas(16) float hit[12]{};   // the one hit record: +0 the point, +0x10 (0,1,0,0)
        std::memcpy(hit,o+kPosition,12);
        hit[3]=1.0f;hit[5]=1.0f;
        std::memcpy(gdi+0x30,hit,16);
        Put<int>(gdi,0x24,-1);
        Put<float>(gdi,0x50,At<float>(o,kHpMax)*1000.0f);
        Put<std::uint16_t>(gdi,0x60,0x40);
        Put<void*>(gdi,0x78,hit);
        reinterpret_cast<bool(__fastcall*)(void*,std::uint32_t,void*)>(image+kSendMessage)(o,kMsgDamage,gdi);
    }
    Log("SWWIN hit wave=%d foes=%zu of %zu",probe.waves.n,targets.size(),living.size());
}

// --- the room's origin (docs/re/streamworld-re.md §14) ----------------------------------------------------------------------
// The host's decision (offline too), from the last tick's field: the room told, done here and on every guest at the start of
// their next tick. Only with complete geographic data on a place. Not while a probe other than the straight flight runs.
void DecideShift() noexcept {
    const bool put=std::exchange(playerPut,false);
    if(shiftDue || (!placeBase.empty() && !globalGround) || !WideWorld() || !OnlineHostOnly() || !field.complete || !field.players.any)return;
    if(probe.run!=Run::kIdle && probe.run!=Run::kStraight)return;
    const sw::OriginEpoch now{originEpoch,origin.x,origin.z,battleBlocks};
    const sw::Field f{field.players.Reach(now.x,now.z),field.others,lastRounds,SupportNetBusy(),BlastWavesTravelling()};
    sw::Extent mission;
    const bool hasMission=MissionExtent(mission);
    if(hasMission && !StreamWorldMissionPointsReady())return;
    const bool requested=hasMission ? sw::MissionShiftWanted(field.players,f,now,mission,shiftFrom) : sw::ShiftWanted(f,shiftFrom);
    // Optional observation only. The original 50 s schedule runs to
    // completion even if there are no viable shots. Never issue a
    // firing command, hold a round alive or change the battle clock.
    const bool sync=!hasMission && probe.run==Run::kStraight && probe.req.roundSync && probe.req.engage &&
        probe.stage==3 && !probe.returning && !probe.sync.verified && !probe.sync.epoch && lastRounds>0 &&
        probe.sync.attempts<8 && GameMs()>=probe.sync.retry && GameMs()>=probe.towAt+500 &&
        GameMs()<probe.towAt+47500 && !InSession();
    if(put || f.calls || (!requested && !sync && !sw::ContactPressure(field.actors,now,HavokHalf())) || !StreamWorldShiftReady())return;
    // everything of the game that is in the box stays in it
    struct All { sw::Extent of;double half;bool valid=true; } all{field.players,static_cast<double>(HavokHalf())};
    all.of.Include(field.actors);
    bool known=false;
    const auto roots=StreamWorldEachObject(&all,[](void* c,const float* p) {
        auto& a=*static_cast<All*>(c);
        if(std::fabs(p[0])<=a.half && std::fabs(p[2])<=a.half)a.of.Add(p[0]+origin.x,p[2]+origin.z);
        else a.valid=false;
    },&known);
    const bool travelling=probe.run==Run::kStraight && probe.req.journey;
    const bool exact=!hasMission && sw::limits::Needed(now,all.half,field.players,all.of);
    sw::limits::Contacts contacts;
    if(exact || travelling) {
        if(!known || !roots || !all.valid) {
            if(travelling){ProbeStop("journey: incomplete scene roster");return;}
            if(!noRoomSaidAt || GameMs()-noRoomSaidAt>=60000) {
                noRoomSaidAt=GameMs();
                Log("SWEDGE held scene=%d registered=%u inside=%d",known ? 1 : 0,roots,all.valid ? 1 : 0);
            }
            return;
        }
        contacts.AddActors(all.of);
        for(const auto k:lastGround.actors)contacts.AddTile(k,true);
        for(const auto k:lastHeld)contacts.AddTile(k,false);
        for(const auto& item:reservefloor::residents)contacts.AddTile(item.first,false);
    }
    sw::OriginEpoch next;
    const auto s=exact ? sw::limits::Plan(field.players,contacts.anchors,f,now,shiftFrom,next,field.previousPlayers) :
        sw::DecideBattle({field.players,field.complete,put},f,all.of,now,mission,all.half,shiftFrom,&next);
    const bool observe=sync && s!=sw::Shift::kMove;
    if(s==sw::Shift::kMove || observe) {
        ShiftRound sample;
        WeakRef identity;
        double distance=0.;
        if(exact || travelling || (lastRounds && (observe || next.x!=now.x || next.z!=now.z))) {
            sw::FlightBounds flight;
            flight.Cadence(shellTickSeconds);
            const bool complete=StreamWorldFlightBounds(now,all.half,flight,observe ? &sample : nullptr);
            if(observe && (!complete || !sample.object))return;
            if(exact) {
                // Recheck a proposed movement against both actual body
                // pools, including unowned bodies. Never scan them just
                // because a stationary formation is spread over the map.
                sw::limits::Bodies bodies;
                const bool read=complete && StreamWorldBodyBounds(now,bodies);
                const auto required=contacts.Required(bodies.bounds,flight.completeSweep);
                const bool fit=read && (observe ? sw::limits::Observe(now,required,flight,field.players,f,shiftFrom,next) :
                    sw::limits::Plan(field.players,required,f,now,shiftFrom,next,field.previousPlayers)==sw::Shift::kMove);
                if(!fit) {
                    if(!noRoomSaidAt || GameMs()-noRoomSaidAt>=60000) {
                        noRoomSaidAt=GameMs();
                        Log("SWEDGE held census=%d worlds=%u moving=%u groups=%u fixed=%u shots=%u",
                            read ? 1 : 0,bodies.worlds,bodies.moving,bodies.boxes,bodies.attached,flight.seen);
                    }
                    return;
                }
                if(probe.run==Run::kStraight && probe.req.battle) {
                    Log("SWEDGE epoch=%u roots=%u held=%zu spare=%zu worlds=%u added=%u moving=%u groups=%u fixed=%u shots=%u "
                        "anchor_room=%.4f body_room=%.4f flight_room=%.4f protected=%.4f",next.epoch,roots,lastHeld.size(),
                        reservefloor::residents.size(),bodies.worlds,bodies.added,bodies.moving,bodies.boxes,bodies.attached,flight.seen,
                        all.half-contacts.anchors.Reach(next.x,next.z),all.half-bodies.bounds.Reach(next.x,next.z),
                        all.half-flight.completeSweep.Reach(next.x,next.z),all.half-required.Reach(next.x,next.z));
                }
            } else if(observe && !sw::RoundObservation(all.of,flight,now,all.half,next))return;
            if(observe) {
                identity=ObjRef::Of(sample.object);
                if(!objref::ExistsHeld(identity))return;
                distance=std::hypot(sample.x+now.x-probe.fx,sample.z+now.z-probe.fz);
                if(distance<probe.req.dist-1000.)return;
            }
            const bool safe=complete && (exact ? sw::KeepsIn(flight.completeSweep,next.x,next.z,all.half) :
                sw::ProtectFlight(all.of,field.players,mission,flight,now,all.half,next));
            if(!safe) {
                if(travelling){ProbeStop("journey: missing or unsafe projectile census");return;}
                if(!noRoomSaidAt || GameMs()-noRoomSaidAt>=60000) {
                    noRoomSaidAt=GameMs();
                    Log("SWFLIGHT held complete=%d seen=%u inside=%u",complete ? 1 : 0,flight.seen,flight.inside);
                }
                return;
            }
            if(travelling && !JourneyClearance(now,next,contacts,flight)) {
                ProbeStop("journey: a proposed rebase could strand a registered actor, collision shape or round");
                return;
            }
            if(probe.run==Run::kStraight && (probe.req.battle || travelling)) {
                const double bound=next.battleBlocks ? bigworld::BattleHalf(next.battleBlocks) : all.half;
                Log("SWFLIGHT epoch=%u seen=%u inside=%u margin=%.4f horizon_ms=%.3f",next.epoch,flight.seen,flight.inside,
                    bound-bigworld::kStreamMargin-flight.sweep.Reach(next.x,next.z),flight.seconds*1000.);
            }
        }
        // Reserve on the authority before announcing a move. No object
        // is translated until the next tick, exactly as for a small shift.
        if(next.battleBlocks>battleBlocks && HavokHalf()<bigworld::BattleHalf(next.battleBlocks)) {
            Flush();
            if(!bigworld::GrowBattle(next.battleBlocks)) {
                if(!noRoomSaidAt || GameMs()-noRoomSaidAt>=60000) {
                    noRoomSaidAt=GameMs();
                    Log("SWORIGIN stays: native battle bounds could not grow to %u blocks",next.battleBlocks);
                }
                return;
            }
        }
        if(room.Shift(next) && observe) {
            auto& mark=probe.sync;
            mark.identity=std::move(identity);
            mark.epoch=next.epoch;mark.age=sample.age;mark.life=sample.life;
            mark.x=sample.x+now.x;mark.z=sample.z+now.z;
            ++mark.attempts;
            Log("SWROUND planned epoch=%u attempt=%u elapsed_ms=%llu age=%d life=%d team=%d damage=%.5f speed=%.4f separation=%.3f mode=%u sweep=%.5f",
                mark.epoch,mark.attempts,static_cast<unsigned long long>(GameMs()-probe.towAt),mark.age,mark.life,
                sample.team,sample.damage,sample.speed,distance,sample.mode,sample.sweep);
        }
        return;
    }
    const ULONGLONG ms=GameMs();
    if(s==sw::Shift::kNoRoom && (!noRoomSaidAt || ms-noRoomSaidAt>=60000)) {
        noRoomSaidAt=ms;
        Log("SWORIGIN stays: a player is %.0f m from it, and moving it would leave something outside the box (x %.0f..%.0f z %.0f..%.0f)",
            f.reach,all.of.lo[0],all.of.hi[0],all.of.lo[1],all.of.hi[1]);
    }
}
// A block's or a far tile's leaves where they are under the new origin: the matrix's place and the box umbra culls by.
void MoveLeaves(int slot,double wx,double wz) noexcept {
    Block& b=blocks[slot];
    for(Leaf& l:b.leaves) {
        float world[16],obb[16];
        std::memcpy(world,l.look.world,sizeof world);
        world[12]=static_cast<float>(wx-origin.x);world[14]=static_cast<float>(wz-origin.z);
        const float* const box=l.look.box;
        if(!sw::ObbOf(box,box+4,world,ObbW(),obb))continue;
        std::memcpy(l.look.world,world,sizeof world);
        std::memcpy(l.look.obb,obb,sizeof obb);
        l.look.due=true;
        MarkLooks(b);
    }
}
// The general world shift may keep fixed bodies inside its safety
// border. A pooled heightfield that still fits belongs at its new
// block origin, even when no-one stood there during planning. Never
// move just its mesh and keep a stale collider a whole epoch behind.
bool CheckShiftedGround(Block& b,int& repaired) noexcept {
    unsigned char* const h=Holder();
    std::uint32_t id=0;
    if(!b.resolved || !h || !BodyLive(b.body,h,&id) || id!=b.bodyId)return false;
    const float to[3]={static_cast<float>(sw::BlockOriginX(b.at)-origin.x),
                       b.bodyY,
                       static_cast<float>(sw::BlockOriginZ(b.at)-origin.z)};
    const auto matches=[&]() noexcept {
        const auto* hk=HkBody(h,id);
        if(!hk || At<std::uint32_t>(hk,kBodyId)!=id)return false;
        const auto* p=reinterpret_cast<const float*>(hk+kBodyPos);
        return std::abs(p[0]-to[0])<=.01f && std::abs(p[1]-to[1])<=.01f && std::abs(p[2]-to[2])<=.01f;
    };
    if(matches())return true;
    MoveBody(b.body,h,id,to);
    if(!matches())return false;
    ++repaired;
    return true;
}
void ShiftOrigin() noexcept {
    const double t0=NowMs();
    const sw::OriginEpoch from{originEpoch,origin.x,origin.z,battleBlocks},to=shiftTo;
    shiftDue=false;
    if(from==to)return;
    if(to.battleBlocks && HavokHalf()!=bigworld::BattleHalf(to.battleBlocks)) {
        // A guest joining after an expansion first receives its complete
        // new epoch. Enlarge before moving either live collision world.
        Flush();
        if(!bigworld::GrowBattle(to.battleBlocks)) {
            Refuse("cannot fit the room's battle envelope (%u blocks)",to.battleBlocks);
            PutBackAll("refused");
            return;
        }
    }
    float off[4];
    sw::ShiftOffset(from,to,off);
    unsigned char* const human=PlayerHuman();
    const float* const p=human ? reinterpret_cast<const float*>(human+kPosition) : nullptr;
    const auto world=[&](double* w) {   // the player, and the ground a ray finds under it
        for(int i=0;i<4;++i)w[i]=NAN;
        if(!p)return;
        w[0]=p[0]+origin.x;w[1]=p[1]+origin.y;w[2]=p[2]+origin.z;
        w[3]=GroundY(w[0],w[2],nullptr);
    };
    double before[4],after[4];
    world(before);
    ShiftDone moved;
    moved.observeJourney=probe.run==Run::kStraight && probe.req.journey && !InSession();
    moved.observeMotions=moved.observeJourney || (probe.run==Run::kStraight && probe.req.battle && !InSession());
    const bool observing=moved.observeMotions && probe.req.roundSync && probe.sync.epoch==to.epoch && to.epoch;
    if(observing && objref::ExistsHeld(probe.sync.identity))moved.watched.object=probe.sync.identity.Obj();
    sw::Extent core;
    const bool anchor=MissionExtent(core);
    if((off[0]!=0.0f || off[2]!=0.0f) && !StreamWorldMoveLocal(off,&moved,to,anchor ? &from : nullptr)) {
        Refuse("the room's origin moved to (%.0f, %.0f) and this game's worlds could not be moved with it",to.x,to.z);
        PutBackAll("refused");
        return;
    }
    if(observing) {
        auto& mark=probe.sync;
        const auto& seen=moved.watched;
        const bool same=seen.age>=0 && objref::ExistsHeld(mark.identity) && mark.identity.Is(seen.object);
        const double travelled=same ? std::hypot(seen.x+to.x-mark.x,seen.z+to.z-mark.z) : 0.;
        const bool crossed=same && seen.life==mark.life && seen.age>mark.age && travelled>.01 &&
            moved.flightChecked && !moved.flightOutside && moved.watchedError<=.007813;
        Log("SWROUND applied epoch=%u attempt=%u elapsed_ms=%llu same=%d age=%d life=%d travelled=%.4f "
            "damage=%.5f speed=%.4f projection_mm=%.6f crossed=%d mode=%u sweep=%.5f",to.epoch,mark.attempts,
            static_cast<unsigned long long>(GameMs()-probe.towAt),same ? 1 : 0,seen.age,seen.life,travelled,
            seen.damage,seen.speed,moved.watchedError*1000.,crossed ? 1 : 0,seen.mode,seen.sweep);
        if(crossed) {
            mark.applied=GameMs();mark.age=seen.age;
            mark.x=seen.x+to.x;mark.z=seen.z+to.z;
        } else {
            mark.identity.Reset();mark.epoch=0;mark.retry=GameMs()+1000;
        }
    }
    flushed=true;
    originEpoch=to.epoch;battleBlocks=to.battleBlocks;origin.x=to.x;origin.z=to.z;
    if(!reservefloor::Rebase())Log("SWRESIDENT could not validate an extra physical tile after origin shift");
    navchanges::MoveOrigin(off);   // keep edited areas aligned with the original mesh when it returns
    // The blocks' bodies went with the world; what is drawn is ours. One outside the new box is parked, its props with it; a
    // live one's props are laid again under the new origin.
    const sw::Window w=CurrentWindow();
    int kept=0,parked=0,repaired=0,unresolved=0;
    for(int s=0;s<GroundSlots();++s) {
        Block& b=blocks[s];
        if(!b.live)continue;
        const bool inside=sw::InWindow(w,b.at);
        if(!inside || !CheckShiftedGround(b,repaired)) {
            if(inside)++unresolved;
            Park(s);planSlots[static_cast<std::size_t>(s)]=sw::Slot{};++b.gen;++parked;
            continue;
        }
        MoveLeaves(s,sw::BlockOriginX(b.at),sw::BlockOriginZ(b.at));
        StreamWorldPropsBlockOut(b.at.x,b.at.z);
        StreamWorldPropsBlockIn(b.at.x,b.at.z,origin.x,origin.y,origin.z);
        ++kept;
    }
    for(int n=0;n<surface::kFarTiles;++n) {
        FarSlot& f=farSlots[n];
        if(!f.have)continue;
        for(int k=0;k<sw::kLeaves;++k) {
            f.world[k][12]=static_cast<float>(f.at.x*sw::kBlock-origin.x);f.world[k][14]=static_cast<float>(f.at.z*sw::kBlock-origin.z);
            sw::ObbOf(f.box[k],f.box[k]+4,f.world[k],ObbW(),f.obb[k]);
            if(f.shown[k]) {
                auto& b=blocks[GroundSlots()+n];
                b.leaves[static_cast<std::size_t>(k)].look.Stage(f.box[k],f.world[k],f.obb[k],true);
                MarkLooks(b);
            }
        }
    }
    plugin_net::SetOrigin({room.Key().run,to.epoch,static_cast<std::int32_t>(to.x/sw::kBlock),static_cast<std::int32_t>(to.z/sw::kBlock)});
    SupportNetMoveOrigin(off[0],off[2]);
    AddOffset(probe.place,off);   // the straight probe looks for its tank there, maybe after a shift
    world(after);
    // One that joined late stands at the mission's own start, which may be outside the room's box by now: it is put at the
    // room's origin instead, on the ground there (laid before the next physics step: BeforeStep).
    bool late=false;
    if(p && !PlayerVehicle(human) && (std::fabs(p[0])>w.half-sw::kShiftRoom || std::fabs(p[2])>w.half-sw::kShiftRoom)) {
        double lx=0,lz=0;
        if(anchor)sw::MissionSpawnOffset(core,lx,lz);
        const float at[3]={static_cast<float>(lx),static_cast<float>(sw::SurfaceY(*edits,origin.y,origin.x+lx,origin.z+lz)-origin.y+0.1),
                           static_cast<float>(lz)};
        late=playerPut=WarpHuman(human,at);
        playerMotion=Motion{};
    }
    if(moved.observeMotions && moved.rounds)
        Log("SWSWEEP epoch=%u checked=%u integrated=%u curve=%u special=%u unknown=%u translated=%u duplicates=%u "
            "history_mm=%.6f span_mm=%.6f detached=%u detached_moved=%u shared=%u",to.epoch,moved.flightChecked,moved.historyModes[0],moved.historyModes[1],
            moved.historyModes[2],moved.historyModes[3],moved.historyMoved,moved.repeated,
            moved.historyError*1000.,moved.spanError*1000.,moved.detached,moved.detachedMoved,moved.shared);
    if(moved.observeJourney || to.battleBlocks>bigworld::kBattleInner)
        Log("SWPRECISION epoch=%u blocks=%u moved=%d measured=%u lost=%u native_mm=%.6f projection_mm=%.6f second_out=%u",
            to.epoch,to.battleBlocks,off[0]!=0.f || off[2]!=0.f ? 1 : 0,moved.measured,moved.lost,moved.nativeError*1000.,
            moved.projectedError*1000.,moved.otherOut);
    Log("SWORIGIN epoch=%u from=(%.0f,%.0f) to=(%.0f,%.0f) player=(%.4f,%.4f,%.4f) now=(%.4f,%.4f,%.4f) ray=%.4f ray_now=%.4f blocks=%d parked=%d "
        "objects=%u rounds=%u kept=%u boxes=%u out=%u us=%.0f ms=%.3f late=%d realigned=%d unresolved=%d "
        "flight_checked=%u flight_out=%u flight_mm=%.6f",to.epoch,from.x,from.z,to.x,to.z,before[0],before[1],before[2],after[0],
        after[1],after[2],before[3],after[3],kept,parked,moved.objects,moved.rounds,moved.kept,moved.boxes,moved.out,moved.us,NowMs()-t0,late ? 1 : 0,repaired,unresolved,
        moved.flightChecked,moved.flightOutside,moved.flightError*1000.);
}

void LiveTick() noexcept {
    static std::vector<sw::Focus> foci;
    foci.clear();
    std::set<sw::BlockKey> pinned;
    standing.clear();
    if(unsigned char* const human=PlayerHuman()) {
        const float* p=reinterpret_cast<const float*>(human+kPosition);
        if(std::isfinite(p[0]+p[1]+p[2]))AddMover(foci,pinned,p,playerMotion,playerRadius,sw::kPlayer);
        if(unsigned char* const v=PlayerVehicle(human)) {
            const float* q=reinterpret_cast<const float*>(v+kPosition);
            if(std::isfinite(q[0]+q[1]+q[2]))AddMover(foci,pinned,q,vehicleMotion,(std::max)(playerRadius,512.0),sw::kPlayer);
        } else vehicleMotion=Motion{};
    }
    AddShells(foci);
    FarStep();
    std::set<sw::BlockKey> held;   // the living units' blocks (pinned too for the plan, not for the latency lines)
    AddUnits(foci,held);
    SayStart();
    AddCamera(foci);
    AddHolds(foci);
    // Not under a racetrack's capped pool: that run is to see blocks recycled (the core alone is more than its slots). ProbeStop
    // lays it again.
    if(!placeBase.empty() && static_cast<int>(activeSlots.size())>=GroundSlots() &&
       sw::InWindow(CurrentWindow(),{sw::kCoreLo,sw::kCoreLo}) && sw::InWindow(CurrentWindow(),{sw::kCoreHi,sw::kCoreHi})) {
        sw::AppendCore(foci,held,coreDue ? &standing : nullptr);
        // Due until every one of it is laid: the player's own ring goes first in a frame's slot changes.
        if(coreDue) {
            coreDue=false;
            for(const auto& k:standing)coreDue=coreDue || !KeyLive(k);
        }
    }
    for(const sw::Focus& f:extraFoci)foci.push_back(f);
    extraFoci.clear();
    if(probe.run==Run::kAway)AwayStep(foci,pinned);
    else if(probe.run==Run::kWin)probe.win=true;   // after the tick's lock (StreamWorldTick): a death runs the game's own code
    else if(probe.run==Run::kFly)FlyStep(foci,pinned);
    else if(probe.run==Run::kStraight)StraightStep(foci,pinned);
    else if(probe.run==Run::kFill || probe.run==Run::kHold || probe.run==Run::kDrop || probe.run==Run::kJump || probe.run==Run::kFar)
        HoldStep(foci,pinned);
    else if(probe.run!=Run::kIdle)TankStep(foci,pinned);
    // The plan over the active slots.
    static std::vector<sw::Slot> slots;
    slots.clear();
    if(slots.capacity()<activeSlots.size())slots.reserve(activeSlots.size());
    for(int s:activeSlots)slots.push_back(planSlots[static_cast<std::size_t>(s)]);
    const sw::Window w=CurrentWindow();
    held.insert(pinned.begin(),pinned.end());
    if(!reservefloor::residents.empty() || held.size()>slots.size())reservefloor::Prioritize(foci,lastGround.players,pinned);
    int urgent=0;
    for(const auto& k:standing)if(!ContactLive(k))++urgent;
    const sw::PlanResult r=sw::Plan(foci,slots,held,sw::PlanParams{kMaxOpsPerFrame+urgent,512.0},&w);
    lastFoci.assign(foci.begin(),foci.end());
    lastHeld=std::move(held);
    // Over budget (§7.3): the plan recycled every block no one stands on and no focus needs more, and still some wanted block
    // has no slot. Nothing more is done (no unit is put to sleep): said, with what holds the pool.
    if(!r.unmet.empty()) {
        ++unmetTicks;
        const ULONGLONG ms=GameMs();
        if(!unmetSaidAt || ms-unmetSaidAt>=kUnmetSayMs) {
            unmetSaidAt=ms;
            Log("STREAMWORLD over budget: %zu wanted blocks have no slot (first (%d,%d)); %zu slots, %zu blocks held (the player's %zu, "
                "the living units' %zu), %zu foci; %u ticks so",r.unmet.size(),r.unmet[0].x,r.unmet[0].z,slots.size(),lastHeld.size(),pinned.size(),
                lastUnits,foci.size(),unmetTicks);
        }
    }
    for(const sw::Op& op:r.ops) {
        const int s=activeSlots[static_cast<std::size_t>(op.slot)];
        planSlots[static_cast<std::size_t>(s)]=sw::Slot{true,op.to};
        ++blocks[s].assigned;
        Enqueue(s,op.to,pinned.count(op.to)>0);
    }
    // The worker's builds: the current ones kept for publishing.
    std::vector<Done> got;
    AcquireSRWLockExclusive(&jobLock);
    got.swap(done);
    ReleaseSRWLockExclusive(&jobLock);
    for(Done& d:got) {
        Block& b=blocks[d.slot];
        if(!d.build->ok) {
            if(logs++<kMostLogs)Log("STREAMWORLD slot %d: a build failed (out of memory, or the device %p made no buffer)",d.slot,device.load());
            continue;
        }
        // a far tile's older build is still the better one while its rebuild waits (a crater after another)
        if(d.slot>=GroundSlots()){b.ready=std::move(d.build);b.readyGen=d.gen;continue;}
        if(d.gen!=b.gen)continue;
        if(b.pubGen==d.gen && b.live && b.at==d.build->ground.key)continue;   // laid already (LayStanding)
        b.ready=std::move(d.build);b.readyGen=d.gen;
    }
    if(probe.run==Run::kStraight && probe.req.pressure) {
        try {pressuretest::Requests();} catch(...) {ProbeStop("pressure: contact allocation failed");}
    }
    LayStanding();
    reservefloor::Sweep(false,field.complete);
    // Publish: the block under a focus first (the player's, then the rest by the plan's order), kPublishPerFrame a frame.
    int published=0;
    for(int pass=0;pass<2 && published<kPublishPerFrame;++pass)
        for(int s=0;s<GroundSlots() && published<kPublishPerFrame;++s) {
            Block& b=blocks[s];
            if(!b.ready || b.readyGen!=b.gen)continue;
            if(pass==0 && !pinned.count(b.ready->ground.key))continue;
            const double t0=NowMs();
            const sw::BlockKey from=b.at,to=b.ready->ground.key;
            const bool was=b.live,first=b.publishes==0;
            const double m0=probe.run!=Run::kIdle ? CommittedMb() : 0.0;
            if(Publish(s,*b.ready)) {
                b.pubGen=b.readyGen;++b.publishes;b.pubAt=NowMs();
                ++published;++windowPublishes;
                if(probe.run!=Run::kIdle)++probe.pubs;
                const double ms=NowMs()-t0;
                if(probe.run!=Run::kIdle || logs<kMostLogs) {
                    if(probe.run==Run::kIdle)++logs;
                    // commit / grew: the process's committed MB after it and what the publish itself committed (first=1: the
                    // slot's first publish since the map loaded, its one-time cost)
                    const double m1=probe.run!=Run::kIdle ? CommittedMb() : 0.0;
                    Log("SWPUB slot=%d from=%s(%d,%d) to=(%d,%d) ms=%.3f first=%d commit=%.1f grew=%.2f",s,was ? "" : "parked",from.x,from.z,
                        to.x,to.z,ms,first ? 1 : 0,m1,m1-m0);
                }
            }
            b.ready.reset();
        }
    if(playerMotion.have)FarTick(playerMotion.x,playerMotion.z);
    // A focus's own block: how long from the frame it was first under a focus, not live, to the frame it is (the planner and
    // the worker put it first; the racetrack's verdict bounds this).
    const double now=NowMs();
    for(const sw::BlockKey& k:pinned) {
        if(!KeyLive(k)){entered.emplace(k,now);continue;}
        const auto it=entered.find(k);
        if(it==entered.end())continue;
        if(probe.run!=Run::kIdle || logs<kMostLogs) {
            if(probe.run==Run::kIdle)++logs;
            Log("SWLATE key=(%d,%d) ms=%.1f phase=%s",k.x,k.z,now-it->second,RunName(probe.run));
        }
        entered.erase(it);
    }
    for(auto it=entered.begin();it!=entered.end();) {
        if(pinned.count(it->first)){++it;continue;}
        if(probe.run!=Run::kIdle)Log("SWLATE key=(%d,%d) ms=-1 left=1 phase=%s",it->first.x,it->first.z,RunName(probe.run));
        it=entered.erase(it);
    }
    // Settled: every wanted block live (nothing planned, held back, building or waiting to be published).
    bool settled=r.ops.empty() && r.deferred.empty();
    for(int s=0;s<poolCount && settled;++s) {
        const Block& b=blocks[s];
        const sw::Slot& want=planSlots[static_cast<std::size_t>(s)];
        settled=!(want.used && !(b.live && b.at==want.key && b.pubGen==b.gen));
    }
    int live=0;
    for(const Block& b:blocks)live+=b.live;
    if(!filled && settled) {
        filled=true;
        Log("STREAMWORLD the ring filled: %d blocks live %.1f ms after the player's block (the blocks the foci want: the player's "
            "ring, or a probe's own)",live,now-layAt);
        LogMemory("streamworld laid");
    }
    if(probe.run==Run::kFill && settled) {
        probe.memFilled=CommittedMb();
        Log("SWMEM phase=filled t=%.2f commit=%.1f live=%d pubs=%u",static_cast<double>(GameMs()-probe.since)*0.001,probe.memFilled,live,
            probe.pubs);
        probe.run=Run::kHold;probe.since=GameMs();probe.pubs=0;
    }
}

// --- before each physics step ------------------------------------------------------------------------------------------
// System::update (0x1198DA0) steps the world twice a tick: 0x1199359 before the objects' update (slot 5, 0x119940D) and
// 0x1199479 after it, both calling 0x11AD780 (perf_probe.cpp chains the same two calls at kLast, over these). Whatever moved
// the player or its vehicle since the last step (the objects' update: a ride's end 0x57B187, a respawn, a script's warp; the
// plugin's ticks: sidecar.cpp WarpHuman, the probe), the block it stands on is laid here before the step can let it fall
// (LayStanding: the same path a tick's own jump takes). The plan is the last tick's foci with these on top; a block already
// live costs two reads.
constexpr unsigned kStepCalls[2]={0x1199359,0x1199479},kHavokStep=0x11AD780;
using HavokStepFn=void(__fastcall*)(void*,void*,void*,float);
void BeforeStep() noexcept {
    if(livePhase.load(std::memory_order_acquire)!=2)return;
    AcquireSRWLockExclusive(&lock);
    if(phase==Phase::kLive) {
        // Native object workers may have queued writes since the last
        // physics hook. A dirty spare must flush before editing Havok.
        flushed=false;
        reservefloor::Sweep(false,false);
        standing.clear();
        std::vector<sw::Focus> now;
        const auto stand=[&](const float* p) {
            if(!std::isfinite(p[0]+p[1]+p[2]))return;
            const double wx=p[0]+origin.x,wz=p[2]+origin.z;
            now.push_back(sw::Focus{wx,wz,0.0,reservefloor::residents.empty() ? sw::kFooting : sw::kFooting-1});
            standing.push_back(sw::BlockOf(wx,wz));
        };
        if(unsigned char* const human=PlayerHuman()) {
            stand(reinterpret_cast<const float*>(human+kPosition));
            if(unsigned char* const v=PlayerVehicle(human))stand(reinterpret_cast<const float*>(v+kPosition));
        }
        // What was created, moved or seated since the shared tick (a script's wave, a support drop, a teleport) stands on its
        // block before its first step. The current actors outrank stale prefetch requests from that tick.
        {
            BattleScan scan{};
            scan.window=CurrentWindow();scan.onlyFooting=true;
            ScanBattle(scan);
            if(!scan.footing.AllLive(scan.ground,ContactLive) ||
               std::any_of(standing.begin(),standing.end(),[](const auto& k){return !KeyLive(k);})) {
                // The slow path still pins every currently occupied slot
                // before choosing one to recycle for newly placed actors.
                scan.footing.Materialize(scan.ground);
                std::set<sw::BlockKey> occupied;
                scan.ground.Append(now,occupied,standing);
                if(!reservefloor::residents.empty() || occupied.size()>activeSlots.size())
                    reservefloor::Prioritize(now,scan.ground.players,{});
            }
        }
        int missing=0;
        for(const sw::BlockKey& k:standing)missing+=ContactLive(k) ? 0 : 1;
        if(missing) {
            std::set<sw::BlockKey> keep=lastHeld;
            keep.insert(standing.begin(),standing.end());
            std::vector<sw::Slot> slots;
            for(int s:activeSlots)slots.push_back(planSlots[static_cast<std::size_t>(s)]);
            const sw::Window w=CurrentWindow();
            // the standing blocks rank first (the player's priority, under their focus, nearest 0): `missing` moves are theirs;
            // the rest of the plan waits for the tick. What a slot gives up is chosen against every focus of the last tick.
            now.insert(now.end(),lastFoci.begin(),lastFoci.end());
            const sw::PlanResult r=sw::Plan(now,slots,keep,sw::PlanParams{missing+static_cast<int>(lastHeld.size()),512.0},&w);
            for(const sw::Op& op:r.ops) {
                if(std::find(standing.begin(),standing.end(),op.to)==standing.end())continue;
                const int s=activeSlots[static_cast<std::size_t>(op.slot)];
                planSlots[static_cast<std::size_t>(s)]=sw::Slot{true,op.to};
                ++blocks[s].assigned;
                Enqueue(s,op.to,true);
            }
            flushed=false;
            const unsigned before=syncLays;
            LayStanding();
            stepLays+=syncLays-before;
        }
        standing.clear();
    }
    ReleaseSRWLockExclusive(&lock);
    LandWithoutSeam();
}
template<int I> void __fastcall StepHook(void* context,void* services,void* queue,float dt) {
    BeforeStep();
    reinterpret_cast<HavokStepFn>(image+kHavokStep)(context,services,queue,dt);
}
}  // namespace

// ------------------------------------------------------------------------------------------------------------ the hooks
namespace {
constexpr std::size_t kMostStreamBytes=1u<<20;
constexpr wchar_t kPlacePrefix[]=L"AF_PLACE_";   // pylib/streamworld.py PLACE_PREFIX
std::wstring StreamPath(const std::wstring& dir,const std::wstring& name) { return dir+L"\\Mods\\MAP\\"+name+L".STREAM"; }
std::wstring PackPath(const std::wstring& dir) { return dir+L"\\Mods\\Plugins\\EDF6VehicleCrew.worldhires.bin"; }
std::wstring SurfacePath(const std::wstring& dir) { return dir+L"\\Mods\\Plugins\\EDF6VehicleCrew.worldsurface.bin"; }
// A small file whole, empty when missing, unreadable or past kMostStreamBytes.
std::vector<unsigned char> ReadSmall(const std::wstring& file,std::size_t limit=kMostStreamBytes) {
    std::vector<unsigned char> bytes;
    if(FILE* f=nullptr;!_wfopen_s(&f,file.c_str(),L"rb") && f) {
        if(fseek(f,0,SEEK_END)==0) {
            const long size=ftell(f);
            if(size>0 && static_cast<std::size_t>(size)<=limit && fseek(f,0,SEEK_SET)==0) {
                bytes.resize(static_cast<std::size_t>(size));
                if(fread(bytes.data(),1,bytes.size(),f)!=bytes.size())bytes.clear();
            }
        }
        fclose(f);
    }
    return bytes;
}
// A whole file's Fnv1a64, read in pieces; 1 for a file that cannot be read to its end.
std::uint64_t HashWhole(const std::wstring& file) {
    FILE* f=nullptr;
    if(_wfopen_s(&f,file.c_str(),L"rb") || !f)return 1;
    std::vector<unsigned char> part(std::size_t{1}<<18);
    std::uint64_t v=1469598103934665603ull;
    for(std::size_t n;(n=fread(part.data(),1,part.size(),f))>0;)v=sw::site::Fnv(v,part.data(),n);
    const bool ok=ferror(f)==0;
    fclose(f);
    return ok ? v : 1;
}
// The hi-res pack open for reads by offset; ReadFile with an offset: no shared cursor, never the file whole.
class PackFile {
public:
    explicit PackFile(const std::wstring& path) noexcept
        : h_(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_RANDOM_ACCESS,nullptr)) {
        LARGE_INTEGER n{};
        if(h_!=INVALID_HANDLE_VALUE && GetFileSizeEx(h_,&n))size_=static_cast<std::uint64_t>(n.QuadPart);
    }
    ~PackFile() { if(h_!=INVALID_HANDLE_VALUE)CloseHandle(h_); }
    PackFile(const PackFile&)=delete;
    PackFile& operator=(const PackFile&)=delete;
    bool Open() const noexcept { return h_!=INVALID_HANDLE_VALUE; }
    std::uint64_t Size() const noexcept { return size_; }
    bool Read(std::uint64_t off,std::size_t n,unsigned char* out) const noexcept {
        OVERLAPPED at{};
        at.Offset=static_cast<DWORD>(off);at.OffsetHigh=static_cast<DWORD>(off>>32);
        DWORD got=0;
        return n<=MAXDWORD && ReadFile(h_,out,static_cast<DWORD>(n),&got,&at) && got==n;
    }
private:
    HANDLE h_;
    std::uint64_t size_=0;
};
struct PlaceJob { unsigned load; std::wstring pack,cover; sw::PlaceBinding place; };
DWORD WINAPI PlaceReader(void* p) {
    const std::unique_ptr<PlaceJob> job(static_cast<PlaceJob*>(p));
    sw::site::Loaded got;
    surface::Loaded cover;
    std::shared_ptr<const sw::Terrain> ground;
    const double t0=NowMs();
    try {
        const auto f=std::make_shared<PackFile>(job->pack);
        if(!f->Open())got.why="the real places' heights (Mods\\Plugins\\EDF6VehicleCrew.worldhires.bin) are not installed";
        else got=sw::site::LoadSite([f](std::uint64_t off,std::size_t n,unsigned char* out) { return f->Read(off,n,out); },
                                    f->Size(),job->place,sw::site::OpenImagery(job->pack));
        if(got.terrain) {
            const PackFile c(job->cover);
            if(!c.Open())cover.why="the real places' cover (Mods\\Plugins\\EDF6VehicleCrew.worldsurface.bin) is not installed";
            else cover=surface::Load([&c](std::uint64_t off,std::size_t n,unsigned char* out) { return c.Read(off,n,out); },c.Size(),
                                     job->place.place,job->place.e0,job->place.n0);
            if(cover.surface)ground=std::make_shared<surface::SurfaceTerrain>(got.terrain,cover.surface);
            else got.why=cover.why;
        }
    } catch(...) { ground.reset();got.why="out of memory reading its ground"; }
    const double ms=NowMs()-t0;
    const bool ok=ground!=nullptr;
    bool mine=false;
    AcquireSRWLockExclusive(&lock);
    if(job->load==mapLoads) {
        mine=true;
        globalGround=ok && got.terrain->earth!=nullptr;
        placeGround=ground;placeSurface=ok ? cover.surface : nullptr;placeWhy=got.why;
        placeData=ok ? PlaceData::kReady : PlaceData::kFailed;
    }
    ReleaseSRWLockExclusive(&lock);
    WakeAllConditionVariable(&placeRead);
    if(ok && got.terrain->earth)Log("STREAMWORLD global ETOPO ready, 21600 x 10800, 32 cached chunks, BlueMarble=%d",
                                    got.terrain->imagery && got.terrain->imagery->HasGlobal() ? 1 : 0);
    if(ok)Log("STREAMWORLD place %s: site %s's heights and cover read in %.0f ms (%.1f MB + %.1f MB of the packs)%s",job->place.place,job->place.site,ms,
              static_cast<double>(got.bytes)/1048576.0,static_cast<double>(cover.bytes)/1048576.0,mine ? "" : ", another map is loaded by now: dropped");
    else Log("STREAMWORLD place %s: %s",job->place.place,got.why.c_str());
    return 0;
}

// --- the scripts' map names (a place's -> its base map's) -----------------------------------------------------------------
// AngelScript `void PreloadMap(const string& in map,const string& in weather,int)` 0x1B8800 and `void Map(const string& in map,
// const string& in weather)` 0x1B62A0 (rcx the script's owner, rdx the map's std::wstring, r8 the weather's): both only read it.
constexpr unsigned kAsPreloadMap=0x1B8800,kAsMap=0x1B62A0;
constexpr std::size_t kStolen=5;   // whole instructions of each head, none of them relative
const unsigned char kAsPreloadMapSig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C,0x24,0xE1};
const unsigned char kAsMapSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x60};
using AsMapFn=void(__fastcall*)(void*,const void*,const void*,int);
AsMapFn stockPreloadMap=nullptr,stockMap=nullptr;
std::wstring placeLoading;         // game thread: the place whose PreloadMap runs (StreamWorldPlaceLoading)

std::wstring GameFolder() {
    wchar_t path[MAX_PATH]={};
    const DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
    const std::wstring s(path,n<MAX_PATH ? n : 0);
    const std::size_t cut=s.find_last_of(L"\\/");
    return cut==std::wstring::npos ? std::wstring{} : s.substr(0,cut);
}
// `path` "<folder>/AF_PLACE_X.mac": its base map's path, `place` its upper-case name. Empty: not a place's (or its STREAM is not
// usable, logged: the script's own name goes on, a map that is not there).
std::wstring StreamWorldRedirect(const std::wstring& path,std::wstring& place) {
    const std::size_t cut=path.find_last_of(L"\\/:"),at=cut==std::wstring::npos ? 0 : cut+1,dot=path.find_last_of(L'.');
    if(dot==std::wstring::npos || dot<at)return {};
    std::wstring name=path.substr(at,dot-at);
    for(wchar_t& c:name)c=static_cast<wchar_t>(std::towupper(c));
    if(name.compare(0,std::size(kPlacePrefix)-1,kPlacePrefix)!=0)return {};
    const std::vector<unsigned char> bytes=ReadSmall(StreamPath(GameFolder(),name));
    sw::StreamFile f;
    const char* why="missing or unreadable";
    if(bytes.empty() || !sw::ParseStream(bytes.data(),bytes.size(),f,&why) || f.kind!=sw::kStreamPlace) {
        Log("STREAMWORLD place %ls: its STREAM is %s: the map cannot load",name.c_str(),why);
        return {};
    }
    place=name;
    return path.substr(0,at)+std::wstring(f.place.base,f.place.base+std::strlen(f.place.base))+path.substr(dot);
}
// The stock function with `map` or, a place's, its base map's name in a string of our own (read only by the callee).
void CallWithMap(AsMapFn stock,void* self,const void* map,const void* weather,int arg,bool preload) {
    std::wstring place,base;
    if(Readable(map,edf::wstr::kBytes)) {
        const auto s=static_cast<const unsigned char*>(map);
        const wchar_t* const text=edf::wstr::Data(s);
        const std::uint64_t n=edf::wstr::Size(s);
        if(n && n<1024 && Readable(text,(static_cast<std::size_t>(n)+1)*sizeof(wchar_t)))
            base=StreamWorldRedirect(std::wstring(text,static_cast<std::size_t>(n)),place);
    }
    if(base.empty()){stock(self,map,weather,arg);return;}
    alignas(8) unsigned char mine[edf::wstr::kBytes];
    edf::wstr::Init(mine);
    const wchar_t* const text=base.c_str();
    const std::uint64_t n=base.size(),cap=base.size();   // always past the 7 in place: "app:/Map/..."
    std::memcpy(mine,&text,sizeof text);std::memcpy(mine+edf::wstr::kSize,&n,sizeof n);std::memcpy(mine+edf::wstr::kCapacity,&cap,sizeof cap);
    struct Loading {
        explicit Loading(const std::wstring& p) { placeLoading=p; }
        ~Loading() { placeLoading.clear(); }
    } const loading(preload ? place : std::wstring{});
    Log("STREAMWORLD place %ls: the script's %s is given %ls",place.c_str(),preload ? "PreloadMap" : "Map",base.c_str());
    stock(self,mine,weather,arg);
}
void __fastcall PreloadMapHook(void* self,const void* map,const void* weather,int arg) { CallWithMap(stockPreloadMap,self,map,weather,arg,true); }
void __fastcall MapHook(void* self,const void* map,const void* weather,int arg) { CallWithMap(stockMap,self,map,weather,arg,false); }

// --- a place's navigation mesh --------------------------------------------------------------------------------------------
// 0x18F9A0(const std::wstring* map path, std::wstring* hkt, std::wstring* nvmd, bool large) makes the names of a map's navigation
// files (".navmesh.hkt" / ".navmesh_h.hkt" and their .nvmd). Its only callers: the preload worker (0x190770) and the map's
// placement (0x121470), for the two agent sizes each. On a place they get the place's path (pylib/placenav.py makes the files).
constexpr unsigned kNavNames=0x18F9A0,kNavNameCalls[4]={0x190DFC,0x190EB3,0x122A3D,0x122A90};
// Where the renderer keeps its two threads' ids (threadwatch::kGameThread, kRenderThread): the render thread writes its own as it begins,
// a deferred release asks for the game's.
constexpr unsigned kRenderThreadSays=0x111B8F8,kAsksGameThread=0x111F931;
const unsigned char kRenderThreadSaysSig[]={0x89,0x83,0x28,0x29,0x00,0x00};
const unsigned char kAsksGameThreadSig[]={0x39,0x43,0x28,0x0F,0x85};
const unsigned char kNavNamesSig[]={0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57,0x48,0x8D,0x6C,0x24,0xB9};
using NavNamesFn=void*(__fastcall*)(const void*,void*,void*,bool);
void* __fastcall NavNames(const void* path,void* hkt,void* nvmd,bool large) {
    const auto stock=reinterpret_cast<NavNamesFn>(image+kNavNames);
    std::wstring own;
    if(Readable(path,edf::wstr::kBytes)) {
        const auto s=static_cast<const unsigned char*>(path);
        const std::uint64_t n=edf::wstr::Size(s);
        if(n && n<1024) {
            std::wstring base,place;
            AcquireSRWLockShared(&lock);
            if(!placeBase.empty()){base=placeBase;place=mapName;}
            ReleaseSRWLockShared(&lock);
            sw::PlaceNavigationPath(std::wstring(edf::wstr::Data(s),static_cast<std::size_t>(n)),base,place,own);
        }
    }
    if(own.empty())return stock(path,hkt,nvmd,large);
    alignas(8) unsigned char mine[edf::wstr::kBytes];
    edf::wstr::Init(mine);
    const wchar_t* const text=own.c_str();
    const std::uint64_t n=own.size();   // always past the 7 in place: "app:/Map/..."
    std::memcpy(mine,&text,sizeof text);std::memcpy(mine+edf::wstr::kSize,&n,sizeof n);std::memcpy(mine+edf::wstr::kCapacity,&n,sizeof n);
    Log("STREAMWORLD navigation (%s agents): %ls",large ? "big" : "small",own.c_str());
    return stock(mine,hkt,nvmd,large);
}

// --- a place's base map's plants -----------------------------------------------------------------------------------------
// 0x140570(map piece, visitor) grows what the piece's FMB table 2 says at the heights the map's mapo holds, called for each piece for
// its cards (0x13FFF1) and its trees, bushes and small objects, with bodies (0x13FF5A). Every place runs on the test range's files, and
// the range's ground piece holds 479 trees, 782 bushes, 465 small objects and 157715 cards within 1250 m at the RANGE's heights: on a
// place they stand in the air or in its ground, streets and houses. A place's own woods are its objects (streamworld_props.cpp).
constexpr unsigned kGrowPlants=0x140570,kGrowPlantsCalls[2]={0x13FF5A,0x13FFF1};
const unsigned char kGrowPlantsSig[]={0x48,0x89,0x4C,0x24,0x08,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x83,0xEC,0x78};
using GrowPlantsFn=void(__fastcall*)(void*,void*);
void __fastcall GrowPlants(void* piece,void* visitor) {
    static unsigned said=0;   // the map load the row was said for (map placement: one thread)
    AcquireSRWLockShared(&lock);
    const std::wstring place=placeBase.empty() && !globalGround ? std::wstring{} : mapName;
    const unsigned load=mapLoads;
    ReleaseSRWLockShared(&lock);
    if(place.empty()){reinterpret_cast<GrowPlantsFn>(image+kGrowPlants)(piece,visitor);return;}
    if(said==load)return;
    said=load;
    Log("STREAMWORLD place %ls: its base map's own plants are left out",place.c_str());
}

// --- what the scripts create ------------------------------------------------------------------------------------------------
// 0x1DC870(maker, out point, point, y the ray starts at, under a ceiling) stands what a script creates on what a ray down to y -1000
// finds (from 1 m over the point, a group's from y 1000), false when it finds nothing. Its callers: one made alone (CreatePlayer, CreateFriend, CreateEnemy, CreateVehicle2: left at its
// point then), the route guide, and the groups (CreateEnemyGroup_Area, CreateFriendSquad: 0x1D8B40, which then makes none at all). The
// streamed ground is known everywhere, laid or not: it answers for what the ray misses. The block comes before the first physics step
// (BeforeStep). A group's member on a place stands by the place's data alone, beside a building and never on the roof of one this machine
// happens to have up: every machine of a room makes its own copy of it. The heights of a place are read by a worker since its PreloadMap: waited for, a script creating before they are there.
constexpr unsigned kSpawnGround=0x1DC870,kSpawnGroundCalls[3]={0x1DC4D7,0x1B3997,0x1D8D80},kSpawnMember=0x1D8D80;
const unsigned char kSpawnGroundSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x55,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x8D,0x68,0x98,
                                       0x48,0x81,0xEC,0x40,0x01,0x00,0x00};
using SpawnGroundFn=bool(__fastcall*)(void*,float*,const float*,float,bool);
bool SpawnPlace(void* maker,float* out,const float* at,float from,bool ceiling,bool member) {
    const bool hit=reinterpret_cast<SpawnGroundFn>(image+kSpawnGround)(maker,out,at,from,ceiling);
    if(!std::isfinite(at[0]+at[1]+at[2]))return hit;
    std::shared_ptr<const sw::GroundState> ground;
    std::shared_ptr<const sw::Terrain> base;
    sw::Origin o;
    bool inside=false,place=false,generated=false,earthStart=false;
    AcquireSRWLockExclusive(&lock);
    if(stream && (phase==Phase::kWaiting || phase==Phase::kLive)) {
        const unsigned load=mapLoads;
        const ULONGLONG from0=GetTickCount64();
        while(placeData==PlaceData::kReading && load==mapLoads) {   // the reader wakes it; meanwhile the log says what the load stands at
            if(SleepConditionVariableSRW(&placeRead,&lock,kPlaceSayMs,0))continue;
            Log("STREAMWORLD place %ls: its heights are still being read, %llu s waited by a script's creation at (%.1f, %.1f, %.1f)",mapName.c_str(),
                static_cast<unsigned long long>((GetTickCount64()-from0)/1000),static_cast<double>(at[0]),static_cast<double>(at[1]),static_cast<double>(at[2]));
        }
        sw::Window w=CurrentWindow();
        const bool live=phase==Phase::kLive;
        if(!live){w.origin=sw::Origin{};w.origin.y=mapOriginY;}   // as Lay will have it
        o=w.origin;
        double lo[2],hi[2];
        inside=placeData!=PlaceData::kFailed && sw::WindowRect(w,lo,hi) && at[0]>=lo[0] && at[0]<=hi[0] && at[2]>=lo[1] && at[2]<=hi[1];
        if(inside && PlacedAt(at[0]+o.x,at[2]+o.z))inside=false;
        place=!placeBase.empty() || globalGround;
        earthStart=!live && globalGround && placeBase.empty() && !ceiling && !member;
        generated=landscape && !landscape->Inside(at[0]+o.x,at[2]+o.z);
        if(live)ground=edits;
        else base=placeGround;
    }
    ReleaseSRWLockExclusive(&lock);
    if(!inside)return hit;
    if(!ground) {   // not laid yet: no crater of this mission's either
        auto fresh=std::make_shared<sw::GroundState>();
        fresh->SetBase(base);
        ground=std::move(fresh);
    }
    double x=at[0]+o.x,z=at[2]+o.z;
    // A free geographic origin can put the range's authored player point
    // through an actual building. Clear that footprint before the first
    // physics step, while the visible props are still loading.
    const bool byData=earthStart || (member && (place || generated));
    const bool cleared=byData && StreamWorldPropsOpenGround(x,z,x,z);
    const sw::SpawnPut put=sw::SpawnOn(hit && !byData,static_cast<double>(out[1]),sw::SurfaceY(*ground,o.y,x,z)-o.y);
    if(!put.ours)return hit;
    out[0]=static_cast<float>(x-o.x);out[1]=static_cast<float>(put.y);out[2]=static_cast<float>(z-o.z);out[3]=1.0f;
    const unsigned n=++spawnsPut;
    if(earthStart && n<=4)Log("STREAMWORLD Earth spawn cleared=%d x=%.4f z=%.4f surface=%.4f y=%.4f",
                              cleared ? 1 : 0,x,z,put.y+o.y-sw::kSpawnLift,put.y+o.y);
    if(n<=4)Log("STREAMWORLD spawn: (%.1f, %.1f, %.1f) %s: put on the streamed ground, y %.3f",static_cast<double>(at[0]),static_cast<double>(at[1]),
                static_cast<double>(at[2]),earthStart ? "uses the geographic spawn clearance" : byData ? "is a group's, by the place's data" :
                hit ? "stands on something under it" : "has no ground laid under it",put.y);
    return true;
}
bool __fastcall SpawnGround(void* maker,float* out,const float* at,float from,bool ceiling) { return SpawnPlace(maker,out,at,from,ceiling,false); }
bool __fastcall SpawnMember(void* maker,float* out,const float* at,float from,bool ceiling) { return SpawnPlace(maker,out,at,from,ceiling,true); }

// `rva`'s first kStolen bytes run in a page of ours that jumps back past them (*stock), the head jumps to `hook`.
// AngelScript ObjectGroup CreateEnemyGroup(string,float,string,int,float,bool).
// The native method receives the result storage after self. Only the audited
// Odaiba drone groups change. Every peer executes the same mission script.
using GroupFn=void*(__fastcall*)(void*,void*,const void*,float,const void*,int,float,bool);
GroupFn stockGroup=nullptr;
constexpr unsigned groupRva=0x1AD460;
constexpr unsigned char groupHead[]={0x40,0x55,0x53,0x56,0x57,0x48,0x8D,0xAC,0x24,0x78,0xFF,0xFF,0xFF,0x48,0x81,0xEC,0x88,0x01,0,0};
void* __fastcall CampaignGroup(void* self,void* out,const void* site,float radius,const void* resource,int count,float level,bool attack){
    const auto orders=campaign::CurrentOrders();
    if(orders.token && orders.dronePercent==50 && count>0 && Readable(resource,edf::wstr::kBytes)){
        auto* s=static_cast<const unsigned char*>(resource);
        constexpr wchar_t drone[]=L"app:/object/e507_goldufo.sgo";
        const auto* path=edf::wstr::Data(s);
        if(edf::wstr::Size(s)==std::size(drone)-1 && Readable(path,sizeof(drone)) && !_wcsicmp(path,drone)){
            Log("CAMPAIGN Odaiba drone group %d -> %d",count,campaign::ReducedWave(count));
            count=campaign::ReducedWave(count);
        }
    }
    return stockGroup(self,out,site,radius,resource,count,level,attack);
}
template<class Fn>
bool HookHead(unsigned rva,const unsigned char* sig,std::size_t size,void* hook,Fn* stock) noexcept {
    if(!Matches(rva,sig,size))return false;
    unsigned char code[kStolen+14];
    std::memcpy(code,sig,kStolen);
    code[kStolen]=0xFF;code[kStolen+1]=0x25;std::memset(code+kStolen+2,0,4);   // jmp [rip]
    const auto back=reinterpret_cast<std::uint64_t>(image+rva+kStolen);
    std::memcpy(code+kStolen+6,&back,8);
    void* const run=edf::AllocateNearCode(image+rva,code,sizeof code);
    void* const thunk=run ? edf::AllocateNearThunk(image+rva,hook) : nullptr;
    if(!thunk)return false;
    *stock=reinterpret_cast<Fn>(run);
    return edf::RedirectToThunk(image+rva,sig,kStolen,thunk,edf::Branch::kJump);
}
}  // namespace

// A free-coordinate mission still contains the original range's RMPA.
// The three single-object constructors copy that matrix directly. Rebase
// only their scratch translation and keep the authored clearance. This
// runs before the constructor registers a body or fires its first event.
void StreamWorldSeatCreation(float* pose,unsigned kind,std::uint64_t cellOrigin) noexcept {
    if(!pose || !kind || !Cfg().earthRange || !livePhase.load(std::memory_order_acquire) || InSession() ||
       !std::isfinite(pose[12]) || !std::isfinite(pose[13]) || !std::isfinite(pose[14]))return;
    sw::Origin o;
    std::shared_ptr<const sw::GroundState> ground;
    std::shared_ptr<const sw::Terrain> base;
    AcquireSRWLockShared(&lock);
    const bool live=phase==Phase::kLive;
    if(stream && globalGround && placeBase.empty() && placeGround && !landscape &&
       (live || phase==Phase::kWaiting) && mapName==L"AF_STREAM_RANGE") {
        auto w=CurrentWindow();
        if(!live){w.origin=sw::Origin{};w.origin.y=mapOriginY;}
        double lo[2],hi[2];
        if(cellOrigin==sw::point::Origin(w.origin.x,w.origin.z) && sw::WindowRect(w,lo,hi) &&
           pose[12]>=lo[0] && pose[12]<=hi[0] && pose[14]>=lo[1] && pose[14]<=hi[1]) {
            o=w.origin;
            if(live)ground=edits;
            else base=placeGround;
        }
    }
    ReleaseSRWLockShared(&lock);
    if(!ground && !base)return;
    try {
        sw::GroundState initial;
        if(base)initial.SetBase(base);
        const double authored=pose[13],wx=double(pose[12])+o.x,wz=double(pose[14])+o.z;
        double x=wx,z=wz;
        const bool cleared=StreamWorldPropsOpenGround(wx,wz,x,z);
        const auto before=sw::site::Earth::Failures();
        const double h=sw::SurfaceY(ground ? *ground : initial,o.y,x,z);
        if(before!=sw::site::Earth::Failures() || !sw::point::Seat(pose,x-o.x,z-o.z,h-o.y)) {
            Log("SWSEAT refused kind=%u x=%.3f z=%.3f",kind,wx,wz);
            return;
        }
        const unsigned n=++seatedActors;
        if(n<=64 || (n&511)==0)
            Log("SWSEAT placed=%u kind=%u live=%u cleared=%u x=%.4f z=%.4f offset=%.5f ground=%.5f world_y=%.5f",
                n,kind,unsigned(live),unsigned(cleared),x,z,authored,h,double(pose[13])+o.y);
    } catch(...) {Log("SWSEAT refused kind=%u sample failed",kind);}
}

std::wstring StreamWorldPlaceLoading() { return placeLoading; }

std::shared_ptr<const streamworld::site::SiteTerrain> StreamWorldEarthLoading() noexcept {
    AcquireSRWLockShared(&lock);
    auto result=globalGround ? std::dynamic_pointer_cast<const sw::site::SiteTerrain>(placeGround) : nullptr;
    if(globalGround && !result) {
        const auto* covered=dynamic_cast<const surface::SurfaceTerrain*>(placeGround.get());
        if(covered && covered->Site())result=std::shared_ptr<const sw::site::SiteTerrain>(placeGround,covered->Site());
    }
    ReleaseSRWLockShared(&lock);
    return result && result->earthOnly ? result : nullptr;
}

std::shared_ptr<const streamworld::fringe::Landscape> StreamWorldFringeLoading() noexcept {
    AcquireSRWLockShared(&lock);
    auto result=landscape;
    ReleaseSRWLockShared(&lock);
    return result;
}
bool StreamWorldKeepsPlacedTerrain() noexcept {
    AcquireSRWLockShared(&lock);
    const bool result=footprint.Original() && landscape;
    ReleaseSRWLockShared(&lock);
    return result;
}
bool StreamWorldPlacedAt(double wx,double wz) noexcept {
    if(!livePhase.load(std::memory_order_acquire))return false;
    AcquireSRWLockShared(&lock);
    const bool result=PlacedAt(wx,wz);
    ReleaseSRWLockShared(&lock);
    return result;
}
bool StreamWorldParkedBody(std::uint32_t body) noexcept {
    if(!livePhase.load(std::memory_order_acquire) || body==kNoParkedBody)return false;
    for(const auto& id:parkedBody)if(id.load(std::memory_order_acquire)==body)return true;
    return false;
}
bool StreamWorldRouteReady(const float* local,bool* blockReady) noexcept {
    if(blockReady)*blockReady=false;
    if(!local || !std::isfinite(local[0]+local[2]) || !livePhase.load(std::memory_order_acquire))return true;
    AcquireSRWLockShared(&lock);
    const auto w=CurrentWindow();
    const double wx=local[0]+w.origin.x,wz=local[2]+w.origin.z;
    const bool native=PlacedAt(wx,wz);
    bool ready=true;
    if(!native && std::fabs(local[0])<=w.half && std::fabs(local[2])<=w.half) {
        const auto k=sw::BlockOf(wx,wz);
        if(sw::InWindow(w,k)) {
            ready=phase==Phase::kLive && ContactLive(k);
            if(blockReady)*blockReady=ready;
        }
    }
    ReleaseSRWLockShared(&lock);
    return ready;
}
bool StreamWorldNativeRoute(const float* local) noexcept {
    if(!livePhase.load(std::memory_order_acquire))return true;
    if(!local || !std::isfinite(local[0]+local[2]))return false;
    AcquireSRWLockShared(&lock);
    // The native navmesh is in the original mission's coordinates. A
    // converted surface retains its navmesh, including the large apron.
    const bool anchored=origin.x==0. && origin.z==0.;
    const double x=local[0],z=local[2];
    const bool result=anchored && streamnav::BakedAt(x,z) && (!landscape || landscape->Inside(x,z));
    ReleaseSRWLockShared(&lock);
    return result;
}
bool StreamWorldForecastHeight(float localX,float localZ,float& currentY) noexcept {
    if(livePhase.load(std::memory_order_acquire)!=2 || !std::isfinite(localX+localZ) ||
       std::fabs(localX)>1.e6f || std::fabs(localZ)>1.e6f || !TryAcquireSRWLockShared(&lock))return false;
    const double x=localX+origin.x,z=localZ+origin.z,datum=origin.y;
    const bool available=phase==Phase::kLive && !PlacedAt(x,z) &&
        (placeBase.empty() || sw::InWindow(CurrentWindow(),sw::BlockOf(x,z)));
    const auto terrain=edits;
    ReleaseSRWLockShared(&lock);
    if(!available || !terrain)return false;
    const double elevation=sw::SurfaceY(*terrain,datum,x,z)-datum;
    if(!std::isfinite(elevation))return false;
    currentY=static_cast<float>(elevation);return true;
}
bool StreamWorldSurfaceAt(float localX,float localZ,float& currentY,float& baseY,int& material) noexcept {
    if(livePhase.load(std::memory_order_acquire)!=2 || !std::isfinite(localX+localZ) ||
       std::fabs(localX)>1.e6f || std::fabs(localZ)>1.e6f || !TryAcquireSRWLockShared(&lock))return false;
    const double x=localX+origin.x,z=localZ+origin.z,datum=origin.y;
    const bool live=phase==Phase::kLive && !PlacedAt(x,z) && LiveAt(x,z);
    const auto terrain=edits;
    const auto outer=landscape;
    const auto cover=placeSurface;
    ReleaseSRWLockShared(&lock);
    if(!live || !terrain)return false;
    const double surfaceY=sw::SurfaceY(*terrain,datum,x,z)-datum;
    const double original=terrain->Base(x,z)-datum;
    if(!std::isfinite(surfaceY+original))return false;
    currentY=static_cast<float>(surfaceY);baseY=static_cast<float>(original);
    material=plume::kSoil;
    if(outer) {
        using M=sw::fringe::Material;
        switch(outer->Paint(x,z,original+datum).material) {
        case M::Water: material=plume::kWater;break;
        case M::Asphalt: material=plume::kPaving;break;
        case M::Bare: material=outer->Data().kind==sw::fringe::Kind::Coast ? plume::kSand : plume::kRock;break;
        case M::Grass:case M::Forest:case M::Scrub:case M::Crops:material=plume::kGrass;break;
        default:break;
        }
    } else if(cover || dynamic_cast<const sw::site::SiteTerrain*>(terrain->BaseTerrain().get())) {
        int kind=surface::kGrass;std::uint8_t tint[3]{};
        if(cover && surface::InAtlas(x,z))surface::FarLook(cover.get(),x,z,surface::kFarNode,&kind,tint,
                                                           surface::WorldData(*terrain),false);
        else surface::WorldLook(*terrain,cover.get(),x,z,original+datum,&kind,tint);
        if(kind==surface::kWater)material=plume::kWater;
        else if(kind==surface::kAsphalt || kind==surface::kPaint)material=plume::kPaving;
        else if(kind==surface::kGrass || kind==surface::kTree || kind==surface::kCrop)material=plume::kGrass;
        else if(kind==surface::kSnow)material=plume::kIce;
    }
    return true;
}

bool StreamWorldStreams() noexcept {
    AcquireSRWLockShared(&lock);
    const bool on=stream && installed && Cfg().enabled;
    ReleaseSRWLockShared(&lock);
    return on;
}

double StreamWorldBaseGround(double x,double z) noexcept { return edits->Base(x,z); }
windground::Result windground::StreamFloor(double x,double z,Cell& out) noexcept {
    if(!TryAcquireSRWLockShared(&lock))return Result::busy;
    const bool live=phase==Phase::kLive;
    const auto terrain=edits;
    const auto cover=placeSurface;
    const auto outer=landscape;
    const double datum=origin.y;
    ReleaseSRWLockShared(&lock);
    if(!live || !terrain)return Result::busy;
    if(outer && std::isfinite(x+z)) {
        const double height=terrain->Base(x,z);
        const auto c=outer->Paint(x,z,height);
        using M=sw::fringe::Material;
        const float rough=c.water ? .012f : c.road ? .08f : c.material==M::Forest ? .91f :
                          c.material==M::Yard ? .77f : c.material==M::Scrub ? .65f : c.material==M::Bare ? .19f : .46f;
        out={static_cast<float>((c.water ? (std::max)(height,outer->Sea()) : height)-datum),rough,true};
        return Result::found;
    }
    return StreamCell(*terrain,cover.get(),datum,x,z,out);
}
bool StreamWorldAboard(const unsigned char* human) noexcept { return PlayerVehicle(human)!=nullptr; }
const std::vector<StreamBody>& StreamWorldBodies() noexcept { return bodiesNow; }

bool StreamWorldIsPlace(const wchar_t* name) noexcept { return std::wcsncmp(name,kPlacePrefix,std::size(kPlacePrefix)-1)==0; }

void StreamWorldObjectsBad() noexcept {
    AcquireSRWLockExclusive(&lock);
    if(streamHash)streamHash=~streamHash;
    ReleaseSRWLockExclusive(&lock);
}

std::uint64_t StreamWorldDataFingerprint(const wchar_t* dir) {
    std::map<std::wstring,std::uint64_t> files;
    const std::wstring folder=std::wstring(dir)+L"\\Mods\\MAP\\";
    for(const wchar_t* pattern:{L"*.STREAM",L"*.FRINGE",L"*.PROPS",L"*.PACKS"}) {   // the grounds, the objects on them, their packs' lists
        WIN32_FIND_DATAW fd{};
        const HANDLE h=FindFirstFileW((folder+pattern).c_str(),&fd);
        if(h==INVALID_HANDLE_VALUE)continue;
        do {
            if(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)continue;
            std::wstring name=fd.cFileName;
            for(wchar_t& c:name)c=static_cast<wchar_t>(std::towupper(c));
            std::uint64_t hash=HashWhole(folder+fd.cFileName);
            std::vector<sw::packs::File> packs;                     // the listed packs' bytes are checked when their place loads
            if(name.size()>6 && name.compare(name.size()-6,6,L".PACKS")==0 && sw::packs::ReadList(folder+fd.cFileName,packs)) {
                for(const sw::packs::File& p:packs) {
                    WIN32_FILE_ATTRIBUTE_DATA a{};
                    const bool there=GetFileAttributesExW((folder+std::wstring(p.name.begin(),p.name.end())).c_str(),GetFileExInfoStandard,&a)!=0;
                    const std::uint64_t size=there ? static_cast<std::uint64_t>(a.nFileSizeHigh)<<32|a.nFileSizeLow : ~0ull;
                    hash=sw::site::Fnv(hash,&size,8);
                }
            }
            files[name]=hash;
        } while(FindNextFileW(h,&fd));
        FindClose(h);
    }
    std::uint64_t pack=0;
    const PackFile f(PackPath(dir));
    if(f.Open() && !sw::site::PackFingerprint([&f](std::uint64_t off,std::size_t n,unsigned char* out) { return f.Read(off,n,out); },f.Size(),&pack)) {
        pack=1;
        Log("STREAMWORLD the real places' height pack cannot be read: no place's ground loads");
    }
    std::uint64_t cover=0;
    const PackFile c(SurfacePath(dir));
    if(c.Open() && !surface::PackFingerprint([&c](std::uint64_t off,std::size_t n,unsigned char* out) { return c.Read(off,n,out); },c.Size(),&cover)) {
        cover=1;
        Log("STREAMWORLD the real places' cover pack cannot be read: no place's ground loads");
    }
    if(files.empty() && !f.Open() && !c.Open())return 0;
    std::uint64_t v=1469598103934665603ull;
    for(const auto& e:files) {
        v=sw::site::Fnv(v,e.first.data(),e.first.size()*sizeof(wchar_t));
        v=sw::site::Fnv(v,&e.second,8);
    }
    v=sw::site::Fnv(v,&pack,8);
    v=sw::site::Fnv(v,&cover,8);
    // A peer unable to reserve the same resident area must not enter.
    v=sw::site::Fnv(v,&sw::net::kEnvelopeFormat,sizeof(sw::net::kEnvelopeFormat));
    return v ? v : 1;
}

void StreamWorldMapLoading(const wchar_t* dir,const wchar_t* name) noexcept {
    if(!dir || !name)return;
    try {
        const std::wstring file=StreamPath(dir,name);
        std::vector<unsigned char> bytes=ReadSmall(file);
        std::shared_ptr<const sw::StreamFile> next;
        sw::PlaceBinding place;
        bool isPlace=false;
        std::shared_ptr<const sw::fringe::Landscape> outer;
        sw::manifest::Metadata meta{};
        const auto side=std::wstring(dir)+L"\\Mods\\MAP\\"+name+L".FRINGE";
        std::uint64_t hash=0;
        const char* why="";
        if(!bytes.empty()) {
            auto parsed=std::make_shared<sw::StreamFile>();
            std::uint64_t expected=0;
            const bool bound=sw::manifest::Binding(bytes,expected);
            bool ok=sw::ParseStream(bytes.data(),bytes.size()-(bound ? 16u : 0u),*parsed,&why);
            hash=terraindig::Fnv1a64(bytes.data(),bytes.size());
            if(ok && parsed->count==sw::kFleetPoolSlots &&
               (!bound || sw::manifest::Identifier(name)!=sw::manifest::Identifier(L"AF_STEELTIDE"))) {
                ok=false;why="this mission does not own the extended ordnance pool";
            }
            if(ok && bound) {
                sw::fringe::Profile region;
                const auto data=ReadSmall(side,sw::manifest::kLimit);
                if(!sw::manifest::Parse(data,name,&expected,meta,region)) {
                    ok=false;why="missing, damaged or mismatched mission footprint";
                } else {
                    outer=std::make_shared<sw::fringe::Landscape>(std::move(region));
                    if(!outer->Valid()) {ok=false;why="invalid surface or outline";}
                    else if(!atlasReady)Log("STREAMWORLD %ls: private atlas hook unavailable",name);
                    // The bound trailer commits to every elevation and
                    // the shared building layout. Also verify its file.
                    if(ok && meta.objects) {
                        const auto plan=ReadSmall(std::wstring(dir)+L"\\Mods\\MAP\\AF_FRINGE.PROPS",16u<<20);
                        if(plan.empty() || terraindig::Fnv1a64(plan.data(),plan.size())!=meta.objects) {
                            // Preserve the floor even with a missing prop
                            // pack. Never admit this layout to the same room.
                            hash=~hash;
                            Log("STREAMWORLD %ls: building plan differs from the installed terrain",name);
                        }
                    }
                }
            } else if(ok && parsed->kind==sw::kStreamPool && GetFileAttributesW(side.c_str())!=INVALID_FILE_ATTRIBUTES) {
                ok=false;why="conversion present without its pool binding";
            }
            if(ok && parsed->kind==sw::kStreamPlace) {   // its pool is its base map's; the room's hash is both files'
                isPlace=true;place=parsed->place;
                const std::wstring base(place.base,place.base+std::strlen(place.base));
                const std::vector<unsigned char> pool=ReadSmall(StreamPath(dir,base));
                *parsed=sw::StreamFile{};
                why="its base map's STREAM is missing";
                ok=!pool.empty() && sw::ParseStream(pool.data(),pool.size(),*parsed,&why) && parsed->kind==sw::kStreamPool;
                hash=sw::site::Fnv(hash,pool.data(),pool.size());
            }
            if(ok)next=std::move(parsed);
            else {outer.reset();meta={};}
        } else if(GetFileAttributesW(side.c_str())!=INVALID_FILE_ATTRIBUTES) {
            sw::fringe::Profile region;
            if(sw::manifest::Parse(ReadSmall(side,sw::manifest::kLimit),name,nullptr,meta,region))
                Log("STREAMWORLD underground %ls: original cave collision, navigation and volumes",name);
            else Log("STREAMWORLD %ls: incomplete conversion; original map only",name);
        }
        std::shared_ptr<const sw::site::SiteTerrain> globe;
        std::shared_ptr<const sw::Terrain> geographic;
        double globeY=0;
        if(next && !isPlace && !outer && !std::wcscmp(name,L"AF_STREAM_RANGE") &&
           Cfg().enabled && Cfg().earthRange && !InSession()) {
            const auto pack=std::make_shared<PackFile>(PackPath(dir));
            const double lat=Cfg().earthLatitude,lon=Cfg().earthLongitude;
            const auto dem=sw::site::OpenWorldDem(PackPath(dir));
            const auto local=surface::OpenEarthLocal(std::wstring(dir)+L"\\Mods\\MAP\\AF_PLACE_EARTHLOCAL.EDWS",lat,lon,dem.get());
            if(pack->Open())globe=sw::site::EarthRange([pack](std::uint64_t off,std::size_t n,unsigned char* dst){
                return pack->Read(off,n,dst);
            },pack->Size(),lat,lon,globeY,sw::site::OpenImagery(PackPath(dir)),dem,local);
            if(globe) {
                hash=sw::site::Fnv(sw::site::Fnv(hash,&lat,sizeof lat),&lon,sizeof lon);
                Log("STREAMWORLD Earth range lat=%.6f lon=%.6f ground=%.3f BlueMarble=%d decoded=%u",lat,lon,globeY,
                    globe->imagery && globe->imagery->HasGlobal() ? 1 : 0,globe->imagery ? globe->imagery->Decoded() : 0);
                sw::site::LogWorldDem(*globe,lat,lon,globeY,Log);
                geographic=globe;
                if(globe->local) {
                    geographic=std::make_shared<surface::SurfaceTerrain>(globe,globe->local);
                    hash=sw::site::Fnv(hash,&globe->local->hash,sizeof(globe->local->hash));
                    Log("STREAMWORLD OSM roads=%u wet=%u hash=%016llX",globe->local->localRoads,globe->local->localWet,
                        static_cast<unsigned long long>(globe->local->hash));
                }
                const bool hasCover=globe->imagery && globe->imagery->HasWorldCover();
                const int rawClass=hasCover ? globe->imagery->WorldClass(lat,lon,true) : -1;
                int resolved=-1;
                std::uint8_t rgb[3]{};
                surface::WorldLook(globe.get(),nullptr,0.,0.,globeY,&resolved,rgb,false);
                Log("STREAMWORLD WorldCover ready=%d class=%d lat=%.6f lon=%.6f resolved=%d rgb=(%u,%u,%u)",
                    hasCover ? 1 : 0,rawClass,lat,lon,resolved,unsigned(rgb[0]),unsigned(rgb[1]),unsigned(rgb[2]));
            } else Log("STREAMWORLD Earth range unavailable: check coordinates and WORLDHIRES, keeping range");
        }
        auto routing=next && !globe ? streamnav::LoadDomain(dir,name,&ReadSmall) : nullptr;
        if(routing)Log("STREAMWORLD navigation domain %ls x=%.1f..%.1f z=%.1f..%.1f",name,
                       routing->Min(0),routing->Max(0),routing->Min(1),routing->Max(1));
        else if(next)Log("STREAMWORLD navigation domain %ls: no usable graph, physical routes",name);
        std::unique_ptr<PlaceJob> job;
        if(next && isPlace)job=std::make_unique<PlaceJob>(PlaceJob{0,PackPath(dir),SurfacePath(dir),place});
        AcquireSRWLockExclusive(&lock);
        stream=next;
        streamnav::SetDomain(std::move(routing));
        footprint=meta;
        landscape=outer;
        StreamWorldClearPlaced();
        poolCount=next ? static_cast<int>(next->count) : 0;
        if(next)hash=sw::site::Fnv(hash,&sw::net::kEnvelopeFormat,sizeof(sw::net::kEnvelopeFormat));
        streamHash=next ? hash : 0;
        mapName=name;
        placeBase=next && isPlace ? std::wstring(place.base,place.base+std::strlen(place.base)) : std::wstring{};
        mapOriginY=next && isPlace ? place.originY : outer ? 0. : sw::kRangeOriginY;
        globalGround=false;placeGround=outer;placeSurface.reset();placeWhy.clear();
        if(globe) {globalGround=true;placeGround=geographic;mapOriginY=globeY;}
        placeData=job ? PlaceData::kReading : PlaceData::kNone;
        const unsigned load=++mapLoads;
        spawnsPut=0;seatedActors=0;
        for(auto& p:poolFmex)p=nullptr;
        // The mission's reset may run before or after the preload: either one arms the lay (the previous scene's blocks were
        // parked by StreamWorldSceneOver before its pieces went).
        if(phase!=Phase::kLive) {
            const bool on=installed && next && Cfg().enabled;
            phase=on ? Phase::kWaiting : Phase::kOff;
            livePhase=on ? 1 : 0;
            waitingSince=0;
        }
        ReleaseSRWLockExclusive(&lock);
        WakeAllConditionVariable(&placeRead);
        if(job) {
            job->load=load;
            const HANDLE t=threadwatch::MakeWorker(threadwatch::watch,threadwatch::kPlace,&PlaceReader,job.get());
            if(t){job.release();CloseHandle(t);}
            else {
                AcquireSRWLockExclusive(&lock);
                if(load==mapLoads){placeData=PlaceData::kFailed;placeWhy="no thread to read its heights";}
                ReleaseSRWLockExclusive(&lock);
                WakeAllConditionVariable(&placeRead);
            }
        }
        if(outer)Log("STREAMWORLD footprint %ls kind=%u full=%d region=(%.1f,%.1f,%.1f,%.1f) samples=%ux%u mask=%zu",
            name,meta.kind,meta.full ? 1 : 0,meta.x0,meta.z0,meta.x1,meta.z1,outer->Data().cols,outer->Data().rows,outer->Data().mask.size());
        if(next)Log("STREAMWORLD map %ls: %ls, %u blocks (%u in the ring)%s%s, room data %016llX%s",name,file.c_str(),next->count,next->ring,
                    isPlace ? ", a real place on site " : "",isPlace ? place.site : "",static_cast<unsigned long long>(hash),
                    Cfg().enabled ? "" : "; plugin disabled: not streamed");
        else if(!bytes.empty())Log("STREAMWORLD map %ls: %ls unusable (%s): not streamed",name,file.c_str(),why);
        else Log("STREAMWORLD map %ls: no %ls.STREAM: not streamed",name,name);
    } catch(...) { Log("STREAMWORLD map %ls: out of memory reading its STREAM",name); }
}

std::shared_ptr<const void> StreamPoolIdentity(const float* world) noexcept {
    std::shared_ptr<const void> owner;
    if(!world || !Readable(world,64))return owner;
    AcquireSRWLockShared(&lock);
    if(stream)for(const auto& slot:stream->slots) {
        const auto* p=slot.park;
        if(std::abs(world[12]-p[0])<.05f && std::abs(world[13]-p[1])<.05f && std::abs(world[14]-p[2])<.05f) {
            owner=stream;break;
        }
    }
    ReleaseSRWLockShared(&lock);
    return owner;
}

bool StreamWorldFmexAttached(unsigned char* fmex) noexcept {
    if(!fmex || !Readable(fmex+kFmexMatrix,64))return false;
    float m[16];
    std::memcpy(m,fmex+kFmexMatrix,sizeof m);
    AcquireSRWLockExclusive(&lock);
    bool pool=false;
    if(stream) {
        for(std::size_t k=0;k<stream->slots.size() && !pool;++k) {
            const float* p=stream->slots[k].park;
            if(std::fabs(m[12]-p[0])<0.05f && std::fabs(m[13]-p[1])<0.05f && std::fabs(m[14]-p[2])<0.05f){poolFmex[k]=fmex;pool=true;}
        }
    }
    if(stream && !pool && landscape)StreamWorldTrackPlaced(fmex,true);
    ReleaseSRWLockExclusive(&lock);
    return pool;
}

void StreamWorldFmexGone(unsigned char* fmex) noexcept {
    AcquireSRWLockExclusive(&lock);
    StreamWorldTrackPlaced(fmex,false);
    for(int k=0;k<poolCount;++k) {
        if(poolFmex[k]==fmex)poolFmex[k]=nullptr;
        Block& b=blocks[k];
        if(b.fmex!=fmex)continue;
        // its chunks go with it: drawn from themselves (our images retired), the block forgotten
        if(b.resolved)for(Leaf& l:b.leaves)UnpublishNow(l);
        const std::uint32_t gen=b.gen+1;
        b=Block{};
        NoteParked(k);
        b.gen=gen;
        planSlots[static_cast<std::size_t>(k)]=sw::Slot{};
        if(k>=GroundSlots()) {
            farSlots[k-GroundSlots()]=FarSlot{};farCentred=false;
            farStale.store(true,std::memory_order_release);
        }
        if(phase==Phase::kLive){phase=Phase::kWaiting;livePhase=1;waitingSince=0;SetWorldDatum(0.f);}
    }
    ReleaseSRWLockExclusive(&lock);
}

void StreamWorldSawDevice(void* d) noexcept { if(d)device.store(d,std::memory_order_release); }

bool StreamWorldDugGround(float x,float z,float* height) noexcept {
    if(!StreamWorldTakesBlasts())return false;
    *height=static_cast<float>(sw::SurfaceY(*edits,origin.y,x+origin.x,z+origin.z)-origin.y);
    return std::isfinite(*height);
}
bool StreamWorldDugIn(float lowX,float lowZ,float highX,float highZ) noexcept {
    if(!StreamWorldTakesBlasts() || edits->Count()==0)return false;
    const double x0=lowX+origin.x,z0=lowZ+origin.z,x1=highX+origin.x,z1=highZ+origin.z;
    for(std::int32_t bx=sw::BlockIndex(x0);bx<=sw::BlockIndex(x1);++bx)for(std::int32_t bz=sw::BlockIndex(z0);bz<=sw::BlockIndex(z1);++bz)
        if(const auto* const in=room.Table().EventsIn(sw::BlockKey{bx,bz}))
            for(const sw::Event& e:*in)if(e.x+e.radius>=x0 && e.x-e.radius<=x1 && e.z+e.radius>=z0 && e.z-e.radius<=z1)return true;
    return false;
}
bool StreamWorldTakesBlasts() noexcept { return livePhase.load(std::memory_order_acquire)==2; }

namespace {
// Contain a native fault inside the receipt scope. In particular the
// thread-local entry is unwound even if the native call faults.
static int DispatchReturning(unsigned char* gdi) noexcept {
    std::uint8_t resultBits=0;
    using Area=void*(__fastcall*)(void*,std::uint8_t*,void*,void*);
    __try { reinterpret_cast<Area>(image+kReturningArea)(gdi,&resultBits,nullptr,nullptr); }
    __except(EXCEPTION_EXECUTE_HANDLER) {return -1;}
    return resultBits;
}
// The same entry used by ammo_ballistics and EDF4.1's area hits. The
// native collector owns live bodies and damage filters. OnArea then
// schedules the crater exactly once, including the explosion model.
std::uint8_t ResolveReturning(const ReturningShot& f,const sw::Origin& datum,bool* handled) noexcept {
    alignas(16) unsigned char gdi[0x90]{};
    gdi[1]=f.useSourceSide;gdi[2]=f.sourceSide;
    if(objref::ExistsHeld(f.owner)) {
        Put<const void*>(gdi,0x10,f.owner.ObjPtr());
        Put<const void*>(gdi,0x18,f.owner.Ctrl());
    }
    Put<std::int32_t>(gdi,0x20,f.kind);
    Put<std::int32_t>(gdi,0x24,f.team);
    float centre[4];
    sw::FarCentre(f,datum,centre);
    std::memcpy(gdi+0x30,centre,16);
    std::memcpy(gdi+0x40,f.impulse,16);
    Put<float>(gdi,0x50,f.damage);Put<float>(gdi,0x54,f.size);
    Put<float>(gdi,0x58,static_cast<float>(f.radius));Put<std::uint16_t>(gdi,0x60,f.flags);
    Put<float>(gdi,0x64,f.ratio);Put<float>(gdi,0x68,f.shield);
    // 0x543920 ORs each target's GDI byte +3 into the output. It can
    // remain zero on actual HP loss. Do not use it as an impact verdict.
    terraindig::blast::Dispatch receipt(gdi);
    const int resultBits=DispatchReturning(gdi);
    if(handled)*handled=receipt.Handled();
    if(resultBits<0){Log("SWFAR fault in native area dispatcher; no second delivery");return 0;}
    if(Cfg().debug && logs<kMostLogs) {
        ++logs;
        Log("SWFAR native x=%.2f z=%.2f team=%d damage=%.2f result_bits=%u",f.x,f.z,f.team,static_cast<double>(f.damage),static_cast<unsigned>(resultBits));
    }
    return static_cast<std::uint8_t>(resultBits);
}
// Decide ownership once, including a shared primary/reserve edge. The
// caller emits one world-space event; the edit index fans it out to all
// touched tiles. All native, returning and melt paths use this same test.
bool StreamedBlastAt(double x,double y,double z,float radius) noexcept {
    return sw::fringe::ReachesPool(blocks,landscape.get(),origin.y,x,y,z,radius) ||
           reservefloor::ReachesFloor(x,y,z,radius);
}
// Called under the stream lock. Both a queued native observation
// and a missing-callback fallback test the same physical samples.
void NativeGroundAt(double wx,double wy,double wz,float radius,float damage,std::uint16_t demolitionFlags) noexcept {
    terraindig::Blast b{};
    b.radius=radius;b.damage=damage;b.demolitionFlags=demolitionFlags;
    terraindig::Params params;
    params.scale=Cfg().terrainDestructScale;params.damageRef=Cfg().terrainDestructDamageRef;
    const float depth=terraindig::CentreDepth(b,params,0);
    const bool live=depth>0.f && StreamedBlastAt(wx,wy,wz,radius);
    if(live || (depth>0.f && !sw::fringe::WhollyNative(landscape.get(),wx,wz,radius) &&
                sw::impact::ReachesCold(*edits,origin.y,wx,wy,wz,radius,ContactLive))) {
        const std::uint32_t seq=DigAt(wx,wz,radius,depth);
        if(seq && (probe.run!=Run::kIdle || logs<kMostLogs)) {
            if(probe.run==Run::kIdle)++logs;
            Log("SWDIG seq=%u x=%.2f z=%.2f radius=%.2f depth=%.2f live=%d blast=1",seq,wx,wz,static_cast<double>(radius),
                static_cast<double>(depth),live ? 1 : 0);
        }
    }
}
}

void StreamWorldFarShells(bool dig) noexcept {
    // Room surveys can call back into the map-data provider.
    const bool resolve=OnlineHostOnly() && (!plugin_net::Ready() || !roompack::TerrainDestructRefusal(true));
    AcquireSRWLockExclusive(&lock);
    const ULONGLONG now=GameMs();
    const ULONGLONG frame=farCallMs && now>farCallMs ? now-farCallMs : 0;
    farCallMs=now;
    std::vector<ReturningShot> due;
    const auto datum=origin;
    const auto load=mapLoads;
    if(phase==Phase::kLive) {
        try { due=farShells.TakeDue(now); } catch(...) { due.clear(); }
        if(resolve && !due.empty()) {
            const bool area=Matches(kReturningArea,kReturningAreaHead,sizeof(kReturningAreaHead));
            const auto window=CurrentWindow();
            for(auto& f:due)f.native=sw::Reentered(f,window,area && f.real,
                LiveAt(f.x,f.z) || PlacedAt(f.x,f.z) || sw::impact::TouchesLive(f,blocks) || reservefloor::Reached(f));
        }
        if(resolve && dig)for(const auto& f:due) {
            // A native recipient has exactly one chance to publish
            // through OnArea, with a terrain-only fallback below.
            if(f.native || !(f.depth>0))continue;
            const std::uint32_t seq=DigAt(f.x,f.z,f.radius,f.depth);
            if(seq)++farDug;
            if(seq && farProbe.stage==2 && !farProbe.dugMs && std::fabs(f.x-farProbe.ix)<0.5 && std::fabs(f.z-farProbe.iz)<0.5) {
                farProbe.dugMs=now;farProbe.dugFrameMs=frame;
            }
            if(seq && (probe.run!=Run::kIdle || farProbe.stage || logs<kMostLogs)) {
                if(probe.run==Run::kIdle && !farProbe.stage)++logs;
                Log("SWDIG seq=%u x=%.2f z=%.2f radius=%.2f depth=%.2f live=%d far=1",seq,f.x,f.z,f.radius,f.depth,LiveAt(f.x,f.z) ? 1 : 0);
            }
        }
    }
    ReleaseSRWLockExclusive(&lock);
    if(resolve)for(const auto& shot:due) {
        // Calling EDF while holding the terrain lock would re-enter our
        // own area, building and crater hooks.
        if(load!=mapLoads || phase!=Phase::kLive || !OnlineHostOnly())break;
        if(shot.native) {
            bool handled=false;
            ResolveReturning(shot,datum,&handled);
            if(dig && !handled && shot.depth>0.) {
                // The area hook was absent or could not enqueue. Do
                // not repeat damage. Project the original float centre
                // through its dispatch epoch, even if the origin moved.
                float local[4];
                sw::FarCentre(shot,datum,local);
                AcquireSRWLockExclusive(&lock);
                if(load==mapLoads && phase==Phase::kLive && OnlineHostOnly() && Cfg().terrainDestruction)
                    NativeGroundAt(local[0]+datum.x,local[1]+datum.y,local[2]+datum.z,
                                   static_cast<float>(shot.radius),shot.damage,shot.flags);
                ReleaseSRWLockExclusive(&lock);
            }
        }
        if(dig && load==mapLoads && phase==Phase::kLive)StreamWorldPropsFarBlast(shot,shot.native);
    }
}

void StreamWorldBlast(const float centre[3],float radius,float damage,std::uint16_t demolitionFlags) noexcept {
    AcquireSRWLockExclusive(&lock);
    if(phase==Phase::kLive) {
        if(!OnlineHostOnly()) {   // a guest: every machine heard the blast; the host's event digs it here
            if(!guestSaid)Log("STREAMWORLD a guest: the host numbers the streamed ground's digs, its events dig them here");
            guestSaid=true;
        } else {
            NativeGroundAt(centre[0]+origin.x,centre[1]+origin.y,centre[2]+origin.z,radius,damage,demolitionFlags);
        }
    }
    ReleaseSRWLockExclusive(&lock);
}

void StreamWorldMelt(const float centre[3],float radius,float depth,bool opening,bool ridge,bool reuse) noexcept {
    AcquireSRWLockExclusive(&lock);
    if(phase==Phase::kLive && OnlineHostOnly()) {   // the host's, as a blast's
        const double wx=centre[0]+origin.x,wy=centre[1]+origin.y,wz=centre[2]+origin.z;
        if(StreamedBlastAt(wx,wy,wz,radius)) {
            const std::uint8_t shape=ridge ? sw::kRidge : static_cast<std::uint8_t>((opening ? sw::kOpening : 0)|(reuse ? sw::kReuse : 0));
            DigAt(wx,wz,radius,depth,shape);
        }
    }
    ReleaseSRWLockExclusive(&lock);
}

bool StreamWorldNetReceive(std::uint32_t peer,const void* bytes,std::size_t size) noexcept {
    if(!sw::net::IsStreamKind(bytes,size))return false;
    AcquireSRWLockExclusive(&lock);
    const sw::net::Stats before=room.Counts();
    try { room.Receive(peer,bytes,size); } catch(...) { Log("STREAMWORLD a room message from peer %u could not be taken (out of memory)",peer); }
    const sw::net::Stats& after=room.Counts();
    if(after.tables!=before.tables)Log("STREAMWORLD the host's edit table taken: %zu digs (run %u)",room.Table().Count(),room.Key().run);
    if(after.mismatches!=before.mismatches)Log("STREAMWORLD the host's edit table hashes otherwise here: asked for it");
    if(after.asks!=before.asks)Log("STREAMWORLD peer %u asked for the edit table: sent (%zu digs)",peer,room.Table().Count());
    if(after.early!=before.early)Log("STREAMWORLD peer %u started its mission before this machine: its hello waits for this machine's next run",peer);
    if(after.otherData!=before.otherData && logs<kMostLogs){++logs;Log("STREAMWORLD peer %u has another map, ground or layout: refused",peer);}
    if(after.stale!=before.stale && after.repeatedOrigins==before.repeatedOrigins && logs<kMostLogs){++logs;Log("STREAMWORLD a message of the run this machine's last mission left: refused");}
    if(after.dropped!=before.dropped && after.otherData==before.otherData && logs<kMostLogs){++logs;Log("STREAMWORLD peer %u: a room message dropped (not its role's, or unreadable)",peer);}
    if(after.full!=before.full && logs<kMostLogs){++logs;Log("STREAMWORLD the room holds %zu block state events: a new one refused",room.States().size());}
    ReleaseSRWLockExclusive(&lock);
    DeliverStates();
    return true;
}
bool StreamWorldRegisterState(std::uint16_t channel,StreamStateFn apply,StreamStatesClearFn clear) noexcept {
    if(!channel)return false;
    AcquireSRWLockExclusive(&lock);
    bool ok=false;
    try { ok=stateHandlers.emplace(channel,StateHandler{apply,clear}).second; } catch(...) { ok=false; }
    ReleaseSRWLockExclusive(&lock);
    if(!ok)Log("STREAMWORLD block state channel %u: already registered, refused",static_cast<unsigned>(channel));
    return ok;
}
std::uint32_t StreamWorldPostState(std::uint16_t channel,double x,double z,const void* data,std::size_t size) noexcept {
    if(livePhase.load(std::memory_order_acquire)==0)return 0;
    AcquireSRWLockExclusive(&lock);
    std::uint32_t seq=0;
    const std::uint32_t full=room.Counts().full;
    try { seq=room.PostState(static_cast<sw::net::StateChannel>(channel),x,z,data,size); } catch(...) { seq=0; }
    if(room.Counts().full!=full && logs<kMostLogs){++logs;Log("STREAMWORLD the room holds %zu block state events: a new one refused",room.States().size());}
    ReleaseSRWLockExclusive(&lock);
    DeliverStates();
    return seq;
}
void StreamWorldStatesIn(std::uint16_t channel,std::int32_t bx,std::int32_t bz,StreamStateFn visit) noexcept {
    if(!visit)return;
    std::vector<sw::net::State> got;
    AcquireSRWLockShared(&lock);
    try { for(const sw::net::State* st:room.StatesIn(sw::BlockKey{bx,bz}))if(st->channel==channel)got.push_back(*st); } catch(...) {}
    ReleaseSRWLockShared(&lock);
    for(const sw::net::State& st:got)visit(st.seq,st.x,st.z,st.data.data(),st.data.size());
}
void StreamWorldNetJoined(std::uint32_t peer) noexcept {
    AcquireSRWLockExclusive(&lock);
    try { room.Joined(peer); } catch(...) {}
    if(OnlineHostOnly())Log("STREAMWORLD peer %u joined: the edit table queued (%zu digs)",peer,room.Table().Count());
    ReleaseSRWLockExclusive(&lock);
}
void StreamWorldNetReset() noexcept {
    AcquireSRWLockExclusive(&lock);
    room.RoomReset();
    ReleaseSRWLockExclusive(&lock);
}

void gpufx::worldgeo::AppendStreamTerrain(Vec3 eye,Mesh& out) {
    if(!livePhase.load(std::memory_order_acquire) || !TryAcquireSRWLockShared(&lock))return;
    struct Unlock {~Unlock(){ReleaseSRWLockShared(&lock);}} release;
    if(phase!=Phase::kLive)return;
    out.reserve(rays::kMaxExtra);
    for(int i=0;i<GroundSlots();++i) {
        const Block& b=blocks[i];
        if(!b.live || !b.storage)continue;
        const auto x=sw::BlockOriginX(b.at),z=sw::BlockOriginZ(b.at);
        if(std::abs(x-origin.x+512.-eye.x)>936. || std::abs(z-origin.z+512.-eye.z)>936.)continue;
        if(PlacedAt(x+512.,z+512.) && landscape && !landscape->Data().streamedCore)continue;
        if(!Readable(b.storage,sw::kSamples*sw::kSamples*sizeof(*b.storage)))continue;
        GroundPatch(eye,out,b.storage,float(x-origin.x),float(z-origin.z),b.rayLift);
    }
}

void StreamWorldAddFocus(double x,double z,double radius,int priority) noexcept {
    if(std::isfinite(x) && std::isfinite(z) && radius>=0.0 && extraFoci.size()<256)extraFoci.push_back(sw::Focus{x,z,radius,priority});
}

void StreamWorldHoldLocal(const float* local,float radius,unsigned ms) noexcept {
    if(livePhase.load(std::memory_order_acquire)==0 || !local || !std::isfinite(local[0]+local[2]) || !(radius>=0.0f))return;
    AcquireSRWLockExclusive(&lock);
    const double wx=local[0]+origin.x,wz=local[2]+origin.z;
    StreamWorldPropsImpact(wx,wz,radius,ms);
    const ULONGLONG until=GameMs()+ms;
    bool renewed=false;
    for(Hold& h:holds)
        if(std::hypot(h.x-wx,h.z-wz)<1.0){h.until=(std::max)(h.until,until);h.radius=(std::max)(h.radius,static_cast<double>(radius));renewed=true;break;}
    if(!renewed) {
        if(holds.size()>=kMostHolds)holds.erase(holds.begin());   // the oldest gives way
        holds.push_back(Hold{wx,wz,static_cast<double>(radius),until});
    }
    ReleaseSRWLockExclusive(&lock);
}

StreamArea StreamWorldPlayArea(PlayArea* out) noexcept {
    const int p=livePhase.load(std::memory_order_acquire);
    if(p==0)return StreamArea::kNone;
    if(p==1)return StreamArea::kPending;
    sw::Window w;
    w.origin=origin;w.half=static_cast<double>(HavokHalf());w.margin=kWindowMargin;
    double lo[2],hi[2];
    if(!sw::WindowRect(w,lo,hi))return StreamArea::kNone;
    if(out) {
        PlayArea a{};
        for(int k=0;k<2;++k) {
            a.lo[k]=static_cast<float>(lo[k])+area::kVoidMargin;
            a.hi[k]=static_cast<float>(hi[k])-area::kVoidMargin;
        }
        a.ground=true;a.hasFloor=false;
        *out=a;
    }
    return StreamArea::kReady;
}

bool InstallStreamWorld() noexcept {
    const bool sigs=Matches(kSetPosition,kSetPositionSig,sizeof kSetPositionSig) &&
                    Matches(kRebuildBody,kRebuildBodySig,sizeof kRebuildBodySig) && Matches(kUpdateRegion,kUpdateRegionSig,sizeof kUpdateRegionSig) &&
                    Matches(kVbBuild,kVbBuildSig,sizeof kVbBuildSig) && Matches(kWrapperFree,kWrapperFreeSig,sizeof kWrapperFreeSig) &&
                    Matches(kUmbraPlace,kUmbraPlaceSig,sizeof kUmbraPlaceSig) && Matches(kStructuredBuild,kStructuredBuildSig,sizeof kStructuredBuildSig) &&
                    Matches(kStructuredInit,kStructuredInitSig,sizeof kStructuredInitSig) && Matches(kIbBuild,kIbBuildSig,sizeof kIbBuildSig) &&
                    Matches(kIbInit,kIbInitSig,sizeof kIbInitSig) && Matches(kVbInit,kVbInitSig,sizeof kVbInitSig) &&
                    Readable(image+kWriteVtbl+47*8,8) && At<const void*>(image,kWriteVtbl+47*8)==image+kRebuildBody;
    if(!sigs){Log("HOOK stream world NOT installed: unexpected EDF.dll code");return false;}
    // Before each physics step (BeforeStep): both or none (a half-patched pair only calls a no-op while not installed).
    void* const stepHooks[2]={reinterpret_cast<void*>(&StepHook<0>),reinterpret_cast<void*>(&StepHook<1>)};
    for(int i=0;i<2;++i) {
        bool changed=false;
        if(!RedirectCall(image+kStepCalls[i],image+kHavokStep,stepHooks[i],changed)) {
            Log("HOOK stream world NOT installed: the physics step call at %#x could not be redirected%s",kStepCalls[i],changed ? " (half patched)" : "");
            return false;
        }
    }
    if(!HookHead(groupRva,groupHead,sizeof groupHead,reinterpret_cast<void*>(&CampaignGroup),&stockGroup)){
        Log("CAMPAIGN CreateEnemyGroup profile mismatch");return false;
    }
    if(!HookHead(kAsPreloadMap,kAsPreloadMapSig,sizeof kAsPreloadMapSig,reinterpret_cast<void*>(&PreloadMapHook),&stockPreloadMap) ||
       !HookHead(kAsMap,kAsMapSig,sizeof kAsMapSig,reinterpret_cast<void*>(&MapHook),&stockMap)) {
        Log("HOOK stream world NOT installed: the scripts' PreloadMap / Map are not the supported build's");
        return false;
    }
    bool nav=Matches(kNavNames,kNavNamesSig,sizeof kNavNamesSig);
    for(int i=0;i<4 && nav;++i) {
        bool changed=false;
        nav=RedirectCall(image+kNavNameCalls[i],image+kNavNames,reinterpret_cast<void*>(&NavNames),changed);
    }
    if(!nav) {
        Log("HOOK stream world NOT installed: the navigation files' names (%#x) are not the supported build's",kNavNames);
        return false;
    }
    bool plants=Matches(kGrowPlants,kGrowPlantsSig,sizeof kGrowPlantsSig);
    for(int i=0;i<2 && plants;++i) {
        bool changed=false;
        plants=RedirectCall(image+kGrowPlantsCalls[i],image+kGrowPlants,reinterpret_cast<void*>(&GrowPlants),changed);
    }
    if(!plants) {
        Log("HOOK stream world NOT installed: the map pieces' plants (%#x) are not the supported build's",kGrowPlants);
        return false;
    }
    bool spawns=Matches(kSpawnGround,kSpawnGroundSig,sizeof kSpawnGroundSig);
    for(int i=0;i<3 && spawns;++i) {
        bool changed=false;
        spawns=RedirectCall(image+kSpawnGroundCalls[i],image+kSpawnGround,
                            reinterpret_cast<void*>(kSpawnGroundCalls[i]==kSpawnMember ? &SpawnMember : &SpawnGround),changed);
    }
    if(!spawns) {
        Log("HOOK stream world NOT installed: the ground under what a script creates (%#x) is not the supported build's",kSpawnGround);
        return false;
    }
    if(!Matches(kRenderThreadSays,kRenderThreadSaysSig,sizeof kRenderThreadSaysSig) || !Matches(kAsksGameThread,kAsksGameThreadSig,sizeof kAsksGameThreadSig)) {
        Log("HOOK stream world NOT installed: the renderer's thread ids (%#x %#x) are not the supported build's",kRenderThreadSays,kAsksGameThread);
        return false;
    }
    if(!AddFrameSeam(&SeamLand))return false;
    threadwatch::renderer.store(image+kRenderDevice,std::memory_order_release);
    const HANDLE t=CreateThread(nullptr,0,&Worker,nullptr,0,nullptr);
    if(!t){Log("HOOK stream world NOT installed: no worker thread");return false;}
    CloseHandle(t);
    installed=true;
    for(int s=0;s<GroundSlots();++s)activeSlots.push_back(s);
    streamnav::Install();
    InstallStreamWorldMissionPoints();
    atlasReady=streamatlas::Install();
    Log("HOOK stream world=1 (enabled=%d; the physics steps %#x %#x hooked)",Cfg().enabled ? 1 : 0,kStepCalls[0],kStepCalls[1]);
    return true;
}

#include "streamworld_island_probe.inc"

void ResetStreamWorld() noexcept {
    const bool idle=(!hasImages && !looksDue.load(std::memory_order_acquire)) || WaitRenderFence();
    AcquireSRWLockExclusive(&lock);
    islandprobe::Stop();
    SetWorldDatum(0.f);
    reservefloor::Clear();
    roundPair={};
    StreamWorldOuterOver();
    if(probe.run!=Run::kIdle)Log("SWRUN stop: the mission ended during the run");
    NewProbe();
    playerRadius=kPlayerRadius;
    PutBackAll("mission start");
    LandLooks();
    if(idle){retired.FreeAll();hasImages=false;}
    entered.clear();
    for(int slot=0;slot<sw::kFleetPoolSlots;++slot) {
        Block& b=blocks[slot];
        if(!b.resolved)continue;
        b.resolved=false;b.assigned=0;
        NoteParked(slot);
    }
    priorDigs.clear();
    edits=std::make_shared<sw::GroundState>();
    // the host's next run (its digs numbered from 1 under it, announced by the next tick's hash round); a guest's table
    // cleared and its host asked for the new run's (streamworld_net.h)
    room.Start(plugin_net::NewOrigin());   // the block state events too (their handlers' clear, DeliverStates below)
    lastHashRound=GetTickCount64();
    origin=sw::Origin{};
    originEpoch=0;battleBlocks=0;shiftDue=false;shiftTo={};shiftFrom=sw::kShiftFrom;noRoomSaidAt=0;lastRounds=0;field={};playerPut=false;
    plugin_net::SetOrigin({room.Key().run,0,0,0});
    extraFoci.clear();
    holds.clear();lastFoci.clear();lastHeld.clear();lastGround={};lastBattleLog=0;
    bodiesNow.clear();   // the last mission's: nobody of it stands here
    volley::flights.Clear();farShells.Clear();farProbe=FarProbe{};farTaken=farQueued=farDug=farFull=0;shellTickMs=0;shellTickSeconds=1./60.;farCallMs=0;
    unmetTicks=0;unmetSaidAt=0;lastUnits=0;
    playerMotion=vehicleMotion=Motion{};
    activeSlots.clear();
    for(int s=0;s<GroundSlots();++s)activeSlots.push_back(s);
    waitingSince=0;guestSaid=false;logs=0;
    summaryAt=0;movedCount=rebuiltCount=0;editWork={};worstMs=0.0;
    const bool on=installed && stream && Cfg().enabled;
    phase=on ? Phase::kWaiting : Phase::kOff;
    livePhase=on ? 1 : 0;
    ReleaseSRWLockExclusive(&lock);
    DeliverStates();
}

// The autopilot's `probe streamworld aistep` (aistep_probe_logic.h), alone only, and not on a streamed map: its origin moves, and the places here would not. The soldier is kept alive, or its death would
// end the mission; what the others do is the game's.
struct AiStepRun { bool on=false; ULONGLONG since=0; float home[3]{},to[3]{}; aistep::Most most; } aiStep;
std::atomic<bool> aiStepAsked{false};
float aiStepTo[3]{};   // requestLock

void StreamWorldSceneOver() noexcept {
    const bool idle=(!hasImages && !looksDue.load(std::memory_order_acquire)) || WaitRenderFence();
    if(aiStep.on)Log("AISTEP stop: the scene is over");
    aiStep.on=false;
    aiStepAsked.store(false,std::memory_order_release);
    AcquireSRWLockExclusive(&lock);
    islandprobe::Stop();
    reservefloor::Clear();
    roundPair={};
    StreamWorldOuterOver();
    if(probe.run!=Run::kIdle)Log("SWRUN stop: the scene ended during the run");
    NewProbe();
    PutBackAll("scene over");
    LandLooks();
    if(idle){retired.FreeAll();hasImages=false;}
    SetWorldDatum(0.f);
    volley::flights.Clear();
    farShells.Clear();   // release the last attacker's weak refs while the scene is still present
    entered.clear();
    bodiesNow.clear();   // its units go with it
    StreamWorldClearPlaced();
    // The scene's pieces leave with group 2: nothing of theirs is touched again (the retired images are ours alone).
    for(int k=0;k<poolCount;++k) {
        const std::uint32_t gen=blocks[k].gen+1;
        blocks[k]=Block{};
        NoteParked(k);
        blocks[k].gen=gen;
        poolFmex[k]=nullptr;
    }
    phase=stream && installed && Cfg().enabled ? Phase::kWaiting : Phase::kOff;
    livePhase=phase==Phase::kWaiting ? 1 : 0;
    waitingSince=0;
    ReleaseSRWLockExclusive(&lock);
    streamatlas::SceneOver();
}

bool StreamWorldProbeOrigin(double x,double z,bool ask) noexcept {
    AcquireSRWLockExclusive(&lock);
    bool ok=phase==Phase::kLive && (placeBase.empty() || globalGround) && WideWorld() && OnlineHostOnly() && StreamWorldShiftReady();
    if(ok && ask) {
        // from where it is now, and never one the players would stand outside of (ShiftOrigin would put them elsewhere)
        const sw::OriginEpoch next{originEpoch+1,origin.x+x,origin.z+z,battleBlocks};
        ok=!shiftDue && sw::ValidOrigin(next) && field.complete && sw::KeepsIn(field.players,next.x,next.z,HavokHalf()) && room.Shift(next);
    }
    ReleaseSRWLockExclusive(&lock);
    return ok;
}

void AiStepTick() noexcept {
    if(!aiStep.on && !aiStepAsked.load(std::memory_order_relaxed))return;
    auto* const h=PlayerHuman();
    if(!aiStep.on && !h)return;   // asked for before the soldier is there: it waits
    const bool begin=aiStepAsked.exchange(false,std::memory_order_acq_rel);
    if(!begin && !aiStep.on)return;
    const auto stop=[](const char* why){aiStep.on=false;Log("AISTEP stop: %s",why);};
    if(InSession() || !h || h[kDead] || PlayerVehicle(h)){stop("no player on foot, or in a room");return;}
    if(livePhase){stop("a streamed map");return;}
    const ULONGLONG now=GameMs();
    if(begin) {
        aiStep=AiStepRun{};
        AcquireSRWLockShared(&requestLock);
        std::memcpy(aiStep.to,aiStepTo,sizeof aiStep.to);
        ReleaseSRWLockShared(&requestLock);
        std::memcpy(aiStep.home,h+kPosition,sizeof aiStep.home);
        aiStep.since=now;aiStep.on=true;
        Log("AISTEP begin at=(%.1f,%.1f,%.1f) away=(%.1f,%.1f,%.1f)",aiStep.home[0],aiStep.home[1],aiStep.home[2],aiStep.to[0],aiStep.to[1],aiStep.to[2]);
    }
    Put<float>(h,kHp,At<float>(h,kHpMax));
    const ULONGLONG since=now-aiStep.since;
    int row=0;
    double ms=0.0;
    if(aiStep.most.Add(since,aiobstacle::StepBehindMs(),row,ms)) {
        BattleScan scan{};
        const bool counted=ScanBattle(scan);
        const auto* const p=reinterpret_cast<const float*>(h+kPosition);
        Log("AISTEP row=%d away=%d ms=%.0f counted=%d foes=%u allies=%u player=(%.0f,%.0f,%.0f)",row,aistep::AwayRow(row) ? 1 : 0,ms,counted ? 1 : 0,scan.foes,scan.allies,p[0],p[1],p[2]);
        if(row+1==aistep::RowOf(aistep::kHomeAt) && !WarpHuman(h,aiStep.home)){stop("the way back failed");return;}
    }
    if(since>=aistep::kOverAt){aiStep.on=false;Log("AISTEP done");return;}
    if(aistep::OutAt(since)) {   // held there: no ground under it
        if(!WarpHuman(h,aiStep.to)){stop("the way out failed");return;}
        auto* const vel=reinterpret_cast<float*>(h+kHumanVel);
        vel[0]=vel[1]=vel[2]=0;
    }
}

void StreamWorldTick() noexcept {
    AiStepTick();
    if(livePhase.load(std::memory_order_acquire)==0 && !pending.load(std::memory_order_acquire))return;
    const double t0=NowMs();
    const bool roomReady=!plugin_net::Ready() || !roompack::TerrainDestructRefusal(OnlineHostOnly());
    AcquireSRWLockExclusive(&lock);
    flushed=false;
    retired.Free(GameFrame(),kRetireFrames);
    if(stream && roomReady)room.RefreshData();
    if(phase==Phase::kWaiting)Lay();
    if(phase==Phase::kLive && shiftDue)ShiftOrigin();
    // A request waits while the ground does, and while the props probe's soldiers walk (not consumed: the next tick sees
    // it again), and while its bodies at the far corners fall (streamworld_outer.h).
    if(phase!=Phase::kWaiting && !StreamWorldPropsWalking() && pending.load(std::memory_order_acquire)) {
        AcquireSRWLockExclusive(&requestLock);
        const sw::ProbeRequest r=queued;
        const bool ready=!r.outer || StreamWorldOuterStep();
        if(ready)pending.store(false,std::memory_order_release);
        ReleaseSRWLockExclusive(&requestLock);
        if(ready)Begin(r);
    }
    if(phase==Phase::kLive){LiveTick();if(roomReady)DecideShift();}
    islandprobe::Update();
    // The host's hash round (streamworld_net.h): right after its mission's start, then every ini TerrainDestructHashSeconds.
    {
        const int period=Cfg().terrainDestructHashSeconds;
        const ULONGLONG now=GetTickCount64();
        if(stream && roomReady && (room.RoundDue() || (period>0 && now-lastHashRound>=static_cast<ULONGLONG>(period)*1000u))) {
            lastHashRound=now;
            room.HashRound();
        }
    }
    ReleaseSRWLockExclusive(&lock);
    LandWithoutSeam();
    if(roundPair.fire)projectiletest::Fire();
    if(probe.rearHit)RearHitStep();
    if(probe.win) {
        probe.win=false;
        try { WinStep(); } catch(...) { ProbeStop("win: out of memory"); }
    }
    lastFrameMs=NowMs()-t0;
    windowMaxMs=(std::max)(windowMaxMs,lastFrameMs-frameWalkMs);frameWalkMs=0.0;
    worstMs=(std::max)(worstMs,lastFrameMs);
    const ULONGLONG ms=GameMs();
    if(!summaryAt)summaryAt=ms;
    if(phase==Phase::kLive && ms-summaryAt>=60000) {
        if(movedCount || rebuiltCount)
            Log("STREAMWORLD the last minute: %u blocks moved, %u rebuilt, %zu edits, the worst frame %.2f ms; so far %u laid at once "
                "(%u before a physics step), %u ticks over budget",movedCount,rebuiltCount,edits->Count(),worstMs,syncLays,stepLays,unmetTicks);
        if(rebuiltCount)Log("SWEDIT rebuilt=%u geometry_reused=%u geometry_new=%u same_grid=%u full_grid=%u samples=%llu base_jobs=%u base_hits=%u",
            rebuiltCount,editWork.kept,editWork.refreshed,editWork.identical,editWork.full,static_cast<unsigned long long>(editWork.samples),
            editWork.baseJobs,editWork.baseHits);
        summaryAt=ms;movedCount=rebuiltCount=0;editWork={};worstMs=0.0;
    }
}
}  // namespace crew

// The autopilot's `probe streamworld <args>` (tests/autopilot/autopilot.cpp; streamworld_logic.h ParseProbe): any thread.
// False when the arguments do not parse (logged); a request already queued is replaced.
extern "C" __declspec(dllexport) bool __cdecl EDF6VehicleCrew_StreamWorldV1(const char* args) {
    crew::streamworld::ProbeRequest r;
    const char* why="";
    float to[3]{};
    bool mine=false;
    if(aistep::Parse(args,to,mine)) {
        AcquireSRWLockExclusive(&crew::requestLock);
        std::memcpy(crew::aiStepTo,to,sizeof to);
        ReleaseSRWLockExclusive(&crew::requestLock);
        crew::aiStepAsked.store(true,std::memory_order_release);
        crew::Log("AISTEP request queued: %s",args);
        return true;
    }
    if(mine) {
        crew::Log("AISTEP request refused: \"%s\" (aistep x=N y=N z=N)",args);
        return false;
    }
    if(!crew::streamworld::ParseProbe(args,r,&why)) {
        crew::Log("SWRUN request refused: %s (\"%s\")",why,args ? args : "");
        return false;
    }
    AcquireSRWLockExclusive(&crew::requestLock);
    crew::queued=r;
    crew::pending.store(true,std::memory_order_release);
    ReleaseSRWLockExclusive(&crew::requestLock);
    crew::Log("SWRUN request queued: %s",args);
    return true;
}
