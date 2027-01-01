#pragma once
#include "perf_bodies_logic.h"
#include "streamworld_shift_logic.h"
#include "edf/layout.h"
#include "diagnostic_read.h"
#include <new>

namespace crew {
int Edf41RoboBody(const void* object) noexcept;
}

namespace crew::perfbodies {
using edf::At;
// BodyToObject property zero, read in the current observation only.
inline const unsigned char* CollisionOwner(const unsigned char* world,unsigned index,ProbeBudget* budget=nullptr) noexcept {
    const auto* slots=At<const unsigned char*>(world,0xD8);
    const auto mask=At<unsigned>(world,0xE4);
    if(!slots || !mask || mask>0xFFFFu || (mask&(mask+1)))return nullptr;
    for(unsigned i=0;i<=mask;++i) {
        if(budget && !budget->Take())return nullptr;
        const auto* slot=slots+i*16;
        const auto key=At<unsigned short>(slot,0);
        if(key==0xFFFFu)return nullptr;
        if(key)continue;
        const auto* prop=At<const unsigned char*>(slot,8);
        if(!prop || index>=At<unsigned>(prop,0x18))return nullptr;
        const auto* bits=At<const unsigned*>(prop,8);
        const auto* owners=At<const void* const*>(prop,0x20);
        if(!bits || !owners || !(bits[index>>5]&(1u<<(index&31))) || !owners[index])return nullptr;
        return static_cast<const unsigned char*>(owners[index]);
    }
    return nullptr;
}

struct Counts {
    unsigned bodies,active,still;
};
struct Name {
    char cls[96],sgo[128];
};
void NameOwner(const unsigned char* object,char (&cls)[96],char (&sgo)[128]) noexcept;
struct Owner {
    const unsigned char* object;
    Counts counts;
    unsigned quality;
    Membership members;
    Name name;
};

struct Owners {
    unsigned slots[4096],used;
    bool overflow;
    ProbeBudget probes;
    Owner rows[kOther+1];
    unsigned byIndex[32768];
    unsigned category[kOther+1];
    void IndexClasses() noexcept;

    unsigned Find(const unsigned char* object) noexcept {
        if(!object)return 0;
        unsigned slot=static_cast<unsigned>((reinterpret_cast<std::uintptr_t>(object)>>4)*2654435761u)>>20;
        for(;;) {
            if(!probes.Take())return kOther;
            if(!slots[slot])break;
            if(rows[slots[slot]].object==object)return slots[slot];
            slot=(slot+1)&4095u;
        }
        if(used==kOwners){overflow=true;return kOther;}
        rows[++used].object=object;
        return slots[slot]=used;
    }
    unsigned Resolve(const unsigned char* world,unsigned index) noexcept {
        if(!probes.left)return kOther;
        const auto* object=CollisionOwner(world,index,&probes);
        return !object && !probes.left ? kOther : Find(object);
    }
    void Clear() noexcept {
        std::fill_n(slots,4096,0u);
        std::fill_n(rows,used+1,Owner{});
        rows[kOther]={};
        used=0;
        overflow=false;
        probes={};
    }
};

struct Seen {
    struct Entry { std::uint32_t id,step; };
    Entry slots[32768];
    std::uintptr_t worldId;
    unsigned step;

