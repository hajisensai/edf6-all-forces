// MOSB buildings are instanced. Select their placed physics/render records, never write to their shared MDB.
// 0x142E70 handles a hit on an individual body; 0x1267A0 handles a hit on the root. Keep the original
// team/mission/durability checks. Replace the all-parts fanout only after the root accepted a weapon hit.
//
// One contract for a managed building (its bodies split at preload):
//  - every part that leaves the standing building goes through Event::Remove (our motion forgets it, the native
//    single-part release hands it to MapObject_CrashModel, the building is marked for a support check);
//  - every event ends in one global support check (building_structure_data.h Unsupported) whose losses go to the host's
//    collapse queue: crack (a short wait), then the group comes loose (DetachBuildingGroup: it sags / tips and falls) and,
//    in ini BuildingCollapseMode=shatter, breaks into the native pre-broken pieces where it is then (docs/re/building-collapse-re.md);
//  - a group that cannot move (no movable collision binding) breaks in place instead.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "building_structure_runtime.h"
#include "building_airflow_compile.h"
#include "edf41classes.h"
#include "heli.h"
#include "origin_shift.h"
#include "worker_end.h"
#include "blast_effects.h"
#include "building_blast_push.h"
#include "building_index.h"
#include "building_motion_runtime.h"
#include "building_sync.h"
#include "building_wreck_group.h"
#include "host_settings.h"
#include "online_authority.h"
#include "room_pack.h"
#include "terrain_destruct_logic.h"
#include "edf_layout.h"
#include "edf/patch.h"
#include "map_spawn.h"
#include "memory.h"
#include "objref.h"
#include "config.h"
#include "netprobe.h"
#include "plugin_log.h"
#include "scene.h"
#include "streamworld_props.h"
#include "gpufx/gpufx.h"
#include "gpufx/gpufx_layers.h"
#include "gpufx/gpufx_world_geometry.h"
#include "gpufx/gpufx_world_actors.h"
#include "thermal_models.h"
#include "streamworld.h"
#include "gpufx/gpufx_world_mesh.h"
#include "gpufx/gpufx_world_detail_worker.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace crew {
namespace {
using Byte=unsigned char;
using buildingmotion::Vec3;
constexpr size_t kTable=0x176B818,kDamage=0x142E70,kDecision=0x126EF0,kRelease=0x1432E0;
// 0x1432E0 queues its CrashModel through 0x118CD0(list, record, owner weak_ptr, matrix, params, final) at 0x1434C5,
// r9 = obj+0x60. The request copies those 64 bytes at once (0x118E3E..0x118E5B, movaps: 16-byte aligned); the pieces
// are built later from that copy times each descriptor's own local transform (0x1317E0).
constexpr size_t kCrashRequest=0x118CD0,kCrashRequestCall=0x1434C5;
// docs/re/building-collapse-re.md §2.1: the live native debris pieces (int) and the native load measure (float, % of a
// 60 fps frame); §3.1: the screen shake.
constexpr size_t kDebrisPieces=0x20B2BD0,kDebrisLoad=0x2139B84,kQuake=0x2E9B30,kEffectGen=0x20B2980;
constexpr float kDebrisLoadLimit=240.f;      // under the native's own kind 0 thresholds (300 / 270 / 260)
constexpr std::size_t kPartsPerFrame=24;     // parts handed to CrashModel in one frame (the counter moves a frame later)
constexpr ULONGLONG kDebrisWaitMs=3000;      // a part breaking in place waits at most this long for room
constexpr float kGravity=14.7f;              // building_voxel_motion.h: EDF world gravity
constexpr float kImpactSeconds=0.08f;        // the time an impact's impulse acts over (J / tau)
constexpr float kStoreyBand=4.f;             // shatter mode: a falling block comes down in bands this high (a storey)
constexpr float kWeightKg=500.f;             // a DSTR weight (occupied voxel m^3) in kg, for the effects' sizes
using Damage=void(__fastcall*)(Byte*,Byte*);
using Decision=bool(__fastcall*)(Byte*,Byte*);
struct Hit { int index; unsigned pad; Byte* damage; };
static_assert(sizeof(Hit)==16);
using Release=void(__fastcall*)(Byte*,Hit*,Byte*,bool,bool);
using FindHit=void(__fastcall*)(Hit*,Byte*,Byte*);
using CrashRequestFn=void(__fastcall*)(Byte*,std::uint32_t,void*,const float*,void*,unsigned char);
BuildingMap currentMap=nullptr;
void AirStreaming(unsigned record) noexcept;
void AirDirty(unsigned record) noexcept;
std::atomic<bool> ready{false};
bool quakeReady=false;

// The building's matrix the next native release on this thread hands its CrashModel request (null: the object's own).
// Set only around one 0x1432E0 call (Event::Remove); nothing shared is written: the request takes its own copy.
thread_local const buildingmotion::CrashPose* crashPose=nullptr;
thread_local const void* queuedParams=nullptr;
thread_local std::uint32_t queuedGroup=0;   // the wreck group of the building the request in hand is for (building_wreck_group.h)
thread_local const buildingmotion::DebrisMotion* activeMotion=nullptr;
template<class T> struct ScopedPointer {
    const T*& slot;
    const T* saved;
    ScopedPointer(const T*& target,const T* value) noexcept : slot(target),saved(target) {slot=value;}
    ~ScopedPointer() noexcept {slot=saved;}
};
std::atomic<bool> traced{false};
bool Traced() noexcept { return Cfg().debug || traced.load(std::memory_order_relaxed); }
buildingmotion::DebrisQueue debris;
std::mutex debrisLock;

// The probe's trace (TraceBuildingCollapse; not ini Debug: every piece, every frame): each CrashModel of ours followed for
// kWatchMs from its making, so a run's log says where a storey's speed came from (its start, or a jump on a later frame).
// CrashModel +0x240..+0x248: a vector of shared_ptr<piece> (0x12C2C0 starts each one's body from it; +0x228, which the
// spawn line counts, holds no bodies: read as pieces it never gave a line); piece +8: its body's wrapper.
constexpr std::size_t kCrashPieces=0x240,kPieceBody=0x8;
constexpr std::size_t kBodyPosition=0x11b15b0,kBodyVelocity=0x11b1300,kBodyMass=0x11b13d0,kBodyFilter=0x11b1240;
constexpr ULONGLONG kWatchMs=4000;
constexpr std::size_t kWatchPieces=4,kMostWatched=32;
// The stock's own budget for debris (docs/re/building-collapse-re.md §2.2) as the two lines of the trace say it: over it the stock makes a
// part's CrashModel of nothing, or sinks the pieces that lie there.
float DebrisLoad() noexcept { return At<float>(image,kDebrisLoad); }
struct Watched { WeakRef crash;ULONGLONG since=0; };
std::vector<Watched> watched;
void WatchDebris(void* crash) {
    if(!traced.load(std::memory_order_relaxed) || watched.size()>=kMostWatched)return;
    Watched w;w.crash=ObjRef::Of(crash);w.since=GameMs();
    watched.push_back(std::move(w));
}
void TraceDebris() {
    if(watched.empty())return;
    const auto now=GameMs();
    watched.erase(std::remove_if(watched.begin(),watched.end(),[&](const Watched& w){
        return now-w.since>kWatchMs || !objref::ExistsHeld(w.crash.Ref());}),watched.end());
    for(const auto& w:watched) {
        const auto* crash=static_cast<const Byte*>(w.crash.Obj());
        if(!Readable(crash,kCrashPieces+16))continue;
        const auto* begin=At<const Byte*>(crash,kCrashPieces);
        const auto count=static_cast<std::size_t>(At<const Byte*>(crash,kCrashPieces+8)-begin)/16;
        for(std::size_t k=0;k<(std::min)(count,kWatchPieces) && Readable(begin+16*k,16);++k) {
            const auto* piece=At<const Byte*>(begin+16*k,0);
            void* body=Readable(piece,kPieceBody+8) ? At<void*>(piece,kPieceBody) : nullptr;
            if(!Readable(body,0x108) || !At<const Byte*>(body,0x100))continue;
            using Vector=const float*(__fastcall*)(void*);
            const float* p=reinterpret_cast<Vector>(image+kBodyPosition)(body);
            const float* v=reinterpret_cast<Vector>(image+kBodyVelocity)(body);
            const float kg=reinterpret_cast<float(__fastcall*)(void*)>(image+kBodyMass)(body);
            const unsigned filter=reinterpret_cast<std::uint32_t(__fastcall*)(void*)>(image+kBodyFilter)(body);
            if(p && v)Log("BUILDING PIECE crash=%p piece=%zu body=%p t=%llu y=%.2f at=(%.2f,%.2f) v=(%.2f,%.2f,%.2f) kg=%.0f filter=%08x load=%.0f",crash,k,
                          body,now-w.since,p[1],p[0],p[2],v[0],v[1],v[2],kg,filter,DebrisLoad());
        }
    }
}

// The ctor is delayed. Match the actual copy in the queue, never the closest placement or the preceding frame.
void* __fastcall CopyDebrisInit(void* dst,const void* src) {
    using Copy=void*(__fastcall*)(void*,const void*);
    void* result=reinterpret_cast<Copy>(image+0x13c5d0)(dst,src);
    const auto* pose=queuedParams==src ? crashPose : nullptr;
    std::lock_guard<std::mutex> lock(debrisLock);
    debris.Copy(dst,pose ? pose->moved : nullptr,pose ? &pose->motion : nullptr);
    BuildingWreckQueue(dst,queuedGroup);
    return result;
}
void* __fastcall SpawnDebris(void* manager,const float* matrix,void* params) {
    using Spawn=void*(__fastcall*)(void*,const float*,void*);
    buildingmotion::DebrisMotion motion;
    {
        std::lock_guard<std::mutex> lock(debrisLock);
        motion=debris.Take(params,matrix);
    }
    ScopedPointer<buildingmotion::DebrisMotion> scope(activeMotion,motion.Ours() ? &motion : nullptr);
    if(Traced()) {
        // What the native's own start would come from (0x12CAFD): the area hit's centre and radius, or its direction.
        const auto* p=static_cast<const Byte*>(params);
        const bool ok=Readable(p,0x1b4);
        const auto c=ok ? At<Vec3>(p,0xa0) : Vec3{},d=ok ? At<Vec3>(p,0xb0) : Vec3{};
        Log("BUILDING DEBRIS start type=%u flags=0x%x hit=(%.1f,%.1f,%.1f) r=%.2f dir=(%.2f,%.2f,%.2f) ours=%d v=(%.2f,%.2f,%.2f) w=(%.2f,%.2f,%.2f)",
            ok ? At<unsigned>(p,0x90) : 0u,ok ? At<unsigned>(p,0x94) : 0u,c.x,c.y,c.z,ok ? At<float>(p,0x98) : 0.f,d.x,d.y,d.z,
            motion.Ours() ? 1 : 0,motion.velocity.x,motion.velocity.y,motion.velocity.z,motion.omega.x,motion.omega.y,motion.omega.z);
    }
    const std::uint32_t group=BuildingWreckTake(params);
    const BuildingWreckScope wreck(group);
    void* const made=reinterpret_cast<Spawn>(image+0x112010)(manager,matrix,params);
    // The CrashModel made (0x1112F0 -> ctor 0x12C2C0): its pieces' vector +0x228..+0x230, 16 bytes each
    // (docs/re/building-collapse-re.md §2). None means the stock destruction showed nothing of the part.
    if(Traced()) {
        const auto* crash=static_cast<const Byte*>(made);
        const long long pieces=Readable(crash,0x238) ? (At<const Byte*>(crash,0x230)-At<const Byte*>(crash,0x228))/16 : -1;
        Log("BUILDING DEBRIS spawn at=(%.1f,%.1f,%.1f) crash=%p pieces=%lld group=%u load=%.0f live=%d",matrix ? matrix[12] : 0.f,matrix ? matrix[13] : 0.f,
            matrix ? matrix[14] : 0.f,made,pieces,group,DebrisLoad(),At<int>(image,kDebrisPieces));
        if(pieces>0)WatchDebris(made);
    }
    return made;
}
using SetMotion=void(__fastcall*)(void*,const float*);
// Ours in place of the native's, never on top: its start speeds are a look (0x13B490: 20..30 m/s away from any blast,
// whatever the piece weighs), what a part of ours does next is its own motion and the blast's push (building_blast_push.h).
void WriteDebris(const char* what,void* body,const float* stock,Vec3 value,SetMotion write) {
    alignas(16) const float out[]={value.x,value.y,value.z,stock[3]};
    write(body,out);
    if(Traced())Log("BUILDING DEBRIS %s body=%p stock=(%.2f,%.2f,%.2f) written=(%.2f,%.2f,%.2f)",what,body,stock[0],stock[1],stock[2],
                    value.x,value.y,value.z);
}
void __fastcall DebrisSpin(void* body,const float* velocity) {
    auto write=reinterpret_cast<SetMotion>(image+0x11b1760);
    if(!activeMotion){write(body,velocity);return;}
    WriteDebris("spin",body,velocity,activeMotion->Angular({velocity[0],velocity[1],velocity[2]}),write);
}
void __fastcall DebrisVelocity(void* body,const float* velocity) {
    auto write=reinterpret_cast<SetMotion>(image+0x11b18f0);
    if(!activeMotion){write(body,velocity);return;}
    using Position=const float*(__fastcall*)(void*);
    const float* p=reinterpret_cast<Position>(image+0x11b15b0)(body);
    WriteDebris("velocity",body,velocity,activeMotion->Linear({velocity[0],velocity[1],velocity[2]},{p[0],p[1],p[2]}),write);
}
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
std::uint32_t WreckGroupOf(std::uint32_t record) noexcept;
// drawn_ms: since the building was last drawn. The map's step makes no CrashModel of a request whose building stands but was
// not drawn for a second (0x12359F, mapspawn::DrawnAgoMs): out of the view a collapse has dust and no pieces, as in stock.
void __fastcall CrashRequest(Byte* list,std::uint32_t record,void* owner,const float* matrix,void* params,unsigned char final) {
    const std::uint32_t outer=queuedGroup;
    queuedGroup=WreckGroupOf(record);
    const auto queue=[&](const float* transform) {
        ScopedPointer<void> scope(queuedParams,crashPose && transform==crashPose->moved ? params : nullptr);
        const std::size_t before=At<std::size_t>(list,kMgrCrashList+8);
        reinterpret_cast<CrashRequestFn>(image+kCrashRequest)(list,record,owner,transform,params,final);
        PastMapRecord(list,record,before);
    };
    if(Traced()) {
        const auto* object=Readable(owner,8) ? At<const Byte*>(owner,0) : nullptr;
        Log("BUILDING DEBRIS request record=%u final=%d moved=%d drawn_ms=%d",record,final,crashPose ? 1 : 0,
            Readable(object,0x198) ? mapspawn::DrawnAgoMs(At<const void*>(object,0x190)) : -1);
    }
    if(crashPose)crashPose->Enqueue(matrix,params,queue);
    else queue(matrix);
    queuedGroup=outer;
}

// A model whose installed parts do not match the loaded placement (Event::Attach). Its placements loaded from then on
// keep their authored bodies (ApplyPreloadModes) and the native handles them whole; the placement found out keeps
// its split bodies (records exist only after the split) and breaks natively part by part. Logged once.
std::mutex rejectLock;
std::shared_ptr<const terraindig::Destruct> rejectedMap;
std::unordered_set<const buildingdata::Model*> rejectedModels;
bool Rejected(const std::shared_ptr<const terraindig::Destruct>& map,const buildingdata::Model* model) {
    std::lock_guard<std::mutex> lock(rejectLock);
    return map && rejectedMap==map && rejectedModels.count(model)!=0;
}
void Reject(const std::shared_ptr<const terraindig::Destruct>& map,const buildingdata::Model* model,unsigned record,const char* why) {
    {
        std::lock_guard<std::mutex> lock(rejectLock);
        if(rejectedMap!=map){rejectedMap=map;rejectedModels.clear();}
        if(!rejectedModels.insert(model).second)return;
        gpufx::rays::ObservationStamp::Reset();
    }
    Log("BUILDING record=%u: %s; this model is left to the native from its next load",record,why);
}

// The building's model under a record: the map's DSTR placement (every part laid out), or a streamed prop's storeys
// (streamworld_props.h: its first `built` parts laid out, the ones above fell before it was laid out again). Any thread.
struct Found { const buildingdata::Model* model=nullptr; std::size_t built=0; };
Found ModelOf(const std::shared_ptr<const terraindig::Destruct>& map,unsigned record) noexcept {
    if(const auto* m=map ? map->buildings.Find(record) : nullptr)return {m,m->parts.size()};
    StreamPropBuilding b;
    if(StreamPropBuildingOf(record,b) && b.model && b.built<=b.model->parts.size())return {b.model,b.built};
    return {};
}
// The group of a building whose parts we let go one by one; any other keeps the native's group per CrashModel (0).
std::uint32_t WreckGroupOf(std::uint32_t record) noexcept {
    return ready.load() && ModelOf(currentMap ? currentMap() : nullptr,record).model ? BuildingWreckGroup(record) : 0u;
}

// The shared MAPO descriptors of one placement's model through its Preload_Structure ctor (0x157580), see
// buildingdata::PreloadPhase: the body mode (0x0102 for every non-independent body) from 0x157686 so 0x156E40/0x158D40
// partition the records and file their draw slots in it; the authored mode from 0x15797A so 0x157B70 keeps
// non-independent walls/floors on their authored collision layer (15/17) instead of layer 20, which insects' Cling
// layers 2 and 21 do not collide with (#113); the body mode again from 0x158797 (every exit of the ctor runs it, the
// records are done) for the rest of the map, because every later lookup (0x1594E0) picks the draw group from the byte
// as it reads then. Left authored, an authored type 1 body filed in +0xC0 is looked up in the empty +0x240 group:
// EDF.dll+0x170B62 reading 0x24 on the first hit (#114-#116). Returns the split decision it applied (a rejected model
// is not split), which the later phases of the same ctor must reuse.
bool ApplyPreloadModes(Byte* preload,bool separate,buildingdata::PreloadPhase phase) noexcept {
    const auto map=currentMap ? currentMap() : nullptr;
    const auto record=At<std::uint32_t>(preload,0x3c);
    const auto found=ModelOf(map,record);
    const auto* model=found.model;
    if(!ready.load() || !model)return false;
    if(separate && Rejected(map,model))separate=false;
    auto* entry=At<Byte*>(preload,0x18);
    const auto count=found.built;
    bool ok=Readable(entry,12) && At<std::uint32_t>(entry,8)==count;
    auto* slots=ok ? entry+At<std::int32_t>(entry,4) : nullptr;
    ok=ok && Readable(slots,count*4);
    std::vector<std::pair<Byte*,std::uint16_t>> pending;
    for(std::size_t i=0;ok && i<count;++i) {
        auto* slot=slots+4*i;
        auto* desc=slot+At<std::int32_t>(slot,0);
        const auto original=model->sourceModes[i],split=buildingdata::BodyMode(original,true);
        ok=!(reinterpret_cast<std::uintptr_t>(desc)&1u) && Readable(desc,2);
        if(!ok)break;
        const auto value=At<std::uint16_t>(desc,0);
        ok=value==original || value==split;
        const auto want=buildingdata::PreloadMode(original,separate,phase);
        if(ok && value!=want) {
            ok=Readable(desc,2,true);
            if(ok)pending.emplace_back(desc,want);
        }
    }
    if(ok)for(const auto& change:pending)
        InterlockedExchange16(reinterpret_cast<volatile SHORT*>(change.first),static_cast<SHORT>(change.second));
    if(!ok && Cfg().debug)Log("BUILDING preload record=%u: MAPO grouping mismatch, stock registration",record);
    return separate;
}
// The decision 0x157686 made for the ctor running on this thread; 0x158797 must restore the same body mode, or the
// records' groups and the lookups' groups part again.
struct PreloadBuild { Byte* preload=nullptr; bool separate=false; };
thread_local PreloadBuild preloadBuild;
Byte* __fastcall PreloadBodyModes(Byte* preload,Byte* output) {
    preloadBuild={preload,ApplyPreloadModes(preload,BuildingModeInEffect(),buildingdata::PreloadPhase::kRecords)};
    return reinterpret_cast<Byte*(__fastcall*)(Byte*,Byte*)>(image+0x151460)(preload,output);
}
void __fastcall PreloadBuildRecords(Byte* entry,Byte* ctx) {
    reinterpret_cast<void(__fastcall*)(Byte*,Byte*)>(image+0x156e40)(entry,ctx);
    if(Readable(ctx,8)) {
        auto* preload=At<Byte*>(ctx,0);
        if(Readable(preload,0x40) && preload==preloadBuild.preload)
            ApplyPreloadModes(preload,preloadBuild.separate,buildingdata::PreloadPhase::kLayers);
    }
}
// 0x158797: the ctor registers its +0xC0 group (rdx=preload+0xC0) after 0x157B70 is done with the descriptors.
void __fastcall PreloadRegisterGroups(Byte* manager,Byte* group,unsigned char flag) {
    auto* preload=group-0xC0;
    if(preload==preloadBuild.preload) {
        ApplyPreloadModes(preload,preloadBuild.separate,buildingdata::PreloadPhase::kBuilt);
        if(Readable(preload,0x40))AirStreaming(At<unsigned>(preload,0x3c));
        preloadBuild={};
    }
    reinterpret_cast<void(__fastcall*)(Byte*,Byte*,unsigned char)>(image+0x10a830)(manager,group,flag);
}
struct ImpactBuffer {
    alignas(16) Byte gdi[0x90]{};
    alignas(16) Byte contact[0x30]{};
    Hit hit{0,0,gdi};
    explicit ImpactBuffer(const buildingnet::Break& b) {
        std::memcpy(gdi+0x20,&b.type,4);
        std::memcpy(gdi+0x30,&b.centre,12);
        Put<float>(gdi,0x3c,1);
        std::memcpy(gdi+0x40,&b.direction,12);
        Put<float>(gdi,0x50,1);
        Put<float>(gdi,0x58,b.radius);
        Put<unsigned short>(gdi,0x60,static_cast<unsigned short>(b.flags));
        // 0x197B80 selects the contact from the GDI array at stride 0x30.
        std::memcpy(contact,&b.contact,12);
        Put<float>(contact,0xc,1);
        Put<Byte*>(gdi,0x78,contact);
        Put<std::size_t>(gdi,0x80,1);Put<std::size_t>(gdi,0x88,1);
    }
};

// ---- The host's collapse state, per placement record (game thread only) ----
struct Collapse {
    std::vector<std::uint8_t> broken;    // per model link: a bearing contact an impact crushed
    std::vector<std::uint8_t> ground;    // per model anchor: still on the ground (empty: all; ApplyBuildingGroundChange)
    std::vector<std::uint8_t> reserved;  // per part: waiting in the collapse queue (it stands, but carries nothing)
    ULONGLONG fxMs[4]{},quakeMs=0;
};
struct Pending {
    unsigned record=0;
    WeakRef owner;
    buildingdata::Fragment fragment;
    ULONGLONG dueMs=0,sinceMs=0;
    Vec3 velocity{};
    std::uint64_t fall=0;   // the bands of one Schedule, `band` from the lowest (buildingdata::ReleaseBands)
    std::size_t band=0;
};
std::uint64_t falls=0;
std::unordered_map<unsigned,Collapse> collapses;
std::vector<Pending> pending;
Collapse& CollapseOf(unsigned record,const buildingdata::Model& model) {
    auto& c=collapses[record];
    if(c.broken.size()!=model.links.size())c.broken.assign(model.links.size(),0);
    if(c.reserved.size()!=model.parts.size())c.reserved.assign(model.parts.size(),0);
    if(!c.ground.empty() && c.ground.size()!=model.anchors.size())c.ground.clear();
    return c;
}
bool ShatterMode() noexcept { return Cfg().buildingCollapseMode==0; }
buildingdata::SupportRules Rules() noexcept {
    buildingdata::SupportRules r;r.sideStrength=Cfg().buildingSideStrength;
    return r;
}
// The placement (world position, yaw in radians) of an upright building; false for a tilted one.
bool Placement(Byte* object,Vec3& pos,float& yaw) {
    const auto* placement=At<const Byte*>(object,0x1c0);
    if(!Readable(placement,0x1c))return false;
    pos=At<Vec3>(placement,4);
    const auto rot=At<Vec3>(placement,0x10);
    yaw=rot.y*0.01745329252f;
    return buildingmotion::Finite(pos) && buildingmotion::Finite(rot) && std::fabs(rot.x)<=0.01f && std::fabs(rot.z)<=0.01f;
}
Vec3 V(const float (&v)[3]) {return {v[0],v[1],v[2]};}

constexpr std::size_t kRecord=0x120;
constexpr std::uint32_t kNoPart=buildingdata::AddressIndex::kNone;
// A building's part descriptors by address: the entry's table (0x1B8: +4 its offset, +8 its count), each slot's own offset.
buildingdata::AddressIndex DescriptorIndex(const Byte* slots,std::size_t count) {
    buildingdata::AddressIndex index;
    index.Reserve(count);
    for(std::size_t k=0;k<count;++k) {
        const Byte* slot=slots+k*4;
        index.Add(slot+At<int>(slot,0),static_cast<std::uint32_t>(k));
    }
    index.Close();
    return index;
}

struct Event {
    Byte* object;
    Byte* gdi;
    // The part owner and normalized ordinal for this placement; valid only inside native Damage().
    Byte* preload=nullptr;
    const buildingdata::Model* model=nullptr;
    std::size_t built=0;              // the model's parts laid out (0..built-1; a streamed prop's fallen storeys above)
    std::vector<Byte*> native;
    const Byte* records=nullptr;            // the placement's record table (stride kRecord)
    std::vector<std::uint32_t> partOf;      // ...and the part each of them is (kNoPart: none of the installed ones)
    std::vector<std::uint8_t> present;
    std::shared_ptr<const terraindig::Destruct> map;
    Vec3 velocity{};   // what an impact gives the groups it releases
    bool initialized=false,partial=false,changed=false,dirty=false,charged=false;

