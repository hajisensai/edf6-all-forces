// Work on the simulation thread only. The nearest legacy roots keep their
// exact ordering, scan limit and priority. A second pass can use the free
// instance capacity for rejected raw probes and the sun's outer reach.
#pragma once
#include "gpufx_world_geometry.h"

namespace crew::gpufx::worldgeo {
constexpr unsigned kActorRoots=rays::kSupplementSlots;
constexpr unsigned kActorModelSlots=16;
constexpr unsigned kWaitingRoots=rays::kMaxInstances/kActorModelSlots;
inline bool NearActor(float d2) noexcept {return d2<=kActorReach*kActorReach;}
enum class ActorPass : unsigned {standard,primary,supplement};

// No native pointer may escape this function-local candidate set. Reserve
// only on demand. The bound follows directly from the cost of querying
// the native model table, including roots without any usable skeleton.
template<class Candidate>
struct ActorFrontier {
    std::array<Candidate,kActorRoots> first;
    std::vector<Candidate> pending;
    unsigned count=0,nearCount=0,outerCount=0,dropped=0;
    bool failed=false;
    void Defer(const Candidate& c,std::size_t estimate) noexcept {
        if(failed){++dropped;return;}
        if(pending.size()==kWaitingRoots) {
            ++dropped;
            if(!(c<pending.front()))return;
            std::pop_heap(pending.begin(),pending.end());
            pending.back()=c;
            std::push_heap(pending.begin(),pending.end());
            return;
        }
        try {
            if(!pending.capacity())pending.reserve((std::min<std::size_t>)(estimate,kWaitingRoots));
            pending.push_back(c);
            if(pending.size()==kWaitingRoots)std::make_heap(pending.begin(),pending.end());
        } catch(...) {failed=true;++dropped;}
    }
    void Offer(Candidate c,std::size_t estimate) noexcept {
        c.order=nearCount+outerCount;
        if(!NearActor(c.d2)) {++outerCount;Defer(c,estimate);return;}
        ++nearCount;
        if(count==kActorRoots) {
            if(!(c<first[0])){Defer(c,estimate);return;}
            Defer(first[0],estimate);
            std::pop_heap(first.begin(),first.end());--count;
        }
        first[count++]=c;
        std::push_heap(first.begin(),first.begin()+count);
    }
    void Order() noexcept {
        std::sort_heap(first.begin(),first.begin()+count);
        std::sort(pending.begin(),pending.end());
    }
};

// Raw model indices are not GPU descriptors. Spend only the *unused*
// descriptor count on additional native work, once. Empty skeletons are
// charged too. A partial primary rig resumes at its first unread bone.
struct ActorScanBudget {
    unsigned primary=0,extra=0,metadata=0,remaining=0;
    bool extended=false;
    void Extend(unsigned used) noexcept {
        if(extended)return;
        extended=true;
        remaining=used<rays::kMaxInstances ? rays::kMaxInstances-used : 0u;
    }
    bool BeginRoot(bool legacy,unsigned used) noexcept {
        if(legacy && primary<rays::kMaxInstances && !extended)return true;
        Extend(used);
        if(remaining<=kActorModelSlots)return false;
        metadata+=kActorModelSlots;remaining-=kActorModelSlots;
        return true;
    }
    unsigned Take(unsigned count,unsigned used) noexcept {
        if(!extended && primary<rays::kMaxInstances) {
            const auto n=(std::min)(count,rays::kMaxInstances-primary);
            primary+=n;return n;
        }
        Extend(used);
        const auto n=(std::min)(count,remaining);
        remaining-=n;extra+=n;return n;
    }
    unsigned Inspected() const noexcept {return primary+extra;}
};
} // namespace crew::gpufx::worldgeo
