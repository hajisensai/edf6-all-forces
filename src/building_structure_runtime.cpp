// MOSB buildings are instanced. Select their placed physics/render records, never write to their shared MDB.
// 0x142E70 handles a hit on an individual body; 0x1267A0 handles a hit on the root. Keep the original
// team/mission/durability checks. Replace the all-parts fanout only after the root accepted a weapon hit.
#include "building_structure_runtime.h"
#include "building_motion_runtime.h"
#include "building_sync.h"
#include "host_settings.h"
#include "online_authority.h"
#include "room_pack.h"
#include "terrain_destruct_logic.h"
#include "edf_layout.h"
#include "edf/patch.h"
#include "memory.h"
#include "config.h"
#include "netprobe.h"
#include "plugin_log.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <vector>

namespace crew {
namespace {
using Byte=unsigned char;
constexpr size_t kTable=0x176B818,kDamage=0x142E70,kDecision=0x126EF0,kRelease=0x1432E0;
using Damage=void(__fastcall*)(Byte*,Byte*);
using Decision=bool(__fastcall*)(Byte*,Byte*);
struct Hit { int index; unsigned pad; Byte* damage; };
static_assert(sizeof(Hit)==16);
using Release=void(__fastcall*)(Byte*,Hit*,Byte*,bool,bool);
using FindHit=void(__fastcall*)(Hit*,Byte*,Byte*);
BuildingMap currentMap=nullptr;
std::atomic<bool> ready{false};
// Called before Preload_Structure counts, allocates and populates MAPO body records, and
// restored right after 0x156E40 finishes partitioning records (before 0x157B70 assigns
// Havok collision layers). A stock MOSB commonly draws six meshes but combines all six
// shapes into record 0; 0x158D40 places the same originals in separate body records for
// MAPO mode 2/1. Restoring the authored modes before 0x157B70 keeps non-independent
// walls/floors on their authored collision layer (Layer 15/17) instead of Layer 20
// (destructible props, which insects' Cling layers 2 and 21 do not collide with).
void ApplyPreloadModes(Byte* preload,bool separate) noexcept {
    const auto map=currentMap ? currentMap() : nullptr;
    const auto record=At<std::uint32_t>(preload,0x3c);
    const auto* model=map ? map->buildings.Find(record) : nullptr;
    if(!ready.load() || !model)return;
    auto* entry=At<Byte*>(preload,0x18);
    const auto count=model->sourceModes.size();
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
        const auto want=separate ? split : original;
        if(ok && value!=want) {
            ok=Readable(desc,2,true);
            if(ok)pending.emplace_back(desc,want);
        }
    }
    if(ok)for(const auto& change:pending)
        InterlockedExchange16(reinterpret_cast<volatile SHORT*>(change.first),static_cast<SHORT>(change.second));
    if(!ok && Cfg().debug)Log("BUILDING preload record=%u: MAPO grouping mismatch, stock registration",record);
}
Byte* __fastcall PreloadBodyModes(Byte* preload,Byte* output) {
    ApplyPreloadModes(preload,BuildingModeInEffect());
    return reinterpret_cast<Byte*(__fastcall*)(Byte*,Byte*)>(image+0x151460)(preload,output);
}
void __fastcall PreloadBuildRecords(Byte* entry,Byte* ctx) {
    reinterpret_cast<void(__fastcall*)(Byte*,Byte*)>(image+0x156e40)(entry,ctx);
    if(Readable(ctx,8)) {
        auto* preload=At<Byte*>(ctx,0);
        if(Readable(preload,0x40))ApplyPreloadModes(preload,false);
    }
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

struct Event {
    Byte* object;
    Byte* gdi;
    // The part owner and normalized ordinal for this placement; valid only inside native Damage().
    Byte* preload=nullptr;
    const buildingdata::Model* model=nullptr;
    std::vector<Byte*> native;
    std::vector<std::uint8_t> present;
    std::shared_ptr<const terraindig::Destruct> map;
    bool initialized=false,partial=false,changed=false;

    bool Bind(bool localWeapon=true) {
        if(initialized)return model!=nullptr;
        initialized=true;
        if(!BuildingModeInEffect() || !Readable(object,0x1f8) || !Readable(gdi,0x90))return false;
        const float damage=At<float>(gdi,0x50);
        const unsigned flags=At<unsigned>(gdi,0x60);
        if(localWeapon && (!(damage>0) || !std::isfinite(damage) || !(flags&5u)))return false;
        preload=At<Byte*>(object,0x190);
        if(!Readable(preload,0x328))return false;
        map=currentMap();
        const auto* candidate=map ? map->buildings.Find(At<unsigned>(preload,0x3c)) : nullptr;
        if(!candidate)return false;
        Byte* entry=At<Byte*>(object,0x1b8);
        if(!Readable(entry,0x1c) || At<int>(entry,8)!=static_cast<int>(candidate->parts.size()))return false;
        Byte* descriptors=entry+At<int>(entry,4);
        if(!Readable(descriptors,candidate->parts.size()*4))return false;
        Byte* records=At<Byte*>(preload,0x310);
        const auto count=At<std::size_t>(preload,0x320);
        if(count>8192 || !Readable(records,count*0x120))return false;
        native.resize(candidate->parts.size());
        present.resize(native.size());
        for(std::size_t i=0;i<count;++i) {
            Byte* rec=records+i*0x120;
            Byte* desc=At<Byte*>(rec,0x110);
            if(!desc || rec==At<Byte*>(preload,0x300))continue;
            for(std::size_t k=0;k<native.size();++k) {
                Byte* slot=descriptors+k*4;
                if(slot+At<int>(slot,0)!=desc)continue;
                if(native[k])return false;
                native[k]=rec;
                const int index=At<int>(rec,0x118);
                Byte* group=reinterpret_cast<Byte*(__fastcall*)(Byte*,Byte*)>(image+0x1594e0)(preload,rec);
                if(!Readable(group,0x90) || index<0 || static_cast<std::size_t>(index)>=At<std::size_t>(group,0x88))return false;
                const Byte* draw=At<Byte*>(group,0x78)+static_cast<std::size_t>(index)*0x50;
                if(!Readable(draw,0x26))return false;
                // The draw flag is consumed next render. The native body is removed at once.
                const bool body=reinterpret_cast<bool(__fastcall*)(Byte*)>(image+0x17e7a0)(rec);
                if(candidate->VisualOnly(k) && body)return false;  // different physics resources were installed
                present[k]=(At<unsigned short>(draw,0x24)&1u) && (body || candidate->VisualOnly(k));
                break;
            }
        }
        if(std::find(native.begin(),native.end(),nullptr)!=native.end())return false;
        model=candidate;
        return true;
    }

    void Publish(std::uint32_t id,const Hit& hit) const {
        if(!buildingnet::Authoritative())return;
        buildingnet::Break change;
        change.record=At<unsigned>(preload,0x3c);change.part=id;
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
    void BreakPart(std::size_t id,Hit& hit) {
        if(!present[id] || model->VisualOnly(id))return;
        present[id]=0;changed=true;
        ForgetBuildingPart(object,static_cast<unsigned>(id));
        // The individual-part variant hands the renderer and body to MapObject_CrashModel's simulation,
        // enqueues hiding this one visual and removes only this part's stationary collision.
        reinterpret_cast<Release>(image+kRelease)(object,&hit,native[id],false,false);
        Publish(static_cast<unsigned>(id),hit);
    }
    void Recheck(std::size_t id,Hit& hit) {
        if(Cfg().debug)
            Log("BUILDING HIT record=%u part=%zu remaining=%zu",At<unsigned>(preload,0x3c),id,
                static_cast<std::size_t>(std::count(present.begin(),present.end(),std::uint8_t{1})));
        auto attached=present;
        for(unsigned k=0;k<attached.size();++k)if(BuildingPartMoving(object,k))attached[k]=0;
        const auto groups=buildingdata::Fracture(*model,attached,static_cast<unsigned>(id));
        for(const auto& group:groups) {
            if(!DetachBuildingGroup(object,*model,group,native,attached))
                for(auto part:group.parts)BreakPart(part,hit);
            for(auto part:group.parts)attached[part]=0;
            if(Cfg().debug)Log("BUILDING record=%u lost part=%zu released=%zu tips=%d",At<unsigned>(preload,0x3c),
                                id,group.parts.size(),group.tips);
        }
    }
    void Lose(std::size_t id,Hit& hit) {
        BreakPart(id,hit);
        Recheck(id,hit);
    }
    bool Standing() const {
        for(unsigned k=0;k<present.size();++k)
            if(present[k] && !model->VisualOnly(k) && !BuildingPartMoving(object,k))return true;
        return false;
    }
};
thread_local Event* firing=nullptr;
thread_local Byte* finishing=nullptr;

// The native root job enumerates two MAPO descriptor lists. The building's own original
// meshes are already removed or represented by moving islands. Keep the root/foundation
// and secondary wreck effects, without removing those islands from a second callback.
void __fastcall AddWreckPiece(Byte* context,void* transform,Byte* descriptor,void* colour) {
    if(finishing && At<Byte*>(context,0)==finishing) {
        const auto* entry=At<Byte*>(finishing,0x1b8);
        const auto* slots=entry+At<int>(entry,4);
        for(unsigned k=0;k<At<unsigned>(entry,8);++k){
            const Byte* slot=slots+4*k;
            if(slot+At<int>(slot,0)!=descriptor)continue;
            // A visual attachment can keep drawing after its last support falls.
            // Never manufacture an additional physical wreck for it during native finalization.
            const auto map=currentMap();
            const auto* model=map ? map->buildings.Find(At<unsigned>(At<Byte*>(finishing,0x190),0x3c)) : nullptr;
            if((model && model->VisualOnly(k)) || BuildingPartMoving(finishing,k))return;
            break;
        }
    }
    using Add=void(__fastcall*)(Byte*,void*,Byte*,void*);
    reinterpret_cast<Add>(image+0x1422c0)(context,transform,descriptor,colour);
}
void RootOnly(Byte* object,Byte* gdi) {
    Byte* preload=At<Byte*>(object,0x190);
    Byte* root=At<Byte*>(preload,0x300);
    if(!root || !reinterpret_cast<bool(__fastcall*)(Byte*)>(image+0x17e7a0)(root))return;
    Hit hit{};
    reinterpret_cast<FindHit>(image+0x197a20)(&hit,gdi,root);
    Byte* outer=finishing;finishing=object;
    reinterpret_cast<Release>(image+kRelease)(object,&hit,root,true,true);
    finishing=outer;
}
void FinishEvent(Event& e) {
    if(!e.changed || !e.model || At<Byte>(e.object,0x188))return;
    UpdateBuildingVisualParts(e.object,*e.model,e.native,e.present);
    if(e.Standing())return;
    FinishMovingBuilding(e.object,e.gdi);
    e.Publish(buildingnet::kFoundation,Hit{-1,0,e.gdi});
}

void __fastcall DamageHook(Byte* object,Byte* damage) {
    Event e{};
    e.object=object;e.gdi=damage;
    // The local impact may also be observed on the guest. Only the host's decisions
    // may affect the managed building; scripted destruction still uses its own slot.
    if(InSession() && (!buildingnet::Authoritative() || roompack::TerrainDestructRefusal(true)) && e.Bind())return;
    Event* outer=firing;
    firing=&e;
    reinterpret_cast<Damage>(image+kDamage)(object,damage);
    if(e.initialized)FinishEvent(e);
    firing=outer;
}

void __fastcall PartHit(Byte* object,Hit* hit,Byte* part,bool cascade,bool final) {
    if(firing && firing->object==object && firing->gdi==hit->damage && firing->Bind(false)) {
        const auto it=std::find(firing->native.begin(),firing->native.end(),part);
        if(it!=firing->native.end()) {
            const auto k=static_cast<std::size_t>(it-firing->native.begin());
            if(firing->model->VisualOnly(k))return;
            const unsigned flags=At<unsigned short>(hit->damage,0x60);
            const float amount=At<float>(hit->damage,0x50);
            const bool indep=buildingdata::Independent(firing->model->sourceModes[k]);
            if((flags&5u) && amount>0 && std::isfinite(amount)) {
                // Non-independent shell parts (e.g. hollow building roofs) require either kForceBreakBuilding (bit 2)
                // or passing the building's native durability decision, preventing weak hits from punching open a roof cap.
                if(!indep && !(flags&4u) && !reinterpret_cast<Decision>(image+kDecision)(object,hit->damage))return;
                if(firing->present[k])firing->Lose(k,*hit);
                return;
            }
            // Splitting the fixed shapes must not confer the standalone ornament's
            // ordinary-bullet break behaviour on a wall that belonged to the root.
            if(!indep && !reinterpret_cast<Decision>(image+kDecision)(object,hit->damage))return;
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
    for(std::size_t k=0;k<e.present.size();++k)if(e.present[k] && !e.model->VisualOnly(k) &&
                                                    !BuildingPartMoving(object,static_cast<unsigned>(k))) {
        const auto& p=e.model->parts[k];
        float dist=0;
        for(int a=0;a<3;++a) {
            const float gap=local[a]-std::clamp(local[a],p.lo[a],p.hi[a]);
            dist+=gap*gap;
        }
        if(dist<=reach2)struck.push_back(k);
    }
    // Remove the whole footprint of this one blast before assessing the surviving support.
    // A direct foundation hit may leave all upper pieces intact.
    for(auto k:struck)e.BreakPart(k,hit);
    for(auto k:struck)e.Recheck(k,hit);
    const bool standing=e.Standing();
    if(standing && At<float>(object,0x19c)<=0) {
        // 0x127710 rejects the next hit at zero HP. Retain the durability of the
        // surviving mass while a partial root hit leaves the structure in play.
        float whole=0,left=0;
        for(unsigned k=0;k<e.present.size();++k){
            if(e.model->VisualOnly(k))continue;
            whole+=e.model->parts[k].mass;
            if(e.present[k] && !BuildingPartMoving(object,k))left+=e.model->parts[k].mass;
        }
        Put<float>(object,0x19c,(std::max)(0.001f,At<float>(object,0x198)*left/whole));
    }
    e.partial=true;  // The original slot 14's all-mesh job has already been resolved above.
    if(!standing){RootOnly(object,gdi);e.Publish(buildingnet::kFoundation,hit);}
    return !standing;
}

bool __fastcall FanoutDecision(Byte* object,Byte* gdi) {
    if(finishing==object || (firing && firing->object==object && firing->gdi==gdi && firing->partial))return false;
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
bool LockBuilding(unsigned record,Strong& out) {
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

bool BuildingModeInEffect() noexcept {
    return !InSession() || OnlineHostOnly() ? Cfg().terrainDestruction : HostBuildingPhysicsEnabled();
}
bool BuildingHooksReady() noexcept { return ready.load(); }
std::size_t BuildingModelParts(std::uint32_t record) noexcept {
    const auto map=currentMap ? currentMap() : nullptr;
    const auto* model=map ? map->buildings.Find(record) : nullptr;
    return model ? model->parts.size() : 0;
}

void FinishMovingBuilding(Byte* object,Byte* gdi) noexcept {
    if(At<Byte>(object,0x188))return;
    RootOnly(object,gdi);
    Byte* outer=finishing;finishing=object;
    reinterpret_cast<void(__fastcall*)(Byte*,int,Byte*)>(image+0x125a30)(object,0,gdi);
    finishing=outer;
    Put<float>(object,0x19c,0);
    reinterpret_cast<void(__fastcall*)(Byte*,int,bool)>(image+0xec160)(At<Byte*>(image,0x20b2ab8),
                                                                       At<int>(object,0x1a8),true);
}
bool BreakBuildingOnContact(Byte* object,std::uint32_t ordinal,buildingmotion::Vec3 point,
                            buildingmotion::Vec3 direction) noexcept {
    if(InSession() && (!buildingnet::Authoritative() || roompack::TerrainDestructRefusal(true)))return false;
    buildingnet::Break b;b.centre=b.contact=point;b.direction=direction;b.flags=1;
    ImpactBuffer impact(b);
    Event e{};e.object=object;e.gdi=impact.gdi;
    if(!e.Bind(false) || ordinal>=e.present.size() || !e.present[ordinal] || e.model->VisualOnly(ordinal))return false;
    e.Lose(ordinal,impact.hit);
    FinishEvent(e);
    return true;
}

bool ReplayBuildingBreak(const buildingnet::Break& b) noexcept {
    Strong ref;
    if(!LockBuilding(b.record,ref))return false;
    ImpactBuffer impact(b);
    Event e{};e.object=ref.object;e.gdi=impact.gdi;
    if(!e.Bind(false))return false;
    if(b.part==buildingnet::kFoundation) {
        if(At<Byte>(ref.object,0x188))return true;
        // The host passed the root decision. Slot 15 is the native forced-destruction
        // path used by 0x11E880: it runs the MAP's linked objects and final fanout.
        Put<unsigned short>(impact.gdi,0x60,static_cast<unsigned short>(b.flags|4));
        Byte* outer=finishing;
        finishing=ref.object;
        reinterpret_cast<void(__fastcall*)(Byte*,int,Byte*)>(image+0x125a30)(ref.object,0,impact.gdi);
        finishing=outer;
        Put<float>(ref.object,0x19c,0);
        reinterpret_cast<void(__fastcall*)(Byte*,int,bool)>(image+0xec160)(At<Byte*>(image,0x20b2ab8),
            At<int>(ref.object,0x1a8),true);
    } else {
        if(b.part>=e.native.size())return false;
        Put<unsigned>(ref.object,0x1f0,b.seed);
        e.BreakPart(b.part,impact.hit);
    }
    return true;
}
bool ReplayBuildingGroup(const buildingnet::Group& g) noexcept {
    Strong ref;
    if(!LockBuilding(g.record,ref))return false;
    const auto map=currentMap ? currentMap() : nullptr;
    const auto* model=map ? map->buildings.Find(g.record) : nullptr;
    return model && ApplyBuildingPose(g,ref.object,*model);
}

bool ApplyBuildingGroundChange(std::uint32_t record,const std::vector<std::uint8_t>& before,
                               const std::vector<std::uint8_t>& after) noexcept {
    if(!BuildingModeInEffect() || (InSession() && !buildingnet::Authoritative()))return true;
    Strong ref;
    if(!LockBuilding(record,ref))return false;
    const auto* placement=At<const Byte*>(ref.object,0x1c0);
    if(!Readable(placement,0x10))return false;
    buildingnet::Break ground;
    ground.centre=ground.contact=At<buildingmotion::Vec3>(placement,4);ground.direction={0,-1,0};ground.flags=1;
    ImpactBuffer impact(ground);
    Event e{};e.object=ref.object;e.gdi=impact.gdi;
    if(!e.Bind(false))return false;
    auto attached=e.present;
    for(unsigned k=0;k<attached.size();++k)if(BuildingPartMoving(ref.object,k))attached[k]=0;
    const auto pieces=buildingdata::AnchorFractures(*e.model,attached,before,after);
    for(const auto& piece:pieces) {
        if(!DetachBuildingGroup(ref.object,*e.model,piece,e.native,attached))return false;
        e.changed=true;
        for(auto k:piece.parts)attached[k]=0;
    }
    if(Cfg().debug && !pieces.empty())
        Log("BUILDING GROUND record=%u contacts=%zu/%zu released=%zu",record,
            static_cast<size_t>(std::count(after.begin(),after.end(),std::uint8_t{1})),after.size(),pieces.size());
    if(!pieces.empty())FinishEvent(e);
    return true;
}

bool InstallBuildingStructure(BuildingMap map) noexcept {
    if(!InstallBuildingMotion())return false;
    bool changed=false;
    if(!edf::RedirectCall(image+0x157686,image+0x151460,reinterpret_cast<void*>(&PreloadBodyModes),changed) ||
       !edf::RedirectCall(image+0x15797A,image+0x156e40,reinterpret_cast<void*>(&PreloadBuildRecords),changed) ||
       !edf::RedirectCall(image+0x141007,image+0x1422c0,reinterpret_cast<void*>(&AddWreckPiece),changed) ||
       !edf::RedirectCall(image+0x126922,image+kDecision,reinterpret_cast<void*>(&RootDecision),changed) ||
       !edf::RedirectCall(image+0x14353e,image+kDecision,reinterpret_cast<void*>(&FanoutDecision),changed) ||
       !edf::RedirectCall(image+0x142f2d,image+kRelease,reinterpret_cast<void*>(&PartHit),changed))return false;
    currentMap=map;
    ready=PatchVtableSlot(reinterpret_cast<void**>(image+kTable)+13,image+kDamage,reinterpret_cast<void*>(&DamageHook));
    return ready.load();
}
}
