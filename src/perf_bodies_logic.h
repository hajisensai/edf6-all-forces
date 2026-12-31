#pragma once
#include <algorithm>
#include <cstdint>

namespace crew::perfbodies {
enum class Kind : unsigned char { fixed,keyframed,moving,count };
enum class Reach : unsigned char { near100,near300,near800,beyond,count };
constexpr float kStillLinear=0.1f,kStillAngular=0.1f;
constexpr unsigned kOwners=2048,kClasses=128,kBurstOwners=12,kBurstPairs=8,kBurstBodies=8192,kBurstVisits=2000000;
constexpr unsigned kOther=kOwners+1;

struct Body {
    std::uint32_t index,owner;
    Kind kind;
    std::uint8_t quality;
    bool active,still;
    Reach reach;
    float lo[3],hi[3];
    bool boxed;
};

struct Tally {
    unsigned total,broadphase,kinds[3];
    unsigned active[3],stillActive[3];
    unsigned activeReach[4],stillReach[4];
    unsigned quality[16];

    // A missing box does not imply absence from the broad phase.
    void Add(const Body& body) noexcept {
        ++total;
        ++broadphase;
        const unsigned k=static_cast<unsigned>(body.kind);
        ++kinds[k];
        if(!body.active)return;
        ++active[k];
        if(body.still)++stillActive[k];
        if(body.kind!=Kind::moving)return;
        const unsigned r=static_cast<unsigned>(body.reach);
        ++activeReach[r];
        if(body.still)++stillReach[r];
        ++quality[body.quality<15 ? body.quality : 15];
    }
};

struct Crowd { std::uint32_t owner; unsigned bodies,overlaps,self; };
struct Pair { std::uint32_t a,b; unsigned overlaps; };
struct Overlaps {
    unsigned bodies,visits,total;
    bool cut;
    Crowd crowds[kBurstOwners];
    Pair pairs[kBurstPairs];
    Crowd remaining;
};

inline bool More(const Crowd& x,const Crowd& y) noexcept {
    return x.overlaps!=y.overlaps ? x.overlaps>y.overlaps : x.owner<y.owner;
}
inline bool More(const Pair& x,const Pair& y) noexcept {
    if(x.overlaps!=y.overlaps)return x.overlaps>y.overlaps;
    return x.a!=y.a ? x.a<y.a : x.b<y.b;
}
template<class T,unsigned N>
inline void Rank(T (&best)[N],T value) noexcept {
    if(!value.overlaps || !More(value,best[N-1]))return;
    unsigned i=N-1;
    while(i && More(value,best[i-1])){best[i]=best[i-1];--i;}
    best[i]=value;
}

// Zero is a real owner, so only the count can denote an unused slot.
inline bool AddPair(Pair (&table)[1024],unsigned a,unsigned b) noexcept {
    if(a>b)std::swap(a,b);
    unsigned slot=((a*0x9E3779B1u)^(b*0x85EBCA77u))>>22;
    for(unsigned n=0;n<1024;++n,slot=(slot+1)&1023u) {
        auto& p=table[slot];
        if(!p.overlaps){p={a,b,1};return true;}
        if(p.a==a && p.b==b){++p.overlaps;return true;}
    }
    return false;
}

inline void Sweep(Body* bodies,unsigned count,Overlaps& out) noexcept {
    out={};
    if(count>kBurstBodies){count=kBurstBodies;out.cut=true;}
    Crowd owners[kOther+1]{};
    Pair table[1024]{};
    for(unsigned i=0;i<count;++i) {
        const auto& b=bodies[i];
        if(!b.boxed)continue;
        auto& c=owners[b.owner];
        c.owner=b.owner;
        ++c.bodies;
        bodies[out.bodies++]=b;
    }
    std::sort(bodies,bodies+out.bodies,[](const Body& x,const Body& y) {
        return x.lo[0]!=y.lo[0] ? x.lo[0]<y.lo[0] : x.index<y.index;
    });
    // Bound even rejected candidates: long, thin boxes can share the entire X interval.
    bool stop=false;
    for(unsigned i=0;i<out.bodies && !stop;++i) {
        const auto& a=bodies[i];
        for(unsigned j=i+1;j<out.bodies;++j) {
            const auto& b=bodies[j];
            if(b.lo[0]>a.hi[0])break;
            if(out.visits==kBurstVisits){out.cut=stop=true;break;}
            ++out.visits;
            if(!a.active && !b.active)continue;
            if(a.lo[1]>b.hi[1] || b.lo[1]>a.hi[1] || a.lo[2]>b.hi[2] || b.lo[2]>a.hi[2])continue;
            if(a.owner==b.owner) {
                ++owners[a.owner].self;
            } else {
                if(!AddPair(table,a.owner,b.owner)){out.cut=stop=true;break;}
                ++owners[b.owner].overlaps;
            }
            ++owners[a.owner].overlaps;
            ++out.total;
        }
    }
    // The top list alone loses self overlaps from less crowded objects.
    for(const auto& c:owners) {
        Rank(out.crowds,c);
        out.remaining.bodies+=c.bodies;
        out.remaining.overlaps+=c.overlaps;
        out.remaining.self+=c.self;
    }
    for(const auto& c:out.crowds) {
        out.remaining.bodies-=c.bodies;
        out.remaining.overlaps-=c.overlaps;
        out.remaining.self-=c.self;
    }
    for(const auto& p:table)Rank(out.pairs,p);
}

struct Trigger {
    unsigned consecutive=0,taken=0;
    double last=0.;
    bool Take(double ms,double nowMs) noexcept {
        if(ms<40.){consecutive=0;return false;}
        if(consecutive<3)++consecutive;
        if(consecutive<3 || taken>=12 || (taken && nowMs-last<5000.))return false;
        last=nowMs;
        ++taken;
        return true;
    }
    void Reset() noexcept { *this={}; }
};
}  // namespace crew::perfbodies
