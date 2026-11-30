// Terrain destruction (ini TerrainDestruction; the pure part is terrain_destruct_logic.h, the data Mods\MAP\<NAME>.DESTRUCT
// written by the installer, docs/destruct-format.md). A blast (the area damage 0x542860, its GDI in rcx: +0x30 centre,
// +0x50 damage, +0x58 radius) digs the FMB terrain piece it lands on: the depth at its centre is the host's
// CentreDepth (power x ini scale / hardness of the ground there; a building's footprint is hardness 3), spread by
// Falloff, at most 1 m a point all blasts summed, never outside the map's dig rectangle (its boundary ring). Only a real
// explosion digs: damage > 0 (a healing / buffing area has none or less) and radius > 0 (GDI +0x60 bit 0x02 is set by
// the bullet's 0x2320F8 when its AmmoExplosion > 0, the same as +0x58 > 0). A crater is f(map, event): the host numbers each piece's
// events, every machine (the host itself included) applies them in that order through one Apply; a guest never digs
// from a blast of its own, it takes the host's events, a joining guest each dug piece's events or grid, and the host's
// periodic hash round repairs a guest's piece that differs with the host's grid (terrain_destruct_net.h, channel TDIG).
//
// What is changed, per placed piece (only pieces placed once on the map: TerrainShare draws every placement of an FMB
// from one decode, docs/map-redesign-re-fmbrt.md conclusion 3):
//  - render: the leaf chunk L (0x10D8A0's block +0x10) is drawn through L+0xF8. The original geometry is copied on the
//    CPU when the chunk is built (calls 0x10C940 / 0x10C9A0 into 0x10D8A0, the device in rdx); a dug leaf is rebuilt
//    on the depth grid (Rebuild: subdivided, normals recomputed) into a new chunk image G (a copy of L with its own
//    vertex buffer L+0x140 and index buffers mesh+8) and L+0xF8 is pointed at G;
//  - collision: the piece's height field underlay (map_underlay.py, hknpDefaultHeightFieldGeometry vtable 0x18BBB00;
//    in the world one instance of the compound the game merges the model's bodies into, terraindig::hk) is lowered by the same depths on the same grid (the dig grid IS the field's sample grid), updateRegion 0xE3C530;
//    the ground mesh instance over a dug point (the stock collision: render = collision) is disabled
//    (hknpShapeInstance, stride 0x40, flags u16 at +0x1E bit 0x40), so the field carries what stands there: only an
//    instance the installer measured lying on the field (DESTRUCT ground gaps, at most kGapMost above it), never a
//    bridge or a raised slab whose whole instance would go with one crater.
// Havok is written on the game thread alone, outside the physics step: the tick (digs, and what a destroyed piece left
// to put back), the mission's start (every piece whole: a retry keeps the map's shapes) and the scene's end
// (TerrainDestructSceneOver, mission.cpp, before group 2's shapes are freed). The piece's destructor (Preload_Fmex
// vtable 0x176BF88 slot 2) only points its chunks back at themselves and hands its Havok undo to the tick. Logs:
// TERRAINDIG. All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "terrain_destruct.h"
#include "terrain_destruct_logic.h"
#include "terrain_destruct_net.h"
#include "edf_layout.h"
#include "memory.h"
#include "edf/patch.h"
#include "edf/input_source.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "hud.h"
#include "heli.h"
#include "online_authority.h"
#include "room_pack.h"
#include "map.h"
#include "npc_navmesh.h"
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
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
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
const unsigned char kVbBuildSig[]={0x40,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x55};
const unsigned char kIbBuildSig[]={0x4C,0x8B,0xDC,0x48,0x83,0xEC,0x68,0x48,0x8B,0x05};
const unsigned char kWrapperFreeSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x83,0x79,0x18,0x00,0x48,0x8B,0xD9,0x74,0x1A,0x48,0x8B,0x01};
const unsigned char kUpdateRegionSig[]={0x48,0x8B,0xC4,0x48,0x81,0xEC,0x08,0x01,0x00,0x00};
constexpr std::size_t kFmexVtbl=0x176BF88,kAttachSlot=0,kDtorSlot=2,kFmexMatrix=0x1200,kFieldRender=0x10D8;
constexpr std::size_t kChunkSize=0x190,kChunkSelf=0xF8,kChunkVb=0x140,kChunkMeshes=0x168,kChunkMeshBegin=0x170,
                      kChunkMeshCount=0x180,kMeshSize=0xA0,kMeshIb=8;
// Havok (heli.cpp CastRay / BodyKind, docs/raycast-re.md, pylib/hkheightfield.py for the field's native layout).
constexpr std::size_t kHavokGlobal=0x20B2958,kCastRay=0x11A7EE0,kHitReset=0xFDF00,kGroundVtbl=0x179CBE8,kGroundAdd=0x208850;
const unsigned char kCastRaySig[]={0x40,0x53,0x56,0x57,0x48,0x81,0xEC,0xA0,0x00,0x00,0x00,0x48,0x8B,0x05,0x66,0x71};
const unsigned char kHitResetSig[]={0x33,0xD2,0xB8,0xFF,0xFF,0x00,0x00,0x89,0x51,0x0C,0x0F,0x28,0x05,0x1F,0x4B,0xE8};
const unsigned char kGroundAddSig[]={0xF6,0x42,0x6C,0x02,0x0F,0x85,0x26,0xB1,0xB8,0x00,0xC3};
constexpr std::size_t kWorldVtbl=0x18BC9C0,kWorldBodies=0x18,kWorldBodyCount=0x20,kBodySize=0xB0,kBodyPos=0x30,
                      kBodyId=0x50,kBodyShape=0x78;
constexpr std::size_t kFieldGeomVtbl=0x18BBB00,kShapeGeom=0x48,kShapeIntSizeX=0x58,kShapeIntToFloat=0x80,
                      kGeomStorage=0x18,kGeomStorageSize=0x20,kGeomResX=0x3C,kGeomResZ=0x40,kGeomScale=0x44,kGeomOffset=0x48;
// Compounds and their instances (the merged model compound that holds the underlay, the ground compounds): the walk is
// terraindig::hk (terrain_destruct_logic.h).
using terraindig::hk::kInstanceFlags;
using terraindig::hk::kInstanceEnabled;
constexpr float kFieldMismatch=0.5f;   // m a field sample may sit under its render surface and still be dug with it
constexpr int kMostLogs=64;
constexpr std::size_t kMostHeard=256;   // blasts waiting for the tick (a frame of more is cut)
constexpr ULONGLONG kRetireFrames=3;     // frames a retired chunk image lives on (the render thread may still draw it)

