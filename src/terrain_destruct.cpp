// Terrain destruction (ini TerrainDestruction; the pure part is terrain_destruct_logic.h, the data Mods\MAP\<NAME>.DESTRUCT
// written by the installer, docs/destruct-format.md). A blast (the area damage 0x542860, its GDI in rcx: +0x30 centre,
// +0x50 damage, +0x58 radius) digs the FMB terrain piece it lands on: the depth at its centre is the host's
// CentreDepth (power x ini scale / hardness of the ground there), spread by Falloff, at most 1 m a point all blasts
// summed, never in a no-dig rectangle or a building's footprint. A crater is f(map, event): the host numbers each piece's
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
//  - collision: the piece's height field underlay (map_underlay.py, hknpDefaultHeightFieldGeometry vtable 0x18BBB00)
//    is lowered by the same depths on the same grid (the dig grid IS the field's sample grid), updateRegion 0xE3C530;
//    the ground mesh instance over a dug point (the stock collision: render = collision) is disabled
//    (hknpShapeInstance flags bit 0x40 at +0x1E), so the field carries what stands there.
// Everything is put back before the piece's destructor (Preload_Fmex vtable 0x176BF88 slot 2) and the map's next
// preload reads the next DESTRUCT. Logs: TERRAINDIG. All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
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
#include <Windows.h>
#include <malloc.h>
#include <algorithm>
#include <climits>
#include <cwctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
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
constexpr std::size_t kCompoundRelSize=0x48,kCompoundRelOff=0x4A,kCompoundCount=0x54,kInstanceSize=0x80,kInstanceFlags=0x1E;
constexpr std::uint16_t kInstanceEnabled=0x40;
constexpr float kFieldMismatch=0.5f;   // m a field sample may sit under its render surface and still be dug with it
constexpr int kMostLogs=64;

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
int logs=0;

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
struct Placed {
    unsigned char* fmex=nullptr;
    std::uint32_t instance=0,piece=0;
    float m[16]={};
    std::shared_ptr<const terraindig::Destruct> d;
    bool resolved=false,usable=false;
    std::vector<unsigned char*> chunks;
    std::vector<std::shared_ptr<const LeafCopy>> leaves;
    Field field;
    terraindig::Grid grid;
    terraindig::Depths depths;
    std::unordered_map<std::uint32_t,std::uint16_t> samples;   // field sample index -> its original
    std::int32_t si0=INT_MAX,sj0=INT_MAX,si1=-1,sj1=-1;         // the samples written
    std::map<unsigned char*,std::uint16_t> instances;          // ground mesh instance -> its original flags
    std::unordered_map<unsigned char*,std::unique_ptr<Published>> published;   // by L
    terraindig::net::Applied applied;   // what of the room's ledger this placement has (terrain_destruct_net.h)
};
SRWLOCK placeLock=SRWLOCK_INIT;   // everything below: attach / destructor (any thread) against the tick's digs
std::map<std::uint32_t,Placed> placed;          // by DESTRUCT instance
std::unordered_map<unsigned char*,std::uint32_t> byFmex;
std::vector<std::unique_ptr<Published>> retired;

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
    if(load==terraindig::Load::ok)
        Log("TERRAINDIG map %ls: %zu pieces (%zu placed once, dug), %zu placements, hash %016llx",name.c_str(),
            d->pieces.size(),once,d->instances.size(),static_cast<unsigned long long>(d->hash));
    else Log("TERRAINDIG map %ls: %ls %s (%s): nothing dug on this map",name.c_str(),file.c_str(),
             bytes.empty() ? "missing or unreadable" : "unusable",terraindig::LoadName(load));
}
void __fastcall PreloadHook(void* mgr,const wchar_t* path,std::int32_t group,std::int32_t arg) {
    MapLoading(path);
    reinterpret_cast<PreloadFn>(image+kPreload)(mgr,path,group,arg);
}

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
    std::shared_ptr<LeafCopy> c=Cfg().terrainDestruction ? CopyLeaf(device,payload) : nullptr;
    AcquireSRWLockExclusive(&dataLock);
    if(c)copies[chunk]=std::move(c);
    else copies.erase(chunk);   // a chunk at an address a dead one had
    ReleaseSRWLockExclusive(&dataLock);
    return r;
}

