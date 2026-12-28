// CPU scheduling only. Model addresses are never dereferenced here.
// An observed sequence cannot authorize rendering. Every live row is
// still checked against the proof's shader, geometry and resource seal.
#pragma once
#include <cstddef>
#include <cstdint>

namespace crew::mesh12::opaque {
enum class Role { actor,append,barrier };

// The stock loop visits each entry once, in order. A ticket belongs to
// one direct AnimationModel call. Its absence, an extra LOD or a change
// to the commander is a boundary even if the next shader is identical.
struct Order {
    const void* commander=nullptr;
    const void* context=nullptr;
    const void* pending=nullptr;
    const void* const* list=nullptr;
    std::size_t next=0,length=0;
    unsigned issued=0,consumed=0;
    bool started=false,valid=false,ticket=false;
    bool obscured=false;
    static constexpr std::size_t maxLength=65536;

    bool Before(const void* system,const void* native,const void* const* entries,
                std::size_t size,const void* object,Role role) noexcept {
        if(!started) {
            started=true;
            commander=system;context=native;list=entries;length=size;
            valid=system && native && entries && size && size<=maxLength;
        }
        valid=valid && system==commander && native==context && entries==list && size==length &&
              next<length && object && entries[next]==object;
        if(valid)++next;
        const bool contiguous=valid && !ticket && role!=Role::barrier;
        ticket=valid && role==Role::actor;
        issued+=ticket;
        pending=ticket ? object : nullptr;
        return contiguous;
    }
    const void* Consume(const void* native,int pass) noexcept {
        const auto* matched=ticket && native==context && pass==1 ? pending : nullptr;
        consumed+=matched!=nullptr;
        ticket=false;pending=nullptr;
        return matched;
    }
};

// Negative evidence needs a complete ordered visit. A partial command,
// a masked callback, a missing actor ticket or multiple lists cannot
// establish that an old pair is gone from the view.
struct Visit {
    unsigned lists=0,expected=0,entries=0,actors=0,consumed=0;
    bool known=false;
    void Finish(const Order& order) noexcept {
        ++lists;
        known=order.started && order.valid && !order.obscured && !order.ticket;
        expected=unsigned(order.length);entries=unsigned(order.next);
        actors=order.issued;consumed=order.consumed;
    }
    bool Complete() const noexcept {
        return lists==1 && known && expected && expected==entries && actors && actors==consumed;
    }
};

struct Row {
    const void* level=nullptr;
    unsigned ordinal=0,indices=0;
    const void* actor=nullptr;
    bool Matches(const void* value,unsigned draw,unsigned n,const void* model) const noexcept {
        return value==level && draw==ordinal && n==indices && actor==model;
    }
};
struct Choice {
    // Eight sampler slots per row. Split discovery at the physical
    // heap limit before attempting a transaction, never during one.
    static constexpr unsigned capacity=256;
    static constexpr std::uint64_t basis=14695981039346656037ull;
    unsigned count=0,program=0,models=0;
    std::uint64_t indices=0,signature=basis;
    Row rows[capacity]{};
    void Clear() noexcept {count=program=models=0;indices=0;signature=basis;}
    bool Starts(const void* value,unsigned draw,const void* actor=nullptr) const noexcept {
        return count && rows[0].level==value && rows[0].ordinal==draw && rows[0].actor==(actor ? actor : value);
    }
    bool Contains(const void* model) const noexcept {
        for(unsigned i=0;i<count;++i)if(rows[i].actor==model)return true;
        return false;
    }
    bool NextModel(unsigned taken) const noexcept {
        return taken && taken<count && rows[taken].ordinal==0;
    }
    unsigned Split() const noexcept {
        // Split only between distinct, complete model callbacks. A
        // repeated object already ended the run during discovery.
        if(models<2)return 0;
        unsigned left=models/2;
        for(unsigned i=1;i<count;++i)if(!rows[i].ordinal && --left==0)return i;
        return 0;
    }
    bool Matches(unsigned taken,const void* value,unsigned draw,unsigned n,const void* actor=nullptr) const noexcept {
        return taken<count && rows[taken].Matches(value,draw,n,actor ? actor : value);
    }
    bool Same(const Choice& b) const noexcept {
        if(!count || count!=b.count || indices!=b.indices || program!=b.program ||
           models!=b.models || signature!=b.signature)return false;
        for(unsigned i=0;i<count;++i) {
            const auto& row=rows[i];
            if(!b.rows[i].Matches(row.level,row.ordinal,row.indices,row.actor))return false;
        }
        return true;
    }
    bool Better(const Choice& b) const noexcept {
        return count>b.count || (count==b.count && indices>b.indices);
    }
    bool Majority(std::uint64_t draws,std::uint64_t totalIndices) const noexcept {
        // A single owner may consume a retired transfer slot only if
        // it alone exceeds all remaining work on both measures.
        return models==1 && count>=2 && count<capacity && !rows[0].ordinal &&
               count<=draws && indices<=totalIndices && count>draws/2 && indices>totalIndices/2;
    }
    void Save(const Choice& b) noexcept {
        count=b.count;program=b.program;models=b.models;indices=b.indices;signature=b.signature;
        for(unsigned i=0;i<count;++i)rows[i]=b.rows[i];
    }
};

enum class Change { none,selected,departed };
// A completely compared but invisible group is a temporary veto, not
// a proof. Keep only scheduling hints, never any COM or scene ownership.
// If an address is recycled a collision can only defer a new trial.
struct Exclusion {
    Row first{};
    unsigned draws=0,models=0,program=0,left=0;
    std::uint64_t indices=0,signature=0;
    bool Matches(const Choice& c) const noexcept {
        return left && c.count && draws==c.count && models==c.models && program==c.program &&
               indices==c.indices && signature==c.signature &&
               c.rows[0].Matches(first.level,first.ordinal,first.indices,first.actor);
    }
};
struct Plan {
    Choice selected,last,best,run,isolated;
    struct Census {
        unsigned groups=0,single=0,multiple=0,excluded=0,maxModels=0,maxDraws=0;
        unsigned barriers=0,unsupported=0,unlinked=0,empty=0,duplicates=0,delegated=0;
        bool OnlySingles() const noexcept {
            return groups && groups==single && !multiple && !excluded && !unsupported && !duplicates &&
                   delegated==unlinked;
        }
    } census;
    bool requireMultiple=false;
    unsigned missing=0;
    static constexpr unsigned exclusionSlots=8,exclusionViews=120;
    Exclusion exclusions[exclusionSlots]{};
    unsigned nextExclusion=0,delay=0,backoff=0;
    bool excludedThisView=false;
    void ResetChoices() noexcept {
        selected.Clear();last.Clear();best.Clear();run.Clear();isolated.Clear();missing=0;
    }
    void Clear() noexcept {
        ResetChoices();
        census={};
        for(auto& item:exclusions)item={};
        nextExclusion=delay=backoff=0;excludedThisView=false;
    }
    void Exclude() noexcept {
        if(!selected.count)return;
        auto& item=exclusions[nextExclusion++%exclusionSlots];
        item={selected.rows[0],selected.count,selected.models,selected.program,exclusionViews,
              selected.indices,selected.signature};
        // Multiple invisible groups should not trigger a full readback
        // every other frame. Count eligible colour views, not shadows.
        backoff=backoff<32 ? (backoff ? backoff*2 : 2) : 32;
        delay=backoff;excludedThisView=true;
        ResetChoices();
    }
    bool Excluded(const Choice& c) const noexcept {
        for(const auto& item:exclusions)if(item.Matches(c))return true;
        return false;
    }
    void Boundary() noexcept {
        if(!run.count)return;
        ++census.groups;
        if(run.models==1) {
            ++census.single;
            if(requireMultiple && run.Better(isolated))isolated.Save(run);
        }
        else {
            ++census.multiple;
            if(run.models>census.maxModels)census.maxModels=run.models;
            if(run.count>census.maxDraws)census.maxDraws=run.count;
        }
        if(!requireMultiple || run.models>=2) {
            if(Excluded(run))++census.excluded;
            else if(run.Better(best))best.Save(run);
        }
        run.Clear();
    }
    void EnterActor(const void* actor) noexcept {
        if(run.Contains(actor)){++census.duplicates;Boundary();}
    }
    void Add(const void* level,unsigned ordinal,unsigned n,unsigned program,std::uint64_t signature,
             const void* actor=nullptr) noexcept {
        if(!level || !n || run.count>=Choice::capacity){Boundary();return;}
        if(!actor)actor=level;
        if(!ordinal && run.Contains(actor)){++census.duplicates;Boundary();}
        if(!run.count)run.program=program;
        if(!run.count || !ordinal)++run.models;
        run.rows[run.count++]={level,ordinal,n,actor};
        run.indices+=n;run.signature=signature;
        if(run.count==Choice::capacity)Boundary();
    }
    Change Observe(bool visible,bool found) noexcept {
        Boundary();
        auto result=Change::none;
        // Observe describes the just-completed view. Do not spend one
        // of the retries on the same proof that created the exclusion.
        if(visible && !excludedThisView) {
            for(auto& item:exclusions)if(item.left)--item.left;
            if(!selected.count) {
                if(delay)--delay;
                else if(best.Same(last)) {
                    selected.Save(best);missing=0;result=Change::selected;
                }
                last.Save(best);
            } else if(found)missing=0;
            else if(++missing>=2) {
                // Do not retain a qualified vehicle that is no longer
                // drawn. A new selection always requires a new proof.
                Clear();result=Change::departed;
            }
        }
        best.Clear();isolated.Clear();excludedThisView=false;census={};
        return result;
    }
};
// In proof mode the original rows have already drawn on DX11.
// A cancelled native prefix has to run on DX11 exactly once.
inline bool Restored(bool proof,unsigned held,unsigned recorded,bool replayed,
                     bool executed,bool written,bool error) noexcept {
    return !executed && !written && !error && held==recorded && replayed==(!proof && held!=0);
}
} // namespace crew::mesh12::opaque