using PreloadFn=void(__fastcall*)(void*,const wchar_t*,std::int32_t,std::int32_t);
using BuildFn=void*(__fastcall*)(void*,void*,const unsigned char*,void**);
using AttachFn=void(__fastcall*)(void*);
using DtorFn=void*(__fastcall*)(unsigned char*,unsigned);
using VbBuildFn=void(__fastcall*)(void*,void*,int,int,const void*);
using IbBuildFn=void(__fastcall*)(void*,void*,int,const void*);
using WrapperFreeFn=void(__fastcall*)(void*);
using UpdateRegionFn=void(__fastcall*)(void*,int,int,int,int);
struct alignas(16) RayInput { float from[4],to[4]; std::uint32_t filter,unk24; std::uint64_t pad; };
static_assert(sizeof(RayInput)==0x30,"EdfRayInput");
struct alignas(16) RayHits { unsigned char raw[0xA0]; };

bool installed=false;
void* nextAttach=nullptr;
void* nextDtor=nullptr;
std::atomic<int> logs{0};   // the attach hook (loader threads) and the game thread count it

// ------------------------------------------------------------------------------------------- the map's data and copies
struct MeshGrid { float cx=1,cz=1,ox=0,oz=0; std::uint32_t cols=0,rows=0; std::vector<std::uint8_t> layer; };
struct LeafCopy {
    void* device=nullptr;
    std::vector<Vertex> verts;
    std::vector<std::vector<std::uint16_t>> meshes;
    std::vector<MeshGrid> grids;
    float lo[3]={},hi[3]={};
};
SRWLOCK dataLock=SRWLOCK_INIT;   // destruct, filter, copies (the build hook runs on the loader's threads)
std::shared_ptr<const terraindig::Destruct> destruct;
std::unordered_multimap<std::uint32_t,terraindig::Leaf> filter;   // leaves of pieces placed once, by vertex count
std::unordered_map<unsigned char*,std::shared_ptr<const LeafCopy>> copies;   // by chunk L

std::shared_ptr<const terraindig::Destruct> CurrentDestruct() noexcept {
    AcquireSRWLockShared(&dataLock);
    auto d=destruct;
    ReleaseSRWLockShared(&dataLock);
    return d;
}

// --------------------------------------------------------------------------------------------------- placed pieces
struct Field {
    unsigned char* top=nullptr;     // the body's shape the field is in (itself, or the model's merged compound)
    unsigned char* shape=nullptr;
    std::uint16_t* storage=nullptr;
    std::int32_t resX=0,resZ=0;
    float hScale=0,hOff=0,yBase=0;
};
struct Published {
    unsigned char* chunk=nullptr;   // L
    unsigned char* image=nullptr;   // G (0x190, _aligned_malloc)
    unsigned char* meshes=nullptr;  // G's mesh array (_aligned_malloc)
    std::size_t nmesh=0;
    std::vector<Vertex> verts;
    std::vector<std::vector<std::uint16_t>> idx;
    ULONGLONG retiredAt=0;
};
// What a placement wrote into Havok, to put back: its field's samples and its ground mesh instances' flags.
struct Undo {
    Field field;
    std::unordered_map<std::uint32_t,std::uint16_t> samples;   // field sample index -> its original
    std::int32_t si0=INT_MAX,sj0=INT_MAX,si1=-1,sj1=-1;         // the samples written
    std::map<unsigned char*,std::uint16_t> instances;          // ground mesh instance -> its original flags
    bool Empty() const noexcept { return samples.empty() && instances.empty(); }
};
struct Placed {
    unsigned char* fmex=nullptr;
    std::uint32_t instance=0,piece=0;
    float m[16]={};
    std::shared_ptr<const terraindig::Destruct> d;
    bool resolved=false,usable=false;
    std::vector<unsigned char*> chunks;
    std::vector<std::shared_ptr<const LeafCopy>> leaves;
    Undo undo;   // undo.field: the piece's height field underlay
    terraindig::Grid grid;
    terraindig::Depths depths;
    std::unordered_map<unsigned char*,std::unique_ptr<Published>> published;   // by L
    terraindig::net::Applied applied;   // what of the room's ledger this placement has (terrain_destruct_net.h)
    std::set<std::uint32_t> offGround;   // ground mesh instances left on (logged once)
};
SRWLOCK placeLock=SRWLOCK_INIT;   // everything below: attach / destructor (any thread) against the tick's digs
std::map<std::uint32_t,Placed> placed;          // by DESTRUCT instance
std::unordered_map<unsigned char*,std::uint32_t> byFmex;
std::vector<std::unique_ptr<Published>> retired;
std::vector<Undo> pending;   // a destroyed / replaced placement's Havok undo, put back by the game thread

// ------------------------------------------------------------------------------------------- the blasts and the room
struct Heard { float centre[3]; float radius,damage; const void* gdi; ULONGLONG frame; };
SRWLOCK heardLock=SRWLOCK_INIT;
std::vector<Heard> heard;
std::vector<terraindig::Seen> seen;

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
    const std::wstring name=MapName(path);
    if(name.empty())return;
    // An imported map (tools/map_import.py) has a <NAME>.MAPINFO.JSON: its navmesh is a donor's, the soldiers do not walk it.
    navmesh::MapLoading(GetFileAttributesW((GameDir()+L"\\Mods\\MAP\\"+name+L".MAPINFO.JSON").c_str())!=INVALID_FILE_ATTRIBUTES);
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
    std::size_t once=0;
    if(load==terraindig::Load::ok) {
        std::vector<std::uint32_t> placements(d->pieces.size(),0);
        for(const auto& in:d->instances)if(in.piece<placements.size())++placements[in.piece];
        for(std::size_t p=0;p<d->pieces.size();++p) {
            if(placements[p]!=1)continue;
            ++once;
            const auto& c=d->pieces[p];
            for(std::uint32_t k=0;k<c.leafCount && c.firstLeaf+k<d->leaves.size();++k)
                leaves.emplace(d->leaves[c.firstLeaf+k].verts,d->leaves[c.firstLeaf+k]);
        }
    }
    AcquireSRWLockExclusive(&dataLock);
    if(load==terraindig::Load::ok){destruct=d;filter.swap(leaves);}
    else{destruct.reset();filter.clear();}
    ReleaseSRWLockExclusive(&dataLock);
    if(load==terraindig::Load::ok && d->pieces.empty())   // a city map: its ground is model blocks, no FMB piece (layer D digs FMB)
        Log("TERRAINDIG map %ls: 0 pieces: no FMB terrain piece on this map (its ground is model blocks): nothing dug, hash %016llx",
            name.c_str(),static_cast<unsigned long long>(d->hash));
    else if(load==terraindig::Load::ok)
        Log("TERRAINDIG map %ls: %zu pieces (%zu placed once, dug), %zu placements, hash %016llx",name.c_str(),
            d->pieces.size(),once,d->instances.size(),static_cast<unsigned long long>(d->hash));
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
template<class T> T Rd(const unsigned char* p,std::size_t off) noexcept { T v;std::memcpy(&v,p+off,sizeof v);return v; }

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
    return c;
}
void* __fastcall BuildHook(void* task,void* device,const unsigned char* payload,void** out) {
    void* const r=reinterpret_cast<BuildFn>(image+kBuild)(task,device,payload,out);
    unsigned char* chunk=Readable(out,8) ? static_cast<unsigned char*>(out[0]) : nullptr;
    if(!chunk)return r;
    std::shared_ptr<LeafCopy> c=Digging() ? CopyLeaf(device,payload) : nullptr;
    AcquireSRWLockExclusive(&dataLock);
    if(c)copies[chunk]=std::move(c);
    else copies.erase(chunk);   // a chunk at an address a dead one had
    ReleaseSRWLockExclusive(&dataLock);
    return r;
}

