// The props a crater takes (terrain_props.h), removed through the game's own destruction. Reverse engineering:
// docs/re/terrain-props-re.md. All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
//
// Rocks (a mapb record of a .mdx model): the mission's Map() (script binding 0x1B62A0 -> 0x118A10 -> 0x121470 ->
// 0x11A3F0) makes one MapObject_Model (vtable 0x176B6A8) per record, its MapObject_Base +0x1A8 the record (0x125E26),
// and files a weak SceneObject per record at MapMgr (*(0x20B2990)) +0x140, indexed by the record (0x119750; 0x11E880
// takes them by record). They go as the linked destruction 0x11E880 sends them: slot 15 (0x125A30: once, +0x188; slot
// 14 0x1409F0 hands the model to its CrashModel debris and frees its bodies) with GDI flags | 4, then 0xEC160(record).
//
// Grown models: GrowObjects (MapObject_Fmex_GrowObjects slot 4, 0x140230) makes a MapObject_Tree (.trb) or
// MapObject_AnyObject (.mlb), shared, and adds it (0x1481F0, record -1) to the map's one MapObject_Trees (vtable
// 0x176BB40): one with a body by its body ID in the hash map +0x1E0 (list +0x1E8: node +0x10 ID, +0x18 object, +0x20
// control block), one without in the vector +0x228 (16 bytes each, size +0x238). A hit on one is the Trees' damage
// slot 13 (0x149840 -> slot 14 0x14AB20): each GDI contact (+0x78, stride 0x30, count +0x88) whose ID (+0x20) is a
// node's takes it out of the map into the hit list +0x270 when its slot 4 says it breaks (a tree: always; an
// AnyObject: its +0x51); the Trees' update (slot 3 0x14B000) lays a tree down (0x148F70, the stock fall and sound) and
// frees its body. No record names a grown model: it is found by its root (object matrix +0x10, translation +0x40),
// which GrowObjects puts at the FMB cell's jittered position on the placement's matrix, as the installer computed
// the anchor (pylib/dig_cover.py, supports.roots). The Trees is held weakly from the GrowObjects hook.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "terrain_props.h"
#include "heli.h"
#include "ai_obstacle.h"
#include "terrain_destruct_logic.h"
#include "terrain_grass.h"
#include "edf_layout.h"
#include "memory.h"
#include "edf/patch.h"
#include "plugin_log.h"
#include <Windows.h>
#include <cmath>
#include <cstring>
#include <limits>

