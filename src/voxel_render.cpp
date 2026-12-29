// Voxel buildings: the surface in the game's own passes (voxel_render.h says how and on which threads; the parts that need no
// game are in voxel_render_logic.h). Addresses: EDF.dll TimeDateStamp 0x678CCB46, docs/voxel-render-re.md.
#include "render_transfer11.h"
#include "voxel_render_logic.h"
#include "voxel_stock_look.h"
#include "edf_layout.h"
#include "map_packs.h"
#include "map_spawn.h"
#include "memory.h"
#include "plugin_log.h"
#include "thread_cpu.h"
#include <Windows.h>
#include <d3d11_1.h>
#include <wrl/client.h>
#include <array>
#include <cstdio>
#include <iterator>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace crew::voxel {
namespace {
using namespace render;
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;

// ---- The game ----
constexpr std::size_t kDrawA=0x175039,kDrawB=0x175F44,kMeshCall=0x175E60,kSeamCall=0x11A3066,kUnitSlot=0x176B9F8;
constexpr std::size_t kDraw=0x175BF0,kMesh=0x10FF620,kSeam=0x119FB40,kPose=0x1701D0,kPrepare=0x10FFAC0,kPass=0x1151330,
                      kFlush=0x11597E0,kPlace=0x11B30C0,kServes=0x186FD0;
constexpr Byte kDrawASig[]={0x4D,0x8B,0xCF,0x44,0x8B,0xC5,0x48,0x8B,0xD6,0x48,0x8D,0x4C,0x24,0x30,0xE8,0xB2,0x0B,0x00,0x00};
constexpr Byte kDrawBSig[]={0xE8,0xA7,0xFC,0xFF,0xFF,0x8B,0xD8};
constexpr Byte kMeshCallSig[]={0x44,0x88,0x74,0x24,0x20,0x48,0x8B,0xCB,0xE8,0xBB,0x97,0xF8,0x00};
constexpr Byte kSeamCallSig[]={0x48,0x8B,0x0D,0x02,0xF9,0xF0,0x00,0xE8,0xD5,0xCA,0xFF,0xFF};
constexpr Byte kDrawSig[]={0x4C,0x8B,0xDC,0x56,0x57,0x41,0x55,0x41,0x57,0x48,0x81,0xEC,0xC8,0x00,0x00,0x00};
constexpr Byte kMeshSig[]={0x4C,0x8B,0xDC,0x45,0x89,0x4B,0x20,0x45,0x89,0x43,0x18,0x53,0x41,0x54,0x48,0x83,0xEC,0x68,0x80,0x39,0x01};
constexpr Byte kPrepareSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x56,0x57,0x41,0x57,0x48,0x83,0xEC,0x20,0x45,0x8B,0xF9};
constexpr Byte kPassSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x82,0x10,0x01,0x00,0x00};
constexpr Byte kFlushSig[]={0x48,0x89,0x5C,0x24,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0xAC,0x24,0x40,0xFF,0xFF,0xFF};
constexpr Byte kServesSig[]={0x83,0xFA,0x05,0xB8,0x01,0x00,0x00,0x00,0x0F,0x45,0xC2,0x0F,0xB6,0xD0,0x8B,0x81,0xE0,0x01,0x00,0x00,0x0F,0xA3,0xD0};
constexpr Byte kPoseSig[]={0x4C,0x8B,0x51,0x28,0xB9,0xFF,0xFF,0x00,0x00,0x41,0x0F,0xB7,0x42,0x20,0x66,0x3B,0xC1};
constexpr Byte kPlaceSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x55,0x48,0x8D,0x68,0xA1,0x48,0x81,0xEC,0x90,0x00,0x00,0x00};
struct Site { std::size_t rva;const Byte* bytes;std::size_t size; };
// Read by tests/voxel_render_sites_test.py.
constexpr Site kSites[]={
    {0x17502B,kDrawASig,sizeof(kDrawASig)},{0x175F44,kDrawBSig,sizeof(kDrawBSig)},{0x175E58,kMeshCallSig,sizeof(kMeshCallSig)},
    {0x11A305F,kSeamCallSig,sizeof(kSeamCallSig)},{0x175BF0,kDrawSig,sizeof(kDrawSig)},{0x10FF620,kMeshSig,sizeof(kMeshSig)},
    {0x10FFAC0,kPrepareSig,sizeof(kPrepareSig)},{0x1151330,kPassSig,sizeof(kPassSig)},{0x11597E0,kFlushSig,sizeof(kFlushSig)},
    {0x186FD0,kServesSig,sizeof(kServesSig)},{0x1701D0,kPoseSig,sizeof(kPoseSig)},{0x11B30C0,kPlaceSig,sizeof(kPlaceSig)}};
static_assert(kDrawA==0x17502B+sizeof(kDrawASig)-5 && kMeshCall==0x175E58+sizeof(kMeshCallSig)-5 && kSeamCall==0x11A305F+sizeof(kSeamCallSig)-5);

// The map renderer's set of models: *(*(*(image+kMapMgr) + 0x38) + 0x68).
constexpr std::size_t kMgrRenderer=0x38,kRendererSet=0x68,kSetPalette=0x90,kSetPaletteCount=0xA0,kSetGroups=0xB8,kSetGroupCount=0xC8,kSetLock=0x108;
constexpr std::size_t kGroupSize=0x30,kGroupUnits=0xC,kGroupFirst=0x10,kGroupHolder=0x20;
constexpr std::size_t kUnitSize=0x38,kUnitGroup=0xC,kUnitNext=0x10,kUnitItem=0x28;
constexpr std::size_t kItemSize=0x50,kItemFar=0,kItemPlace=0x10,kItemTurn=0x20,kItemUnits=0x30,kItemUnitCount=0x40;
// A render object; a Preload has three.
constexpr std::size_t kRenderCentre=0x50,kRenderRadius=0x64,kRenderItems=0x78,kRenderItemCount=0x88,kRenderSpan=0xC0;
// +0x98 is never read: a pointer to the 4x4 its maker 0x1169B0 had on its stack ([rsp+0x50] through 0x150AF0 and 0x170A50), of use to
// 0x172630 while the Preload is made and to nobody after.
constexpr float kMostApart=300.0f;                       // m from its building's origin to a part of it: further, and one of the two places is wrong
constexpr std::size_t kRenderHandle=0x10,kPreloadRenders[3]={0xC0,0x180,0x240};
// A model: a Holder_Model, or, one of its meshes skinned (its record's byte 1: 0x187000), a Holder_SkinningModel, the same fields and
// three more behind them. The draws ask neither which it is (docs/voxel-render-re.md).
constexpr std::size_t kHolderTable=0x17903C8,kSkinnedTable=0x1790498,kHolderObjects=0x78,kHolderObjectCount=0x88,kHolderBones=0x130,kHolderBoneCount=0x140,
                      kHolderPasses=0x1E0,kHolderConstants=0x1E4,kHolderSpan=0x1E8,kBoneSize=0x110,kBoneInverse=0x30;
constexpr std::size_t kObjectSize=0x70,kObjectRefs[2]={0x38,0x58},kObjectRefCount=0x10;
constexpr std::size_t kRecordIndices=0x18,kRecordGeometry=0x58,kRecordTopology=0x60,kRecordSpan=0x70;
constexpr std::size_t kGeometryVertices=0x20,kGeometryIndices=0x48,kGeometryLayout=0x128,kGeometryLayoutCount=0x138,kGeometrySpan=0x140;
constexpr std::size_t kWrapCount=0x20,kWrapStride=0x24,kWrapFormat=0x24,kElementSize=0x28;
constexpr std::size_t kContextNative=8,kContextState=0x20,kContextDirty=0x78,
                      kContextTopology=0x1F8,kContextIndices=0x3F0,kContextVertices=0x400;
constexpr std::uint64_t kMostItems=4096,kMostUnits=16,kMostObjects=256,kMostRefs=256;
constexpr std::size_t kMostMeshes=256;                   // ShellPiece::face has a byte for the number

