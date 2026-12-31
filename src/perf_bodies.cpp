#include "perf_bodies.h"
#include "config.h"
#include "edf_layout.h"
#include "perf_census.h"
#include "plugin_log.h"
#include "scene.h"
#include <cstdio>

namespace crew::perfbodies {
namespace {
struct Name {
    char cls[96],sgo[128];
};
struct ClassRow {
    Name name;
    Counts counts;
};
struct Sample {
    Tally tally;
    ClassRow classes[kClasses+1];
    unsigned used;
    double ms;
    bool pending;
};

Owners owners{};
Body boxes[kBurstBodies]{};
Sample sample{};
Trigger trigger{};
std::uintptr_t worldId=0;
double lastSample=-5000.;
bool disabled=false;

Name Identify(unsigned id) noexcept {
    if(!id)return {"none","-"};
    if(id==kOther)return {"other","-"};
    Name name{};
    perfcensus::NameObject(owners.rows[id].object,name.cls,sizeof name.cls,name.sgo,sizeof name.sgo);
    if(!name.cls[0])strcpy_s(name.cls,"?");
    if(!name.sgo[0])strcpy_s(name.sgo,"-");
    return name;
}

void Group() noexcept {
    std::uintptr_t tables[kClasses]{};
    sample.used=0;
    auto& other=sample.classes[kClasses];
    other={{"other","-"},{}};
    for(unsigned id=0;id<=kOther;++id) {
        const auto& row=owners.rows[id];
        if(!row.counts.bodies)continue;
        const auto name=Identify(id);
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
        const int cmp=std::strcmp(a.name.cls,b.name.cls);
        return cmp ? cmp<0 : std::strcmp(a.name.sgo,b.name.sgo)<0;
    });
    sample.used=top;
}

unsigned Ref(unsigned id) noexcept {
    return static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(owners.rows[id].object));
}
void Label(unsigned id,char (&out)[256]) noexcept {
    const auto name=Identify(id);
    std::snprintf(out,sizeof out,"%s/%s#%08X",name.cls,name.sgo,Ref(id));
}

void Burst(const Overlaps& hits,long long begin,double ms,double buildMs,double finishMs) noexcept {
    Log("PERF BURST begin=%lld ms=%.1f build=%.1f finish=%.1f bodies=%u overlaps=%u cut=%d",
        begin,ms,buildMs,finishMs,hits.bodies,hits.total,hits.cut ? 1 : 0);
    unsigned restActive=0;
    for(unsigned i=0;i<hits.bodies;++i)if(boxes[i].active)++restActive;
    for(const auto& c:hits.crowds) {
        if(!c.overlaps)break;
        const auto& row=owners.rows[c.owner];
        const auto name=Identify(c.owner);
        float xyz[3]{};
        if(row.object)std::memcpy(xyz,row.object+kPosition,sizeof xyz);
        const int dead=row.object ? row.object[kDead]!=0 : 0;
        Log("PERF BURST OWNER class=%s sgo=%s ref=%08X dead=%d bodies=%u active=%u quality=%u overlaps=%u self=%u xyz=%.0f,%.0f,%.0f",
            name.cls,name.sgo,Ref(c.owner),dead,row.counts.bodies,row.counts.active,row.quality,c.overlaps,c.self,xyz[0],xyz[1],xyz[2]);
        for(unsigned i=0;i<hits.bodies;++i)if(boxes[i].active && boxes[i].owner==c.owner)--restActive;
    }
    // Keep the denominator and numerator on the same set even when more than twelve owners self-overlap.
    const auto& rest=hits.remaining;
    if(rest.self)Log("PERF BURST OWNER class=remaining sgo=- ref=00000000 dead=0 bodies=%u active=%u quality=0 overlaps=%u self=%u xyz=0,0,0",
                     rest.bodies,restActive,rest.overlaps,rest.self);
    for(const auto& p:hits.pairs) {
        if(!p.overlaps)break;
        char a[256],b[256];
        Label(p.a,a);Label(p.b,b);
        Log("PERF BURST PAIR a=%s b=%s overlaps=%u",a,b,p.overlaps);
    }
}

void Observe(double ms,double buildMs,double finishMs,long long begin) noexcept {
    const auto* scene=At<const unsigned char*>(image,0x20B2958);
    const auto* world=scene ? At<const unsigned char*>(scene,0x68) : nullptr;
    if(worldId!=reinterpret_cast<std::uintptr_t>(world)) {
        worldId=reinterpret_cast<std::uintptr_t>(world);
        trigger.Reset();
        lastSample=-5000.;
    }
    if(!world || At<const void*>(world,0x20)!=image+0x18BC9C0)return;
    const double now=static_cast<double>(GetTickCount64());
    const bool burst=trigger.Take(ms,now);
    if(!burst && now-lastSample<5000.)return;
    lastSample=now;
    // A burst can precede the next period report. Never overwrite an unreported sample.
    Report();
    LARGE_INTEGER start,end,freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    const auto* human=PlayerHuman();
    float playerPos[3]{};
    if(human)std::memcpy(playerPos,human+kPosition,sizeof playerPos);
    sample.tally=ReadWorld(world,human ? playerPos : nullptr,owners,burst ? boxes : nullptr);
    Group();
    if(burst) {
        Overlaps hits{};
        Sweep(boxes,sample.tally.broadphase,hits);
        Burst(hits,begin,ms,buildMs,finishMs);
    }
    owners.Clear();
    QueryPerformanceCounter(&end);
    sample.ms=1000.*static_cast<double>(end.QuadPart-start.QuadPart)/static_cast<double>(freq.QuadPart);
    sample.pending=true;
    if(burst)Report();
}
}  // namespace

void AfterStep(double ms,double buildMs,double finishMs,long long begin) noexcept {
    if(disabled || !Cfg().debug || Cfg().perfProbe<1)return;
    __try {
        Observe(ms,buildMs,finishMs,begin);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        disabled=true;
        owners.Clear();
        Log("PERF BODIES FAULT");
    }
}

void Report() noexcept {
    if(!sample.pending)return;
    sample.pending=false;
    const auto& t=sample.tally;
    Log("PERF BODIES total=%u broad=%u fixed=%u key=%u moving=%u active=%u/%u/%u still=%u/%u/%u "
        "reach=%u/%u/%u/%u stillreach=%u/%u/%u/%u census_ms=%.3f",
        t.total,t.broadphase,t.kinds[0],t.kinds[1],t.kinds[2],t.active[0],t.active[1],t.active[2],
        t.stillActive[0],t.stillActive[1],t.stillActive[2],t.activeReach[0],t.activeReach[1],t.activeReach[2],
        t.activeReach[3],t.stillReach[0],t.stillReach[1],t.stillReach[2],t.stillReach[3],sample.ms);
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