// ------------------------------------------------------------------------------ placement: attach / the destructor
void ReleaseChunks(Placed& p) noexcept;
void HandOn(Placed& p) noexcept;

void __fastcall AttachHook(void* self) {
    reinterpret_cast<AttachFn>(nextAttach)(self);
    auto* fmex=static_cast<unsigned char*>(self);
    const auto d=CurrentDestruct();
    if(!d || !Readable(fmex+kFmexMatrix,64))return;
    float m[16];
    std::memcpy(m,fmex+kFmexMatrix,sizeof m);
    if(!Upright(m))return;
    std::vector<std::uint32_t> placements(d->pieces.size(),0);
    for(const auto& in:d->instances)if(in.piece<placements.size())++placements[in.piece];
    for(std::uint32_t i=0;i<d->instances.size();++i) {
        const auto& in=d->instances[i];
        if(in.piece>=placements.size() || placements[in.piece]!=1 || (in.flags&terraindig::kInstanceTilted))continue;
        if(std::fabs(in.pos[0]-m[12])>0.05f || std::fabs(in.pos[1]-m[13])>0.05f || std::fabs(in.pos[2]-m[14])>0.05f)continue;
        AcquireSRWLockExclusive(&placeLock);
        Placed& p=placed[i];
        if(p.fmex) {   // the instance placed again (another Fmex, or this one attached twice): the old one's state handed on
            HandOn(p);
            const auto old=byFmex.find(p.fmex);
            if(old!=byFmex.end() && old->second==i)byFmex.erase(old);
        }
        p=Placed{};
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
    if(p.image)ReleaseWrapper(p.image+kChunkVb);
    for(std::size_t i=0;p.meshes && i<p.nmesh;++i)ReleaseWrapper(p.meshes+i*kMeshSize+kMeshIb);
    _aligned_free(p.meshes);_aligned_free(p.image);
    p.meshes=p.image=nullptr;
}

// The piece's chunks drawn from themselves again (placeLock held; any thread: only the plugin's own pointer at L+0xF8).
// What was published retires (freed kRetireFrames on: the render thread may hold it).
void ReleaseChunks(Placed& p) noexcept {
    for(auto& e:p.published) {
        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(e.first+kChunkSelf),e.first);
        e.second->retiredAt=GameFrame();
        retired.push_back(std::move(e.second));
    }
    p.published.clear();
}
// Havok as it was (placeLock held; the game thread, outside the physics step): the field's samples and the ground mesh
// instances' flags.
void PutBack(Undo& u) noexcept {
    if(u.field.storage && u.si1>=0) {
        for(const auto& s:u.samples)u.field.storage[s.first]=s.second;
        reinterpret_cast<UpdateRegionFn>(image+kUpdateRegion)(u.field.shape,u.si0,u.sj0,u.si1,u.sj1);
    }
    for(const auto& s:u.instances)*reinterpret_cast<std::uint16_t*>(s.first+kInstanceFlags)=s.second;
    u.samples.clear();u.instances.clear();u.si0=u.sj0=INT_MAX;u.si1=u.sj1=-1;
}
// The piece whole again here (placeLock held; the game thread): chunks, field, instances, its grid and what it applied.
void Restore(Placed& p) noexcept {
    ReleaseChunks(p);
    PutBack(p.undo);
    p.depths.clear();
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
    p.depths.clear();
}
// The game thread: what leaving placements left, put back.
void PutBackPending() noexcept {
    for(Undo& u:pending)PutBack(u);
    pending.clear();
}

void* __fastcall DtorHook(unsigned char* self,unsigned flags) {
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

// ------------------------------------------------------------------------------- resolving a placement (game thread)
const unsigned char* HavokWorld() noexcept {
    const auto g=At<unsigned char*>(image,kHavokGlobal);
    if(!Readable(g,0x70))return nullptr;
    const auto holder=At<unsigned char*>(g,0x68);
    if(!holder || !Readable(holder+0x20,kWorldBodyCount+4))return nullptr;
    const unsigned char* world=holder+0x20;
    return At<const unsigned char*>(world,0)==image+kWorldVtbl ? world : nullptr;
}
const unsigned char* Body(const unsigned char* world,std::uint32_t id) noexcept {
    const std::uint32_t index=id&0xFFFFFFu;
    const auto bodies=At<const unsigned char*>(world,kWorldBodies);
    if(!bodies || index>=At<std::uint32_t>(world,kWorldBodyCount))return nullptr;
    const unsigned char* b=bodies+static_cast<std::size_t>(index)*kBodySize;
    return Readable(b,kBodySize) && (At<std::uint32_t>(b,kBodyId)&0xFFFFFFu)==index ? b : nullptr;
}
// The piece's height field underlay: a field in the placement's space, its first sample near the piece's corner. The
// field is one instance of the model's merged compound (terraindig::hk: the game merges a model's bodies when it builds
// them), or a body of its own when it is the model's only shape: every body's shape tree is walked.
bool FindField(Placed& p,std::size_t* fieldsSeen) noexcept {
    *fieldsSeen=0;
    const unsigned char* world=HavokWorld();
    if(!world)return false;
    const auto bodies=At<const unsigned char*>(world,kWorldBodies);
    const std::uint32_t count=At<std::uint32_t>(world,kWorldBodyCount);
    const terraindig::Piece& c=p.d->pieces[p.piece];
    const auto readable=[](const void* q,std::size_t n){ return Readable(q,n); };
    float best=1e30f;
    for(std::uint32_t k=0;bodies && k<count && k<0x400000;++k) {
        const unsigned char* b=bodies+static_cast<std::size_t>(k)*kBodySize;
        if(!Readable(b,kBodySize))continue;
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
            ++*fieldsSeen;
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
            float local[3];
            ToModel(p.m,at.t,local);
            if(std::fabs(local[1])>1.0f || local[0]<c.lo[0]-1.0f || local[0]>c.hi[0]+1.0f || local[2]<c.lo[2]-1.0f ||
               local[2]>c.hi[2]+1.0f)return;
            const float off=std::fabs(local[0]-c.lo[0])+std::fabs(local[2]-c.lo[2]);
            if(off>=best)return;
            best=off;
            p.undo.field={top,shape,storage,resX,resZ,At<float>(geom,kGeomScale),At<float>(geom,kGeomOffset),local[1]};
            p.grid={local[0],local[2],s[0],s[2],resX,resZ};
        });
    }
    return p.undo.field.storage!=nullptr;
}
bool Resolve(Placed& p) noexcept {
    if(p.resolved)return p.usable;
    p.resolved=true;
    const terraindig::Piece& c=p.d->pieces[p.piece];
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
    std::size_t fields=0;
    if(!FindField(p,&fields)) {
        Log("TERRAINDIG instance %u: no height field underlay found (%zu height fields in the world, none on this piece): not dug",
            p.instance,fields);
        return false;
    }
    Log("TERRAINDIG instance %u: %zu leaves, field %dx%d step %.3f x %.3f at %.2f %.2f %.2f (model), %s",p.instance,
        p.chunks.size(),p.undo.field.resX,p.undo.field.resZ,static_cast<double>(p.grid.sx),static_cast<double>(p.grid.sz),
        static_cast<double>(p.grid.x0),static_cast<double>(p.undo.field.yBase),static_cast<double>(p.grid.z0),
        p.undo.field.top==p.undo.field.shape ? "a body of its own" : "in the model's compound");
    p.usable=true;
    return true;
}

