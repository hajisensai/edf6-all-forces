// Terrain destruction (ini TerrainDestruction; the pure part is terrain_destruct_logic.h, the data Mods\MAP\<NAME>.DESTRUCT
// written by the installer, docs/notes/destruct-format.md). A blast (the area damage 0x542860, its GDI in rcx: +0x30 centre,
// +0x50 damage, +0x58 radius, +0x60 demolition flags) digs the terrain piece it lands on. The host computes
// CentreDepth from the ability to break buildings, damage, radius and terrain hardness. Blasts without demolition
// capability, damage or radius leave the terrain intact. A crater is f(map, event): the host numbers each piece's
// events, every machine (the host itself included) applies them in that order through one Apply; a guest never digs
// from a blast of its own, it takes the host's events, a joining guest each dug piece's events or grid, and the host's
// periodic hash round repairs a guest's piece that differs with the host's grid (terrain_destruct_net.h, channel TDIG).
//
// What is changed, per placed piece (only pieces placed once on the map: TerrainShare draws every placement of an FMB
// from one decode, docs/re/map-redesign-re-fmbrt.md conclusion 3):
//  - render: the leaf chunk L (0x10D8A0's block +0x10) is drawn through L+0xF8. The original geometry is copied on the
//    CPU when the chunk is built (calls 0x10C940 / 0x10C9A0 into 0x10D8A0, the device in rdx); a dug leaf is rebuilt
//    on the depth grid (Rebuild: subdivided, normals recomputed) into a new chunk image G (a copy of L with its own
//    vertex buffer L+0x140 and index buffers mesh+8) and L+0xF8 is pointed at G after the frame fence;
//  - collision: the piece's height field underlay (map_underlay.py, hknpDefaultHeightFieldGeometry vtable 0x18BBB00;
//    in the world one instance of the compound the game merges the model's bodies into, terraindig::hk) is lowered by the same depths on the same grid (the dig grid IS the field's sample grid), updateRegion 0xE3C530;
//    every ground mesh instance whose box (DESTRUCT ground boxes) meets a quad around a dug point is disabled
//    (hknpShapeInstance, stride 0x40, flags u16 at +0x1E bit 0x40), so the field carries what stands there: only an
//    instance the installer measured lying on the field (DESTRUCT ground gaps, at most kGapMost above it: rocks, kerbs,
//    low relief go with the crater), never a bridge or a raised slab whose whole instance would go with one crater.
//    The render over the crater is flattened onto the same field minus the same depths (terraindig::CarvedY), and the
//    dig measures its blast from the field (Apply), so what is seen, what is stood on and what is dug agree.
// Havok is written on the game thread alone, outside the physics step: the tick (digs, and what a destroyed piece left
// to put back), the mission's start (every piece whole: a retry keeps the map's shapes) and the scene's end
// (TerrainDestructSceneOver, mission.cpp, before group 2's shapes are freed). The piece's destructor (Preload_Fmex
// vtable 0x176BF88 slot 2) only points its chunks back at themselves and hands its Havok undo to the tick. Logs:
// TERRAINDIG. All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "map_data_fingerprint.h"
#include "voxel_rules.h"
#include "terrain_destruct.h"
#include "frame_pacing.h"
#include "frame_seam.h"
#include "render_landing.h"
#include "wind_ground_sources.h"
#include "blast_effects.h"
#include "streamworld.h"
#include "streamworld_fringe.h"
#include "streamworld_props.h"
#include "edf41.h"
#include "terrain_destruct_logic.h"
#include "terrain_blast_queue.h"
#include "terrain_grass.h"
#include "gpufx/gpufx_foliage.h"
#include "map_wind_runtime.h"
#include "gpufx/foliage_render.h"
#include "render_coverage.h"
#include "terrain_destruct_net.h"
#include "terrain_scars.h"
#include "terrain_placement.h"
#include "gpufx/gpufx_world_geometry.h"
#include "gpufx/gpufx_world_mesh.h"
#include "terrain_props.h"
#include "building_structure_runtime.h"
#include "building_ground_index.h"
#include "building_wreck_group.h"
#include "ground_scorch_runtime.h"
#include "edf_layout.h"
#include "memory.h"
#include "edf/patch.h"
#include "edf/input_source.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "world.h"
#include "hud.h"
#include "heli.h"
#include "online_authority.h"
#include "room_pack.h"
#include "map.h"
#include "nav_changes.h"
#include "origin_shift.h"
#include "plume_logic.h"
#include "voxel_runtime.h"
#include <Windows.h>
#include <malloc.h>
#include <algorithm>
#include <atomic>
#include <climits>
#include <cwctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <future>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <optional>
#include <vector>

namespace crew {
namespace {
using terraindig::Vertex;
constexpr std::size_t kArea=0x542860,kAreaHead=15,kAreaSig=29;
const unsigned char kAreaSigBytes[kAreaSig]={0x48,0x8B,0xC4,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,
                                             0x48,0x8D,0xA8,0x78,0xFC,0xFF,0xFF,0x48,0x81,0xEC,0x48,0x04,0x00,0x00};
constexpr std::size_t kPreload=0x7A3780,kScriptSite=0x1B89A0,kScriptSigAt=0x1B8983,kBvmSite=0x2259BD,kBvmSigAt=0x2259AA;
const unsigned char kScriptSig[]={0x48,0x8B,0xD3,0x48,0x83,0x7B,0x18,0x08,0x72,0x03,0x48,0x8B,0x13,0x45,0x8B,0xCE,0x41,0xB8,
                                  0x02,0x00,0x00,0x00,0x48,0x8B,0x0D,0x08,0xA0,0xEF,0x01};
const unsigned char kBvmSig[]={0x44,0x8B,0xCF,0x41,0xB8,0x02,0x00,0x00,0x00,0x48,0x8B,0xD6,0x48,0x8B,0x0D,0xEB,0xCF,0xE8,0x01};
constexpr std::size_t kBuild=0x10D8A0,kBuild2Site=0x10C940,kBuild2SigAt=0x10C92E,kBuild1Site=0x10C9A0,kBuild1SigAt=0x10C990;
const unsigned char kBuild2Sig[]={0x4C,0x8B,0xCE,0x4C,0x8B,0x44,0x24,0x58,0x49,0x8B,0x54,0x24,0x10,0x49,0x8B,0x4C,0x24,0x08};
const unsigned char kBuild1Sig[]={0x4C,0x8B,0xCE,0x4C,0x8B,0xC7,0x49,0x8B,0x54,0x24,0x10,0x49,0x8B,0x4C,0x24,0x08};
constexpr std::size_t kVbBuild=0x115F970,kIbBuild=0x115FDC0,kWrapperFree=0x113F4B0,kUpdateRegion=0xE3C530;
constexpr std::size_t kWideIbBuild=0x115FE30; // native R32_UINT, same wrapper and count argument as R16_UINT
const unsigned char kWideIbBytes[]={0x42,0x8D,0x04,0x85,0x00,0x00,0x00,0x00}; // ByteWidth = count * 4
const unsigned char kVbBuildSig[]={0x40,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x55};
const unsigned char kIbBuildSig[]={0x4C,0x8B,0xDC,0x48,0x83,0xEC,0x68,0x48,0x8B,0x05};
const unsigned char kWrapperFreeSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x83,0x79,0x18,0x00,0x48,0x8B,0xD9,0x74,0x1A,0x48,0x8B,0x01};
const unsigned char kUpdateRegionSig[]={0x48,0x8B,0xC4,0x48,0x81,0xEC,0x08,0x01,0x00,0x00};
constexpr std::size_t kFmexVtbl=0x176BF88,kAttachSlot=0,kDtorSlot=2,kFmexMatrix=0x1200,kFieldRender=0x10D8;
constexpr std::size_t kChunkSize=0x190,kChunkSelf=0xF8,kChunkVb=0x140,kChunkMeshes=0x168,kChunkMeshBegin=0x170,
                      kChunkMeshCount=0x180,kMeshSize=0xA0,kMeshIb=8;
// The chunk's culling (fieldshare.cpp CopyChunk writes the same fields): model-space box, its umbra render object, the
// OBB handed to umbra, the world matrix; 0x11B30C0 places a render object's umbra object by such an OBB.
constexpr std::size_t kChunkBox=0x10,kChunkRender=0x30,kChunkObb=0xB0,kChunkWorld=0x100,kUmbraPlace=0x11B30C0;
const unsigned char kUmbraPlaceSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x55,0x48,0x8D,0x68,0xA1,0x48,0x81,0xEC,0x90,0x00,0x00,0x00};
// Havok (docs/re/raycast-re.md, pylib/hkheightfield.py for the field's native layout).
constexpr std::size_t kHavokGlobal=0x20B2958;
constexpr std::size_t kWorldWriteVtbl=0x18BC740,kRebuildBody=0xE4F1D0;   // hknpWorld write interface (+0x18) slot 47
const unsigned char kRebuildBodySig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x55,0x48,0x8D,0xAC,0x24,0x60,0xF8,0xFF,0xFF};
constexpr std::size_t kWorldVtbl=0x18BC9C0,kWorldBodies=0x18,kWorldBodyCount=0x20,kBodyPos=0x30;
using terraindig::hk::kBodySize;
using terraindig::hk::kBodyShape;
constexpr std::size_t kFieldGeomVtbl=0x18BBB00,kShapeGeom=0x48,kShapeIntSizeX=0x58,kShapeIntToFloat=0x80,
                      kGeomStorage=0x18,kGeomStorageSize=0x20,kGeomResX=0x3C,kGeomResZ=0x40,kGeomScale=0x44,kGeomOffset=0x48;
// Compounds and their instances (the merged model compound that holds the underlay, the ground compounds): the walk is
// terraindig::hk (terrain_destruct_logic.h).
using terraindig::hk::kInstanceFlags;
using terraindig::hk::kInstanceEnabled;
constexpr float kFieldMismatch=0.5f;   // m a field sample may sit under its render surface and still be dug with it
constexpr int kMostLogs=64;
constexpr int kMostShallowLogs=8;   // blasts too small to dig (HostBlasts): kept off kMostLogs' budget
constexpr std::size_t kMostHeard=256;   // debug key, melt and mute requests only, not actual area blasts
constexpr ULONGLONG kRetireFrames=3;     // frames a retired chunk image lives on (the render thread may still draw it)
// The game thread's share of a dig, per tick: the dug geometry built by the redraw worker published until its budget
// is spent (at least one each tick: a large leaf's buffers take what they take).
constexpr double kPublishBudgetMs=2.0;
// City model blocks (docs/re/map-redesign-re-mdxground.md): each MDB mesh is built by 0x1106050(meshRec, device, p3,
// material, MDB mesh header, p6) -> char, called from 0x1106360 alone (0x1106435). The mesh record (0x70): +0x18 the
// index count, +0x58 the geometry object (0x140; +0x50 its shared_ptr control block, left alone), both read each frame
// by the draw (DrawIndexed from index 0); +0x60 the topology (4 list, 5 strip). The geometry object: VB wrapper +0x00,
// IB wrapper +0x28 (the same wrappers as the FMB chunk's), input layouts +0x50, the layout description +0x120.
// sgm::res::ModelResource (vtable 0x1A3AEB8, slot 0 the deleting destructor 0x1107D20): its object records (0x30) a
// vector, data +0x38, count +0x40; an object's mesh records (0x70) data +0x18, count +0x20.
constexpr std::size_t kMeshBuild=0x1106050,kMeshBuildSite=0x1106435,kMeshBuildSigAt=0x1106423;
const unsigned char kMeshBuildSig[]={0x4C,0x8B,0x84,0x24,0x80,0x00,0x00,0x00,0x48,0x8B,0x54,0x24,0x78,0x48,0x89,0x44,0x24,0x20};
const unsigned char kMeshBuildHead[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x54,0x24,0x10,0x55,0x56,0x57,0x41,0x54};
constexpr std::size_t kModelResVtbl=0x1A3AEB8,kModelResDtor=0x1107D20;
const unsigned char kModelResDtorSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x8B,0xFA,
                                        0x48,0x8B,0xF1,0x48,0x81,0xC1,0xB0,0x00,0x00,0x00};
// Which model a resource is (a block's placements each have their own model, pylib/map_clone.py: the same
// meshes under another name): 0x18DD30 (the container lookup of `<model>.mdb`) makes the model's holder with
// 0x185020(holder+0x10, archive+0x18 / +0x40, ModelResource, name) at its three sites; the resource is the archive's
// "Model" entry +0x48, built (0x1107DB0 -> Init 0x1108100 -> each mesh 0x1106050) when the archive was read, so its
// meshes are copied by then. The mesh build's 4th argument is ModelResource+8 (0x1108100 passes r9 = this+8 to
// 0x1106360, which passes it on as its 4th to 0x1106050 at 0x1106435).
constexpr std::size_t kHolderCtor=0x185020,kHolderSites[]={0x18E4D4,0x18E567,0x18EE87},kMeshBuildResOff=8;
const unsigned char kHolderCtorHead[]={0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,
                                       0x48,0x8D,0xAC,0x24,0x00,0xFF,0xFF,0xFF,0x48,0x81,0xEC,0x00,0x02,0x00,0x00};
constexpr std::size_t kRecSize=0x70,kRecIndexCount=0x18,kRecGeom=0x58,kGeomSize=0x140,kGeomVb=0x00,kGeomIb=0x28,
                      kMdbHeader=0x28,kResObjects=0x38,kResObjectCount=0x40,kObjSize=0x30,kObjMeshes=0x18,kObjMeshCount=0x20;

using PreloadFn=void(__fastcall*)(void*,const wchar_t*,std::int32_t,std::int32_t);
using BuildFn=void*(__fastcall*)(void*,void*,const unsigned char*,void**);
using AttachFn=void(__fastcall*)(void*);
using DtorFn=void*(__fastcall*)(unsigned char*,unsigned);
using VbBuildFn=void(__fastcall*)(void*,void*,int,int,const void*);
using IbBuildFn=void(__fastcall*)(void*,void*,int,const void*);
using WrapperFreeFn=void(__fastcall*)(void*);
using UpdateRegionFn=void(__fastcall*)(void*,int,int,int,int);
using MeshBuildFn=char(__fastcall*)(unsigned char*,void*,void*,void*,const unsigned char*,void*);
using ModelResDtorFn=void*(__fastcall*)(unsigned char*,unsigned);
using HolderCtorFn=void*(__fastcall*)(void*,void*,unsigned char*,const wchar_t*);

bool installed=false;
void* nextAttach=nullptr;
void* nextDtor=nullptr;
void* nextModelResDtor=nullptr;
std::atomic<int> logs{0};   // the attach hook (loader threads) and the game thread count it

// ------------------------------------------------------------------------------------------- the map's data and copies
struct MeshGrid { float cx=1,cz=1,ox=0,oz=0; std::uint32_t cols=0,rows=0; std::vector<std::uint8_t> layer; };
struct LeafCopy {
    int hardness=2;   // per MDX mesh. FMB layers are sampled from grids instead
    void* device=nullptr;
    std::vector<Vertex> verts;
    std::vector<std::vector<std::uint16_t>> meshes;
    std::vector<MeshGrid> grids;
    float lo[3]={},hi[3]={};
    terraindig::SurfaceIndex surface;   // its triangles by x / z cell (Surface), built with the copy
};
struct GroundLayers {
    std::vector<std::shared_ptr<const LeafCopy>> leaves;
    terraindig::LeafBoundsIndex bounds;
    static std::vector<terraindig::LeafBounds> Boxes(const std::vector<std::shared_ptr<const LeafCopy>>& leaves) {
        std::vector<terraindig::LeafBounds> boxes;
        boxes.reserve(leaves.size());
        for(const auto& l:leaves)boxes.push_back({l->lo[0]-1e-3f,l->lo[2]-1e-3f,l->hi[0]+1e-3f,l->hi[2]+1e-3f});
        return boxes;
    }
    explicit GroundLayers(const std::vector<std::shared_ptr<const LeafCopy>>& src):leaves(src),bounds(Boxes(src)) {}
};
// A model block's mesh as the game built it (0x1106050): the MDB's vertex bytes, layout and triangle list, and what
// its mesh record held then (put back when the block is whole again, and before the resource is destroyed).
struct BlockCopy {
    unsigned char* rec=nullptr;     // the mesh record (0x70)
    unsigned char* res=nullptr;     // its sgm::res::ModelResource
    void* device=nullptr;
    unsigned char* geom=nullptr;    // +0x58 as built
    std::uint32_t count=0;          // +0x18 as built
    terraindig::mdb::Mesh mesh;
    float lo[3]={},hi[3]={};        // its positions' box, in the mesh's own space (MeshLeaf::lo / hi)
};
SRWLOCK dataLock=SRWLOCK_INIT;   // destruct, filters, copies (the build hooks run on the loader's threads)
std::shared_ptr<const terraindig::Destruct> destruct;
std::unordered_multimap<std::uint32_t,terraindig::Leaf> filter;   // leaves of pieces placed once, by vertex count
std::unordered_map<unsigned char*,std::shared_ptr<const LeafCopy>> copies;   // by chunk L
std::unordered_multimap<std::uint32_t,terraindig::MeshLeaf> meshFilter;   // meshes of blocks placed once, by vertex count
std::unordered_map<unsigned char*,std::shared_ptr<const BlockCopy>> blockCopies;   // by mesh record
std::unordered_map<unsigned char*,std::string> resNames;   // a copied block's resource -> its model (lower case, no ".mdb")

std::shared_ptr<const terraindig::Destruct> CurrentDestruct() noexcept {
    AcquireSRWLockShared(&dataLock);
    auto d=destruct;
    ReleaseSRWLockShared(&dataLock);
    return d;
}
struct GroundPieces {
    std::shared_ptr<const terraindig::Destruct> map;
    buildingground::Pieces index;
    explicit GroundPieces(std::shared_ptr<const terraindig::Destruct> owner):map(std::move(owner)),index(*map) {}
};
std::shared_ptr<GroundPieces> groundPieces;
// Game-thread snapshot. This is acquired at the same time as PlaceBlocks,
// before taking placeLock. A sample on a concave coastline can be in the
// DESTRUCT rectangle yet outside the actual authored ground.
std::shared_ptr<const terraindig::Destruct> blocksOf;
std::shared_ptr<const streamworld::fringe::Landscape> nativeTerrain;
bool PlacedSample(const terraindig::Destruct& d,float x,float z) noexcept {
    return !nativeTerrain || blocksOf.get()!=&d || nativeTerrain->Native(x,z);
}
struct FloorRect {float x0,z0,x1,z1;};
std::vector<FloorRect> changedFloors;   // game thread: told on (voxel::OnGroundChanged) after releasing placeLock

// --------------------------------------------------------------------------------------------------- placed pieces
struct Field {
    unsigned char* top=nullptr;     // the body's shape the field is in (itself, or the model's merged compound)
    unsigned char* shape=nullptr;
    std::uint16_t* storage=nullptr;
    std::int32_t resX=0,resZ=0;
    float hScale=0,hOff=0,yBase=0;
    std::uint32_t body=terraindig::hk::kInvalidBody;   // full ID of the body holding `top`
    const unsigned char* world=nullptr;                // identity only, never dereferenced
};
struct Published {
    unsigned char* chunk=nullptr;   // L (a block: null)
    unsigned char* image=nullptr;   // G (0x190, _aligned_malloc); a block: its geometry object (0x140)
    unsigned char* meshes=nullptr;  // G's mesh array (_aligned_malloc)
    unsigned char* rec=nullptr;     // a block: the mesh record drawn through `image`
    unsigned char* geom0=nullptr;   // a block: the record's own +0x58 and +0x18, put back when it is whole
    std::uint32_t count0=0;
    std::size_t nmesh=0;
    landing::Link<Published> retirement;
};
// What a placement wrote into Havok, to put back: its field's samples and its ground mesh instances' flags.
struct Undo {
    Field field;
    std::unordered_map<std::uint32_t,std::uint16_t> samples;   // field sample index -> its original
    std::int32_t si0=INT_MAX,sj0=INT_MAX,si1=-1,sj1=-1;         // the samples written
    std::map<unsigned char*,std::uint16_t> instances;          // ground mesh instance -> its original flags
    std::set<std::uint32_t> instanceBodies;                    // bodies whose compound instance flags were toggled
    bool Empty() const noexcept { return samples.empty() && instances.empty(); }
};
std::atomic<std::uint64_t> epochs{0};
std::uint64_t NextEpoch() noexcept { return ++epochs; }
struct Placed {
    unsigned char* fmex=nullptr;
    std::uint32_t instance=0,piece=0;
    float m[16]={};
    std::shared_ptr<const terraindig::Destruct> d;
    bool resolved=false,usable=false,fieldAway=false;
    bool levelled=false;   // its height field was found (Levelled): the ground is asked for whether or not it is dug here
    terraindig::LookAgain unlevelled;   // it was not, yet: its body may still be on its way into the world
    bool block=false;   // a city model block (no Fmex: placed from the DESTRUCT instance, PlaceBlocks)
    std::vector<unsigned char*> chunks;   // a block: its mesh records
    std::vector<std::shared_ptr<const LeafCopy>> leaves;
    std::shared_ptr<const GroundLayers> layers;   // immutable geometry shared by the game and worker
    terraindig::GridSurfaceCache surfaceSamples;   // reset with the placement's model and grid
    std::vector<std::shared_ptr<const BlockCopy>> blocks;   // a block: its meshes, as `chunks`
    Undo undo;   // undo.field: the piece's height field underlay
    terraindig::Grid grid;
    std::shared_ptr<const terraindig::FieldHeights> field;   // undo.field as installed, on the grid (the render's Carve)
    terraindig::Depths depths;
    std::unordered_set<std::uint32_t> brokenPaving;
    std::uint64_t depthHash=0;   // DepthsHash(depths), maintained under placeLock with each column change
    terraindig::grass::Contacts grassContacts;
    terraindig::grass::Dirty grassDirty;
    std::optional<terraindig::grass::Index::Cursor> grassCursor;
    bool grassScheduled=false;
    std::unordered_map<unsigned char*,std::unique_ptr<Published>> published;   // latest requested images by L
    landing::Draws draws;  // changes to these native records still waiting for the render queue
    terraindig::net::Applied applied;   // what of the room's ledger this placement has (terrain_destruct_net.h)
    // The ground mesh instances of the field's body the installer measured lying on the field (gap at most kGapMost),
    // with their xz boxes in the model's space (DESTRUCT GroundBox): turned off where a dug quad meets their box
    // (CloseGround). Listed once, the first time the placement digs.
    struct GroundInstance { unsigned char* inst; float box[4]; };
    std::vector<GroundInstance> ground;
    bool groundListed=false;
    // The redraw worker's name for this placement's depths (a new one each time they start from whole: Forget), the
    // latest redraw asked of each leaf (an older one built is not drawn).
    std::uint64_t epoch=NextEpoch();
    std::vector<std::uint64_t> gens;
};
SRWLOCK placeLock=SRWLOCK_INIT;   // everything below: attach / destructor (any thread) against the tick's digs
std::map<std::uint32_t,Placed> placed;          // by DESTRUCT instance
std::unordered_map<unsigned char*,std::uint32_t> byFmex;
landing::Retirement<Published> retired;
std::atomic<bool> drawsDue{false};    // no table walk in a frame without a publication
bool haveDraws=false;                // game thread: a placement may have drawn since RestoreAll
struct DrawReceipts {
    std::uint64_t staged=0,fields=0,meshes=0,restores=0;
};
DrawReceipts receipts;
std::vector<Undo> pending;   // a destroyed / replaced placement's Havok undo, put back by the game thread
// The props of the run (DESTRUCT props, terraindig::Taken; terrain_props.h removes them): which of propsOf's are done
// (removed, found gone or not found: each looked at until then), and the placements whose depths changed since the
// tick last looked (Commit: every change of a placement's depths goes through it).
std::shared_ptr<const terraindig::Destruct> propsOf;
std::vector<std::uint8_t> propsDone;
std::set<std::uint32_t> propsDirty;