// ---- What a taken-over building's parts are ----
struct Record { const Byte* record=nullptr;std::uint32_t mesh=0; };
struct DrawnPart {
    const Byte* item=nullptr;                            // the draw item (0x50) its units name
    Byte* holder=nullptr;                                // its model, the nearest LOD's
    Place place{};                                       // in the building's frame
    std::vector<Record> records;                         // by address
};
struct Parts {
    std::vector<DrawnPart> all;
    std::size_t lead=0;                                  // the one the inside is drawn with: it is seen from farthest
};
struct FrontPart { const Byte* item=nullptr;const DrawnPart* part=nullptr;const DrawBuilding* building=nullptr;bool lead=false; };
struct Front {
    std::shared_ptr<const DrawTable> table;
    std::vector<std::shared_ptr<const Parts>> held;
    std::vector<FrontPart> parts;                        // by item
    Byte* fracture=nullptr;
    std::uint64_t versions=0;                            // a hash of who is shown with what
    std::uint32_t device=0;                              // whose buffers its draws are (deviceTurn)
    std::uint32_t bodies=0,waiting=0;                    // waiting: asked to be drawn, and could not be yet
    const FrontPart* Find(const Byte* item) const noexcept {
        const auto it=std::lower_bound(parts.begin(),parts.end(),item,[](const FrontPart& a,const Byte* b) { return std::less<const Byte*>()(a.item,b); });
        return it!=parts.end() && it->item==item ? &*it : nullptr;
    }
};

Native game;
InstanceDraw wrapMesh=nullptr;
DrainInstances drainMeshes=nullptr;

Latch<Front> latch;
std::atomic<std::uint32_t> deviceTurn{0};                // one more with every other device: nothing of the one before is drawn or built on
std::atomic<bool> installed{false},off{false};           // off: something of ours faulted; the stock is drawn from then on
std::atomic<std::uint64_t> frameSerial{0};
struct SharedCounts {
    std::atomic<std::uint32_t> hidden{0},redrawn{0},nested{0},ranges{0},faults{0},unserved{0},crowded{0};
    std::atomic<std::uint64_t> ticks{0};
    Counts Take() noexcept {
        Counts c;
        c.hidden=hidden.exchange(0);c.redrawn=redrawn.exchange(0);c.nested=nested.exchange(0);c.ranges=ranges.exchange(0);
        c.faults=faults.exchange(0);c.unserved=unserved.exchange(0);c.crowded=crowded.exchange(0);c.ticks=ticks.exchange(0);
        return c;
    }
} counts;
std::uint64_t Ticks() noexcept { LARGE_INTEGER t;QueryPerformanceCounter(&t);return static_cast<std::uint64_t>(t.QuadPart); }
double TickMs() noexcept { static const double ms=[]{LARGE_INTEGER f;QueryPerformanceFrequency(&f);return 1000.0/static_cast<double>(f.QuadPart);}();return ms; }
double NowMs() noexcept { return static_cast<double>(Ticks())*TickMs(); }