    // localWeapon: only a hit the plugin itself breaks parts for (a weapon's or a forced building break).
    // The binding itself does not depend on the hit: a managed building's parts are ours for every damage.
    bool Bind(bool localWeapon=true) {
        if(!initialized){initialized=true;Attach();}
        if(!model)return false;
        if(!localWeapon)return true;
        const float damage=At<float>(gdi,0x50);
        const unsigned flags=At<unsigned>(gdi,0x60);
        return damage>0 && std::isfinite(damage) && (flags&5u);
    }
    void Attach() {
        if(!BuildingModeInEffect() || !Readable(object,0x1f8) || !Readable(gdi,0x90))return;
        preload=At<Byte*>(object,0x190);
        if(!Readable(preload,0x328))return;
        map=currentMap();
        const auto found=ModelOf(map,At<unsigned>(preload,0x3c));
        const auto* candidate=found.model;
        if(!candidate || Rejected(map,candidate))return;
        built=found.built;
        if(const char* why=Match(*candidate)) {
            native.clear();present.clear();partOf.clear();
            Reject(map,candidate,At<unsigned>(preload,0x3c),why);
            return;
        }
        model=candidate;
    }
    // null when every installed part has exactly one live record of this placement; else what differs. The parts past
    // `built` are not laid out: no record, never present.
    const char* Match(const buildingdata::Model& candidate,bool forRays=false,
                      std::vector<unsigned char>* air=nullptr) {
        Byte* entry=At<Byte*>(object,0x1b8);
        if(!Readable(entry,0x1c) || At<int>(entry,8)!=static_cast<int>(built))return "descriptor count differs";
        Byte* descriptors=entry+At<int>(entry,4);
        if(!Readable(descriptors,built*4))return "descriptors unreadable";
        Byte* table=At<Byte*>(preload,0x310);
        const auto count=At<std::size_t>(preload,0x320);
        if(count>8192 || !Readable(table,count*kRecord))return "records unreadable";
        records=table;partOf.assign(count,kNoPart);
        native.assign(candidate.parts.size(),nullptr);
        present.assign(native.size(),0);
        if(air)air->assign(native.size(),0);
        const auto ordinals=DescriptorIndex(descriptors,built);
        for(std::size_t i=0;i<count;++i) {
            Byte* rec=table+i*kRecord;
            Byte* desc=At<Byte*>(rec,0x110);
            if(!desc || rec==At<Byte*>(preload,0x300))continue;
            const std::uint32_t k=ordinals.First(desc);
            if(k==kNoPart)continue;
            if(native[k])return "two records share a part";
            native[k]=rec;partOf[i]=k;
            const int index=At<int>(rec,0x118);
            Byte* group=reinterpret_cast<Byte*(__fastcall*)(Byte*,Byte*)>(image+0x1594e0)(preload,rec);
            if(!Readable(group,0x90) || index<0 || static_cast<std::size_t>(index)>=At<std::size_t>(group,0x88))
                return "a part has no draw slot";
            const Byte* draw=At<Byte*>(group,0x78)+static_cast<std::size_t>(index)*0x50;
            if(!Readable(draw,0x26))return "a part's draw slot is unreadable";
            // The draw flag is consumed next render. The native body is removed at once.
            const bool body=reinterpret_cast<bool(__fastcall*)(Byte*)>(image+0x17e7a0)(rec);
            if(candidate.VisualOnly(k) && body)return "a visual part has a body (other physics installed)";
            const bool drawn=(At<unsigned short>(draw,0x24)&1u)!=0;
            if(air)(*air)[k]=static_cast<unsigned char>((drawn ? 1 : 0)|(body ? 2 : 0));
            present[k]=forRays ? gpufx::worldgeo::LivePart(candidate.VisualOnly(k),drawn,body) :
                                 buildingmotion::PartPresent(candidate.VisualOnly(k),drawn,body);
            if(!forRays && !air && !drawn && body && Cfg().debug) {
                static unsigned reports=0;
                if(reports++<16)Log("BUILDING live collision with hidden draw record=%u part=%u",Record(),k);
            }
        }
        if(std::find(native.begin(),native.begin()+static_cast<std::ptrdiff_t>(built),nullptr)!=native.begin()+static_cast<std::ptrdiff_t>(built))
            return "a part has no record";
        return nullptr;
    }
    // The part the native record `rec` is (kNoPart: the root's, or no installed part's).
    std::uint32_t PartOf(const Byte* rec) const {
        if(!rec || rec<records || partOf.empty())return kNoPart;
        const auto offset=static_cast<std::size_t>(rec-records);
        return offset%kRecord==0 && offset/kRecord<partOf.size() ? partOf[offset/kRecord] : kNoPart;
    }
    unsigned Record() const { return At<unsigned>(preload,0x3c); }