// MapGrassMgr::GrassBlock submits the already visibility-tested card ID to either the
// near or the far draw queue. Its CPU record (0x168D60) starts with the original mapo
// world position. Filtering that one queue entry leaves stock instances and GPU data intact.
constexpr std::size_t kGrassSubmit=0x168820,kGrassSubmitSite=0x16778F;
const unsigned char kGrassArgs[]={0x48,0x8B,0x4F,0x70,0x0F,0x28,0xCF,0x44,0x8B,0x03,0x48,0x8B,0x89,0x88,0,0,0};
struct GrassCards {
    const void* renderer;
    const unsigned char* records;
    std::size_t count;
    std::size_t indexed=0;
    terraindig::grass::Index index;
    GrassCards(const void* r,const unsigned char* data,std::size_t n):renderer(r),records(data),count(n),index(n) {}
};
bool grassHook=false,grassWanted=false;
std::shared_ptr<GrassCards> grass;   // placeLock
std::deque<std::uint32_t> grassWork; // round-robin changed placements, under placeLock
std::shared_ptr<const GrassCards> grassDraw;   // render thread holds its own reference to the current index
std::atomic<std::uint64_t> grassGeneration{0};

void PublishGrass(std::shared_ptr<GrassCards> next) {
    grassWork.clear();
    for(auto& entry:placed) {
        auto& p=entry.second;
        p.grassContacts.clear();p.grassCursor.reset();p.grassScheduled=false;
        p.grassDirty.Replay();
        if(next && !p.grassDirty.Empty()){grassWork.push_back(p.instance);p.grassScheduled=true;}
    }
    grass=std::move(next);
    std::atomic_store(&grassDraw,std::shared_ptr<const GrassCards>(grass));
    grassGeneration.fetch_add(1,std::memory_order_release);
}
void __fastcall GrassSubmitHook(void* renderer,float distance,std::uint32_t id) {
    thread_local std::shared_ptr<const GrassCards> current;
    thread_local std::uint64_t generation=0;
    const auto latest=grassGeneration.load(std::memory_order_acquire);
    if(generation!=latest){current=std::atomic_load(&grassDraw);generation=latest;}
    if(current && current->renderer==renderer && current->records==At<const unsigned char*>(renderer,8) &&
       current->index.Suppressed(id))return;
    reinterpret_cast<void(__fastcall*)(void*,float,std::uint32_t)>(image+kGrassSubmit)(renderer,distance,id);
}

double NowMs() noexcept {
    static const double perTick=[] { LARGE_INTEGER f;QueryPerformanceFrequency(&f);return 1000.0/static_cast<double>(f.QuadPart); }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart)*perTick;
}

// ------------------------------------------------------------------------------------------- the redraw worker
// A dig's state is the game thread's and changes at once, the same on every machine: the depths, the field's samples
// (collision), the ground mesh's flags. Its drawing is not: a leaf rebuilt over the dug points is a copy of the whole
// leaf cut on the grid (a city block's ground mesh spans its map, ~24 000 triangles), 15..188 ms a blast on the game
// thread in live round 4 (2026-12-01). The worker builds it from a mirror of each placement's depths (the deltas sent
// in order before each redraw: a redraw is built on the depths of its dig), the game thread publishes what was built
// for the latest redraw asked of a leaf (PublishRedrawn). Every message is in one FIFO: a delta reaches the mirror
// before the redraws after it; Forget drops a placement's mirror (its depths whole again, or it left).
struct RedrawJob {
    float world[16]{}; // placement transform at enqueue, valid for this epoch
    enum Kind : std::uint8_t { kDelta, kRedraw, kForget } kind=kDelta;
    std::uint64_t epoch=0;
    std::vector<std::pair<std::uint32_t,terraindig::VoxelColumn>> delta;   // kDelta: grid key -> its depth now (0: whole again)
    std::vector<std::array<float,4>> closed;             // kDelta: boxes of ground mesh instances turned off now (Carve)
    bool reopened=false;                                 // kDelta: every instance back on (before `closed`)
    std::size_t leaf=0;                                  // kRedraw: the placement's leaf, the redraw's generation
    std::uint64_t gen=0;
    std::shared_ptr<const LeafCopy> copy;                // its original (a block's: in the model's space)
    std::shared_ptr<const BlockCopy> block;              // a block's mesh as built (null: an FMB leaf)
    terraindig::MeshLeaf ml{};                           // a block's mesh record in the dig data (its transform)
    terraindig::Grid grid;
    std::shared_ptr<const GroundLayers> layers;   // all the placement's (IsGround)
    std::shared_ptr<const terraindig::FieldHeights> field;   // the field the render is flattened onto (Carve)
};
// The worker chooses each IB's smallest lossless format. Both native draw paths fetch the DXGI format from
// the completed IB wrapper (+0x24 on its inner object).
struct DrawIndices {
    std::vector<std::uint16_t> narrow;
    std::vector<std::uint32_t> wide;
    explicit DrawIndices(std::vector<std::uint32_t>& src) {
        if(std::any_of(src.begin(),src.end(),[](std::uint32_t i){return i>UINT16_MAX;}))wide.swap(src);
        else {
            narrow.reserve(src.size());
            for(auto i:src)narrow.push_back(static_cast<std::uint16_t>(i));
            std::vector<std::uint32_t>{}.swap(src);
        }
    }
    std::size_t Count() const noexcept {return wide.empty() ? narrow.size() : wide.size();}
    bool Build(unsigned char* wrapper,void* device) const noexcept {
        const bool useNarrowIndices=wide.empty();
        const auto count=Count();
        if(!count || count>INT_MAX || count>UINT32_MAX/(useNarrowIndices ? 2u : 4u))return false;
        const void* data=useNarrowIndices ? static_cast<const void*>(narrow.data()) : wide.data();
        reinterpret_cast<IbBuildFn>(image+(useNarrowIndices ? kIbBuild : kWideIbBuild))(wrapper,device,static_cast<int>(count),data);
        return *reinterpret_cast<void**>(wrapper+0x20)!=nullptr;
    }
};
struct Redrawn {
    std::shared_ptr<const scars::Patch> scar;
    std::uint64_t epoch=0,gen=0;
    std::size_t leaf=0;
    bool ok=false;
    double ms=0.0;
    std::vector<Vertex> v;
    std::vector<std::vector<std::uint32_t>> m;
    terraindig::mdb::RenderMesh b;
    std::vector<DrawIndices> draw;
};
SRWLOCK workLock=SRWLOCK_INIT;   // work, done (placeLock may be held when taking it, never the other way)
CONDITION_VARIABLE workWake=CONDITION_VARIABLE_INIT;
std::list<RedrawJob> work;
// A superseded redraw must move behind the latest deltas without scanning the worker's backlog.
std::map<std::pair<std::uint64_t,std::size_t>,std::list<RedrawJob>::iterator> queuedRedraw;
std::vector<Redrawn> done;
bool workerUp=false;
using ScarKey=std::pair<std::uint64_t,std::size_t>;
std::map<ScarKey,terraindig::PlacedScar> scarPatches;
std::mutex scarLock;
// Game thread. The renderer also reads this under scarLock. Placement
// matrices, DESTRUCT box tests, damage messages, jobs and the building
// foundation index never change coordinate systems when the room moves.
terraindig::PlacementFrame terrainFrame;
void MoveTerrainFrame(const float* off) noexcept {
    // A late peer may first see a placed field while its fixed body is
    // parked at the edge of the physics window. A lookup at that time
    // must not permanently consume the ledger's events. Retry once at
    // the next origin, never on each tick. Resolved fields keep their
    // original samples and their progress.
    if(!terrainFrame.AtHome()) {
        AcquireSRWLockExclusive(&placeLock);
        for(auto& entry:placed) {
            auto& p=entry.second;
            if(!p.fieldAway || p.usable)continue;
            p.resolved=p.fieldAway=false;
            p.chunks.clear();p.leaves.clear();p.blocks.clear();
            p.applied={};
        }
        ReleaseSRWLockExclusive(&placeLock);
    }
    const std::lock_guard<std::mutex> lock(scarLock);
    if(off)terrainFrame.MoveOrigin(off);
    else terrainFrame={};
    for(auto& entry:scarPatches)entry.second.local.reset();
}

// Rebuild only emits new vertices for ground that was cut. Take the exact rendered triangles (including MDB's
// rounded vertex positions). Interpolate the burn depth on the very same grid diagonal as the excavation.
std::shared_ptr<const scars::Patch> BakeScar(const RedrawJob& job,const Redrawn& result,const terraindig::Depths& depths) {
    const std::size_t first=job.copy->verts.size();
    const std::size_t count=job.block ? result.b.Verts() : result.v.size();
    if(count<=first || count-first>std::numeric_limits<scars::Patch::Index>::max() || depths.empty())return {};
    std::vector<scars::Vertex> vertices(count-first);
    const auto* position=job.block ? terraindig::mdb::Find(result.b,terraindig::mdb::kPosition) : nullptr;
    if(job.block && !position)return {};
    for(std::size_t i=first;i<count;++i) {
        float model[3];
        if(position) {
            float local[4];
            terraindig::mdb::Read(result.b.bytes.data()+i*result.b.stride,*position,local);
            terraindig::mdb::ToModel(job.ml.m,local,model);
        } else std::memcpy(model,result.v[i].p,sizeof model);
        auto& v=vertices[i-first];
        for(int k=0;k<3;++k)v.xyz[k]=model[0]*job.world[k]+model[1]*job.world[4+k]+model[2]*job.world[8+k]+job.world[12+k];
        const auto& g=job.grid;
        const float fi=(model[0]-g.x0)/g.sx,fj=(model[2]-g.z0)/g.sz;
        if(!(fi>=0.f && fi<=g.nx-1 && fj>=0.f && fj<=g.nz-1))continue;
        const int x=static_cast<int>(fi),z=static_cast<int>(fj);
        const float u=fi-static_cast<float>(x),w=fj-static_cast<float>(z);
        auto d=[&](int a,int b){return terraindig::InGrid(g,a,b) ? terraindig::DepthOf(depths,a,b) : 0.f;};
        v.depth=std::fabs(terraindig::FoldLerp(u,w,d(x,z),d(x+1,z),d(x,z+1),d(x+1,z+1)));
    }
    auto patch=std::make_shared<scars::Patch>();
    constexpr auto missing=std::numeric_limits<scars::Patch::Index>::max();
    std::vector<scars::Patch::Index> remap(count-first,missing);
    auto triangles=[&](const auto& idx) {
        for(std::size_t t=0;t+2<idx.size();t+=3) {
            const auto a=idx[t],b=idx[t+1],c=idx[t+2];
            if(a<first || b<first || c<first || a>=count || b>=count || c>=count)continue;
            const auto& p=vertices[a-first];const auto& q=vertices[b-first];const auto& r=vertices[c-first];
            if(std::max({p.depth,q.depth,r.depth})<=0.f)continue;
            for(auto id:{a,b,c}) {
                auto& local=remap[id-first];
                if(local==missing) {
                    local=static_cast<scars::Patch::Index>(patch->vertices.size());
                    patch->Add(vertices[id-first]);
                }
                patch->indices.push_back(local);
            }
        }
    };
    if(job.block)triangles(result.b.tris);
    else for(const auto& mesh:result.m)triangles(mesh);
    return patch->vertices.empty() ? nullptr : patch;
}

// The lowest of the leaves' triangles over a model (x, z) (SurfaceIndex::At), false off them all: the ground the field
// lies under (terraindig::SurfaceOn). Any thread: the copies are never changed once built.
bool LowestOver(const GroundLayers& layers,float x,float z,float* y,int* hardness=nullptr) noexcept {
    bool any=false;
    float low=0.0f,paved=INFINITY;
    int material=2;
    layers.bounds.At(x,z,[&](std::size_t k) {
        const auto& l=layers.leaves[k];
        float h=0.0f;
        if(!l->surface.At(l->verts,l->meshes,x,z,&h))return;
        if(!any || h<low){low=h;material=l->hardness;any=true;}
        if(l->hardness==3)paved=std::min(paved,h);
    });
    if(any) {
        *y=low;
        // A painted crossing or pavement over a coincident base is still a road. A bridge overhead is not.
        if(hardness)*hardness=paved<=low+terraindig::kVoxelHeight ? 3 : material;
    }
    return any;
}

// Cache original ground only. +inf is empty space, -inf is a rigid pavement; both are immovable.
float DigSurface(const GroundLayers& layers,float x,float z) noexcept {
    float height=0.0f;
    int hardness=2;
    if(!LowestOver(layers,x,z,&height,&hardness))return INFINITY;
    return hardness==3 ? -INFINITY : height;
}
bool FollowsField(float render,float field) noexcept {
    const float gap=render-field;
    return gap>=-kFieldMismatch && gap<=terraindig::kGapMost;
}

// A turned-off instance's bounding box can also cover a basement or the next street. A blanket flatten
// pulled those vertices down 3 m even for a 0.25 m pit (#121). Test the same original surface as DigGrid
// once per changed patch on the worker, not for every clipped vertex and never on the game thread.
struct RenderEdges {
    std::unordered_set<std::uint32_t> closed,rim;
    terraindig::GridSurfaceCache samples;
    bool ready=false;
    void Update(const RedrawJob& job) {
        if(job.reopened){closed.clear();rim.clear();}
        if(!ready){samples.Reset(job.grid);ready=true;}
        const auto& g=job.grid;
        const auto present=[&](int i,int j) {
            float height;
            if(!job.field->At(i,j,&height))return false;
            const float surface=samples.At(i,j,[&]{
                return DigSurface(*job.layers,g.x0+static_cast<float>(i)*g.sx,g.z0+static_cast<float>(j)*g.sz);
            });
            return FollowsField(surface,height);
        };
        const auto guard=[&](int i,int j) {
            if(!terraindig::InteriorSample(i,j,present))rim.insert(terraindig::Key(i,j));
        };
        std::unordered_set<std::uint32_t> boxes;
        for(const auto& box:job.closed)terraindig::MarkBox(g,box.data(),boxes);
        for(const auto key:boxes)if(closed.insert(key).second)
            guard(static_cast<int>(key&0xffffu),static_cast<int>(key>>16));
        for(const auto& e:job.delta)if(e.second.Layers()) {
            const int x=static_cast<int>(e.first&0xffffu),z=static_cast<int>(e.first>>16);
            for(int j=z-1;j<=z+1;++j)for(int i=x-1;i<=x+1;++i)
                if(!closed.count(terraindig::Key(i,j)))guard(i,j);
        }
        // A nonzero displacement was checked against the field, no-dig and
        // covers before entering the delta. Honour it on breached pavement.
        for(const auto& e:job.delta) {
            if(e.second.Layers())rim.erase(e.first);
            else guard(static_cast<int>(e.first&0xffffu),static_cast<int>(e.first>>16));
        }
    }
};

// Immutable until the batch joins. Only the coordinator advances the
// placement mirror, and only the game thread owns the native GPU handles.
Redrawn BuildLeaf(const RedrawJob& j,const terraindig::Depths& d,const RenderEdges& edge) {
    Redrawn r;
    r.epoch=j.epoch;r.gen=j.gen;r.leaf=j.leaf;
    const double t0=NowMs();
    const auto ground=[&](const float* a,const float* b,const float* c) {
        return terraindig::IsGround(a,b,c,[&](float x,float z,float* y){ return LowestOver(*j.layers,x,z,y); });
    };
    const terraindig::Carve carve{j.field.get(),&edge.closed,&edge.rim};
    r.ok=j.block ? terraindig::RebuildMdb(j.block->mesh,j.copy->verts,j.ml.m,j.grid,d,r.b,ground,&carve)
                 : terraindig::Rebuild(j.copy->verts,j.copy->meshes,j.grid,d,r.v,r.m,ground,&carve);
    if(r.ok) {
        r.scar=BakeScar(j,r,d);
        if(j.block)r.draw.emplace_back(r.b.tris);
        else for(auto& indices:r.m)r.draw.emplace_back(indices);
    }
    r.ms=NowMs()-t0;
    if(!r.ok){r.v.clear();r.m.clear();r.b=terraindig::mdb::RenderMesh{};}
    return r;
}

constexpr unsigned kLeafBatch=4;
std::atomic<unsigned> parallelLeaves{0};
DWORD WINAPI RedrawWorker(void*) {
    std::unordered_map<std::uint64_t,terraindig::Depths> mirror;
    std::unordered_map<std::uint64_t,RenderEdges> edges;
    const unsigned width=(std::min)(kLeafBatch,(std::max)(1u,static_cast<unsigned>(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS))/4));
    for(;;) {
        RedrawJob batch[kLeafBatch];
        unsigned count=0;
        AcquireSRWLockExclusive(&workLock);
        while(work.empty())SleepConditionVariableSRW(&workWake,&workLock,INFINITE,0);
        // A delta or forget is a hard boundary, even on the same epoch.
        // Dequeue only adjacent leaves drawn from the identical mirror.
        do {
            auto& next=work.front();
            if(count && (next.kind!=RedrawJob::kRedraw || next.epoch!=batch[0].epoch))break;
            if(next.kind==RedrawJob::kRedraw)queuedRedraw.erase({next.epoch,next.leaf});
            batch[count++]=std::move(next);
            work.pop_front();
        } while(count<width && batch[0].kind==RedrawJob::kRedraw && !work.empty());
        ReleaseSRWLockExclusive(&workLock);
        const auto& j=batch[0];
        if(j.kind==RedrawJob::kForget){mirror.erase(j.epoch);edges.erase(j.epoch);continue;}
        auto& d=mirror[j.epoch];
        auto& edge=edges[j.epoch];
        if(j.kind==RedrawJob::kDelta) {
            for(const auto& e:j.delta) {
                if(e.second.Layers())d[e.first]=e.second;
                else d.erase(e.first);
            }
            edge.Update(j);
            continue;
        }
        Redrawn result[kLeafBatch];
        std::future<void> helpers[kLeafBatch];
        const auto build=[&](unsigned i) {
            result[i]=BuildLeaf(batch[i],d,edge);
        };
        for(unsigned i=1;i<count;++i) {
            try {
                helpers[i]=std::async(std::launch::async,build,i);
                parallelLeaves.fetch_add(1,std::memory_order_relaxed);
            } catch(const std::system_error&) {build(i);}
        }
        build(0);
        for(unsigned i=1;i<count;++i)if(helpers[i].valid())helpers[i].get();
        AcquireSRWLockExclusive(&workLock);
        for(unsigned i=0;i<count;++i)done.push_back(std::move(result[i]));
        ReleaseSRWLockExclusive(&workLock);
    }
}
bool StartRedrawWorker() noexcept {
    const HANDLE t=CreateThread(nullptr,0,&RedrawWorker,nullptr,0,nullptr);
    if(!t){Log("TERRAINDIG redraw worker not started (CreateThread error %lu)",GetLastError());return false;}
    SetThreadPriority(t,THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle(t);
    workerUp=true;
    return true;
}
// Any thread. A redraw replaces one of the same leaf still waiting (built later, on the later depths, it draws them
// all); a Forget drops its placement's waiting messages.
void Enqueue(RedrawJob&& j) noexcept {
    if(!workerUp)return;
    AcquireSRWLockExclusive(&workLock);
    if(j.kind==RedrawJob::kForget) {
        queuedRedraw.erase(queuedRedraw.lower_bound({j.epoch,0}),
                           queuedRedraw.upper_bound({j.epoch,SIZE_MAX}));
        work.remove_if([&](const RedrawJob& w){return w.epoch==j.epoch;});
    }
    if(j.kind==RedrawJob::kRedraw) {
        const auto key=std::make_pair(j.epoch,j.leaf);
        auto existing=queuedRedraw.find(key);
        if(existing==queuedRedraw.end()) {
            queuedRedraw.emplace(key,work.insert(work.end(),std::move(j)));
        } else {
            *existing->second=std::move(j);
            work.splice(work.end(),work,existing->second);
        }
    } else work.push_back(std::move(j));
    ReleaseSRWLockExclusive(&workLock);
    WakeConditionVariable(&workWake);
}
// The placement's depths start from whole again under a new epoch (placeLock held): what was asked of the old one is
// neither built on nor drawn.
void Forget(Placed& p) noexcept {
    if(grass)grass->index.Clear(p.grassContacts);
    p.grassDirty.Clear();
    p.grassCursor.reset();
    if(p.grassScheduled) {
        grassWork.erase(std::remove(grassWork.begin(),grassWork.end(),p.instance),grassWork.end());
        p.grassScheduled=false;
    }
    {
        const std::lock_guard<std::mutex> lock(scarLock);
        auto it=scarPatches.lower_bound({p.epoch,0});
        while(it!=scarPatches.end() && it->first.first==p.epoch)it=scarPatches.erase(it);
    }
    RedrawJob j;
    j.kind=RedrawJob::kForget;j.epoch=p.epoch;
    Enqueue(std::move(j));
    p.epoch=NextEpoch();
    p.gens.clear();
}
std::deque<Redrawn> ready;   // built, not yet published (placeLock)

// ------------------------------------------------------------------------------------------- the blasts and the room
struct Heard { float centre[3]; float radius,damage; std::uint16_t demolitionFlags; bool model; };   // model: blast_effects.h decides its crater
SRWLOCK heardLock=SRWLOCK_INIT;
std::vector<Heard> heard;
terraindig::blast::Recent seen;
std::size_t failedBlasts=0;
// The exhaust plumes' melting (TerrainMeltAt, plume_heat.cpp): a crater of a depth worked out by the plume's physics,
// dug by the host as a blast's (one event per placed piece, the room's TDIG channel), heardLock.
static_assert(plume::kMeltLayer==terraindig::kVoxelHeight,"a plume melt event is one voxel layer");
static_assert(plume::kMeltMaxDepth==8.0f,"TDIG melt work per event");
struct Melt { float centre[3]; float radius,depth; bool opening,ridge,paving,reuse; };
std::vector<Melt> melts;
// Area hits the plugin makes for a purpose of its own (TerrainIgnoreBlast: a plume melting a building's face) that must
// dig no crater here: their centres, for a few frames (heardLock).
struct Muted { float centre[3]; ULONGLONG frame; };
std::vector<Muted> muted;
constexpr ULONGLONG kMutedFrames=3;
constexpr float kMutedReach=0.1f;   // m: the bullet's centre against the asked one (a still bullet moves 0.001 m a frame)
// The queued hits and the stream API are local. A host converts a hit to
// map coordinates only as it enters the placed terrain ledger.
OriginShiftHook originShift([](const float* off) noexcept {
    MoveTerrainFrame(off);
    AcquireSRWLockExclusive(&heardLock);
    for(Heard& h:heard)AddOffset(h.centre,off);
    seen.Each([&](terraindig::Seen& s) noexcept {AddOffset(s.centre,off);});
    for(Melt& m:melts)AddOffset(m.centre,off);
    for(Muted& m:muted)AddOffset(m.centre,off);
    ReleaseSRWLockExclusive(&heardLock);
});

// --------------------------------------------------------------------------------------------------------- math
void ToWorld(const float* m,const float* p,float* w) noexcept {
    for(int k=0;k<3;++k)w[k]=p[0]*m[k]+p[1]*m[4+k]+p[2]*m[8+k]+m[12+k];
}
void ToModel(const float* m,const float* w,float* p) noexcept {
    const float d[3]={w[0]-m[12],w[1]-m[13],w[2]-m[14]};
    for(int r=0;r<3;++r)p[r]=d[0]*m[r*4]+d[1]*m[r*4+1]+d[2]*m[r*4+2];
}
// An upright placement: orthonormal rows, the y row up (a tilted piece is not dug: its world box is a sphere's).
bool Upright(const float* m) noexcept {
    for(int r=0;r<3;++r) {
        const float* a=m+r*4;
        if(!std::isfinite(a[0]+a[1]+a[2]) || std::fabs(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]-1.0f)>1e-3f)return false;
    }
    const float d01=m[0]*m[4]+m[1]*m[5]+m[2]*m[6],d02=m[0]*m[8]+m[1]*m[9]+m[2]*m[10];
    return std::fabs(d01)<1e-3f && std::fabs(d02)<1e-3f && std::fabs(m[5]-1.0f)<1e-3f && std::isfinite(m[12]+m[13]+m[14]);
}

template<class T> T Rd(const unsigned char* p,std::size_t off) noexcept { T v;std::memcpy(&v,p+off,sizeof v);return v; }
#include "gpufx/gpufx_world_cache.inc"

