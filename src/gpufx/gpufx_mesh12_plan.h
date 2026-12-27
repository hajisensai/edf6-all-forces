// Joint depth admission uses the same complete-view horizon as the
// standalone field pass. It predicts an eligible *run*, never reorders
// a command or holds a scene callback across a native boundary.
#pragma once
#include "gpufx_field12.h"
#include "gpufx_mesh12.h"
#include <cstdint>

namespace crew::mesh12 {
struct Work {
    std::uint64_t draws=0,indices=0,owners=0;
    void Add(unsigned count,bool first) noexcept {++draws;indices+=count;owners+=first;}
    // One contribution for each real draw and one for each average
    // draw's worth of indices in this camera. All units are observed.
    unsigned Score(std::uint64_t average) const noexcept {
        const auto value=draws+(average ? indices/average : 0);
        return value>UINT32_MAX ? UINT32_MAX : unsigned(value);
    }
    unsigned PerOwner(std::uint64_t average) const noexcept {
        if(!owners)return 1;
        const auto score=Score(average);
        return score<=owners ? 1u : unsigned((score+owners/2)/owners);
    }
};
struct Weights : field12::SpanPreference {
    unsigned model=1,field=1;
    std::uint64_t average=0;
};
struct DensePlan {
    Weights* history=nullptr;
    Work model{},field{},run{},peak{},picked{};
    unsigned active=0,chosen=0,passed=0,blocks=0,scans=0;
    std::size_t index=0,first=0,end=0;
    bool open=false,eligible=false,armed=false,owner=false,rangeValid=false,any=false;
    DispatchKind action=DispatchKind::other;

    void Start(Weights* h) noexcept {*this={};history=h;}
    // Select the largest predicted ordered run in the current list.
    // Unknown draws are absolute barriers; appends are left in place.
    // After one handoff, counters alone observe the rest of the view.
    template<class Classify>
    void Block(std::size_t count,bool available,Classify classify) noexcept {
        open=true;++blocks;
        first=end=index=0;eligible=owner=armed=any=false;rangeValid=available;
        action=DispatchKind::other;
        if(!available || !history || !count || count>65536)return;
        ++scans;
        std::size_t start=0;
        std::uint64_t value=0,best=0;
        for(std::size_t i=0;i<count;++i) {
            const auto kind=classify(i);
            if(kind==DispatchKind::other){value=0;continue;}
            if(kind==DispatchKind::queue)continue;
            if(!value)start=i;
            value+=kind==DispatchKind::actor ? history->model : history->field;
            if(value>best){best=value;first=start;end=i+1;}
        }
        if(!best)return;
        eligible=history->Accept(active+1,best>UINT32_MAX ? UINT32_MAX : unsigned(best));
        if(!eligible)++passed;
    }
    void CloseRun() noexcept {
        if(history && run.draws) {
            const auto a=run.Score(history->average),b=peak.Score(history->average);
            if(a>b || (a==b && run.indices>peak.indices))peak=run;
        }
        run={};
    }
    // A changed owner/list disarms only the hint. A new run cannot
    // inherit a previous owner's ticket, even on the same command list.
    void Enter(DispatchKind kind,bool matched) noexcept {
        action=kind;
        if(!open)return;
        if(!matched)rangeValid=false;
        if(kind==DispatchKind::other || !matched)CloseRun();
        owner=kind==DispatchKind::actor || kind==DispatchKind::terrain;
        armed=owner && rangeValid && eligible && index>=first && index<end;
        ++index;
    }
    void Observe(unsigned count,bool terrain) noexcept {
        if(!open || action!=(terrain ? DispatchKind::terrain : DispatchKind::actor))return;
        (terrain ? field : model).Add(count,owner);
        run.Add(count,owner);owner=false;any=true;
    }
    void Handoff(unsigned draws,unsigned indices,unsigned owners) noexcept {
        if(!open || !draws)return;
        picked={draws,indices,owners};
        chosen=active+1;
    }
    void EndBlock() noexcept {
        if(!open)return;
        CloseRun();active+=any;
        open=owner=armed=eligible=rangeValid=any=false;
        action=DispatchKind::other;
    }
    void Learn() noexcept {
        EndBlock();
        if(!history)return;
        const auto draws=model.draws+field.draws;
        const auto average=draws ? (model.indices+field.indices)/draws : 0;
        history->average=average;
        history->model=model.PerOwner(average);history->field=field.PerOwner(average);
        history->Observe(active,peak.Score(average));
        history=nullptr;
    }
};
} // namespace crew::mesh12