    void Publish(std::uint32_t id,const Hit& hit) const {
        if(!buildingnet::Authoritative())return;
        buildingnet::Break change;
        change.record=Record();change.part=id;
        change.type=At<unsigned>(gdi,0x20);change.flags=At<unsigned short>(gdi,0x60);
        change.seed=At<unsigned>(object,0x1f0);change.radius=At<float>(gdi,0x58);
        std::memcpy(&change.centre,gdi+0x30,12);std::memcpy(&change.direction,gdi+0x40,12);
        change.contact=change.centre;
        if(hit.index>=0 && static_cast<std::size_t>(hit.index)<At<std::size_t>(gdi,0x88)) {
            const auto* p=At<const Byte*>(gdi,0x78)+static_cast<std::size_t>(hit.index)*0x30;
            if(Readable(p,12))std::memcpy(&change.contact,p,12);
        }
        buildingnet::Broken(change);
    }
    // The one way a managed part leaves the standing building. Our motion state forgets it; the native single-part
    // release hands its drawing and body to MapObject_CrashModel (the pre-broken _hk pieces), placed by `matrix`
    // (the building's world matrix moved with the part; null: where it was placed), hides this one visual and
    // removes only this part's collision. The building is checked for support at the end of the event.
    bool Remove(std::size_t id,Hit& hit,const float* matrix=nullptr,const buildingnet::Group* moving=nullptr) {
        if(id>=present.size() || !present[id] || model->VisualOnly(id))return false;
        // A part hit while it falls breaks where it is, not where it was placed.
        alignas(16) float moved[16];
        buildingmotion::RigidMove move;
        if(!matrix && Readable(object+0x60,64) && BuildingPartPose(object,static_cast<unsigned>(id),move)) {
            float placed[16];
            std::memcpy(placed,object+0x60,sizeof placed);
            buildingmotion::MoveMatrix(placed,move,moved);
            matrix=moved;
        }
        buildingnet::Group own;
        if(matrix && !moving && BuildingGroupState(object,static_cast<unsigned>(id),own))moving=&own;
        // How its pieces go on: with a loose group, as the group moves; blown off, by the explosion model's push for its
        // mass as well. A direct hit on a standing part (no area) alone keeps the native's small start (0x13BB20).
        const auto* world=matrix ? matrix : reinterpret_cast<const float*>(object+0x60);
        const auto& part=model->parts[id];
        const float radius=At<float>(gdi,0x58);
        buildingmotion::DebrisMotion motion{};
        if((moving || radius>0) && Readable(world,64)) {
            if(moving)motion=buildingmotion::DebrisMotion::Of(moving->centre,moving->velocity,moving->angles,moving->spin);
            if(moving && moving->sleeping)motion.velocity=motion.omega={};
            const auto burst=At<Vec3>(gdi,0x30);
            const float centre[3]={burst.x,burst.y,burst.z};
            motion=buildingblast::MotionOf({V(part.lo),V(part.hi),V(part.centre),part.mass},world,motion,burst,
                                           radius>0 ? BlastModelAirRadius(centre,radius) : 0.f);
            if(Traced())Log("BUILDING BREAK record=%u part=%zu t=%.0f r=%.2f loose=%d v=(%.2f,%.2f,%.2f) w=(%.2f,%.2f,%.2f)",Record(),id,
                            part.mass*blastfx::kPartDensity*0.001,radius,moving ? 1 : 0,motion.velocity.x,motion.velocity.y,motion.velocity.z,
                            motion.omega.x,motion.omega.y,motion.omega.z);
        }
        gpufx::rays::ObservationStamp::Revoke(Record());
        present[id]=0;changed=dirty=true;
        ForgetBuildingPart(object,static_cast<unsigned>(id));
        const buildingmotion::CrashPose pose{reinterpret_cast<const float*>(object+0x60),motion.owned ? world : matrix,V(part.centre),motion};
        {
            ScopedPointer<buildingmotion::CrashPose> scope(crashPose,pose.moved ? &pose : nullptr);
            reinterpret_cast<Release>(image+kRelease)(object,&hit,native[id],false,false);
        }
        BuildingCollisionRemoved(Record(),model->parts[id],matrix ? matrix : reinterpret_cast<const float*>(object+0x60));
        Publish(static_cast<unsigned>(id),hit);
        return true;
    }
    // Present and not moving: what a fragment may take, and what a moving group collides with.
    std::vector<std::uint8_t> Still() const {
        auto still=present;
        ExcludeMovingBuildingParts(object,still);
        return still;
    }
    // Still, and not already on its way down: what the support check counts as standing.
    std::vector<std::uint8_t> Attached() const {
        auto attached=Still();
        const auto it=collapses.find(Record());
        if(it!=collapses.end() && it->second.reserved.size()==attached.size())
            for(std::size_t k=0;k<attached.size();++k)if(it->second.reserved[k])attached[k]=0;
        return attached;
    }
    Vec3 World(const float (&local)[3]) const {
        Vec3 pos{};float yaw=0;
        Placement(object,pos,yaw);
        return pos+buildingmotion::Rotate(V(local),{0,yaw,0});
    }
    // A group's crack (0) or its release (1). The effect is at the crack: the group's lowest face under its mass centre
    // (a tipping group's: the edge it turns about), where it parts from what carried it. Its dust and plume spread on
    // the ground the building stands on (its placement's height), not in the air at the group's height.
    void Fx(int kind,const buildingdata::Fragment& f,float speed) const {
        const float big=(std::numeric_limits<float>::max)();
        float lo[3]={big,big,big},hi[3]={-big,-big,-big};
        float weight=0;
        for(auto k:f.parts) {
            const auto& p=model->parts[k];weight+=p.mass;
            for(int d=0;d<3;++d){lo[d]=(std::min)(lo[d],p.lo[d]);hi[d]=(std::max)(hi[d],p.hi[d]);}
        }
        Vec3 pos{};float yaw=0;
        if(f.parts.empty() || !Placement(object,pos,yaw))return;
        const float crack[3]={f.tips ? f.pivot[0] : f.centre[0],f.tips ? f.pivot[1] : lo[1],f.tips ? f.pivot[2] : f.centre[2]};
        BuildingCollapseFx(Record(),kind,World(crack),pos.y,weight,hi[0]-lo[0],hi[2]-lo[2],speed,yaw);
    }
    // A group lost its support: it cracks now and comes loose when due (BuildingCollapseTick). In shatter mode a
    // block that falls straight down goes storey by storey, the lowest first.
    void Schedule(const buildingdata::Fragment& fragment) {
        if(fragment.parts.empty())return;
        auto& state=CollapseOf(Record(),*model);
        const auto now=GameMs();
        const bool impact=buildingmotion::Dot(velocity,velocity)>0;
        auto bands=!fragment.tips && ShatterMode() ? buildingdata::SplitByHeight(*model,fragment,kStoreyBand) :
                                                     std::vector<buildingdata::Fragment>{fragment};
        if(bands.size()==1)bands.front()=fragment;   // keep the tipping pivot / the whole group's centre
        const std::uint32_t seed=(Record()*2654435761u)^(fragment.parts.front()*40503u);
        const float height=(std::max)(0.f,fragment.centre[1]);
        const ULONGLONG crack=impact ? ULONGLONG{150} : (std::min)(ULONGLONG{400},150+seed%151+static_cast<ULONGLONG>((std::min)(100.f,height*4.f)));
        ++falls;
        for(std::size_t b=0;b<bands.size();++b) {
            Pending p;p.fall=falls;p.band=b;p.record=Record();p.owner=ObjRef::Of(object);p.fragment=std::move(bands[b]);p.velocity=velocity;
            p.dueMs=now+crack+buildingdata::BandDelayMs(b,bands.size());p.sinceMs=p.dueMs;
            for(auto k:p.fragment.parts)state.reserved[k]=1;
            Fx(0,p.fragment,0);
            if(Traced()) {
                // y: the band's lowest point in the building's frame (pylib/building_shots.py collapse: the bands of a
                // group go lowest first)
                float low=(std::numeric_limits<float>::max)();
                for(auto k:p.fragment.parts)low=(std::min)(low,model->parts[k].lo[1]);
                Log("BUILDING CRACK record=%u parts=%zu band=%zu/%zu tips=%d due=+%llums y=%.2f",Record(),
                    p.fragment.parts.size(),b+1,bands.size(),p.fragment.tips,p.dueMs-now,low);
            }
            pending.push_back(std::move(p));
        }
    }
    // The support check of the whole building (host): every part nothing holds up any more is scheduled.
    void Settle() {
        if(!model || !dirty)return;
        dirty=false;
        if(InSession() && !buildingnet::Authoritative())return;
        auto& state=CollapseOf(Record(),*model);
        const auto lost=buildingdata::Unsupported(*model,Attached(),Rules(),state.broken,state.ground);
        for(const auto& group:lost)Schedule(group);
        if(Cfg().debug && !lost.empty())
            Log("BUILDING record=%u support check: %zu group(s) lost, remaining=%zu",Record(),lost.size(),
                static_cast<std::size_t>(std::count(present.begin(),present.end(),std::uint8_t{1})));
    }
    // A queued group comes loose now (false: no room for its debris yet, try again next frame).
    bool Loosen(Pending& p,bool force) {
        auto& f=p.fragment;
        const auto still=Still();
        const auto before=f.parts.size();
        f.parts.erase(std::remove_if(f.parts.begin(),f.parts.end(),[&](std::uint32_t k){
            return k>=still.size() || !still[k] || model->VisualOnly(k);}),f.parts.end());
        if(f.parts.empty())return true;
        if(f.parts.size()!=before) {   // a part went meanwhile: the rest's own mass centre
            double weight=0;float centre[3]{};
            for(auto k:f.parts){const auto& part=model->parts[k];weight+=part.mass;for(int d=0;d<3;++d)centre[d]+=part.mass*part.centre[d];}
            for(int d=0;d<3;++d)f.centre[d]=static_cast<float>(centre[d]/weight);
            if(!f.tips)std::copy_n(f.centre,3,f.pivot);
        }
        DetachOptions options;
        options.velocity=p.velocity;
        options.shatterSeconds=ShatterMode() ? (f.tips ? 0.9f : 0.35f) : -1.f;
        if(DetachBuildingGroup(object,*model,f,native,still,options)) {
            changed=dirty=true;
            if(!ShatterMode())Fx(1,f,0);
            if(Traced())Log("BUILDING RELEASE record=%u parts=%zu tips=%d %s",Record(),f.parts.size(),f.tips,
                               ShatterMode() ? "shatter" : "rigid");
            return true;
        }
        // It cannot move (no movable collision binding): the native breaks it where it stands.
        if(!force && !BuildingDebrisRoom(f.parts.size()))return false;
        Hit hit{0,0,gdi};
        const buildingnet::Group rest{};
        for(auto k:f.parts)Remove(k,hit,nullptr,&rest);
        Fx(1,f,0);
        if(Traced())Log("BUILDING RELEASE record=%u parts=%zu in place",Record(),f.parts.size());
        return true;
    }
    bool Standing() const { return Standing(Still()); }
    bool Standing(const std::vector<std::uint8_t>& still) const {
        for(std::size_t k=0;k<still.size();++k)if(still[k] && !model->VisualOnly(k))return true;
        return false;
    }
    // 0x1267A0's charge, once per hit: HP (+0x19C) less the damage, within [0, +0x198], for a hit with flag 0x01 or a
    // structure type (+0x1C8) in the native's mask 0x74; other hits leave it.
    void Charge() {
        if(charged)return;
        charged=true;
        const auto* type=At<const unsigned*>(object,0x1c8);
        const unsigned flags=At<unsigned short>(gdi,0x60);
        if(!buildingmotion::ChargesDurability(flags,Readable(type,4) ? *type : 0u))return;
        const float hp=At<float>(object,0x19c),amount=At<float>(gdi,0x50);
        if(!std::isfinite(amount))return;
        Put<float>(object,0x19c,(std::min)((std::max)(hp-amount,0.f),At<float>(object,0x198)));
    }
    // 0x127710 refuses every later hit at zero HP. A building the hit left standing keeps the durability of its
    // surviving mass, so the next hit is weighed again.
    void KeepDurability() {
        if(!model || At<Byte>(object,0x188) || At<float>(object,0x19c)>0)return;
        const auto still=Still();
        if(!Standing(still))return;
        float whole=0,left=0;
        for(unsigned k=0;k<present.size();++k){
            if(model->VisualOnly(k))continue;
            whole+=model->parts[k].mass;
            if(still[k])left+=model->parts[k].mass;
        }
        if(whole>0)Put<float>(object,0x19c,(std::max)(0.001f,At<float>(object,0x198)*left/whole));
    }
};
thread_local Event* firing=nullptr;
// A building's native finish on this thread, from its root's release or its whole-building job. Its own pieces are known
// once for the whole of it (the native asks piece by piece, a wreck piece a descriptor): nothing of ours comes loose or
// lands while the native finishes a building.
struct Finishing {
    Byte* object;
    Finishing* outer;
    bool read=false;
    buildingdata::AddressIndex ordinals;
    std::vector<std::uint8_t> native;   // a part: the native makes its wreck (0: only drawn, or moving as ours)
    explicit Finishing(Byte* building) noexcept;
    ~Finishing();
    Finishing(const Finishing&)=delete;
    Finishing& operator=(const Finishing&)=delete;
    void Read() {
        read=true;
        const auto* entry=At<Byte*>(object,0x1b8);
        const auto count=At<unsigned>(entry,8);
        ordinals=DescriptorIndex(entry+At<int>(entry,4),count);
        native.assign(count,1);
        ExcludeMovingBuildingParts(object,native);
        // A visual attachment can keep drawing after its last support falls.
        // Never manufacture an additional physical wreck for it during native finalization.
        const auto* model=ModelOf(currentMap ? currentMap() : nullptr,At<unsigned>(At<Byte*>(object,0x190),0x3c)).model;
        if(model)for(std::size_t k=0;k<native.size();++k)if(model->VisualOnly(k))native[k]=0;
    }
    bool Ours(const Byte* descriptor) {
        if(!read)Read();
        const auto k=ordinals.First(descriptor);
        return k!=kNoPart && !native[k];
    }
};
thread_local Finishing* finishing=nullptr;
Finishing::Finishing(Byte* building) noexcept : object(building),outer(finishing) {finishing=this;}
Finishing::~Finishing() {finishing=outer;}

// The native root job enumerates two MAPO descriptor lists. The building's own original
// meshes are already removed or represented by moving islands. Keep the root/foundation
// and secondary wreck effects, without removing those islands from a second callback.
void __fastcall AddWreckPiece(Byte* context,void* transform,Byte* descriptor,void* colour) {
    if(finishing && At<Byte*>(context,0)==finishing->object && finishing->Ours(descriptor))return;
    using Add=void(__fastcall*)(Byte*,void*,Byte*,void*);
    reinterpret_cast<Add>(image+0x1422c0)(context,transform,descriptor,colour);
}
// The foundation has no descriptor of its own. Include the placed footprint even when the native
// removes everything in a single operation (including a guest replaying a foundation change).
void RemovedFoundation(Byte* object) {
    const auto map=currentMap ? currentMap() : nullptr;
    const auto* preload=At<Byte*>(object,0x190);
    if(!Readable(preload,0x40))return;
    const auto record=At<unsigned>(preload,0x3c);
    gpufx::rays::ObservationStamp::Revoke(record);
    const auto* model=ModelOf(map,record).model;
    if(!model)return;
    buildingdata::Part bounds{};
    bool any=false;
    for(std::size_t i=0;i<model->parts.size();++i)if(!model->VisualOnly(i)) {
        const auto& part=model->parts[i];
        for(int k=0;k<3;++k) {
            bounds.lo[k]=any ? (std::min)(bounds.lo[k],part.lo[k]) : part.lo[k];
            bounds.hi[k]=any ? (std::max)(bounds.hi[k],part.hi[k]) : part.hi[k];
        }
        any=true;
    }
    if(any)BuildingCollisionRemoved(record,bounds,reinterpret_cast<const float*>(object+0x60));
}
void RootOnly(Byte* object,Byte* gdi) {
    Byte* preload=At<Byte*>(object,0x190);
    Byte* root=At<Byte*>(preload,0x300);
    if(!root || !reinterpret_cast<bool(__fastcall*)(Byte*)>(image+0x17e7a0)(root))return;
    Hit hit{};
    reinterpret_cast<FindHit>(image+0x197a20)(&hit,gdi,root);
    RemovedFoundation(object);
    Finishing scope(object);
    reinterpret_cast<Release>(image+kRelease)(object,&hit,root,true,true);
}
void FinishEvent(Event& e) {
    if(e.changed && e.model)AirDirty(e.Record());
    if(!e.changed || !e.model || At<Byte>(e.object,0x188))return;
    e.Settle();
    UpdateBuildingVisualParts(e.object,*e.model,e.native,e.present);
    // Parts waiting in the collapse queue still stand: the building is finished once they have gone too, and once its
    // detached groups have shattered or finished sinking (ShatterBuildingParts finishes the last one): the
    // native whole destruction sets +0x188, after which no part of it can go to the native pieces any more.
    if(buildingmotion::BuildingKept(e.Standing(),BuildingReleasePending(e.object)))return;
    FinishMovingBuilding(e.object,e.gdi);
    e.Publish(buildingnet::kFoundation,Hit{-1,0,e.gdi});
}

// The held hits of one building since its last HOLD line (Traced only).
struct Held { ULONGLONG ms=0;unsigned hits=0;float sum=0,most=0; };
std::unordered_map<unsigned,Held> holds;
void LogHold(unsigned record,std::size_t part,float amount,unsigned flags,float hp,float full,Byte* object,const Byte* gdi) {
    auto& h=holds[record];
    ++h.hits;h.sum+=amount;h.most=(std::max)(h.most,amount);
    const auto now=GameMs();
    if(h.ms && now-h.ms<1000)return;
    const auto* type=At<const unsigned*>(object,0x1c8);
    const unsigned category=Readable(type,4) ? *type : 0u;
    Log("BUILDING HOLD record=%u part=%zu damage=%.2f flags=0x%x hp=%.0f/%.0f class=%u effect=%u radius=%.2f charge=%d (%u hit(s) held since the last line, "
        "%.2f in all, the most %.2f)",record,part,amount,flags,hp,full,category,At<unsigned>(gdi,0x20),
        At<float>(gdi,0x58),buildingmotion::ChargesDurability(flags,category),h.hits,h.sum,h.most);
    h=Held{};h.ms=now;
}

void __fastcall DamageHook(Byte* object,Byte* damage) {
    Event e{};
    e.object=object;e.gdi=damage;
    // The local impact may also be observed on the guest. Only the host's decisions
    // may affect the managed building, whatever the damage; scripted destruction still uses its own slot.
    if(InSession() && (!buildingnet::Authoritative() || roompack::TerrainDestructRefusal(true)) && e.Bind(false))return;
    Event* outer=firing;
    firing=&e;
    reinterpret_cast<Damage>(image+kDamage)(object,damage);
    if(e.initialized) {
        FinishEvent(e);
        e.KeepDurability();
    }
    if(Traced() && At<float>(damage,0x58)>0.0f) {   // an explosion's, whatever came of it
        const Byte* p=At<Byte*>(object,0x190);
        Log("BUILDING HIT record=%u damage=%.1f flags=0x%x radius=%.2f hits=%llu managed=%s hp=%.0f/%.0f destroyed=%d changed=%d",
            Readable(p,0x40) ? At<unsigned>(p,0x3c) : 0u,At<float>(damage,0x50),At<unsigned short>(damage,0x60),At<float>(damage,0x58),
            static_cast<unsigned long long>(At<std::uint64_t>(damage,0x88)),!e.initialized ? "not asked" : e.model ? "yes" : "no",
            At<float>(object,0x19c),At<float>(object,0x198),At<Byte>(object,0x188),e.changed ? 1 : 0);
    }
    firing=outer;
}

// The native per-part release inside the body hit 0x142E70. On a managed building no part leaves by the native path
// alone: it goes through Event::Remove whatever the damage, so the support check always sees it.
void __fastcall PartHit(Byte* object,Hit* hit,Byte* part,bool cascade,bool final) {
    if(firing && firing->object==object && firing->gdi==hit->damage && firing->Bind(false)) {
        if(const std::size_t k=firing->PartOf(part);k!=kNoPart) {
            if(firing->model->VisualOnly(k))return;
            const unsigned flags=At<unsigned short>(hit->damage,0x60);
            const float amount=At<float>(hit->damage,0x50);
            const bool indep=buildingdata::Independent(firing->model->sourceModes[k]);
            const bool weapon=(flags&5u) && amount>0 && std::isfinite(amount);
            // Non-independent shell parts (e.g. hollow building roofs) require either kForceBreakBuilding (bit 2)
            // or passing the building's native durability decision, preventing weak hits from punching open a roof cap.
            // Splitting the fixed shapes must not confer the standalone ornament's ordinary-bullet break behaviour on a
            // wall that belonged to the root either.
            // The durability is the native one: this loop (0x142E70 with slot 16 true) runs instead of 0x1267A0, which
            // charges the damage to the HP before it asks 0x126EF0; a split building's hits never touch the root
            // record, so without the charge here the HP never falls and no ordinary weapon breaks a wall or a floor.
            if(!indep && !(weapon && (flags&4u))) {
                firing->Charge();
                if(!reinterpret_cast<Decision>(image+kDecision)(object,hit->damage)) {
                    // Contacts without damage (bodies brushing the wall, zero-damage hits) are held silently. Beam
                    // weapons hit every frame for a fraction of a point each (the NPCs' laser rifles, about 0.3): one
                    // line a building a second, with what was held since the last one.
                    if(Traced() && amount>0)
                        LogHold(firing->Record(),k,amount,flags,At<float>(object,0x19c),At<float>(object,0x198),object,hit->damage);
                    return;
                }
            }
            firing->Remove(k,*hit);
            return;
        }
    }
    reinterpret_cast<Release>(image+kRelease)(object,hit,part,cascade,final);
}

bool __fastcall RootDecision(Byte* object,Byte* gdi) {
    const bool original=reinterpret_cast<Decision>(image+kDecision)(object,gdi);
    if(!original || !firing || firing->object!=object || firing->gdi!=gdi || !firing->Bind())return original;
    auto& e=*firing;
    Byte* root=At<Byte*>(e.preload,0x300);
    if(!root)return original;
    Hit hit{};
    reinterpret_cast<FindHit>(image+0x197a20)(&hit,gdi,root);
    if(hit.index<0)return original;
    const Byte* placement=At<Byte*>(object,0x1c0);
    if(!Readable(placement,0x20))return original;
    const float* pos=reinterpret_cast<const float*>(placement+4);
    const float* rot=pos+3;
    // Stock upright placement yaw: x'=c*x+s*z, z'=-s*x+c*z.
    if(std::fabs(rot[0])>0.01f || std::fabs(rot[2])>0.01f)return original;
    const float* blast=reinterpret_cast<const float*>(gdi+0x30);
    const float dx=blast[0]-pos[0],dz=blast[2]-pos[2],yaw=rot[1]*0.01745329252f;
    const float c=std::cos(yaw),s=std::sin(yaw);
    const float local[3]={dx*c-dz*s,blast[1]-pos[1],dx*s+dz*c};
    const float radius=At<float>(gdi,0x58);
    if(!std::isfinite(local[0]+local[1]+local[2]+radius))return original;
    std::vector<std::size_t> struck;
    const float reach2=(std::max)(0.25f,radius*radius);
    // The explosion model: a part breaks by the reflected overpressure and impulse at it against its thickness
    // (blast_effects.h), not by lying within the stock radius.
    const bool model=BlastModelJudgesParts(gdi);
    const auto still=e.Still();
    for(std::size_t k=0;k<still.size();++k)if(still[k] && !e.model->VisualOnly(k)) {
        const auto& p=e.model->parts[k];
        float dist=0;
        for(int a=0;a<3;++a) {
            const float gap=local[a]-std::clamp(local[a],p.lo[a],p.hi[a]);
            dist+=gap*gap;
        }
        if(model ? BlastModelBreaksPart(blast,radius,std::sqrt(dist),p.lo,p.hi,p.mass) : dist<=reach2)struck.push_back(k);
    }
    // Remove the whole footprint of this one blast before assessing the surviving support.
    // A direct foundation hit may leave all upper pieces intact.
    for(auto k:struck)e.Remove(k,hit);
    e.Settle();
    const bool standing=buildingmotion::BuildingKept(e.Standing(),BuildingReleasePending(object));
    e.KeepDurability();
    e.partial=true;  // The original slot 14's all-mesh job has already been resolved above.
    if(!standing) {
        // 0x1267A0 sets +0x188 before DamageHook returns, so FinishEvent cannot start these falls later.
        UpdateBuildingVisualParts(object,*e.model,e.native,e.present);
        RootOnly(object,gdi);e.Publish(buildingnet::kFoundation,hit);
    }
    return !standing;
}

// Slot 16 (0x1432A0) picks how slot 13 (0x142E70) takes a hit: true, part by part (each struck part through 0x1432E0,
// here PartHit); false, the root path 0x1267A0 (charge the HP, 0x126EF0, then slot 14 for the whole). The native answer
// is "the hit missed the root record (Preload +0x300)", and false when there is no root at all. A generated building
// (tools/streamworld_props_buildings.py: one part a storey, no map.mapo entry name) has no root: left native, every hit
// takes the root path, nothing goes part by part until the HP is gone, and then slot 14 frees only the parts the blast
// touched (the rest vanish with the object, no CrashModel: no debris). A managed building without a root is all parts,
// so every hit goes part by part, as one off a stock building's root does.
using PartPath=bool(__fastcall*)(Byte*,Byte*);
constexpr size_t kPartPath=0x1432A0;
bool __fastcall PartPathHook(Byte* object,Byte* gdi) {
    const Byte* preload=At<Byte*>(object,0x190);
    if(Readable(preload,0x308) && !At<Byte*>(preload,0x300) && currentMap &&
       ModelOf(currentMap(),At<unsigned>(preload,0x3c)).model)return true;
    return reinterpret_cast<PartPath>(image+kPartPath)(object,gdi);
}

bool __fastcall FanoutDecision(Byte* object,Byte* gdi) {
    if((finishing && finishing->object==object) || (firing && firing->object==object && firing->gdi==gdi && firing->partial))return false;
    return reinterpret_cast<Decision>(image+kDecision)(object,gdi);
}

// The native map lookup 0x119960 walks Map's array of weak SceneObjects at +140/+150,
// locking and casting each with 0x113A70. Slot numbers may differ across machines.
// Cache only the local slot; check its record and vtable on every lock.
struct Strong {
    Byte* object=nullptr;
    Byte* control=nullptr;
    Strong()=default;
    Strong(const Strong&)=delete;
    ~Strong(){
        if(!control)return;
        auto** v=At<void**>(control,0);
        if(InterlockedDecrement(reinterpret_cast<volatile LONG*>(control+8))==0){
            reinterpret_cast<void(__fastcall*)(void*)>(v[0])(control);
            if(InterlockedDecrement(reinterpret_cast<volatile LONG*>(control+12))==0)
                reinterpret_cast<void(__fastcall*)(void*)>(v[1])(control);
        }
    }
};
bool Record(Byte* object,unsigned& value) {
    if(!Readable(object,0x198) || At<Byte*>(object,0)!=image+kTable)return false;
    const auto* preload=At<Byte*>(object,0x190);
    if(!Readable(preload,0x40))return false;
    value=At<unsigned>(preload,0x3c);return true;
}
// MapMgr's weak slots in bounded slices. Looking up an unrecognised
// building through LockBuilding's synchronous gameplay fallback would
// scan the whole city in one frame. A slot carries no native reference
// and must be locked and checked afresh before use.
void CheckObservedOwner(unsigned id,const Strong& held) noexcept;
struct RayIndex {
    const Byte* table=nullptr;
    std::size_t count=0,cursor=0;
    ULONGLONG scanned=0,lastStep=~ULONGLONG{0};
    bool reported=false;
    std::unordered_map<unsigned,std::size_t> slots;
    void Clear() noexcept {
        if(table)gpufx::rays::ObservationStamp::Reset();
        table=nullptr;count=cursor=0;scanned=0;lastStep=~ULONGLONG{0};reported=false;slots.clear();
    }
    bool Current() {
        const auto* manager=At<const Byte*>(image,0x20b2990);
        if(!Readable(manager,0x158)){Clear();return false;}
        const auto* data=At<const Byte*>(manager,0x140);
        const auto size=At<std::size_t>(manager,0x150);
        if(!data || !size || size>0x100000){Clear();return false;}
        if(data!=table || size<count)Clear();
        table=data;count=size;
        return true;
    }
    void Tick() {
        if(!ready.load() || !currentMap || !Cfg().enabled || lastStep==GameMs())return;
        const auto map=currentMap();
        if(!map || map->buildings.placements.empty() || !Current())return;
        lastStep=GameMs();
        if(cursor==count) {
            if(GetTickCount64()-scanned<1000)return;
            cursor=0;
        }
        const auto end=(std::min)(count,cursor+48);
        if(!Readable(table+cursor*16,(end-cursor)*16)){Clear();return;}
        for(;cursor<end;++cursor) {
            Strong held;
            reinterpret_cast<Strong*(__fastcall*)(Strong*,const Byte*)>(image+0x113a70)(&held,table+cursor*16);
            unsigned id=0;
            if(Record(held.object,id) && map->buildings.Find(id)) {
                const bool live=!At<Byte>(held.object,0x188);
                const auto before=slots.size();
                gpufx::worldgeo::ObserveSlot(slots,id,cursor,live);
                if(live)CheckObservedOwner(id,held);
                else if(slots.size()<before)AirDirty(id);
            }
        }
        if(cursor==count)scanned=GetTickCount64();
    }
    bool Lock(unsigned record,Strong& out) {
        auto it=slots.find(record);
        if(it==slots.end())return false;
        if(it->second>=count || !Readable(table+it->second*16,16)) {
            gpufx::rays::ObservationStamp::Revoke(record);
            slots.erase(it);return false;
        }
        reinterpret_cast<Strong*(__fastcall*)(Strong*,const Byte*)>(image+0x113a70)(&out,table+it->second*16);
        unsigned id=0;
        if(Record(out.object,id) && id==record && !At<Byte>(out.object,0x188))return true;
        slots.erase(it);AirDirty(record);return false;
    }
};
RayIndex rayIndex;
bool LockBuilding(unsigned record,Strong& out) {
    // A streamed prop is not in MapMgr+0x140: its object is streamworld_props' (already the MapObject_Base).
    if(StreamPropObject(record,out.object,out.control)) {
        unsigned id;
        if(Record(out.object,id) && id==record)return true;
        return false;   // out's destructor drops the reference
    }
    static std::unordered_map<unsigned,std::size_t> slots;
    static const Byte* lastArray=nullptr;
    static ULONGLONG scanned=0;
    const auto* map=At<Byte*>(image,0x20b2990);
    if(!Readable(map,0x158))return false;
    const auto* data=At<Byte*>(map,0x140);
    const auto count=At<std::size_t>(map,0x150);
    if(count>0x100000 || !count || !Readable(data,count*16))return false;
    const auto now=GetTickCount64();
    if(lastArray!=data || (!slots.count(record) && now-scanned>=250)) {
        lastArray=data;scanned=now;slots.clear();
        for(std::size_t i=0;i<count;++i) {
            // The map indexes weak SceneObjects, not MapObject_Base pointers. Mirror the
            // native 0x119960 lookup: take a strong reference and perform its base cast
            // before inspecting the placement. A slot can expire during scene teardown.
            Strong held;
            reinterpret_cast<Strong*(__fastcall*)(Strong*,const Byte*)>(image+0x113a70)(&held,data+i*16);
            unsigned id;
            if(Record(held.object,id))slots[id]=i;
        }
    }
    const auto slot=slots.find(record);
    if(slot==slots.end() || slot->second>=count)return false;
    reinterpret_cast<Strong*(__fastcall*)(Strong*,const Byte*)>(image+0x113a70)(&out,data+slot->second*16);
    unsigned id;
    if(Record(out.object,id) && id==record)return true;
    slots.erase(slot);return false;
}
void Quake(Vec3 pos,float weight,float speed) {
    const float scale=Cfg().buildingQuake;
    const float momentum=weight*speed;   // DSTR weight x m/s
    if(!quakeReady || !(scale>0) || !(momentum>=200.f) || !std::isfinite(momentum) || !Readable(image+kEffectGen,8))return;
    void* egu=*reinterpret_cast<void* const*>(image+kEffectGen);
    if(!egu)return;
    // Mode 1 shakes a receiver at distance d by strength - d / (radius * 800) (docs/re/building-collapse-re.md §3.2):
    // it reaches strength * radius * 800 m. Near the fall only, in the stock range of strengths (0.02-0.1).
    const float strength=std::clamp(0.02f+0.03f*(std::log10(momentum)-2.3f),0.02f,0.1f)*scale;
    const float reach=std::clamp(30.f+0.5f*std::sqrt(momentum),30.f,150.f);
    alignas(16) const float p[4]={pos.x,pos.y,pos.z,1.0f};
    reinterpret_cast<void(__fastcall*)(void*,const float*,float,float,int)>(image+kQuake)(egu,p,strength,reach/(800.f*strength),1);
}
// The queued groups of one building that are due now. A group without room for its debris yet goes back to `later`;
// the groups of a building that is gone or finished are dropped.
void LoosenDue(unsigned record,std::vector<Pending>& due,std::vector<Pending>& later,ULONGLONG now) {
    const auto known=collapses.find(record);
    if(known!=collapses.end())for(auto& p:due)for(auto k:p.fragment.parts)
        if(k<known->second.reserved.size())known->second.reserved[k]=0;
    // This local queue already knows the hit object. A stale or not-yet-indexed map slot must not
    // discard the only release of a cracked storey, nor transfer it to a replacement at the same record.
    due.erase(std::remove_if(due.begin(),due.end(),[](const Pending& p){
        return !objref::ExistsHeld(p.owner.Ref());
    }),due.end());
    if(due.empty())return;
    auto* object=due.front().owner.Obj();
    unsigned id=0;
    if(!Record(object,id) || id!=record)return;
    buildingnet::Break b;b.flags=1;b.direction={0,-1,0};
    Vec3 pos{};float yaw=0;
    if(Placement(object,pos,yaw))b.centre=b.contact=pos;
    ImpactBuffer impact(b);
    Event e{};e.object=object;e.gdi=impact.gdi;
    if(!e.Bind(false) || At<Byte>(object,0x188))return;
    auto& state=CollapseOf(record,*e.model);
    for(auto& p:due) {
        if(!p.owner.Is(object))continue;
        // The native breaks the pieces at the hit's centre: the group's own.
        const Vec3 centre=e.World(p.fragment.centre);
        std::memcpy(impact.gdi+0x30,&centre,12);std::memcpy(impact.contact,&centre,12);
        if(e.Loosen(p,now-p.sinceMs>=kDebrisWaitMs))continue;
        for(auto k:p.fragment.parts)state.reserved[k]=1;
        later.push_back(std::move(p));
    }
    FinishEvent(e);
}
}