namespace crew {
namespace {
using Byte=unsigned char;
using terrainprops::Request; using terrainprops::Result; using terrainprops::Outcome;
// MapMgr and its per-record weak SceneObjects; the lock that turns one into a MapObject (building_structure_runtime.cpp
// LockBuilding uses the same).
constexpr std::size_t kMapMgr=0x20B2990,kMapObjects=0x140,kMapObjectCount=0x150,kLockWeak=0x113A70;
const unsigned char kLockWeakHead[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x30};
// MapObject_Base: weak self +0x28 / +0x30, destroyed +0x188, durability +0x19C, record +0x1A8 (ctor 0x125C80).
constexpr std::size_t kWeakSelf=0x28,kWeakSelfRep=0x30,kDestroyed=0x188,kDurability=0x19C,kRecord=0x1A8;
constexpr std::size_t kModelVtbl=0x176B6A8,kAnimationModelVtbl=0x176A3E8,kForcedSlot=15,kForced=0x125A30;
const unsigned char kForcedHead[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x80,0xB9,0x88,0x01,0x00,0x00,0x00};
// MapObject_Trees and what it holds.
constexpr std::size_t kTreesVtbl=0x176BB40,kTreesDamageSlot=13,kTreesDamage=0x149840,kTreesHitSlot=14,kTreesHit=0x14AB20;
const unsigned char kTreesDamageBytes[]={0x48,0x8B,0x01,0x48,0xFF,0x60,0x70};   // mov rax,[rcx]; jmp [rax+0x70]
const unsigned char kTreesHitHead[]={0x48,0x89,0x4C,0x24,0x08,0x53,0x55,0x56};
constexpr std::size_t kTreesBodies=0x1E8,kTreesBodyCount=0x1F0,kNodeId=0x10,kNodeObject=0x18;
constexpr std::size_t kTreesBodiless=0x228,kTreesBodilessCount=0x238;
constexpr std::size_t kTreesFallen=0x260,kTreesFallenCount=0x268,kFallenObject=0x10;
constexpr std::size_t kTreesHits=0x270,kTreesHitCount=0x278,kHitObject=0x18;
constexpr std::size_t kTreeVtbl=0x176BA90,kAnyObjectVtbl=0x176BAE8,kAnyPosition=0x40,kAnyBreaks=0x51;
// GrowObjects: (visitor, type, id, x, y, z, angle, scale), the visitor's +8 the Trees.
constexpr std::size_t kGrowVtbl=0x176B610,kGrowSlot=4,kGrow=0x140230,kVisitorTrees=8;
const unsigned char kGrowHead[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x48,0x89,0x70,0x20,0x55};
constexpr std::size_t kMostObjects=0x100000;   // a list longer than this is not one of the game's
constexpr float kRootReach=0.30f;   // m (xz) between a grown model's root and the installer's anchor

using GrowFn=void(__fastcall*)(void*,void*,int,float,float,float,float,float);
using ForcedFn=void(__fastcall*)(Byte*,int,Byte*);
using DamageFn=void(__fastcall*)(Byte*,Byte*);
void* nextGrow=nullptr;
bool ready=false;

// A std::shared_ptr's control block (MSVC _Ref_count_base: vtable, uses +8, weaks +0xC).
volatile LONG* Uses(Byte* rep) noexcept { return reinterpret_cast<volatile LONG*>(rep+8); }
volatile LONG* Weaks(Byte* rep) noexcept { return reinterpret_cast<volatile LONG*>(rep+0xC); }
void DropWeak(Byte* rep) noexcept {
    if(rep && InterlockedDecrement(Weaks(rep))==0)reinterpret_cast<void(__fastcall*)(Byte*)>(At<void**>(rep,0)[1])(rep);
}
bool LockUses(Byte* rep) noexcept {
    LONG n=*Uses(rep);
    while(n>0) {
        const LONG was=InterlockedCompareExchange(Uses(rep),n+1,n);
        if(was==n)return true;
        n=was;
    }
    return false;
}
void DropUse(Byte* rep) noexcept {
    if(InterlockedDecrement(Uses(rep))!=0)return;
    reinterpret_cast<void(__fastcall*)(Byte*)>(At<void**>(rep,0)[0])(rep);
    DropWeak(rep);
}
// A strong reference: the native lock's result (0x113A70 writes {object, control block}) or one taken here.
struct Strong {
    Byte* object=nullptr;
    Byte* rep=nullptr;
    Strong()=default;
    Strong(const Strong&)=delete;
    Strong& operator=(const Strong&)=delete;
    ~Strong(){ if(rep)DropUse(rep); }
};

// The map's MapObject_Trees, held weakly (its weak self) from the last GrowObjects call that grew into it.
SRWLOCK treesLock=SRWLOCK_INIT;
Byte* trees=nullptr;
Byte* treesRep=nullptr;
terraindig::grass::Crowns crowns;
// The growth visitor compares the type's inline extension at +A8 with
// ".trb" (0x14039F), and adds its Y adjustment at +C (0x140281).
// Reject any other resource, including the .mlb small props.
bool TreeType(const void* type,float& y) noexcept {
    __try {
        if(!Readable(type,0xc8) || At<std::size_t>(type,0xb8)!=4 || At<std::size_t>(type,0xc0)>=8)return false;
        if(std::memcmp(static_cast<const Byte*>(type)+0xa8,L".trb",4*sizeof(wchar_t))!=0)return false;
        y+=At<float>(type,0xc);return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void __fastcall GrowHook(Byte* visitor,void* type,int id,float x,float y,float z,float angle,float scale) {
    reinterpret_cast<GrowFn>(nextGrow)(visitor,type,id,x,y,z,angle,scale);
    Byte* t=visitor ? At<Byte*>(visitor,kVisitorTrees) : nullptr;
    if(!t || At<Byte*>(t,0)!=image+kTreesVtbl)return;
    Byte* self=At<Byte*>(t,kWeakSelf);
    Byte* rep=At<Byte*>(t,kWeakSelfRep);
    if(self!=t || !rep)return;
    const bool canopy=TreeType(type,y);
    AcquireSRWLockExclusive(&treesLock);
    Byte* old=nullptr;
    if(trees!=t || treesRep!=rep) {
        InterlockedIncrement(Weaks(rep));
        old=treesRep;
        trees=t;treesRep=rep;
        crowns.Clear();
    }
    if(canopy) {
        const float p[]{x,y,z};
        try {crowns.Grow(p);}catch(...) {/* Optional audio must not cancel map loading. */}
    }
    ReleaseSRWLockExclusive(&treesLock);
    if(old)DropWeak(old);
}
bool LockTrees(Strong& out) noexcept {
    AcquireSRWLockShared(&treesLock);
    if(trees && treesRep && LockUses(treesRep)){out.object=trees;out.rep=treesRep;}
    ReleaseSRWLockShared(&treesLock);
    return out.object!=nullptr;
}

// The damage the game's destruction reads (building_structure_runtime.cpp ImpactBuffer's layout): centre +0x30,
// direction +0x40, damage +0x50, radius +0x58, flags +0x60, contacts +0x78 (stride 0x30, the ID at +0x20), count +0x88.
struct Impact {
    alignas(16) Byte gdi[0x90]{};
    alignas(16) Byte contact[0x30]{};
    Impact(const float* centre,const float* at,std::uint16_t flags,std::uint32_t id) {
        std::memcpy(gdi+0x30,centre,12);
        Put<float>(gdi,0x3C,1.0f);
        const float down[3]={0.0f,-1.0f,0.0f};
        std::memcpy(gdi+0x40,down,12);
        Put<float>(gdi,0x50,1.0f);
        Put<float>(gdi,0x58,1.0f);
        Put<std::uint16_t>(gdi,0x60,flags);
        std::memcpy(contact,at,12);
        Put<float>(contact,0xC,1.0f);
        Put<std::uint32_t>(contact,0x20,id);
        Put<Byte*>(gdi,0x78,contact);
        Put<std::size_t>(gdi,0x80,1);
        Put<std::size_t>(gdi,0x88,1);
    }
};

bool IsModel(const Byte* object) noexcept {
    if(!Readable(object,kRecord+4))return false;
    const Byte* vt=At<const Byte*>(object,0);
    return (vt==image+kModelVtbl || vt==image+kAnimationModelVtbl) &&
           At<const Byte*>(vt,kForcedSlot*8)==image+kForced;
}
// A rock: its record's MapObject_Model, destroyed as 0x11E880 destroys a linked record.
Result RemoveRock(const Request& r) noexcept {
    const Byte* mgr=At<const Byte*>(image,kMapMgr);
    if(!Readable(mgr,kMapObjectCount+8))return {Outcome::later,-1.0f,"no map"};
    const Byte* data=At<const Byte*>(mgr,kMapObjects);
    const std::size_t count=At<std::size_t>(mgr,kMapObjectCount);
    if(!data || !count)return {Outcome::later,-1.0f,"no map objects yet"};
    if(count>kMostObjects || !Readable(data,count*16))return {Outcome::missing,-1.0f,"map object table unreadable"};
    if(r.record>=count)return {Outcome::missing,-1.0f,"record past the map's objects"};
    const Byte* entry=data+static_cast<std::size_t>(r.record)*16;
    if(!At<const Byte*>(entry,8))return {Outcome::missing,-1.0f,"no object for the record"};
    Strong s;
    reinterpret_cast<Strong*(__fastcall*)(Strong*,const Byte*)>(image+kLockWeak)(&s,entry);
    if(!s.object)return {Outcome::gone,-1.0f,"its object is gone"};
    if(!IsModel(s.object))return {Outcome::missing,-1.0f,"the record's object is not a model"};
    if(At<std::uint32_t>(s.object,kRecord)!=r.record)return {Outcome::missing,-1.0f,"the slot's object has another record"};
    if(At<Byte>(s.object,kDestroyed))return {Outcome::gone,-1.0f,"already destroyed"};
    Impact impact(r.centre,r.anchor,4,0xFFFFFFFFu);   // flags | 4: the forced destruction 0x11E8C1 sets
    reinterpret_cast<ForcedFn>(At<void**>(s.object,0)[kForcedSlot])(s.object,static_cast<int>(r.record),impact.gdi);
    Put<float>(s.object,kDurability,0.0f);
    aiobstacle::Open(r.record,true);
    return {At<Byte>(s.object,kDestroyed) ? Outcome::removed : Outcome::refused,0.0f,"model"};
}

// Where a grown model stands, the nearest found for one request.
enum class Where : std::uint8_t { none, body, bodiless, down };
struct Near { Where where=Where::none; float d2=std::numeric_limits<float>::infinity(); Byte* object=nullptr; std::uint32_t id=0; };
bool Grown(const Byte* object) noexcept {
    if(!Readable(object,kAnyBreaks+1))return false;
    const Byte* vt=At<const Byte*>(object,0);
    return vt==image+kTreeVtbl || vt==image+kAnyObjectVtbl;
}
void Consider(Near& n,Where where,Byte* object,std::uint32_t id,const Request& r) noexcept {
    const float dx=At<float>(object,kAnyPosition)-r.anchor[0],dz=At<float>(object,kAnyPosition+8)-r.anchor[2];
    const float d2=dx*dx+dz*dz;
    if(d2<n.d2){n.where=where;n.d2=d2;n.object=object;n.id=id;}
}
// Walks a std::list whose sentinel pointer is at `head` (node: next +0), at most `most` nodes.
template<class F> bool WalkList(Byte* owner,std::size_t head,std::size_t size,F&& f) noexcept {
    Byte* sentinel=At<Byte*>(owner,head);
    const std::size_t n=At<std::size_t>(owner,size);
    if(!sentinel || n>kMostObjects || !Readable(sentinel,16))return false;
    Byte* node=At<Byte*>(sentinel,0);
    for(std::size_t k=0;k<=n && node && node!=sentinel;++k) {
        if(!Readable(node,0x28))return false;
        f(node);
        node=At<Byte*>(node,0);
    }
    return node==sentinel;
}
}  // namespace

namespace terrainprops {
bool Ready() noexcept { return ready; }

void RetireFallenTrees() noexcept {
    Strong t;
    if(!ready || !LockTrees(t) || !Readable(t.object,kTreesHitCount+8))return;
    // Hits awaiting the native update, plus the trees it felled during
    // the current step. Both are short-lived lists, not the whole map.
    const auto retire=[&](Byte* tree) {
        if(Grown(tree) && At<const Byte*>(tree,0)==image+kTreeVtbl)
            crowns.Fell(reinterpret_cast<const float*>(tree+kAnyPosition));
    };
    if(!At<std::size_t>(t.object,kTreesHitCount) && !At<std::size_t>(t.object,kTreesFallenCount))return;
    AcquireSRWLockExclusive(&treesLock);
    if(trees==t.object && treesRep==t.rep) {
        WalkList(t.object,kTreesFallen,kTreesFallenCount,[&](Byte* node){retire(At<Byte*>(node,kFallenObject));});
        WalkList(t.object,kTreesHits,kTreesHitCount,[&](Byte* node){retire(At<Byte*>(node,kHitObject));});
    }
    ReleaseSRWLockExclusive(&treesLock);
}
float TreeDensity(const float* position) noexcept {
    Strong t;
    if(!ready || !LockTrees(t))return 0.f;
    AcquireSRWLockShared(&treesLock);
    const float density=trees==t.object && treesRep==t.rep ? crowns.Density(position) : 0.f;
    ReleaseSRWLockShared(&treesLock);
    return density;
}

bool Install() noexcept {
    const Byte* modelVt=image+kModelVtbl;
    const Byte* animVt=image+kAnimationModelVtbl;
    const Byte* treesVt=image+kTreesVtbl;
    const bool sigs=Matches(kLockWeak,kLockWeakHead,sizeof kLockWeakHead) && Matches(kForced,kForcedHead,sizeof kForcedHead) &&
                    Matches(aiobstacle::kMarkDestroyed,aiobstacle::kMarkDestroyedHead,sizeof aiobstacle::kMarkDestroyedHead) &&
                    Matches(kTreesDamage,kTreesDamageBytes,sizeof kTreesDamageBytes) &&
                    Matches(kTreesHit,kTreesHitHead,sizeof kTreesHitHead) && Matches(kGrow,kGrowHead,sizeof kGrowHead) &&
                    At<const Byte*>(modelVt,kForcedSlot*8)==image+kForced &&
                    At<const Byte*>(animVt,kForcedSlot*8)==image+kForced &&
                    At<const Byte*>(treesVt,kTreesDamageSlot*8)==image+kTreesDamage &&
                    At<const Byte*>(treesVt,kTreesHitSlot*8)==image+kTreesHit;
    if(!sigs){Log("HOOK terrain props NOT installed: unexpected EDF.dll code");return false;}
    void** vt=reinterpret_cast<void**>(image+kGrowVtbl);
    ready=vt[kGrowSlot]==image+kGrow && edf::ChainVtableSlot(vt+kGrowSlot,reinterpret_cast<void*>(&GrowHook),&nextGrow);
    Log("HOOK terrain props=%d",ready ? 1 : 0);
    return ready;
}

const char* GrownOf(std::uint32_t body,float* root) noexcept {
    if(!ready)return nullptr;
    const auto slot=terraindig::hk::TreeSlot(body,HavokBodyAdded);
    Strong t;
    if(slot==terraindig::hk::kInvalidBody || !LockTrees(t) || !Readable(t.object,kTreesHitCount+8))return nullptr;
    Byte* found=nullptr;
    if(!WalkList(t.object,kTreesBodies,kTreesBodyCount,[&](Byte* node) {
        if(At<std::uint32_t>(node,kNodeId)==slot)found=At<Byte*>(node,kNodeObject);
    }) || !Grown(found))return nullptr;
    std::memcpy(root,found+kAnyPosition,12);
    return At<const Byte*>(found,0)==image+kTreeVtbl ? "tree" : "small_object";
}

void Remove(const std::vector<Request>& requests,std::vector<Result>& out) noexcept {
    out.assign(requests.size(),Result{});
    if(!ready)return;
    bool anyGrown=false;
    for(std::size_t k=0;k<requests.size();++k) {
        if(requests[k].kind==terraindig::kPropRock)out[k]=RemoveRock(requests[k]);
        else anyGrown=true;
    }
    if(!anyGrown)return;
    Strong t;
    if(!LockTrees(t)) {   // GrowObjects has not grown this map yet (or no Trees lives now)
        for(std::size_t k=0;k<requests.size();++k)
            if(requests[k].kind==terraindig::kPropGrown)out[k]={Outcome::later,-1.0f,"no grown models yet"};
        return;
    }
    // Every grown request's nearest model, over everything the Trees holds: standing with a body, standing without
    // one, already hit or laid down.
    std::vector<Near> nearest(requests.size());
    const auto each=[&](Where where,Byte* object,std::uint32_t id) {
        if(!Grown(object))return;
        for(std::size_t k=0;k<requests.size();++k)
            if(requests[k].kind==terraindig::kPropGrown)Consider(nearest[k],where,object,id,requests[k]);
    };
    bool whole=Readable(t.object,kTreesHitCount+8);
    whole=whole && WalkList(t.object,kTreesBodies,kTreesBodyCount,[&](Byte* node) {
        each(Where::body,At<Byte*>(node,kNodeObject),At<std::uint32_t>(node,kNodeId));
    });
    whole=whole && WalkList(t.object,kTreesFallen,kTreesFallenCount,[&](Byte* node){ each(Where::down,At<Byte*>(node,kFallenObject),0); });
    whole=whole && WalkList(t.object,kTreesHits,kTreesHitCount,[&](Byte* node){ each(Where::down,At<Byte*>(node,kHitObject),0); });
    if(whole) {
        const Byte* data=At<const Byte*>(t.object,kTreesBodiless);
        const std::size_t n=At<std::size_t>(t.object,kTreesBodilessCount);
        whole=n<=kMostObjects && (!n || Readable(data,n*16));
        for(std::size_t k=0;whole && k<n;++k)each(Where::bodiless,At<Byte*>(data,k*16),0);
    }
    if(!whole) {
        for(std::size_t k=0;k<requests.size();++k)
            if(requests[k].kind==terraindig::kPropGrown)out[k]={Outcome::missing,-1.0f,"the grown models' lists unreadable"};
        return;
    }
    const DamageFn damage=reinterpret_cast<DamageFn>(At<void**>(t.object,0)[kTreesDamageSlot]);
    for(std::size_t k=0;k<requests.size();++k) {
        const Request& r=requests[k];
        if(r.kind!=terraindig::kPropGrown)continue;
        Near& n=nearest[k];
        const float d=std::sqrt(n.d2);
        if(n.where==Where::none || !(d<=kRootReach)){out[k]={Outcome::missing,n.where==Where::none ? -1.0f : d,"no grown model at its root"};continue;}
        if(n.where==Where::down){out[k]={Outcome::gone,d,"already down"};continue;}
        if(n.where==Where::bodiless){out[k]={Outcome::refused,d,"a model without a body (nothing of the game's removes it)"};continue;}
        // Several requests on one model: the first takes it.
        bool taken=false;
        for(std::size_t j=0;j<k;++j)taken=taken || (requests[j].kind==terraindig::kPropGrown && nearest[j].object==n.object);
        if(taken){out[k]={Outcome::gone,d,"taken with another prop"};continue;}
        // An AnyObject breaks only when its +0x51 says so (its slot 4); a crater takes it all the same.
        Byte* object=n.object;
        const bool any=At<const Byte*>(object,0)==image+kAnyObjectVtbl;
        const Byte breaks=At<Byte>(object,kAnyBreaks);
        // The hit hands the model from the body map to the hit list (its own reference), so it lives past the call.
        if(any)Put<Byte>(object,kAnyBreaks,1);
        Impact impact(r.centre,r.anchor,0,n.id);
        damage(t.object,impact.gdi);
        const bool hit=(At<Byte>(impact.gdi,3)&1)!=0;
        if(any)Put<Byte>(object,kAnyBreaks,breaks);
        out[k]={hit ? Outcome::removed : Outcome::refused,d,any ? "small object" : "tree"};
    }
}
}  // namespace terrainprops
}  // namespace crew