// ------------------------------------------------------------------------------------------------ the dig itself
bool Surface(const Placed& p,float x,float z,float* y) noexcept {
    bool any=false;
    float top=-1e30f;
    for(const auto& l:p.leaves) {
        if(x<l->lo[0]-1e-3f || x>l->hi[0]+1e-3f || z<l->lo[2]-1e-3f || z>l->hi[2]+1e-3f)continue;
        for(const auto& mesh:l->meshes) {
            float h=0.0f;
            if(terraindig::SurfaceOn(l->verts,mesh,x,z,&h) && h>top){top=h;any=true;}
        }
    }
    if(any)*y=top;
    return any;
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

// One leaf's dug geometry drawn: G, a copy of the chunk with buffers of its own, then L+0xF8 -> G.
bool Publish(Placed& p,std::size_t leaf,std::vector<Vertex>&& verts,std::vector<std::vector<std::uint16_t>>&& idx) noexcept {
    unsigned char* chunk=p.chunks[leaf];
    const LeafCopy& c=*p.leaves[leaf];
    const std::size_t nmesh=c.meshes.size();
    auto* oldMeshes=*reinterpret_cast<unsigned char**>(chunk+kChunkMeshBegin);
    if(*reinterpret_cast<std::uint64_t*>(chunk+kChunkMeshCount)!=nmesh || !oldMeshes || !Readable(oldMeshes,nmesh*kMeshSize))
        return false;
    for(const auto& m:idx)if(m.empty())return false;
    auto pub=std::make_unique<Published>();
    pub->chunk=chunk;pub->nmesh=nmesh;pub->verts=std::move(verts);pub->idx=std::move(idx);
    pub->image=static_cast<unsigned char*>(_aligned_malloc(kChunkSize,16));
    pub->meshes=static_cast<unsigned char*>(_aligned_malloc(nmesh*kMeshSize,16));
    if(!pub->image || !pub->meshes){_aligned_free(pub->image);_aligned_free(pub->meshes);return false;}
    std::memcpy(pub->image,chunk,kChunkSize);
    *reinterpret_cast<unsigned char**>(pub->image+kChunkSelf)=pub->image;   // G's own +0xF8 at G (L's copied points at L)
    std::memcpy(pub->meshes,oldMeshes,nmesh*kMeshSize);
    // The wrappers of our own (their vtables kept, the rest empty as 0x115F850 leaves them), then built.
    std::memset(pub->image+kChunkVb+8,0,0x20);
    for(std::size_t i=0;i<nmesh;++i)std::memset(pub->meshes+i*kMeshSize+kMeshIb+8,0,0x20);
    reinterpret_cast<VbBuildFn>(image+kVbBuild)(pub->image+kChunkVb,c.device,static_cast<int>(pub->verts.size()),
                                                static_cast<int>(sizeof(Vertex)),pub->verts.data());
    for(std::size_t i=0;i<nmesh;++i)
        reinterpret_cast<IbBuildFn>(image+kIbBuild)(pub->meshes+i*kMeshSize+kMeshIb,c.device,
                                                    static_cast<int>(pub->idx[i].size()),pub->idx[i].data());
    // The mesh vector's pointers into the old array moved to ours.
    const auto lo=reinterpret_cast<std::uintptr_t>(oldMeshes),hi=lo+nmesh*kMeshSize;
    for(std::size_t off=kChunkMeshes;off<kChunkMeshes+0x20;off+=8) {
        auto& q=*reinterpret_cast<std::uintptr_t*>(pub->image+off);
        if(q>=lo && q<=hi)q=q-lo+reinterpret_cast<std::uintptr_t>(pub->meshes);
    }
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(chunk+kChunkSelf),pub->image);
    auto& slot=p.published[chunk];
    if(slot){slot->retiredAt=GameFrame();retired.push_back(std::move(slot));}
    slot=std::move(pub);
    return true;
}

