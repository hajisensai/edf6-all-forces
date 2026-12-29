// Read-only, explicit offline observation of the game's actual
// projectile batch. The shooting control, broadphase candidates,
// filter and both endpoints come from one invocation of BulletCast.
// No game collector, group table, trajectory or damage is modified.
namespace islandprobe {
namespace {
constexpr unsigned kCollector=0x1768B78,kReset=0xFDF00,kAdd=0xD93980;
constexpr unsigned kSlots[]={0x978880,0xF6260,kReset,0xFDDB0,kAdd,0xFDEF0};
constexpr unsigned kMostIds=4096;
using Key=sw::BlockKey;
using Id=std::uint32_t;
struct Launch {
    WeakRef round,shooter;
    Key source{};
    unsigned epoch=0,lastStep=0,serial=0,carried=0;
    Id filter=0;
};
std::map<const void*,Launch> launched;
struct Flight {
    WeakRef round,shooter;
    unsigned step=0,epoch=0,fired=0,serial=0;
    int team=0,age=0;
    Id filter=0;
    Key source{};
    double from[3]{},to[3]{};
    double impactX=0.,impactY=0.,impactZ=0.;
    Id raw=sw::kNoBodyId;
    bool captured=false,contact=false,arrival=false,carried=false;
    std::vector<Id> offered;
    struct Sphere {
        WeakRef target;
        float a[3]{},b[3]{},radius=0.f;
        std::uint32_t filter=0;
        sw::route::Hit observed;
        std::vector<Id> ids;
        void Clear() noexcept {target.Reset();ids.clear();observed={};}
    } ball;
    void Clear() noexcept {round.Reset();shooter.Reset();offered.clear();ball.Clear();}
};
struct Count {
    unsigned steps=0,casts=0,source=0,stale=0,lost=0,skipped=0,unsupported=0,rays=0;
    unsigned empty=0,original=0,matched=0,mismatches=0,actors=0,fixed=0,occluded=0,otherCell=0;
    unsigned lines=0,faults=0,born=0,unbound=0,changed=0,otherEpoch=0,expanded=0,pendingWrites=0;
    unsigned atBuild=0,atHit=0,contacts=0,crossedContacts=0,missing=0,unobservedEmpty=0,peak=0;
    unsigned scans=0,scanned=0,emptySeen=0;
    unsigned floorChecks=0,compound=0,rejected=0,parked=0;
    double sweepMs=0.,replayMs=0.,worstMs=0.;
    unsigned recordings=0,offeredHits=0,registered=0,arrivals=0,crossedArrivals=0;
    unsigned routed=0,groups=0,candidates=0,groupHits=0,multi=0,foreign=0,chosenAway=0,ties=0,routeErrors=0,multiHit=0;
};
Count total;
std::vector<Flight> batch;
unsigned used=0;
DWORD thread=0;
bool fault=false,swept=false;

bool Requested() noexcept {
    wchar_t text[16]{};
    const auto n=GetEnvironmentVariableW(L"EDF6_SW_ISLANDS",text,16);
    return (n==7 && std::wcscmp(text,L"observe")==0) ||
           (n==8 && std::wcscmp(text,L"dispatch")==0 && installed.load(std::memory_order_acquire));
}
bool Eligible() noexcept {
    return phase==Phase::kLive && probe.run==Run::kStraight && probe.req.battle &&
           probe.req.engage && !probe.req.hit && Cfg().debug && !InSession() && OnlineHostOnly();
}
bool Patched(unsigned first,unsigned end,std::uint64_t expected) noexcept {
    const auto* bridge=installed.load(std::memory_order_acquire);
    if(!bridge)return false;
    unsigned site=0;
    unsigned char bytes[5]{};
    if(!bridge->verify(first,site,bytes) || site<first || site>=end || end-site<sizeof bytes)return false;
    std::uint64_t digest=0xcbf29ce484222325ull;
    for(unsigned i=first;i<end;++i) {
        const auto value=i>=site && i-site<sizeof bytes ? bytes[i-site] : image[i];
        digest=(digest^value)*1099511628211ull;
    }
    return digest==expected;
}
bool Compatible() noexcept {
    if(installed.load(std::memory_order_acquire) &&
       (!Patched(0x231720,0x231839,0x5124E22565D3BCF3ull) || !Patched(0x231840,0x2318DF,0x96C38DF7A8A77646ull)))
        return false;
    if(!MapRayReady() || !Matches(kRearOwner,kRearOwnerHead,sizeof kRearOwnerHead) ||
       !Readable(image+kCollector,sizeof(kSlots)*2))return false;
    for(unsigned i=0;i<std::size(kSlots);++i)
        if(At<const void*>(image,kCollector+i*8)!=image+kSlots[i])return false;
    struct Code {unsigned first,end;std::uint64_t digest;};
    constexpr Code code[]={
        {0x704ECA,0x704ED4,0xEBAFB13C87E9605ull},
        {0x2349D0,0x234A06,0x3C8BE1996AA6388Aull},
        {0x237D35,0x237D42,0xE83DDFCF952E6771ull},
        {0x237FD4,0x237FF7,0x3936956A2FC114C2ull},
        {0x15FB510,0x15FBA74,0x55D21AA9ED8E989Dull},
        {0x1605CC0,0x1605DBF,0x71B036F2B898745Eull},
        {0x1AFE010,0x1AFE550,0x9200F0F2B83B1021ull},
        {0x1062A0,0x106368,0xC90EA20D22599245ull},
        {0x106370,0x1063EA,0x7657B11F234CA3EBull},
        {0xDAB360,0xDAB3F9,0xD1E1A4A52F786C96ull},
        {0x11A7480,0x11A77B6,0x8857472A41F96BE5ull},
        {0x11A77C0,0x11A7ABD,0xC8D6C17BCB69F4B4ull},
        {0x1607D70,0x1607DE0,0x145E33C301E59F43ull},
        {0xDAB7C0,0xDAB7C8,0xDDCDC0048890A168ull},
        {0xDABB00,0xDABB08,0xA57BE011E80863Dull},
        {0x11AA620,0x11AA747,0xEC6986C0684E2931ull},
        {0x11AA7D0,0x11AA7F8,0xE040B2E1EC942A38ull},
        {0x11AA800,0x11AA828,0x814727D1A9D1F465ull},
        {0x238700,0x238745,0x8AFD2DB3D89F1DAull},
        {0x238942,0x23895A,0x6529F96BB41B4104ull},
        {0xDAB170,0xDAB183,0x40943DA61589FBF8ull},
        {0xD93980,0xD939E4,0x94343A9EA1D2D57Full},
        {0xFDF00,0xFDF78,0x4D95ECF0BA1CE66Bull},
        {0x108260,0x1082DD,0x5AFA5A44AF88BDB4ull},
        {0x11A7EE0,0x11A7FF7,0x59A947B3B2974E9Full},
        {0xD93700,0xD9376E,0x9EFB92B61E5112F7ull},
        {0x234D20,0x234D49,0xCE61E3362F498030ull},
        {0x231840,0x2318DF,0x96C38DF7A8A77646ull},
    };
    for(const auto& part:code) {
        if(!Readable(image+part.first,part.end-part.first))return false;
        std::uint64_t h=0xcbf29ce484222325ull;
        for(unsigned i=part.first;i<part.end;++i)h=(h^image[i])*1099511628211ull;
        if(h!=part.digest && !Patched(part.first,part.end,part.digest)) {
            unsigned site=0,count=0;
            unsigned char original[10]{};
            if(VerifyObjectQueryGate(part.first,site,count,original) && site>=part.first && site<part.end &&
               count>0 && count<=sizeof original && count<=part.end-site) {
                h=0xcbf29ce484222325ull;
                for(unsigned i=part.first;i<part.end;++i) {
                    const auto value=i>=site && i-site<count ? original[i-site] : image[i];
                    h=(h^value)*1099511628211ull;
                }
            }
            if(h!=part.digest){Log("SWISLAND unsupported code=0x%X",part.first);return false;}
            Log("SWISLAND_GATE function=0x%X site=0x%X bytes=%u verified=1",part.first,site,count);
        }
    }
    return true;
}
const unsigned char* World() noexcept {
    const auto* w=Holder();
    if(!w)return nullptr;
    const auto* filter=At<const unsigned char*>(w,0x4D8);
    const auto* phaseTable=At<const unsigned char*>(w,0x4E0);
    return filter && Readable(filter,0xA4) && At<const void*>(filter,0)==image+0x18BBFC0 &&
           phaseTable && Readable(phaseTable,0x20) && At<const void*>(phaseTable,0)==image+0x1C21450 ? w : nullptr;
}
const unsigned char* Exact(const unsigned char* world,Id id) noexcept {
    const auto* body=HkBody(world,id);
    return body && At<Id>(body,kBodyId)==id ? body : nullptr;
}
bool Shooter(const ObjRef& who) noexcept {
    if(!who || !objref::Exists(who))return false;
    const auto it=probe.rear.find(who.obj);
    return it!=probe.rear.end() && it->second.original && it->second.object.Ctrl()==who.ctrl &&
           objref::ExistsHeld(it->second.object);
}
#include "streamworld_island_birth.inc"
void Capture(const unsigned char* core,const void* wrapper,const float* start,const float* end,unsigned step) noexcept {
    if(!TryAcquireSRWLockShared(&lock))return;
    if(thread==GetCurrentThreadId() && !fault && Eligible()) {
        if(used && batch[0].step!=step) {
            total.lost+=used;
            for(unsigned i=0;i<used;++i)batch[i].Clear();
            used=0;swept=false;
        }
        ++total.casts;
        do {
            if(!core || !start || !end || !Readable(core,kCorePos+0x45) ||
               At<Id>(core,0xAF0)!=0 || At<Id>(core,kCoreFlags)&1u || !core[0xBC4] ||
               !(At<float>(core,kCoreDamage)>0.f))break;
            const auto* world=World();
            if(!world || !wrapper || !Readable(wrapper,0x60) || At<const void*>(wrapper,0x58)!=world) {
                ++total.unsupported;break;
            }
            const ObjRef source{At<const void*>(core,0x9A8),At<const void*>(core,0x9B0)};
            if(source.obj!=At<const void*>(core,0x740) || source.ctrl!=At<const void*>(core,0x748) ||
               !Shooter(source)){++total.stale;break;}
            ++total.source;
            ShiftRound firing;
            const auto* actor=static_cast<const unsigned char*>(source.obj);
            if(!Readable(actor,kTeam+4) || !StreamWorldReadFlying(core-kBulletCore,firing) ||
               !Readable(start,12) || !Readable(end,12) ||
               !std::isfinite(start[0]+start[1]+start[2]+end[0]+end[1]+end[2])){++total.stale;break;}
            auto it=launched.find(firing.object);
            if(it!=launched.end() && (!objref::ExistsHeld(it->second.round) || !it->second.round.Is(firing.object))) {
                if(!it->second.serial)++early::stats.discarded;
                launched.erase(it);it=launched.end();
            }
            if(firing.age==0 && it==launched.end()) {
                const auto x=origin.x+At<float>(actor,kPosition),z=origin.z+At<float>(actor,kPosition+8);
                if(!(std::abs(x)<1.e9 && std::abs(z)<1.e9)){++total.stale;break;}
                Launch entry;
                entry.round=ObjRef::Of(firing.object);entry.shooter=source;
                if(!objref::ExistsHeld(entry.round) || !objref::ExistsHeld(entry.shooter)){++total.stale;break;}
                entry.source=sw::BlockOf(x,z);
                entry.epoch=originEpoch;entry.filter=At<Id>(core,0x890);entry.serial=++total.born;
                try {it=launched.insert_or_assign(firing.object,std::move(entry)).first;}
                catch(...){++total.skipped;break;}
            }
            if(it==launched.end()){++total.unbound;break;}
            auto& seed=it->second;
            if(!objref::ExistsHeld(seed.round) || !seed.round.Is(firing.object) || seed.shooter.Ctrl()!=source.ctrl ||
               seed.shooter.ObjPtr()!=source.obj || seed.filter!=At<Id>(core,0x890)) {
                if(!seed.serial)++early::stats.discarded;
                launched.erase(it);++total.changed;break;
            }
            if(!seed.serial) {
                seed.serial=++total.born;
                ++early::stats.adopted;
                if(early::stats.lines++<16)
                    Log("SWBIRTH adopted epoch=%u fired=%u serial=%u step=%u prior=%u age=%d filter=%u",
                        originEpoch,seed.epoch,seed.serial,step,seed.lastStep,firing.age,seed.filter);
            }
            seed.lastStep=step;
            const int n=At<int>(core,0x820);
            if(n<=0)break;
            const auto* list=At<const Id*>(core,0x818);
            if(n>int(kMostIds) || !list || !Readable(list,std::size_t(n)*sizeof(Id))) {
                ++total.skipped;break;
            }
            if(used==batch.size()) {
                try {batch.emplace_back();} catch(...){++total.skipped;break;}
            }
            auto& s=batch[used];
            s.round=ObjRef::Of(firing.object);s.shooter=source;
            if(!objref::ExistsHeld(s.round) || !objref::ExistsHeld(s.shooter)){s.Clear();++total.stale;break;}
            s.raw=sw::kNoBodyId;s.captured=s.contact=s.arrival=false;
            s.step=step;s.epoch=originEpoch;s.team=At<int>(actor,kTeam);s.age=firing.age;
            s.source=seed.source;s.fired=seed.epoch;s.serial=seed.serial;s.filter=seed.filter;
            s.carried=s.fired!=s.epoch && seed.carried==s.epoch;
            const double offset[]={origin.x,origin.y,origin.z};
            for(unsigned i=0;i<3;++i){s.from[i]=offset[i]+start[i];s.to[i]=offset[i]+end[i];}
            try {s.offered.assign(list,list+n);}
            catch(...){s.Clear();++total.skipped;break;}
            ++used;
            total.peak=(std::max)(total.peak,used);
        } while(false);
    }
    ReleaseSRWLockShared(&lock);
}

sw::islands::Directory priorDirectories[2];
std::uint64_t session=0;
#include "streamworld_island_exchange.inc"
bool Destination(const unsigned char* world,Id id,Key& key) noexcept;
sw::route::Scratch scratch;
#include "streamworld_island_ball.inc"

// Native order is 0x238053 (whole ray batch), 0x234D20 (read and
// clamp each result), then the first 0x2382B6 Build. At that barrier
// the results for ray-only projectiles are also present. An ordinary
// HitSeen is later: preceding projectiles may already have passed their
// 0x232A55 clears. Never infer an empty result for those other bullets.
bool Live(const Flight& s,const unsigned char* core) noexcept {
    return s.epoch==originEpoch && objref::ExistsHeld(s.round) && Shooter(s.shooter) &&
           Readable(core,0xBC5) && At<int>(core,0xAF8)==s.age &&
           At<const void*>(core,0x9A8)==s.shooter.ObjPtr() && At<const void*>(core,0x9B0)==s.shooter.Ctrl() &&
           At<Id>(core,0x890)==s.filter;
}
void Raw(Flight& s,const unsigned char* core,const unsigned char* world,bool late) noexcept {
    if(s.captured || !core[0x8C0] || !core[0x8C1] || !At<unsigned>(core,0x8D0))return;
    const int n=At<int>(core,0x8FC);
    if(n==0){s.captured=true;return;}
    if(n!=1)return;
    const Id hit=At<Id>(core,0x968);
    const float fraction=At<float>(core,0x940);
    const auto* p=reinterpret_cast<const float*>(core+0x920);
    if(!Exact(world,hit) || std::find(s.offered.begin(),s.offered.end(),hit)==s.offered.end() ||
       !(fraction>=0.f && fraction<=1.f) || !std::isfinite(p[0]+p[1]+p[2]))return;
    s.impactX=origin.x+p[0];s.impactY=origin.y+p[1];s.impactZ=origin.z+p[2];
    s.raw=hit;s.captured=true;
    if(late)++total.atHit;else ++total.atBuild;
}
void BeforeShape() noexcept {
    if(swept || !used)return;
    const auto* world=World();
    if(!world)return;
    swept=true;
    const auto begin=NowMs();
    ++total.scans;
    for(unsigned i=0;i<used;++i) {
        auto& s=batch[i];
        if(s.captured || !s.round.ObjPtr())continue;
        const auto* core=s.round.Obj()+kBulletCore;
        if(!Live(s,core))continue;
        Raw(s,core,world,false);
        total.scanned+=s.captured;
    }
    total.sweepMs+=NowMs()-begin;
}
void Witness(const unsigned char* core,const Id* contact,const float* point) noexcept {
    if(!core || !TryAcquireSRWLockShared(&lock))return;
    if(thread!=GetCurrentThreadId() || fault || !Eligible()) {
        ReleaseSRWLockShared(&lock);return;
    }
    if(!contact) {
        BeforeShape();
        ReleaseSRWLockShared(&lock);return;
    }
    for(unsigned i=0;i<used;++i) {
        auto& s=batch[i];
        if(!s.round.ObjPtr() || core!=s.round.Obj()+kBulletCore || !Live(s,core))continue;
        const auto* world=World();
        if(!world)break;
        Raw(s,core,world,true);
        if(!point || !Readable(contact,4) || !Readable(point,12) ||
           !std::isfinite(point[0]+point[1]+point[2]))break;
        ++total.recordings;
        const Id id=*contact;
        if(!Exact(world,id) || std::find(s.offered.begin(),s.offered.end(),id)==s.offered.end())break;
        ++total.offeredHits;
        const auto* other=static_cast<const unsigned char*>(RearBodyOwner(id));
        const auto found=probe.rear.find(other);
        if(!other || other==s.shooter.Obj() || found==probe.rear.end() ||
           !objref::ExistsHeld(found->second.object) || !found->second.object.Is(other) || !Readable(other,kTeam+4))break;
        ++total.registered;
        const bool retained=found->second.original;
        if(retained ? s.contact : s.arrival)break;
        const bool ray=s.captured && s.raw==id;
        const auto* ids=At<const Id*>(core,ray ? 0x8C8 : 0x8D8);
        const auto count=At<unsigned>(core,ray ? 0x8D0 : 0x8E0);
        if(!count || count>s.offered.size() || !ids || !Readable(ids,count*sizeof(Id)) ||
           std::find(ids,ids+count,id)==ids+count)break;
        if(!ray)sphere::Record(s,core,contact,point,ids,count,found->second.object);
        const auto hit=sw::BlockOf(origin.x+point[0],origin.z+point[2]);
        // The original garrison and later arrivals have distinct
        // acceptance criteria. A later occupant cannot corroborate the
        // survival of an actor that held this slot earlier in the run.
        if(retained)s.contact=true;else s.arrival=true;
        const auto observed=++(retained ? total.contacts : total.arrivals);
        (retained ? total.crossedContacts : total.crossedArrivals)+=s.fired!=s.epoch;
        if(observed<=64 || s.fired!=s.epoch)
            Log("SWISLAND %s epoch=%u fired=%u serial=%u step=%u age=%d team=%d target_team=%d source=(%d,%d) "
                "cell=(%d,%d) filter=%u id=%u ray=%d original=%d",retained ? "contact" : "arrival",
                s.epoch,s.fired,s.serial,s.step,s.age,s.team,
                At<int>(other,kTeam),s.source.x,s.source.z,hit.x,hit.z,At<Id>(core,ray ? 0x890 : 0x894),id,ray ? 1 : 0,retained ? 1 : 0);
        break;
    }
    ReleaseSRWLockShared(&lock);
}

// The check uses a new local collector with a validated stock layout.
// Its input is the shooter's exact ray filter. The game checks groups,
// layers, compound children and geometry in the original CastRayToBodies.
// Only candidate IDs in the captured native ray list may update this
// collector. Sub-shapes are identified by the full generation.
struct Input {float from[4],to[4];Id filter,extra;std::uint64_t pad;};
struct Sink {
    unsigned char result[0xA0]{};
    const unsigned char* world=nullptr;
    const Flight* ray=nullptr;
    const Id* ids=nullptr;
    unsigned count=0,visited=0,excluded=0;
    bool invalid=false;
};
static_assert(sizeof(Input)==0x30 && offsetof(Sink,result)==0);
using Add=void(__fastcall*)(void*,const void*);
void __fastcall Receive(Sink* self,const unsigned char* hit) noexcept {
    if(!hit){self->invalid=true;return;}
    ++self->visited;
    const Id id=At<Id>(hit,0x48);
    const auto* b=Exact(self->world,id);
    const float fraction=At<float>(hit,0x20);
    // A group's individual bones need not be registered in the
    // broadphase. The original bullet list authorizes these exact
    // generations, not another body occupying the same slot later.
    if(!b || !(fraction>=0.f && fraction<=1.f)){self->invalid=true;return;}
    // Validate the contact in the launcher's chart. A shot can cross
    // a block or a floating origin without changing its firing cell.
    const auto& ray=*self->ray;
    const double base[]={sw::BlockOriginX(ray.source),0.,sw::BlockOriginZ(ray.source)};
    const double offset[]={origin.x,origin.y,origin.z};
    for(unsigned i=0;i<3;++i) {
        const double x=ray.from[i]-base[i],y=ray.to[i]-base[i];
        const double actual=double(At<float>(hit,4*i))+offset[i]-base[i];
        if(!(std::abs(actual-(x+fraction*(y-x)))<=.05)){self->invalid=true;return;}
    }
    if(std::find(self->ids,self->ids+self->count,id)==self->ids+self->count){++self->excluded;return;}
    reinterpret_cast<Add>(image+kAdd)(self->result,hit);
}
bool Replay(const Input& input,Sink& sink,Id* all) noexcept {
    __try {
        const auto* sys=At<const unsigned char*>(image,kHavokGlobal);
        if(!sys || !Readable(sys,0x70) || At<const void*>(sys,kHolder)!=sink.world)return false;
        const void* slots[std::size(kSlots)]{};
        for(unsigned i=0;i<std::size(kSlots);++i)slots[i]=image+kSlots[i];
        slots[4]=reinterpret_cast<const void*>(&Receive);
        Put<const void*>(sink.result,0,slots);
        reinterpret_cast<void(__fastcall*)(void*)>(image+kReset)(sink.result);
        // The genuine ordered list can include unregistered children
        // expanded by the group proxy. A second unrestricted world
        // ray below measures which body that other query would choose.
        using Targeted=void(__fastcall*)(const void*,void*,const Input*,const Id*,int);
        reinterpret_cast<Targeted>(image+0x11A7480)(sys+0x10,&sink,&input,sink.ids,static_cast<int>(sink.count));
        Put<const void*>(sink.result,0,nullptr);
        float contact[3];
        if(all)LayerRay(input.from,input.to,input.filter,contact,all);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// An owner identifies the island of all its articulated subparts. The
// ordinary and spare height fields belong to their published tile, even
// when their geometric surface happens to touch another tile. Other
// unowned collision shapes remain candidates in their native pose.
bool Reject(Id id,const char* reason,unsigned detail=0) noexcept {
    if(++total.rejected<=12)
        Log("SWISLAND_ROUTE reject epoch=%u id=%u reason=%s detail=%u",originEpoch,id,reason,detail);
    return false;
}
bool Destination(const unsigned char* world,Id id,Key& key) noexcept {
    const auto* body=Exact(world,id);
    if(!body)return Reject(id,"body");
    const auto* shape=At<const unsigned char*>(body,kBodyShape);
    const auto* owner=RearBodyOwner(id);
    const auto actor=probe.rear.find(owner);
    if(owner && actor!=probe.rear.end()) {
        if(!objref::ExistsHeld(actor->second.object) || !actor->second.object.Is(owner) ||
           !Readable(owner,kPosition+12))return Reject(id,"actor");
        const auto* p=actor->second.object.Obj();
        const double x=origin.x+At<float>(p,kPosition),z=origin.z+At<float>(p,kPosition+8);
        if(!(std::abs(x)<1.e9 && std::abs(z)<1.e9))return false;
        key=sw::BlockOf(x,z);
        return true;
    }
    if(At<Id>(body,kBodyFlags)&1u) {
        for(const auto& b:blocks)if(b.resolved && b.bodyId==id) {
            Id active=0;
            if(!BodyLive(b.body,world,&active) || active!=id)return Reject(id,"publication");
            float location[]={static_cast<float>(sw::BlockOriginX(b.at)-origin.x),b.bodyY,
                              static_cast<float>(sw::BlockOriginZ(b.at)-origin.z)};
            if(!b.live) {
                const auto index=static_cast<std::size_t>(&b-blocks.data());
                std::memcpy(location,body+kBodyPos,sizeof location);
                if(!stream || index>=stream->slots.size() || !b.storage ||
                   !Readable(b.storage,sw::kSamples*sw::kSamples*sizeof(std::uint16_t)) ||
                   !sw::islands::Parked(location,stream->slots[index].park,origin.x,origin.z,b.storage,stream->flatQ))
                    return Reject(id,"park",static_cast<unsigned>(index));
            }
            const auto read=[](const void* p,std::size_t size){return Readable(p,size);};
            const auto answer=sw::islands::CheckFloor(body,id,b.rootShape,b.shape,b.storage,image+kFieldGeomVtbl,location,read);
            if(answer!=sw::islands::Floor::Valid)return Reject(id,"field",static_cast<unsigned>(answer));
            ++total.floorChecks;
            total.compound+=b.rootShape!=b.shape;
            if(b.live)key=b.at;
            else {
                key=sw::BlockOf(origin.x+location[0],origin.z+location[2]);
                if(++total.parked<=4)Log("SWISLAND_PARK epoch=%u id=%u slot=%zu physical=(%d,%d) flat=1",originEpoch,id,
                    static_cast<std::size_t>(&b-blocks.data()),key.x,key.z);
            }
            return true;
        }
        for(const auto& pair:reservefloor::residents)if(pair.second.tile.binding.id==id) {
            if(!pair.second.active || pair.second.tile.binding.shape!=shape ||
               pair.second.tile.binding.world!=world)return Reject(id,"spare");
            key=pair.first;
            return true;
        }
    }
    // 0xE8484B combines high and residual. Do not round a body to
    // the wrong side of a cell boundary after an origin change.
    const double x=origin.x+At<float>(body,0x30)+At<float>(body,0x40);
    const double z=origin.z+At<float>(body,0x38)+At<float>(body,0x48);
    if(!(std::abs(x)<1.e9 && std::abs(z)<1.e9))return false;
    key=sw::BlockOf(x,z);
    return true;
}
sw::route::Result Partition(const Input& input,const Sink& batchHit) noexcept {
    const auto resolve=[&](Id id,Key& key){return Destination(batchHit.world,id,key);};
    const auto trace=[&](Key,const Id* ids,unsigned count,sw::route::Hit& hit) {
        alignas(16) Sink local{};
        local.world=batchHit.world;local.ray=batchHit.ray;local.ids=ids;local.count=count;
        if(!Replay(input,local,nullptr)){fault=true;++total.faults;return false;}
        if(local.invalid || local.excluded || World()!=local.world || originEpoch!=local.ray->epoch)
            return Reject(ids[0],"native",local.excluded);
        if(At<int>(local.result,0xC)) {
            hit.id=At<Id>(local.result,0x78);
            hit.fraction=At<float>(local.result,0x50);
            for(unsigned i=0;i<3;++i)hit.at[i]=At<float>(local.result,0x30+4*i);
        }
        return true;
    };
    try {
        return sw::route::Closest(batchHit.ids,batchHit.count,batchHit.ray->source,scratch,resolve,trace);
    } catch(...){return {};}
}
bool Equivalent(const Sink& batchHit,const sw::route::Result& split,Id chosen) noexcept {
    if(!split.complete || !split.domains || split.seen!=batchHit.count || split.closest.id!=chosen)return false;
    if(chosen==sw::kNoBodyId)return true;
    if(split.closest.fraction!=At<float>(batchHit.result,0x50))return false;
    for(unsigned i=0;i<3;++i)if(split.closest.at[i]!=At<float>(batchHit.result,0x30+4*i))return false;
    return true;
}

void Inspect(Flight& s,unsigned step,const unsigned char* world) noexcept {
    if(s.step!=step || s.epoch!=originEpoch || !objref::ExistsHeld(s.round) || !Shooter(s.shooter)) {
        ++total.lost;return;
    }
    auto* const core=s.round.Obj()+kBulletCore;
    if(!Readable(core,0xBC5) || At<Id>(core,0x890)!=s.filter ||
       At<const void*>(core,0x9A8)!=s.shooter.ObjPtr() || At<const void*>(core,0x9B0)!=s.shooter.Ctrl() ||
       !core[0x8C0]){++total.lost;return;}
    sphere::Inspect(s,world);
    const auto* ids=At<const Id*>(core,0x8C8);
    const unsigned n=At<unsigned>(core,0x8D0);
    if(!n){++total.empty;return;}
    if(n>s.offered.size() || !ids || !Readable(ids,n*sizeof(Id))){++total.lost;return;}
    for(unsigned i=0;i<n;++i) {
        const auto* b=Exact(world,ids[i]);
        const auto* shape=b ? At<const unsigned char*>(b,kBodyShape) : nullptr;
        if(!shape || !Readable(shape,0x20) || std::find(s.offered.begin(),s.offered.end(),ids[i])==s.offered.end()) {
            ++total.lost;return;
        }
    }
    alignas(16) Input input{};
    const double offset[]={origin.x,origin.y,origin.z};
    for(unsigned i=0;i<3;++i) {
        input.from[i]=static_cast<float>(s.from[i]-offset[i]);input.to[i]=static_cast<float>(s.to[i]-offset[i]);
    }
    input.filter=s.filter;input.from[3]=input.to[3]=1.f;
    const Id raw=s.raw;
    const bool reference=s.captured && raw!=sw::kNoBodyId;
    if(reference && !Exact(world,raw)){++total.lost;return;}
    alignas(16) Sink sink{};
    const bool transferred=handoff::Select(s,world,ids,n);
    sink.world=world;sink.ray=&s;sink.ids=transferred ? handoff::tickets.data() : ids;sink.count=n;
    Id all=sw::kNoBodyId;
    if(!Replay(input,sink,&all)){fault=true;++total.faults;return;}
    if(sink.invalid || world!=World() || originEpoch!=s.epoch){++total.lost;return;}
    if(transferred)handoff::Used(s,n);
    ++total.rays;
    const Id chosen=At<int>(sink.result,0xC) ? At<Id>(sink.result,0x78) : sw::kNoBodyId;
    const auto split=Partition(input,sink);
    const bool routed=Equivalent(sink,split,chosen);
    if(!routed) {
        if(++total.routeErrors<=12)
            Log("SWISLAND conflict epoch=%u serial=%u step=%u allowed=%u seen=%u domains=%u selected=%u routed=%u",
                s.epoch,s.serial,step,n,split.seen,split.domains,chosen,split.closest.id);
    } else {
        ++total.routed;
        total.groups+=split.domains;total.candidates+=split.seen;total.groupHits+=split.contacts;
        total.multi+=split.domains>1;total.foreign+=split.foreign;total.ties+=split.ties;
        total.chosenAway+=split.closest.Present() && split.destination!=s.source;
    }
    if(!reference && chosen==sw::kNoBodyId){total.unobservedEmpty+=!s.captured;total.emptySeen+=s.captured;return;}
    total.original+=reference;
    if(!reference || chosen==sw::kNoBodyId) {
        if(!s.captured)++total.missing;else ++total.mismatches;
        if(total.missing+total.mismatches<=24)
            Log("SWISLAND gap epoch=%u fired=%u serial=%u step=%u captured=%d original=%u selected=%u",
                s.epoch,s.fired,s.serial,step,s.captured ? 1 : 0,raw,chosen);
        return;
    }
    const auto* body=Exact(world,chosen);
    const auto* target=body ? RearBodyOwner(chosen) : nullptr;
    const auto other=probe.rear.find(target);
    const bool actor=target && other!=probe.rear.end() && other->second.original &&
                     objref::ExistsHeld(other->second.object) && other->second.object.Is(target);
    const bool fixed=body && (At<Id>(body,kBodyFlags)&1u);
    const double error=std::hypot(origin.x+At<float>(sink.result,0x30)-s.impactX,
                                  origin.y+At<float>(sink.result,0x34)-s.impactY,
                                  origin.z+At<float>(sink.result,0x38)-s.impactZ);
    const bool same=body && raw==chosen && reference && error<=.002;
    const bool occluded=all!=sw::kNoBodyId && all!=chosen;
    total.matched+=same;total.mismatches+=!same;total.expanded+=same && !body[0x88];
    total.actors+=same && actor;total.fixed+=same && fixed;total.occluded+=occluded;
    const auto at=sw::BlockOf(s.from[0],s.from[2]);
    total.otherCell+=at!=s.source;total.otherEpoch+=s.epoch!=s.fired;
    total.multiHit+=split.domains>1;
    if(total.lines++<96 || (s.epoch!=s.fired && total.otherEpoch<=16) || (split.domains>1 && total.multiHit<=16))
        Log("SWISLAND ray epoch=%u fired=%u serial=%u step=%u age=%d team=%d source=(%d,%d) cell=(%d,%d) filter=%u offered=%zu allowed=%u "
            "all=%u original=%u selected=%u visited=%u excluded=%u actor=%d fixed=%d same=%d error_mm=%.4f "
            "domains=%u domain_hits=%u ties=%u destination=(%d,%d) routed=%u exact=%d",
            s.epoch,s.fired,s.serial,step,s.age,s.team,s.source.x,s.source.z,at.x,at.z,s.filter,s.offered.size(),n,
            all,raw,chosen,sink.visited,sink.excluded,actor ? 1 : 0,fixed ? 1 : 0,same ? 1 : 0,error*1000.,
            split.domains,split.contacts,split.ties,split.destination.x,split.destination.z,split.closest.id,routed ? 1 : 0);
}

void Complete(unsigned step) noexcept {
    if(!TryAcquireSRWLockShared(&lock))return;
    if(thread==GetCurrentThreadId()) {
        const auto begin=NowMs();
        const bool idle=ObjectQueryWindowIdle();
        if(!idle)total.pendingWrites+=used;
        const auto* world=Eligible() && !fault && idle ? World() : nullptr;
        ++total.steps;
        for(unsigned i=0;i<used;++i) {
            if(world && !fault)Inspect(batch[i],step,world);
            else ++total.lost;
            batch[i].Clear();
        }
        used=0;swept=false;
        handoff::Expire(world);
        for(auto it=launched.begin();it!=launched.end();) {
            const auto& flight=it->second;
            if(!world || !objref::ExistsHeld(flight.round) || !objref::ExistsHeld(flight.shooter) ||
               step-flight.lastStep>120u) {
                if(!flight.serial)++early::stats.discarded;
                it=launched.erase(it);
            }
            else ++it;
        }
        const auto ms=NowMs()-begin;
        total.replayMs+=ms;
        total.worstMs=(std::max)(total.worstMs,ms);
    }
    ReleaseSRWLockShared(&lock);
}
// Only requested from MoveEverything with the stream lock already held.
sw::islands::Directory* Directories(std::uint64_t& serial) noexcept {
    if(thread!=GetCurrentThreadId() || fault || !Eligible())return nullptr;
    serial=session;
    return priorDirectories;
}
#include "streamworld_island_cast.inc"
#include "streamworld_island_dispatch.inc"
#include "streamworld_island_residence.inc"
constexpr Observer callbacks{&residence::Ready,&residence::Claim,&residence::Commit,&loading::Route,&loading::Loaded,&early::Begin,&Capture,&Witness,&Complete,&Directories,&direct::Trace,&handoff::ExchangeOwned};
} // namespace

void Stop() noexcept {
    if(!thread)return;
    observer.store(nullptr,std::memory_order_release);
    early::End();
    launched.clear();
    std::vector<Flight>{}.swap(batch);
    scratch={};
    for(auto& dir:priorDirectories)dir={};
    residence::Stop();
    loading::Stop();
    handoff::Reset(true);
    sphere::Finish();
    Log("SWISLAND done steps=%u casts=%u source=%u stale=%u lost=%u skipped=%u unsupported=%u rays=%u empty=%u "
        "original=%u matched=%u mismatch=%u actors=%u fixed=%u occluded=%u other_cell=%u faults=%u "
        "born=%u unbound=%u changed=%u other_epoch=%u expanded=%u pending_writes=%u "
        "before_shape=%u before_reset=%u contacts=%u crossed_contacts=%u missing=%u unobserved_empty=%u peak=%u "
        "routed=%u groups=%u candidates=%u group_hits=%u multi=%u multi_hits=%u foreign=%u away=%u ties=%u route_errors=%u "
        "recordings=%u offered_hits=%u registered=%u arrivals=%u crossed_arrivals=%u "
        "floor_checks=%u compound=%u rejects=%u parked=%u scans=%u scanned=%u empty_seen=%u scan_ms=%.4f replay_ms=%.4f peak_ms=%.4f cleared=%d",
        total.steps,total.casts,total.source,total.stale,total.lost+used,total.skipped,total.unsupported,total.rays,total.empty,
        total.original,total.matched,total.mismatches,total.actors,total.fixed,total.occluded,total.otherCell,total.faults,
        total.born,total.unbound,total.changed,total.otherEpoch,total.expanded,total.pendingWrites,
        total.atBuild,total.atHit,total.contacts,total.crossedContacts,total.missing,total.unobservedEmpty,total.peak,
        total.routed,total.groups,total.candidates,total.groupHits,total.multi,total.multiHit,total.foreign,total.chosenAway,total.ties,total.routeErrors,
        total.recordings,total.offeredHits,total.registered,total.arrivals,total.crossedArrivals,
        total.floorChecks,total.compound,total.rejected,total.parked,total.scans,total.scanned,total.emptySeen,total.sweepMs,total.replayMs,total.worstMs,
        launched.empty() && batch.empty() && !priorDirectories[0].count && !priorDirectories[1].count &&
            !observer.load(std::memory_order_acquire) ? 1 : 0);
    used=0;swept=false;thread=0;
}
void Update() noexcept {
    if(!Eligible()){Stop();fault=false;return;}
    static const bool enabled=Requested();
    if(!enabled)return;
    if(fault){Stop();return;}
    if(thread || !probe.rearSeeded)return;
    if(!Compatible() || !World()){Log("SWISLAND refused version or world");fault=true;return;}
    handoff::Reset(false);
    sphere::count={};sphere::count.enabled=sphere::Compatible();
    if(installed.load(std::memory_order_acquire) && !sphere::count.enabled) {
        Log("SWDISPATCH refused native sphere query");fault=true;return;
    }
    total={};++session;thread=GetCurrentThreadId();
    observer.store(&callbacks,std::memory_order_release);
    const bool applying=installed.load(std::memory_order_acquire)!=nullptr;
    Log("SWISLAND begin offline=1 read_only=%d epoch=%u thread=%lu targeted=1 witness=1 partition=1 late=1 "
        "directory=1 batch=1 casts=1 trees=1 projection=1 transfers=1 birth=1 seats=1 balls=%d dispatch=%d residence=%d clear_ray=%d admitted=%d",
        applying ? 0 : 1,originEpoch,thread,sphere::count.enabled ? 1 : 0,applying ? 1 : 0,applying ? 1 : 0,applying ? 1 : 0,applying ? 1 : 0);
}
} // namespace islandprobe