// ------------------------------------------------------------------------------------------- the map's preload
std::wstring GameDir() {
    wchar_t path[MAX_PATH]={};
    const DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
    if(!n || n>=MAX_PATH)return {};
    std::wstring s(path,n);
    const std::size_t slash=s.find_last_of(L"\\/");
    return slash==std::wstring::npos ? std::wstring{} : s.substr(0,slash);
}
// The map's name of a .mac path ("app:/Map/NAME.mac" -> NAME), empty for anything else.
std::wstring MapName(const wchar_t* path) {
    if(!path)return {};
    std::wstring s(path);
    if(s.size()<5)return {};
    std::wstring ext=s.substr(s.size()-4);
    for(wchar_t& c:ext)c=static_cast<wchar_t>(towlower(c));
    if(ext!=L".mac")return {};
    const std::size_t cut=s.find_last_of(L"\\/:");
    std::wstring name=s.substr(cut==std::wstring::npos ? 0 : cut+1);
    name.resize(name.size()-4);
    for(wchar_t& c:name)c=static_cast<wchar_t>(towupper(c));
    return name;
}
void MapLoading(const wchar_t* path) {
    std::wstring name=MapName(path);
    if(name.empty())return;
    if(std::wstring place=StreamWorldPlaceLoading();!place.empty())name=std::move(place);   // `path` is its base map's
    StreamWorldMapLoading(GameDir().c_str(),name.c_str());
    BigWorldForMap(StreamWorldStreams(),!StreamWorldPlaceLoading().empty());
    StreamWorldPropsMapLoading(GameDir().c_str(),name.c_str());
    Edf41LeafMapLoading(name.c_str());
    voxel::VoxelMapLoading(name.c_str());
    navchanges::Reset();
    const std::wstring file=GameDir()+L"\\Mods\\MAP\\"+name+L".DESTRUCT";
    std::vector<unsigned char> bytes;
    if(FILE* f=nullptr;!_wfopen_s(&f,file.c_str(),L"rb") && f) {
        if(fseek(f,0,SEEK_END)==0) {
            const long size=ftell(f);
            if(size>0 && size<(64l<<20) && fseek(f,0,SEEK_SET)==0) {
                bytes.resize(static_cast<std::size_t>(size));
                if(fread(bytes.data(),1,bytes.size(),f)!=bytes.size())bytes.clear();
            }
        }
        fclose(f);
    }
    auto d=std::make_shared<terraindig::Destruct>();
    const terraindig::Load load=bytes.empty() ? terraindig::Load::size : terraindig::Parse(bytes.data(),bytes.size(),*d);
    std::unordered_multimap<std::uint32_t,terraindig::Leaf> leaves;
    std::unordered_multimap<std::uint32_t,terraindig::MeshLeaf> meshes;
    std::size_t fmb=0,blocks=0,fmbOnce=0,blocksOnce=0;
    if(load==terraindig::Load::ok) {
        std::vector<std::uint32_t> placements(d->pieces.size(),0);
        for(const auto& in:d->instances)if(in.piece<placements.size())++placements[in.piece];
        for(std::size_t p=0;p<d->pieces.size();++p) {
            const auto& c=d->pieces[p];
            const bool block=c.kind==terraindig::kPieceBlock;
            ++(block ? blocks : fmb);
            if(placements[p]!=1)continue;   // TerrainShare / one ModelResource draws every placement from one build
            ++(block ? blocksOnce : fmbOnce);
            for(std::uint32_t k=0;k<c.leafCount;++k) {
                if(block)meshes.emplace(d->meshes[c.firstLeaf+k].verts,d->meshes[c.firstLeaf+k]);
                else leaves.emplace(d->leaves[c.firstLeaf+k].verts,d->leaves[c.firstLeaf+k]);
            }
        }
    }
    std::shared_ptr<GroundPieces> ground;
    if(load==terraindig::Load::ok)ground=std::make_shared<GroundPieces>(d);
    AcquireSRWLockExclusive(&dataLock);
    std::atomic_store(&groundPieces,std::move(ground));
    if(load==terraindig::Load::ok){destruct=d;filter.swap(leaves);meshFilter.swap(meshes);}
    else{destruct.reset();filter.clear();meshFilter.clear();}
    ReleaseSRWLockExclusive(&dataLock);
    // Physical openings use the complete indexed models even when no
    // GPUFX device exists. The smaller rendering selection is optional.
    raycache::Begin(load==terraindig::Load::ok && !d->buildings.placements.empty() && Cfg().enabled ? d->hash : 0,
                    Cfg().gpuFx && Cfg().gpuFxRayTracing);
    if(load==terraindig::Load::ok)
        Log("TERRAINDIG map %ls: %zu FMB pieces (%zu placed once, dug), %zu model blocks (%zu placed once, dug), %zu placements, "
            "hash %016llx",name.c_str(),fmb,fmbOnce,blocks,blocksOnce,d->instances.size(),static_cast<unsigned long long>(d->hash));
    else if(StreamWorldPlayArea(nullptr)!=StreamArea::kNone)
        Log("TERRAINDIG map %ls: streaming terrain owns the edit table",name.c_str());
    else Log("TERRAINDIG map %ls: %ls %s (%s): nothing dug on this map",name.c_str(),file.c_str(),
             bytes.empty() ? "missing or unreadable" : "unusable",terraindig::LoadName(load));
}
void __fastcall PreloadHook(void* mgr,const wchar_t* path,std::int32_t group,std::int32_t arg) {
    MapLoading(path);
    reinterpret_cast<PreloadFn>(image+kPreload)(mgr,path,group,arg);
}

// Whether this machine's ground is dug: offline / hosting, its own ini; a guest, the host's (the room's member check
// keeps out a guest whose map data differs, room_pack.cpp; a host that does not dig sends no event, so nothing digs).
bool Digging() noexcept { return Cfg().terrainDestruction || (plugin_net::Ready() && !OnlineHostOnly()); }

// ------------------------------------------------------------------------------------- the chunk build: a CPU copy

std::shared_ptr<LeafCopy> CopyLeaf(void* device,const unsigned char* payload) {
    if(!Readable(payload,0x30))return nullptr;
    const std::uint32_t nverts=Rd<std::uint32_t>(payload,0x20),nmesh=Rd<std::uint32_t>(payload,0x28);
    const std::int32_t voff=Rd<std::int32_t>(payload,0x24),moff=Rd<std::int32_t>(payload,0x2C);
    if(!nverts || nverts>terraindig::kMaxVertices || !nmesh || nmesh>256 || voff<0x30 || moff<0x30)return nullptr;
    float centre[3],half[3];
    std::memcpy(centre,payload+4,12);std::memcpy(half,payload+0x10,12);
    bool match=false;
    AcquireSRWLockShared(&dataLock);
    for(auto r=filter.equal_range(nverts);r.first!=r.second && !match;++r.first) {
        const terraindig::Leaf& l=r.first->second;
        match=true;
        for(int k=0;k<3;++k)
            match=match && std::fabs(l.lo[k]-(centre[k]-half[k]))<=1e-2f && std::fabs(l.hi[k]-(centre[k]+half[k]))<=1e-2f;
    }
    ReleaseSRWLockShared(&dataLock);
    if(!match)return nullptr;
    const unsigned char* vb=payload+voff;
    const unsigned char* recs=payload+moff;
    if(!Readable(vb,static_cast<std::size_t>(nverts)*0x18) || !Readable(recs,static_cast<std::size_t>(nmesh)*0x3C))return nullptr;
    auto c=std::make_shared<LeafCopy>();
    c->device=device;
    c->verts.resize(nverts);
    std::memcpy(c->verts.data(),vb,static_cast<std::size_t>(nverts)*sizeof(Vertex));
    for(int k=0;k<3;++k){c->lo[k]=c->verts[0].p[k];c->hi[k]=c->verts[0].p[k];}
    for(const Vertex& v:c->verts)for(int k=0;k<3;++k){c->lo[k]=std::min(c->lo[k],v.p[k]);c->hi[k]=std::max(c->hi[k],v.p[k]);}
    c->meshes.resize(nmesh);c->grids.resize(nmesh);
    for(std::uint32_t i=0;i<nmesh;++i) {
        const unsigned char* rec=recs+static_cast<std::size_t>(i)*0x3C;
        const std::uint32_t nindex=Rd<std::uint32_t>(rec,4);
        const std::int32_t ioff=Rd<std::int32_t>(rec,8);
        if(!nindex || nindex%3 || nindex>3u*0x40000u || !Readable(rec+ioff,static_cast<std::size_t>(nindex)*2))return nullptr;
        c->meshes[i].resize(nindex);
        std::memcpy(c->meshes[i].data(),rec+ioff,static_cast<std::size_t>(nindex)*2);
        for(const std::uint16_t x:c->meshes[i])if(x>=nverts)return nullptr;
        MeshGrid& g=c->grids[i];
        g.cx=Rd<float>(rec,0x0C);g.cz=Rd<float>(rec,0x10);
        g.cols=Rd<std::uint32_t>(rec,0x14);g.rows=Rd<std::uint32_t>(rec,0x18);
        g.ox=Rd<float>(rec,0x1C);g.oz=Rd<float>(rec,0x20);
        const std::uint32_t nweight=Rd<std::uint32_t>(rec,0x2C),nmap=Rd<std::uint32_t>(rec,0x30);
        const std::int32_t woff=Rd<std::int32_t>(rec,0x34),loff=Rd<std::int32_t>(rec,0x38);
        if(!(g.cx>0.0f) || !(g.cz>0.0f) || nweight!=g.cols*g.rows || nweight>(1u<<22))continue;   // no layers: hardest
        const unsigned char* splat=rec+woff;
        const unsigned char* map=rec+loff;
        if(!Readable(splat,static_cast<std::size_t>(nweight)*0x50) || (nmap && !Readable(map,16)))continue;
        g.layer.resize(nweight);
        for(std::uint32_t k=0;k<nweight;++k)
            g.layer[k]=terraindig::DominantLayer(splat+static_cast<std::size_t>(k)*0x50,map,nmap);
    }
    c->surface.Build(c->verts,c->meshes);   // the loader's thread: the dig asks it for every sample
    return c;
}
void* __fastcall BuildHook(void* task,void* device,const unsigned char* payload,void** out) {
    void* const r=reinterpret_cast<BuildFn>(image+kBuild)(task,device,payload,out);
    unsigned char* chunk=Readable(out,8) ? static_cast<unsigned char*>(out[0]) : nullptr;
    if(!chunk)return r;
    StreamWorldSawDevice(device);
    std::shared_ptr<LeafCopy> c=Digging() ? CopyLeaf(device,payload) : nullptr;
    AcquireSRWLockExclusive(&dataLock);
    if(c)copies[chunk]=std::move(c);
    else copies.erase(chunk);   // a chunk at an address a dead one had
    ReleaseSRWLockExclusive(&dataLock);
    return r;
}

// A model block's mesh as its MDB has it (the mesh header, docs/re/map-redesign-re-mdxground.md: flags[0] != 0 a strip,
// +0x0C the layout, +0x10 u16 stride, +0x12 u16 its element count, +0x14 vertices, +0x1C the vertex bytes, +0x20 u16
// indices, +0x24 them, every offset from the header; a layout element 0x10: format, offset, channel, its name's offset
// from the element), when it is one of meshFilter's: the counts, the stride and the decoded positions' box its MeshLeaf's.
std::shared_ptr<BlockCopy> CopyBlock(unsigned char* rec,void* device,unsigned char* res,const unsigned char* hdr) {
    if(!Readable(hdr,kMdbHeader) || hdr[0]!=0 || !Readable(rec,kRecSize,true))return nullptr;   // a strip: not cut
    const std::uint32_t stride=Rd<std::uint16_t>(hdr,0x10),nelem=Rd<std::uint16_t>(hdr,0x12),nverts=Rd<std::uint32_t>(hdr,0x14);
    const std::uint32_t nindex=Rd<std::uint32_t>(hdr,0x20);
    const std::int32_t loff=Rd<std::int32_t>(hdr,0x0C),voff=Rd<std::int32_t>(hdr,0x1C),ioff=Rd<std::int32_t>(hdr,0x24);
    std::vector<terraindig::MeshLeaf> want;
    AcquireSRWLockShared(&dataLock);
    for(auto r=meshFilter.equal_range(nverts);r.first!=r.second;++r.first)
        if(r.first->second.indices==nindex && r.first->second.stride==stride)want.push_back(r.first->second);
    ReleaseSRWLockShared(&dataLock);
    if(want.empty() || !nverts || nverts>terraindig::kMaxVertices || !stride || !nelem || nelem>32 || !nindex || nindex%3)
        return nullptr;
    const unsigned char* layout=hdr+loff;
    const unsigned char* vb=hdr+voff;
    const unsigned char* ib=hdr+ioff;
    if(!Readable(layout,static_cast<std::size_t>(nelem)*0x10) || !Readable(vb,static_cast<std::size_t>(nverts)*stride) ||
       !Readable(ib,static_cast<std::size_t>(nindex)*2))return nullptr;
    auto c=std::make_shared<BlockCopy>();
    terraindig::mdb::Mesh& m=c->mesh;
    m.stride=stride;
    for(std::uint32_t k=0;k<nelem;++k) {
        const unsigned char* e=layout+static_cast<std::size_t>(k)*0x10;
        terraindig::mdb::Elem el;
        el.format=Rd<std::uint32_t>(e,0);el.offset=Rd<std::uint32_t>(e,4);
        const std::uint32_t channel=Rd<std::uint32_t>(e,8);
        const char* name=reinterpret_cast<const char*>(e+Rd<std::int32_t>(e,0xC));
        char s[16]={};
        for(int i=0;i<15 && Readable(name+i,1) && name[i];++i)s[i]=name[i];
        el.role=channel==0 ? terraindig::mdb::RoleOf(s) : terraindig::mdb::kOther;
        m.elems.push_back(el);
    }
    const terraindig::mdb::Elem* pos=terraindig::mdb::Find(m,terraindig::mdb::kPosition);
    if(!pos || !terraindig::mdb::Size(pos->format) || pos->offset+terraindig::mdb::Size(pos->format)>stride)return nullptr;
    m.bytes.assign(vb,vb+static_cast<std::size_t>(nverts)*stride);
    m.tris.resize(nindex);
    std::memcpy(m.tris.data(),ib,static_cast<std::size_t>(nindex)*2);
    for(std::uint32_t v=0;v<nverts;++v) {
        float p[4];
        if(!terraindig::mdb::Read(m.bytes.data()+static_cast<std::size_t>(v)*stride,*pos,p))return nullptr;
        for(int k=0;k<3;++k) {
            c->lo[k]=v ? std::min(c->lo[k],p[k]) : p[k];
            c->hi[k]=v ? std::max(c->hi[k],p[k]) : p[k];
        }
    }
    bool match=false;
    for(const auto& ml:want) {
        bool same=true;
        for(int k=0;k<3;++k)same=same && std::fabs(ml.lo[k]-c->lo[k])<=1e-2f && std::fabs(ml.hi[k]-c->hi[k])<=1e-2f;
        match=match || same;
    }
    if(!match)return nullptr;
    c->rec=rec;c->res=res;c->device=device;
    c->geom=At<unsigned char*>(rec,kRecGeom);
    c->count=At<std::uint32_t>(rec,kRecIndexCount);
    if(!c->geom || c->count!=nindex)return nullptr;
    return c;
}
char __fastcall MeshBuildHook(unsigned char* rec,void* device,void* a3,void* a4,const unsigned char* hdr,void* a6) {
    const char r=reinterpret_cast<MeshBuildFn>(image+kMeshBuild)(rec,device,a3,a4,hdr,a6);
    if(r==1 && a4)raycache::Capture(static_cast<unsigned char*>(a4)-kMeshBuildResOff,hdr);
    else if(auto* active=gpufx::worldgeo::streamedLoad)
        active->FailedBuild(a4 ? static_cast<unsigned char*>(a4)-kMeshBuildResOff : nullptr);
    AcquireSRWLockShared(&dataLock);
    const bool wanted=!meshFilter.empty(),held=blockCopies.count(rec)!=0;
    ReleaseSRWLockShared(&dataLock);
    std::shared_ptr<BlockCopy> c=wanted && r==1 && Digging() ?
        CopyBlock(rec,device,static_cast<unsigned char*>(a4)-kMeshBuildResOff,hdr) : nullptr;
    if(!c && !held)return r;   // every model's every mesh comes here: most are nothing of ours
    AcquireSRWLockExclusive(&dataLock);
    if(c)blockCopies[rec]=std::move(c);
    else blockCopies.erase(rec);   // a record at an address a dead one had
    ReleaseSRWLockExclusive(&dataLock);
    return r;
}

// The holder of a model (0x185020): a resource with a copied block mesh gets its model's name (`<model>.mdb`, the
// part before the last dot, lower case), what ResolveBlockMeshes matches a piece by.
void* __fastcall HolderHook(void* holder,void* archive,unsigned char* res,const wchar_t* name) {
    void* r=reinterpret_cast<HolderCtorFn>(image+kHolderCtor)(holder,archive,res,name);
    if(!res || !name) {
        if(auto* active=gpufx::worldgeo::streamedLoad)++active->nullHolder;
        return r;
    }
    raycache::Name(res,name);
    AcquireSRWLockShared(&dataLock);
    const bool ours=!blockCopies.empty() && std::any_of(blockCopies.begin(),blockCopies.end(),
                                                         [&](const auto& e){ return e.second->res==res; });
    ReleaseSRWLockShared(&dataLock);
    if(!ours)return r;
    std::wstring held;
    for(int i=0;i<256 && Readable(name+i,2) && name[i];++i)held.push_back(name[i]);
    std::string model=terraindig::ModelName(held);
    AcquireSRWLockExclusive(&dataLock);
    resNames[res]=std::move(model);
    ReleaseSRWLockExclusive(&dataLock);
    return r;
}

// ------------------------------------------------------------------------------ placement: attach / the destructor
void ReleaseChunks(Placed& p) noexcept;
void HandOn(Placed& p) noexcept;
// A new map can reuse an instance number for a different kind of piece.
// Drop a previous owner before replacing its pending and published tables.
void ReplacePlacement(Placed& p) noexcept {
    if(p.fmex || p.block) {
        HandOn(p);
        const auto old=byFmex.find(p.fmex);
        if(old!=byFmex.end() && old->second==p.instance)byFmex.erase(old);
    }
    p=Placed{};
}

void __fastcall AttachHook(void* self) {
    reinterpret_cast<AttachFn>(nextAttach)(self);
    auto* fmex=static_cast<unsigned char*>(self);
    if(StreamWorldFmexAttached(fmex))return;   // a streamed block: streamworld.cpp moves and shapes it, never dug here
    const auto d=CurrentDestruct();
    if(!d || !Readable(fmex+kFmexMatrix,64))return;
    float m[16];
    std::memcpy(m,fmex+kFmexMatrix,sizeof m);
    if(!Upright(m))return;
    std::vector<std::uint32_t> placements(d->pieces.size(),0);
    for(const auto& in:d->instances)if(in.piece<placements.size())++placements[in.piece];
    // The instance is the one at this Fmex's position whose piece its chunks are (FmbIsPiece): several FMBs may be
    // placed at one position (IG_HEIGEN507: five at 0 0 0). FieldRender::Initialize built and copied the chunks in the
    // constructor (BuildHook), before this.
    unsigned char* fr=fmex+kFieldRender;
    unsigned char* arr=nullptr;
    std::size_t n=0;
    if(Readable(fr,0x20)) {
        arr=*reinterpret_cast<unsigned char**>(fr+8);
        n=*reinterpret_cast<std::size_t*>(fr+0x18);
        if(!arr || n>0x100000 || !Readable(arr,n*16)){arr=nullptr;n=0;}
    }
    std::uint32_t here=0,found=0,at=0;
    AcquireSRWLockShared(&dataLock);
    for(std::uint32_t i=0;i<d->instances.size();++i) {
        const auto& in=d->instances[i];
        if(in.piece>=placements.size() || placements[in.piece]!=1 || (in.flags&terraindig::kInstanceTilted) ||
           d->pieces[in.piece].kind!=terraindig::kPieceFmb)continue;
        if(std::fabs(in.pos[0]-m[12])>0.05f || std::fabs(in.pos[1]-m[13])>0.05f || std::fabs(in.pos[2]-m[14])>0.05f)continue;
        ++here;
        const bool mine=terraindig::FmbIsPiece(*d,d->pieces[in.piece],[&](std::uint32_t chunk,std::uint32_t* verts,float* lo,float* hi) {
            if(chunk>=n)return false;
            const auto it=copies.find(*reinterpret_cast<unsigned char**>(arr+static_cast<std::size_t>(chunk)*16));
            if(it==copies.end())return false;
            *verts=static_cast<std::uint32_t>(it->second->verts.size());
            std::memcpy(lo,it->second->lo,sizeof it->second->lo);std::memcpy(hi,it->second->hi,sizeof it->second->hi);
            return true;
        });
        if(mine){++found;at=i;}
    }
    ReleaseSRWLockShared(&dataLock);
    if(found!=1) {
        if(here && logs++<kMostLogs)
            Log("TERRAINDIG Fmex %p at %.1f %.1f %.1f (%zu chunks): its chunks are the pieces of %u of the %u instances "
                "there: not dug",self,static_cast<double>(m[12]),static_cast<double>(m[13]),static_cast<double>(m[14]),n,
                found,here);
        return;
    }
    {
        const std::uint32_t i=at;
        const auto& in=d->instances[i];
        AcquireSRWLockExclusive(&placeLock);
        Placed& p=placed[i];
        ReplacePlacement(p);
        p.fmex=fmex;p.instance=i;p.piece=in.piece;p.d=d;
        std::memcpy(p.m,m,sizeof m);
        byFmex[fmex]=i;
        ReleaseSRWLockExclusive(&placeLock);
        if(logs++<kMostLogs)Log("TERRAINDIG piece %s placed (instance %u, Fmex %p at %.1f %.1f %.1f)",
                                terraindig::PieceName(*d,d->pieces[in.piece]),i,self,static_cast<double>(m[12]),
                                static_cast<double>(m[13]),static_cast<double>(m[14]));
        return;
    }
}

