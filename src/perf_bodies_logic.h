#pragma once
#include <algorithm>
#include <cstdint>

namespace crew::perfbodies {
enum class Kind : unsigned char { fixed,keyframed,moving,count };
enum class Reach : unsigned char { near100,near300,near800,beyond,count };
constexpr float kStillLinear=0.1f,kStillAngular=0.1f;
constexpr unsigned kOwners=2048,kClasses=128,kBurstOwners=12,kBurstPairs=8,kBurstBodies=8192,kBurstVisits=2000000;
constexpr unsigned kOther=kOwners+1;
constexpr unsigned kBurstProbes=2000000;

// One allowance per snapshot, including unsuccessful slots and repeated hits.
struct ProbeBudget {
    unsigned left=kBurstProbes;
    bool Take() noexcept {
        if(!left)return false;
        --left;
        return true;
    }
};

struct Body {
    std::uint32_t index,owner;
    Kind kind;
    std::uint8_t quality;
    bool active,still;
    Reach reach;
    float lo[3],hi[3];
    bool boxed;
    std::uint8_t layer;
    unsigned seen=~0u;
    unsigned parent,size;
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

struct Membership {
    unsigned layers,kinds[3];
    unsigned seen=~0u;
    void Add(const Body& b) noexcept {
        ++kinds[static_cast<unsigned>(b.kind)];
        layers|=1u<<b.layer;
        seen=(std::min)(seen,b.seen);
    }
};
struct Crowd : Membership {
    std::uint32_t owner;
    unsigned bodies,overlaps,self;
};
struct Pair { std::uint32_t a,b; unsigned overlaps,layersA,layersB; float depth; };
struct CachePair { std::uint32_t a,b; unsigned caches,layersA,layersB; };
// Preserve the body slots for ordering and the original owner identities
// separately. Many rigid bodies can belong to one object.
struct CompoundPair {
    unsigned a,b,childrenA,childrenB;
    std::uint64_t product;
    float depth;
    unsigned ownerA,ownerB,filterA,filterB;
    bool SameGroup() const noexcept {
        const auto group=(filterA>>15)&0xFFFFu;
        return group && group==((filterB>>15)&0xFFFFu);
    }
};
struct Caches {
    bool ok,cut;
    unsigned total,strangers,walked;
    CachePair pairs[kBurstPairs];
    CachePair classes[12];
    CompoundPair compounds[kBurstPairs];
    bool unreadable;
    unsigned rest;
};
struct Overlaps {
    unsigned bodies,visits,total,cluster,unknownSelf;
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
inline bool More(const CompoundPair& x,const CompoundPair& y) noexcept {
    if(x.product!=y.product)return x.product>y.product;
    return x.a!=y.a ? x.a<y.a : x.b<y.b;
}
inline bool More(const CachePair& x,const CachePair& y) noexcept {
    if(x.caches!=y.caches)return x.caches>y.caches;
    return x.a!=y.a ? x.a<y.a : x.b<y.b;
}
template<class T,unsigned N>
inline void Rank(T (&best)[N],T value) noexcept {
    if(!More(value,best[N-1]))return;
    unsigned i=N-1;
    while(i && More(value,best[i-1])){best[i]=best[i-1];--i;}
    best[i]=value;
}

// Zero is a real owner, so only the count can denote an unused slot.
inline bool AddPair(Pair (&table)[1024],const Body& x,const Body& y,ProbeBudget& budget) noexcept {
    const auto& left=x.owner<y.owner ? x : y;
    const auto& right=x.owner<y.owner ? y : x;
    const unsigned a=left.owner,b=right.owner;
    unsigned slot=((a*0x9E3779B1u)^(b*0x85EBCA77u))>>22;
    for(unsigned n=0;n<1024;++n,slot=(slot+1)&1023u) {
        if(!budget.Take())return false;
        auto& p=table[slot];
        if(p.overlaps && (p.a!=a || p.b!=b))continue;
        p.a=a;p.b=b;
        ++p.overlaps;
        p.layersA|=1u<<left.layer;
        p.layersB|=1u<<right.layer;
        float depth=(std::min)(x.hi[0],y.hi[0])-(std::max)(x.lo[0],y.lo[0]);
        for(unsigned d=1;d<3;++d)
            depth=(std::min)(depth,(std::min)(x.hi[d],y.hi[d])-(std::max)(x.lo[d],y.lo[d]));
        p.depth=(std::max)(p.depth,depth);
        return true;
    }
    return false;
}

inline unsigned Root(Body* bodies,unsigned i) noexcept {
    while(bodies[i].parent!=i) {
        bodies[i].parent=bodies[bodies[i].parent].parent;
        i=bodies[i].parent;
    }
    return i;
}

inline void Sweep(Body* bodies,unsigned count,Overlaps& out,ProbeBudget& budget) noexcept {
    out={};
    if(count>kBurstBodies){count=kBurstBodies;out.cut=true;}
    Crowd owners[kOther+1]{};
    Pair table[1024]{};
    for(unsigned i=0;i<count;++i) {
        const auto& b=bodies[i];
        if(b.owner==kOther)out.cut=true;
        if(!b.boxed)continue;
        auto& c=owners[b.owner];
        c.owner=b.owner;
        ++c.bodies;
        c.Add(b);
        bodies[out.bodies++]=b;
    }
    std::sort(bodies,bodies+out.bodies,[](const Body& x,const Body& y) {
        return x.lo[0]!=y.lo[0] ? x.lo[0]<y.lo[0] : x.index<y.index;
    });
    for(unsigned i=0;i<out.bodies;++i) {
        bodies[i].parent=i;
        bodies[i].size=1;
    }
    // Bound even rejected candidates: long, thin boxes can share the entire X interval.
    bool stop=!budget.left;
    if(stop)out.cut=true;
    for(unsigned i=0;i<out.bodies && !stop;++i) {
        const auto& a=bodies[i];
        for(unsigned j=i+1;j<out.bodies && !stop;++j) {
            const auto& b=bodies[j];
            if(b.lo[0]>a.hi[0])break;
            if(out.visits==kBurstVisits){out.cut=stop=true;break;}
            ++out.visits;
            if(!a.active && !b.active)continue;
            if(a.lo[1]>b.hi[1] || b.lo[1]>a.hi[1] || a.lo[2]>b.hi[2] || b.lo[2]>a.hi[2])continue;
            if(a.owner==b.owner) {
                // The overflow bucket can hold unrelated objects.
                if(a.owner==kOther)++out.unknownSelf;
                else ++owners[a.owner].self;
            } else {
                if(!AddPair(table,a,b,budget)){out.cut=stop=true;break;}
                if(!budget.left)out.cut=stop=true;
                ++owners[b.owner].overlaps;
            }
            ++owners[a.owner].overlaps;
            ++out.total;
            // A moving platform must not join unrelated awake groups.
            if(a.active && b.active && a.kind==Kind::moving && b.kind==Kind::moving) {
                unsigned x=Root(bodies,i),y=Root(bodies,j);
                if(x==y)continue;
                if(bodies[x].size<bodies[y].size)std::swap(x,y);
                bodies[y].parent=x;
                bodies[x].size+=bodies[y].size;
                out.cluster=(std::max)(out.cluster,bodies[x].size);
            }
        }
    }
    // The top list alone loses self overlaps from less crowded objects.
    for(const auto& c:owners)if(c.overlaps)Rank(out.crowds,c);
    for(const auto& c:out.crowds)if(c.overlaps)owners[c.owner]={};
    for(const auto& c:owners) {
        auto& rest=out.remaining;
        rest.bodies+=c.bodies;
        rest.overlaps+=c.overlaps;
        rest.self+=c.self;
        rest.layers|=c.layers;
        rest.seen=(std::min)(rest.seen,c.seen);
        for(unsigned k=0;k<3;++k)rest.kinds[k]+=c.kinds[k];
    }
    for(const auto& p:table)if(p.overlaps)Rank(out.pairs,p);
}

enum class Shot : unsigned char { none,begin,hold,end };
struct Watch {
    Shot Take(double ms,double nowMs) noexcept {
        if(high==3) {
            const bool quiet=ms<40. && (ms<=8. || (base>=0. && ms<=2.*base));
            low=quiet ? low+1 : 0;
            if(low==30) {
                ClearWindow();
                return Shot::end;
            }
            if(holds<4 && nowMs-last>=5000.) {
                ++holds;
                last=nowMs;
                return Shot::hold;
            }
            return Shot::none;
        }
        if(taken==12)return Shot::none;
        // Candidates never enter the ring. Check its newest timestamp before
        // testing the threshold, and expire isolated absolute highs even if empty.
        if((used && nowMs-samples[(next+511)%512].time>5000.) || (high && nowMs-last>5000.))
            ClearWindow();
        // Exclude even the candidate steps so a long event cannot raise its own threshold.
        if(ms>=40. || (base>=0. && ms>8. && ms>3.*base)) {
            last=nowMs;
            if(++high<3)return Shot::none;
            ++taken;
            holds=0;
            return Shot::begin;
        }
        high=0;
        Record(ms,nowMs);
        return Shot::none;
    }
    void Reset() noexcept { *this={}; }
    double Baseline() const noexcept { return base; }

private:
    struct Sample { double ms,time; };
    Sample samples[512]{};
    unsigned high=0,low=0,holds=0,taken=0,used=0,next=0,pending=0;
    double base=-1.,last=0.;

    void ClearWindow() noexcept {
        high=low=used=next=pending=0;
        base=-1.;
    }
    void Record(double ms,double nowMs) noexcept {
        samples[next]={ms,nowMs};
        next=(next+1)%512;
        if(used<512)++used;
        if(++pending<30)return;
        pending=0;
        double values[512];
        unsigned n=0;
        for(unsigned i=0;i<used;++i)
            if(nowMs-samples[i].time<=5000.)values[n++]=samples[i].ms;
        if(n<60){base=-1.;return;}
        auto* mid=values+n/2;
        std::nth_element(values,mid,values+n);
        base=n%2 ? *mid : (*mid+*std::max_element(values,mid))*0.5;
    }
};
}  // namespace crew::perfbodies