// The ground mesh instance over (x, z) disabled when the map ray still meets it above the dug surface, and the
// installer measured it lying on the field (its ground gap at most kGapMost): a bridge, a slab or a ramp standing off
// the field is left (one crater would take it whole).
// The flag is read by the queries' and the narrow phase's walk of the compound each time; no cache of the instance is
// rebuilt (the write interface's body rebuild, vtable 0x18BC740 slot 47, is not called: its arguments are unverified).
void DisableGroundOver(Placed& p,const unsigned char* world,float x,float surface,float z,float dug) noexcept {
    float from[3]={x,surface+2.0f,z},to[3]={x,dug-1.0f,z},a[3],b[3];
    ToWorld(p.m,from,a);ToWorld(p.m,to,b);
    const auto g=At<unsigned char*>(image,kHavokGlobal);
    const RayInput in{{a[0],a[1],a[2],1.0f},{b[0],b[1],b[2],1.0f},0x16,0,0};
    RayHits col{};
    *reinterpret_cast<const void**>(col.raw)=image+kGroundVtbl;
    reinterpret_cast<void(*)(void*)>(image+kHitReset)(&col);
    reinterpret_cast<void(*)(void*,void*,const RayInput*)>(image+kCastRay)(g+0x10,&col,&in);
    if(*reinterpret_cast<const std::int32_t*>(col.raw+0x0C)==0)return;
    float hit[3],local[3];
    std::memcpy(hit,col.raw+0x30,12);
    ToModel(p.m,hit,local);
    if(local[1]<dug+0.05f)return;   // already the dug surface (the field)
    const std::uint32_t id=Rd<std::uint32_t>(col.raw,0x78),key=Rd<std::uint32_t>(col.raw,0x7C);
    const unsigned char* body=Body(world,id);
    if(!body)return;
    auto* top=At<unsigned char*>(body,kBodyShape);
    if(!top)return;
    // This piece's: the body that holds its field (the model's merged compound), or one at the placement.
    const float* t=reinterpret_cast<const float*>(body+kBodyPos);
    if(top!=p.undo.field.top &&
       (std::fabs(t[0]-p.m[12])>0.05f || std::fabs(t[1]-p.m[13])>0.05f || std::fabs(t[2]-p.m[14])>0.05f))return;
    terraindig::hk::KeyHit kh;
    if(!terraindig::hk::KeyToInstance(top,key,p.undo.field.shape,[](const void* q,std::size_t n){ return Readable(q,n); },&kh))
        return;
    unsigned char* inst=kh.inst;
    if(!Readable(inst,terraindig::hk::kInstanceSize,true))return;
    auto& flags=*reinterpret_cast<std::uint16_t*>(inst+kInstanceFlags);
    if(!(flags&kInstanceEnabled) || p.undo.instances.count(inst))return;
    const std::uint32_t count=kh.count,index=kh.index;
    const float gap=terraindig::GroundGap(*p.d,p.piece,static_cast<std::uint32_t>(count),index);
    if(!(gap<=terraindig::kGapMost)) {
        if(p.offGround.insert(index).second && logs++<kMostLogs)
            Log("TERRAINDIG instance %u: ground mesh instance %u of %u stands %.2f m off the field: left on (not dug through)",
                p.instance,index,count,static_cast<double>(gap));
        return;
    }
    p.undo.instances.emplace(inst,flags);
    flags=static_cast<std::uint16_t>(flags&~kInstanceEnabled);
    if(logs++<kMostLogs)Log("TERRAINDIG instance %u: ground mesh instance %u of %u (key %08x, gap %.2f m) off over the crater (it stood %.2f m above)",
                            p.instance,index,count,key,static_cast<double>(gap),static_cast<double>(local[1]-dug));
}

/// The piece's grid set to `target` (placeLock held, the piece resolved and usable), every point that differs from its
// grid now inside [i0, i1] x [j0, j1]: the leaves over the box rebuilt from their originals (a leaf left with no dug point
// drawn from itself again), the field's samples lowered to the target (a point no longer dug: its original back), the
// ground mesh over each dug point handed to the field (and every instance back when the piece is whole again). False: a
// leaf would pass kMaxVertices: nothing changed.
bool Commit(Placed& p,terraindig::Depths& target,std::int32_t i0,std::int32_t j0,std::int32_t i1,std::int32_t j1,
            std::size_t* drawn,std::size_t* rebuilt) noexcept {
    const float x0=p.grid.x0+static_cast<float>(i0-1)*p.grid.sx,x1=p.grid.x0+static_cast<float>(i1+1)*p.grid.sx;
    const float z0=p.grid.z0+static_cast<float>(j0-1)*p.grid.sz,z1=p.grid.z0+static_cast<float>(j1+1)*p.grid.sz;
    struct Built { std::size_t leaf; std::vector<Vertex> v; std::vector<std::vector<std::uint16_t>> m; };
    std::vector<Built> built;
    for(std::size_t k=0;k<p.leaves.size();++k) {
        const LeafCopy& l=*p.leaves[k];
        if(l.hi[0]<x0 || l.lo[0]>x1 || l.hi[2]<z0 || l.lo[2]>z1)continue;
        Built r{k,{},{}};
        if(!terraindig::Rebuild(l.verts,l.meshes,p.grid,target,r.v,r.m)) {
            Log("TERRAINDIG instance %u: leaf %zu would pass %u vertices: refused",p.instance,k,terraindig::kMaxVertices);
            return false;
        }
        built.push_back(std::move(r));
    }
    p.depths.swap(target);
    *drawn=0;*rebuilt=built.size();
    for(Built& r:built) {
        if(r.v.size()==p.leaves[r.leaf]->verts.size()) {   // no triangle cut: the leaf as it was
            unsigned char* chunk=p.chunks[r.leaf];
            const auto pub=p.published.find(chunk);
            if(pub==p.published.end())continue;
            InterlockedExchangePointer(reinterpret_cast<void* volatile*>(chunk+kChunkSelf),chunk);
            pub->second->retiredAt=GameFrame();
            retired.push_back(std::move(pub->second));
            p.published.erase(pub);
            continue;
        }
        *drawn+=Publish(p,r.leaf,std::move(r.v),std::move(r.m)) ? 1 : 0;
    }
    // The field: each point of the box at its original minus its depth.
    const std::int32_t resX=p.undo.field.resX;
    bool wrote=false;
    for(std::int32_t j=j0;j<=j1;++j)
        for(std::int32_t i=i0;i<=i1;++i) {
            if(!terraindig::InGrid(p.grid,i,j) || i>=p.undo.field.resX || j>=p.undo.field.resZ)continue;
            const float d=terraindig::DepthOf(p.depths,i,j);
            const std::uint32_t at=static_cast<std::uint32_t>(j)*static_cast<std::uint32_t>(resX)+static_cast<std::uint32_t>(i);
            const auto was=p.undo.samples.find(at);
            if(!(d>0.0f)) {
                if(was!=p.undo.samples.end() && p.undo.field.storage[at]!=was->second){p.undo.field.storage[at]=was->second;wrote=true;}
                continue;
            }
            const std::uint16_t orig=was!=p.undo.samples.end() ? was->second : p.undo.samples.emplace(at,p.undo.field.storage[at]).first->second;
            const float h=static_cast<float>(orig)*p.undo.field.hScale+p.undo.field.hOff-d;
            p.undo.field.storage[at]=std::min(orig,terraindig::Quantize(h,p.undo.field.hScale,p.undo.field.hOff));
            wrote=true;
        }
    if(wrote) {
        const std::int32_t ri0=std::max(0,i0-1),rj0=std::max(0,j0-1);
        const std::int32_t ri1=std::min(p.undo.field.resX-1,i1+1),rj1=std::min(p.undo.field.resZ-1,j1+1);
        reinterpret_cast<UpdateRegionFn>(image+kUpdateRegion)(p.undo.field.shape,ri0,rj0,ri1,rj1);
        p.undo.si0=std::min(p.undo.si0,ri0);p.undo.sj0=std::min(p.undo.sj0,rj0);p.undo.si1=std::max(p.undo.si1,ri1);p.undo.sj1=std::max(p.undo.sj1,rj1);
    }
    // The ground mesh: over every dug point of the box (in (j, i) order) handed to the field; all of it back once whole.
    if(p.depths.empty()) {
        for(const auto& s:p.undo.instances)*reinterpret_cast<std::uint16_t*>(s.first+kInstanceFlags)=s.second;
        p.undo.instances.clear();
    } else if(const unsigned char* world=HavokWorld()) {
        for(std::int32_t j=j0;j<=j1;++j)
            for(std::int32_t i=i0;i<=i1;++i) {
                const float d=terraindig::DepthOf(p.depths,i,j);
                if(!(d>0.0f))continue;
                const float x=p.grid.x0+static_cast<float>(i)*p.grid.sx,z=p.grid.z0+static_cast<float>(j)*p.grid.sz;
                float y=0.0f;
                if(Surface(p,x,z,&y))DisableGroundOver(p,world,x,y,z,y-d);
            }
    }
    return true;
}