void ReleaseWrapper(unsigned char* w) noexcept {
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
void FreePublished(Published& p) noexcept {
    if(p.rec) {   // a block's geometry object: its own buffers (the input layouts are the original's, borrowed)
        if(p.image){ReleaseWrapper(p.image+kGeomVb);ReleaseWrapper(p.image+kGeomIb);}
        _aligned_free(p.image);
        p.image=nullptr;
        return;
    }
    if(p.image)ReleaseWrapper(p.image+kChunkVb);
    for(std::size_t i=0;p.meshes && i<p.nmesh;++i)ReleaseWrapper(p.meshes+i*kMeshSize+kMeshIb);
    _aligned_free(p.meshes);_aligned_free(p.image);
    p.meshes=p.image=nullptr;
}

// The native renderer reads count and geometry separately. Order these
// fields defensively for destruction; the normal path also needs the frame
// fence to keep both reads in the same version.
void PointNow(unsigned char* at,const landing::Target& target) noexcept {
    if(target.mesh) {
        auto* count=reinterpret_cast<volatile LONG*>(at+kRecIndexCount);
        landing::PointRecord(static_cast<std::uint32_t>(*count),target,
            [&](unsigned char* geo){InterlockedExchangePointer(reinterpret_cast<void* volatile*>(at+kRecGeom),geo);},
            [&](std::uint32_t n){InterlockedExchange(count,static_cast<LONG>(n));});
    } else InterlockedExchangePointer(reinterpret_cast<void* volatile*>(at+kChunkSelf),target.geometry);
}
landing::Target Stock(const Published& pub) noexcept {
    return pub.rec ? landing::Target{pub.geom0,pub.count0,true} : landing::Target{pub.chunk,0,false};
}
// Dtor / re-attach can run on the loader. Detach before the record goes,
// never wait for a fence here and never release wrappers on this thread.
void ReleaseChunks(Placed& p) noexcept {
    for(auto& item:p.published) {
        p.draws.Cancel(item.first);
        PointNow(item.first,Stock(*item.second));
        retired.Hold(item.second);
    }
    p.published.clear();
    // A no-cut rebuild can have erased its published image already.
    // Its queued return still names a live record, but only until now.
    p.draws.LeaveNow(&PointNow);
    if(retired.HasHeld())drawsDue.store(true,std::memory_order_release);
}
const unsigned char* HavokWorld() noexcept;
const unsigned char* Body(const unsigned char* world,std::uint32_t id,const void* shape=nullptr) noexcept;
// Pending restoration can outlive a placement. Check its original
// world, body generation and root shape before touching stored pointers.
bool FieldCurrent(const Field& f) noexcept {
    if(!f.world || !f.top)return false;
    const auto world=HavokWorld();
    return world==f.world && Body(world,f.body,f.top);
}
// Destroys cached collision pairs / contact manifolds on `bodyId` and wakes sleeping bodies in its region (hknpWorld write
// interface slot 47 = 0xE4F1D0(world+0x18, bodyId, 0) -> 0xDAC370 -> collisionCacheManager::destroyCollisionCachesForBodies).
// Required whenever a compound instance's kInstanceEnabled bit changes, else narrowphase (0xED5C5C) dereferences null m_shape
// returned for a cached disabled shape key.
void RebuildBody(const unsigned char* world,std::uint32_t bodyId) noexcept {
    if(!world || !Body(world,bodyId))return;
    unsigned char* const write=const_cast<unsigned char*>(world)-8;   // HavokWorld() returns holder+0x20; write interface is +0x18
    if(!Readable(write,8) || At<const unsigned char*>(write,0)!=image+kWorldWriteVtbl)return;
    reinterpret_cast<void(__fastcall*)(void*,std::uint32_t,int)>(image+kRebuildBody)(write,bodyId,0);
}
// Havok as it was (placeLock held; the game thread, outside the physics step): the field's samples and the ground mesh
// instances' flags.
void PutBack(Undo& u) noexcept {
    if(!u.Empty() && !FieldCurrent(u.field)){u=Undo{};return;}
    if(!u.samples.empty() && u.field.storage && u.si1>=0) {
        for(const auto& s:u.samples)u.field.storage[s.first]=s.second;
        reinterpret_cast<UpdateRegionFn>(image+kUpdateRegion)(u.field.shape,u.si0,u.sj0,u.si1,u.sj1);
    }
    if(!u.instances.empty()) {
        for(const auto& s:u.instances)*reinterpret_cast<std::uint16_t*>(s.first+kInstanceFlags)=s.second;
        if(const unsigned char* world=HavokWorld())
            for(const std::uint32_t id:u.instanceBodies)RebuildBody(world,id);
    }
    u.samples.clear();u.instances.clear();u.instanceBodies.clear();u.si0=u.sj0=INT_MAX;u.si1=u.sj1=-1;
}
// The piece whole again here (placeLock held; the game thread): chunks, field, instances, its grid and what it applied.
void Restore(Placed& p) noexcept {
    ReleaseChunks(p);
    PutBack(p.undo);
    p.depths.clear();p.brokenPaving.clear();
    p.depthHash=0;
    Forget(p);
    p.applied=terraindig::net::Applied{};
}
// A placement leaving (its destructor, or placed again; placeLock held, any thread): its chunks drawn from themselves,
// its Havok undo handed to the game thread (pending), which puts it back before anything else digs there.
void HandOn(Placed& p) noexcept {
    ReleaseChunks(p);
    if(!p.undo.Empty()) {
        Log("TERRAINDIG instance %u: %zu dug points left to put back (the piece leaves)",p.instance,p.depths.size());
        pending.push_back(std::move(p.undo));
        p.undo=Undo{};
    }
    p.depths.clear();p.brokenPaving.clear();
    p.depthHash=0;
    Forget(p);
}
// The game thread: what leaving placements left, put back.
void PutBackPending() noexcept {
    for(Undo& u:pending)PutBack(u);
    pending.clear();
}

void* __fastcall DtorHook(unsigned char* self,unsigned flags) {
    StreamWorldFmexGone(self);
    AcquireSRWLockExclusive(&placeLock);
    const auto it=byFmex.find(self);
    if(it!=byFmex.end()) {
        const auto pt=placed.find(it->second);
        if(pt!=placed.end() && pt->second.fmex==self) {
            HandOn(pt->second);
            placed.erase(pt);
        }
        byFmex.erase(it);
    }
    ReleaseSRWLockExclusive(&placeLock);
    // The piece's chunks leave with it: their copies go (an address may come back as another chunk).
    unsigned char* fr=self+kFieldRender;
    if(Readable(fr,0x20)) {
        auto* arr=*reinterpret_cast<unsigned char**>(fr+8);
        const std::size_t n=*reinterpret_cast<std::size_t*>(fr+0x18);
        if(arr && n && n<0x100000 && Readable(arr,n*16)) {
            AcquireSRWLockExclusive(&dataLock);
            for(std::size_t i=0;i<n;++i)copies.erase(*reinterpret_cast<unsigned char**>(arr+i*16));
            ReleaseSRWLockExclusive(&dataLock);
        }
    }
    return reinterpret_cast<DtorFn>(nextDtor)(self,flags);
}

// A model resource going (sgm::res::ModelResource's deleting destructor): a block drawn through one of its mesh records
// is put back whole first (its records and their geometry go with it), its Havok undo handed to the tick, and it is
// resolved again on its next dig (a model loaded again builds new records); the records' copies go.
void* __fastcall ModelResDtorHook(unsigned char* self,unsigned flags) {
    raycache::Drop(self);
    AcquireSRWLockShared(&dataLock);
    const bool any=!blockCopies.empty(),named=resNames.count(self)!=0;
    ReleaseSRWLockShared(&dataLock);
    if(named) {
        AcquireSRWLockExclusive(&dataLock);
        resNames.erase(self);
        ReleaseSRWLockExclusive(&dataLock);
    }
    std::set<unsigned char*> recs;
    if(any && Readable(self+kResObjects,0x10)) {
        auto* objs=At<unsigned char*>(self,kResObjects);
        const std::uint32_t nobj=At<std::uint32_t>(self,kResObjectCount);
        if(objs && nobj && nobj<0x10000 && Readable(objs,static_cast<std::size_t>(nobj)*kObjSize)) {
            AcquireSRWLockShared(&dataLock);
            for(std::uint32_t o=0;o<nobj;++o) {
                const unsigned char* ob=objs+static_cast<std::size_t>(o)*kObjSize;
                auto* meshes=At<unsigned char*>(ob,kObjMeshes);
                const std::uint32_t n=At<std::uint32_t>(ob,kObjMeshCount);
                for(std::uint32_t k=0;meshes && k<n && k<0x10000;++k)
                    if(blockCopies.count(meshes+static_cast<std::size_t>(k)*kRecSize))recs.insert(meshes+static_cast<std::size_t>(k)*kRecSize);
            }
            ReleaseSRWLockShared(&dataLock);
        }
    }
    if(!recs.empty()) {
        AcquireSRWLockExclusive(&placeLock);
        for(auto& e:placed) {
            Placed& p=e.second;
            if(!p.block || std::none_of(p.chunks.begin(),p.chunks.end(),[&](unsigned char* r){ return recs.count(r)!=0; }))continue;
            HandOn(p);
            p.applied=terraindig::net::Applied{};   // brought to the room's ledger again once resolved on the new build
            p.resolved=p.usable=p.levelled=false;p.unlevelled={};
            p.chunks.clear();p.leaves.clear();p.blocks.clear();
        }
        ReleaseSRWLockExclusive(&placeLock);
        AcquireSRWLockExclusive(&dataLock);
        for(unsigned char* r:recs)blockCopies.erase(r);
        ReleaseSRWLockExclusive(&dataLock);
    }
    return reinterpret_cast<ModelResDtorFn>(nextModelResDtor)(self,flags);
}

// ------------------------------------------------------------------------------- resolving a placement (game thread)
const unsigned char* HavokWorld() noexcept {
    const auto g=At<unsigned char*>(image,kHavokGlobal);
    if(!Readable(g,0x70))return nullptr;
    const auto holder=At<unsigned char*>(g,0x68);
    if(!holder || !Readable(holder+0x20,kWorldBodyCount+4))return nullptr;
    const unsigned char* world=holder+0x20;
    return At<const unsigned char*>(world,0)==image+kWorldVtbl ? world : nullptr;
}
const unsigned char* Body(const unsigned char* world,std::uint32_t id,const void* shape) noexcept {
    const std::uint32_t index=id&terraindig::hk::kSlotMask;
    const auto bodies=At<const unsigned char*>(world,kWorldBodies);
    if(!bodies || index==terraindig::hk::kSlotMask || index>=At<std::uint32_t>(world,kWorldBodyCount))return nullptr;
    const unsigned char* b=bodies+static_cast<std::size_t>(index)*kBodySize;
    return Readable(b,kBodySize) && terraindig::hk::SameBody(b,id,shape) ? b : nullptr;
}
// The piece's height field underlay: the field in the placement's space that is the one the installer wrote for the
// piece's model (Piece::field: its first sample, steps and samples; terraindig::FieldIs). The field is one instance of
// the model's merged compound (terraindig::hk: the game merges a model's bodies when it builds them, the underlay a
// compound of one instance that carries its place, pylib/map_underlay.py wrap), or a body of its own when it is the
// model's only shape: every body's shape tree is walked. Two fields matching (two models' fields on one spot) are
// refused: which one the piece's ground lies on cannot be told.
struct FieldSearch { std::size_t seen=0,aligned=0,matching=0; float x0=0.0f,z0=0.0f; std::int32_t resX=0,resZ=0; };
float SampleHeight(const Placed& p,std::int32_t i,std::int32_t j) noexcept;
// The placement's field as installed (its samples before this placement wrote any), in the model's space on its grid.
std::shared_ptr<const terraindig::FieldHeights> OriginalField(const Placed& p) {
    auto f=std::make_shared<terraindig::FieldHeights>();
    f->nx=p.undo.field.resX;f->nz=p.undo.field.resZ;
    f->h.resize(static_cast<std::size_t>(f->nx)*static_cast<std::size_t>(f->nz));
    for(std::int32_t j=0;j<f->nz;++j)
        for(std::int32_t i=0;i<f->nx;++i)f->h[static_cast<std::size_t>(j)*static_cast<std::size_t>(f->nx)+static_cast<std::size_t>(i)]=SampleHeight(p,i,j);
    return f;
}
bool FindField(Placed& p,FieldSearch* fs) noexcept {
    *fs=FieldSearch{};
    const unsigned char* world=HavokWorld();
    if(!world)return false;
    const auto bodies=At<const unsigned char*>(world,kWorldBodies);
    const std::uint32_t count=At<std::uint32_t>(world,kWorldBodyCount);
    const terraindig::Field& want=p.d->pieces[p.piece].field;
    const auto readable=[](const void* q,std::size_t n){ return Readable(q,n); };
    for(std::uint32_t k=0;bodies && k<count && k<0x400000;++k) {
        const unsigned char* b=bodies+static_cast<std::size_t>(k)*kBodySize;
        if(!Readable(b,kBodySize))continue;
        const auto id=terraindig::hk::BodyIdAtSlot(b,k);
        if(id==terraindig::hk::kInvalidBody)continue;
        auto* top=At<unsigned char*>(b,kBodyShape);
        if(!top)continue;
        terraindig::hk::Pose pose;
        for(int col=0;col<3;++col)for(int e=0;e<4;++e)pose.r[col*4+e]=reinterpret_cast<const float*>(b)[col*4+e];
        std::memcpy(pose.t,b+kBodyPos,12);
        terraindig::hk::FindLeaves(top,pose,readable,[&](const unsigned char* leaf,const terraindig::hk::Pose& at) {
            auto* shape=const_cast<unsigned char*>(leaf);
            if(!Readable(shape,0xC0))return;
            auto* geom=At<unsigned char*>(shape,kShapeGeom);
            if(!geom || !Readable(geom,0x50) || At<const unsigned char*>(geom,0)!=image+kFieldGeomVtbl)return;
            ++fs->seen;
            if(at.scaled)return;   // a scaled instance: its samples are not the grid the dig writes
            const float* s=reinterpret_cast<const float*>(shape+kShapeIntToFloat);
            const std::int32_t resX=At<std::int32_t>(geom,kGeomResX),resZ=At<std::int32_t>(geom,kGeomResZ);
            auto* storage=At<std::uint16_t*>(geom,kGeomStorage);
            if(std::fabs(s[1]-1.0f)>1e-4f || !(s[0]>0.0f) || !(s[2]>0.0f) || resX<2 || resZ<2 || resX>0x10000 || resZ>0x10000 ||
               At<std::int32_t>(shape,kShapeIntSizeX)+1!=resX || At<std::int32_t>(geom,kGeomStorageSize)!=resX*resZ ||
               !storage || !Readable(storage,static_cast<std::size_t>(resX)*static_cast<std::size_t>(resZ)*2,true))return;
            // The field's rotation in the world must be the placement's (the field's axes along the piece's).
            bool aligned=true;
            for(int col=0;col<3;++col)for(int e=0;e<3;++e)aligned=aligned && std::fabs(at.r[col*4+e]-p.m[col*4+e])<1e-3f;
            if(!aligned)return;
            float local[3],room[3];
            terrainFrame.ToRoom(at.t,room);
            ToModel(p.m,room,local);
            if(std::fabs(local[1])>1.0f)return;
            ++fs->aligned;
            if(!terraindig::FieldIs(want,local[0],local[2],s[0],s[2],resX,resZ)) {
                // the nearest by its first sample, for the log
                const float off=std::fabs(local[0]-want.x0)+std::fabs(local[2]-want.z0);
                if(!fs->resX || off<std::fabs(fs->x0-want.x0)+std::fabs(fs->z0-want.z0)){fs->x0=local[0];fs->z0=local[2];fs->resX=resX;fs->resZ=resZ;}
                return;
            }
            if(++fs->matching>1)return;
            p.undo.field={top,shape,storage,resX,resZ,At<float>(geom,kGeomScale),At<float>(geom,kGeomOffset),local[1],id,world};
            p.grid={local[0],local[2],s[0],s[2],resX,resZ};
        });
    }
    if(fs->matching==1)return true;
    p.undo.field={};
    return false;
}
// Why FindField found no field of the piece (a line ending ": not dug"). `what`: after the instance number.
void LogNoField(const Placed& p,const char* what,const FieldSearch& fs) noexcept {
    const terraindig::Field& w=p.d->pieces[p.piece].field;
    if(!w.resX){Log("TERRAINDIG instance %u%s: its piece has no underlay field in the dig data: not dug",p.instance,what);return;}
    if(fs.matching>1) {
        Log("TERRAINDIG instance %u%s: %zu height fields match its field %ux%u at %.2f %.2f: which one is its ground cannot be "
            "told: not dug",p.instance,what,fs.matching,w.resX,w.resZ,static_cast<double>(w.x0),static_cast<double>(w.z0));
        return;
    }
    Log("TERRAINDIG instance %u%s: none of %zu height fields (%zu along the placement) is its field %ux%u step %.3f x %.3f at "
        "%.2f %.2f (the nearest: %dx%d at %.2f %.2f): not dug",p.instance,what,fs.seen,fs.aligned,w.resX,w.resZ,
        static_cast<double>(w.sx),static_cast<double>(w.sz),static_cast<double>(w.x0),static_cast<double>(w.z0),fs.resX,fs.resZ,
        static_cast<double>(fs.x0),static_cast<double>(fs.z0));
}
// A block's meshes: each MeshLeaf the one copy the build hook took of it in the piece's own model (the resource whose
// holder was made under the piece's name: a block's placements are each another model of the same meshes, and two
// models may share a mesh; the same counts, stride and box; a second copy in it is refused), its record still drawing
// the geometry the copy saw built.
bool ResolveBlockMeshes(Placed& p) noexcept {
    const terraindig::Piece& c=p.d->pieces[p.piece];
    std::uint32_t missing=0,twice=0,strips=0,uncut=0;
    AcquireSRWLockShared(&dataLock);
    for(std::uint32_t k=0;k<c.leafCount;++k) {
        const terraindig::MeshLeaf& ml=p.d->meshes[c.firstLeaf+k];
        if(ml.topology!=terraindig::kTopologyList){++strips;continue;}
        std::shared_ptr<const BlockCopy> found;
        std::uint32_t n=0;
        for(const auto& e:blockCopies) {
            const BlockCopy& b=*e.second;
            const auto named=resNames.find(b.res);
            if(named!=resNames.end() && terraindig::BlockMeshMatches(terraindig::PieceName(*p.d,c),named->second,b.mesh.Verts(),
                                                                       b.mesh.tris.size(),b.mesh.stride,b.lo,b.hi,ml)){found=e.second;++n;}
        }
        if(n!=1 || !Readable(found->rec,kRecSize,true) || At<unsigned char*>(found->rec,kRecGeom)!=found->geom ||
           !Readable(found->geom,kGeomSize)){++(n>1 ? twice : missing);continue;}
        if(!terraindig::mdb::Cuttable(found->mesh)){++uncut;continue;}
        auto l=std::make_shared<LeafCopy>();
        l->device=found->device;
        l->hardness=terraindig::Hardness(*p.d,p.piece,k);
        l->verts=terraindig::mdb::ModelVertices(found->mesh,ml.m);
        if(l->verts.size()!=ml.verts){++uncut;continue;}
        l->meshes.push_back(found->mesh.tris);
        l->grids.resize(1);
        for(int a=0;a<3;++a){l->lo[a]=l->verts[0].p[a];l->hi[a]=l->verts[0].p[a];}
        for(const Vertex& v:l->verts)for(int a=0;a<3;++a){l->lo[a]=std::min(l->lo[a],v.p[a]);l->hi[a]=std::max(l->hi[a],v.p[a]);}
        l->surface.Build(l->verts,l->meshes);
        p.chunks.push_back(found->rec);p.leaves.push_back(std::move(l));p.blocks.push_back(found);
    }
    ReleaseSRWLockShared(&dataLock);
    if(missing || twice || strips || uncut || p.chunks.empty()) {
        Log("TERRAINDIG instance %u (block %s): of %u meshes %u without their copy, %u matched twice, %u strips, %u not cuttable: not dug",
            p.instance,terraindig::PieceName(*p.d,c),c.leafCount,missing,twice,strips,uncut);
        p.chunks.clear();p.leaves.clear();p.blocks.clear();
        return false;
    }
    return true;
}
bool Resolve(Placed& p) noexcept {
    if(p.resolved)return p.usable;
    p.resolved=true;p.fieldAway=false;
    const double t0=NowMs();
    const terraindig::Piece& c=p.d->pieces[p.piece];
    if(p.block) {
        if(!ResolveBlockMeshes(p))return false;
        FieldSearch fs;
        if(!FindField(p,&fs)) {
            p.fieldAway=!terrainFrame.AtHome();
            char what[96];
            std::snprintf(what,sizeof what," (block %s)",terraindig::PieceName(*p.d,c));
            LogNoField(p,what,fs);
            return false;
        }
        Log("TERRAINDIG instance %u (block %s): %zu meshes, field %dx%d step %.3f x %.3f at %.2f %.2f %.2f (model), resolved in "
            "%.1f ms",p.instance,terraindig::PieceName(*p.d,c),p.chunks.size(),p.undo.field.resX,p.undo.field.resZ,
            static_cast<double>(p.grid.sx),static_cast<double>(p.grid.sz),static_cast<double>(p.grid.x0),
            static_cast<double>(p.undo.field.yBase),static_cast<double>(p.grid.z0),NowMs()-t0);
        p.layers=std::make_shared<const GroundLayers>(p.leaves);
        p.field=OriginalField(p);
        p.surfaceSamples.Reset(p.grid);
        p.usable=true;
        return true;
    }
    unsigned char* fr=p.fmex+kFieldRender;
    if(!Readable(fr,0x20)){Log("TERRAINDIG instance %u: no FieldRender: not dug",p.instance);return false;}
    auto* arr=*reinterpret_cast<unsigned char**>(fr+8);
    const std::size_t n=*reinterpret_cast<std::size_t*>(fr+0x18);
    if(!arr || !n || n>0x100000 || !Readable(arr,n*16)){Log("TERRAINDIG instance %u: no chunks: not dug",p.instance);return false;}
    AcquireSRWLockShared(&dataLock);
    std::uint32_t missing=0;
    for(std::uint32_t k=0;k<c.leafCount;++k) {
        const terraindig::Leaf& l=p.d->leaves[c.firstLeaf+k];
        unsigned char* chunk=l.chunk<n ? *reinterpret_cast<unsigned char**>(arr+static_cast<std::size_t>(l.chunk)*16) : nullptr;
        const auto it=chunk ? copies.find(chunk) : copies.end();
        if(it==copies.end() || it->second->verts.size()!=l.verts || !Readable(chunk,kChunkSize,true)){++missing;continue;}
        p.chunks.push_back(chunk);p.leaves.push_back(it->second);
    }
    ReleaseSRWLockShared(&dataLock);
    if(missing || p.chunks.empty()) {
        Log("TERRAINDIG instance %u: %u of %u leaves without their copy: not dug",p.instance,missing,c.leafCount);
        return false;
    }
    FieldSearch fs;
    if(!FindField(p,&fs)) {
        p.fieldAway=!terrainFrame.AtHome();
        LogNoField(p,"",fs);
        return false;
    }
    Log("TERRAINDIG instance %u: %zu leaves, field %dx%d step %.3f x %.3f at %.2f %.2f %.2f (model), %s, resolved in %.1f ms",
        p.instance,p.chunks.size(),p.undo.field.resX,p.undo.field.resZ,static_cast<double>(p.grid.sx),
        static_cast<double>(p.grid.sz),static_cast<double>(p.grid.x0),static_cast<double>(p.undo.field.yBase),
        static_cast<double>(p.grid.z0),p.undo.field.top==p.undo.field.shape ? "a body of its own" : "in the model's compound",
        NowMs()-t0);
    p.layers=std::make_shared<const GroundLayers>(p.leaves);
    p.field=OriginalField(p);
    p.surfaceSamples.Reset(p.grid);
    p.usable=true;
    return true;
}

// The piece's height field at hand (the game thread, placeLock held). Where nothing is dug its meshes have no copy and it
// never resolves; its field is there all the same. Asked before that is in the world a failure is not kept, only not looked into again
// at once (every body is gone through for it): the first is told, and the first crater finds out for itself.
bool Levelled(Placed& p) noexcept {
    if(p.levelled || p.usable)return p.undo.field.storage!=nullptr;
    if(!p.d->pieces[p.piece].field.resX || !p.unlevelled.Due(GameFrame()))return false;     // the first: it has none, ever
    FieldSearch fs;
    if(!FindField(p,&fs)) {
        if(p.unlevelled.Failed(GameFrame()))LogNoField(p," (its level)",fs);
        return false;
    }
    p.levelled=true;
    if(Digging() && !p.resolved && !Resolve(p))p.resolved=false;
    return p.undo.field.storage!=nullptr;
}

// ------------------------------------------------------------------------------------------------ the dig itself
bool Surface(const Placed& p,float x,float z,float* y) noexcept {
    return p.layers && LowestOver(*p.layers,x,z,y);
}
float GridSurface(Placed& p,std::int32_t i,std::int32_t j,float x,float z) noexcept {
    return p.surfaceSamples.At(i,j,[&]{
        return DigSurface(*p.layers,x,z);
    });
}

void BeginGrassRegion(Placed& p,const terraindig::grass::Rect& region) {
    const auto& g=p.grid;
    float xmin=INFINITY,zmin=INFINITY,xmax=-INFINITY,zmax=-INFINITY;
    // A changed vertex also changes the four incident cells. Projects an upright
    // placement's rectangle to world space, including quarter-turned stock pieces.
    for(int j:{region.j0-1,region.j1+1})for(int i:{region.i0-1,region.i1+1}) {
        const float local[3]={g.x0+static_cast<float>(i)*g.sx,0,g.z0+static_cast<float>(j)*g.sz};
        float world[3];ToWorld(p.m,local,world);
        xmin=std::min(xmin,world[0]);xmax=std::max(xmax,world[0]);
        zmin=std::min(zmin,world[2]);zmax=std::max(zmax,world[2]);
    }
    p.grassCursor=grass->index.Begin(xmin,zmin,xmax,zmax);
}
bool UpdateGrassRegion(Placed& p) {
    return grass->index.Update(p.grassContacts,*p.grassCursor,64,[&](const float* root,terraindig::grass::Contact old) {
        float local[3];
        ToModel(p.m,root,local);
        return terraindig::grass::Recheck(old,std::fabs(terraindig::grass::RootDepth(p.grid,p.depths,local[0],local[2]))>0.01f,[&] {
            float base;
            return Surface(p,local[0],local[2],&base) && std::fabs(base-local[1])<=kFieldMismatch;
        });
    });
}

void UpdateGrass(Placed& p,const std::vector<std::uint32_t>& changedSurfaceKeys) {
    if(!grassHook || changedSurfaceKeys.empty())return;
    grassWanted=true;
    for(const auto key:changedSurfaceKeys)p.grassDirty.Add(key);
    if(grass && !p.grassScheduled){grassWork.push_back(p.instance);p.grassScheduled=true;}
}

// Build the card index once, after map::sync::grass_init. If a delayed load
// replaces the renderer's storage, replay the current terrain state on its new IDs.
void RefreshGrass() {
    if(!grassWanted) {
        const auto& cfg=Cfg();
        if(!grassHook || ((placed.empty() || !Digging()) && !(cfg.enabled && cfg.windSound)))return;
        grassWanted=true;   // start reading roots during the map's first frames, before the first crater
    }
    const auto root=At<const unsigned char*>(image,0x20B2990);
    const auto resources=Readable(root,0x40) ? At<const unsigned char*>(root,0x38) : nullptr;
    const auto renderer=Readable(resources,0x90) ? At<const unsigned char*>(resources,0x88) : nullptr;
    const bool valid=Readable(renderer,0x20);
    const auto records=valid ? At<const unsigned char*>(renderer,8) : nullptr;
    const auto n=valid ? At<std::size_t>(renderer,0x18) : 0;
    constexpr std::size_t stride=0x30,maxCards=4u<<20;
    if(!n || n>maxCards || !records) {
        if(grass)PublishGrass(nullptr);
        return;
    }
    if(!grass || grass->renderer!=renderer || grass->records!=records || grass->count!=n)
        PublishGrass(std::make_shared<GrassCards>(renderer,records,n));
    const double end=NowMs()+0.2;
    if(grass->indexed<n) {
        // Never keep a native card pointer on a worker or carry a renderer's
        // records across a replacement. Index bounded slices on the game thread.
        do {
            const auto begin=grass->indexed,limit=std::min(n,begin+256);
            if(!Readable(records+stride*begin,(limit-begin)*stride)){PublishGrass(nullptr);return;}
            for(auto id=begin;id<limit;++id) {
                terraindig::grass::Card card{};
                std::memcpy(card.position,records+stride*id,sizeof(card.position));
                card.id=static_cast<std::uint32_t>(id);
                grass->index.Add(card);
            }
            grass->indexed=limit;
        } while(grass->indexed<n && NowMs()<end);
        if(grass->indexed<n)return;
    }
    while(!grassWork.empty() && NowMs()<end) {
        const auto instance=grassWork.front();
        grassWork.pop_front();
        const auto it=placed.find(instance);
        if(it==placed.end())continue;
        auto& p=it->second;
        if(!p.grassCursor) {
            terraindig::grass::Rect region{};
            if(!p.grassDirty.Pop(region)){p.grassScheduled=false;continue;}
            BeginGrassRegion(p,region);
        }
        if(UpdateGrassRegion(p))p.grassCursor.reset();
        p.grassScheduled=p.grassCursor.has_value() || !p.grassDirty.Empty();
        if(p.grassScheduled)grassWork.push_back(instance);
    }
}
// A placed piece's ground at a point of its model: as the map has it, and now.
bool HeightsAt(const Placed& p,float x,float z,buildingground::Heights& h) {
    const auto& field=p.undo.field;
    return buildingground::FieldHeights(p.grid,x,z,[&](int i,int j) {
        const auto at=static_cast<std::uint32_t>(j)*field.resX+static_cast<std::uint32_t>(i);
        const auto now=field.storage[at];
        const auto saved=p.undo.samples.find(at);
        const auto orig=saved==p.undo.samples.end() ? now : saved->second;
        return buildingground::Heights{orig*field.hScale+field.hOff+field.yBase,now*field.hScale+field.hOff+field.yBase};
    },h);
}
float SampleHeight(const Placed& p,std::int32_t i,std::int32_t j) noexcept {
    const std::uint32_t at=static_cast<std::uint32_t>(j)*static_cast<std::uint32_t>(p.undo.field.resX)+static_cast<std::uint32_t>(i);
    const auto it=p.undo.samples.find(at);
    const std::uint16_t s=it!=p.undo.samples.end() ? it->second : p.undo.field.storage[at];
    return static_cast<float>(s)*p.undo.field.hScale+p.undo.field.hOff+p.undo.field.yBase;
}
int HardnessAt(const Placed& p,float x,float z) noexcept {
    {
        const float m[3]={x,0.0f,z};
        float w[3];
        ToWorld(p.m,m,w);
        if(terraindig::HardFootprint(*p.d,w[0],w[2]))return 3;   // a building's base: the hardest ground, still dug
    }
    if(p.block) {
        int hardness=2;
        float y=0.0f;
        LowestOver(*p.layers,x,z,&y,&hardness);
        return hardness;
    }
    for(const auto& l:p.leaves) {
        if(x<l->lo[0] || x>l->hi[0] || z<l->lo[2] || z>l->hi[2])continue;
        for(const MeshGrid& g:l->grids) {
            if(g.layer.empty())continue;
            const float fi=std::floor((x-g.ox)/g.cx),fj=std::floor((z-g.oz)/g.cz);
            if(fi<0.0f || fj<0.0f || fi>=static_cast<float>(g.cols) || fj>=static_cast<float>(g.rows))continue;
            const std::uint8_t layer=g.layer[static_cast<std::size_t>(fj)*g.cols+static_cast<std::size_t>(fi)];
            return terraindig::Hardness(*p.d,p.piece,layer);
        }
    }
    return 3;
}

// The leaf's culling box grown over its dug geometry. L's model-space box (+0x10 centre, +0x20 half extents) and the
// umbra object's OBB (+0xB0, rows: half x / y / z times the world matrix's rows +0x100, then the centre placed) are
// the stock build's, tight on the original vertices (docs/re/map-redesign-re-fmbrt.md 1.5): a crater below them (8 m
// deep and more) is culled whenever only the crater is in view, the ground under the player not drawn at all while
// its collision holds him (live 2026-12-10). The render object L+0x30 passes the OBB to umbra through 0x11B30C0
// (Object::setObjectToCellMatrix, and the object's bounding sphere +0x50..+0x64), the call the game makes for every
// moving object, on the game thread. The box only grows: a leaf put back whole keeps the larger box (culled later).
// Store the union of the vertex bounds, not a copy of the matrix: a move
// of the origin in the same frame can change the actual native transform.
void LandDraws() noexcept {
    for(auto& entry:placed) {
        auto& p=entry.second;
        if(p.draws.Empty())continue;
        p.draws.Land([&](unsigned char* chunk,const landing::Draw& change) {
            if(change.bounds && !change.next.mesh && Readable(chunk,0x140,true)) {
                float* box=reinterpret_cast<float*>(chunk+kChunkBox);
                float* obb=reinterpret_cast<float*>(chunk+kChunkObb);
                const auto* world=reinterpret_cast<const float*>(chunk+kChunkWorld);
                const auto result=landing::GrowBox(box,obb,world,change.lo,change.hi);
                if(result==landing::Grow::kMismatch) {
                    static bool warned=false;
                    if(!warned)Log("TERRAINDIG instance %u leaf %zu: its umbra OBB is not its box over its world matrix: culling box left",
                                   p.instance,change.leaf);
                    warned=true;
                } else if(result==landing::Grow::kGrown) {
                    reinterpret_cast<void(__fastcall*)(void*,const float*)>(image+kUmbraPlace)(chunk+kChunkRender,obb);
                }
                if(change.next.geometry!=chunk) {
                    auto* g=change.next.geometry;
                    std::memcpy(g+kChunkBox,box,8*sizeof(float));
                    std::memcpy(g+kChunkObb,obb,16*sizeof(float));
                    std::memcpy(g+kChunkWorld,world,16*sizeof(float));
                }
            }
            PointNow(chunk,change.next);
            if(change.next.geometry==change.stock.geometry)++receipts.restores;
            else if(change.next.mesh)++receipts.meshes;
            else ++receipts.fields;
        });
    }
    retired.Landed(GameFrame());
    drawsDue.store(false,std::memory_order_release);
}
void AfterRender() noexcept {
    if(!drawsDue.load(std::memory_order_acquire))return;
    AcquireSRWLockExclusive(&placeLock);
    LandDraws();
    ReleaseSRWLockExclusive(&placeLock);
}
// A null replacement means no triangle was cut. Stage the original target
// before letting its last owner leave the map. Never free an image merely
// because a subsequent redraw superseded it before the first one landed.
bool StageDraw(Placed& p,std::size_t leaf,std::unique_ptr<Published> replacement,
               std::uint32_t count=0,const std::vector<Vertex>* verts=nullptr) noexcept {
    auto* const at=p.chunks[leaf];
    auto slot=p.published.find(at);
    if(!replacement && slot==p.published.end())return true;
    try {
        if(slot==p.published.end())slot=p.published.try_emplace(at).first;
        const auto stock=Stock(replacement ? *replacement : *slot->second);
        const auto target=replacement ? landing::Target{replacement->image,count,stock.mesh} : stock;
        auto& change=p.draws.Stage(at,target,stock,leaf);
        if(verts)for(const Vertex& v:*verts)change.Include(v.p);
    } catch(const std::bad_alloc&) {
        if(slot!=p.published.end() && !slot->second)p.published.erase(slot);
        if(replacement)FreePublished(*replacement);
        return false;
    }
    retired.Hold(slot->second);
    if(replacement)slot->second=std::move(replacement);
    else p.published.erase(slot);
    haveDraws=true;++receipts.staged;
    drawsDue.store(true,std::memory_order_release);
    return true;
}

// One leaf's dug geometry drawn: G, a copy of the chunk with buffers of its own, then L+0xF8 -> G.
bool Publish(Placed& p,std::size_t leaf,const std::vector<Vertex>& verts,const std::vector<DrawIndices>& indices) noexcept {
    unsigned char* chunk=p.chunks[leaf];
    const LeafCopy& c=*p.leaves[leaf];
    const std::size_t nmesh=c.meshes.size();
    auto* oldMeshes=*reinterpret_cast<unsigned char**>(chunk+kChunkMeshBegin);
    if(*reinterpret_cast<std::uint64_t*>(chunk+kChunkMeshCount)!=nmesh || !oldMeshes || !Readable(oldMeshes,nmesh*kMeshSize))
        return false;
    if(indices.size()!=nmesh || verts.empty() || verts.size()>UINT32_MAX/sizeof(Vertex))return false;
    std::unique_ptr<Published> pub(new(std::nothrow) Published);
    if(!pub)return false;
    pub->chunk=chunk;pub->nmesh=nmesh;
    pub->image=static_cast<unsigned char*>(_aligned_malloc(kChunkSize,16));
    pub->meshes=static_cast<unsigned char*>(_aligned_malloc(nmesh*kMeshSize,16));
    if(!pub->image || !pub->meshes){_aligned_free(pub->image);_aligned_free(pub->meshes);return false;}
    std::memcpy(pub->image,chunk,kChunkSize);
    *reinterpret_cast<unsigned char**>(pub->image+kChunkSelf)=pub->image;   // G's own +0xF8 at G (L's copied points at L)
    std::memcpy(pub->meshes,oldMeshes,nmesh*kMeshSize);
    // The wrappers of our own (their vtables kept, the rest empty as 0x115F850 leaves them), then built.
    std::memset(pub->image+kChunkVb+8,0,0x20);
    for(std::size_t i=0;i<nmesh;++i)std::memset(pub->meshes+i*kMeshSize+kMeshIb+8,0,0x20);
    reinterpret_cast<VbBuildFn>(image+kVbBuild)(pub->image+kChunkVb,c.device,static_cast<int>(verts.size()),
                                                static_cast<int>(sizeof(Vertex)),verts.data());
    bool built=*reinterpret_cast<void**>(pub->image+kChunkVb+0x20)!=nullptr;
    for(std::size_t i=0;i<nmesh && built;++i)built=indices[i].Build(pub->meshes+i*kMeshSize+kMeshIb,c.device);
    if(!built){FreePublished(*pub);return false;}
    // The mesh vector's pointers into the old array moved to ours.
    const auto lo=reinterpret_cast<std::uintptr_t>(oldMeshes),hi=lo+nmesh*kMeshSize;
    for(std::size_t off=kChunkMeshes;off<kChunkMeshes+0x20;off+=8) {
        auto& q=*reinterpret_cast<std::uintptr_t*>(pub->image+off);
        if(q>=lo && q<=hi)q=q-lo+reinterpret_cast<std::uintptr_t>(pub->meshes);
    }
    return StageDraw(p,leaf,std::move(pub),0,&verts);
}

// One block mesh's dug geometry drawn: G', a copy of the record's geometry object with a vertex and an index buffer
// of its own (the input layouts the original's), then the record's +0x58 / +0x18 at it. The draw reads both each
// frame: a larger count goes in after the geometry that has it, a smaller one before the geometry that has fewer.
bool PublishBlock(Placed& p,std::size_t leaf,const terraindig::mdb::RenderMesh& mesh,const DrawIndices& indices) noexcept {
    unsigned char* rec=p.chunks[leaf];
    const BlockCopy& b=*p.blocks[leaf];
    if(!indices.Count() || indices.Count()<b.count || mesh.bytes.size()>UINT32_MAX ||
       mesh.Verts()>INT_MAX || !Readable(b.geom,kGeomSize))return false;
    std::unique_ptr<Published> pub(new(std::nothrow) Published);
    if(!pub)return false;
    pub->rec=rec;pub->geom0=b.geom;pub->count0=b.count;
    pub->image=static_cast<unsigned char*>(_aligned_malloc(kGeomSize,16));
    if(!pub->image)return false;
    std::memcpy(pub->image,b.geom,kGeomSize);
    std::memset(pub->image+kGeomVb+8,0,0x20);
    std::memset(pub->image+kGeomIb+8,0,0x20);
    reinterpret_cast<VbBuildFn>(image+kVbBuild)(pub->image+kGeomVb,b.device,static_cast<int>(mesh.Verts()),
                                                static_cast<int>(mesh.stride),mesh.bytes.data());
    if(!*reinterpret_cast<void**>(pub->image+kGeomVb+0x20) || !indices.Build(pub->image+kGeomIb,b.device)) {
        FreePublished(*pub);
        return false;
    }
    return StageDraw(p,leaf,std::move(pub),static_cast<std::uint32_t>(indices.Count()));
}

// The placement's closable ground mesh instances (Placed::ground), listed once. Only this piece's own ground: the body
// that holds its field (the game merges a model's bodies into one compound, terraindig::hk), the only body the installer
// measured the gaps of (make_destruct_data.ground_gaps: the field's model's bodies). An instance standing off the field
// (a bridge, a slab, a cliff: one crater would take it whole) or not measured is left on.
void ListGround(Placed& p) noexcept {
    if(p.groundListed)return;
    p.groundListed=true;
    int high=0,edge=0,unmeasured=0;
    terraindig::hk::GroundInstances(p.undo.field.top,p.undo.field.shape,[](const void* q,std::size_t n){ return Readable(q,n); },
        [&](unsigned char* inst,std::uint32_t count,std::uint32_t index) {
            float gap=0.0f,box[4]={};
            if(!terraindig::GroundGap(*p.d,p.piece,count,index,&gap) || !terraindig::GroundBox(*p.d,p.piece,count,index,box)){++unmeasured;return;}
            if(!std::isfinite(gap)){++edge;return;}
            if(!(gap<=terraindig::kGapMost)){++high;return;}
            if(!(box[0]<=box[2] && box[1]<=box[3]))return;   // an empty instance
            Placed::GroundInstance g{inst,{box[0],box[1],box[2],box[3]}};
            p.ground.push_back(g);
        });
    if(logs++<kMostLogs)
        Log("TERRAINDIG instance %u: %zu ground mesh instances lie on the field (closed over craters); left on: %d stand "
            "more than %.1f m off it, %d reach past its edge, %d not measured by the dig data",p.instance,p.ground.size(),
            high,static_cast<double>(terraindig::kGapMost),edge,unmeasured);
}
// Every closable ground mesh instance whose box meets a quad around a newly dug grid point turned off: there the
// collision is the field minus the depths, and the render is flattened onto it (terraindig::Carve). The flag is read by
// the queries' and the narrow phase's walk of the compound each time; RebuildBody (0xE4F1D0) after it drops the cached
// collision pairs referencing the instance's shape keys.
void CloseGround(Placed& p,const std::vector<std::uint32_t>& dug,std::vector<std::array<float,4>>& closedBoxes) noexcept {
    if(dug.empty() || !p.undo.field.top)return;
    ListGround(p);
    float lo[2]={INFINITY,INFINITY},hi[2]={-INFINITY,-INFINITY};
    for(const std::uint32_t key:dug) {
        const float x=p.grid.x0+static_cast<float>(key&0xFFFF)*p.grid.sx,z=p.grid.z0+static_cast<float>(key>>16)*p.grid.sz;
        lo[0]=std::min(lo[0],x-p.grid.sx);hi[0]=std::max(hi[0],x+p.grid.sx);
        lo[1]=std::min(lo[1],z-p.grid.sz);hi[1]=std::max(hi[1],z+p.grid.sz);
    }
    int closed=0;
    for(const Placed::GroundInstance& g:p.ground) {
        if(!(g.box[0]<hi[0] && g.box[2]>lo[0] && g.box[1]<hi[1] && g.box[3]>lo[1]) || p.undo.instances.count(g.inst))continue;
        bool meets=false;
        for(const std::uint32_t key:dug) {
            const float x=p.grid.x0+static_cast<float>(key&0xFFFF)*p.grid.sx,z=p.grid.z0+static_cast<float>(key>>16)*p.grid.sz;
            if(g.box[0]<x+p.grid.sx && g.box[2]>x-p.grid.sx && g.box[1]<z+p.grid.sz && g.box[3]>z-p.grid.sz){meets=true;break;}
        }
        if(!meets || !Readable(g.inst,terraindig::hk::kInstanceSize,true))continue;
        auto& flags=*reinterpret_cast<std::uint16_t*>(g.inst+kInstanceFlags);
        if(!(flags&kInstanceEnabled))continue;
        p.undo.instances.emplace(g.inst,flags);
        flags=static_cast<std::uint16_t>(flags&~kInstanceEnabled);
        closedBoxes.push_back({g.box[0],g.box[1],g.box[2],g.box[3]});
        ++closed;
    }
    if(!closed)return;
    p.undo.instanceBodies.insert(p.undo.field.body);
    if(const unsigned char* world=HavokWorld())RebuildBody(world,p.undo.field.body);
    if(Cfg().debug)Log("TERRAINDIG instance %u: %d ground mesh instances closed over the crater",p.instance,closed);
}

// The piece now has its new voxel state. Only columns whose surface moved need collision or redraw work. The
// field's samples lowered to the depths (a point no longer dug: its original back), every ground mesh instance back
// when the piece is whole again. Handed on: the leaves over the box to the redraw worker (drawn once built,
// PublishRedrawn; a leaf left with no dug point drawn from itself again), the ground mesh instances over the dug
// points turned off (CloseGround). Returns the leaves asked.
struct CommitTimes { double grass=0,samples=0,physics=0,redraw=0; };
std::size_t Commit(Placed& p,const std::vector<std::uint32_t>& surfaceKeys,CommitTimes* times=nullptr) noexcept {
    if(surfaceKeys.empty())return 0;
    if(p.d && !p.d->props.empty())propsDirty.insert(p.instance);
    const double start=times ? NowMs() : 0;
    UpdateGrass(p,surfaceKeys);
    const double grassDone=times ? NowMs() : 0;
    std::int32_t i0=INT_MAX,j0=INT_MAX,i1=-1,j1=-1;
    RedrawJob dj;
    dj.kind=RedrawJob::kDelta;dj.epoch=p.epoch;dj.grid=p.grid;
    dj.layers=p.layers;dj.field=p.field;
    dj.delta.reserve(surfaceKeys.size());
    bool redrawRoad=false;
    auto& undo=p.undo;
    auto& field=undo.field;
    bool wrote=false;
    std::vector<std::uint32_t> dug;   // points dug now (CloseGround)
    for(const std::uint32_t key:surfaceKeys) {
        const auto i=static_cast<std::int32_t>(key&0xffffu),j=static_cast<std::int32_t>(key>>16);
        if(!terraindig::InGrid(p.grid,i,j))continue;
        i0=std::min(i0,i);j0=std::min(j0,j);i1=std::max(i1,i);j1=std::max(j1,j);
        const auto it=p.depths.find(key);
        const auto column=it==p.depths.end() ? terraindig::VoxelColumn{} : it->second;
        dj.delta.emplace_back(key,column);
        if(i>=field.resX || j>=field.resZ)continue;
        const auto at=static_cast<std::uint32_t>(j)*static_cast<std::uint32_t>(field.resX)+static_cast<std::uint32_t>(i);
        std::uint16_t sample;
        if(p.block && GridSurface(p,i,j,p.grid.x0+i*p.grid.sx,p.grid.z0+j*p.grid.sz)==-INFINITY) {
            redrawRoad=true;
            if(column.Layers())p.brokenPaving.insert(key);
            else p.brokenPaving.erase(key);
        }
        if(column.Layers()) {
            const auto orig=undo.samples.try_emplace(at,field.storage[at]).first->second;
            const float h=static_cast<float>(orig)*field.hScale+field.hOff-column.Depth();
            sample=terraindig::Quantize(h,field.hScale,field.hOff);
            dug.push_back(key);
        } else {
            const auto was=undo.samples.find(at);
            if(was==undo.samples.end())continue;
            sample=was->second;
            undo.samples.erase(was);
        }
        if(field.storage[at]!=sample){field.storage[at]=sample;wrote=true;}
    }
    if(dj.delta.empty())return 0;
    const double samplesDone=times ? NowMs() : 0;
    if(wrote) {
        const std::int32_t ri0=std::max(0,i0-1),rj0=std::max(0,j0-1);
        const std::int32_t ri1=std::min(field.resX-1,i1+1),rj1=std::min(field.resZ-1,j1+1);
        reinterpret_cast<UpdateRegionFn>(image+kUpdateRegion)(field.shape,ri0,rj0,ri1,rj1);
        undo.si0=std::min(undo.si0,ri0);undo.sj0=std::min(undo.sj0,rj0);
        undo.si1=std::max(undo.si1,ri1);undo.sj1=std::max(undo.sj1,rj1);
    }
    float x0=p.grid.x0+static_cast<float>(i0-1)*p.grid.sx,x1=p.grid.x0+static_cast<float>(i1+1)*p.grid.sx;
    float z0=p.grid.z0+static_cast<float>(j0-1)*p.grid.sz,z1=p.grid.z0+static_cast<float>(j1+1)*p.grid.sz;
    // Carve blends back to the mesh over one quad outside the changed instance.
    const auto includeInstance=[&](const auto& box) {
        x0=std::min(x0,box[0]-p.grid.sx);x1=std::max(x1,box[2]+p.grid.sx);
        z0=std::min(z0,box[1]-p.grid.sz);z1=std::max(z1,box[3]+p.grid.sz);
    };
    if(undo.samples.empty()) {
        if(!undo.instances.empty()) {
            // Restoring the last crater also reopens instances from earlier, possibly distant repairs.
            // Include them in navigation and redraw bounds without adding them back to the worker's closed set.
            for(const auto& g:p.ground)if(undo.instances.count(g.inst))includeInstance(g.box);
            for(const auto& s:undo.instances)*reinterpret_cast<std::uint16_t*>(s.first+kInstanceFlags)=s.second;
            if(const unsigned char* world=HavokWorld())
                for(const std::uint32_t id:undo.instanceBodies)RebuildBody(world,id);
            undo.instances.clear();undo.instanceBodies.clear();
            dj.reopened=true;
        }
    } else CloseGround(p,dug,dj.closed);
    const double physicsDone=times ? NowMs() : 0;
    for(const auto& box:dj.closed)includeInstance(box);
    if(wrote || dj.reopened || !dj.closed.empty()) {
        FloorRect r{INFINITY,INFINITY,-INFINITY,-INFINITY};
        for(float x:{x0,x1})for(float z:{z0,z1}){
            const float local[]={x,0.f,z};float world[3];ToWorld(p.m,local,world);
            r.x0=(std::min)(r.x0,world[0]);r.x1=(std::max)(r.x1,world[0]);
            r.z0=(std::min)(r.z0,world[2]);r.z1=(std::max)(r.z1,world[2]);
        }
        // Navigation uses the current local bounds. The foundation index
        // below, like the installed grids it refers to, is in room space.
        navchanges::Changed(terrainFrame.Local(0,r.x0),terrainFrame.Local(2,r.z0),
                            terrainFrame.Local(0,r.x1),terrainFrame.Local(2,r.z1));
        if(OnlineHostOnly())changedFloors.push_back(r);
    }
    Enqueue(std::move(dj));
    p.gens.resize(p.leaves.size(),0);
    std::size_t asked=0;
    for(std::size_t k=0;k<p.leaves.size();++k) {
        const LeafCopy& l=*p.leaves[k];
        if((l.hardness==3 && !redrawRoad && p.brokenPaving.empty()) || l.hi[0]<x0 || l.lo[0]>x1 || l.hi[2]<z0 || l.lo[2]>z1)continue;
        RedrawJob r;
        r.kind=RedrawJob::kRedraw;r.epoch=p.epoch;r.leaf=k;r.gen=++p.gens[k];r.copy=p.leaves[k];r.grid=p.grid;r.layers=p.layers;r.field=p.field;
        std::memcpy(r.world,p.m,sizeof r.world);
        if(p.block){r.block=p.blocks[k];r.ml=p.d->meshes[p.d->pieces[p.piece].firstLeaf+k];}
        Enqueue(std::move(r));
        ++asked;
    }
    if(times)*times={grassDone-start,samplesDone-grassDone,physicsDone-samplesDone,NowMs()-physicsDone};
    return asked;
}

// The game thread (placeLock held): what the worker built, published for the latest redraw asked of each leaf of a
// placement still on the same depths, until kPublishBudgetMs is spent; the rest waits for the next tick.
void PublishRedrawn() noexcept {
    AcquireSRWLockExclusive(&workLock);
    for(Redrawn& r:done)ready.push_back(std::move(r));
    done.clear();
    ReleaseSRWLockExclusive(&workLock);
    if(Cfg().perfProbe && !ready.empty()) {
        const unsigned dispatched=parallelLeaves.exchange(0,std::memory_order_relaxed);
        if(dispatched)Log("PERF REDRAW parallel=%u",dispatched);
    }
    const double t0=NowMs();
    while(!ready.empty() && NowMs()-t0<kPublishBudgetMs) {
        Redrawn r=std::move(ready.front());
        ready.pop_front();
        Placed* p=nullptr;
        for(auto& e:placed)if(e.second.epoch==r.epoch){p=&e.second;break;}
        if(!p || !p->usable || r.leaf>=p->chunks.size() || r.leaf>=p->gens.size() || p->gens[r.leaf]!=r.gen)continue;
        if(!r.ok) {
            if(logs++<kMostLogs)
                Log("TERRAINDIG instance %u: %s %zu could not rebuild its geometry",p->instance,
                    p->block ? "block mesh" : "leaf",r.leaf);
            continue;
        }
        const double a=NowMs();
        const std::size_t nv=p->block ? r.b.Verts() : r.v.size();
        bool drawn=true;
        if(nv==p->leaves[r.leaf]->verts.size()) {   // no triangle cut: the leaf as it was
            drawn=StageDraw(*p,r.leaf,nullptr);
        } else drawn=p->block ? PublishBlock(*p,r.leaf,r.b,r.draw.front()) : Publish(*p,r.leaf,r.v,r.draw);
        if(drawn) {
            const std::lock_guard<std::mutex> lock(scarLock);
            if(r.scar)scarPatches[{r.epoch,r.leaf}]={std::move(r.scar),{}};
            else scarPatches.erase({r.epoch,r.leaf});
        }
        if(!drawn || Cfg().debug)
            Log("TERRAINDIG instance %u: %s %zu %s (built in %.1f ms on the worker, prepared in %.2f ms)",p->instance,
                p->block ? "block mesh" : "leaf",r.leaf,drawn ? "ready" : "NOT redrawn (record changed or buffer creation failed)",r.ms,
                NowMs()-a);
    }
}

// One event on its placement (placeLock held). The same on every machine: f(the installed map, the event).
bool Apply(const terraindig::Event& e) noexcept {
    const auto it=placed.find(e.instance);
    if(it==placed.end()){if(logs++<kMostLogs)Log("TERRAINDIG event %u: instance %u not placed here",e.seq,e.instance);return false;}
    Placed& p=it->second;
    const double t0=NowMs();
    if(!Resolve(p) || !FieldCurrent(p.undo.field))return false;
    terraindig::Blast b{};
    ToModel(p.m,e.centre,b.centre);
    b.radius=e.radius;b.damage=e.damage;b.opening=e.opening;b.ridge=e.ridge;b.reuse=e.reuse;
    // why the samples under the blast were not dug (logged when none was)
    struct Why { int samples=0,noMesh=0,paved=0,covered=0,mismatch=0,noDig=0; float worst=0.0f; } why;
    // The dug surface is the field's (what the collision and the render both become over a crater: Carve), wherever
    // the render's lowest layer lies on it within a closable instance's relief (a rock, a kerb: kGapMost) or a little
    // under it (rounding of the field's quantisation and of the render).
    const auto ground=[&](std::int32_t i,std::int32_t j,float x,float z,float* y) {
        ++why.samples;
        float render=GridSurface(p,i,j,x,z);
        if(render==-INFINITY) {
            // Green ants can displace road slabs, but never a basement,
            // unsupported layer or a field seam. Ordinary ground stays pinned.
            if(!p.block || (!e.paving && p.brokenPaving.empty()) || !Surface(p,x,z,&render)) {
                ++why.paved;return false;
            }
        }
        if(!std::isfinite(render)){++why.noMesh;return false;}
        // other ground over this sample under the blast's sphere top takes the blast (a street block over the FMB)
        if(terraindig::Covered(*p.d,p.instance,i,j,b.centre[1]+b.radius)){++why.covered;return false;}
        *y=SampleHeight(p,i,j);
        const float off=render-*y;
        if(FollowsField(render,*y))return true;
        ++why.mismatch;why.worst=std::max(why.worst,std::fabs(off));
        return false;
    };
    const auto noDig=[&](float x,float z) {
        const float m[3]={x,0.0f,z};
        float w[3];
        ToWorld(p.m,m,w);
        if(p.block && !e.paving && !p.brokenPaving.empty()) {
            const int i=static_cast<int>(std::round((x-p.grid.x0)/p.grid.sx));
            const int j=static_cast<int>(std::round((z-p.grid.z0)/p.grid.sz));
            if(GridSurface(p,i,j,x,z)==-INFINITY && !p.brokenPaving.count(terraindig::Key(i,j)))return true;
        }
        const bool no=terraindig::NoDig(*p.d,w[0],w[2]) || !PlacedSample(*p.d,w[0],w[2]);
        why.noDig+=no ? 1 : 0;
        return no;
    };
    const terraindig::Changed c=terraindig::DigGrid(p.depths,p.grid,b,e.depth,ground,noDig,p.undo.field.hOff+p.undo.field.yBase);
    if(c.keys.empty()) {
        // every sample is in one bucket: off the grid / no mesh / cover / mismatch / outside, or on the ground and
        // past the blast's radius (its centre over the ground: a hit on a wall, a building, an enemy) / at a pinned edge or collision floor
        if(logs++<kMostLogs || Cfg().debug)
            Log("TERRAINDIG event %u: instance %u at %.1f %.1f %.1f r %.1f depth %.2f: nothing dug: of %d samples under the "
                "blast %d under no ground mesh, %d paved, %d under other ground (cover), %d with the field more "
                "than %.1f m over / %.1f m under the ground mesh (worst %.2f m), %d outside the dig rectangle, %d on the ground past the "
                "blast's radius (the nearest %.2f m from its centre), %d at the local excavation limit%s",e.seq,e.instance,
                static_cast<double>(e.centre[0]),static_cast<double>(e.centre[1]),static_cast<double>(e.centre[2]),
                static_cast<double>(e.radius),static_cast<double>(e.depth),why.samples,why.noMesh,why.paved,why.covered,
                why.mismatch,static_cast<double>(kFieldMismatch),static_cast<double>(terraindig::kGapMost),
                static_cast<double>(why.worst),why.noDig,c.beyond,
                static_cast<double>(std::sqrt(c.nearestSq)),c.full,
                why.samples ? "" : " (no sample: the blast's box misses the grid, or no depth)");
        return false;
    }
    p.depthHash^=c.digestDelta;
    CommitTimes times;
    const bool measure=Cfg().debug;
    const double digMs=measure ? NowMs()-t0 : 0;
    const std::size_t asked=Commit(p,c.surfaceKeys,measure ? &times : nullptr);
    if(logs++<kMostLogs || Cfg().debug)
        Log("TERRAINDIG event %u: instance %u at %.1f %.1f %.1f r %.1f dmg %.0f depth %.2f: %d points (deepest %.2f), "
            "%zu leaves to redraw, %.2f ms on the game thread, state %016llx",e.seq,e.instance,static_cast<double>(e.centre[0]),
            static_cast<double>(e.centre[1]),static_cast<double>(e.centre[2]),static_cast<double>(e.radius),
            static_cast<double>(e.damage),static_cast<double>(e.depth),c.points,static_cast<double>(c.deepest),asked,
            NowMs()-t0,static_cast<unsigned long long>(p.depthHash));
    if(measure && digMs+times.grass+times.samples+times.physics+times.redraw>=0.30)
        Log("TERRAINDIG cost event %u instance %u: dig %.3f grass %.3f samples %.3f physics %.3f redraw-queue %.3f ms, "
            "%zu surface columns",e.seq,e.instance,digMs,times.grass,times.samples,times.physics,times.redraw,
            c.surfaceKeys.size());
    return true;
}

// The placement's whole grid set to the room's (placeLock held): a snapshot of the host's, or whole again (empty).
void SetDepths(Placed& p,const terraindig::Depths& target,const char* why) noexcept {
    if(!Resolve(p) || !FieldCurrent(p.undo.field))return;
    const float floor=p.undo.field.hOff+p.undo.field.yBase;
    for(const auto& row:target) {
        const int i=static_cast<int>(row.first&0xffffu),j=static_cast<int>(row.first>>16);
        if(!terraindig::InGrid(p.grid,i,j) ||
           row.second.removed>terraindig::AvailableLayers(SampleHeight(p,i,j),floor))return;
    }
    std::vector<std::uint32_t> surfaceKeys;
    for(const auto& old:p.depths) {
        const auto it=target.find(old.first);
        const auto removed=it==target.end() ? 0 : it->second.Layers();
        if(removed!=old.second.Layers())surfaceKeys.push_back(old.first);
    }
    for(const auto& next:target)
        if(next.second.Layers() && !p.depths.count(next.first))surfaceKeys.push_back(next.first);
    p.depths=target;
    p.depthHash=terraindig::DepthsHash(target);
    const std::size_t asked=Commit(p,surfaceKeys);
    Log("TERRAINDIG instance %u set (%s): %zu columns, %zu changed surfaces, %zu leaves to redraw, state %016llx",p.instance,
        why,target.size(),surfaceKeys.size(),asked,static_cast<unsigned long long>(p.depthHash));
}

// ------------------------------------------------------------------------------------------------- the blast hook
// Weapon overrides (0x23B45C, 0x23B550, 0x23B63E) have already set or cleared the native building-damage bits.
// Use those final flags even for bullets sharing the same radius and damage (docs/re/drill-re.md, section 3).
extern "C" void OnArea(const unsigned char* gdi) noexcept {
    BlastEffectsArea(gdi);   // the explosion model's ejecta and thermal (blast_effects.cpp), whatever the dig does
    voxel::OnBlast(gdi);     // the buildings that break by voxels, dig or no dig (voxel_runtime.h)
    if(!Cfg().terrainDestruction || !Readable(gdi,0x64))return;
    Heard h{};
    h.model=BlastModelOwnsCrater(gdi);
    std::memcpy(h.centre,gdi+0x30,12);
    h.damage=Rd<float>(gdi,0x50);h.radius=Rd<float>(gdi,0x58);
    if(!(h.radius>1e-6f && h.radius<1000.f) || !(h.damage>0.0f) || !std::isfinite(h.centre[0]+h.centre[1]+h.centre[2]+h.radius+h.damage))return;
    h.demolitionFlags=Rd<std::uint16_t>(gdi,0x60);
    if(!terraindig::DemolitionStrength(h.demolitionFlags))return;
    terraindig::Seen s{gdi,{h.centre[0],h.centre[1],h.centre[2]},GameFrame()};
    AcquireSRWLockExclusive(&heardLock);
    bool twice=false;
    for(const auto& m:muted) {
        const float dx=m.centre[0]-h.centre[0],dy=m.centre[1]-h.centre[1],dz=m.centre[2]-h.centre[2];
        twice=twice || dx*dx+dy*dy+dz*dz<=kMutedReach*kMutedReach;
    }
    if(twice) {
        // An explicit mute must not be bypassed by the fallback for
        // a returning shell whose native area call never reached us.
        if(auto* call=terraindig::blast::Dispatch::Current(gdi))call->suppressed=true;
    } else if(terraindig::blast::Record(heard,seen,h,s)==terraindig::blast::Result::NoMemory)++failedBlasts;
    ReleaseSRWLockExclusive(&heardLock);
}

/// --------------------------------------------------------------------------------------------------- the room
// The room's ledger and messages (terrain_destruct_net.h). Game thread only (the tick, the channel's callbacks).
class GameEnv final : public terraindig::net::Env {
public:
    bool Host() const override { return OnlineHostOnly(); }
    std::uint32_t HostPeer() const override { return plugin_net::HostPeer(); }
    bool Online() const override { return plugin_net::Ready(); }
    std::uint64_t Data() const override { const auto d=CurrentDestruct();return d ? d->hash : 0; }
    bool Send(std::uint32_t peer,const terraindig::net::Bytes& b) override { return plugin_net::Send(peer,b.data(),b.size()); }
    void Broadcast(const terraindig::net::Bytes& b) override { plugin_net::Broadcast(b.data(),b.size()); }
    bool SendHost(const terraindig::net::Bytes& b) override { return plugin_net::SendHost(b.data(),b.size()); }
    bool Digest(std::uint32_t instance,terraindig::net::Applied& a,std::uint64_t& hash) override {
        AcquireSRWLockExclusive(&placeLock);
        const auto it=placed.find(instance);
        const bool ok=it!=placed.end() && Resolve(it->second);
        if(ok){a=it->second.applied;hash=it->second.depthHash;}
        ReleaseSRWLockExclusive(&placeLock);
        return ok;
    }
    bool Snapshot(std::uint32_t instance,terraindig::net::Applied& a,terraindig::Depths& out) override {
        AcquireSRWLockExclusive(&placeLock);
        const auto it=placed.find(instance);
        const bool ok=it!=placed.end() && Resolve(it->second);
        if(ok){a=it->second.applied;out=it->second.depths;}
        ReleaseSRWLockExclusive(&placeLock);
        return ok;
    }
};
GameEnv env;
terraindig::net::Node node(env);
ULONGLONG lastHashRound=0;

// Online, this machine digs with its room only once the room's dig data check holds (room_pack.h
// TerrainDestructRefusal: a guest whose host's dig data was not read or differs, or the room pack hooks not installed,
// would dig other craters or ones nobody checked; the host, while any other member would not dig by its events, its
// hooks not installed, its g= not the host's or its word not read, a member joining mid-mission too). Refused, nothing
// of the room's channel is taken, no join or round is sent and the host digs nothing more for the whole room. The
// reason logged once per mission (and on change).
const char* loggedRefusal=nullptr;
bool wasRefused=false;   // the last tick's RoomRefuses (TerrainDestructTick: a round when it holds again)
bool RoomRefuses() noexcept {
    const char* const why=plugin_net::Ready() ? roompack::TerrainDestructRefusal(OnlineHostOnly()) : nullptr;
    if(why && why!=loggedRefusal)Log("TERRAINDIG off in this room: %s",why);
    loggedRefusal=why;
    return why!=nullptr;
}

bool Receive(std::uint32_t peer,const char*,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    if(RoomRefuses())return true;
    if(StreamWorldNetReceive(peer,bytes,size))return true;   // the streamed ground's edit table (kinds 6..13)
    const terraindig::net::Stats before=node.Counts();
    node.Receive(peer,bytes,size);
    const terraindig::net::Stats& after=node.Counts();
    if(after.otherData!=before.otherData && logs++<kMostLogs)
        Log("TERRAINDIG message from peer %u belongs to a different map: current ground and run unchanged",peer);
    if(after.mismatches!=before.mismatches)
        Log("TERRAINDIG hash round: %u placed pieces differ from the host's: their grids asked for",after.mismatches-before.mismatches);
    if(after.snapshots!=before.snapshots)Log("TERRAINDIG snapshot from the host taken (%u so far)",after.snapshots);
    if(after.requests!=before.requests)Log("TERRAINDIG peer %u asked for a piece's grid: sent (%u so far)",peer,after.requests);
    if(after.early!=before.early)
        Log("TERRAINDIG peer %u started its mission before this machine: its hello waits for this machine's next run",peer);
    if(after.stale!=before.stale && logs++<kMostLogs)
        Log("TERRAINDIG a message of the host's run this machine's last mission left: refused (%u so far)",after.stale);
    if(after.dropped!=before.dropped && logs++<kMostLogs)Log("TERRAINDIG peer %u: a message dropped (not its role's, or unreadable)",peer);
    return true;
}
void Joined(std::uint32_t peer) noexcept {
    if(RoomRefuses())return;
    StreamWorldNetJoined(peer);
    const terraindig::net::Stats before=node.Counts();
    node.Joined(peer);
    const terraindig::net::Stats& after=node.Counts();
    if(after.joinEvents!=before.joinEvents || after.joinSnapshots!=before.joinSnapshots)
        Log("TERRAINDIG peer %u joined: %u events and %u piece grids sent",peer,after.joinEvents-before.joinEvents,
            after.joinSnapshots-before.joinSnapshots);
}
void NetReset() noexcept { node.RoomReset();StreamWorldNetReset(); }

// The active owner can inherit an unplayed prefix. Replay it on the
// same placement under placeLock before committing a new dig.
void HostDig(Placed& p,const terraindig::Event& e) noexcept {
    node.HostDig(e,p.applied,[&p](const terraindig::Depths& d){ SetDepths(p,d,d.empty() ? "whole again" : "the host's grid"); },
                 &Apply);
}

// Every placement brought to the room's ledger (placeLock held): a guest's the host's events and grids; anything of
// another map / run put back whole.
void BringAll() noexcept {
    for(auto& entry:placed) {
        Placed& p=entry.second;
        if(p.fieldAway)continue;
        node.Bring(p.instance,p.applied,[&p](const terraindig::Depths& d){ SetDepths(p,d,d.empty() ? "whole again" : "the host's grid"); },
                   [](const terraindig::Event& e){ Apply(e); });
        if(p.usable)node.Book().Checkpoint(p.instance,p.applied,p.depths);
    }
}

// ------------------------------------------------------------------------------------------------- the debug keys
bool InFront() noexcept {
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId();
}
// One frame's read of debug key `vk` (`name` for the log): true for a press taken. A press not taken (another window in
// front, the map holding the input: map.h) says so; a key unbound reads nothing. Read once a game frame
// (TerrainDestructTick): a press that goes down and up again inside one frame is never seen, as no game key is.
bool Pressed(int vk,const char* name,bool& wasDown) noexcept {
    if(vk<=0 || vk>=255)return false;
    switch(terraindig::ReadKey((edf::AsyncKey(vk)&0x8000)!=0,InFront(),MapHoldsKeys(),wasDown)) {
    case terraindig::KeyRead::Pressed: return true;
    case terraindig::KeyRead::NotFront: Log("TERRAINDIG %s key 0x%X: pressed with another window in front: not taken",name,vk);return false;
    case terraindig::KeyRead::MapHolds: Log("TERRAINDIG %s key 0x%X: pressed while the map holds the keys: not taken",name,vk);return false;
    default: return false;
    }
}
bool digKeyDown=false,desyncKeyDown=false;
void DebugKey() noexcept {
    if(!Pressed(Cfg().terrainDestructDebugKey,"debug",digKeyDown))return;
    if(!installed){Log("TERRAINDIG debug key: terrain destruction's hooks are not installed (HOOK terrain destruct): nothing dug");return;}
    if(!OnlineHostOnly()){Log("TERRAINDIG debug key: a guest's (the host's blasts dig the room): nothing dug");return;}
    if(!Cfg().terrainDestruction){Log("TERRAINDIG debug key: ini TerrainDestruction=0: nothing dug");return;}
    float eye[3],dir[3],hit[3];
    if(!CameraRay(eye,dir)) {
        float vp[16];
        Log("TERRAINDIG debug key: no camera ray (%s): nothing dug",
            LastViewProj(vp) ? "the last view's matrix gives none" : "no game view drawn yet");
        return;
    }
    const terraindig::AimFrom from=terraindig::DebugAim(eye,dir,[](const float* a,const float* b,float* h){ return MapRay(a,b,h); },hit);
    if(from==terraindig::AimFrom::None) {
        Log("TERRAINDIG debug key: no ground along the crosshair within %.0f m nor under the eye (%.1f %.1f %.1f) within %.0f m: "
            "nothing dug",static_cast<double>(terraindig::kDebugReach),static_cast<double>(eye[0]),static_cast<double>(eye[1]),
            static_cast<double>(eye[2]),static_cast<double>(terraindig::kDebugDrop));
        return;
    }
    Heard h{{hit[0],hit[1],hit[2]},8.0f,Cfg().terrainDestructDamageRef,terraindig::kBreakBuilding};
    AcquireSRWLockExclusive(&heardLock);
    const bool room=heard.size()<kMostHeard;
    if(room)heard.push_back(h);
    ReleaseSRWLockExclusive(&heardLock);
    if(!room){Log("TERRAINDIG debug key: %zu blasts already wait for this frame: nothing dug",kMostHeard);return;}
    Log("TERRAINDIG debug key: an 8 m blast at %.1f %.1f %.1f (%s)",static_cast<double>(hit[0]),static_cast<double>(hit[1]),
        static_cast<double>(hit[2]),from==terraindig::AimFrom::Crosshair ? "the first ground along the crosshair"
                                                                         : "no ground along the crosshair: the ground under the eye");
}
// A guest's: every dug placement put back whole here alone (its ledger untouched), so the next hash round finds it
// differing and the host's grid repairs it.
void DesyncKey() noexcept {
    if(!Pressed(Cfg().terrainDestructDesyncKey,"desync",desyncKeyDown))return;
    if(!installed){Log("TERRAINDIG desync key: terrain destruction's hooks are not installed: nothing put back");return;}
    if(OnlineHostOnly()){Log("TERRAINDIG desync key: a guest's key (offline or hosting: nothing to repair from): nothing put back");return;}
    AcquireSRWLockExclusive(&placeLock);
    std::size_t n=0;
    for(auto& entry:placed)if(!entry.second.depths.empty()){SetDepths(entry.second,{},"desync key");++n;}
    ReleaseSRWLockExclusive(&placeLock);
    Log("TERRAINDIG desync key: %zu dug pieces put back whole here (the host's next hash round should repair them)",n);
}

// The host's side: each blast heard becomes one event per placed piece it reaches, numbered, applied, sent.
// The explosion model's crater (blast_effects.h BlastModelCrater: by the charge's scaled height or burial and the
// ground's kind): its bowl (a blast's event: the ant mouths in it refill), its lip (a ridge round the rim), a deeper
// charge's mound (a ridge), and the collapse of the ant tunnels round a buried one (a blast's event of no work: only the
// ant-dug columns in its reach change). Each event as HostBlasts' (one per placed piece it reaches, numbered, sent).
void HostModelBlast(const Heard& h) noexcept {
    BlastGround g;
    if(!BlastModelCrater(h.centre,h.radius,&g))return;
    // BlastModelCrater casts in the current physics world. Every event
    // from this charge (bowl, lip and collapse) shares its map position.
    terrainFrame.ToRoom(g.ground,g.ground);
    const auto d=CurrentDestruct();
    if(!d)return;
    auto dig=[&](const terraindig::Event& t) {
        if(!(t.radius>0.0f) || !(t.depth>0.0f))return;
        AcquireSRWLockExclusive(&placeLock);
        for(auto& entry:placed) {
            Placed& p=entry.second;
            if(p.d!=d || p.instance>=d->instances.size())continue;
            const terraindig::Instance& in=d->instances[p.instance];
            bool inside=true;
            for(int k=0;k<3;++k) {
                const float lo=k==1 && !p.depths.empty() ? -INFINITY : in.wlo[k];
                inside=inside && t.centre[k]>=lo-t.radius && t.centre[k]<=in.whi[k]+t.radius;
            }
            if(!inside || !Resolve(p))continue;
            terraindig::Event e=t;
            e.instance=p.instance;
            HostDig(p,e);
        }
        ReleaseSRWLockExclusive(&placeLock);
    };
    const blastfx::Crater& c=g.crater;
    terraindig::Event e{};
    std::memcpy(e.centre,g.ground,sizeof(e.centre));
    if(c.kind==blastfx::CraterKind::bowl) {
        e.radius=c.radius;e.damage=h.damage;
        e.depth=static_cast<float>((std::min)(blastfx::WorkForDepth(c.depth),0.999*(std::max)(8.0,2.0*c.radius)));
        dig(e);
        const double lip=blastfx::RidgeDepth(c.lipHeight,c.radius,c.lipRadius);
        if(lip>=0.5*terraindig::kVoxelHeight) {   // a lip of at least half a voxel at the rim
            terraindig::Event r{};
            std::memcpy(r.centre,g.ground,sizeof(r.centre));
            r.radius=c.lipRadius;r.depth=static_cast<float>(lip);r.ridge=true;
            dig(r);
        }
    } else if(c.kind==blastfx::CraterKind::mound) {
        e.radius=c.radius;e.depth=(std::min)(c.depth,static_cast<float>(blastfx::kRidgeMost));e.ridge=true;
        if(e.depth>=0.5f*terraindig::kVoxelHeight)dig(e);
    }
    if(c.collapse>0.0f) {
        terraindig::Event k{};
        std::memcpy(k.centre,g.ground,sizeof(k.centre));
        k.radius=c.collapse;k.damage=h.damage;k.depth=1e-4f;   // no work: Excavate's budget rounds to nothing
        dig(k);
    }
    if(Cfg().debug)
        Log("TERRAINDIG model blast radius %.2f m: kind %d offset %.2f m, crater %.2f m deep %.2f m, lip %.2f m, collapse %.2f m",
            static_cast<double>(h.radius),static_cast<int>(c.kind),static_cast<double>(g.offset),static_cast<double>(c.radius),
            static_cast<double>(c.depth),static_cast<double>(c.lipHeight),static_cast<double>(c.collapse));
}

void HostBlasts(std::vector<Heard>& blasts) noexcept {
    const auto d=CurrentDestruct();
    if(!d)return;
    terraindig::Params params;
    params.scale=Cfg().terrainDestructScale;params.damageRef=Cfg().terrainDestructDamageRef;
    for(Heard h:blasts) {
        if(h.model){HostModelBlast(h);continue;}
        terrainFrame.ToRoom(h.centre,h.centre);
        AcquireSRWLockExclusive(&placeLock);
        for(auto& entry:placed) {
            Placed& p=entry.second;
            if(p.d!=d || p.instance>=d->instances.size())continue;
            const terraindig::Instance& in=d->instances[p.instance];
            bool inside=true;
            for(int k=0;k<3;++k) {
                // The installer records the original surface. A blast may now land at the bottom of a deep crater.
                const float lo=k==1 && !p.depths.empty() ? -INFINITY : in.wlo[k];
                inside=inside && h.centre[k]>=lo-h.radius && h.centre[k]<=in.whi[k]+h.radius;
            }
            if(!inside || !Resolve(p))continue;
            terraindig::Blast b{};
            ToModel(p.m,h.centre,b.centre);
            b.radius=h.radius;b.damage=h.damage;b.demolitionFlags=h.demolitionFlags;
            const int hard=HardnessAt(p,b.centre[0],b.centre[2]);
            const float depth=terraindig::CentreDepth(b,params,hard);
            if(!(depth>0.0f)) {
                // a blast under the dig's least radius (most of a fight's small arms) or of no damage: its own few lines
                static int shallow=0;
                if(shallow++<kMostShallowLogs || Cfg().debug)
                    Log("TERRAINDIG instance %u: blast radius %.2f m damage %.1f (hardness %d) digs no depth (least radius "
                        "%.2f m, full depth at damage %.1f): not dug",p.instance,static_cast<double>(h.radius),
                        static_cast<double>(h.damage),hard,static_cast<double>(params.minRadius),
                        static_cast<double>(params.damageRef));
                continue;
            }
            const terraindig::Event e{0,p.instance,{h.centre[0],h.centre[1],h.centre[2]},h.radius,
                                      h.damage,depth};
            HostDig(p,e);
        }
        ReleaseSRWLockExclusive(&placeLock);
    }
}

// The host's side of the plumes' melting: as HostBlasts, the depth the plume's (already the ground's, its material).
void HostMelts(const std::vector<Melt>& list) noexcept {
    const auto d=CurrentDestruct();
    if(!d)return;
    for(Melt m:list) {
        terrainFrame.ToRoom(m.centre,m.centre);
        AcquireSRWLockExclusive(&placeLock);
        for(auto& entry:placed) {
            Placed& p=entry.second;
            if(p.d!=d || p.instance>=d->instances.size())continue;
            const terraindig::Instance& in=d->instances[p.instance];
            bool inside=true;
            for(int k=0;k<3;++k) {
                const float lo=k==1 && !p.depths.empty() ? -INFINITY : in.wlo[k];
                inside=inside && m.centre[k]>=lo-m.radius && m.centre[k]<=in.whi[k]+m.radius;
            }
            if(!inside || !Resolve(p))continue;
            const terraindig::Event e{0,p.instance,{m.centre[0],m.centre[1],m.centre[2]},m.radius,0.0f,
                                      m.depth,m.opening,m.ridge,m.paving,m.reuse};
            HostDig(p,e);
        }
        ReleaseSRWLockExclusive(&placeLock);
    }
}

bool InstallArea() noexcept {
    if(!Matches(kArea,kAreaSigBytes,kAreaSig))return false;
    // The thunk: OnArea(rcx) with the argument registers kept, then the stolen head, then back at the entry +15.
    unsigned char code[]={
        0x51,0x52,0x41,0x50,0x41,0x51,                    // push rcx, rdx, r8, r9
        0x48,0x83,0xEC,0x68,                              // sub rsp,0x68
        0x0F,0x11,0x44,0x24,0x20,0x0F,0x11,0x4C,0x24,0x30,0x0F,0x11,0x54,0x24,0x40,0x0F,0x11,0x5C,0x24,0x50,
        0x48,0xB8,0,0,0,0,0,0,0,0,                        // mov rax,OnArea
        0xFF,0xD0,                                        // call rax
        0x0F,0x10,0x44,0x24,0x20,0x0F,0x10,0x4C,0x24,0x30,0x0F,0x10,0x54,0x24,0x40,0x0F,0x10,0x5C,0x24,0x50,
        0x48,0x83,0xC4,0x68,                              // add rsp,0x68
        0x41,0x59,0x41,0x58,0x5A,0x59,                    // pop r9, r8, rdx, rcx
        // the stolen 15 bytes
        0x48,0x8B,0xC4,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,
        0xFF,0x25,0,0,0,0,0,0,0,0,0,0,0,0};              // jmp [rip] -> entry+15
    constexpr std::size_t kFn=32,kBack=sizeof(code)-8;
    const auto fn=reinterpret_cast<std::uint64_t>(&OnArea);
    const auto back=reinterpret_cast<std::uint64_t>(image+kArea+kAreaHead);
    std::memcpy(code+kFn,&fn,8);std::memcpy(code+kBack,&back,8);
    void* thunk=edf::AllocateNearCode(image+kArea,code,sizeof code);
    if(!thunk)return false;
    unsigned char patch[kAreaHead]={0xFF,0x25,0,0,0,0};
    const auto to=reinterpret_cast<std::uint64_t>(thunk);
    std::memcpy(patch+6,&to,8);patch[14]=0x90;
    return edf::PatchCode(image+kArea,kAreaSigBytes,patch,kAreaHead);
}

std::uint64_t ComputeFingerprint() { return mapdata::Fingerprint(GameDir()+L"\\Mods\\MAP\\",StreamWorldDataFingerprint(GameDir().c_str()),EDF6_VOXEL_RULES); }
std::atomic<std::uint64_t> fingerprint{0};
std::atomic<bool> fingerprintComputed{false};
}  // namespace