int Fault(const EXCEPTION_POINTERS* e,const char* where) noexcept {
    counts.faults.fetch_add(1);
    if(!off.exchange(true)) {
        const auto at=static_cast<const Byte*>(e->ExceptionRecord->ExceptionAddress);
        Log("VOXEL DRAW fault %#lx at %p (EDF+%#llx) in %s: the stock buildings are drawn from now on",e->ExceptionRecord->ExceptionCode,
            static_cast<const void*>(at),static_cast<unsigned long long>(at-image),where);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// ---- The draws (the render workers) ----
struct Note { Byte* unit;const FrontPart* part;Place stock; };
constexpr int kMostNotes=256;                            // damaged parts among one group's instances
struct Scope {
    int depth=0;                                         // 1: inside a stock group's draw; 2: inside one of ours
    const Front* front=nullptr;
    Note* notes=nullptr;
    int count=0;
    std::uint32_t crowded=0;
    // depth 2
    const DrawnPart* part=nullptr;
    const SurfaceDraws* draws=nullptr;
    bool inside=false;
    Place pose{};
    std::uint32_t ranges=0;
    BoundInput bound;
};
thread_local Scope scope;

void __fastcall OwnPose(Byte*,Byte*,int bones,float* out) { WritePose(scope.pose,out,bones); }

void __fastcall PoseHook(Byte* unit,Byte* resource,int bones,float* out) {
    game.pose(unit,resource,bones,out);
    Scope& s=scope;
    if(s.depth!=1 || bones<=0)return;
    const FrontPart* const p=s.front->Find(At<const Byte*>(unit,kUnitItem));
    if(!p)return;
    if(s.count==kMostNotes){++s.crowded;return;}         // it stays the stock's in this pass; the frame's line says so
    // The pending stock prefix must have retired before our first
    // hidden pose can lead to interleaved fracture draws. This also
    // covers an item that changed between preflight and the real writer.
    if(!s.count && drainMeshes)drainMeshes();
    s.notes[s.count++]=Note{unit,p,ReadPose(out)};
    Hide(out,bones);
}

// One mesh reference as 0x10FF620 draws it, with ranges of ours for its buffers.
void DrawRef(Byte* ref,const DrawRange* first,const DrawRange* last,Byte* context,std::uint32_t flags,std::uint32_t instances,std::uint8_t shadow) {
    const std::int64_t technique=game.prepare(ref,context,flags,instances,shadow);
    if(technique==-1)return;
    Byte* const effect=At<Byte*>(At<Byte*>(ref,8),0);
    const Byte* const techniques=At<const Byte*>(At<const Byte*>(effect,0),0x58);
    const auto passes=At<std::uint64_t>(techniques,static_cast<std::size_t>(technique)*0x20+0x18);
    auto* const native=At<ID3D11DeviceContext*>(context,kContextNative);
    for(std::uint64_t i=0;i<passes;++i) {
        game.pass(context,effect,technique,i);
        if(At<std::int32_t>(context,kContextDirty))game.flush(context+kContextState,native);
        InputSwap swap(native,scope.bound);
        for(const DrawRange* r=first;r!=last;++r){swap.Draw(*r,instances);++scope.ranges;}
    }
}
void DrawObject(Byte* object,Byte* context,std::uint32_t flags,std::uint32_t instances,std::uint8_t shadow) {
    if(*object==1)return;
    const std::size_t list=kObjectRefs[flags==2 ? 1 : 0];
    Byte** const refs=At<Byte**>(object,list);
    for(std::uint64_t i=0,n=At<std::uint64_t>(object,list+kObjectRefCount);i<n;++i) {
        std::uint32_t mesh=kInsideMesh;
        if(!scope.inside) {
            const Byte* const record=At<const Byte*>(refs[i],0);
            const auto& all=scope.part->records;
            const auto it=std::lower_bound(all.begin(),all.end(),record,[](const Record& a,const Byte* b) { return std::less<const Byte*>()(a.record,b); });
            if(it==all.end() || it->record!=record)continue;
            mesh=it->mesh;
        }
        const auto range=RangesOf(*scope.draws,mesh);
        if(range.first!=range.second)DrawRef(refs[i],range.first,range.second,context,flags,instances,shadow);
    }
}
void __fastcall MeshHook(Byte* object,Byte* context,std::uint32_t flags,std::uint32_t instances,std::uint8_t shadow,void* last) {
    if(scope.depth!=2) {
        const auto run=wrapMesh && (!scope.depth || !scope.count) ? wrapMesh : game.mesh;
        run(object,context,flags,instances,shadow,last);
        return;
    }
    DrawObject(object,context,flags,instances,shadow);
    if(last){Put<void*>(last,0,nullptr);Put<std::int64_t>(last,8,-1);}   // nothing of ours is taken for bound by the next
}

bool Serves(const Byte* holder,int pass) noexcept {      // 0x174F90's two questions
    return (At<std::uint32_t>(holder,kHolderPasses)>>(pass==5 ? 1 : pass)&1) && At<std::int32_t>(holder,kHolderConstants)>=0;
}
struct Call { void* scratch;Byte* group;int pass;Byte* context;Byte* resource;std::uint32_t flags; };
// One instance of ours through the stock's group draw: its constants, targets and states are the stock's.
std::uint32_t Nested(const Call& c,const Note& note,Byte* holder,const Place& pose) {
    alignas(16) Byte group[kGroupSize],unit[kUnitSize];
    std::memcpy(group,c.group,sizeof(group));std::memcpy(unit,note.unit,sizeof(unit));
    void* const table[2]={At<void**>(note.unit,0)[0],reinterpret_cast<void*>(&OwnPose)};
    Put<const void*>(unit,0,static_cast<const void*>(table));Put<void*>(unit,kUnitNext,nullptr);
    Put<std::int32_t>(group,kGroupUnits,1);Put<Byte*>(group,kGroupFirst,unit);Put<Byte*>(group,kGroupHolder,holder);
    scope.pose=pose;
    counts.nested.fetch_add(1,std::memory_order_relaxed);
    return game.draw(c.scratch,group,c.pass,c.context,c.resource,c.flags);
}
bool Any(const SurfaceDraws& d,const DrawnPart& part) noexcept {
    for(const DrawRange& r:d.Ranges())
        for(const Record& k:part.records)if(k.mesh==r.mesh)return true;
    return false;
}
std::uint32_t DrawNote(const Call& c,const Front& front,const Note& note) {
    const FrontPart& p=*note.part;
    std::uint32_t drawn=0;
    for(const DrawBody& b:p.building->bodies) {
        if(!b.draws)continue;
        scope.part=p.part;scope.draws=b.draws.get();
        scope.inside=false;
        if(Any(*b.draws,*p.part))drawn+=Nested(c,note,p.part->holder,ShellAt(note.stock,p.part->place,b));
        if(!p.lead)continue;
        const auto inside=RangesOf(*b.draws,kInsideMesh);
        if(inside.first==inside.second)continue;
        if(!Serves(front.fracture,c.pass)){counts.unserved.fetch_or(1u<<(c.pass&31));continue;}
        scope.inside=true;
        drawn+=Nested(c,note,front.fracture,InsideAt(note.stock,p.part->place,b));
    }
    return drawn;
}
// A fault left buffers of ours bound (nothing is unwound): the context's cache of what is bound says none of it is, and the
// next draw binds its own.
// What of a stretch this thread had a processor in, added up over all threads till somebody asks (DrawCpuMs), in Ticks.
std::atomic<std::uint64_t> worked{0},stood{0};        // stood: by the clock, with what it waited for
struct Working {
    std::uint64_t from=Ticks();threadcpu::Stretch on;
    ~Working() { const double share=on.Share();const std::uint64_t all=Ticks()-from;worked.fetch_add(static_cast<std::uint64_t>(static_cast<double>(all)*share),std::memory_order_relaxed);stood.fetch_add(all,std::memory_order_relaxed); }
};
void Forget(Byte* context) noexcept {
    Put<std::uint64_t>(context,kContextIndices,~0ull);Put<std::uint64_t>(context,kContextVertices,~0ull);Put<std::int32_t>(context,kContextTopology,-1);
}
std::uint32_t DrawNotes(const Call& c,const Front& front,const Note* notes,int count) noexcept {
    std::uint32_t drawn=0;
    __try {
        for(int i=0;i<count;++i){drawn+=DrawNote(c,front,notes[i]);counts.redrawn.fetch_add(1,std::memory_order_relaxed);}
    } __except(Fault(GetExceptionInformation(),"a building's draw")) { scope.bound.Drop();Forget(c.context); }
    return drawn;
}
std::uint32_t DrawDamaged(const Call& c,const Front& front) {
    Note notes[kMostNotes];
    scope=Scope{};
    scope.depth=1;scope.front=&front;scope.notes=notes;
    std::uint32_t drawn=game.draw(c.scratch,c.group,c.pass,c.context,c.resource,c.flags);
    const int count=scope.count;
    if(scope.crowded)counts.crowded.fetch_add(scope.crowded);
    if(count) {
        const Working ours;
        const std::uint64_t from=Ticks();
        counts.hidden.fetch_add(static_cast<std::uint32_t>(count));
        scope.depth=2;
        drawn+=DrawNotes(c,front,notes,count);
        counts.ranges.fetch_add(scope.ranges);
        counts.ticks.fetch_add(Ticks()-from);
    }
    scope=Scope{};
    return drawn;
}
std::uint32_t __fastcall DrawHook(void* scratch,Byte* group,int pass,Byte* context,Byte* resource,std::uint32_t flags) {
    const Front* const front=latch.Front();
    if(!front || front->parts.empty() || scope.depth || off.load(std::memory_order_relaxed) || front->device!=deviceTurn.load(std::memory_order_acquire))return game.draw(scratch,group,pass,context,resource,flags);
    return DrawDamaged(Call{scratch,group,pass,context,resource,flags},*front);
}

// ---- The frame's seam (the game's main thread; the render thread has done all it was given) ----
std::uint64_t flipFrame=0,frontVersions=0;
unsigned badLines=0;
DrawSum drawnSince;
#ifdef EDF6_VOXEL_RENDER_TEST
Counts lastFrame;
#endif
void Line(std::uint64_t frame,const Front& f,const Counts& c) noexcept {
    const bool flipped=flipFrame==frame;
    if(c.Good()) { if(!flipped && frame%60)return; }
    else if(badLines>=40 && !flipped && frame%60)return;
    else ++badLines;
    Log("VOXEL DRAW frame=%llu flip=%llu buildings=%zu bodies=%u waiting=%u hidden=%u redrawn=%u nested=%u ranges=%u unserved=%#x crowded=%u ms=%.3f faults=%u ok=%d",
        static_cast<unsigned long long>(frame),static_cast<unsigned long long>(flipFrame),f.held.size(),f.bodies,f.waiting,c.hidden,c.redrawn,
        c.nested,c.ranges,c.unserved,c.crowded,static_cast<double>(c.ticks)*TickMs(),c.faults,c.Good());
}
void EndFrame() noexcept {
    const Working ours;
    const std::uint64_t frame=frameSerial.load(std::memory_order_relaxed);
    const Counts c=counts.Take();
#ifdef EDF6_VOXEL_RENDER_TEST
    lastFrame=c;
#endif
    if(const Front* const f=latch.Front();f && (!f->parts.empty() || f->waiting || c.faults)) {
        Line(frame,*f,c);
        DrawSum& d=drawnSince;
        ++d.frames;d.hidden+=c.hidden;d.redrawn+=c.redrawn;d.ranges+=c.ranges;d.unserved|=c.unserved;d.crowded+=c.crowded;d.faults+=c.faults;d.waiting=f->waiting;
    }
    latch.Seam();
    frameSerial.store(frame+1,std::memory_order_release);
    const Front* const now=latch.Front();
    const std::uint64_t versions=now ? now->versions : 0;
    if(versions!=frontVersions){frontVersions=versions;flipFrame=frame+1;}   // the first frame drawn with them
}
void __fastcall SeamHook(void* world) {
    EndFrame();
    game.seam(world);
}

// ---- The stock models read back ----
struct MeshCopy {
    ComPtr<ID3D11Buffer> source[2],staging[2];           // vertices, indices
    std::uint32_t vertices=0,indices=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    bool strip=false;
    Read read{};
    std::size_t part=0;
};
struct PartShape { Place place{};std::vector<float> bones; };
struct Model {
    std::vector<PartShape> parts;
    std::vector<MeshCopy> meshes;                        // by number
    std::size_t lead=0;
    // The render thread's until `state` is not waiting any more; then nobody writes.
    std::shared_ptr<std::vector<StockMesh>> made;
    bool asked=false;
    std::atomic<Readback> state{Readback::waiting};
    void Refuse(const char* why) noexcept {
        Log("VOXEL MODEL refused: %s (parts=%zu meshes=%zu): its buildings stay the stock's",why,parts.size(),meshes.size());
        state.store(Readback::refused,std::memory_order_release);
    }
};
struct Looked {                                          // one placement as it stands now
    Model model;
    Parts parts;
};
struct Mark {
    const void* items[3]{};std::uint64_t count[3]{};
    bool operator==(const Mark& b) const noexcept { return std::equal(items,items+3,b.items) && std::equal(count,count+3,b.count); }
};
struct Taken { std::shared_ptr<Model> model;std::shared_ptr<const Parts> parts;Mark mark;bool drawn=false;unsigned late=0; };   // late: tables in a row it was drawn by what it was
// The game thread's.
std::vector<std::shared_ptr<Model>> models;
std::unordered_map<const void*,Taken> taken;
std::unordered_set<const void*> told;                    // placements whose refusal is logged
std::unordered_map<const void*,CullBox> boxes;
mappacks::Ref fractureRef{};
VertexLayout fractureLayout{};
bool fractureTold=false;

template<class T> const T* Array(const Byte* base,std::size_t at,std::uint64_t count,std::uint64_t most) noexcept {
    const T* const p=At<const T*>(base,at);
    return p && count && count<=most && Readable(p,static_cast<std::size_t>(count)*sizeof(T)) ? p : nullptr;
}
const char* LookMesh(const Byte* record,std::size_t part,Looked* out) {
    if(!Readable(record,kRecordSpan))return "a mesh record cannot be read";
    MeshCopy m;
    m.part=part;
    m.indices=At<std::uint32_t>(record,kRecordIndices);
    if(!m.indices)return nullptr;
    const int topology=At<std::int32_t>(record,kRecordTopology);
    if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST && topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)return "a mesh that is not of triangles";
    m.strip=topology==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    const Byte* const g=At<const Byte*>(record,kRecordGeometry);
    if(!g || !Readable(g,kGeometrySpan))return "a mesh without geometry";
    const Byte* const vb=At<const Byte*>(g,kGeometryVertices);
    const Byte* const ib=At<const Byte*>(g,kGeometryIndices);
    if(!vb || !ib || !Readable(vb,0x28) || !Readable(ib,0x28))return "a mesh without buffers";
    m.source[0]=At<ID3D11Buffer*>(vb,0);m.source[1]=At<ID3D11Buffer*>(ib,0);
    m.vertices=At<std::uint32_t>(vb,kWrapCount);
    m.format=static_cast<DXGI_FORMAT>(At<std::int32_t>(ib,kWrapFormat));
    const auto n=At<std::uint64_t>(g,kGeometryLayoutCount);
    const auto* const elements=Array<std::array<Byte,kElementSize>>(g,kGeometryLayout,n,32);
    if(!m.source[0] || !m.source[1] || !m.vertices || !elements)return "a mesh without vertices or a layout";
    std::vector<Element> list;
    for(std::uint64_t i=0;i<n;++i) {
        const Byte* const e=elements[i].data();
        const char* const name=At<const char*>(e,8);
        if(!name || !Readable(name,16))return "a layout element without a name";
        list.push_back({name,At<std::int32_t>(e,0x10),At<std::int32_t>(e,0x14),At<std::int32_t>(e,0x18)});
    }
    m.read=ReadLayout(list.data(),list.size(),At<std::int32_t>(vb,kWrapStride));
    if(!Writable(m.read.layout))return "a vertex layout that cannot be written";
    if(m.read.bone>=0 && m.read.bone+4>m.read.layout.stride)return "a bone index outside its vertex";
    if(out->model.meshes.size()>=kMostMeshes)return "too many meshes";
    out->parts.all[part].records.push_back({record,static_cast<std::uint32_t>(out->model.meshes.size())});
    out->model.meshes.push_back(std::move(m));
    return nullptr;
}
bool IsModel(const Byte* holder) noexcept {
    const Byte* const table=At<const Byte*>(holder,0);
    return table==image+kHolderTable || table==image+kSkinnedTable;
}
const char* LookHolder(const Byte* holder,std::size_t part,Looked* out) {
    PartShape& shape=out->model.parts[part];
    const auto bones=At<std::uint64_t>(holder,kHolderBoneCount);
    const auto* const bone=Array<std::array<Byte,kBoneSize>>(holder,kHolderBones,bones,256);
    if(!bone)return "a model without bones";
    for(std::uint64_t i=0;i<bones;++i) {
        float m[16];
        std::memcpy(m,bone[i].data()+kBoneInverse,sizeof(m));
        shape.bones.insert(shape.bones.end(),m,m+16);
    }
    const auto objects=At<std::uint64_t>(holder,kHolderObjectCount);
    const auto* const object=Array<std::array<Byte,kObjectSize>>(holder,kHolderObjects,objects,kMostObjects);
    if(!object)return "a model without objects";
    std::vector<const Byte*> records;
    for(std::uint64_t i=0;i<objects;++i) {
        const Byte* const o=object[i].data();
        if(*o==1)continue;                               // 0x10FF620 draws nothing of such a one
        for(const std::size_t list:kObjectRefs) {
            const auto n=At<std::uint64_t>(o,list+kObjectRefCount);
            if(!n)continue;
            const auto* const refs=Array<const Byte*>(o,list,n,kMostRefs);
            if(!refs)return "a model's mesh list cannot be read";
            for(std::uint64_t r=0;r<n;++r) {
                if(!refs[r] || !Readable(refs[r],16))return "a model's mesh cannot be read";
                records.push_back(At<const Byte*>(refs[r],0));
            }
        }
    }
    // In the model's own order, so that its meshes have the same numbers in every building of it.
    std::unordered_set<const Byte*> seen;
    for(const Byte* const r:records)if(seen.insert(r).second)if(const char* const why=LookMesh(r,part,out))return why;
    auto& all=out->parts.all[part].records;
    std::sort(all.begin(),all.end(),[](const Record& a,const Record& b) { return std::less<const Byte*>()(a.record,b.record); });
    return nullptr;
}
// The fracture material's model: one mesh, at rest, drawn in the colour pass.
const char* LookFracture(const Byte* holder,Looked* out) {
    if(!holder)return "it is not in the map's models";
    if(!Readable(holder,kHolderSpan))return "its model cannot be read";
    if(!IsModel(holder))return "it is no model";
    out->parts.all.resize(1);out->model.parts.resize(1);
    if(const char* const why=LookHolder(holder,0,out))return why;
    const auto& bones=out->model.parts[0].bones;
    for(std::size_t b=0;b<bones.size();b+=16)if(!Identity(&bones[b]))return "its bones are not at rest";
    if(out->model.meshes.size()!=1)return "it is not one mesh";
    return Serves(holder,1) ? nullptr : "it is not drawn in the colour pass";
}
// What a refused one is, as far as it can be read: a word that is one of the game's own addresses as EDF+rva.
std::string Evidence(const mappacks::Ref& ref) {
    char line[512];
    const auto* const p=static_cast<const Byte*>(ref.ptr);
    const auto* const ctrl=static_cast<const Byte*>(ref.ctrl);
    const auto rva=[](const Byte* at) { return static_cast<long long>(at-image); };
    const bool head=p && Readable(p,8),counted=ctrl && Readable(ctrl,0x10),all=head && Readable(p,kHolderSpan);
    const Byte* const first=head ? At<const Byte*>(p,0) : nullptr;
    const bool below=first && Readable(first,8);
    std::snprintf(line,sizeof line,"ptr=%p ctrl=%p uses=%d readable=%d whole=%d first=%p first_rva=%#llx next_readable=%d next=%p next_rva=%#llx",
        static_cast<const void*>(p),static_cast<const void*>(ctrl),counted ? At<std::int32_t>(ctrl,8) : -1,head,all,static_cast<const void*>(first),
        first ? rva(first) : 0,below,below ? static_cast<const void*>(At<const Byte*>(first,0)) : nullptr,below ? rva(At<const Byte*>(first,0)) : 0);
    std::string s=line;
    if(all) {
        std::snprintf(line,sizeof line," objects=%llu bones=%llu passes=%#x constants=%d",static_cast<unsigned long long>(At<std::uint64_t>(p,kHolderObjectCount)),
            static_cast<unsigned long long>(At<std::uint64_t>(p,kHolderBoneCount)),At<std::uint32_t>(p,kHolderPasses),At<std::int32_t>(p,kHolderConstants));
        s+=line;
    }
    return s;
}
bool MarkOf(const void* renderObject,Mark* out) noexcept {
    const Byte* const preload=static_cast<const Byte*>(renderObject)-kPreloadRenders[0];
    for(int k=0;k<3;++k) {
        const Byte* const r=preload+kPreloadRenders[k];
        if(!Readable(r,kRenderSpan))return false;
        out->items[k]=At<const void*>(r,kRenderItems);out->count[k]=At<std::uint64_t>(r,kRenderItemCount);
    }
    return true;
}
// `others`: the items that stay the stock's (voxel_stock_look.h).
const char* LookAt(const Place& building,const Byte* set,const Mark& mark,const std::vector<stock::Item>& others,Looked* out) {
    const Place back=Inverse(building);
    const auto groups=At<std::uint64_t>(set,kSetGroupCount),turns=At<std::uint64_t>(set,kSetPaletteCount);
    const auto* const group=Array<std::array<Byte,kGroupSize>>(set,kSetGroups,groups,1u<<20);
    const auto* const turn=Array<std::array<float,4>>(set,kSetPalette,turns,1u<<16);
    float farthest=-1;
    for(int k=0;k<3;++k) {
        if(!mark.count[k])continue;
        const auto* const items=static_cast<const Byte*>(mark.items[k]);
        if(!items || mark.count[k]>kMostItems || !Readable(items,static_cast<std::size_t>(mark.count[k])*kItemSize))return "its draw items cannot be read";
        for(std::uint64_t i=0;i<mark.count[k];++i) {
            if(std::binary_search(others.begin(),others.end(),stock::Item{k,static_cast<std::uint32_t>(i)}))continue;
            const Byte* const item=items+i*kItemSize;
            const auto units=At<std::uint64_t>(item,kItemUnitCount);
            if(!units)continue;
            const auto* const unit=Array<std::array<Byte,kUnitSize>>(item,kItemUnits,units,kMostUnits);
            if(!unit || !group)return "its draw units cannot be read";
            Byte* holder=nullptr;
            for(std::uint64_t u=0;u<units;++u) {
                const auto at=At<std::uint32_t>(unit[u].data(),kUnitGroup);
                if(at>=groups)return "a draw unit in no group";
                Byte* const h=At<Byte*>(group[at].data(),kGroupHolder);
                if(!h || !Readable(h,kHolderSpan))return "a draw group without a model";
                if(!u)holder=h;                          // the nearest: what is drawn of a damaged one from every distance
                else for(int pass=0;pass<8;++pass)if(Serves(h,pass) && !Serves(holder,pass))return "a far model drawn in a pass the near one is not";
            }
            Place at;
            const auto which=At<std::uint16_t>(item,kItemTurn);
            if(which!=0xFFFF) {
                if(!turn || which>=turns)return "a draw item without its turn";
                std::memcpy(at.q,turn[which].data(),16);
            }
            std::memcpy(at.t,item+kItemPlace,12);
            DrawnPart p;
            p.item=item;p.holder=holder;p.place=Compose(back,at);
            const float apart=std::hypot(p.place.t[0],p.place.t[1],p.place.t[2]);
            if(!(apart<kMostApart))return "a part of it is drawn nowhere near where it stands";
            PartShape shape;
            shape.place=p.place;
            out->parts.all.push_back(std::move(p));out->model.parts.push_back(std::move(shape));
            const std::size_t number=out->parts.all.size()-1;
            if(const char* const why=LookHolder(holder,number,out))return why;
            const float limit=At<float>(item,kItemFar),reach=limit<=0 ? 3e38f : limit;     // none: from any distance
            if(reach>farthest){farthest=reach;out->parts.lead=number;}
        }
    }
    return out->model.meshes.empty() ? "nothing is drawn of it" : nullptr;
}
const char* LookGuarded(const Place& building,const Byte* set,const Mark& mark,const std::vector<stock::Item>& others,Looked* out) noexcept {
    __try { return LookAt(building,set,mark,others,out); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return "a fault while it was read"; }
}
// Whoever makes a placement has the lists for all of it (0x1729D0), the map's streaming on threads of its own: the game's thread does not
// stand for that, it asks again.
constexpr char kHeld[]="the lists are being added to";
constexpr unsigned kLateTables=60;                       // a second of them
unsigned heldTimes=0;
const char* Look(const Place& building,const Mark& mark,const std::vector<stock::Item>& others,Looked* out) noexcept {
    const Byte* const mgr=At<const Byte*>(image,mapspawn::kMapMgr);
    const Byte* const renderer=mgr && Readable(mgr,kMgrRenderer+8) ? At<const Byte*>(mgr,kMgrRenderer) : nullptr;
    Byte* const set=renderer && Readable(renderer,kRendererSet+8) ? At<Byte*>(renderer,kRendererSet) : nullptr;
    if(!set || !Readable(set,kSetLock+sizeof(CRITICAL_SECTION)))return "the map has no renderer";
    // The game's own lock on the lists: a placement streamed in is added to them on another thread (0x1729D0).
    auto* const lock=reinterpret_cast<CRITICAL_SECTION*>(set+kSetLock);
    if(!TryEnterCriticalSection(lock)) {
        if(++heldTimes<=8 || heldTimes%256==0)Log("VOXEL MODEL put off: %s by another thread (%u times so far)",kHeld,heldTimes);
        return kHeld;
    }
    const char* const why=LookGuarded(building,set,mark,others,out);
    LeaveCriticalSection(lock);
    return why;
}
bool SameModel(const Model& a,const Model& b) noexcept {
    if(a.parts.size()!=b.parts.size() || a.meshes.size()!=b.meshes.size())return false;
    for(std::size_t i=0;i<a.parts.size();++i)if(!Near(a.parts[i].place,b.parts[i].place))return false;
    for(std::size_t i=0;i<a.meshes.size();++i) {
        const MeshCopy &x=a.meshes[i],&y=b.meshes[i];
        if(x.source[0]!=y.source[0] || x.source[1]!=y.source[1] || x.indices!=y.indices || x.part!=y.part)return false;
    }
    return true;
}

// ---- The render thread's ----
std::mutex inboxLock;                                    // the two lists others leave work in
std::vector<BuildJob> jobInbox;
std::vector<std::shared_ptr<Model>> modelInbox;
std::mutex buildLock;                                    // what is below, against ResetRender
BuildLine<BuildJob> line;
std::vector<std::shared_ptr<Model>> reading;
ComPtr<ID3D11Device> device;
ComPtr<ID3DDeviceContextState> isolated;
std::uint64_t builtFrame=~std::uint64_t{0};
std::atomic<bool> noDevice{false};

bool Ask(ID3D11DeviceContext* context,Model& m) noexcept {
    for(MeshCopy& c:m.meshes)for(int k=0;k<2;++k) {
        D3D11_BUFFER_DESC d{};
        c.source[k]->GetDesc(&d);
        d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.MiscFlags=0;d.StructureByteStride=0;
        if(FAILED(device->CreateBuffer(&d,nullptr,&c.staging[k])))return false;
        crew::coverage::Host11(crew::coverage::HostStage::voxel,context).CopyResource(c.staging[k].Get(),c.source[k].Get());
    }
    return true;
}
// 1: made; 0: not here yet; -1: `why`.
int ReadMesh(ID3D11DeviceContext* context,Model& m,const char** why) {
    MeshCopy& c=m.meshes[m.made->size()];
    D3D11_MAPPED_SUBRESOURCE got[2]{};
    for(int k=0;k<2;++k) {
        const HRESULT r=context->Map(c.staging[k].Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&got[k]);
        if(SUCCEEDED(r))continue;
        if(k)context->Unmap(c.staging[0].Get(),0);
        if(r==DXGI_ERROR_WAS_STILL_DRAWING)return 0;
        *why="its buffers cannot be mapped";
        return -1;
    }
    D3D11_BUFFER_DESC size[2];
    for(int k=0;k<2;++k)c.staging[k]->GetDesc(&size[k]);
    StockMesh mesh;
    mesh.mesh=static_cast<std::uint32_t>(m.made->size());
    mesh.layout=c.read.layout;
    const std::size_t bytes=std::size_t{c.vertices}*static_cast<std::size_t>(c.read.layout.stride);
    bool whole=bytes<=size[0].ByteWidth;
    if(whole) {
        const auto* const v=static_cast<const Byte*>(got[0].pData);
        mesh.vertices.assign(v,v+bytes);
        whole=Triangles(static_cast<const Byte*>(got[1].pData),size[1].ByteWidth,c.indices,c.format,c.strip,c.vertices,&mesh.indices);
    }
    for(int k=0;k<2;++k){context->Unmap(c.staging[k].Get(),0);c.staging[k].Reset();}
    if(!whole){*why="its buffers are not what its records say";return -1;}
    const PartShape& part=m.parts[c.part];
    const float* const bone=BoneOf(c.read,mesh.vertices,part.bones);
    if(!bone){*why="a mesh that hangs on bones of its own";return -1;}
    ToBuilding(bone,part.place,mesh.toBuilding);
    m.made->push_back(std::move(mesh));
    return 1;
}
void ReadModels(ID3D11DeviceContext* context,float budgetMs) {
    const double from=NowMs();
    for(std::size_t i=0;i<reading.size();) {
        Model& m=*reading[i];
        const char* why=nullptr;
        int r=1;
        if(!m.asked) {
            m.asked=true;m.made=std::make_shared<std::vector<StockMesh>>();
            if(Ask(context,m)){++i;continue;}
            why="its buffers cannot be copied";r=-1;
        }
        while(r==1 && m.made->size()<m.meshes.size() && NowMs()-from<budgetMs)r=ReadMesh(context,m,&why);
        if(r<0)m.Refuse(why);
        else if(m.made->size()==m.meshes.size()) {
            Log("VOXEL MODEL read: parts=%zu meshes=%zu",m.parts.size(),m.meshes.size());
            m.state.store(Readback::ready,std::memory_order_release);
        } else { ++i;continue; }
        reading.erase(reading.begin()+static_cast<std::ptrdiff_t>(i));
    }
}
bool TakeDevice(ID3D11DeviceContext* context) noexcept {
    ComPtr<ID3D11Device> now;
    context->GetDevice(&now);
    if(device && now==device)return true;
    ComPtr<ID3D11Device1> now1;
    const D3D_FEATURE_LEVEL level=now->GetFeatureLevel();
    const UINT flags=now->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    isolated.Reset();
    const char* why=nullptr;
    if(context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)why="not the immediate context";
    else if(FAILED(now.As(&now1)) || FAILED(now1->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),nullptr,&isolated)))
        why="no context state of our own";
    else if(!Surface::InitDevice(now.Get()))why=Surface::Failure();
    if(why) {
        if(!noDevice.exchange(true))Log("VOXEL DRAW off: %s",why);
        return false;
    }
    if(device) {
        deviceTurn.fetch_add(1,std::memory_order_acq_rel);
        line.Clear();reading.clear();
        Log("VOXEL DRAW another device: every surface and every model is made anew");
    }
    device=now;
    return true;
}
struct Isolated {
    ComPtr<ID3D11DeviceContext1> context;
    ComPtr<ID3DDeviceContextState> previous;
    explicit Isolated(ID3D11DeviceContext* c) noexcept {
        if(SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&context)))){context->SwapDeviceContextState(isolated.Get(),&previous);context->ClearState();}
    }
    ~Isolated() { if(context)context->SwapDeviceContextState(previous.Get(),nullptr); }
    Isolated(const Isolated&)=delete;
    Isolated& operator=(const Isolated&)=delete;
};