namespace {
// MAPO part record, the same relative offsets and transform order as
// pylib/building_geometry.py descriptors / placed. The DSTR bounds must
// independently agree before any triangle is used.
bool RayDescriptor(const Byte* rec,gpufx::worldgeo::PartFrame& part,wchar_t (&name)[128]) {
    const auto* descriptor=At<const Byte*>(rec,0x110);
    if(!Readable(descriptor,0x24))return false;
    const auto pos=At<int>(descriptor,12),rotation=At<int>(descriptor,8),filename=At<int>(descriptor,0x20);
    constexpr int range=64*1024*1024;
    if(!filename || pos<=-range || pos>=range || rotation<=-range || rotation>=range ||
       filename<=-range || filename>=range || (filename&1))return false;
    if(pos) {
        if(!Readable(descriptor+pos,sizeof(part.local)))return false;
        std::memcpy(&part.local,descriptor+pos,sizeof(part.local));
    }
    if(rotation) {
        if(!Readable(descriptor+rotation,sizeof(part.attitude)))return false;
        std::memcpy(&part.attitude,descriptor+rotation,sizeof(part.attitude));
    }
    return part.Normalize() && gpufx::worldgeo::ListName(reinterpret_cast<const wchar_t*>(descriptor+filename),name);
}
// These are indices of *already* visited static slots, not new native
// requests. Retain only as many candidates as can be useful this survey.
struct ObservedCandidates {
    using Row=gpufx::worldgeo::Candidates::Row;
    static constexpr unsigned limit=gpufx::rays::kPageInstances+gpufx::worldgeo::kRootCeiling;
    std::vector<Row> rows;
    std::array<unsigned,gpufx::worldgeo::kRootCeiling> skipped{};
    unsigned skip=0,stale=0,outside=0,absent=0,seen=0;
    bool failed=false;
    void Offer(unsigned record,float d2) noexcept {
        if(failed)return;
        const Row row{d2,record};
        if(rows.size()==limit) {
            if(!(row<rows.front()))return;
            std::pop_heap(rows.begin(),rows.end());rows.back()=row;
            std::push_heap(rows.begin(),rows.end());return;
        }
        try {
            if(rows.empty())rows.reserve(limit);
            rows.push_back(row);
            if(rows.size()==limit)std::make_heap(rows.begin(),rows.end());
        } catch(...) {failed=true;}
    }
};
void AttachObserved(ObservedCandidates& extra,Vec3 eye,const std::shared_ptr<const terraindig::Destruct>& map,
                    const std::shared_ptr<const gpufx::worldgeo::Shapes>& surfaces,
                    gpufx::worldgeo::DetailPlan& detail) noexcept;
void RayBuildings(Vec3 eye,gpufx::worldgeo::Mesh& out,gpufx::worldgeo::DetailPlan& detail) {
    namespace geo=gpufx::worldgeo;
    const auto map=currentMap();
    const auto available=geo::PartBudget(out.size());
    if(!available)return;
    geo::Candidates candidates(geo::CandidateBudget(out.size()));
    ObservedCandidates extra;
    if(map && !map->buildings.placements.empty() && rayIndex.Current()) {
        for(const auto& p:map->buildings.placements) {
            const float d2=geo::Distance2(eye,V(p.pos));
            if(d2<=geo::kReach*geo::kReach && rayIndex.slots.count(p.record)) {
                candidates.Offer(p.record,d2);extra.Offer(p.record,d2);
            }
        }
    }
    geo::OfferStreamed(eye,candidates);
    candidates.Order();
    if(!candidates.count)return;
    const auto surfaces=map ? geo::BuildingMeshes(map->hash) : nullptr;
    geo::DeferredSurfaceWork::Start(surfaces);
    detail.recovered=surfaces && surfaces->HasLate();
    const auto limit=std::size_t(gpufx::rays::kMaxExtra);
    std::size_t budget=available;
    const auto before=out.size();
    unsigned exact=0,dynamic=0;
    geo::PartSurvey survey;
    struct Audit {
        unsigned visited=0,owner=0,removed=0,range=0,unknown=0,budget=0,unreadable=0,mismatch=0;
        unsigned noShapes=0,noDescriptor=0,noName=0,noMatch=0,noIndices=0;
        unsigned physicalOnly=0,finePrimary=0,fineDeferred=0,fineRejected=0;
        unsigned recovered=0,recoveryMismatch=0;
    } audit;
    for(unsigned i=0;i<candidates.count && budget && out.size()+geo::kBoxTriangles<=limit;++i) {
        ++audit.visited;
        const auto id=candidates.rows[i].record;
        extra.skipped[extra.skip++]=id;
        Strong held;
        StreamPropView streamed;
        if(map && map->buildings.Find(id)) {
            if(!rayIndex.Lock(id,held)){++audit.owner;continue;}
        } else {
            unsigned actual=0;
            if(!StreamPropObject(id,held.object,held.control) || !Record(held.object,actual) || actual!=id ||
               !StreamPropViewOf(id,streamed)){++audit.owner;continue;}
        }
        Byte* object=held.object;
        if(!Readable(object,0x1f8) || At<Byte>(object,0x188)){++audit.removed;continue;}
        Vec3 pos{};float yaw=0;
        if(!Placement(object,pos,yaw) || geo::Distance2(eye,pos)>geo::kReach*geo::kReach){++audit.range;continue;}
        const auto found=streamed.model ? Found{streamed.model,streamed.built} : ModelOf(map,id);
        if(!found.model || !found.built){++audit.unknown;continue;}
        if(found.built>budget){++audit.budget;--extra.skip;continue;}
        if(Rejected(map,found.model)){++audit.unknown;continue;}
        Event e{};e.object=object;e.preload=At<Byte*>(object,0x190);e.built=found.built;
        if(!Readable(e.preload,0x328)){++audit.unreadable;continue;}
        if(At<std::size_t>(e.preload,0x320)>budget+1){++audit.budget;--extra.skip;continue;}
        budget-=found.built;
        // Read-only match. A renderer miss must never call Reject, loosen
        // a part, change a collision binding, or affect a guest replay.
        if(e.Match(*found.model,true)){++audit.mismatch;continue;}
        auto standing=e.present;
        ExcludeMovingBuildingParts(object,standing);
        const geo::Placement transform{pos,buildingmotion::Orientation({0,yaw,0})};
        const auto source=[&](unsigned k,const buildingmotion::RigidMove* move,bool deferred) {
            const auto& src=streamed.model ? streamed.shapes : surfaces;
            const bool allowLate=!streamed.model && detail.recovered;
            if(!src || (src->names.empty() && !allowLate)){++audit.noShapes;return false;}
            geo::PartFrame frame{};wchar_t name[128]{};
            if(!RayDescriptor(e.native[k],frame,name)){++audit.noDescriptor;return false;}
            const auto it=src->names.find(name);
            const bool recovered=allowLate && it==src->names.end();
            const auto* shape=recovered ? src->Resolve(name) : it==src->names.end() ? nullptr : &it->second;
            if(!shape) {
                ++audit.noName;
                const auto indexed=src->physical.find(name);
                if(indexed!=src->physical.end() && !indexed->second.empty())++audit.physicalOnly;
                return false;
            }
            const auto expected=geo::MeshEnvelope(*src,name,frame,found.model->parts[k]);
            if(deferred) {
                if(detail.Defer(src,name,*shape,frame,expected,transform,eye)) {
                    if(recovered)++audit.recovered;
                    return true;
                }
                ++audit.noMatch;return false;
            }
            if(recovered || shape->FineOnly()) {
                const auto outcome=detail.FinePart(src,name,*shape,frame,expected,found.model->parts[k],
                                                   transform,move,eye,out,limit);
                using Result=geo::DetailPlan::FineResult;
                if(outcome==Result::rejected) {
                    if(recovered)++audit.recoveryMismatch;else ++audit.fineRejected;
                    return false;
                }
                if(recovered)++audit.recovered;
                else if(outcome==Result::deferred)++audit.fineDeferred;
                else ++audit.finePrimary;
                if(outcome==Result::primary)++exact;
                return true;
            }
            const auto begin=out.size();
            if(!geo::ExactPart(*shape,frame,expected,transform,move,eye,out,limit)) {
                ++audit.noMatch;return false;
            }
            const auto emitted=out.size()-begin;
            if(!move && emitted && shape->sourceFaces>emitted &&
               !detail.Include(src,name,*shape,frame,transform,emitted))++audit.noIndices;
            if(streamed.model)++dynamic;
            ++exact;return true;
        };
        geo::AppendBuilding(eye,transform,*found.model,e.built,e.present,standing,
            [object](unsigned k,buildingmotion::RigidMove& move){return BuildingPartPose(object,k,move);},out,limit,
            [&](unsigned k,const buildingmotion::RigidMove* move){return source(k,move,false);},
            [&](unsigned k){return source(k,nullptr,true);},&survey);
    }
    AttachObserved(extra,eye,map,surfaces,detail);
    if(Cfg().debug) {
        static ULONGLONG lastSource=0;
        const auto now=GameMs();
        if(!lastSource || now<lastSource || now-lastSource>=5000) {
            lastSource=now;
            if(detail.recovered) {
                const auto& late=*surfaces->late;
                Log("GPUFX DXR decode primary=%zu recovered=%zu rejected=%zu limited=%zu vertices=%zu indices=%zu matched=%u mismatch=%u",
                    surfaces->names.size(),late.names.size(),late.rejected,late.limited,late.vertices,late.indices,
                    audit.recovered,audit.recoveryMismatch);
            }
            Log("GPUFX DXR source offered=%u selected=%u visited=%u owner=%u removed=%u range=%u unknown=%u budget=%u unreadable=%u mismatch=%u partLimit=%u used=%zu extraSeen=%u extraAbsent=%u extraStale=%u extraRange=%u extraReady=%zu",
                candidates.offered,candidates.count,audit.visited,audit.owner,audit.removed,audit.range,
                audit.unknown,audit.budget,audit.unreadable,audit.mismatch,available,available-budget,
                extra.seen,extra.absent,extra.stale,extra.outside,detail.observed.size());
            Log("GPUFX DXR parts matched=%u absent=%u visual=%u missingPose=%u exact=%u empty=%u proxy=%u noProxy=%u overflow=%u moving=%u deferred=%u deferredFaces=%zu noShapes=%u noDescriptor=%u noName=%u noMatch=%u noIndices=%u physicalOnly=%u finePrimary=%u fineDeferred=%u fineRejected=%u",
                survey.matched,survey.absent,survey.visual,survey.missingPose,survey.exact,survey.empty,
                survey.proxy,survey.noProxy,survey.overflow,survey.moving,survey.deferred,detail.deferredFaces,
                audit.noShapes,audit.noDescriptor,audit.noName,audit.noMatch,audit.noIndices,
                audit.physicalOnly,audit.finePrimary,audit.fineDeferred,audit.fineRejected);
        }
    }
    if(Cfg().debug && dynamic) {
        static ULONGLONG last=0;
        const auto now=GameMs();
        if(!last || now<last || now-last>=5000) {
            last=now;
            Log("GPUFX DXR streamed candidates=%u verified_mdb=%u",candidates.count,dynamic);
        }
    }
    if(Cfg().debug && (surfaces || dynamic) && !rayIndex.reported && out.size()>before) {
        Log("GPUFX DXR buildings: %u candidates, %zu parts checked, %u MDB matches, %zu triangles",
            candidates.count,available-budget,exact,out.size()-before);
        rayIndex.reported=true;
    }
}
}