// ------------------------------------------------------------------------------ placement: attach / the destructor
void __fastcall AttachHook(void* self) {
    reinterpret_cast<AttachFn>(nextAttach)(self);
    if(!Cfg().terrainDestruction)return;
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

// The piece put back as it was (placeLock held): the chunks drawn from themselves, the field's samples and the ground
// mesh instances as they were. What was published retires (freed a few frames on: the render thread may hold it).
void Restore(Placed& p) noexcept {
    for(auto& e:p.published) {
        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(e.first+kChunkSelf),e.first);
        e.second->retiredAt=GameFrame();
        retired.push_back(std::move(e.second));
    }
    p.published.clear();
    if(p.field.storage && p.si1>=0) {
        for(const auto& s:p.samples)p.field.storage[s.first]=s.second;
        reinterpret_cast<UpdateRegionFn>(image+kUpdateRegion)(p.field.shape,p.si0,p.sj0,p.si1,p.sj1);
    }
    for(const auto& s:p.instances)*reinterpret_cast<std::uint16_t*>(s.first+kInstanceFlags)=s.second;
    p.samples.clear();p.instances.clear();p.depths.clear();
}

void* __fastcall DtorHook(unsigned char* self,unsigned flags) {
    AcquireSRWLockExclusive(&placeLock);
    const auto it=byFmex.find(self);
    if(it!=byFmex.end()) {
        const auto pt=placed.find(it->second);
        if(pt!=placed.end() && pt->second.fmex==self) {
            if(pt->second.depths.size())Log("TERRAINDIG instance %u: %zu dug points put back (piece destroyed)",
                                             pt->second.instance,pt->second.depths.size());
            Restore(pt->second);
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
// The piece's height field underlay: a field body in the placement's space, its first sample near the piece's corner.
bool FindField(Placed& p) noexcept {
    const unsigned char* world=HavokWorld();
    if(!world)return false;
    const auto bodies=At<const unsigned char*>(world,kWorldBodies);
    const std::uint32_t count=At<std::uint32_t>(world,kWorldBodyCount);
    const terraindig::Piece& c=p.d->pieces[p.piece];
    float best=1e30f;
    for(std::uint32_t k=0;bodies && k<count && k<0x400000;++k) {
        const unsigned char* b=bodies+static_cast<std::size_t>(k)*kBodySize;
        if(!Readable(b,kBodySize))continue;
        auto* shape=At<unsigned char*>(b,kBodyShape);
        if(!shape || !Readable(shape,0xC0))continue;
        auto* geom=At<unsigned char*>(shape,kShapeGeom);
        if(!geom || !Readable(geom,0x50) || At<const unsigned char*>(geom,0)!=image+kFieldGeomVtbl)continue;
        const float* s=reinterpret_cast<const float*>(shape+kShapeIntToFloat);
        const std::int32_t resX=At<std::int32_t>(geom,kGeomResX),resZ=At<std::int32_t>(geom,kGeomResZ);
        auto* storage=At<std::uint16_t*>(geom,kGeomStorage);
        if(std::fabs(s[1]-1.0f)>1e-4f || !(s[0]>0.0f) || !(s[2]>0.0f) || resX<2 || resZ<2 || resX>0x10000 || resZ>0x10000 ||
           At<std::int32_t>(shape,kShapeIntSizeX)+1!=resX || At<std::int32_t>(geom,kGeomStorageSize)!=resX*resZ ||
           !storage || !Readable(storage,static_cast<std::size_t>(resX)*static_cast<std::size_t>(resZ)*2,true))continue;
        // The body's rotation must be the placement's (the field's axes along the piece's).
        const float* r=reinterpret_cast<const float*>(b);
        bool aligned=true;
        for(int col=0;col<3;++col)for(int e=0;e<3;++e)aligned=aligned && std::fabs(r[col*4+e]-p.m[col*4+e])<1e-3f;
        if(!aligned)continue;
        float local[3];
        ToModel(p.m,reinterpret_cast<const float*>(b+kBodyPos),local);
        if(std::fabs(local[1])>1.0f || local[0]<c.lo[0]-1.0f || local[0]>c.hi[0]+1.0f || local[2]<c.lo[2]-1.0f ||
           local[2]>c.hi[2]+1.0f)continue;
        const float off=std::fabs(local[0]-c.lo[0])+std::fabs(local[2]-c.lo[2]);
        if(off>=best)continue;
        best=off;
        p.field={shape,storage,resX,resZ,At<float>(geom,kGeomScale),At<float>(geom,kGeomOffset),local[1]};
        p.grid={local[0],local[2],s[0],s[2],resX,resZ};
    }
    return p.field.storage!=nullptr;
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
    if(!FindField(p)){Log("TERRAINDIG instance %u: no height field underlay found: not dug",p.instance);return false;}
    Log("TERRAINDIG instance %u: %zu leaves, field %dx%d step %.3f x %.3f at %.2f %.2f %.2f (model)",p.instance,
        p.chunks.size(),p.field.resX,p.field.resZ,static_cast<double>(p.grid.sx),static_cast<double>(p.grid.sz),
        static_cast<double>(p.grid.x0),static_cast<double>(p.field.yBase),static_cast<double>(p.grid.z0));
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
    const std::uint32_t at=static_cast<std::uint32_t>(j)*static_cast<std::uint32_t>(p.field.resX)+static_cast<std::uint32_t>(i);
    const auto it=p.samples.find(at);
    const std::uint16_t s=it!=p.samples.end() ? it->second : p.field.storage[at];
    return static_cast<float>(s)*p.field.hScale+p.field.hOff+p.field.yBase;
}
int HardnessAt(const Placed& p,float x,float z) noexcept {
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

// The ground mesh instance over (x, z) disabled when the map ray still meets it above the dug surface.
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
    const float* t=reinterpret_cast<const float*>(body+kBodyPos);
    if(std::fabs(t[0]-p.m[12])>0.05f || std::fabs(t[1]-p.m[13])>0.05f || std::fabs(t[2]-p.m[14])>0.05f)return;   // not this piece's
    auto* compound=At<unsigned char*>(body,kBodyShape);
    if(!compound || compound==p.field.shape || !Readable(compound,0x58))return;
    const std::uint32_t count=At<std::uint32_t>(compound,kCompoundCount);
    const std::uint16_t relSize=At<std::uint16_t>(compound,kCompoundRelSize),relOff=At<std::uint16_t>(compound,kCompoundRelOff);
    if(!count || count!=relSize || count>0x10000)return;
    int bits=0;
    while((count>>bits)!=0)++bits;
    const std::uint32_t index=key>>(32-bits);
    unsigned char* inst=compound+kCompoundRelSize+relOff+static_cast<std::size_t>(index)*kInstanceSize;
    if(index>=count || !Readable(inst,kInstanceSize,true))return;
    auto& flags=*reinterpret_cast<std::uint16_t*>(inst+kInstanceFlags);
    if(!(flags&kInstanceEnabled) || p.instances.count(inst))return;
    p.instances.emplace(inst,flags);
    flags=static_cast<std::uint16_t>(flags&~kInstanceEnabled);
    if(logs++<kMostLogs)Log("TERRAINDIG instance %u: ground mesh instance %u of %u (key %08x) off over the crater (it stood %.2f m above)",
                            p.instance,index,count,key,static_cast<double>(local[1]-dug));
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
    const std::int32_t resX=p.field.resX;
    bool wrote=false;
    for(std::int32_t j=j0;j<=j1;++j)
        for(std::int32_t i=i0;i<=i1;++i) {
            if(!terraindig::InGrid(p.grid,i,j) || i>=p.field.resX || j>=p.field.resZ)continue;
            const float d=terraindig::DepthOf(p.depths,i,j);
            const std::uint32_t at=static_cast<std::uint32_t>(j)*static_cast<std::uint32_t>(resX)+static_cast<std::uint32_t>(i);
            const auto was=p.samples.find(at);
            if(!(d>0.0f)) {
                if(was!=p.samples.end() && p.field.storage[at]!=was->second){p.field.storage[at]=was->second;wrote=true;}
                continue;
            }
            const std::uint16_t orig=was!=p.samples.end() ? was->second : p.samples.emplace(at,p.field.storage[at]).first->second;
            const float h=static_cast<float>(orig)*p.field.hScale+p.field.hOff-d;
            p.field.storage[at]=std::min(orig,terraindig::Quantize(h,p.field.hScale,p.field.hOff));
            wrote=true;
        }
    if(wrote) {
        const std::int32_t ri0=std::max(0,i0-1),rj0=std::max(0,j0-1);
        const std::int32_t ri1=std::min(p.field.resX-1,i1+1),rj1=std::min(p.field.resZ-1,j1+1);
        reinterpret_cast<UpdateRegionFn>(image+kUpdateRegion)(p.field.shape,ri0,rj0,ri1,rj1);
        p.si0=std::min(p.si0,ri0);p.sj0=std::min(p.sj0,rj0);p.si1=std::max(p.si1,ri1);p.sj1=std::max(p.sj1,rj1);
    }
    // The ground mesh: over every dug point of the box (in (j, i) order) handed to the field; all of it back once whole.
    if(p.depths.empty()) {
        for(const auto& s:p.instances)*reinterpret_cast<std::uint16_t*>(s.first+kInstanceFlags)=s.second;
        p.instances.clear();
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
extern "C" void OnArea(const unsigned char* gdi) noexcept {
    if(!Cfg().terrainDestruction || !Readable(gdi,0x60))return;
    Heard h{};
    std::memcpy(h.centre,gdi+0x30,12);
    h.damage=Rd<float>(gdi,0x50);h.radius=Rd<float>(gdi,0x58);
    if(!(h.radius>1e-6f) || !std::isfinite(h.centre[0]+h.centre[1]+h.centre[2]+h.radius+h.damage))return;
    h.gdi=gdi;h.frame=GameFrame();
    terraindig::Seen s{gdi,{h.centre[0],h.centre[1],h.centre[2]},h.frame};
    AcquireSRWLockExclusive(&heardLock);
    bool twice=false;
    for(const auto& o:seen)twice=twice || terraindig::Same(o,s);
    if(!twice && heard.size()<256){heard.push_back(h);seen.push_back(s);}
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

bool Receive(std::uint32_t peer,const char*,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    const terraindig::net::Stats before=node.Counts();
    node.Receive(peer,bytes,size);
    const terraindig::net::Stats& after=node.Counts();
    if(after.mismatches!=before.mismatches)
        Log("TERRAINDIG hash round: %u placed pieces differ from the host's: their grids asked for",after.mismatches-before.mismatches);
    if(after.snapshots!=before.snapshots)Log("TERRAINDIG snapshot from the host taken (%u so far)",after.snapshots);
    if(after.requests!=before.requests)Log("TERRAINDIG peer %u asked for a piece's grid: sent (%u so far)",peer,after.requests);
    if(after.dropped!=before.dropped && logs++<kMostLogs)Log("TERRAINDIG peer %u: a message dropped (not its role's, or unreadable)",peer);
    return true;
}
void Joined(std::uint32_t peer) noexcept {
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
    const bool down=vk>0 && vk<255 && InFront() && (edf::AsyncKey(vk)&0x8000)!=0;
    const bool pressed=down && !wasDown;
    wasDown=down;
    return pressed;
}
bool digKeyDown=false,desyncKeyDown=false;
void DebugKey() noexcept {
    if(!Pressed(Cfg().terrainDestructDebugKey,digKeyDown) || !OnlineHostOnly())return;
    float eye[3],dir[3],hit[3];
    if(!CameraRay(eye,dir))return;
    const float reach[3]={eye[0]+dir[0]*500.0f,eye[1]+dir[1]*500.0f,eye[2]+dir[2]*500.0f};
    if(MapRay(eye,reach,hit)<0.0f){Log("TERRAINDIG debug key: no ground under the crosshair within 500 m");return;}
    Heard h{{hit[0],hit[1],hit[2]},8.0f,Cfg().terrainDestructDamageRef,nullptr,GameFrame()};
    AcquireSRWLockExclusive(&heardLock);
    heard.push_back(h);
    ReleaseSRWLockExclusive(&heardLock);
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
}  // namespace

bool InstallTerrainDestruct() noexcept {
    if(!Cfg().terrainDestruction){Log("HOOK terrain destruct off (ini TerrainDestruction=0)");return false;}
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

void ResetTerrainDestruct() noexcept {
    AcquireSRWLockExclusive(&heardLock);
    heard.clear();seen.clear();
    ReleaseSRWLockExclusive(&heardLock);
    // The host's next run: its events numbered from 1 again under it; a guest follows the host's run when it hears it.
    node.Mission(plugin_net::NewOrigin());
    lastHashRound=GetTickCount64();
    AcquireSRWLockExclusive(&placeLock);
    for(auto& p:retired)FreePublished(*p);
    retired.clear();
    const std::size_t live=placed.size();
    ReleaseSRWLockExclusive(&placeLock);
    logs=0;
    if(installed && Cfg().debug)Log("TERRAINDIG mission start: %zu placed pieces known",live);
}

void TerrainDestructTick() noexcept {
    if(!installed || !Cfg().terrainDestruction)return;
    DebugKey();
    DesyncKey();
    std::vector<Heard> blasts;
    AcquireSRWLockExclusive(&heardLock);
    blasts.swap(heard);
    const ULONGLONG now=GameFrame();
    seen.erase(std::remove_if(seen.begin(),seen.end(),[now](const terraindig::Seen& s){ return s.frame+1<now; }),seen.end());
    ReleaseSRWLockExclusive(&heardLock);
    // The host digs what it heard; a guest drops its own blasts (the host's events dig them on every machine).
    if(OnlineHostOnly())HostBlasts(blasts);
    AcquireSRWLockExclusive(&placeLock);
    BringAll();
    ReleaseSRWLockExclusive(&placeLock);
    // The host's hash round: each dug piece's (seq, hash) to every guest, which asks for the grid of one that differs.
    const int period=Cfg().terrainDestructHashSeconds;
    const ULONGLONG ms=GetTickCount64();
    if(period>0 && ms-lastHashRound>=static_cast<ULONGLONG>(period)*1000u) {
        lastHashRound=ms;
        const std::size_t rows=node.HashRound();
        if(rows && Cfg().debug)Log("TERRAINDIG hash round: %zu dug pieces sent",rows);
    }
    // What the render thread may still have drawn a few frames ago, freed.
    AcquireSRWLockExclusive(&placeLock);
    retired.erase(std::remove_if(retired.begin(),retired.end(),[now](std::unique_ptr<Published>& p) {
        if(p->retiredAt+3>now)return false;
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