#include "gpufx/foliage_native.inc"

float gpufx::foliage::Density(const float* position) noexcept {
    // Read only from the game thread. A partial index would make wind
    // volume change with the order in which a map happened to load.
    const float tips=grass && grass->indexed==grass->count ? grass->index.Density(position) : 0.f;
    return tips>=1.f ? 1.f : tips+(1.f-tips)*terrainprops::TreeDensity(position);
}

std::uint64_t TerrainDestructFingerprint() noexcept {
    if(!fingerprintComputed.load(std::memory_order_acquire)) {
        const std::uint64_t v=ComputeFingerprint();
        fingerprint.store(v,std::memory_order_release);
        fingerprintComputed.store(true,std::memory_order_release);
        return v;
    }
    return fingerprint.load(std::memory_order_acquire);
}

void scars::InView(const float* view,const float* proj,Visible& out) {
    out.clear();
    const Frustum frustum(view,proj);
    scorch::AppendVisible(frustum,out);
    VisibleAntDebris(frustum,out);
    const std::lock_guard<std::mutex> lock(scarLock);
    const auto room=terraindig::RoomFrustum(frustum,terrainFrame);
    for(auto& entry:scarPatches)
        if(room.Contains(*entry.second.room))out.push_back(entry.second.ForView(terrainFrame));
}

