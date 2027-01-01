// The physics world's size, by map (docs/re/bigworld-re.md, docs/notes/streamworld-data.md §7):
//  - the Havok world's broadphase box, hard coded +-3000 m (0x11AD340 loads it from the constant at 0x17BE0E0 at
//    0x11AD395, for both worlds of every scene reset), is pointed at the plugin's own four floats (the disp32 of that
//    movaps, 0x11AD398: the ctor takes the box from -v to +v an axis, x y z w). They hold the stock 3000, or ini BigWorld's; a
//    streamed map's own (bigworld_logic.h BoxFor, and why its size is free).
//  - the scene's reset 0x1193400 builds both worlds before the mission's script names its map (PreloadMap): when that map
//    wants another half than they were built with, the box is changed for the next ones and the two standing have their own
//    bounds (+0x4F0 / +0x500) written anew (BigWorldForMap): the ctor's copy of the box is the only one, and every reader of
//    it (0xE51FA7 the first of a step) takes it anew each step or query. Until 2026-12-23 both worlds were built again
//    instead, by 0x11AD340 alone: without the group filter, the debris event and the contact modifiers the reset's listener
//    0x704F20 had put into the ones before (world_fit_logic.h; docs/re/bigworld-re.md §5), so that on every streamed map
//    everything met everything. A retry's reset builds them with the box the map left.
//  - at a mission's first frame, on any map, what the game put into the worlds is read back from them (SayFit).
//  - the map's collision pieces (Preload_Fmex, vtable 0x176BF88; slot 0 attaches their havok_Body at +0x1240,
//    0x17DD40) are logged as they attach: where each is and how many bodies it adds.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "bigworld_logic.h"
#include "campaign.h"
#include "unlock_ported.h"
#include "edf41_hitlayer.h"
#include "world_fit_logic.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "scene.h"
#include "world.h"
#include "mapbounds.h"
#include "body506.h"
#include "heli.h"
#include "memory.h"
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <psapi.h>