// One event on its placement (placeLock held). The same on every machine: f(the installed map, the event).
bool Apply(const terraindig::Event& e) noexcept {
    const auto it=placed.find(e.instance);
    if(it==placed.end()){if(logs++<kMostLogs)Log("TERRAINDIG event %u: instance %u not placed here",e.seq,e.instance);return false;}
    Placed& p=it->second;
    if(!Resolve(p))return false;
    terraindig::Blast b{};
    ToModel(p.m,e.centre,b.centre);
    b.radius=e.radius;b.damage=e.damage;
    terraindig::Depths trial=p.depths;
    const auto ground=[&](float x,float z,float* y) {
        const std::int32_t i=static_cast<std::int32_t>(std::lround((x-p.grid.x0)/p.grid.sx));
        const std::int32_t j=static_cast<std::int32_t>(std::lround((z-p.grid.z0)/p.grid.sz));
        if(!terraindig::InGrid(p.grid,i,j) || !Surface(p,x,z,y))return false;
        return std::fabs(*y-SampleHeight(p,i,j))<=kFieldMismatch;
    };
    const auto noDig=[&](float x,float z) {
        const float m[3]={x,0.0f,z};
        float w[3];
        ToWorld(p.m,m,w);
        return terraindig::NoDig(*p.d,w[0],w[2]);
    };
    const terraindig::Changed c=terraindig::Dig(trial,p.grid,b,e.depth,ground,noDig);
    if(!c.points)return false;
    std::size_t drawn=0,rebuilt=0;
    if(!Commit(p,trial,c.i0,c.j0,c.i1,c.j1,&drawn,&rebuilt)){Log("TERRAINDIG event %u of instance %u refused",e.seq,e.instance);return false;}
    if(logs++<kMostLogs || Cfg().debug)
        Log("TERRAINDIG event %u: instance %u at %.1f %.1f %.1f r %.1f dmg %.0f depth %.2f: %d points (deepest %.2f), "
            "%zu/%zu leaves redrawn, state %016llx",e.seq,e.instance,static_cast<double>(e.centre[0]),
            static_cast<double>(e.centre[1]),static_cast<double>(e.centre[2]),static_cast<double>(e.radius),
            static_cast<double>(e.damage),static_cast<double>(e.depth),c.points,static_cast<double>(c.deepest),drawn,
            rebuilt,static_cast<unsigned long long>(terraindig::DepthsHash(p.depths)));
    return true;
}

// The placement's whole grid set to the room's (placeLock held): a snapshot of the host's, or whole again (empty).
void SetDepths(Placed& p,const terraindig::Depths& target,const char* why) noexcept {
    if(!Resolve(p))return;
    std::int32_t i0=INT_MAX,j0=INT_MAX,i1=-1,j1=-1;
    const auto widen=[&](std::uint32_t key) {
        const auto i=static_cast<std::int32_t>(key&0xFFFF),j=static_cast<std::int32_t>(key>>16);
        i0=std::min(i0,i);i1=std::max(i1,i);j0=std::min(j0,j);j1=std::max(j1,j);
    };
    for(const auto& e:p.depths){const auto t=target.find(e.first);if(t==target.end() || t->second!=e.second)widen(e.first);}
    for(const auto& e:target)if(!p.depths.count(e.first))widen(e.first);
    if(i1<0)return;
    terraindig::Depths t=target;
    std::size_t drawn=0,rebuilt=0;
    const bool ok=Commit(p,t,i0,j0,i1,j1,&drawn,&rebuilt);
    Log("TERRAINDIG instance %u set (%s): %zu points, box %d..%d x %d..%d, %zu/%zu leaves redrawn%s, state %016llx",p.instance,
        why,target.size(),i0,i1,j0,j1,drawn,rebuilt,ok ? "" : ", REFUSED",static_cast<unsigned long long>(terraindig::DepthsHash(p.depths)));
}

// ------------------------------------------------------------------------------------------------- the blast hook
// The area damage's GDI (the bullet's at core+0x730, filled by 0x231FA6..0x232117): +0x50 damage (AmmoDamage x the
// star scale), +0x58 radius (AmmoExplosion), +0x60 flags (0x02: AmmoExplosion > 0, else 0x01; 0x20: no team filter).
// Only a blast digs: damage > 0 (a healing / buffing area is <= 0) and a radius (a direct hit with a hit size has none).
extern "C" void OnArea(const unsigned char* gdi) noexcept {
    if(!Cfg().terrainDestruction || !Readable(gdi,0x64))return;
    Heard h{};
    std::memcpy(h.centre,gdi+0x30,12);
    h.damage=Rd<float>(gdi,0x50);h.radius=Rd<float>(gdi,0x58);
    if(!(h.radius>1e-6f) || !(h.damage>0.0f) || !std::isfinite(h.centre[0]+h.centre[1]+h.centre[2]+h.radius+h.damage))return;
    h.gdi=gdi;h.frame=GameFrame();
    terraindig::Seen s{gdi,{h.centre[0],h.centre[1],h.centre[2]},h.frame};
    AcquireSRWLockExclusive(&heardLock);
    bool twice=false;
    for(const auto& o:seen)twice=twice || terraindig::Same(o,s);
    if(!twice && heard.size()<kMostHeard){heard.push_back(h);seen.push_back(s);}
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
        if(ok){a=it->second.applied;hash=terraindig::DepthsHash(it->second.depths);}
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
    const terraindig::net::Stats before=node.Counts();
    node.Receive(peer,bytes,size);
    const terraindig::net::Stats& after=node.Counts();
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
    const terraindig::net::Stats before=node.Counts();
    node.Joined(peer);
    const terraindig::net::Stats& after=node.Counts();
    if(after.joinEvents!=before.joinEvents || after.joinSnapshots!=before.joinSnapshots)
        Log("TERRAINDIG peer %u joined: %u events and %u piece grids sent",peer,after.joinEvents-before.joinEvents,
            after.joinSnapshots-before.joinSnapshots);
}
void NetReset() noexcept { node.RoomReset(); }