namespace {
// Whether the piece of the placement's meshes over a model (x, z) is turned off (CloseGround): its field holds there.
bool ClosedOver(const Placed& p,float x,float z) noexcept {
    if(p.undo.instances.empty())return false;
    for(const Placed::GroundInstance& g:p.ground)
        if(x>=g.box[0] && x<=g.box[2] && z>=g.box[1] && z<=g.box[3] && p.undo.instances.count(g.inst))return true;
    return false;
}
// Every ground piece there is over a point, `see`n with its heights there (world y). The game thread, placeLock held: a piece nobody has
// dug or asked yet is looked up now. How far it got with the one it got farthest with.
template<class See> GroundKnown GroundOver(const std::shared_ptr<GroundPieces>& ground,float x,float z,See see) noexcept {
    const auto* const over=ground && PlacedSample(*ground->map,x,z) ? ground->index.At(x,z) : nullptr;
    GroundKnown is=GroundKnown::nowhere;
    if(!over)return is;
    const auto got=[&](GroundKnown v) { is=(std::max)(is,v); };
    for(const auto id:*over) {
        const auto& in=ground->map->instances[id];
        if(x<in.wlo[0] || x>in.whi[0] || z<in.wlo[2] || z>in.whi[2])continue;
        got(GroundKnown::unread);
        const auto it=placed.find(id);
        if(it==placed.end() || it->second.d.get()!=ground->map.get() || !Levelled(it->second))continue;
        const Placed& p=it->second;
        const float w[]={x,0,z};float local[3]{},surface=0;
        ToModel(p.m,w,local);
        got(GroundKnown::bare);
        buildingground::Heights h{};
        if(!HeightsAt(p,local[0],local[2],h))continue;
        // The field runs on under what is no ground of the piece: where its meshes are at hand they say.
        if(p.layers) {
            if(!Surface(p,local[0],local[2],&surface))continue;
            got(GroundKnown::below);
            if(!buildingground::Standing(surface,h,kFieldMismatch,ClosedOver(p,local[0],local[2]),h))continue;
        }
        got(GroundKnown::level);
        see(buildingground::Heights{h.original+p.m[13],h.current+p.m[13]});
    }
    return is;
}
}  // namespace

