// The hooks on the game's placed buildings (Structure, vtable 0x176B818). 0x142E70 handles a hit on an individual body; 0x1267A0 one on
// the root. A building with voxels is made with every part a body of its own (ApplyPreloadModes) and its hits are the voxels'
// (voxel_runtime.h OnStructureDamage); one that the voxels do not hold, or no longer, is felled the stock's way as the one body it was
// (building_split_whole.h). docs/re/building-collapse-re.md.
#include "building_structure_runtime.h"
#include "building_parts.h"
#include "building_retry.h"
#include "building_split_whole.h"
#include "building_wreck_group.h"
#include "config.h"
#include "edf/patch.h"
#include "edf_layout.h"
#include "map_spawn.h"
#include "memory.h"
#include "nav_changes.h"
#include "plugin_log.h"
#include "voxel_city.h"
#include "voxel_runtime.h"
#include "voxel_stock_look.h"
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace crew {
namespace {
using Byte=unsigned char;
constexpr size_t kTable=0x176B818,kDamage=0x142E70,kDecision=0x126EF0,kRelease=0x1432E0,kPartPath=0x1432A0;
// 0x1432E0 queues its CrashModel through 0x118CD0(list, record, owner weak_ptr, matrix, params, final) at 0x1434C5.
constexpr size_t kCrashRequest=0x118CD0,kCrashRequestCall=0x1434C5;
constexpr float kReach=80.0f;                   // from a building's place to its farthest wall, at the most: where routes are looked at again
using Damage=void(__fastcall*)(Byte*,Byte*);
using Decision=bool(__fastcall*)(Byte*,Byte*);
struct Hit { int index; unsigned pad; Byte* damage; };
static_assert(sizeof(Hit)==16);
using Release=void(__fastcall*)(Byte*,Hit*,Byte*,bool,bool);
using CrashRequestFn=void(__fastcall*)(Byte*,std::uint32_t,void*,const float*,void*,unsigned char);
std::atomic<bool> ready{false};

// 0x118CD0 (`list` is the MapMgr: +0x10 mapb, +0x18 mapo) points the request's InitParam +0x68 at the record's entry of
// the mapo +0x50 table (mapo + [mapo+0x50] + record*0xC, 0x118D91..0x118DAE), never checking the record against the map;
// the CrashModel ctor keeps it at +0x2B0 (0x12C7D6) and its only reader, 0x13A520 from 0x136A4C, takes the entry's +4 /
// +8 (a list of 8-byte links and its count, indexed by each piece's +0x28) as the pieces' neighbours. A streamed object's
// record is past the map's (the map's records + its slot): the entry would be whatever follows the table. Such a request
// gets an entry with no links instead (count 0: 0x13A674 skips every piece, as for a stock record with none).
constexpr std::size_t kMgrMapb=0x10,kMapbRecordCount=0x24,kMgrCrashList=0x188,kRequestParams=0x60,kParamsNeighbours=0x68;
alignas(8) const std::uint32_t kNoNeighbours[3]{};
void PastMapRecord(Byte* list,std::uint32_t record,std::size_t queuedBefore) {
    const Byte* mapb=At<Byte*>(list,kMgrMapb);
    if(!Readable(mapb,kMapbRecordCount+4) || record<At<std::uint32_t>(mapb,kMapbRecordCount))return;
    // The request is the list's last node (inserted before the head, 0x118F45..0x118F56): node +0x10 the request.
    if(At<std::size_t>(list,kMgrCrashList+8)!=queuedBefore+1)return;
    const Byte* head=At<Byte*>(list,kMgrCrashList);
    const Byte* node=Readable(head,0x10) ? At<Byte*>(head,8) : nullptr;
    const Byte* request=Readable(node,0x18) ? At<Byte*>(node,0x10) : nullptr;
    Byte* params=Readable(request,kRequestParams+8) ? At<Byte*>(request,kRequestParams) : nullptr;
    if(Readable(params,kParamsNeighbours+8))Put<const void*>(params,kParamsNeighbours,kNoNeighbours);
}
thread_local std::uint32_t goingGroup=0;        // of the building this thread is letting go whole (ReleaseLeft)
void __fastcall CrashRequest(Byte* list,std::uint32_t record,void* owner,const float* matrix,void* params,unsigned char final) {
    const std::size_t before=At<std::size_t>(list,kMgrCrashList+8);
    reinterpret_cast<CrashRequestFn>(image+kCrashRequest)(list,record,owner,matrix,params,final);
    PastMapRecord(list,record,before);
}

// 0x118CD0 keeps a copy of the init (0x118D79), and the CrashModel is made of that one, some frame later (0x1236B3).
void* __fastcall CopyDebrisInit(void* dst,const void* src) {
    void* const result=reinterpret_cast<void*(__fastcall*)(void*,const void*)>(image+0x13c5d0)(dst,src);
    BuildingWreckQueue(dst,goingGroup);
    return result;
}
void* __fastcall SpawnDebris(void* manager,const float* matrix,void* params) {
    const BuildingWreckScope wreck(BuildingWreckTake(params));
    return reinterpret_cast<void*(__fastcall*)(void*,const float*,void*)>(image+0x112010)(manager,matrix,params);
}

// The parts of one placement through its Preload_Structure ctor (0x157580), see buildingdata::PreloadPhase: the body mode (0x0102 for
// every part that does not break off by itself) from 0x157686, so 0x156E40/0x158D40 partition the records and file their draw slots in it;
// the authored mode from 0x15797A, so 0x157B70 keeps walls and floors on their authored collision layer (15/17) instead of layer 20, which
// insects' Cling layers 2 and 21 do not collide with (#113); the body mode again from 0x158797 (every exit of the ctor runs it, the records
// are done) for the rest of the map, because every later lookup (0x1594E0) picks the draw group from the byte as it reads then. Left
// authored, a type 1 body filed in +0xC0 is looked up in the empty +0x240 group: EDF.dll+0x170B62 reading 0x24 on the first hit (#114-#116).
// A map's record has descriptors of its own, no other record reads these.
//
// Only a building with voxels (voxel_city.h) is split: its parts that are not the grid's stay when the root's body is taken off. The modes the
// map gave its parts are remembered: should the stock have to fell it, it goes as the one body it was (building_split_whole.h). Which is so
// is answered once a ctor, at kRecords.
std::mutex splitLock;
std::unordered_map<std::uint32_t,voxel::CityModes> splitForVoxels;
buildingretry::Visibility visibility;
voxel::CityModes SplitForVoxels(std::uint32_t record) noexcept {      // count 0: it was not
    const std::lock_guard<std::mutex> own(splitLock);
    const auto it=splitForVoxels.find(record);
    return it!=splitForVoxels.end() ? it->second : voxel::CityModes{};
}
void ApplyPreloadModes(Byte* preload,buildingdata::PreloadPhase phase) noexcept {
    const auto record=At<std::uint32_t>(preload,0x3c);
    if(phase==buildingdata::PreloadPhase::kRecords) {       // the record's of this map: what it was of another is over
        const voxel::CityModes wanted=ready.load() ? voxel::CityWants(record) : voxel::CityModes{};
        const std::lock_guard<std::mutex> own(splitLock);
        visibility.NewPreload(record,preload);
        splitForVoxels.erase(record);
        if(wanted.count!=0)splitForVoxels[record]=wanted;
    }
    const voxel::CityModes city=SplitForVoxels(record);
    if(city.count==0)return;
    auto* entry=At<Byte*>(preload,0x18);
    bool ok=Readable(entry,12) && At<std::uint32_t>(entry,8)==city.count;
    auto* slots=ok ? entry+At<std::int32_t>(entry,4) : nullptr;
    ok=ok && Readable(slots,std::size_t{city.count}*4);
    std::vector<std::pair<Byte*,std::uint16_t>> pending;
    for(std::size_t i=0;ok && i<city.count;++i) {
        auto* slot=slots+4*i;
        auto* desc=slot+At<std::int32_t>(slot,0);
        const std::uint16_t original=city.first[i],split=buildingdata::BodyMode(original,true);
        ok=!(reinterpret_cast<std::uintptr_t>(desc)&1u) && Readable(desc,2);
        if(!ok)break;
        const auto value=At<std::uint16_t>(desc,0);
        ok=value==original || value==split;
        const auto want=buildingdata::PreloadMode(original,true,phase);
        if(ok && value!=want) {
            ok=Readable(desc,2,true);
            if(ok)pending.emplace_back(desc,want);
        }
    }
    if(ok)for(const auto& change:pending)
        InterlockedExchange16(reinterpret_cast<volatile SHORT*>(change.first),static_cast<SHORT>(change.second));
    else {
        const std::lock_guard<std::mutex> own(splitLock);
        splitForVoxels.erase(record);
        Log("BUILDING preload record=%u: its parts are not those of its voxels: made as the stock makes it",record);
    }
}
Byte* __fastcall PreloadBodyModes(Byte* preload,Byte* output) {
    ApplyPreloadModes(preload,buildingdata::PreloadPhase::kRecords);
    return reinterpret_cast<Byte*(__fastcall*)(Byte*,Byte*)>(image+0x151460)(preload,output);
}
void __fastcall PreloadBuildRecords(Byte* entry,Byte* ctx) {
    reinterpret_cast<void(__fastcall*)(Byte*,Byte*)>(image+0x156e40)(entry,ctx);
    if(Readable(ctx,8)) {
        auto* preload=At<Byte*>(ctx,0);
        if(Readable(preload,0x40))ApplyPreloadModes(preload,buildingdata::PreloadPhase::kLayers);
    }
}
// 0x158797: the ctor registers its +0xC0 group (rdx=preload+0xC0) after 0x157B70 is done with the descriptors.
void __fastcall PreloadRegisterGroups(Byte* manager,Byte* group,unsigned char flag) {
    ApplyPreloadModes(group-0xC0,buildingdata::PreloadPhase::kBuilt);
    reinterpret_cast<void(__fastcall*)(Byte*,Byte*,unsigned char)>(image+0x10a830)(manager,group,flag);
}

// Only MapMgr's second pass. The caller holds the Preload until after slot 0, even if
// the factory's returned weak object has expired. Never touch the object through it.
mapspawn::Shared* __fastcall PlaceStructure(void* scene,mapspawn::Shared* out,const float* matrix,void* info) {
    auto* const result=reinterpret_cast<mapspawn::FactoryFn>(image+mapspawn::kFactory)(scene,out,matrix,info);
    if(result && result->ptr && result->ctrl) {
        std::size_t shown;
        {
            const std::lock_guard<std::mutex> own(splitLock);
            shown=visibility.Placed(info,image+mapspawn::kPreloadVtbl);
        }
        if(shown && Cfg().debug)
            Log("BUILDING retry record=%u restored=%zu hidden draw item(s)",At<std::uint32_t>(info,0x58),shown);
    }
    return result;
}

// Whether the record's own body stands, by its id, serial and all: a release goes by its place, which may be another body's by now.
bool InWorld(const Byte* record) noexcept { return voxel::stock::Stands(record,reinterpret_cast<bool(__fastcall*)(const Byte*)>(image+0x17e7a0)); }

// A building split here goes whole: every part still standing or drawn is let go, each with a wreck of its own (building_split_whole.h).
// `gdi`: what did it. A part's release asks slot 14 for the whole again: that is under way already (FanoutDecision).
thread_local const Byte* leaving=nullptr;
void ReleaseLeft(Byte* object,Byte* gdi) {
    Byte* const preload=At<Byte*>(object,0x190);
    const auto group=[&](Byte* record) {return reinterpret_cast<Byte*(__fastcall*)(Byte*,Byte*)>(image+0x1594e0)(preload,record);};
    const auto left=splitwhole::LeftOf(preload,InWorld,[&](Byte* record) {
        const int item=At<int>(record,0x118);
        Byte* const of=group(record);
        return of && item>=0 && Readable(At<const Byte*>(of,0x78),8) && reinterpret_cast<bool(__fastcall*)(Byte*,int)>(image+0x170b50)(of,item);
    });
    if(left.empty())return;
    const Byte* const outer=leaving;
    const std::uint32_t outerGroup=goingGroup;
    leaving=object;goingGroup=NewBuildingWreck();
    Hit hit{At<std::size_t>(gdi,0x88)!=0 ? 0 : -1,0,gdi};
    std::size_t standing=0;
    for(const auto& part:left) {
        if(part.body){++standing;reinterpret_cast<Release>(image+kRelease)(object,&hit,part.record,true,true);}
        // The object's own next step hides what was let go; by then the stock may have let go of the object.
        const int item=At<int>(part.record,0x118);
        if(Byte* const of=group(part.record);of && item>=0)reinterpret_cast<void(__fastcall*)(Byte*,int,bool)>(image+0x171e30)(of,item,false);
    }
    leaving=outer;goingGroup=outerGroup;
    if(Cfg().debug)Log("BUILDING WHOLE record=%u: %zu part(s) let go with it, %zu of them standing",At<unsigned>(preload,0x3c),left.size(),standing);
}
// The last step of the collapse, slot 14: the root's own release (0x143664). A split building's root has no body and lets nothing go.
void __fastcall RootCollapse(Byte* object,Hit* hit,Byte* root,bool cascade,bool final) {
    const Byte* const preload=At<Byte*>(object,0x190);
    const bool split=root && Readable(preload,0x328) && !InWorld(root) && SplitForVoxels(At<unsigned>(preload,0x3c)).count!=0;
    const float x=At<float>(object,0x90),z=At<float>(object,0x98);
    reinterpret_cast<Release>(image+kRelease)(object,hit,root,cascade,final);
    if(split)ReleaseLeft(object,hit->damage);
    navchanges::Changed(x-kReach,z-kReach,x+kReach,z+kReach);
}
bool __fastcall FanoutDecision(Byte* object,Byte* gdi) {
    return leaving!=object && reinterpret_cast<Decision>(image+kDecision)(object,gdi);
}

void __fastcall DamageHook(Byte* object,Byte* damage) {
    if(!voxel::OnStructureDamage(object,damage))reinterpret_cast<Damage>(image+kDamage)(object,damage);
}
// Slot 16 (0x1432A0) picks how slot 13 (0x142E70) takes a hit: true, part by part (each struck part through 0x1432E0); false, the root
// path 0x1267A0 (charge the HP, 0x126EF0, then slot 14 for the whole). The native answer is "the hit missed the root record (Preload
// +0x300)", of a split building: what the root would have held (building_split_whole.h).
using PartPath=bool(__fastcall*)(Byte*,Byte*);
bool __fastcall PartPathHook(Byte* object,Byte* gdi) {
    const Byte* const preload=At<Byte*>(object,0x190);
    if(Readable(preload,0x328) && At<Byte*>(preload,0x300)) {
        const auto city=SplitForVoxels(At<std::uint32_t>(preload,0x3c));
        if(city.count!=0)return !splitwhole::MeetsRoot(preload,gdi,[&](int k) {
            const auto at=static_cast<std::size_t>(k);
            return at<city.count ? city.first[at] : std::uint16_t{1};
        });
    }
    return reinterpret_cast<PartPath>(image+kPartPath)(object,gdi);
}
}  // namespace

bool BuildingHooksReady() noexcept { return ready.load(); }

void DropBuildingPart(Byte* object,Byte* record) noexcept {
    alignas(16) Byte damage[0x90]{},contact[0x30]{};        // a hit straight down at its place
    std::memcpy(damage+0x30,object+0x90,12);
    std::memcpy(contact,object+0x90,12);
    Put<float>(damage,0x3c,1.0f);Put<float>(damage,0x44,-1.0f);Put<float>(damage,0x50,1.0f);
    Put<unsigned short>(damage,0x60,1);
    Put<float>(contact,0xc,1.0f);
    Put<Byte*>(damage,0x78,contact);                        // 0x197B80 selects the contact from the GDI array at stride 0x30
    Put<std::size_t>(damage,0x80,1);Put<std::size_t>(damage,0x88,1);
    Hit hit{0,0,damage};
    Byte* const group=reinterpret_cast<Byte*(__fastcall*)(Byte*,Byte*)>(image+0x1594e0)(At<Byte*>(object,0x190),record);
    if(InWorld(record))reinterpret_cast<Release>(image+kRelease)(object,&hit,record,false,false);
    // The object's own next step hides it; by then the stock may have let go of the object.
    const int item=At<int>(record,0x118);
    if(group && item>=0)reinterpret_cast<void(__fastcall*)(Byte*,int,bool)>(image+0x171e30)(group,item,false);
}

bool InstallBuildingStructure() noexcept {
    if(!InstallBuildingWreckGroups())return false;
    bool changed=false;
    if(!edf::RedirectCall(image+0x157686,image+0x151460,reinterpret_cast<void*>(&PreloadBodyModes),changed) ||
       !edf::RedirectCall(image+0x15797A,image+0x156e40,reinterpret_cast<void*>(&PreloadBuildRecords),changed) ||
       !edf::RedirectCall(image+0x158797,image+0x10a830,reinterpret_cast<void*>(&PreloadRegisterGroups),changed) ||
       !edf::RedirectCall(image+0x14353e,image+kDecision,reinterpret_cast<void*>(&FanoutDecision),changed) ||
       !edf::RedirectCall(image+0x143664,image+kRelease,reinterpret_cast<void*>(&RootCollapse),changed) ||
       !edf::RedirectCall(image+0x118d79,image+0x13c5d0,reinterpret_cast<void*>(&CopyDebrisInit),changed) ||
       !edf::RedirectCall(image+0x1236b3,image+0x112010,reinterpret_cast<void*>(&SpawnDebris),changed) ||
       !edf::RedirectCall(image+kCrashRequestCall,image+kCrashRequest,reinterpret_cast<void*>(&CrashRequest),changed))return false;
    ready=PatchVtableSlot(reinterpret_cast<void**>(image+kTable)+16,image+kPartPath,reinterpret_cast<void*>(&PartPathHook)) &&
          PatchVtableSlot(reinterpret_cast<void**>(image+kTable)+13,image+kDamage,reinterpret_cast<void*>(&DamageHook));
    if(ready && !edf::RedirectCall(image+0x11AB4D,image+mapspawn::kFactory,reinterpret_cast<void*>(&PlaceStructure),changed))
        Log("BUILDING retry hook refused: map placement changed");
    return ready.load();
}
}  // namespace crew