    bool Begin(const unsigned char* world,unsigned current) noexcept {
        const auto id=reinterpret_cast<std::uintptr_t>(world);
        const bool changed=worldId!=id || current<step;
        if(changed)std::fill_n(slots,32768,Entry{~0u,0});
        worldId=id;
        step=current;
        return changed;
    }
    unsigned Age(unsigned id) noexcept {
        const unsigned i=id&0xFFFFFFu;
        if(i>=32768)return ~0u;
        auto& slot=slots[i];
        if(slot.id!=id)slot={id,step};
        return step-slot.step;
    }
};

inline float Length2(const float* v) noexcept { return v[0]*v[0]+v[1]*v[1]+v[2]*v[2]; }
inline Reach Distance(const unsigned char* b,const float* playerPos) noexcept {
    if(!playerPos)return Reach::beyond;
    float delta[3];
    std::memcpy(delta,b+0x30,sizeof delta);
    for(unsigned i=0;i<3;++i)delta[i]-=playerPos[i];
    const float d=Length2(delta);
    return d<=100.f*100 ? Reach::near100 : d<=300.f*300 ? Reach::near300 :
           d<=800.f*800 ? Reach::near800 : Reach::beyond;
}

// The caller checks the read interface and owns the scratch storage for one observation.
inline Tally ReadWorld(const unsigned char* world,const float* playerPos,Owners& owners,Body* boxes,Seen& seen) noexcept {
    Tally tally{};
    const auto* bodies=At<const unsigned char*>(world,0x38);
    const auto count=At<unsigned>(world,0x40);
    const auto* motions=At<const unsigned char*>(world,0x178);
    const auto capacity=At<unsigned>(world,0x180);
    if(!bodies || count>0x1000000u)return tally;
    for(unsigned i=0;i<count;++i) {
        const auto* b=bodies+i*0xB0;
        const auto id=At<unsigned>(b,0x50);
        if((id&0xFFFFFFu)!=i)continue;
        const unsigned age=seen.Age(id);
        if(boxes && i<32768)owners.byIndex[i]=~0u;
        if(!b[0x88]){++tally.total;continue;}
        Body body{};
        body.index=i;
        const auto flags=At<unsigned>(b,0x54);
        body.kind=(flags&1) ? Kind::fixed : (flags&4) ? Kind::keyframed : Kind::moving;
        body.active=(flags&8)!=0;
        body.still=true;
        if(body.kind!=Kind::fixed) {
            const auto m=At<unsigned>(b,0x80);
            if(!motions || m>=capacity || m>=0x100000u)continue;
            const auto* motion=motions+m*0x80;
            float linear[3],angular[3];
            std::memcpy(linear,motion+0x60,sizeof linear);
            std::memcpy(angular,motion+0x70,sizeof angular);
            body.still=Length2(linear)<kStillLinear*kStillLinear && Length2(angular)<kStillAngular*kStillAngular;
        }
        body.reach=Distance(b,playerPos);
        body.quality=b[0x89];
        body.owner=owners.Resolve(world,i);
        auto& row=owners.rows[body.owner];
        if(!row.counts.bodies || (body.active && !row.counts.active))row.quality=body.quality;
        ++row.counts.bodies;
        if(body.active) {
            ++row.counts.active;
            if(body.still)++row.counts.still;
        }
        if(boxes) {
            // OWNER counts include unboxed bodies and the tail beyond the sweep limit.
            if(i<32768)owners.byIndex[i]=body.owner;
            body.seen=age;
            body.layer=static_cast<std::uint8_t>(At<unsigned>(b,0x8C)&31u);
            row.members.Add(body);
        }
        if(boxes && tally.broadphase<kBurstBodies) {
            float raw[6];
            std::memcpy(raw,b+0x60,sizeof raw);
            swshift::AabbOf(raw,body.lo,body.hi);
            body.boxed=!swshift::Empty(body.lo,body.hi);
            for(float f:raw)if(!std::isfinite(f))body.boxed=false;
            boxes[tally.broadphase]=body;
        }
        tally.Add(body);
    }
    return tally;
}

// Cache only within this traversal. The same shape is commonly shared by
// many bodies. Never keep either the pointer or its child count for a later step.
struct ShapeSamples {
    struct Entry { const unsigned char* address; unsigned count; };
    Entry rows[256]{};