void TerrainBuildingGround(float y,GroundPoint* points,std::size_t count) noexcept {
    constexpr float kReach=4;       // m the ground may lie over or under what stands on it, across its foot
    const auto ground=std::atomic_load(&groundPieces);
    AcquireSRWLockExclusive(&placeLock);
    for(GroundPoint* p=points;p<points+count;++p) {
        bool any=false;
        float x=p->x,z=p->z,grade=y;
        terrainFrame.ToRoom(x,grade,z);
        const GroundKnown is=GroundOver(ground,x,z,[&](buildingground::Heights h){
            if(!buildingground::Layer(grade,kReach,h,any,p->height))return;
            any=true;
            p->dug=h.current<h.original-terraindig::kVoxelHeight*0.5f;
        });
        if(any)p->height=terrainFrame.Local(1,p->height);
        p->is=any ? GroundKnown::yes : is;
    }
    ReleaseSRWLockExclusive(&placeLock);
}
bool TerrainGroundUnder(float x,float z,float low,float high,float& height) noexcept {
    bool any=false;
    const auto ground=std::atomic_load(&groundPieces);
    AcquireSRWLockExclusive(&placeLock);
    const float span=high-low;
    terrainFrame.ToRoom(x,low,z);high=low+span;
    GroundOver(ground,x,z,[&](buildingground::Heights h){ if(h.current>=low && h.current<=high && (!any || h.current>height)){height=h.current;any=true;} });
    if(any)height=terrainFrame.Local(1,height);
    ReleaseSRWLockExclusive(&placeLock);
    return any;
}
static int QuerySurface(float x,float z,float y,bool strict,float* original=nullptr) noexcept {
    if(!installed)return strict ? -1 : plume::kSoil;
    // Query the active pool before taking a placement lock. On an
    // extended map the stream rejects the whole authored region.
    float current=0,base=0;int kind=0;
    if(StreamWorldTakesBlasts() && StreamWorldSurfaceAt(x,z,current,base,kind))
        return terraindig::StreamMaterial(y,current,base,kind,strict,original,kFieldMismatch);
    const auto d=CurrentDestruct();
    if(!d)return strict ? -1 : plume::kSoil;
    terrainFrame.ToRoom(x,y,z);
    if(!PlacedSample(*d,x,z))return strict ? -1 : plume::kSoil;
    if(strict && terraindig::NoDig(*d,x,z))return -1;
    const bool footprint=terraindig::HardFootprint(*d,x,z);
    if(footprint && !strict)return plume::kConcrete;
    int best=plume::kSoil;
    float bestGap=INFINITY;
    AcquireSRWLockExclusive(&placeLock);
    for(auto& entry:placed) {
        Placed& p=entry.second;
        if(p.d!=d || p.instance>=d->instances.size())continue;
        const terraindig::Instance& in=d->instances[p.instance];
        if(x<in.wlo[0] || x>in.whi[0] || z<in.wlo[2] || z>in.whi[2] || !Resolve(p))continue;
        const float w[3]={x,y,z};
        float m[3];
        ToModel(p.m,w,m);
        float top=0.0f;
        // of pieces over one another (a bridge over the ground, a block over the FMB) the one whose surface is at y
        const float dug=strict && !original ? terraindig::grass::RootDepth(p.grid,p.depths,m[0],m[2]) : 0.f;
        const float gap=Surface(p,m[0],m[2],&top) ? std::fabs(top-dug-m[1]) : 1e6f;
        if(gap>=bestGap)continue;
        bestGap=gap;
        if(original)*original=terrainFrame.Local(1,y+top-m[1]);
        best=plume::SurfaceFromTerrain(HardnessAt(p,m[0],m[2]),p.block,footprint);
    }
    ReleaseSRWLockExclusive(&placeLock);
    return !strict || bestGap<=kFieldMismatch ? best : -1;
}
// Follow the undeformed layer. Surveying the moving collision surface
// makes a burrow run into the lip of its own newly excavated hole.
int BurrowSurfaceAt(float x,float z,float& originalY) noexcept {
    return QuerySurface(x,z,originalY,true,&originalY);
}
int TerrainSurfaceAt(float x,float z,float y) noexcept {
    return QuerySurface(x,z,y,false);
}
int SurveyedSurfaceAt(float x,float z,float y) noexcept {
    return QuerySurface(x,z,y,true);
}
std::shared_ptr<const gpufx::worldgeo::Shapes> gpufx::worldgeo::BuildingMeshes(std::uint64_t stamp) noexcept {
    try {return raycache::Snapshot(stamp);} catch(...) {return {};}
}
bool gpufx::worldgeo::ListName(const wchar_t* source,wchar_t (&key)[128]) noexcept {
    return ReadName(source,key,[](const wchar_t* p,std::size_t n) noexcept {return Readable(p,n);});
}

// Only already-resident CPU copies. Do not resolve a physics field, wait for
// the redraw worker or touch any GPU buffer to prepare secondary rays.
void gpufx::worldgeo::AppendTerrain(Vec3 eye,Mesh& out,std::size_t limit) {
    if(!installed || out.size()>=limit)return;
    // Broad-phase culling is in map coordinates. Only the submitted
    // triangles are translated into the local camera's coordinates.
    Vec3 roomEye=eye;
    terrainFrame.ToRoom(roomEye.x,roomEye.y,roomEye.z);
    struct Leaf {
        std::shared_ptr<const LeafCopy> copy;
        float matrix[16]{};
        Vec3 local{};
        float d2=0;
    };
    std::array<Leaf,24> nearby{};
    unsigned count=0,checks=0;
    float world[3];Store(world,roomEye);
    if(TryAcquireSRWLockShared(&placeLock)) {
        for(const auto& e:placed) {
            const auto& p=e.second;
            if(++checks>2048)break;
            if(!p.usable || !p.layers || !p.d || p.instance>=p.d->instances.size())continue;
            const auto& in=p.d->instances[p.instance];
            if(Gap2(roomEye,Point(in.wlo),Point(in.whi))>128.f*128.f)continue;
            float at[3];ToModel(p.m,world,at);
            for(std::size_t k=0;k<p.leaves.size() && k<p.chunks.size();++k) {
                if(++checks>2048)break;
                const auto& copy=p.leaves[k];
                if(!copy || p.published.count(p.chunks[k]))continue;  // a crater replaced this leaf
                const float d2=Gap2(Point(at),Point(copy->lo),Point(copy->hi));
                if(!(d2<=128.f*128.f))continue;
                unsigned index=count;
                if(count<nearby.size())++count;
                else {
                    index=0;
                    for(unsigned j=1;j<count;++j)if(nearby[j].d2>nearby[index].d2)index=j;
                    if(d2>=nearby[index].d2)continue;
                }
                auto& leaf=nearby[index];leaf.copy=copy;leaf.local=Point(at);leaf.d2=d2;
                std::memcpy(leaf.matrix,p.m,sizeof(leaf.matrix));
                terrainFrame.ToLocal(leaf.matrix+12);
            }
        }
        ReleaseSRWLockShared(&placeLock);
    }
    std::sort(nearby.begin(),nearby.begin()+count,[](const Leaf& a,const Leaf& b){return a.d2<b.d2;});
    // Replacement surfaces contain the actual post-dig triangles and are
    // in world space. A removed patch is never held for the next view.
    std::array<std::shared_ptr<const scars::Patch>,24> scarsHere{};
    unsigned n=0;
    {
        const std::unique_lock<std::mutex> lock(scarLock,std::try_to_lock);
        if(lock.owns_lock())for(const auto& item:scarPatches) {
            const auto& p=item.second.room;
            if(p && Gap2(roomEye,Point(p->lo.data()),Point(p->hi.data()))<=128.f*128.f)scarsHere[n++]=p;
            if(n==scarsHere.size())break;
        }
    }
    const auto stop=(std::min)(limit,out.size()+512);
    const auto localPoint=[](const float* p) {
        return Vec3{terrainFrame.Local(0,p[0]),terrainFrame.Local(1,p[1]),terrainFrame.Local(2,p[2])};
    };
    std::size_t scanned=0;
    for(unsigned k=0;k<n && out.size()<stop;++k) {
        const auto& p=*scarsHere[k];
        for(std::size_t j=0;j+2<p.indices.size() && out.size()<stop && ++scanned<=2048;j+=3) {
            const auto a=p.indices[j],b=p.indices[j+1],c=p.indices[j+2];
            if(a>=p.vertices.size() || b>=p.vertices.size() || c>=p.vertices.size())continue;
            GroundFace(eye,p.vertices[a].xyz,p.vertices[b].xyz,p.vertices[c].xyz,localPoint,{.09f,.072f,.057f},out);
        }
    }
    for(unsigned i=0;i<count && out.size()<limit && scanned<8192;++i) {
        const auto& leaf=nearby[i];const auto& copy=*leaf.copy;
        const auto& s=copy.surface;
        if(!s.nx || !s.nz)continue;
        auto transform=[&](const float* p){float v[3];ToWorld(leaf.matrix,p,v);return Point(v);};
        auto visit=[&](int x,int z) {
            if(x<0 || x>=s.nx || z<0 || z>=s.nz || out.size()>=limit || scanned>=8192)return;
            const auto cell=static_cast<std::size_t>(z)*s.nx+x;
            for(auto j=s.first[cell];j<s.first[cell+1] && out.size()<limit && ++scanned<=8192;++j) {
                const auto& r=s.refs[j];
                const auto& indices=copy.meshes[r.mesh];
                const auto* a=copy.verts[indices[r.at]].p;
                const auto* b=copy.verts[indices[r.at+1]].p;
                const auto* c=copy.verts[indices[r.at+2]].p;
                // The surface index repeats a triangle in every touched
                // cell. Visit it exactly once, in its centroid's cell.
                if(s.Cell((a[0]+b[0]+c[0])/3.f,s.x0,s.cx,s.nx)!=x ||
                   s.Cell((a[2]+b[2]+c[2])/3.f,s.z0,s.cz,s.nz)!=z)continue;
                GroundFace(eye,a,b,c,transform,leaf.copy->hardness>=2 ? Vec3{.24f,.23f,.21f} : Vec3{.19f,.15f,.1f},out);
            }
        };
        const int x=s.Cell(leaf.local.x,s.x0,s.cx,s.nx),z=s.Cell(leaf.local.z,s.z0,s.cz,s.nz);
        visit(x,z);
        for(int r=1;r<=16 && r<(std::max)(s.nx,s.nz) && out.size()<limit && scanned<8192;++r) {
            for(int u=-r;u<=r;++u){visit(x+u,z-r);visit(x+u,z+r);}
            for(int v=1-r;v<r;++v){visit(x-r,z+v);visit(x+r,z+v);}
        }
    }
}
// The global airflow sweep must never Resolve an inactive piece, build an
// index, or hold up map loading. Use the indexed copies already made for
// the dig. If there is no such copy the caller samples static collision.
windground::Result windground::PlacedFloor(float x,float z,float& y,int& material) noexcept {
    if(!installed)return Result::missing;
    x=terrainFrame.Room(0,x);z=terrainFrame.Room(2,z);
    if(!TryAcquireSRWLockShared(&dataLock))return Result::busy;
    const auto active=destruct;
    ReleaseSRWLockShared(&dataLock);
    if(!active || !PlacedSample(*active,x,z))return Result::missing;
    if(!TryAcquireSRWLockShared(&placeLock))return Result::busy;
    float highest=-INFINITY;
    // A map with more instances than this uses the fixed-world acceleration
    // structure. Do not choose a surface from only part of an overlapping set.
    if(placed.size()<=64)for(const auto& e:placed) {
        const auto& p=e.second;
        if(!p.usable || !p.layers || p.d!=active || p.instance>=active->instances.size())continue;
        const auto& in=active->instances[p.instance];
        if(x<in.wlo[0] || x>in.whi[0] || z<in.wlo[2] || z>in.whi[2])continue;
        const float at[3]={x,p.m[13],z};
        float pos[3];ToModel(p.m,at,pos);
        int hardness=2;
        if(!LowestOver(*p.layers,pos[0],pos[2],&pos[1],&hardness))continue;
        pos[1]-=terraindig::grass::RootDepth(p.grid,p.depths,pos[0],pos[2]);
        float world[3];ToWorld(p.m,pos,world);
        if(!std::isfinite(world[1]) || world[1]<=highest)continue;
        if(!p.block) {
            // FMB cells keep layer IDs, not per-mesh hardness. Preserve the
            // tile index instead of rescanning every leaf and every building.
            p.layers->bounds.At(pos[0],pos[2],[&](std::size_t i){
                for(const auto& g:p.layers->leaves[i]->grids) {
                    if(g.layer.empty() || g.cx<=0.f || g.cz<=0.f)continue;
                    const float a=std::floor((pos[0]-g.ox)/g.cx),b=std::floor((pos[2]-g.oz)/g.cz);
                    if(!(a>=0 && a<g.cols && b>=0 && b<g.rows))continue;
                    const auto id=static_cast<std::size_t>(b)*g.cols+static_cast<std::size_t>(a);
                    if(id<g.layer.size())hardness=terraindig::Hardness(*active,p.piece,g.layer[id]);
                    break;
                }
            });
        }
        highest=world[1];material=plume::SurfaceFromTerrain(hardness,p.block,false);
    }
    ReleaseSRWLockShared(&placeLock);
    if(!std::isfinite(highest))return Result::missing;
    y=terrainFrame.Local(1,highest);
    return Result::found;
}