namespace crew {
namespace {
// The movaps at 0x11AD395 reads its 16 bytes rip-relative (the next instruction 0x11AD39C): the plugin's own
// {bounds x4}, 16-byte aligned in a page within rel32 reach, takes the stock constant's place.
constexpr std::size_t kBoundsAt=0x11AD391,kBoundsDisp=0x11AD398,kBoundsNext=0x11AD39C,kStockBounds=0x17BE0E0;
const unsigned char kBoundsSig[]={0x89,0x5C,0x24,0x68,0x0F,0x28,0x0D,0x44,0x0D,0x61,0x00,0x0F,0x57,0xC0,0x0F,0x5C};
const unsigned char kStockDisp[]={0x44,0x0D,0x61,0x00};   // 0x17BE0E0 - 0x11AD39C
constexpr std::size_t kFmexVtable=0x176BF88,kFmexAttach=0x153EB0,kFmexMatrix=0x1200,kFmexBody=0x1240;
// havok_Body (ctor 0x17C9F0): the list of its body infos (cinfo) at +0xA8 (size +0xB0), the list of the bodies it
// made at +0xB8 (size +0xC0, filled by the attach 0x17DD40).
constexpr std::size_t kBodyInfoCount=0xB0,kBodyCount=0xC0;
const unsigned char kFmexAttachSig[]={0x48,0x81,0xC1,0x40,0x12,0x00,0x00,0xE9,0x84,0x9E,0x02,0x00};
constexpr int kMostLogged=96;            // a mission's pieces logged at most

using AttachFn=void(__fastcall*)(void*);
AttachFn nextAttach=nullptr;
int logged=0;
std::atomic<float> boundsHalf{bigworld::kStockHalf};   // the Havok world's half size as built (HavokHalf)
std::atomic<float> boundsTop{bigworld::kStockHalf};    // ...and its top (HavokTop)
void Built(const bigworld::Box& b) noexcept { boundsHalf=b.half;boundsTop=b.top; }
float* boundsPage=nullptr;      // the four floats 0x11AD395 loads, null: the stock constant's (not patched)
// The two worlds of a scene: System = *(image+0x20B2958), their owners at +0x10 / +0x130, each owner's hknpWorld at +0x58 (its
// bodies +0x38, 0xB0 bytes each, flags +0x54 bits 0..1 a body in use; the count +0x40), made by 0x11AD340(owner, *0x20B30A0).
constexpr std::size_t kSystem=0x20B2958,kOwners[2]={0x10,0x130},kOwnerWorld=0x58;
// An hknpWorld's own bounds, four floats each, written by its ctor from the box (0xDA2A5C) and moved with it by a shift
// (docs/re/streamworld-re.md §3.1); 0xE51FA7 hands them to a step's update of the bodies' boxes.
constexpr std::size_t kWorldLo=0x4F0,kWorldHi=0x500,kWorldBox=0xDA2A5C,kReadBox=0xE51FA7;
const unsigned char kWorldBoxSig[]={0x0F,0x10,0x86,0x90,0x00,0x00,0x00,0x0F,0x11,0x83,0xF0,0x04,0x00,0x00,
                                    0x0F,0x10,0x8E,0xA0,0x00,0x00,0x00,0x0F,0x11,0x8B,0x00,0x05,0x00,0x00};
const unsigned char kReadBoxSig[]={0x4C,0x8D,0x86,0xF0,0x04,0x00,0x00};
constexpr std::size_t kWorldBodies=0x38,kWorldCount=0x40,kWorldBodySize=0xB0,kWorldBodyFlags=0x54;

// The bodies in use in a world (its own body 0 left out), -1: unreadable.
int Bodies(const unsigned char* world) noexcept {
    if(!Readable(world,kWorldCount+4))return -1;
    const auto bodies=At<const unsigned char*>(world,kWorldBodies);
    const std::uint32_t n=At<std::uint32_t>(world,kWorldCount);
    if(n>(1u<<20))return -1;
    int used=0;
    for(std::uint32_t i=1;i<n;++i) {
        const unsigned char* b=bodies+std::size_t{i}*kWorldBodySize;
        if(!Readable(b,kWorldBodySize))return -1;
        used+=(At<std::uint32_t>(b,kWorldBodyFlags)&3u)!=0;
    }
    return used;
}
// The scene's two worlds, null each: none built.
void Worlds(unsigned char* (&worlds)[2]) noexcept {
    const auto system=At<unsigned char*>(image,kSystem);
    worlds[0]=worlds[1]=nullptr;
    if(system && Readable(system,kOwners[1]+kOwnerWorld+8))for(int k=0;k<2;++k)worlds[k]=At<unsigned char*>(system,kOwners[k]+kOwnerWorld);
}
// The size they have themselves. False: none, or unreadable.
bool Standing(unsigned char* const (&worlds)[2],bigworld::Box& out) noexcept {
    float lo[2][3],hi[2][3];
    for(int k=0;k<2;++k) {
        if(!worlds[k] || !Readable(worlds[k],kWorldHi+16))return false;
        std::memcpy(lo[k],worlds[k]+kWorldLo,12);std::memcpy(hi[k],worlds[k]+kWorldHi,12);
    }
    return bigworld::BoxOf(lo,hi,out);
}
void SetBox(const bigworld::Box& b) noexcept { boundsPage[0]=b.half;boundsPage[1]=b.top;boundsPage[2]=b.half;boundsPage[3]=b.half; }

// The two standing worlds' own bounds, as their ctor writes them from the box (0x11AD395: -v to +v, w as x).
bool Resize(unsigned char* const (&worlds)[2],const bigworld::Box& b) noexcept {
    alignas(16) const float hi[4]={b.half,b.top,b.half,b.half},lo[4]={-b.half,-b.top,-b.half,-b.half};
    for(unsigned char* const w:worlds)if(!w || !Readable(w+kWorldLo,32,true))return false;
    for(unsigned char* const w:worlds){std::memcpy(w+kWorldLo,lo,16);std::memcpy(w+kWorldHi,hi,16);}
    return true;
}
// What the map loaded last wants (BigWorldForMap): the two rows below say it with what is there, for the tests to hold it against the
// run's own ini.
const char* mapKind="none";
bigworld::Map terrainKind=bigworld::Map::kStock;
bigworld::Box mapWants{};
const char* KindName(bigworld::Map m) noexcept { return m==bigworld::Map::kPlace ? "place" : m==bigworld::Map::kStream ? "stream" : "stock"; }
// `BIGWORLD standing`: one a map load, whatever became of its size, the bounds read back from the worlds themselves (-1: none, or
// unreadable); `why`: what kept them from the map's own, "none" when nothing did.
void SayStanding(bool resized,const char* why,int bodies) noexcept {
    unsigned char* worlds[2]={};
    bigworld::Box now{-1.0f,-1.0f};
    Worlds(worlds);
    if(!Standing(worlds,now))now={-1.0f,-1.0f};
    Log("BIGWORLD standing half=%.0f top=%.0f kind=%s want=%.0f want_top=%.0f ini=%.0f resized=%d why=%s bodies=%d",now.half,now.top,mapKind,
        mapWants.half,mapWants.top,Cfg().bigWorld,resized ? 1 : 0,why,bodies);
}
// `BIGWORLD world`: what the game put into the two worlds at their reset, as they stand at the mission's first frame.
void SayFit() noexcept {
    __try {
        unsigned char* worlds[2]={};
        Worlds(worlds);
        const std::uintptr_t at[2]={reinterpret_cast<std::uintptr_t>(worlds[0]),reinterpret_cast<std::uintptr_t>(worlds[1])};
        const worldfit::Fit f=worldfit::FitOf(reinterpret_cast<std::uintptr_t>(image),at,edf41layer::kEdf6Table.row,
            [](std::uintptr_t from,void* out,std::size_t n) noexcept {
                const auto p=reinterpret_cast<const unsigned char*>(from);
                if(!Readable(p,n))return false;
                std::memcpy(out,p,n);
                return true;
            });
        bigworld::Box box{-1.0f,-1.0f};
        Standing(worlds,box);
        Log("BIGWORLD world filter=%d events=%d modifiers=%d layers=%d half=%.0f top=%.0f kind=%s want=%.0f want_top=%.0f ini=%.0f whole=%d%s",f.filter,
            f.events,f.modifiers,f.layers,box.half,box.top,mapKind,mapWants.half,mapWants.top,Cfg().bigWorld,f.Whole() ? 1 : 0,f.Whole() ? "" : " NOT as the game leaves it: what meets what is wrong on this map");
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("BIGWORLD world filter=-1 events=-1 modifiers=-1 layers=-1: fault while reading the worlds");}
}

bool BoundsFour(std::size_t rva,float value) noexcept {
    const float* v=reinterpret_cast<const float*>(image+rva);
    for(int i=0;i<4;++i)if(v[i]!=value)return false;
    return true;
}

void __fastcall AttachHook(void* fmex) noexcept {
    nextAttach(fmex);
    __try {
        if(logged>=kMostLogged)return;
        const auto o=static_cast<const unsigned char*>(fmex);
        const float* m=reinterpret_cast<const float*>(o+kFmexMatrix);
        const std::size_t infos=At<std::size_t>(o+kFmexBody,kBodyInfoCount),bodies=At<std::size_t>(o+kFmexBody,kBodyCount);
        ++logged;
        Log("BIGWORLD map piece %p at (%.0f,%.0f,%.0f): %zu body infos, %zu bodies made",fmex,m[12],m[13],m[14],
            infos<100000 ? infos : 0,bodies<100000 ? bodies : 0);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
}  // namespace

bool InstallBigWorld() noexcept {
    __try {
        bool bounds=false;
        const bigworld::Box box=bigworld::BoxFor(bigworld::Map::kStock,Cfg().bigWorld);
        const float want=box.half;
        if(!Matches(kBoundsAt,kBoundsSig,sizeof(kBoundsSig)) || !BoundsFour(kStockBounds,bigworld::kStockHalf) ||
           !Matches(kWorldBox,kWorldBoxSig,sizeof(kWorldBoxSig)) || !Matches(kReadBox,kReadBoxSig,sizeof(kReadBoxSig)))
            Log("BIGWORLD: unexpected EDF.dll code: the physics world stays +-3000 m");
        else {
            alignas(16) const float four[4]={want,want,want,want};
            void* const at=edf::AllocateNearData(image+kBoundsNext,four,sizeof(four));   // written again by BigWorldForMap
            const std::int64_t rel=at ? static_cast<unsigned char*>(at)-(image+kBoundsNext) : 0;
            if(!at || (reinterpret_cast<std::uintptr_t>(at)&15) || rel<INT32_MIN || rel>INT32_MAX)
                Log("BIGWORLD: no aligned page within reach: the physics world stays +-3000 m");
            else {
                const auto disp=static_cast<std::int32_t>(rel);
                unsigned char bytes[4];std::memcpy(bytes,&disp,4);
                bounds=edf::PatchCode(image+kBoundsDisp,kStockDisp,bytes,sizeof(bytes));
            }
            if(!bounds && at)VirtualFree(at,0,MEM_RELEASE);
            if(bounds)boundsPage=static_cast<float*>(at);
        }
        bool pieces=false;
        if(Matches(kFmexAttach,kFmexAttachSig,sizeof(kFmexAttachSig))) {
            const auto slot=reinterpret_cast<void**>(image+kFmexVtable);
            void* const current=*slot;
            nextAttach=reinterpret_cast<AttachFn>(current);
            pieces=PatchVtableSlot(slot,current,reinterpret_cast<void*>(&AttachHook));
        }
        Built(bounds ? box : bigworld::BoxFor(bigworld::Map::kStock,0.0f));
        Log("HOOK bigworld bounds=%d (+-%.0f m from the next mission load, +-%.0f m on a streamed map) pieces=%d",bounds,HavokHalf(),
            bounds ? bigworld::kStreamHalf : HavokHalf(),pieces);
        return bounds;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

float HavokHalf() noexcept { return boundsHalf.load(std::memory_order_relaxed); }
float HavokTop() noexcept { return boundsTop.load(std::memory_order_relaxed); }

namespace {
void SizeForMap(bigworld::Map kind) noexcept {
    const bigworld::Box box=bigworld::BoxFor(kind,Cfg().bigWorld);
    terrainKind=kind;mapKind=KindName(kind);mapWants=box;
    unsigned char* worlds[2]={};
    Worlds(worlds);
    // What the worlds have, not what the plugin last wrote: with none standing, what the next will be built with.
    bigworld::Box was{HavokHalf(),HavokTop()};
    const bool read=Standing(worlds,was);
    const float built=was.half,want=box.half;
    if(!boundsPage) {
        if(!(box==was))Log("BIGWORLD this map's physics world stays +-%.0f m, not +-%.0f: its box was not patched",built,want);
        SayStanding(false,box==was ? "none" : "unpatched",0);
        return;
    }
    int bodies=0;
    if(!(box==was))
        for(const unsigned char* w:worlds) {
            const int n=w ? Bodies(w) : 0;
            if(n)bodies=n<0 || bodies<0 ? -1 : bodies+n;
        }
    switch(bigworld::StepFor(was,box,worlds[0] && worlds[1],bodies)) {
    case bigworld::Step::kNothing:
        Built(box);
        SayStanding(false,read ? "none" : "unread",0);
        return;
    case bigworld::Step::kInUse:
        Built(was);
        Log("BIGWORLD the physics world stays +-%.0f m, not +-%.0f: %d bodies are in it already",built,want,bodies);
        SayStanding(false,"in_use",bodies);
        return;
    case bigworld::Step::kNextWorld:
        SetBox(box);Built(box);
        Log("BIGWORLD the next physics world is +-%.0f m (was +-%.0f)",want,built);
        SayStanding(false,"no_world",0);
        return;
    case bigworld::Step::kResize:
        if(!Resize(worlds,box)) {
            Built(was);
            Log("BIGWORLD the physics world stays +-%.0f m, not +-%.0f: its bounds cannot be written",built,want);
            SayStanding(false,"unwritable",bodies);
            return;
        }
        SetBox(box);Built(box);
        Log("BIGWORLD the physics world's bounds are +-%.0f m, up to %.0f (were +-%.0f): a %s map",want,box.top,built,mapKind);
        SayStanding(true,"none",bodies);
        return;
    }
}
}  // namespace

void BigWorldForMap(bool streamed,bool place) noexcept {
    __try {
        SizeForMap(!streamed ? bigworld::Map::kStock : place ? bigworld::Map::kPlace : bigworld::Map::kStream);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("BIGWORLD fault while changing the physics world's size");
        Log("BIGWORLD standing half=-1 top=-1 kind=%s want=%.0f want_top=%.0f ini=%.0f resized=0 why=fault bodies=0",mapKind,mapWants.half,
            mapWants.top,Cfg().bigWorld);
    }
}

namespace {
// The map's ground as the physics sees it (the user, 2026-10-05: the big map; the far ground pieces reach about
// +-5.6 km in their models, but beyond some distance the map ray finds nothing): once a mission, kProbeAfterMs into
// it, a ray straight down every kProbeStep m over +-kProbeHalf cells: a log row a cell line, '.' no ground, a digit its
// height band (kProbeBand m a step from the lowest seen, '+' above 9 bands). The tiling is laid out from this.
constexpr int kProbeHalf=16;
constexpr float kProbeStep=500.0f,kProbeTop=3000.0f,kProbeBottom=-3000.0f,kProbeBand=25.0f;
constexpr ULONGLONG kProbeAfterMs=5000;
ULONGLONG probeFrom=0;
bool probed=false;
int probeRow=0;   // the grid row the probe casts next
}  // namespace

// The move area (docs/re/map-edge-re.md §1): the map's own move_limit box (the test range +-999 m) clamps players, NPCs
// and vehicles; with the world raised (a streamed map, ini BigWorld) it is widened, once a mission when the probe runs, to the
// world's bounds less kMoveMargin, its centre and height as the map set them (0x5AA5C0(manager, {centre, half})).
constexpr std::size_t kMoveArea=0x20B2998,kMoveMin=0x10,kMoveMax=0x20;
constexpr unsigned kSetMoveBox=0x5AA5C0;
constexpr float kMoveMargin=100.0f;
const unsigned char kSetMoveBoxSig[]={0x48,0x83,0xEC,0x18,0x0F,0x10,0x12,0x0F,0x28,0xDA,0x0F,0xC6,0xD2,0xFF};

bool MoveAreaBox(float* lo,float* hi) noexcept {
    const auto p=At<unsigned char*>(image,kMoveArea);
    unsigned char* const m=p ? p-8 : nullptr;
    if(!m || !Readable(m,kMoveMax+16))return false;
    std::memcpy(lo,m+kMoveMin,12);std::memcpy(hi,m+kMoveMax,12);
    return std::isfinite(lo[0]) && std::isfinite(hi[0]) && std::isfinite(lo[2]) && std::isfinite(hi[2]) && lo[0]<hi[0] && lo[2]<hi[2];
}

// The one way the plugin writes the box. The stock setter 0x5AA5C0 puts the box's bottom at -1000 m whatever it is asked
// (docs/re/map-edge-re.md §1), and 0x5A9E50 throws a body under the bottom up to the box's top: a streamed map's ground lies
// down to -2100 m, so the bottom asked for is written after it. A stock map's box has its -1000 already and keeps it.
void SetMoveBox(unsigned char* m,const float* lo,const float* hi) noexcept {
    const float bottom=lo[1];   // lo may be the manager's own corner, which the setter writes
    alignas(16) const float box[8]={(lo[0]+hi[0])*0.5f,(lo[1]+hi[1])*0.5f,(lo[2]+hi[2])*0.5f,1.0f,
                                    (hi[0]-lo[0])*0.5f,(hi[1]-lo[1])*0.5f,(hi[2]-lo[2])*0.5f,0.0f};
    reinterpret_cast<void(__fastcall*)(void*,const float*)>(image+kSetMoveBox)(m,box);
    Put<float>(m,kMoveMin+4,bottom);
}

bool EnsureMoveArea(float minHalf) noexcept {
    float lo[3],hi[3];
    if(!MoveAreaBox(lo,hi) || !std::isfinite(lo[1]) || !std::isfinite(hi[1]) || lo[1]>=hi[1])return false;
    const float x=(hi[0]-lo[0])*0.5f,z=(hi[2]-lo[2])*0.5f;
    if(x>=minHalf && z>=minHalf)return true;
    if(!Matches(kSetMoveBox,kSetMoveBoxSig,sizeof(kSetMoveBoxSig)))return false;
    // The singleton points at the second vtable, eight bytes into the manager.
    auto* const p=At<unsigned char*>(image,kMoveArea);
    if(!p || !Readable(p-8,kMoveMax+16,true))return false;
    const float cx=(lo[0]+hi[0])*0.5f,cz=(lo[2]+hi[2])*0.5f,hx=x<minHalf ? minHalf : x,hz=z<minHalf ? minHalf : z;
    const float nlo[3]={cx-hx,lo[1],cz-hz},nhi[3]={cx+hx,hi[1],cz+hz};
    SetMoveBox(p-8,nlo,nhi);
    return true;
}

bool CoverMoveArea(const float* wantLo,const float* wantHi) noexcept {
    float lo[3],hi[3];
    if(!MoveAreaBox(lo,hi) || !std::isfinite(lo[1]) || !std::isfinite(hi[1]) || lo[1]>=hi[1])return false;
    float nlo[3],nhi[3];
    bool same=true;
    for(int k=0;k<3;++k) {
        if(!std::isfinite(wantLo[k]) || !std::isfinite(wantHi[k]) || wantLo[k]>=wantHi[k])return false;
        nlo[k]=lo[k]<wantLo[k] ? lo[k] : wantLo[k];
        nhi[k]=hi[k]>wantHi[k] ? hi[k] : wantHi[k];
        same=same && nlo[k]==lo[k] && nhi[k]==hi[k];
    }
    if(same)return true;
    if(!Matches(kSetMoveBox,kSetMoveBoxSig,sizeof(kSetMoveBoxSig)))return false;
    auto* const p=At<unsigned char*>(image,kMoveArea);
    if(!p || !Readable(p-8,kMoveMax+16,true))return false;
    SetMoveBox(p-8,nlo,nhi);
    if(!MoveAreaBox(lo,hi))return false;
    for(int k=0;k<3;++k)if(lo[k]>wantLo[k]+0.5f || hi[k]<wantHi[k]-0.5f) {
        Log("BIGWORLD cover axis %d requested %.2f..%.2f read %.2f..%.2f",k,wantLo[k],wantHi[k],lo[k],hi[k]);
        return false;
    }
    return true;
}

// Grow both worlds in place first, then the movement clamp. Geometry,
// collision filters, subscriptions and native mission handles stay intact.
// On failure restore the old dimensions before allowing any origin change.
// The constructor's boundsPage keeps the original dimensions for a retry.
bool bigworld::GrowBattle(unsigned cells) noexcept {
    if(!boundsPage || !BattleBlocks(cells) || mapWants.top!=kStreamTop ||
       (mapWants.half!=kStreamHalf && mapWants.half!=kPlaceHalf))return false;
    unsigned char* worlds[2]{};
    Worlds(worlds);
    Box was{},actual{};
    if(!Standing(worlds,was) || was.top!=kStreamTop || was.half!=HavokHalf() ||
       was.half<mapWants.half || was.half>BattleHalf(kBattleMax))return false;
    const Box next{BattleHalf(cells),kStreamTop};
    if(was.half>next.half)return false;
    float lo[3],hi[3];
    if(!MoveAreaBox(lo,hi) || !std::isfinite(lo[1]) || !std::isfinite(hi[1]) || lo[1]>=hi[1])return false;
    const auto p=At<unsigned char*>(image,kMoveArea);
    if(!p || !Readable(p-8,kMoveMax+16,true) || !Matches(kSetMoveBox,kSetMoveBoxSig,sizeof(kSetMoveBoxSig)))return false;
    const float edge=next.half-kStreamMargin;
    const float low[3]={-edge,lo[1],-edge},high[3]={edge,hi[1],edge};
    if(!Resize(worlds,next))return false;
    if(!Standing(worlds,actual) || !(actual==next) || !CoverMoveArea(low,high)) {
        SetMoveBox(p-8,lo,hi);
        Resize(worlds,was);
        return false;
    }
    Built(actual);
    Log("BIGWORLD battle grown half=%.0f old=%.0f top=%.0f blocks=%u edge=%.0f worlds=2",
        actual.half,was.half,actual.top,cells,edge);
    return true;
}

void WidenMoveArea() noexcept {
    const float want=HavokHalf()-kMoveMargin;
    if(!(HavokHalf()>bigworld::kStockHalf) || !Matches(kSetMoveBox,kSetMoveBoxSig,sizeof(kSetMoveBoxSig)))return;
    if(bigworld::KeepMissionBounds(terrainKind,ported::Edf41Pack(GameContentId(),Cfg().edf41Content))) {
        Log("BIGWORLD retained EDF4.1 mission move area: no streamed ground");
        return;
    }
    const auto p=At<unsigned char*>(image,kMoveArea);
    unsigned char* const m=p ? p-8 : nullptr;
    if(!m || !Readable(m,kMoveMax+16))return;
    const float* lo=reinterpret_cast<const float*>(m+kMoveMin);
    const float* hi=reinterpret_cast<const float*>(m+kMoveMax);
    const float cx=(lo[0]+hi[0])*0.5f,cz=(lo[2]+hi[2])*0.5f,was[2]={hi[0]-lo[0],hi[2]-lo[2]};
    const float nlo[3]={cx-want,lo[1],cz-want},nhi[3]={cx+want,hi[1],cz+want};
    SetMoveBox(m,nlo,nhi);
    Log("BIGWORLD move area %.0f x %.0f m -> %.0f x %.0f m (centre %.0f,%.0f)",was[0],was[1],2.0f*want,2.0f*want,cx,cz);
}

// The sky four times as high (the user, 2026-10-05: "the sky still has a limit; raise the stock one four times").
// The move area manager m holds two heights: +0x44 the ceiling the heli input clamps to (patched out, body506.cpp)
// and the NPC jets keep under (CeilingY), +0x40 the top the area clamp holds every body under (0x5A9E50 bit 1: the
// lower of it and the box's top). Both kSkyScale times as high once a mission, and the box's top raised to the new
// limit when lower, so nothing still stops a climb at the stock height.
// The top +0x40 is also raised to the Havok world's top at least (2026-12-14, the air by height: how high the player
// climbs is the thin air's, atmosphere.h, under the plugin's own hard top world.h FlyerTop, its physics world less a
// margin). The plugin's aircraft fly with their inset veh+0xE00 at -1e6 (jet.cpp kNoInset), so 0x5A9E50 holds them
// under min(+0x40, box top + 1e6) = +0x40 alone: a map whose +0x40 times four is lower (the 3377 m playarea.h saw)
// pinned a climbing player jet there. Every other body keeps under the box's top (min with it), as before.
constexpr std::size_t kAreaTop=0x40,kAreaCeiling=0x44;
constexpr float kSkyScale=4.0f;
void RaiseSky() noexcept {
    const auto p=At<unsigned char*>(image,kMoveArea);
    unsigned char* const m=p ? p-8 : nullptr;
    if(!m || !Readable(m,kAreaCeiling+4,true))return;
    const float top=At<float>(m,kAreaTop),ceiling=At<float>(m,kAreaCeiling);
    if(!(top>0.0f && top<1.0e5f) || !(ceiling>0.0f && ceiling<1.0e5f))return;
    const float flyers=HavokTop();
    Put<float>(m,kAreaTop,std::fmax(top*kSkyScale,flyers));
    Put<float>(m,kAreaCeiling,ceiling*kSkyScale);
    const float* lo=reinterpret_cast<const float*>(m+kMoveMin);
    const float* hi=reinterpret_cast<const float*>(m+kMoveMax);
    const float wantTop=top*kSkyScale,boxTop=hi[1];
    if(boxTop<wantTop && Matches(kSetMoveBox,kSetMoveBoxSig,sizeof(kSetMoveBoxSig))) {
        const float nhi[3]={hi[0],wantTop,hi[2]};
        SetMoveBox(m,lo,nhi);
    }
    Log("SKY area top %.0f -> %.0f m, ceiling %.0f -> %.0f m, box top %.0f -> %.0f m; the player's aircraft's top %.0f m",top,
        std::fmax(top*kSkyScale,flyers),ceiling,ceiling*kSkyScale,boxTop,std::fmax(boxTop,wantTop),FlyerTop());
}

void BigWorldProbe() noexcept {
    const ULONGLONG ms=GameMs();
    if(probed)return;
    if(!probeFrom){probeFrom=ms;SayFit();return;}
    if(ms-probeFrom<kProbeAfterMs)return;
    constexpr int n=2*kProbeHalf+1;
    static float height[n][n];
    static float low,high;
    static int found;
    if(probeRow==0) {
        LogMemory("the map in");
        WidenMoveArea();
        RaiseSky();   // after the widening: it keeps the box's height as it found it
        low=1e9f;high=-1e9f;found=0;
    }
    // One row of the grid a frame (33 rays), not all 1089 in one frame: the probe only feeds the log.
    const int r=probeRow++;
    for(int c=0;c<n;++c) {
        const float x=static_cast<float>(c-kProbeHalf)*kProbeStep,z=static_cast<float>(kProbeHalf-r)*kProbeStep;
        const float a[3]={x,kProbeTop,z},b[3]={x,kProbeBottom,z};
        float hit[3];
        height[r][c]=MapRay(a,b,hit)>=0.0f ? hit[1] : kNoGround;
        if(height[r][c]!=kNoGround){++found;low=std::fmin(low,hit[1]);high=std::fmax(high,hit[1]);}
    }
    if(probeRow<n)return;
    probed=true;
    Log("BIGWORLD probe: %d of %d cells (%.0f m apart, +-%.0f m) have ground, %.0f to %.0f m; rows from +z down, columns from -x;"
        " digit = %.0f m bands over the lowest",found,n*n,kProbeStep,kProbeStep*kProbeHalf,found ? low : 0.0f,found ? high : 0.0f,kProbeBand);
    for(int row=0;row<n;++row) {
        char line[n+1];
        for(int c=0;c<n;++c) {
            const float h=height[row][c];
            const int band=h==kNoGround ? -1 : static_cast<int>((h-low)/kProbeBand);
            line[c]=band<0 ? '.' : band>9 ? '+' : static_cast<char>('0'+band);
        }
        line[n]=0;
        Log("BIGWORLD probe z=%+6.0f %s",static_cast<float>(kProbeHalf-row)*kProbeStep,line);
    }
}

void LogMemory(const char* when) noexcept {
    PROCESS_MEMORY_COUNTERS_EX process{};
    MEMORYSTATUSEX machine{};
    machine.dwLength=sizeof(machine);
    if(!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process),sizeof(process)) ||
       !GlobalMemoryStatusEx(&machine))return;
    constexpr double kMb=1024.0*1024.0;
    Log("MEMORY %s: the game %.0f MB committed (peak %.0f), %.0f MB in RAM; the machine %.0f of %.0f MB RAM free, "
        "%.0f of %.0f MB commit free",when,process.PrivateUsage/kMb,process.PeakPagefileUsage/kMb,
        process.WorkingSetSize/kMb,machine.ullAvailPhys/kMb,machine.ullTotalPhys/kMb,machine.ullAvailPageFile/kMb,
        machine.ullTotalPageFile/kMb);
}

double CommittedMb() noexcept {
    PROCESS_MEMORY_COUNTERS_EX process{};
    if(!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process),sizeof(process)))return -1.0;
    return static_cast<double>(process.PrivateUsage)/(1024.0*1024.0);
}

void ResetBigWorld() noexcept {
    logged=0;probeFrom=0;probed=false;probeRow=0;
    if(boundsPage && mapWants.top==bigworld::kStreamTop && HavokHalf()>mapWants.half) {
        // Retry can instantiate a fresh pair without another map preload.
        unsigned char* worlds[2]{};
        Worlds(worlds);
        bigworld::Box now{};
        if(Standing(worlds,now))Built(now);
    }
}
}  // namespace crew
