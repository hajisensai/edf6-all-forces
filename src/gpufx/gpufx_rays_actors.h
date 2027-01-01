#pragma once
#include "gpufx_rays_pages.h"
#include <algorithm>

namespace crew::gpufx::rays {
// A frame has a guaranteed descriptor prefix, an independent terrain span
// and a page-write area. First reuse the unoccupied end of the terrain span.
// Grow only that retired ring slot if the two full payloads overlap.
struct ActorLayout {
    unsigned count=0;
    std::size_t offset=0;
    bool tail=false,external=false;
};
constexpr unsigned kDescriptorBytes=64;
constexpr unsigned kDescriptorPage=1024;
constexpr unsigned kActorExtras=kPageInstances+2;
constexpr std::size_t kActorOffset=320;
constexpr std::size_t kTerrainOffset=512+(kBaseInstances+kPageInstances)*kDescriptorBytes;
constexpr std::size_t kTerrainEnd=kTerrainOffset+kMaxExtra*sizeof(Triangle);
constexpr std::size_t kSlotBytes=kTerrainEnd+kPageWriteSlots*kPageFaces*sizeof(LocalFace);
template<class Grow>
ActorLayout PlaceActors(unsigned request,unsigned limit,unsigned others,std::size_t worldBytes,
                        unsigned& reserved,Grow grow) noexcept {
    const auto count=(std::min)(request,limit);
    const auto tableBytes=std::size_t(count+others)*kDescriptorBytes;
    if(count<=kBaseInstances)return {count,kActorOffset,false};
    if(kTerrainOffset+worldBytes+tableBytes<=kTerrainEnd)return {count,kTerrainEnd-tableBytes,true};
    if(reserved<count) {
        const auto desired=((count+kDescriptorPage-1)/kDescriptorPage)*kDescriptorPage;
        if(grow(desired))reserved=desired;
    }
    if(reserved>=count)return {count,0,false,true};
    if(reserved>kBaseInstances)return {reserved,0,false,true};
    return {kBaseInstances,kActorOffset,false};
}
// Fence values never restart at a map boundary. A submitted frame may
// outlive its old world but can never supply history for the next one.
struct SceneLifetime {
    std::uint64_t lastRetired=0;
    void End(std::uint64_t serial) noexcept {lastRetired=(std::max)(serial,lastRetired);}
    bool Current(std::uint64_t signal) const noexcept {return signal>lastRetired;}
    bool CanRelease(std::uint64_t signal,std::uint64_t done) const noexcept {
        return done!=UINT64_MAX && signal<=lastRetired && signal<=done;
    }
};
// The TLAS has room for the visible mesh, world mesh and a full set
// of base placements. An unused base slot can hold an additional pose.
// Request an optional tree only when the actual combined view is larger.
constexpr unsigned TopGrowth(unsigned actors,unsigned poses,unsigned capacity,unsigned others) noexcept {
    if(actors>capacity || others>kActorExtras || poses>kMaxInstances)return 0;
    const unsigned total=actors+poses+others;
    if(total<=capacity+kActorExtras)return 0;
    const unsigned slots=total-kActorExtras;
    return ((slots+kDescriptorPage-1)/kDescriptorPage)*kDescriptorPage;
}
// The mandatory actors and base pages are placed first. Optional poses
// borrow only free TLAS entries. A failed grow keeps the original layout.
template<class Grow>
ActorLayout AddStaticPoses(ActorLayout core,unsigned wanted,unsigned limit,unsigned others,
                           std::size_t worldBytes,unsigned& reserved,Grow grow) noexcept {
    if(!wanted || core.count>limit || others>kActorExtras)return core;
    const auto unused=kActorExtras-others;
    const auto request=core.count+(std::min)(wanted,limit+unused-core.count);
    const auto shared=request>kBaseInstances ? (std::min)(unused,request-kBaseInstances) : 0u;
    auto expanded=PlaceActors(request-shared,limit,others+shared,worldBytes,reserved,grow);
    expanded.count+=shared;
    return expanded.count>core.count ? expanded : core;
}
struct ActorReceipt {
    std::weak_ptr<const ActorBatch> owner;
    std::uint64_t signal=0;
    unsigned delivered=0,extra=0;
    void Submit(const ActorSnapshot& batch,unsigned accepted,unsigned queued,std::uint64_t value,
                ActorCoverage& stats) noexcept {
        const auto requested=batch ? (std::max)(accepted,batch->requested) : accepted;
        const auto priority=batch && batch->requested ? batch->priority : (std::min)(accepted,kBaseInstances);
        owner=batch;signal=value;delivered=queued;extra=queued>priority ? queued-priority : 0;
        stats.requested+=requested;stats.submitted+=queued;stats.extra+=extra;
        stats.lost+=requested-queued;
        stats.limited+=requested>queued ? 1u : 0u;
        stats.expanded+=(extra && requested==queued) ? 1u : 0u;
        stats.peak=(std::max)(stats.peak,queued);
    }
    void Retire(std::uint64_t done,ActorCoverage& stats) noexcept {
        if(!signal || done<signal || done==UINT64_MAX)return;
        stats.completed+=delivered;stats.extraCompleted+=extra;
        if(auto batch=owner.lock()) {
            auto prior=batch->confirmed.count.load(std::memory_order_relaxed);
            while(prior<delivered && !batch->confirmed.count.compare_exchange_weak(
                prior,delivered,std::memory_order_relaxed)) {}
        }
        owner.reset();signal=0;
    }
};
} // namespace crew::gpufx::rays