bool TerrainGroundAt(float x,float z,float y,float* groundY,int* surface) noexcept {
    if(!installed || !groundY || !surface)return false;
    float current=0,base=0;int kind=0;
    if(StreamWorldTakesBlasts() && StreamWorldSurfaceAt(x,z,current,base,kind)) {
        *groundY=current;*surface=kind;
        return true;
    }
    const auto d=CurrentDestruct();
    if(!d)return false;
    terrainFrame.ToRoom(x,y,z);
    if(!PlacedSample(*d,x,z))return false;
    const bool footprint=terraindig::HardFootprint(*d,x,z);
    float bestGap=INFINITY;
    AcquireSRWLockExclusive(&placeLock);
    for(auto& entry:placed) {
        Placed& p=entry.second;
        if(p.d!=d || p.instance>=d->instances.size())continue;
        const terraindig::Instance& in=d->instances[p.instance];
        if(x<in.wlo[0] || x>in.whi[0] || z<in.wlo[2] || z>in.whi[2] || !Resolve(p))continue;
        const float w[3]={x,y,z};
        float m[3];
        ToModel(p.m,w,m);
        float top=0.0f;
        if(!Surface(p,m[0],m[2],&top))continue;
        const float now=top-terraindig::grass::RootDepth(p.grid,p.depths,m[0],m[2]);   // the craters in it (a bank raises it)
        const float gap=std::fabs(now-m[1]);
        if(gap>=bestGap)continue;
        bestGap=gap;
        *groundY=terrainFrame.Local(1,y+now-m[1]);
        *surface=plume::SurfaceFromTerrain(HardnessAt(p,m[0],m[2]),p.block,footprint);
    }
    ReleaseSRWLockExclusive(&placeLock);
    return bestGap<INFINITY;
}

void TerrainMeltAt(const float centre[3],float radius,float depth,bool opening,bool ridge,bool paving,bool reuse) noexcept {
    if(!installed || !centre || !std::isfinite(centre[0]+centre[1]+centre[2]+radius+depth) || !(radius>0.0f) ||
       (reuse && (!opening || ridge)) || !(depth>0.0f) || radius>=1000.f || depth>(std::max)(8.f,2.f*radius))return;
    AcquireSRWLockExclusive(&heardLock);
    if(melts.size()<kMostHeard)melts.push_back(Melt{{centre[0],centre[1],centre[2]},radius,depth,opening,ridge,paving,reuse});
    ReleaseSRWLockExclusive(&heardLock);
}

void TerrainIgnoreBlast(const float centre[3]) noexcept {
    if(!centre)return;
    AcquireSRWLockExclusive(&heardLock);
    if(muted.size()<kMostHeard)muted.push_back(Muted{{centre[0],centre[1],centre[2]},GameFrame()});
    ReleaseSRWLockExclusive(&heardLock);
}

bool InstallTerrainDestruct() noexcept {
    // Installed whatever the ini says: a guest digs as its host does (Digging), offline the ini decides.
    fingerprint.store(ComputeFingerprint(),std::memory_order_release);
    fingerprintComputed.store(true,std::memory_order_release);
    Log("TERRAINDIG installed map data fingerprint %016llx (ini TerrainDestruction=%d: offline / hosting %s)",
        static_cast<unsigned long long>(fingerprint.load()),Cfg().terrainDestruction ? 1 : 0,
        Cfg().terrainDestruction ? "digs" : "does not dig");
    const bool sigs=Matches(kScriptSigAt,kScriptSig,sizeof kScriptSig) && Matches(kBvmSigAt,kBvmSig,sizeof kBvmSig) &&
                    Matches(kBuild2SigAt,kBuild2Sig,sizeof kBuild2Sig) && Matches(kBuild1SigAt,kBuild1Sig,sizeof kBuild1Sig) &&
                    Matches(kVbBuild,kVbBuildSig,sizeof kVbBuildSig) && Matches(kIbBuild,kIbBuildSig,sizeof kIbBuildSig) &&
                    Matches(kWideIbBuild,kIbBuildSig,sizeof kIbBuildSig) && Matches(kWideIbBuild+0x1D,kWideIbBytes,sizeof kWideIbBytes) &&
                    Matches(kWrapperFree,kWrapperFreeSig,sizeof kWrapperFreeSig) &&
                    Matches(kUpdateRegion,kUpdateRegionSig,sizeof kUpdateRegionSig) &&
                    Matches(kRebuildBody,kRebuildBodySig,sizeof kRebuildBodySig) &&
                    Matches(kUmbraPlace,kUmbraPlaceSig,sizeof kUmbraPlaceSig) &&
                    Matches(kArea,kAreaSigBytes,kAreaSig);
    if(!sigs){Log("HOOK terrain destruct NOT installed: unexpected EDF.dll code");return false;}
    std::uint64_t fences=0;
    if(!RenderFencesPassed(fences) || !AddFrameSeam(&AfterRender)) {
        Log("HOOK terrain destruct NOT installed: no safe render handoff");return false;
    }
    if(!StartRedrawWorker()){Log("HOOK terrain destruct NOT installed: no redraw worker");return false;}
    void** vt=reinterpret_cast<void**>(image+kFmexVtbl);
    const bool attach=edf::ChainVtableSlot(vt+kAttachSlot,reinterpret_cast<void*>(&AttachHook),&nextAttach);
    const bool dtor=attach && edf::ChainVtableSlot(vt+kDtorSlot,reinterpret_cast<void*>(&DtorHook),&nextDtor);
    bool changed=false;
    const bool build=dtor && edf::RedirectCall(image+kBuild2Site,image+kBuild,reinterpret_cast<void*>(&BuildHook),changed) &&
                     edf::RedirectCall(image+kBuild1Site,image+kBuild,reinterpret_cast<void*>(&BuildHook),changed);
    // City model blocks: the mesh build copied, the model resource's destructor puts its blocks back first.
    void** resVt=reinterpret_cast<void**>(image+kModelResVtbl);
    const bool blocks=build && Matches(kMeshBuildSigAt,kMeshBuildSig,sizeof kMeshBuildSig) &&
                      Matches(kMeshBuild,kMeshBuildHead,sizeof kMeshBuildHead) &&
                      Matches(kModelResDtor,kModelResDtorSig,sizeof kModelResDtorSig) && resVt[0]==image+kModelResDtor &&
                      edf::ChainVtableSlot(resVt,reinterpret_cast<void*>(&ModelResDtorHook),&nextModelResDtor) &&
                      edf::RedirectCall(image+kMeshBuildSite,image+kMeshBuild,reinterpret_cast<void*>(&MeshBuildHook),changed) &&
                      Matches(kHolderCtor,kHolderCtorHead,sizeof kHolderCtorHead) &&
                      std::all_of(std::begin(kHolderSites),std::end(kHolderSites),[&](std::size_t s){
                          return edf::RedirectCall(image+s,image+kHolderCtor,reinterpret_cast<void*>(&HolderHook),changed); });
    const bool preload=blocks &&
                       edf::RedirectCall(image+kScriptSite,image+kPreload,reinterpret_cast<void*>(&PreloadHook),changed) &&
                       edf::RedirectCall(image+kBvmSite,image+kPreload,reinterpret_cast<void*>(&PreloadHook),changed);
    const bool area=preload && InstallArea();   // last: nothing is heard before the rest is in
    installed=area;
    if(area && InstallBuildingStructure())BeginBuildingViews();
    if(area)terrainprops::Install();   // the props a crater takes; without it they stay (logged)
    grassHook=area && Matches(kGrassSubmitSite-sizeof kGrassArgs,kGrassArgs,sizeof kGrassArgs) &&
        edf::RedirectCall(image+kGrassSubmitSite,image+kGrassSubmit,reinterpret_cast<void*>(&GrassSubmitHook),changed);
    if(area && !grassHook)Log("TERRAINDIG grass visibility hook unavailable on this build");
    if(grassHook)Log("FOLIAGE grass render hook=%d",gpufx::foliage::Install());
    Log("HOOK terrain destruct=%d (attach=%d dtor=%d build=%d blocks=%d preload=%d area=%d)",installed,attach,dtor,build,blocks,
        preload,area);
    return installed;
}

namespace {
// The map's model blocks placed (the game thread; no object of the game's stands for one: each DESTRUCT instance of a
// block placed once, upright, at its record's pos and yaw, the map loader's convention 0x1169B0 that
// tools/terrain_check.place has: x' = c x + s z, z' = -s x + c z). Done once per loaded DESTRUCT.
void PlaceBlocks() noexcept {
    const auto d=CurrentDestruct();
    if(d==blocksOf)return;
    // A change of the descriptor can also withdraw live model records
    // without a loader destructor. Never enter the native wait under placeLock.
    if(haveDraws && !WaitRenderFence())return;
    nativeTerrain=d ? StreamWorldFringeLoading() : nullptr;
    AcquireSRWLockExclusive(&placeLock);
    for(auto it=placed.begin();it!=placed.end();) {
        if(!it->second.block){++it;continue;}
        HandOn(it->second);
        it=placed.erase(it);
    }
    std::size_t n=0;
    if(d) {
        std::vector<std::uint32_t> placements(d->pieces.size(),0);
        for(const auto& in:d->instances)if(in.piece<placements.size())++placements[in.piece];
        for(std::uint32_t i=0;i<d->instances.size();++i) {
            const auto& in=d->instances[i];
            if(in.piece>=placements.size() || placements[in.piece]!=1 || (in.flags&terraindig::kInstanceTilted) ||
               d->pieces[in.piece].kind!=terraindig::kPieceBlock)continue;
            Placed& p=placed[i];
            ReplacePlacement(p);
            p.block=true;p.instance=i;p.piece=in.piece;p.d=d;
            const float a=in.rot[1]*3.14159265358979f/180.0f,c=std::cos(a),s=std::sin(a);
            const float m[16]={c,0,-s,0, 0,1,0,0, s,0,c,0, in.pos[0],in.pos[1],in.pos[2],1};
            std::memcpy(p.m,m,sizeof m);
            ++n;
        }
    }
    ReleaseSRWLockExclusive(&placeLock);
    blocksOf=d;
    if(n)Log("TERRAINDIG %zu model blocks placed",n);
}
// Every placed piece whole again and what leaving ones left put back (the game thread, outside the physics step).
// The retired chunk images wait their frames in the tick (the render thread may still draw one).
std::size_t RestoreAll(const char* why) noexcept {
    const bool idle=(!haveDraws && !drawsDue.load(std::memory_order_acquire)) || WaitRenderFence();
    AcquireSRWLockExclusive(&placeLock);
    std::size_t dug=0;
    for(auto& e:placed) {
        if(!e.second.depths.empty() || !e.second.undo.Empty())++dug;
        Restore(e.second);
    }
    if(idle) {
        retired.Landed(GameFrame());
        drawsDue.store(false,std::memory_order_release);
        haveDraws=false;
    }
    const auto completed=receipts;
    receipts={};
    const std::size_t left=pending.size();
    grassWanted=false;
    if(grass)PublishGrass(nullptr);
    PutBackPending();
    const std::size_t live=placed.size();
    ReleaseSRWLockExclusive(&placeLock);
    if(completed.staged && Cfg().debug)
        Log("TERRAINDIG frame seam %s: staged=%llu fields=%llu meshes=%llu restores=%llu drained=%d",
            why,completed.staged,completed.fields,completed.meshes,completed.restores,idle);
    if(installed && (dug || left || Cfg().debug))
        Log("TERRAINDIG %s: %zu of %zu placed pieces put back whole, %zu leaving pieces' ground put back",why,dug,live,left);
    return live;
}

// The props the run's craters took since the tick last looked, removed (the game thread, outside the physics step).
// A prop goes as soon as a field sample it stands on is dug (terraindig::Taken), once: what is removed is f(map,
// events), the same on every machine; a placement whose depths later shrink (the room's repair) keeps its props gone.
const char* OutcomeName(terrainprops::Outcome o) noexcept {
    switch(o){case terrainprops::Outcome::removed:return "removed";case terrainprops::Outcome::gone:return "already gone";
              case terrainprops::Outcome::later:return "later";case terrainprops::Outcome::missing:return "NOT FOUND";
              case terrainprops::Outcome::refused:return "NOT REMOVED";}
    return "?";
}
void ForgetProps() noexcept {
    AcquireSRWLockExclusive(&placeLock);
    propsOf.reset();propsDone.clear();propsDirty.clear();
    ReleaseSRWLockExclusive(&placeLock);
}
void TakeProps() noexcept {
    if(!terrainprops::Ready())return;
    const auto d=CurrentDestruct();
    std::vector<terrainprops::Request> asks;
    std::vector<std::uint32_t> which;   // asks[k]'s prop
    AcquireSRWLockExclusive(&placeLock);
    if(d!=propsOf){propsOf=d;propsDone.assign(d ? d->props.size() : 0,0);}
    if(d)for(const std::uint32_t instance:propsDirty) {
        const auto it=placed.find(instance);
        if(it==placed.end() || it->second.d!=d)continue;
        const Placed& p=it->second;
        const auto first=std::lower_bound(d->props.begin(),d->props.end(),instance,
                                          [](const terraindig::Prop& q,std::uint32_t i){ return q.instance<i; });
        for(auto q=first;q!=d->props.end() && q->instance==instance;++q) {
            const auto index=static_cast<std::uint32_t>(q-d->props.begin());
            if(propsDone[index] || !terraindig::Taken(*d,*q,p.depths))continue;
            terrainprops::Request r;
            r.kind=q->kind;r.record=q->record;
            std::memcpy(r.anchor,q->anchor,sizeof r.anchor);
            // the crater's side of it: the deepest dug sample under it (the same on every machine)
            float deepest=0.0f;
            std::memcpy(r.centre,q->anchor,sizeof r.centre);
            for(std::uint32_t k=0;k<q->keyCount;++k) {
                const std::uint32_t key=d->propKeys[q->firstKey+k];
                const auto i=static_cast<std::int32_t>(key&0xFFFFu),j=static_cast<std::int32_t>(key>>16);
                const float depth=terraindig::DepthOf(p.depths,i,j);
                if(!(depth>deepest))continue;
                deepest=depth;
                const float local[3]={p.grid.x0+static_cast<float>(i)*p.grid.sx,0.0f,p.grid.z0+static_cast<float>(j)*p.grid.sz};
                float world[3];
                ToWorld(p.m,local,world);
                r.centre[0]=world[0];r.centre[2]=world[2];
            }
            if(std::hypot(r.centre[0]-r.anchor[0],r.centre[2]-r.anchor[2])<0.5f)r.centre[0]=r.anchor[0]-1.0f;
            terrainFrame.ToLocal(r.anchor);terrainFrame.ToLocal(r.centre);
            asks.push_back(r);
            which.push_back(index);
        }
    }
    propsDirty.clear();
    ReleaseSRWLockExclusive(&placeLock);
    if(asks.empty())return;
    std::vector<terrainprops::Result> results;
    terrainprops::Remove(asks,results);
    std::size_t removed=0,later=0;
    AcquireSRWLockExclusive(&placeLock);
    const bool same=propsOf==d;
    for(std::size_t k=0;k<asks.size();++k) {
        const terraindig::Prop& q=d->props[which[k]];
        const terrainprops::Result& res=results[k];
        if(res.outcome==terrainprops::Outcome::later) {
            if(same)propsDirty.insert(q.instance);
            ++later;
            continue;
        }
        if(same)propsDone[which[k]]=1;
        removed+=res.outcome==terrainprops::Outcome::removed ? 1 : 0;
        const bool bad=res.outcome==terrainprops::Outcome::missing || res.outcome==terrainprops::Outcome::refused;
        if(logs++<kMostLogs || (Cfg().debug && !bad))
            Log("TERRAINDIG prop %u (%s, record %u, ordinal %u, instance %u) at %.1f %.1f %.1f taken by the crater: %s (%s%s%.2f m)",
                which[k],q.kind==terraindig::kPropRock ? "rock" : "grown",q.record,q.ordinal,q.instance,
                static_cast<double>(q.anchor[0]),static_cast<double>(q.anchor[1]),static_cast<double>(q.anchor[2]),
                OutcomeName(res.outcome),res.what,res.nearest>=0.0f ? ", nearest " : "",
                static_cast<double>(res.nearest>=0.0f ? res.nearest : 0.0f));
    }
    ReleaseSRWLockExclusive(&placeLock);
    if(Cfg().debug && (removed || later))
        Log("TERRAINDIG props: %zu removed, %zu waiting for the map's objects",removed,later);
}
}  // namespace

void TerrainDestructSceneOver() noexcept {
    raycache::Begin(0);
    changedFloors.clear();
    MoveTerrainFrame(nullptr);
    AcquireSRWLockExclusive(&heardLock);
    heard.clear();seen.clear();failedBlasts=0;melts.clear();muted.clear();
    ReleaseSRWLockExclusive(&heardLock);
    ClearBuildingViews();
    ResetBuildingWrecks();
    scorch::Scene(false);
    if(!installed)return;
    RestoreAll("scene over");
    ForgetProps();
    // The scene's pieces leave with group 2's shapes: nothing of theirs is touched again.
    AcquireSRWLockExclusive(&placeLock);
    placed.clear();byFmex.clear();
    ReleaseSRWLockExclusive(&placeLock);
    blocksOf.reset();nativeTerrain.reset();
}

void ResetTerrainDestruct() noexcept {
    changedFloors.clear();
    MoveTerrainFrame(nullptr);
    ClearBuildingViews();
    ResetBuildingWrecks();
    scorch::Scene(true);
    AcquireSRWLockExclusive(&heardLock);
    heard.clear();seen.clear();failedBlasts=0;melts.clear();muted.clear();
    ReleaseSRWLockExclusive(&heardLock);
    // A retry keeps the map's shapes and pieces: every crater of the last run put back here, host and guest alike.
    if(installed)RestoreAll("mission start");
    navchanges::Reset();   // a retry can keep the map and skip its .mac preload
    // The run's Map() makes the map's objects anew (rocks, the grown models: docs/re/terrain-props-re.md): none is gone.
    ForgetProps();
    // The host's next run: its events numbered from 1 again under it, announced at once (TerrainDestructTick); a guest
    // drops the last run's ledger and asks its host for the run.
    node.Mission(plugin_net::NewOrigin());
    lastHashRound=GetTickCount64();
    logs=0;
    loggedRefusal=nullptr;
}

void TerrainDestructTick() noexcept {
    TickBuildingViews();
    scorch::Tick();
    if(!installed){DebugKey();DesyncKey();return;}   // a press says why nothing digs
    terrainprops::RetireFallenTrees();
    // What leaving pieces left in Havok, put back before anything digs again.
    AcquireSRWLockExclusive(&placeLock);
    PutBackPending();
    ReleaseSRWLockExclusive(&placeLock);
    PlaceBlocks();
    DebugKey();
    DesyncKey();
    std::vector<Heard> blasts;
    std::vector<Melt> melted;
    AcquireSRWLockExclusive(&heardLock);
    blasts.swap(heard);
    melted.swap(melts);
    const ULONGLONG now=GameFrame();
    const auto allocationFailures=failedBlasts;
    failedBlasts=0;
    seen.Expire(now);
    muted.erase(std::remove_if(muted.begin(),muted.end(),[now](const Muted& m){ return m.frame+kMutedFrames<now; }),muted.end());
    ReleaseSRWLockExclusive(&heardLock);
    if(allocationFailures)Log("TERRAINDIG no memory for %zu blast observations",allocationFailures);
    // The host digs what it heard (its ini on); a guest drops its own blasts (the host's events dig them everywhere).
    // Online with the room's dig data check not holding, nothing digs and no round goes out (RoomRefuses).
    const bool refused=RoomRefuses();
    if(!refused)node.RefreshData(); // the map can finish loading after the room announced its run
    // A blast can straddle the authored map and its streamed extension.
    // Route the full radius to both owners, each clips to its terrain. No
    // centre-only test and no consumption of the other owner's event.
    const bool streaming=StreamWorldTakesBlasts();
    const auto targets=terraindig::Targets(streaming,streaming && StreamWorldKeepsPlacedTerrain(),
                                           Cfg().terrainDestruction,OnlineHostOnly(),refused);
    if(targets.streamed) {
        for(const Heard& h:blasts)StreamWorldBlast(h.centre,h.radius,h.damage,h.demolitionFlags);
        for(const Melt& m:melted)StreamWorldMelt(m.centre,m.radius,m.depth,m.opening,m.ridge,m.reuse);
    }
    // Still drain shells when disabled or refused, so old impacts never
    // replay on re-enabling the map or admitting a new peer.
    if(streaming)StreamWorldFarShells(targets.streamed);
    // The room's check holding again mid-mission (the host: a member that held it read right, or left): the guests
    // missed nothing dug (the host dug nothing meanwhile) but hellos it dropped meanwhile; a round now hands every guest
    // the run and the dug pieces, and one that lacks some asks for their grids (terrain_destruct_net.h).
    const bool reopened=wasRefused && !refused;
    wasRefused=refused;
    if(targets.placed){HostBlasts(blasts);HostMelts(melted);}
    AcquireSRWLockExclusive(&placeLock);
    BringAll();
    RefreshGrass();
    PublishRedrawn();
    ReleaseSRWLockExclusive(&placeLock);
    if(!FrameSeamReady() && drawsDue.load(std::memory_order_acquire) && WaitRenderFence())AfterRender();
    TakeProps();
    for(const auto& r:changedFloors)
        voxel::OnGroundChanged(terrainFrame.Local(0,r.x0),terrainFrame.Local(2,r.z0),
                          terrainFrame.Local(0,r.x1),terrainFrame.Local(2,r.z1));
    changedFloors.clear();
    // The host's hash round: its run (even with nothing dug) and each dug piece's (seq, hash) to every guest, which
    // takes the run (a new one: its pieces whole) and asks for the grid of a piece that differs or that it lacks. The
    // first right after the mission's start, then every ini TerrainDestructHashSeconds (0: that first alone).
    const int period=Cfg().terrainDestructHashSeconds;
    const ULONGLONG ms=GetTickCount64();
    if(!refused && (reopened || node.RoundDue() || (period>0 && ms-lastHashRound>=static_cast<ULONGLONG>(period)*1000u))) {
        lastHashRound=ms;
        const std::size_t rows=node.HashRound();
        if(rows && Cfg().debug)Log("TERRAINDIG hash round: %zu dug pieces sent",rows);
    }
    // What the render thread may still have drawn a few frames ago, freed.
    AcquireSRWLockExclusive(&placeLock);
    retired.Free(now,kRetireFrames,&FreePublished);
    ReleaseSRWLockExclusive(&placeLock);
}

plugin_net::Channel TerrainDestructNetChannel() noexcept {
    plugin_net::Channel c;
    c.name="terrain destruct";c.magic=terraindig::net::kMagic;c.version=terraindig::net::kVersion;
    c.minSize=terraindig::net::kMinMessage;c.maxSize=terraindig::net::kMaxMessage;
    c.receive=&Receive;c.reset=&NetReset;c.joined=&Joined;
    return c;
}
}  // namespace crew

namespace crew { std::shared_ptr<const terraindig::Destruct> BuildingViewMap() noexcept {return CurrentDestruct();} }