bool Live() noexcept { return installed.load(std::memory_order_acquire) && !off.load() && !noDevice.load(); }

// What a refused building's render objects say, as far as they can be read.
std::string Seen(const void* renderObject,const Place& building) {
    char text[320];
    const Byte* const preload=static_cast<const Byte*>(renderObject)-kPreloadRenders[0];
    const bool head=Readable(preload,8);
    std::snprintf(text,sizeof text,"stands=%.3f,%.3f,%.3f turn=%.4f,%.4f,%.4f,%.4f preload_table=%#llx",static_cast<double>(building.t[0]),static_cast<double>(building.t[1]),
        static_cast<double>(building.t[2]),static_cast<double>(building.q[0]),static_cast<double>(building.q[1]),static_cast<double>(building.q[2]),
        static_cast<double>(building.q[3]),head ? static_cast<long long>(At<const Byte*>(preload,0)-image) : 0ll);
    std::string s=text;
    for(const std::size_t at:kPreloadRenders) {
        const Byte* const r=preload+at;
        if(!Readable(r,kRenderSpan)){s+=" render=unreadable";continue;}
        const Byte* const items=At<const Byte*>(r,kRenderItems);
        const auto n=At<std::uint64_t>(r,kRenderItemCount);
        std::snprintf(text,sizeof text," render+%zx: table=%#llx umbra=%p items=%p count=%llu",at,static_cast<long long>(At<const Byte*>(r,0)-image),At<const void*>(r,kRenderHandle),
            static_cast<const void*>(items),static_cast<unsigned long long>(n));
        s+=text;
        if(!items || !n || !Readable(items,kItemSize))continue;
        float p[3];
        std::memcpy(p,items+kItemPlace,sizeof p);
        std::snprintf(text,sizeof text," first=%.3f,%.3f,%.3f turn=%u units=%llu",static_cast<double>(p[0]),static_cast<double>(p[1]),static_cast<double>(p[2]),
            static_cast<unsigned>(At<std::uint16_t>(items,kItemTurn)),static_cast<unsigned long long>(At<std::uint64_t>(items,kItemUnitCount)));
        s+=text;
    }
    return s;
}

