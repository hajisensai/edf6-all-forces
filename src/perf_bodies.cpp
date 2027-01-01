#include "perf_bodies.h"
#include "perf_wake.h"
#include "config.h"
#include "edf_layout.h"
#include "perf_census.h"
#include "aircraft_class.h"
#include "plugin_log.h"
#include "perf_body_player.h"
#include "diagnostic_read.h"
#include <cstdio>

namespace crew::perfbodies {
bool PlayerPosition(float (&out)[3]) noexcept {
    const auto camera=CameraForCensus();
    if(!camera.human)return false;
    auto time=TimeForCensus();
    if(gameclock::Read(time.clock,time.wall,time.paused)-camera.at>kPlayerHumanMs)return false;
    const auto* human=static_cast<const unsigned char*>(camera.human.obj);
    // Same local-player predicate as edf::IsPlayer, without stepobj::Reads
    // (which may build the shared object table). Check the entire span first.
    if(!DiagnosticReadable(human,kHumanVehicleCtrl+8) || !camera.human.Is(human) ||
       !human[kHumanPlayer] || !At<const void*>(human,kHumanPad) ||
       (human[edf::kRiderNet+edf::kNetFlags]&1))return false;
    std::memcpy(out,human+kPosition,sizeof out);
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

void NameOwner(const unsigned char* object,char (&cls)[96],char (&sgo)[128]) noexcept {
    perfcensus::NameObject(object,cls,sizeof cls,sgo,sizeof sgo);
    // Fixed-wing instances have their own dispatch table in the plugin,
    // outside EDF.dll's RTTI range. Preserve the observed SGO.
    if(aircraft::OwnTable(At<const void*>(object,0)))strcpy_s(cls,aircraft::kVehicleClass);
    if(!cls[0])strcpy_s(cls,"?");
    if(!sgo[0])strcpy_s(sgo,"-");
}

namespace {
const Name& Identify(Owners& source,unsigned id) noexcept {
    auto& row=source.rows[id];
    auto& name=row.name;
    if(name.cls[0])return name;
    if(!id)name={"none","-"};
    else if(id==kOther)name={"other","-"};
    else NameOwner(row.object,name.cls,name.sgo);
    return name;
}

int Compare(const Name& a,const Name& b) noexcept {
    const int cls=std::strcmp(a.cls,b.cls);
    return cls ? cls : std::strcmp(a.sgo,b.sgo);
}
}  // namespace

void Owners::IndexClasses() noexcept {
    // Cache identity is the reported class + SGO. The census display's 128
    // buckets and the object top eight must not limit these counts.
    unsigned ids[kOwners+1];
    for(unsigned i=0;i<=used;++i) {
        ids[i]=i;
        Identify(*this,i);
    }
    std::sort(ids,ids+used+1,[&](unsigned a,unsigned b) {
        const int cmp=Compare(rows[a].name,rows[b].name);
        return cmp ? cmp<0 : a<b;
    });
    unsigned first=ids[0];
    for(unsigned i=0;i<=used;++i) {
        const auto id=ids[i];
        if(Compare(rows[first].name,rows[id].name))first=id;
        category[id]=first;
    }
    category[kOther]=kOther;
}

namespace {
struct ClassRow {
    Name name;
    Counts counts;
};
struct Sample {
    Tally tally;
    ClassRow classes[kClasses+1];
    unsigned used;
    double ms;
    bool pending,player,cut;
};

// Made by the first census (debug runs only), so the image does not carry it.
struct Room {
    Owners owners{};
    Body boxes[kBurstBodies]{};
    Seen seen{};
};
Room* room=nullptr;
__declspec(noinline) bool MakeRoom() noexcept {
    if(!room)room=new(std::nothrow) Room();
    return room!=nullptr;
}
Sample sample{};
Watch watch{};
double lastSample=-15000.;
bool disabled=false,refused=false;
std::uint32_t mission=0;

void Group() noexcept {
    std::uintptr_t tables[kClasses]{};
    sample.used=0;
    auto& other=sample.classes[kClasses];
    other={{"other","-"},{}};
    for(unsigned id=0;id<=kOther;++id) {
        const auto& row=room->owners.rows[id];
        if(!row.counts.bodies)continue;
        const auto& name=Identify(room->owners,id);
        const auto table=row.object ? At<std::uintptr_t>(row.object,0) : 0;
        unsigned i=0;
        if(id==kOther)i=kClasses;
        else {
            while(i<sample.used && (tables[i]!=table || std::strcmp(sample.classes[i].name.sgo,name.sgo)))++i;
            if(i==sample.used && i<kClasses) {
                tables[i]=table;
                sample.classes[i]={name,{}};
                ++sample.used;
            }
        }
        auto& counts=sample.classes[i].counts;
        counts.bodies+=row.counts.bodies;
        counts.active+=row.counts.active;
        counts.still+=row.counts.still;
    }
    if(other.counts.bodies)sample.classes[sample.used++]=other;
    auto* first=sample.classes;
    const unsigned top=sample.used<12 ? sample.used : 12;
    std::partial_sort(first,first+top,first+sample.used,[](const ClassRow& a,const ClassRow& b) {
        if(a.counts.active!=b.counts.active)return a.counts.active>b.counts.active;
        if(a.counts.bodies!=b.counts.bodies)return a.counts.bodies>b.counts.bodies;
        return Compare(a.name,b.name)<0;
    });
    sample.used=top;
}

unsigned Ref(unsigned id) noexcept {
    return static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(room->owners.rows[id].object));
}
void Label(unsigned id,char (&out)[256]) noexcept {
    const auto& name=Identify(room->owners,id);
    std::snprintf(out,sizeof out,"%s/%s#%08X",name.cls,name.sgo,Ref(id));
}

void ReadCaches(const unsigned char* world,Caches& out) noexcept {
    if(refused)return;
    int total;
    if(WalkCaches(world,room->owners,total,out) || out.cut)return;
    refused=true;
    Log("PERF BURST CACHES refused total=%d walked=%u strangers=%u",total,out.walked,out.strangers);
}

void Burst(Shot shot,double base,const StepCost& cost,const Overlaps& hits,const Caches& caches) noexcept {
    const char* phase=shot==Shot::begin ? "begin" : shot==Shot::hold ? "hold" : "end";
    unsigned compoundCount=0;
    while(compoundCount<kBurstPairs && caches.compounds[compoundCount].product)++compoundCount;
    // Distinguish a verified empty walk from old logs or a truncated walk.
    const bool complete=caches.ok && !caches.cut && !caches.unreadable &&
        (!compoundCount || (caches.compounds[0].ownerA!=kOther && caches.compounds[0].ownerB!=kOther));
    Log("PERF BURST phase=%s begin=%lld step=%u ms=%.1f base=%.1f build=%.1f finish=%.1f postsolve=%.2f commands=%lld caches=%d bodies=%u overlaps=%u cluster=%u cut=%d self_unknown=%u refused=%d rest=%d compounds=%d",
        phase,cost.begin,room->seen.step,cost.ms,base,cost.buildMs,cost.finishMs,cost.postSolveMs,cost.commands,
        caches.ok ? static_cast<int>(caches.total) : -1,hits.bodies,hits.total,hits.cluster,hits.cut || caches.cut || room->owners.overflow ? 1 : 0,hits.unknownSelf,refused ? 1 : 0,
        caches.ok ? static_cast<int>(caches.rest) : -1,complete ? static_cast<int>(compoundCount) : -1);
    unsigned restActive=0;
    for(unsigned i=0;i<hits.bodies;++i)if(room->boxes[i].active)++restActive;
    for(const auto& c:hits.crowds) {
        if(!c.overlaps)break;
        const auto& row=room->owners.rows[c.owner];
        const auto& name=Identify(room->owners,c.owner);
        float xyz[3]{};
        if(row.object)std::memcpy(xyz,row.object+kPosition,sizeof xyz);
        const int dead=row.object ? row.object[kDead]!=0 : 0;
        const int form=row.object ? Edf41RoboBody(row.object) : -1;
        const auto& members=row.members;
        Log("PERF BURST OWNER class=%s sgo=%s ref=%08X dead=%d bodies=%u active=%u quality=%u kinds=%u/%u/%u layers=%08X seen_steps=%d form=%d overlaps=%u self=%u xyz=%.0f,%.0f,%.0f",
            name.cls,name.sgo,Ref(c.owner),dead,row.counts.bodies,row.counts.active,row.quality,members.kinds[0],members.kinds[1],members.kinds[2],
            members.layers,static_cast<int>(members.seen),form,c.overlaps,c.self,xyz[0],xyz[1],xyz[2]);
        for(unsigned i=0;i<hits.bodies;++i)if(room->boxes[i].active && room->boxes[i].owner==c.owner)--restActive;
    }
    // Keep the denominator and numerator on the same set even when more than twelve owners self-overlap.
    const auto& rest=hits.remaining;
    if(rest.self)Log("PERF BURST OWNER class=remaining sgo=- ref=00000000 dead=0 bodies=%u active=%u quality=0 kinds=%u/%u/%u layers=%08X seen_steps=%d form=-1 overlaps=%u self=%u xyz=0,0,0",
                     rest.bodies,restActive,rest.kinds[0],rest.kinds[1],rest.kinds[2],rest.layers,static_cast<int>(rest.seen),rest.overlaps,rest.self);
    for(const auto& p:hits.pairs) {
        if(!p.overlaps)break;
        char a[256],b[256];
        Label(p.a,a);Label(p.b,b);
        Log("PERF BURST PAIR a=%s b=%s layers=%08X/%08X overlaps=%u box_depth=%.2f",a,b,p.layersA,p.layersB,p.overlaps,p.depth);
    }
    if(!caches.ok)return;
    for(const auto& p:caches.classes) {
        if(!p.caches)break;
        const auto& a=room->owners.rows[p.a].name;
        const auto& b=room->owners.rows[p.b].name;
        Log("PERF BURST CACHECLASS a=%s/%s b=%s/%s caches=%u",a.cls,a.sgo,b.cls,b.sgo,p.caches);
    }
    for(const auto& p:caches.pairs) {
        if(!p.caches)break;
        char a[256],b[256];
        Label(p.a,a);Label(p.b,b);
        Log("PERF BURST CACHE a=%s b=%s layers=%08X/%08X caches=%u",a,b,p.layersA,p.layersB,p.caches);
    }
    for(const auto& pair:caches.compounds) {
        if(!pair.product)break;
        char a[256],b[256];
        Label(pair.ownerA,a);Label(pair.ownerB,b);
        const auto* x=room->owners.rows[pair.ownerA].object;
        const auto* y=room->owners.rows[pair.ownerB].object;
        Log("PERF BURST COMPOUND a=%s b=%s children=%u/%u product=%llu depth=%.2f layers=%u/%u "
            "dead=%d/%d form=%d/%d same_group=%d same_owner=%d",
            a,b,pair.childrenA,pair.childrenB,pair.product,pair.depth,pair.filterA&31u,pair.filterB&31u,
            int(x && x[kDead]),int(y && y[kDead]),x ? Edf41RoboBody(x) : -1,y ? Edf41RoboBody(y) : -1,
            int(pair.SameGroup()),int(x && x==y));
    }
}

void Observe(const StepCost& cost) noexcept {
    const auto* scene=At<const unsigned char*>(image,0x20B2958);
    const auto* world=scene ? At<const unsigned char*>(scene,0x68) : nullptr;
    if(world && At<const void*>(world,0x20)!=image+0x18BC9C0)world=nullptr;
    const auto current=MissionForCensus();
    if(mission!=current) {
        mission=current;
        refused=false;
        room->seen.worldId=0;
        perfwake::Reset();
    }
    if(room->seen.Begin(world,world ? At<unsigned>(world,0x630) : 0)) {
        watch.Reset();
        perfwake::Reset();
        lastSample=-15000.;
    }
    perfwake::Step(world);
    if(!world)return;
    const double now=static_cast<double>(GetTickCount64());
    const double base=watch.Baseline();
    const auto shot=watch.Take(cost.ms,now);
    const bool burst=shot!=Shot::none;
    if(!burst && now-lastSample<15000.)return;
    lastSample=now;
    // A burst can precede the next period report. Never overwrite an unreported sample.
    Report();
    LARGE_INTEGER start,end,freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    float playerPos[3]{};
    sample.player=PlayerPosition(playerPos);
    sample.tally=ReadWorld(world,sample.player ? playerPos : nullptr,room->owners,burst ? room->boxes : nullptr,room->seen);
    Group();
    if(burst) {
        Overlaps hits{};
        Sweep(room->boxes,sample.tally.broadphase,hits,room->owners.probes);
        Caches caches{};
        ReadCaches(world,caches);
        Burst(shot,base,cost,hits,caches);
    } else if(sample.tally.stillActive[static_cast<unsigned>(Kind::moving)]) {
        // Loading can produce several empty censuses before the first
        // motion manager or owner property exists.
        perfwake::Choose(world);
    }
    sample.cut=room->owners.overflow || !room->owners.probes.left;
    room->owners.Clear();
    QueryPerformanceCounter(&end);
    sample.ms=1000.*static_cast<double>(end.QuadPart-start.QuadPart)/static_cast<double>(freq.QuadPart);
    sample.pending=true;
    if(burst)Report();
}
}  // namespace

void AfterStep(const StepCost& cost) noexcept {
    if(disabled || !Cfg().debug || Cfg().perfProbe<1){perfwake::Reset();return;}
    if(!MakeRoom()) {
        disabled=true;
        Log("PERF BODIES no memory");
        return;
    }
    __try {
        Observe(cost);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        disabled=true;
        room->owners.Clear();
        perfwake::Reset();
        Log("PERF BODIES FAULT");
    }
}

void Report() noexcept {
    if(!sample.pending)return;
    sample.pending=false;
    const auto& t=sample.tally;
    Log("PERF BODIES total=%u broad=%u fixed=%u key=%u moving=%u active=%u/%u/%u still=%u/%u/%u "
        "reach=%u/%u/%u/%u stillreach=%u/%u/%u/%u census_ms=%.3f player=%d cut=%d",
        t.total,t.broadphase,t.kinds[0],t.kinds[1],t.kinds[2],t.active[0],t.active[1],t.active[2],
        t.stillActive[0],t.stillActive[1],t.stillActive[2],t.activeReach[0],t.activeReach[1],t.activeReach[2],
        t.activeReach[3],t.stillReach[0],t.stillReach[1],t.stillReach[2],t.stillReach[3],sample.ms,sample.player ? 1 : 0,sample.cut ? 1 : 0);
    char quality[256]{};
    std::size_t used=0;
    for(unsigned q=0;q<16;++q)if(t.quality[q])
        used+=static_cast<std::size_t>(std::snprintf(quality+used,sizeof quality-used," q%u=%u",q,t.quality[q]));
    Log("PERF BODIES QUALITY%s",quality);
    for(unsigned i=0;i<sample.used;++i) {
        const auto& row=sample.classes[i];
        Log("PERF BODIES OWNER class=%s sgo=%s bodies=%u active=%u still=%u",row.name.cls,row.name.sgo,
            row.counts.bodies,row.counts.active,row.counts.still);
    }
}
}  // namespace crew::perfbodies
