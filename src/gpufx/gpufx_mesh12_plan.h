// Joint depth admission uses the same complete-view horizon as the
// standalone field pass. It predicts an eligible *run*, never reorders
// a command or holds a scene callback across a native boundary.
#pragma once
#include "gpufx_field12.h"
#include "gpufx_mesh12.h"
#include <cstdint>
#include <memory>
#include <new>
#include <utility>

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
// An address is only an opaque scheduling hint for this camera. It is
// never dereferenced or used to authenticate a draw. The previous table
// is read-only until the complete current view has been observed.
struct OwnerTable {
    struct Entry {
        std::uintptr_t key=0;
        DispatchKind kind=DispatchKind::other;
        Work work{};
    };
    static constexpr unsigned slots=2048;
    std::unique_ptr<Entry[]> entries;
    void Clear() noexcept {
        if(!entries)entries.reset(new(std::nothrow) Entry[slots]);
        else for(unsigned i=0;i<slots;++i)entries[i]={};
    }
    Work* Find(const void* owner,DispatchKind kind,bool create) noexcept {
        const auto key=reinterpret_cast<std::uintptr_t>(owner);
        if(!key || !entries)return nullptr;
        const auto hash=unsigned(((key>>4)*0x9e3779b97f4a7c15ull)>>53);
        for(unsigned i=0;i<8;++i) {
            auto& item=entries[(hash+i)&(slots-1)];
            if(!item.key) {
                if(!create)return nullptr;
                item.key=key;item.kind=kind;
            }
            if(item.key==key && item.kind==kind)return &item.work;
        }
        // In a crowded table the category estimate remains available.
        return nullptr;
    }
};
// Predict only which of the available GPU allocators to leave free.
// A prediction never changes the order, draw count or original inputs.
struct DepthReservations {
    static constexpr unsigned capacity=DepthAdmission::slots;
    struct Segment {
        std::size_t first=0,end=0;
        std::uint64_t score=0;
    };
    Segment best[capacity]{};
    void Note(std::size_t first,std::size_t end,std::uint64_t score) noexcept {
        if(!score || end<=first)return;
        Segment value{first,end,score};
        for(auto& slot:best) {
            // Equal work retains original ordering at no extra cost.
            if(value.score>slot.score || (value.score==slot.score && value.first<slot.first))std::swap(slot,value);
            if(!value.score)return;
        }
    }
    unsigned Ahead(std::size_t current) const noexcept {
        unsigned keep=0;
        for(const auto& segment:best) {
            if(!segment.score || (segment.first<=current && current<segment.end))break;
            if(segment.first>current && keep+1<capacity)++keep;
        }
        return keep;
    }
};
struct Weights : field12::SpanPreference {
    bool crowded=false;
    OwnerTable prior;
    unsigned model=1,field=1;
    std::uint64_t average=0;
};
struct DensePlan {
    Weights* history=nullptr;
    Work model{},field{},run{},peak{},picked{};
    OwnerTable current;
    DepthReservations priorities{};
    bool crowded=false;
    Work* measuring=nullptr;
    unsigned hits=0,lookups=0;
    unsigned active=0,chosen=0,passed=0,blocks=0,scans=0;
    std::size_t index=0,first=0,end=0;
    bool open=false,eligible=false,armed=false,owner=false,rangeValid=false,any=false;
    DispatchKind action=DispatchKind::other;

    void Start(Weights* h) noexcept {
        auto recycle=std::move(current);
        *this={};history=h;current=std::move(recycle);
        if(h)current.Clear();
    }
    // Select the largest predicted ordered run in the current list.
    // Unknown draws are absolute barriers; appends are left in place.
    // Rank the remaining groups separately in pressure-limited views.
    template<class Classify>
    void Block(std::size_t count,bool available,Classify classify) noexcept {
        Block(count,available,classify,[](std::size_t){return nullptr;});
    }
    template<class Classify,class Identity>
    void Block(std::size_t count,bool available,Classify classify,Identity identity) noexcept {
        open=true;++blocks;
        first=end=index=0;eligible=owner=armed=any=false;rangeValid=available;
        priorities={};action=DispatchKind::other;
        if(!available || !history || !count || count>65536)return;
        ++scans;
        std::size_t start=0;
        std::uint64_t value=0,best=0;
        for(std::size_t i=0;i<count;++i) {
            const auto kind=classify(i);
            if(kind==DispatchKind::other){priorities.Note(start,i,value);value=0;continue;}
            if(kind==DispatchKind::queue)continue;
            if(!value)start=i;
            const auto* recent=history->prior.Find(identity(i),kind,false);
            ++lookups;
            if(recent && recent->draws) {
                ++hits;value+=recent->PerOwner(history->average);
            } else value+=kind==DispatchKind::actor ? history->model : history->field;
            if(value>best){best=value;first=start;end=i+1;}
        }
        priorities.Note(start,count,value);
        if(!best)return;
        eligible=history->Accept(active+1,best>UINT32_MAX ? UINT32_MAX : unsigned(best));
        if(!eligible)++passed;
    }
    unsigned Keep(bool mandatory) const noexcept {
        const auto hold=mandatory ? 1u : 0u;
        if(!history || !history->crowded || !rangeValid || !owner || !index)return hold;
        const auto ahead=priorities.Ahead(index-1);
        return ahead>hold ? ahead : hold;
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
    void Enter(DispatchKind kind,bool matched,const void* token=nullptr) noexcept {
        action=kind;
        if(!open)return;
        if(!matched)rangeValid=false;
        if(kind==DispatchKind::other || !matched)CloseRun();
        owner=kind==DispatchKind::actor || kind==DispatchKind::terrain;
        measuring=owner && matched ? current.Find(token,kind,true) : nullptr;
        armed=owner && rangeValid && eligible && index>=first && index<end;
        ++index;
    }
    void Observe(unsigned count,bool terrain) noexcept {
        if(!open || action!=(terrain ? DispatchKind::terrain : DispatchKind::actor))return;
        (terrain ? field : model).Add(count,owner);
        if(measuring)measuring->Add(count,owner);
        run.Add(count,owner);owner=false;any=true;
    }
    void Handoff(unsigned draws,unsigned indices,unsigned owners) noexcept {
        if(!open || !draws)return;
        picked={draws,indices,owners};
        chosen=active+1;
    }
    void EndBlock() noexcept {
        if(!open)return;
        CloseRun();active+=any;measuring=nullptr;
        open=owner=armed=eligible=rangeValid=any=false;
        action=DispatchKind::other;
    }
    void Learn() noexcept {
        EndBlock();
        if(!history)return;
        const auto draws=model.draws+field.draws;
        const auto average=draws ? (model.indices+field.indices)/draws : 0;
        history->crowded=crowded;
        history->average=average;
        history->model=model.PerOwner(average);history->field=field.PerOwner(average);
        history->Observe(active,peak.Score(average));
        history->prior.entries.swap(current.entries);
        history=nullptr;
    }
};
} // namespace crew::mesh12