// Every placement brought to the room's ledger (placeLock held): a guest's the host's events and grids; anything of
// another map / run put back whole.
void BringAll() noexcept {
    for(auto& entry:placed) {
        Placed& p=entry.second;
        node.Bring(p.instance,p.applied,[&p](const terraindig::Depths& d){ SetDepths(p,d,d.empty() ? "whole again" : "the host's grid"); },
                   [](const terraindig::Event& e){ Apply(e); });
    }
}

// ------------------------------------------------------------------------------------------------- the debug keys
bool InFront() noexcept {
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId();
}
bool Pressed(int vk,bool& wasDown) noexcept {
    // keys typed into another window, or while the map holds the input (map.h), are not ours
    const bool down=vk>0 && vk<255 && InFront() && !MapHoldsKeys() && (edf::AsyncKey(vk)&0x8000)!=0;
    const bool pressed=down && !wasDown;
    wasDown=down;
    return pressed;
}
bool digKeyDown=false,desyncKeyDown=false;
void DebugKey() noexcept {
    if(!Pressed(Cfg().terrainDestructDebugKey,digKeyDown) || !OnlineHostOnly() || !Cfg().terrainDestruction)return;
    float eye[3],dir[3],hit[3];
    if(!CameraRay(eye,dir))return;
    const float reach[3]={eye[0]+dir[0]*500.0f,eye[1]+dir[1]*500.0f,eye[2]+dir[2]*500.0f};
    if(MapRay(eye,reach,hit)<0.0f){Log("TERRAINDIG debug key: no ground under the crosshair within 500 m");return;}
    Heard h{{hit[0],hit[1],hit[2]},8.0f,Cfg().terrainDestructDamageRef,nullptr,GameFrame()};
    AcquireSRWLockExclusive(&heardLock);
    const bool room=heard.size()<kMostHeard;
    if(room)heard.push_back(h);
    ReleaseSRWLockExclusive(&heardLock);
    if(!room)return;
    Log("TERRAINDIG debug key: an 8 m blast at %.1f %.1f %.1f",static_cast<double>(hit[0]),static_cast<double>(hit[1]),
        static_cast<double>(hit[2]));
}
// A guest's: every dug placement put back whole here alone (its ledger untouched), so the next hash round finds it
// differing and the host's grid repairs it.
void DesyncKey() noexcept {
    if(!Pressed(Cfg().terrainDestructDesyncKey,desyncKeyDown) || OnlineHostOnly())return;
    AcquireSRWLockExclusive(&placeLock);
    std::size_t n=0;
    for(auto& entry:placed)if(!entry.second.depths.empty()){SetDepths(entry.second,{},"desync key");++n;}
    ReleaseSRWLockExclusive(&placeLock);
    Log("TERRAINDIG desync key: %zu dug pieces put back whole here (the host's next hash round should repair them)",n);
}

