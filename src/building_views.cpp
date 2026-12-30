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
#include "building_index.h"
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

constexpr size_t kTable=0x176B818;
constexpr std::uint64_t kStreamedBuilding=std::uint64_t{1}<<63;
std::atomic<bool> ready{false};
std::shared_ptr<const terraindig::Destruct>(*currentMap)() noexcept=nullptr;
void AirStreaming(unsigned record) noexcept;
void AirDirty(unsigned record) noexcept;
std::mutex rejectLock;
std::shared_ptr<const terraindig::Destruct> rejectedMap;
std::unordered_set<const buildingdata::Model*> rejectedModels;
bool Rejected(const std::shared_ptr<const terraindig::Destruct>& map,const buildingdata::Model* model) {
    std::lock_guard<std::mutex> lock(rejectLock);
    return map && rejectedMap==map && rejectedModels.count(model)!=0;
}
struct Found { const buildingdata::Model* model=nullptr; std::size_t built=0; };
Found ModelOf(const std::shared_ptr<const terraindig::Destruct>& map,unsigned record) noexcept {
    if(const auto* m=map ? map->buildings.Find(record) : nullptr)return {m,m->parts.size()};
    StreamPropBuilding b;
    if(StreamPropBuildingOf(record,b) && b.model && b.built<=b.model->parts.size())return {b.model,b.built};
    return {};
}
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

    unsigned Record() const {return At<unsigned>(preload,0x3c);}
};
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
            [](unsigned,buildingmotion::RigidMove&){return false;},out,limit,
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
bool RayCandidate(const unsigned char* o,const void* control,Vec3 eye,PoseCandidate& candidate,PoseReadStats& stats) noexcept {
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

// Fast chunked candidate scan under one SEH frame per 64 bodies. On an exceptional fault,
// returns false without modifying `stats` so the caller can fall back to per-object SEH.
bool RayCandidateChunk(const StreamBody* chunk,std::size_t count,Vec3 eye,stepobj::Batch& batch,
                       PoseCandidate* out,unsigned& outCount,PoseReadStats& stats) noexcept {
    constexpr float kReach2=gpufx::worldgeo::kReach*gpufx::worldgeo::kReach;
    PoseReadStats local{};
    unsigned n=0;
    const auto savedYes=batch.yes,savedNo=batch.no;
    __try {
        for(std::size_t i=0;i<count;++i) {
            if(i+8<count && !chunk[i+8].player && chunk[i+8].object) {
                batch.Prefetch(chunk[i+8].object);
                _mm_prefetch(reinterpret_cast<const char*>(chunk[i+8].object),_MM_HINT_T0);
            }
            if(chunk[i].player){++local.player;continue;}
            const auto* o=chunk[i].object;
            const void* control=batch.ControlOf(o);
            if(!control){++local.expired;continue;}
            if(At<std::int32_t>(control,stepobj::kCtrlUses)<=0 || At<const void*>(o,kSelfCtrl)!=control ||
               (o[stepobj::kObjectFlags]&stepobj::kRemoved)){++local.expired;continue;}
            if(o[kDead]){++local.dead;continue;}
            const Vec3 root=gpufx::worldgeo::Point(reinterpret_cast<const float*>(o+kPosition));
            const float d2=gpufx::worldgeo::Distance2(root,eye);
            if(!std::isfinite(d2)){++local.invalid;continue;}
            if(d2<2.25f){++local.eye;continue;}
            if(d2>kReach2){++local.outside;continue;}
            out[n++]={o,root,d2,0u};
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        batch.yes=savedYes;batch.no=savedNo;
        outCount=0;
        return false;
    }
    stats.player+=local.player;stats.expired+=local.expired;stats.dead+=local.dead;
    stats.invalid+=local.invalid;stats.eye+=local.eye;stats.outside+=local.outside;
    outCount=n;
    return true;
}

// The native AnimationModel and bounded bone contracts are shared with
// the render pose pass and room preview (0x11005E0). Never keep a game
// pointer past this call and never modify, pose, or wake the model.
void RayBones(const PoseCandidate& item,Vec3 eye,gpufx::worldgeo::PoseSelection& out,
              gpufx::worldgeo::ActorScanBudget& budget,PoseReadStats& stats) noexcept {
    namespace geo=gpufx::worldgeo;
    __try {
        const void* models[geo::kActorModelSlots]{};
        thermal::Signature kind=thermal::Signature::unknown;
        const auto count=thermal::EnemyModelsAndSignatureLive(item.object,models,std::size(models),kind);
        if(!count){++stats.noModels;return;}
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
                    if(i+4<end) {
                        const auto* next=bones+std::size_t(i+4)*0x110;
                        _mm_prefetch(reinterpret_cast<const char*>(next),_MM_HINT_T0);
                        _mm_prefetch(reinterpret_cast<const char*>(next+0xC0),_MM_HINT_T0);
                        _mm_prefetch(reinterpret_cast<const char*>(next+0x100),_MM_HINT_T0);
                    }
                    const auto* bone=bones+std::size_t(i)*0x110;
                    if(!bone[9] || At<unsigned>(bone,0xC)!=i){++stats.hidden;continue;}
                    if(!out.Bone<true,true>(eye,item.root,material,reinterpret_cast<const float*>(bone+0xB0),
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
    if(!position || !image)return;
    const auto eye=Point(position);
    const auto& bodies=StreamWorldBodies();
    if(bodies.empty() || !Finite(eye))return;
    stepobj::Batch batch{};
    if(!stepobj::BeginBatch(batch))return;
    PoseReadStats stats;
    ActorFrontier<PoseCandidate> frontier;
    constexpr std::size_t kChunk=64;
    PoseCandidate accepted[kChunk]{};
    const std::size_t bodyCount=bodies.size();
    for(std::size_t base=0;base<bodyCount;base+=kChunk) {
        const std::size_t n=(std::min)(kChunk,bodyCount-base);
        unsigned got=0;
        if(RayCandidateChunk(bodies.data()+base,n,eye,batch,accepted,got,stats)) {
            for(unsigned k=0;k<got;++k)frontier.Offer(accepted[k],bodyCount);
        } else {
            for(std::size_t j=0;j<n;++j) {
                const auto& b=bodies[base+j];
                if(b.player){++stats.player;continue;}
                PoseCandidate c{};
                if(RayCandidate(b.object,batch.ControlOf(b.object),eye,c,stats))frontier.Offer(c,bodyCount);
            }
        }
    }
    stepobj::EndBatch(batch);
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
        if(ready.load() && currentMap)RayBuildings(Point(eye),out,plan);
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

std::shared_ptr<const terraindig::Destruct> BuildingViewMap() noexcept;
void BeginBuildingViews() noexcept {
    currentMap=&BuildingViewMap;
    edf41c::AtGameShutdown(&StopAirBuildings);
    ready.store(true);
}
void BuildingViewGone(unsigned id) noexcept { AirDirty(id);AirStreaming(id); }
void TickBuildingViews() noexcept {
    try {rayIndex.Tick();} catch(...) {rayIndex.Clear();}
}
void ClearBuildingViews() noexcept {rayIndex.Clear();ClearAirBuildings();}
}