// The placement looked at now; its model found among those kept, or asked for.
Readback TakeOver(const void* renderObject,const Pose& stands,const std::shared_ptr<const StockParts>& parts) {
    Place building;
    std::memcpy(building.q,stands.rotation,sizeof building.q);
    for(int k=0;k<3;++k)building.t[k]=static_cast<float>(stands.position[k]);
    Mark mark;
    Looked now;
    std::vector<stock::Item> others;
    const char* why=!MarkOf(renderObject,&mark) ? "its render objects cannot be read" :
        !stock::OthersItems(static_cast<const Byte*>(renderObject)-kPreloadRenders[0],parts.get(),&others) ? "which of its parts are the grid's cannot be told" :
        Look(building,mark,others,&now);
    if(why==kHeld)return Readback::waiting;
    if(why) {
        if(told.insert(renderObject).second) {
            Log("VOXEL BUILDING refused at %p: %s: it stays the stock's",renderObject,why);
            Log("VOXEL BUILDING met: %s",Seen(renderObject,building).c_str());
        }
        taken.erase(renderObject);
        return Readback::refused;
    }
    std::shared_ptr<Model> model;
    for(const auto& m:models)if(SameModel(*m,now.model)){model=m;break;}
    if(!model) {
        model=std::make_shared<Model>();
        model->parts=std::move(now.model.parts);model->meshes=std::move(now.model.meshes);
        models.push_back(model);
        const std::lock_guard<std::mutex> lock(inboxLock);
        modelInbox.push_back(model);
    }
    // The model's places, not this placement's: its meshes' toBuilding was made with them.
    for(std::size_t i=0;i<now.parts.all.size();++i)now.parts.all[i].place=model->parts[i].place;
    Taken& t=taken[renderObject];
    t.model=model;t.mark=mark;t.parts=std::make_shared<const Parts>(std::move(now.parts));
    return model->state.load(std::memory_order_acquire);
}
// Where the placement's items are now but for `others` (LookAt), `most` at the most: its own memory, not the lists'.
std::size_t ItemsNow(const Mark& mark,const std::vector<stock::Item>& others,const Byte** out,std::size_t most) noexcept {
    std::size_t n=0;
    __try {
        for(int k=0;k<3;++k) {
            const auto* const items=static_cast<const Byte*>(mark.items[k]);
            if(!mark.count[k])continue;
            if(!items || mark.count[k]>kMostItems || !Readable(items,static_cast<std::size_t>(mark.count[k])*kItemSize))return 0;
            for(std::uint64_t i=0;i<mark.count[k];++i)if(At<std::uint64_t>(items+i*kItemSize,kItemUnitCount)) {
                if(std::binary_search(others.begin(),others.end(),stock::Item{k,static_cast<std::uint32_t>(i)}))continue;
                if(n==most)return 0;
                out[n++]=items+i*kItemSize;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return n;
}
// Its model as it was, for a tick in which it cannot be looked at: the same parts at the items there are now, when they stand where those
// did; else as they were. The stock's whole again over what is met of ours would be worse than either.
std::shared_ptr<const Parts> StillParts(const Taken& was,const Pose& stands,const Mark& mark,const std::vector<stock::Item>& others) {
    std::vector<const Byte*> items(was.parts->all.size());
    if(ItemsNow(mark,others,items.data(),items.size())!=items.size())return was.parts;
    Place building;
    std::memcpy(building.q,stands.rotation,sizeof building.q);
    for(int k=0;k<3;++k)building.t[k]=static_cast<float>(stands.position[k]);
    auto now=std::make_shared<Parts>(*was.parts);
    for(std::size_t i=0;i<items.size();++i) {
        float at[3];
        std::memcpy(at,items[i]+kItemPlace,12);
        const Place p=Compose(building,now->all[i].place);
        if(!(std::hypot(at[0]-p.t[0],at[1]-p.t[1],at[2]-p.t[2])<0.1f))return was.parts;
        now->all[i].item=items[i];
    }
    return now;
}
// The main thread's: what was read off buffers of another device is looked at anew.
std::uint32_t lookedOn=0;
void SameDevice() {
    const std::uint32_t now=deviceTurn.load(std::memory_order_acquire);
    if(now==lookedOn)return;
    lookedOn=now;
    taken.clear();models.clear();told.clear();
}
// Null: the stock's stands there, whole. `own`: the parts of it that are ours, null: all. `held`: to be asked again in the next tick. `parts`: what it is drawn by.
Taken* TakenNow(const void* renderObject,const Pose& stands,const std::shared_ptr<const StockParts>& own,bool* held,std::shared_ptr<const Parts>* parts) {
    const auto it=taken.find(renderObject);
    Mark mark;
    const bool seen=MarkOf(renderObject,&mark);
    if(it==taken.end() || !seen || !(mark==it->second.mark)) {
        const bool had=it!=taken.end() && it->second.drawn && it->second.model->state.load(std::memory_order_acquire)==Readback::ready;
        const Taken was=had ? it->second : Taken{};
        const Readback r=TakeOver(renderObject,stands,own);
        *held=*held || r==Readback::waiting;
        if(r==Readback::waiting && had && seen) {        // ours is what is met: it stays what is drawn
            Taken& t=taken[renderObject]=was;
            if(++t.late%kLateTables==0)Log("VOXEL MODEL held: the building at %p is drawn by what it was for %u tables: its lists cannot be had",renderObject,t.late);
            std::vector<stock::Item> others;
            *parts=stock::OthersItems(static_cast<const Byte*>(renderObject)-kPreloadRenders[0],own.get(),&others) ? StillParts(t,stands,mark,others) : t.parts;
            return &t;
        }
        if(r!=Readback::ready)return nullptr;
    }
    Taken& t=taken[renderObject];
    if(t.model->state.load(std::memory_order_acquire)!=Readback::ready)return nullptr;
    t.late=0;*parts=t.parts;
    return &t;
}
}  // namespace

bool RenderReady() noexcept { return Live(); }
bool RegisterInstanceDraw(InstanceDraw draw,DrainInstances drain) noexcept {
    if(!draw || !drain || installed.load(std::memory_order_acquire) || wrapMesh || drainMeshes)return false;
    wrapMesh=draw;drainMeshes=drain;
    return true;
}
bool InstanceDrawReady() noexcept {
    return installed.load(std::memory_order_acquire) && wrapMesh && drainMeshes &&
        game.mesh==reinterpret_cast<MeshFn>(image+kMesh) &&
        game.draw==reinterpret_cast<DrawFn>(image+kDraw);
}
UnitWriter InspectUnitWriter(const void* table,const void* writer,const Byte* unit) noexcept {
    // A registered chain still has to call the known pose generator.
    // A foreign predecessor, substituted slot or custom draw cannot be
    // interpreted as the original instance stream.
    if(!unit || !InstanceDrawReady() || table!=image+kUnitSlot-sizeof(void*) ||
       writer!=reinterpret_cast<const void*>(&PoseHook) || At<const void*>(image,kUnitSlot)!=writer ||
       game.pose!=reinterpret_cast<PoseFn>(image+kPose))return UnitWriter::foreign;
    const auto* front=latch.Front();
    if(front && !front->parts.empty() && !off.load(std::memory_order_relaxed) &&
       front->device==deviceTurn.load(std::memory_order_acquire) &&
       front->Find(At<const Byte*>(unit,kUnitItem)))return UnitWriter::fractured;
    return UnitWriter::original;
}
std::uint32_t RenderDevice() noexcept { return deviceTurn.load(std::memory_order_acquire); }

Readback StockModelOf(const void* renderObject,const Pose& stands,const std::shared_ptr<const StockParts>& parts,std::shared_ptr<const std::vector<StockMesh>>* out) noexcept {
    if(!renderObject || !Live())return Readback::refused;
    SameDevice();
    const Readback r=TakeOver(renderObject,stands,parts);
    if(r==Readback::ready && out)*out=taken[renderObject].model->made;
    return r;
}

bool FractureLayout(VertexLayout* out) noexcept {
    if(!installed.load(std::memory_order_acquire))return false;
    if(!fractureRef.ptr) {
        const mapspawn::Map map=mapspawn::MapNow();
        if(!map.resource)return false;                   // no map yet: nothing to say
        mappacks::Ref ref{};
        mappacks::Find(map.resource+mapspawn::kResourceCache,&ref,kFractureModel,reinterpret_cast<const wchar_t*>(image+mapspawn::kModelType),false);
        Looked look;
        const char* const why=LookFracture(static_cast<const Byte*>(ref.ptr),&look);
        if(why) {
            if(!fractureTold) {
                Log("VOXEL FRACTURE %ls: %s: no building breaks into cells",kFractureModel,why);
                Log("VOXEL FRACTURE met: %s",Evidence(ref).c_str());
            }
            fractureTold=true;
            mapspawn::DropStrong(ref.ctrl);
            return false;
        }
        fractureRef=ref;fractureLayout=look.model.meshes[0].read.layout;
    }
    if(out)*out=fractureLayout;
    return true;
}

bool PublishDraws(std::shared_ptr<const DrawTable> table) noexcept {
    if(!installed.load(std::memory_order_acquire))return true;
    bool held=false;
    SameDevice();
    auto front=std::make_shared<Front>();
    front->device=lookedOn;
    front->fracture=static_cast<Byte*>(fractureRef.ptr);
    std::uint64_t hash=14695981039346656037ull;
    const auto mix=[&](std::uint64_t v) { for(int i=0;i<8;++i){hash^=v>>(i*8)&255;hash*=1099511628211ull;} };
    std::unordered_set<const void*> drawn;
    if(table)for(const DrawBuilding& b:*table) {
        drawn.insert(b.renderObject);
        // Whole and the stock's until everything of it is here: never an empty one, never half of one.
        bool standing=true;
        for(const DrawBody& body:b.bodies)if(body.body==kStanding && !body.draws)standing=false;
        std::shared_ptr<const Parts> parts;
        Taken* const t=standing && front->fracture && b.renderObject ? TakenNow(b.renderObject,b.at,b.parts,&held,&parts) : nullptr;
        if(!t){++front->waiting;continue;}
        t->drawn=true;
        front->held.push_back(parts);
        for(std::size_t i=0;i<parts->all.size();++i)
            front->parts.push_back({parts->all[i].item,&parts->all[i],&b,i==parts->lead});
        for(const DrawBody& body:b.bodies) {
            if(!body.draws){++front->waiting;continue;}
            ++front->bodies;
            mix(b.building);mix(body.body);mix(body.draws->Version());
        }
    }
    std::sort(front->parts.begin(),front->parts.end(),[](const FrontPart& a,const FrontPart& b) { return std::less<const Byte*>()(a.item,b.item); });
    front->versions=front->bodies ? hash : 0;
    // One that was drawn and is not any more: its placement may be gone, and its address another's.
    for(auto it=taken.begin();it!=taken.end();)it=it->second.drawn && !drawn.count(it->first) ? taken.erase(it) : std::next(it);
    front->table=std::move(table);
    latch.Publish(std::move(front));
    return !held;
}

double DrawCpuMs() noexcept { return static_cast<double>(worked.exchange(0,std::memory_order_relaxed))*TickMs(); }
double DrawWallMs() noexcept { return static_cast<double>(stood.exchange(0,std::memory_order_relaxed))*TickMs(); }
DrawSum DrawnSince() noexcept { const DrawSum d=drawnSince;drawnSince={};return d; }

std::uint64_t RenderFrame() noexcept { return frameSerial.load(std::memory_order_acquire); }

void QueueBuild(BuildJob&& job) noexcept {
    const std::lock_guard<std::mutex> lock(inboxLock);
    jobInbox.push_back(std::move(job));
}

void RunBuilds(ID3D11DeviceContext* immediate,float budgetMs) noexcept {
    if(!immediate || !Live())return;
    const std::lock_guard<std::mutex> own(buildLock);
    const std::uint64_t frame=frameSerial.load(std::memory_order_acquire);
    if(frame==builtFrame)return;                         // the frame's second view
    builtFrame=frame;
    const Working ours;
    if(!TakeDevice(immediate))return;
    Surface::Retire(frame);
    {
        const std::lock_guard<std::mutex> lock(inboxLock);
        for(BuildJob& j:jobInbox)line.Add(std::move(j));
        jobInbox.clear();
        reading.insert(reading.end(),modelInbox.begin(),modelInbox.end());
        modelInbox.clear();
    }
    if(!reading.empty())ReadModels(immediate,budgetMs);
    if(line.Empty() && !line.Timing())return;
    Built b;
    {
        const Isolated state(immediate);
        if(!state.context)return;
        b=line.Run(immediate,budgetMs,NowMs);
    }
    if(b.done || b.failed || b.refused)
        Log("VOXEL BUILD frame=%llu done=%u failed=%u refused=%u left=%zu ms=%.2f",static_cast<unsigned long long>(frame),b.done,b.failed,b.refused,
            line.Size(),static_cast<double>(b.ms));
    if(const float stray=Surface::TakeStray();stray>0)Log("VOXEL stray off=%.2f m: something is drawn that far from the cells it is of",static_cast<double>(stray));
}

void GrowCull(const void* renderObject,const float low[3],const float high[3]) noexcept {
    if(!renderObject || !installed.load(std::memory_order_acquire))return;
    Byte* const preload=static_cast<Byte*>(const_cast<void*>(renderObject))-kPreloadRenders[0];
    for(const std::size_t at:kPreloadRenders) {
        Byte* const r=preload+at;
        if(!Readable(r,kRenderSpan,true) || !At<const void*>(r,kRenderHandle))continue;   // umbra does not have it
        float centre[3];
        std::memcpy(centre,r+kRenderCentre,sizeof(centre));
        alignas(16) float rows[16];
        if(boxes[r].Hold(centre,At<float>(r,kRenderRadius),low,high,rows))game.place(r,rows);
    }
}

void ResetRender() noexcept {
    latch.Clear();
    const std::lock_guard<std::mutex> own(buildLock);
    {
        const std::lock_guard<std::mutex> lock(inboxLock);
        jobInbox.clear();modelInbox.clear();
    }
    line.Clear();reading.clear();
    taken.clear();models.clear();told.clear();boxes.clear();
    mapspawn::DropStrong(fractureRef.ctrl);
    fractureRef={};fractureTold=false;
    frontVersions=0;badLines=0;drawnSince={};
    counts.Take();
    off.store(false);
}

bool InstallRender() noexcept {
    if(installed.load())return true;
    for(const Site& s:kSites)if(!edf::Matches(image,s.rva,s.bytes,s.size)) {
        Log("HOOK voxel render NOT installed: EDF.dll at %#zx is not what this was written for",s.rva);
        return false;
    }
    const auto at=[](std::size_t rva,auto& f) { f=reinterpret_cast<std::remove_reference_t<decltype(f)>>(image+rva); };
    at(kDraw,game.draw);at(kMesh,game.mesh);at(kPrepare,game.prepare);at(kPass,game.pass);at(kFlush,game.flush);at(kPlace,game.place);at(kSeam,game.seam);
    struct Redirect { std::size_t site,stock;void* hook; };
    const Redirect all[]={{kDrawA,kDraw,reinterpret_cast<void*>(&DrawHook)},{kDrawB,kDraw,reinterpret_cast<void*>(&DrawHook)},
                          {kMeshCall,kMesh,reinterpret_cast<void*>(&MeshHook)},{kSeamCall,kSeam,reinterpret_cast<void*>(&SeamHook)}};
    Byte before[std::size(all)][5];
    std::size_t done=0;
    bool ok=true;
    for(;ok && done<std::size(all);) {
        const Redirect& r=all[done];
        std::memcpy(before[done],image+r.site,5);
        bool changed=false;
        ok=edf::RedirectCall(image+r.site,image+r.stock,r.hook,changed);
        if(changed)++done;
    }
    ok=ok && edf::ChainVtableSlot(reinterpret_cast<void**>(image+kUnitSlot),reinterpret_cast<void*>(&PoseHook),reinterpret_cast<void**>(&game.pose));
    if(!ok) {                                            // all or none
        while(done) {
            --done;
            Byte now[5];
            std::memcpy(now,image+all[done].site,5);
            edf::PatchCode(image+all[done].site,now,before[done],5);
        }
        Log("HOOK voxel render NOT installed: a site could not be redirected; the others are as they were");
        return false;
    }
    installed.store(true,std::memory_order_release);
    Log("HOOK voxel render installed: %zu calls and the unit's pose",std::size(all));
    return true;
}

#ifdef EDF6_VOXEL_RENDER_TEST
namespace render {
Hooks InstallForTest(const Native& native) noexcept {
    game=native;
    installed.store(true,std::memory_order_release);
    return {&DrawHook,&MeshHook,&PoseHook,&SeamHook};
}
Counts LastFrame() noexcept { return lastFrame; }
void FillForTest(unsigned char* to) noexcept { for(const Site& s:kSites)std::memcpy(to+s.rva,s.bytes,s.size); }
}  // namespace render
#endif

}  // namespace crew::voxel