// The host's side: each blast heard becomes one event per placed piece it reaches, numbered, applied, sent.
void HostBlasts(std::vector<Heard>& blasts) noexcept {
    const auto d=CurrentDestruct();
    if(!d)return;
    terraindig::Params params;
    params.scale=Cfg().terrainDestructScale;params.damageRef=Cfg().terrainDestructDamageRef;
    for(const Heard& h:blasts) {
        AcquireSRWLockExclusive(&placeLock);
        for(auto& entry:placed) {
            Placed& p=entry.second;
            if(p.d!=d || p.instance>=d->instances.size())continue;
            const terraindig::Instance& in=d->instances[p.instance];
            bool inside=true;
            for(int k=0;k<3;++k)inside=inside && h.centre[k]>=in.wlo[k]-h.radius && h.centre[k]<=in.whi[k]+h.radius;
            if(!inside || !Resolve(p))continue;
            terraindig::Blast b{};
            ToModel(p.m,h.centre,b.centre);
            b.radius=h.radius;b.damage=h.damage;
            const float depth=terraindig::CentreDepth(b,params,HardnessAt(p,b.centre[0],b.centre[2]));
            if(!(depth>0.0f))continue;
            const terraindig::Event e{node.NextSeq(p.instance),p.instance,{h.centre[0],h.centre[1],h.centre[2]},h.radius,
                                      h.damage,depth};
            if(Apply(e))node.Dug(e,p.applied);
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

// The installed maps' dig data, one number: FNV-1a over every Mods\MAP\*.DESTRUCT's (upper-case name, header hash) in
// name order (the hash covers the whole file but itself: the version, kind, flags, dig rectangle, pieces, footprints,
// hardness and ground gaps, the underlay's too). 0: none installed.
std::uint64_t ComputeFingerprint() noexcept {
    const std::wstring dir=GameDir()+L"\\Mods\\MAP\\";
    std::map<std::wstring,std::uint64_t> files;
    WIN32_FIND_DATAW fd{};
    const HANDLE h=FindFirstFileW((dir+L"*.DESTRUCT").c_str(),&fd);
    if(h==INVALID_HANDLE_VALUE)return 0;
    do {
        if(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)continue;
        std::wstring name=fd.cFileName;
        for(wchar_t& c:name)c=static_cast<wchar_t>(towupper(c));
        std::uint64_t hash=0;
        unsigned char head[0x18]={};
        if(FILE* f=nullptr;!_wfopen_s(&f,(dir+fd.cFileName).c_str(),L"rb") && f) {
            if(fread(head,1,sizeof head,f)==sizeof head)std::memcpy(&hash,head+0x10,8);
            fclose(f);
        }
        files[name]=hash;
    } while(FindNextFileW(h,&fd));
    FindClose(h);
    std::uint64_t v=1469598103934665603ull;
    const auto mix=[&v](const void* p,std::size_t n) {
        for(std::size_t i=0;i<n;++i){v^=static_cast<const unsigned char*>(p)[i];v*=1099511628211ull;}
    };
    for(const auto& e:files) {
        mix(e.first.data(),e.first.size()*sizeof(wchar_t));
        mix(&e.second,8);
    }
    return files.empty() ? 0 : (v ? v : 1);
}
std::atomic<std::uint64_t> fingerprint{0};
}  // namespace

std::uint64_t TerrainDestructFingerprint() noexcept { return fingerprint.load(); }

bool InstallTerrainDestruct() noexcept {
    // Installed whatever the ini says: a guest digs as its host does (Digging), offline the ini decides.
    fingerprint=ComputeFingerprint();
    Log("TERRAINDIG installed map data fingerprint %016llx (ini TerrainDestruction=%d: offline / hosting %s)",
        static_cast<unsigned long long>(fingerprint.load()),Cfg().terrainDestruction ? 1 : 0,
        Cfg().terrainDestruction ? "digs" : "does not dig");
    const bool sigs=Matches(kScriptSigAt,kScriptSig,sizeof kScriptSig) && Matches(kBvmSigAt,kBvmSig,sizeof kBvmSig) &&
                    Matches(kBuild2SigAt,kBuild2Sig,sizeof kBuild2Sig) && Matches(kBuild1SigAt,kBuild1Sig,sizeof kBuild1Sig) &&
                    Matches(kVbBuild,kVbBuildSig,sizeof kVbBuildSig) && Matches(kIbBuild,kIbBuildSig,sizeof kIbBuildSig) &&
                    Matches(kWrapperFree,kWrapperFreeSig,sizeof kWrapperFreeSig) &&
                    Matches(kUpdateRegion,kUpdateRegionSig,sizeof kUpdateRegionSig) &&
                    Matches(kCastRay,kCastRaySig,sizeof kCastRaySig) && Matches(kHitReset,kHitResetSig,sizeof kHitResetSig) &&
                    Matches(kGroundAdd,kGroundAddSig,sizeof kGroundAddSig) && Matches(kArea,kAreaSigBytes,kAreaSig);
    if(!sigs){Log("HOOK terrain destruct NOT installed: unexpected EDF.dll code");return false;}
    void** vt=reinterpret_cast<void**>(image+kFmexVtbl);
    const bool attach=edf::ChainVtableSlot(vt+kAttachSlot,reinterpret_cast<void*>(&AttachHook),&nextAttach);
    const bool dtor=attach && edf::ChainVtableSlot(vt+kDtorSlot,reinterpret_cast<void*>(&DtorHook),&nextDtor);
    bool changed=false;
    const bool build=dtor && edf::RedirectCall(image+kBuild2Site,image+kBuild,reinterpret_cast<void*>(&BuildHook),changed) &&
                     edf::RedirectCall(image+kBuild1Site,image+kBuild,reinterpret_cast<void*>(&BuildHook),changed);
    const bool preload=build &&
                       edf::RedirectCall(image+kScriptSite,image+kPreload,reinterpret_cast<void*>(&PreloadHook),changed) &&
                       edf::RedirectCall(image+kBvmSite,image+kPreload,reinterpret_cast<void*>(&PreloadHook),changed);
    const bool area=preload && InstallArea();   // last: nothing is heard before the rest is in
    installed=area;
    Log("HOOK terrain destruct=%d (attach=%d dtor=%d build=%d preload=%d area=%d)",installed,attach,dtor,build,preload,area);
    return installed;
}

namespace {
// Every placed piece whole again and what leaving ones left put back (the game thread, outside the physics step).
// The retired chunk images wait their frames in the tick (the render thread may still draw one).
std::size_t RestoreAll(const char* why) noexcept {
    AcquireSRWLockExclusive(&placeLock);
    std::size_t dug=0;
    for(auto& e:placed) {
        if(!e.second.depths.empty() || !e.second.undo.Empty())++dug;
        Restore(e.second);
    }
    const std::size_t left=pending.size();
    PutBackPending();
    const std::size_t live=placed.size();
    ReleaseSRWLockExclusive(&placeLock);
    if(installed && (dug || left || Cfg().debug))
        Log("TERRAINDIG %s: %zu of %zu placed pieces put back whole, %zu leaving pieces' ground put back",why,dug,live,left);
    return live;
}
}  // namespace

void TerrainDestructSceneOver() noexcept {
    if(!installed)return;
    RestoreAll("scene over");
    // The scene's pieces leave with group 2's shapes: nothing of theirs is touched again.
    AcquireSRWLockExclusive(&placeLock);
    placed.clear();byFmex.clear();
    ReleaseSRWLockExclusive(&placeLock);
}

void ResetTerrainDestruct() noexcept {
    AcquireSRWLockExclusive(&heardLock);
    heard.clear();seen.clear();
    ReleaseSRWLockExclusive(&heardLock);
    // A retry keeps the map's shapes and pieces: every crater of the last run put back here, host and guest alike.
    if(installed)RestoreAll("mission start");
    // The host's next run: its events numbered from 1 again under it, announced at once (TerrainDestructTick); a guest
    // drops the last run's ledger and asks its host for the run.
    node.Mission(plugin_net::NewOrigin());
    lastHashRound=GetTickCount64();
    logs=0;
    loggedRefusal=nullptr;
}

void TerrainDestructTick() noexcept {
    if(!installed)return;
    // What leaving pieces left in Havok, put back before anything digs again.
    AcquireSRWLockExclusive(&placeLock);
    PutBackPending();
    ReleaseSRWLockExclusive(&placeLock);
    DebugKey();
    DesyncKey();
    std::vector<Heard> blasts;
    AcquireSRWLockExclusive(&heardLock);
    blasts.swap(heard);
    const ULONGLONG now=GameFrame();
    seen.erase(std::remove_if(seen.begin(),seen.end(),[now](const terraindig::Seen& s){ return s.frame+1<now; }),seen.end());
    ReleaseSRWLockExclusive(&heardLock);
    // The host digs what it heard (its ini on); a guest drops its own blasts (the host's events dig them everywhere).
    // Online with the room's dig data check not holding, nothing digs and no round goes out (RoomRefuses).
    const bool refused=RoomRefuses();
    // The room's check holding again mid-mission (the host: a member that held it read right, or left): the guests
    // missed nothing dug (the host dug nothing meanwhile) but hellos it dropped meanwhile; a round now hands every guest
    // the run and the dug pieces, and one that lacks some asks for their grids (terrain_destruct_net.h).
    const bool reopened=wasRefused && !refused;
    wasRefused=refused;
    if(OnlineHostOnly() && Cfg().terrainDestruction && !refused)HostBlasts(blasts);
    AcquireSRWLockExclusive(&placeLock);
    BringAll();
    ReleaseSRWLockExclusive(&placeLock);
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
    retired.erase(std::remove_if(retired.begin(),retired.end(),[now](std::unique_ptr<Published>& p) {
        if(p->retiredAt+kRetireFrames>now)return false;
        FreePublished(*p);
        return true;
    }),retired.end());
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