namespace {
gpufx::worldgeo::PoseSelection rayPoseSelection; // sole simulation writer, copied values only
struct PoseCandidate {
    const unsigned char* object=nullptr;
    Vec3 root{};
    float d2=0;
    unsigned order=0;
    bool operator<(const PoseCandidate& b) const noexcept {
        return d2!=b.d2 ? d2<b.d2 : order<b.order;
    }
};

struct PoseReadStats {
    unsigned player=0,expired=0,dead=0,eye=0,outside=0,invalid=0;
    unsigned scanned=0,represented=0,outerScanned=0,coreScanned=0;
    unsigned noModels=0,badSkeleton=0,hidden=0,badPose=0,faults=0,partial=0;
};

// StreamWorldBodies is a game-thread observation, not an ownership token.
// Check the current System reference before touching any object. Read the
// current local position, not the previous tick's world position.
bool RayCandidate(const unsigned char* o,Vec3 eye,PoseCandidate& candidate,PoseReadStats& stats) noexcept {
    const auto* control=o ? stepobj::ControlOf(o) : nullptr;
    if(!control){++stats.expired;return false;}
    __try {
        if(At<std::int32_t>(control,stepobj::kCtrlUses)<=0 || At<const void*>(o,kSelfCtrl)!=control ||
           (o[stepobj::kObjectFlags]&stepobj::kRemoved)){++stats.expired;return false;}
        if(o[kDead]){++stats.dead;return false;}
        candidate.root=gpufx::worldgeo::Point(reinterpret_cast<const float*>(o+kPosition));
        candidate.d2=gpufx::worldgeo::Distance2(candidate.root,eye);
        if(!std::isfinite(candidate.d2)){++stats.invalid;return false;}
        if(candidate.d2<2.25f){++stats.eye;return false;}
        if(candidate.d2>gpufx::worldgeo::kReach*gpufx::worldgeo::kReach){++stats.outside;return false;}
        candidate.object=o;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){++stats.invalid;return false;}
}

// The native AnimationModel and bounded bone contracts are shared with
// the render pose pass and room preview (0x11005E0). Never keep a game
// pointer past this call and never modify, pose, or wake the model.
void RayBones(const PoseCandidate& item,Vec3 eye,gpufx::worldgeo::PoseSelection& out,
              gpufx::worldgeo::ActorScanBudget& budget,PoseReadStats& stats) noexcept {
    namespace geo=gpufx::worldgeo;
    __try {
        const void* models[geo::kActorModelSlots]{};
        const auto count=thermal::EnemyModelsLive(item.object,models,std::size(models));
        if(!count){++stats.noModels;return;}
        const auto kind=thermal::SignatureLive(item.object);
        const unsigned material=kind==thermal::Signature::organic ? 0u :
            kind==thermal::Signature::machinery ? 1u : kind==thermal::Signature::insect ? 2u : 3u;
        for(std::size_t m=0;m<count;++m) {
            const auto* skeleton=static_cast<const unsigned char*>(models[m])+0xA0;
            const auto* bones=At<const unsigned char*>(skeleton,0x10);
            const auto n=At<std::uint64_t>(skeleton,0x20);
            if(!bones || !n || n>4096){++stats.badSkeleton;continue;}
            unsigned i=0;
            while(i<n) {
                const auto take=budget.Take(static_cast<unsigned>(n)-i,out.Valid());
                if(!take){++stats.partial;return;}
                const auto pass=budget.extended ? geo::ActorPass::supplement : geo::ActorPass::primary;
                const auto end=i+take;
                for(;i<end;++i) {
                    const auto* bone=bones+std::size_t(i)*0x110;
                    if(!bone[9] || At<unsigned>(bone,0xC)!=i){++stats.hidden;continue;}
                    if(!out.Bone(eye,item.root,material,reinterpret_cast<const float*>(bone+0xB0),
                            reinterpret_cast<const float*>(bone+0xF0),reinterpret_cast<const float*>(bone+0x100),pass))
                        ++stats.badPose;
                }
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){++stats.faults;return;}
}
} // namespace

void gpufx::worldgeo::CollectActors(const float* position,Actors& result) {
    result.clear();result.requested=result.priority=0;
    if(!position || !image || !stepobj::Period())return;
    const auto eye=Point(position);
    const auto& bodies=StreamWorldBodies();
    if(bodies.empty() || !Finite(eye))return;
    PoseReadStats stats;
    ActorFrontier<PoseCandidate> frontier;
    for(const auto& b:bodies) {
        if(b.player){++stats.player;continue;}
        PoseCandidate c{};
        if(RayCandidate(b.object,eye,c,stats))frontier.Offer(c,bodies.size());
    }
    frontier.Order();
    auto& selection=rayPoseSelection;
    selection.Clear();
    ActorScanBudget budget;
    const auto inspect=[&](const PoseCandidate& c,bool legacy) {
        const auto before=selection.Valid();
        if(!budget.BeginRoot(legacy,before))return false;
        ++stats.scanned;
        if(!budget.extended)++stats.coreScanned;
        if(!NearActor(c.d2))++stats.outerScanned;
        RayBones(c,eye,selection,budget,stats);
        selection.FinishActor();
        if(selection.Valid()>before)++stats.represented;
        return true;
    };
    for(unsigned i=0;i<frontier.count;++i)if(!inspect(frontier.first[i],true))break;
    for(const auto& candidate:frontier.pending)if(!inspect(candidate,false))break;
    selection.Publish(result);
    if(Cfg().debug) {
        static ULONGLONG last=0;
        const auto now=GameMs();
        if(!last || now<last || now-last>=5000) {
            last=now;
            const auto total=frontier.nearCount+frontier.outerCount;
            Log("GPUFX DXR actors candidates=%u scanned=%u represented=%u bones=%u valid=%u instances=%zu supplements=%u tail=%zu lost=%zu",
                total,stats.scanned,stats.represented,budget.Inspected(),selection.Valid(),result.size(),
                result.priority-selection.count,result.size()-result.priority,selection.Valid()-result.size());
            Log("GPUFX DXR coverage bodies=%zu player=%u expired=%u dead=%u invalid=%u self=%u outside650=%u near420=%u outer=%u coreScanned=%u outerScanned=%u unscanned=%u unstaged=%u noModels=%u badSkeleton=%u hidden=%u badPose=%u faults=%u partial=%u coreRead=%u extraRead=%u extraMeta=%u coreValid=%u extraNear=%u extraOuter=%u",
                bodies.size(),stats.player,stats.expired,stats.dead,stats.invalid,stats.eye,stats.outside,
                frontier.nearCount,frontier.outerCount,stats.coreScanned,stats.outerScanned,total-stats.scanned,
                frontier.dropped,stats.noModels,stats.badSkeleton,stats.hidden,stats.badPose,stats.faults,stats.partial,
                budget.primary,budget.extra,budget.metadata,selection.seen,selection.extended-selection.outer,selection.outer);
        }
    }
}

void gpufx::worldgeo::Append(const float* eye,const std::shared_ptr<Mesh>& base,Details& details) noexcept {
    if(!base || !eye || !Finite(Point(eye)) || base->size()>=rays::kMaxExtra || !image) {
        details.reset();return;
    }
    auto& out=*base;
    const auto before=out.size();
    try {
        DetailPlan plan;
        AppendStreamTerrain(Point(eye),out);
        AppendTerrain(Point(eye),out,out.size()+NativeGroundBudget(out.size()));
        if(ready.load() && currentMap && BuildingModeInEffect())RayBuildings(Point(eye),out,plan);
        Refine(base,std::move(plan),details,DetailWork::Start);
        if(details && Cfg().debug && details->ready.load(std::memory_order_acquire) && details->resolved) {
            static ULONGLONG last=0;
            const auto now=GameMs();
            if(!last || now<last || now-last>=5000) {
                last=now;
                const auto& layer=details->resolved->layer;
                const auto appended=details->resolved->size()-details->baseCount;
                const auto paged=layer ? layer->triangles : 0u;
                const auto requested=details->plan->Requested()+(layer ? layer->observedFaces : 0u);
                if(layer && layer->guard)
                    Log("GPUFX DXR observed roots=%u parts=%u faces=%u admitted=%u current=%u",
                        layer->observedRoots,layer->observedParts,layer->observedFaces,layer->observedAdded,
                        layer->guard->Current(GetTickCount64()) ? 1u : 0u);
                Log("GPUFX DXR indexed parts=%zu base=%zu appended=%zu requested=%zu paged=%u unique=%u pages=%zu instances=%u confirmed=%u reusedPoses=%u reusedFaces=%u unplaced=%zu sharedPages=%u sharedFaces=%u",
                    details->plan->parts.size(),details->baseCount,appended,requested,paged,layer ? layer->unique : 0u,
                    layer ? layer->pages.size() : 0u,layer ? layer->instances : 0u,
                    details->resolved->confirmed.count.load(std::memory_order_relaxed),
                    layer ? layer->reusedPoses : 0u,layer ? layer->reusedFaces : 0u,
                    requested-(std::min)(requested,appended+paged),
                    layer ? layer->sharedPages : 0u,layer ? layer->sharedFaces : 0u);
                if(layer && layer->extra) {
                    const auto& extra=*layer->extra;
                    const auto& scene=*details->resolved;
                    const auto prior=scene.confirmed.count.load(std::memory_order_relaxed);
                    const auto confirmed=scene.extendedConfirmed.count.load(std::memory_order_relaxed);
                    Log("GPUFX DXR residency requested=%zu primary=%zu planned=%u references=%zu poses=%u unique=%u pages=%zu slots=%u gpuBytes=%u status=%u confirmed=%u remaining=%zu banks=%u tlas=%u placed=%u invalidated=%u uploads=%u submits=%u",
                        requested,appended+prior,extra.triangles,extra.references.size(),extra.instances,extra.unique,extra.pages.size(),
                        scene.extendedSlots.count.load(std::memory_order_relaxed),scene.extendedBytes.count.load(std::memory_order_relaxed),
                        scene.extendedStatus.count.load(std::memory_order_relaxed),confirmed,
                        requested-(std::min)(requested,appended+prior+confirmed),
                        scene.bankCount.count.load(std::memory_order_relaxed),scene.treeEntries.count.load(std::memory_order_relaxed),
                        scene.placedExtra.count.load(std::memory_order_relaxed),scene.invalidExtra.count.load(std::memory_order_relaxed),
                        scene.pageWrites.count.load(std::memory_order_relaxed),scene.submissions.count.load(std::memory_order_relaxed));
                }
            }
        }
    } catch(...) {
        // Preserve the caller's already completed close-range survey.
        details.reset();out.resize(before);
    }
}

#include "building_airflow_runtime.inc"

namespace {
void CheckObservedOwner(unsigned id,const Strong& held) noexcept {
    const auto it=airState.slots.find(id);
    if(it==airState.slots.end())return;
    auto& slot=it->second;
    if(!slot.rayOwner || !slot.data || slot.data->streamed)return;
    // Record covered the preloader. Also verify the part registration:
    // the same object and control can own a replacement model array.
    if(slot.binding[0]!=held.control || slot.binding[1]!=held.object ||
       slot.binding[2]!=At<const Byte*>(held.object,0x190) ||
       !Readable(held.object+0x1c0,sizeof(void*)) || slot.binding[3]!=At<const Byte*>(held.object,0x1c0)) {
        gpufx::rays::ObservationStamp::Revoke(id);
        slot.rayOwner.reset();return;
    }
    const auto now=GetTickCount64();
    if(slot.rayOwner->Current(now))slot.rayOwner->Confirm(now,false);
}
void AttachObserved(ObservedCandidates& extra,Vec3 eye,const std::shared_ptr<const terraindig::Destruct>& map,
                    const std::shared_ptr<const gpufx::worldgeo::Shapes>& surfaces,
                    gpufx::worldgeo::DetailPlan& detail) noexcept {
    namespace geo=gpufx::worldgeo;
    if(extra.rows.empty() || extra.failed || !map || !surfaces || map!=airState.map ||
       surfaces!=airState.models || surfaces->stamp!=map->hash)return;
    try {
        std::sort(extra.rows.begin(),extra.rows.end());
        auto end=extra.skipped.begin()+extra.skip;
        std::sort(extra.skipped.begin(),end);
        std::unique_lock<std::mutex> guard(rejectLock,std::try_to_lock);
        if(!guard.owns_lock())return;
        const auto now=GetTickCount64();
        detail.observedAt=now;detail.observer=eye;detail.observedModels=surfaces;
        for(const auto& candidate:extra.rows) {
            if(detail.observed.size()>=gpufx::rays::kPageInstances)break;
            const auto record=candidate.record;
            if(std::binary_search(extra.skipped.begin(),end,record))continue;
            ++extra.seen;
            const auto it=airState.slots.find(record);
            if(it==airState.slots.end() || !it->second.data){++extra.absent;continue;}
            const auto& slot=it->second;
            const auto* model=map->buildings.Find(record);
            if(!model || (rejectedMap==map && rejectedModels.count(model)) || slot.binding[4]!=model ||
               !slot.rayOwner || !slot.rayOwner->Admit(now) || slot.data->streamed ||
               slot.data->id!=std::uint64_t(record)+1 || slot.data->present.size()!=model->parts.size()) {
                ++extra.stale;continue;
            }
            auto placement=slot.data->world;
            placement.offset=placement.offset+airState.shift;
            if(!(geo::Distance2(eye,placement.offset)<=geo::kReach*geo::kReach)){++extra.outside;continue;}
            detail.observed.push_back({slot.data,slot.rayOwner,placement});
        }
    } catch(...) {detail.observed.clear();}
}
}

bool BuildingModeInEffect() noexcept {
    return !InSession() || OnlineHostOnly() ? Cfg().terrainDestruction : HostBuildingPhysicsEnabled();
}
bool BuildingHooksReady() noexcept { return ready.load(); }
bool BuildingShatterMode() noexcept { return ShatterMode(); }
std::size_t BuildingModelParts(std::uint64_t id) noexcept {
    if(id>>63)return StreamPropStoreys(id&~kStreamedBuilding);
    if(!id || id>0x100000000ull)return 0;
    const auto map=currentMap ? currentMap() : nullptr;
    const auto* model=map ? map->buildings.Find(static_cast<std::uint32_t>(id-1)) : nullptr;
    return model ? model->parts.size() : 0;
}
std::uint64_t BuildingId(std::uint32_t record) noexcept {
    StreamPropBuilding b;
    if(StreamPropBuildingOf(record,b))return kStreamedBuilding|b.id;
    return std::uint64_t{record}+1;
}
bool BuildingRecord(std::uint64_t id,std::uint32_t& record) noexcept {
    if(id>>63)return StreamPropRecordOf(id&~kStreamedBuilding,record);
    if(!id || id>0x100000000ull)return false;
    record=static_cast<std::uint32_t>(id-1);
    return true;
}
void TraceBuildingCollapse(bool on) noexcept { traced.store(on,std::memory_order_relaxed);if(!on)watched.clear(); }
bool BuildingCollapseTraced() noexcept { return traced.load(std::memory_order_relaxed); }
std::size_t BuildingCollapseStates() noexcept { return collapses.size(); }

void BuildingRecordGone(std::uint32_t record) noexcept {
    airState.Forget(record);
    AirDirty(record);
    collapses.erase(record);
    holds.erase(record);
    BuildingWreckGone(record);
    pending.erase(std::remove_if(pending.begin(),pending.end(),[&](const Pending& p){return p.record==record;}),pending.end());
}

void FinishMovingBuilding(Byte* object,Byte* gdi) noexcept {
    if(At<Byte>(object,0x188))return;
    RootOnly(object,gdi);
    {
        Finishing scope(object);
        reinterpret_cast<void(__fastcall*)(Byte*,int,Byte*)>(image+0x125a30)(object,0,gdi);
    }
    Put<float>(object,0x19c,0);
    reinterpret_cast<void(__fastcall*)(Byte*,int,bool)>(image+0xec160)(At<Byte*>(image,0x20b2ab8),
                                                                       At<int>(object,0x1a8),true);
}

bool BuildingStruck(Byte* object,std::uint32_t ordinal,Vec3 point,Vec3 direction,float weight,float speed) noexcept {
    if(InSession() && (!buildingnet::Authoritative() || roompack::TerrainDestructRefusal(true)))return false;
    buildingnet::Break b;b.centre=b.contact=point;b.direction=direction;b.flags=1;
    ImpactBuffer impact(b);
    Event e{};e.object=object;e.gdi=impact.gdi;
    if(!e.Bind(false) || ordinal>=e.present.size() || e.model->VisualOnly(ordinal))return false;
    const auto attached=e.Attached();
    if(!attached[ordinal])return false;   // gone, moving or already on its way down
    auto& state=CollapseOf(e.Record(),*e.model);
    // m*g + J/tau as a weight: J = m*v acting over kImpactSeconds.
    const double load=static_cast<double>(weight)*(1.0+speed/(kGravity*kImpactSeconds));
    const auto result=buildingdata::ImpactLoad(*e.model,attached,state.broken,state.ground,ordinal,load,
                                               Cfg().buildingBearingStrength,Cfg().buildingCrushRatio);
    if(result.crush) {
        const buildingnet::Group rest{};
        e.Remove(ordinal,impact.hit,nullptr,&rest);
    } else if(!result.broken.empty()) {
        for(auto k:result.broken)state.broken[k]=1;
        // What gives way moves on with the shared momentum of the falling group and what it carried.
        const double carried=buildingdata::CarriedWeight(*e.model,attached,state.broken,state.ground)[ordinal];
        const float share=static_cast<float>(weight/(weight+(std::max)(carried,1e-3)));
        const float len=std::sqrt(buildingmotion::Dot(direction,direction));
        if(len>1e-4f)e.velocity=direction*(speed*share/len);
        e.changed=e.dirty=true;
    } else return false;
    if(Cfg().debug)Log("BUILDING STRUCK record=%u part=%u load=%.0f %s",e.Record(),ordinal,load,
                       result.crush ? "crushed" : "bearing gave way");
    FinishEvent(e);
    return true;
}

bool ShatterBuildingParts(Byte* object,const std::vector<std::uint32_t>& parts,float weight,float speed,float ground,bool retired) noexcept {
    // A fully submerged part still needs the native draw/collision release. Flag 8 requests no physical debris.
    buildingnet::Break b;b.flags=retired ? 8u : 1u;b.direction={0,-1,0};
    ImpactBuffer impact(b);
    Event e{};e.object=object;e.gdi=impact.gdi;
    if(!e.Bind(false) || At<Byte>(object,0x188))return false;
    const auto* world=reinterpret_cast<const float*>(object+0x60);
    if(!Readable(world,64))return false;
    float matrix[16];
    std::memcpy(matrix,world,sizeof matrix);
    // The guests break the same group at the pose it has here now (ReplayBuildingShatter).
    buildingnet::Group pose;
    const bool havePose=!retired && !parts.empty() && BuildingGroupState(object,parts.front(),pose);
    const bool online=buildingnet::Authoritative() && havePose;
    const auto seed=At<unsigned>(object,0x1f0);
    Vec3 low{0,(std::numeric_limits<float>::max)(),0},sum{};
    std::size_t done=0;
    for(auto k:parts) {
        buildingmotion::RigidMove move;
        if(k>=e.present.size() || !e.present[k] || !BuildingPartPose(object,k,move))continue;
        alignas(16) float moved[16];
        buildingmotion::MoveMatrix(matrix,move,moved);
        // The native scatters the pieces about the hit's centre (0x12C80C: InitParam +0x80): the part's centre now.
        const Vec3 centre=move.Point(e.World(e.model->parts[k].centre));
        std::memcpy(impact.gdi+0x30,&centre,12);std::memcpy(impact.contact,&centre,12);
        if(!e.Remove(k,impact.hit,moved,havePose || retired ? &pose : nullptr))continue;
        ++done;sum=sum+centre;
        if(centre.y<low.y)low=centre;
    }
    if(!done) {
        // Nothing went. A remaining rigid group is still released by SinkResting after it comes to rest.
        if(Cfg().debug)Log("BUILDING SHATTER record=%u parts=0/%zu: none could go, it falls on rigid",e.Record(),parts.size());
        e.changed=true;
        FinishEvent(e);
        return false;
    }
    // The normal break journal already records each retired part, including for a late join.
    // Do not request another burst of visible fragments, sounds or impact effects on the peers.
    if(retired){FinishEvent(e);return true;}
    if(online)buildingnet::Shattered(pose,seed);
    Vec3 pos{};float yaw=0;
    Placement(object,pos,yaw);
    const Vec3 at=sum*(1.f/static_cast<float>(done));
    // The pieces burst from the group's lowest part; the dust spreads on the floor under the island (`ground`).
    const float floor=std::isfinite(ground) ? (std::min)(ground,low.y) : pos.y;
    BuildingCollapseFx(e.Record(),1,{at.x,low.y,at.z},floor,weight,4.f,4.f,speed,yaw);
    if(Cfg().debug)Log("BUILDING SHATTER record=%u parts=%zu/%zu speed=%.1f",e.Record(),done,parts.size(),speed);
    FinishEvent(e);
    return true;
}
bool ReplayBuildingShatter(const buildingnet::Group& pose,std::uint32_t seed,std::vector<std::uint32_t>& removed) noexcept {
    removed.clear();
    Strong ref;
    if(!LockBuilding(pose.record,ref) || At<Byte>(ref.object,0x188))return false;
    const auto found=ModelOf(currentMap ? currentMap() : nullptr,pose.record);
    if(!found.model)return false;
    buildingnet::Group here=pose;   // only the parts laid out here (a streamed prop's fallen storeys are not)
    here.parts.erase(std::remove_if(here.parts.begin(),here.parts.end(),[&](std::uint32_t k){return k>=found.built;}),here.parts.end());
    if(!here.parts.empty())gpufx::rays::ObservationStamp::Revoke(pose.record);
    if(here.parts.empty() || !ApplyBuildingPose(here,ref.object,*found.model,found.built,true))return false;
    buildingnet::Break b;b.flags=1;b.direction={0,-1,0};
    ImpactBuffer impact(b);
    Event e{};e.object=ref.object;e.gdi=impact.gdi;
    if(!e.Bind(false))return false;
    Put<unsigned>(ref.object,0x1f0,seed);
    for(auto k:pose.parts) {
        buildingmotion::RigidMove move;
        if(k>=e.present.size() || !e.present[k] || e.model->VisualOnly(k) || !BuildingPartPose(ref.object,k,move))continue;
        // As the host's: the pieces scatter about the part's centre now; Remove places them by the part's move.
        const Vec3 centre=move.Point(e.World(e.model->parts[k].centre));
        std::memcpy(impact.gdi+0x30,&centre,12);std::memcpy(impact.contact,&centre,12);
        if(e.Remove(k,impact.hit,nullptr,&pose))removed.push_back(k);
    }
    if(Cfg().debug)Log("BUILDING SHATTER replay record=%u parts=%zu/%zu",pose.record,removed.size(),pose.parts.size());
    return !removed.empty();
}

bool BuildingDebrisRoom(std::size_t parts) noexcept {
    static ULONGLONG frame=0;
    static std::size_t handed=0;
    const auto now=GameMs();
    if(now!=frame){frame=now;handed=0;}
    if(!Readable(image+kDebrisPieces,4) || !Readable(image+kDebrisLoad,4))return false;
    // Read only: the native's own constructor and destructor keep the count (§2.5).
    const int pieces=At<int>(image,kDebrisPieces);
    const float load=At<float>(image,kDebrisLoad);
    const int budget=Cfg().buildingDebrisBudget;
    if(budget>0 && pieces>=budget)return false;
    if(std::isfinite(load) && load>kDebrisLoadLimit)return false;
    if(handed && handed+parts>kPartsPerFrame)return false;
    handed+=parts;
    return true;
}

namespace {
// False: rate-limited (or not an effect), nothing played.
bool PlayCollapseFx(std::uint32_t record,int kind,Vec3 pos,float ground,float weight,float footX,float footZ,float speed,
                    float yaw) {
    if(kind<0 || kind>3 || !buildingmotion::Finite(pos) || !std::isfinite(ground))return false;
    auto& state=collapses[record];
    const auto now=GameMs();
    // At most one effect of a kind per building every 120 ms: a storey of parts is one dust cloud, not twenty.
    if(state.fxMs[kind] && now-state.fxMs[kind]<120)return false;
    state.fxMs[kind]=now;
    gpufx::CollapseEvent fx{};
    fx.pos[0]=pos.x;fx.pos[1]=pos.y;fx.pos[2]=pos.z;fx.ground=ground;
    fx.kind=static_cast<gpufx::CollapseKind>(kind);
    fx.mass=(std::max)(1.f,weight*kWeightKg);
    fx.footprint[0]=footX;fx.footprint[1]=footZ;
    fx.speed=speed;fx.yaw=yaw;
    gpufx::QueueCollapse(fx);
    if(Traced())Log("BUILDING FX record=%u kind=%d at=(%.1f,%.1f,%.1f) mass=%.0f speed=%.1f",record,kind,pos.x,pos.y,pos.z,fx.mass,speed);
    // A hard landing shakes the ground near it, every 0.25 s at most for one building.
    if(kind==2 && (!state.quakeMs || now-state.quakeMs>=250) && weight*speed>=200.f) {
        state.quakeMs=now;
        Quake(pos,weight,speed);
    }
    return true;
}
}
void BuildingCollapseFx(std::uint32_t record,int kind,Vec3 pos,float ground,float weight,float footX,float footZ,
                        float speed,float yaw) noexcept {
    if(InSession() && !buildingnet::Authoritative())return;   // a guest plays the host's (ReplayBuildingCollapseFx)
    if(!PlayCollapseFx(record,kind,pos,ground,weight,footX,footZ,speed,yaw))return;
    buildingnet::Fx fx;
    fx.record=record;fx.kind=static_cast<std::uint32_t>(kind);fx.pos=pos;fx.ground=ground;fx.weight=weight;
    fx.footX=footX;fx.footZ=footZ;fx.speed=speed;fx.yaw=yaw;
    buildingnet::Effect(fx);
}
void ReplayBuildingCollapseFx(const buildingnet::Fx& f) noexcept {
    PlayCollapseFx(f.record,static_cast<int>(f.kind),f.pos,f.ground,f.weight,f.footX,f.footZ,f.speed,f.yaw);
}

void BuildingCollapseTick() noexcept {
    TraceDebris();
    try {rayIndex.Tick();} catch(...) {rayIndex.Clear();}
    if(pending.empty())return;
    if(InSession() && !buildingnet::Authoritative()) {   // the room's host decides from now on
        pending.clear();
        for(auto& c:collapses)std::fill(c.second.reserved.begin(),c.second.reserved.end(),std::uint8_t{0});
        return;
    }
    const auto now=GameMs();
    std::vector<buildingdata::QueuedBand> queued;
    for(const auto& p:pending)queued.push_back({p.fall,p.dueMs,p.band});
    std::vector<std::size_t> release;
    buildingdata::ReleaseBands(queued,now,release);
    std::vector<Pending> due,later;
    for(std::size_t k=0,next=0;k<pending.size();++k) {
        const bool mine=next<release.size() && release[next]==k;
        next+=mine ? 1 : 0;
        (mine ? due : later).push_back(std::move(pending[k]));
    }
    pending.clear();
    std::stable_sort(due.begin(),due.end(),[](const Pending& a,const Pending& b){return a.record<b.record;});
    for(std::size_t at=0;at<due.size();) {
        std::size_t end=at;
        while(end<due.size() && due[end].record==due[at].record)++end;
        std::vector<Pending> mine(std::make_move_iterator(due.begin()+static_cast<std::ptrdiff_t>(at)),
                                  std::make_move_iterator(due.begin()+static_cast<std::ptrdiff_t>(end)));
        const unsigned record=mine.front().record;
        LoosenDue(record,mine,later,now);
        at=end;
    }
    // Groups scheduled while these came loose (the next floor's support check) are already in `pending`.
    for(auto& p:later)pending.push_back(std::move(p));
}
void ResetBuildingCollapse() noexcept {
    rayPoseSelection.Release();
    rayIndex.Clear();
    ClearAirBuildings();
    {
        std::lock_guard<std::mutex> lock(debrisLock);
        debris.Clear();
    }
    watched.clear();
    pending.clear();
    collapses.clear();
    holds.clear();
}

namespace {
// The native forced destruction of the whole building (the host passed its root decision, or a guest gives up on it).
// Slot 15 is the native forced-destruction path used by 0x11E880: it runs the MAP's linked objects and final fanout.
void DestroyWhole(Byte* object,ImpactBuffer& impact,unsigned flags) {
    RemovedFoundation(object);
    Put<unsigned short>(impact.gdi,0x60,static_cast<unsigned short>(flags|4));
    {
        Finishing scope(object);
        reinterpret_cast<void(__fastcall*)(Byte*,int,Byte*)>(image+0x125a30)(object,0,impact.gdi);
    }
    Put<float>(object,0x19c,0);
    reinterpret_cast<void(__fastcall*)(Byte*,int,bool)>(image+0xec160)(At<Byte*>(image,0x20b2ab8),At<int>(object,0x1a8),true);
}
}
buildingnet::Replay BuildingReplayStatus(std::uint32_t record) noexcept {
    Strong ref;
    if(!LockBuilding(record,ref))return buildingnet::Replay::waiting;
    if(At<Byte>(ref.object,0x188))return buildingnet::Replay::finished;
    buildingnet::Break b;
    ImpactBuffer impact(b);
    Event e{};e.object=ref.object;e.gdi=impact.gdi;
    return e.Bind(false) ? buildingnet::Replay::live : buildingnet::Replay::unmanaged;
}
void AbandonBuildingReplay(std::uint32_t record) noexcept {
    Strong ref;
    if(!LockBuilding(record,ref) || At<Byte>(ref.object,0x188))return;
    // Nothing of it stays ours: the parts shown moving go back to their bodies' own state and the native takes all.
    if(auto* entry=At<Byte*>(ref.object,0x1b8);Readable(entry,12)) {
        const auto count=At<unsigned>(entry,8);
        for(unsigned k=0;k<count && k<buildingnet::kMaxParts;++k)ForgetBuildingPart(ref.object,k);
    }
    buildingnet::Break b;b.flags=1;b.direction={0,-1,0};
    Vec3 pos{};float yaw=0;
    if(Placement(ref.object,pos,yaw))b.centre=b.contact=pos;
    ImpactBuffer impact(b);
    DestroyWhole(ref.object,impact,b.flags);
}
bool ReplayBuildingBreak(const buildingnet::Break& b) noexcept {
    Strong ref;
    if(!LockBuilding(b.record,ref))return false;
    ImpactBuffer impact(b);
    Event e{};e.object=ref.object;e.gdi=impact.gdi;
    if(!e.Bind(false))return false;
    if(b.part==buildingnet::kFoundation) {
        if(At<Byte>(ref.object,0x188))return true;
        // The host passed the root decision.
        DestroyWhole(ref.object,impact,b.flags);
    } else {
        if(b.part>=e.native.size())return false;
        Put<unsigned>(ref.object,0x1f0,b.seed);
        e.Remove(b.part,impact.hit);
    }
    return true;
}
bool ReplayBuildingGroup(const buildingnet::Group& g) noexcept {
    Strong ref;
    if(!LockBuilding(g.record,ref))return false;
    const auto found=ModelOf(currentMap ? currentMap() : nullptr,g.record);
    if(!found.model)return false;
    // A streamed prop laid out again after its upper storeys fell: the host's rows of those have nothing left here.
    buildingnet::Group here=g;
    here.parts.erase(std::remove_if(here.parts.begin(),here.parts.end(),[&](std::uint32_t k){return k>=found.built;}),here.parts.end());
    if(!here.parts.empty())gpufx::rays::ObservationStamp::Revoke(g.record);
    return here.parts.empty() || ApplyBuildingPose(here,ref.object,*found.model,found.built);
}

bool ApplyBuildingGroundChange(std::uint32_t record,const std::vector<std::uint8_t>& before,
                               const std::vector<std::uint8_t>& after) noexcept {
    if(!BuildingModeInEffect() || (InSession() && !buildingnet::Authoritative()))return true;
    Strong ref;
    if(!LockBuilding(record,ref))return false;
    Vec3 pos{};float yaw=0;
    Placement(ref.object,pos,yaw);
    buildingnet::Break ground;
    ground.centre=ground.contact=pos;ground.direction={0,-1,0};ground.flags=1;
    ImpactBuffer impact(ground);
    Event e{};e.object=ref.object;e.gdi=impact.gdi;
    if(!e.Bind(false))return false;
    auto& state=CollapseOf(record,*e.model);
    // A wing whose ground tilted away tips off the ground it still has; then the whole building is checked with the
    // ground as it is now (a dug out part nothing else carries falls). Either way through the collapse queue.
    const auto pieces=buildingdata::AnchorFractures(*e.model,e.Attached(),before,after);
    if(after.size()==e.model->anchors.size())state.ground=after;
    for(const auto& piece:pieces)e.Schedule(piece);
    e.changed=e.dirty=true;
    if(Cfg().debug && !pieces.empty())
        Log("BUILDING GROUND record=%u contacts=%zu/%zu tipping=%zu",record,
            static_cast<size_t>(std::count(after.begin(),after.end(),std::uint8_t{1})),after.size(),pieces.size());
    FinishEvent(e);
    return true;
}

bool InstallBuildingStructure(BuildingMap map) noexcept {
    static constexpr unsigned char positionHead[]={0x48,0x83,0xec,0x28,0x48,0x8b,0x81,0x00,0x01,0x00,0x00,0x8b,0x91,0xf0,0,0,0};
    if(!Matches(0x11b15b0,positionHead,sizeof positionHead) || !InstallBuildingWreckGroups() || !InstallBuildingMotion())return false;
    bool changed=false;
    if(!edf::RedirectCall(image+0x157686,image+0x151460,reinterpret_cast<void*>(&PreloadBodyModes),changed) ||
       !edf::RedirectCall(image+0x15797A,image+0x156e40,reinterpret_cast<void*>(&PreloadBuildRecords),changed) ||
       !edf::RedirectCall(image+0x158797,image+0x10a830,reinterpret_cast<void*>(&PreloadRegisterGroups),changed) ||
       !edf::RedirectCall(image+0x141007,image+0x1422c0,reinterpret_cast<void*>(&AddWreckPiece),changed) ||
       !edf::RedirectCall(image+0x126922,image+kDecision,reinterpret_cast<void*>(&RootDecision),changed) ||
       !edf::RedirectCall(image+0x14353e,image+kDecision,reinterpret_cast<void*>(&FanoutDecision),changed) ||
       !edf::RedirectCall(image+0x142f2d,image+kRelease,reinterpret_cast<void*>(&PartHit),changed) ||
       !edf::RedirectCall(image+0x12cc9d,image+0x11b1760,reinterpret_cast<void*>(&DebrisSpin),changed) ||
       !edf::RedirectCall(image+0x12ccfb,image+0x11b18f0,reinterpret_cast<void*>(&DebrisVelocity),changed) ||
       !edf::RedirectCall(image+0x1236b3,image+0x112010,reinterpret_cast<void*>(&SpawnDebris),changed) ||
       !edf::RedirectCall(image+0x118d79,image+0x13c5d0,reinterpret_cast<void*>(&CopyDebrisInit),changed) ||
       !edf::RedirectCall(image+kCrashRequestCall,image+kCrashRequest,reinterpret_cast<void*>(&CrashRequest),changed))return false;
    static constexpr unsigned char quake[]={0xF3,0x0F,0x10,0x05,0xD0,0xEC,0x47,0x01};
    quakeReady=Matches(kQuake,quake,sizeof quake);
    if(!quakeReady)Log("BUILDING Quake 0x%zx does not match: collapses do not shake the screen",kQuake);
    currentMap=map;
    edf41c::AtGameShutdown(&StopAirBuildings);
    ready=PatchVtableSlot(reinterpret_cast<void**>(image+kTable)+16,image+kPartPath,reinterpret_cast<void*>(&PartPathHook)) &&
          PatchVtableSlot(reinterpret_cast<void**>(image+kTable)+13,image+kDamage,reinterpret_cast<void*>(&DamageHook));
    return ready.load();
}
}