    unsigned Children(const unsigned char* body,bool& unreadable) noexcept {
        const auto* shape=At<const unsigned char*>(body,0x78);
        if(!shape)return 0;
        auto& slot=rows[(reinterpret_cast<std::uintptr_t>(shape)>>4)&255];
        if(slot.address!=shape) {
            slot={shape,0};
            if(!DiagnosticReadable(shape,0x1A)){unreadable=true;return 0;}
            if(shape[0x18]==11 && shape[0x19]==3) {
                if(!DiagnosticReadable(shape,0x54)){unreadable=true;return 0;}
                const int count=At<int>(shape,0x50);
                if(count<0){unreadable=true;return 0;}
                slot.count=static_cast<unsigned>(count);
            }
        }
        return slot.count;
    }
    void Observe(const unsigned char* bodies,unsigned x,unsigned y,unsigned left,unsigned right,Caches& out) noexcept {
        if(out.unreadable || x==y)return;
        if(x>y){std::swap(x,y);std::swap(left,right);}
        const auto* a=bodies+x*0xB0;
        const auto* b=bodies+y*0xB0;
        const auto n=Children(a,out.unreadable);
        if(!n)return;
        const auto m=Children(b,out.unreadable);
        if(!m)return;
        const auto product=std::uint64_t(n)*m;
        if(product<out.compounds[kBurstPairs-1].product)return;
        for(const auto& prev:out.compounds)if(prev.a==x && prev.b==y)return;
        float rawA[6],rawB[6],loA[3],loB[3],hiA[3],hiB[3];
        std::memcpy(rawA,a+0x60,sizeof rawA);std::memcpy(rawB,b+0x60,sizeof rawB);
        for(unsigned i=0;i<6;++i)if(!std::isfinite(rawA[i]) || !std::isfinite(rawB[i]))return;
        swshift::AabbOf(rawA,loA,hiA);swshift::AabbOf(rawB,loB,hiB);
        float depth=0.f;
        for(unsigned i=0;i<3;++i) {
            const auto overlap=(std::min)(hiA[i],hiB[i])-(std::max)(loA[i],loB[i]);
            if(!std::isfinite(overlap) || overlap<0.f)return;
            if(!i || overlap<depth)depth=overlap;
        }
        Rank(out.compounds,CompoundPair{x,y,n,m,product,depth,left,right,At<unsigned>(a,0x8C),At<unsigned>(b,0x8C)});
    }
};
// Existing caches represent active broad-phase pairs admitted to narrow phase, not confirmed contacts.
inline bool WalkCaches(const unsigned char* world,Owners& owners,int& declared,Caches& out) noexcept {
    out={};
    declared=-1;
    if(!owners.probes.left){out.cut=true;return false;}
    const auto* manager=At<const unsigned char*>(world,0x510);
    if(!manager)return false;
    const auto* stream=manager+0x20;
    declared=At<int>(stream,8);
    const auto* blocks=At<const unsigned char* const*>(stream,0x10);
    const int n=At<int>(stream,0x18);
    const auto* bodies=At<const unsigned char*>(world,0x38);
    const auto count=At<unsigned>(world,0x40);
    if(declared<0 || n<0 || n>4096 || !blocks || !bodies || count>0x1000000u)return false;

    // The stream can contain many more distinct pairs than the box sweep's hash table.
    struct Entry { std::uint16_t a,b; std::uint8_t layerA,layerB; };
    static Entry* const entries=new(std::nothrow) Entry[4096*(0xEE0/16)];   // on the first burst, not in the image
    if(!entries){out.cut=true;return false;}
    ShapeSamples shapes;
    unsigned used=0;
    const auto owner=[&](unsigned i) {
        // Oversized worlds and rows skipped by the motion census still have a property slot.
        return static_cast<std::uint16_t>(i<32768 && owners.byIndex[i]!=~0u ?
            owners.byIndex[i] : owners.Resolve(world,i));
    };
    for(int i=0;i<n && !out.cut;++i) {
        const auto* block=blocks[i];
        if(!block)return false;
        unsigned offset=0;
        const unsigned elements=At<std::uint16_t>(block,0);
        for(unsigned j=0;j<elements;++j) {
            if(offset+16>0xEE0)return false;
            const auto* entry=block+0x20+offset;
            const unsigned bytes=entry[9]*16u;
            if(!bytes || offset+bytes>0xEE0)return false;
            offset+=bytes;
            const unsigned a=At<unsigned>(entry,0),b=At<unsigned>(entry,4);
            const unsigned x=a&0xFFFFFFu,y=b&0xFFFFFFu;
            if(x>=count || y>=count || At<unsigned>(bodies+x*0xB0,0x50)!=a || At<unsigned>(bodies+y*0xB0,0x50)!=b) {
                ++out.strangers;
            } else {
                auto& e=entries[used++];
                e={owner(x),owner(y),static_cast<std::uint8_t>(bodies[x*0xB0+0x8C]&31u),
                                     static_cast<std::uint8_t>(bodies[y*0xB0+0x8C]&31u)};
                if(!owners.probes.left){out.cut=true;return false;}
                shapes.Observe(bodies,x,y,e.a,e.b,out);
                if(e.a>e.b){std::swap(e.a,e.b);std::swap(e.layerA,e.layerB);}
            }
            if(++out.walked==kBurstVisits){out.cut=true;break;}
        }
    }
    if((!out.cut && out.walked!=static_cast<unsigned>(declared)) || out.strangers*10>out.walked)return false;
    // The fallback above can introduce more owners. Index them all before
    // sorting once by unordered class pair, then by unordered object pair.
    owners.IndexClasses();
    const auto classKey=[&](const Entry& e) {
        const unsigned a=owners.category[e.a],b=owners.category[e.b];
        return (std::min)(a,b)*(kOther+1)+(std::max)(a,b);
    };
    std::sort(entries,entries+used,[&](const Entry& x,const Entry& y) {
        const auto a=classKey(x),b=classKey(y);
        if(a!=b)return a<b;
        return x.a!=y.a ? x.a<y.a : x.b<y.b;
    });
    for(unsigned i=0;i<used;) {
        const auto key=classKey(entries[i]);
        CachePair group{key/(kOther+1),key%(kOther+1),0,0,0};
        do {
            CachePair pair{entries[i].a,entries[i].b,0,0,0};
            do {
                const auto& e=entries[i++];
                ++pair.caches;
                pair.layersA|=1u<<e.layerA;
                pair.layersB|=1u<<e.layerB;
            } while(i<used && entries[i].a==pair.a && entries[i].b==pair.b);
            group.caches+=pair.caches;
            Rank(out.pairs,pair);
        } while(i<used && classKey(entries[i])==key);
        if(group.b!=kOther)Rank(out.classes,group);
    }
    out.total=out.walked;
    out.rest=out.total; // includes strangers and owners beyond the identity limit
    for(const auto& group:out.classes)out.rest-=group.caches;
    out.ok=true;
    return true;
}

struct StepCost {
    double ms,buildMs,finishMs,postSolveMs;
    long long begin,commands;
};
void AfterStep(const StepCost& cost) noexcept;
void Report() noexcept;
}  // namespace crew::perfbodies
