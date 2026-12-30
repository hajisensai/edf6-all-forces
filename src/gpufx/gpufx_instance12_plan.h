#pragma once
#include <cstdint>
#include <vector>
#include <array>
#include <utility>
namespace crew::instance12 {
// The application supplies a group identity only as a scheduling hint.
// A slot never grants publication authority. The renderer independently
// checks all shader, geometry, material and output bindings against proof.
struct Hint {
    const void* level=nullptr;
    unsigned copies=0;
    bool operator==(Hint b) const noexcept {return level==b.level && copies==b.copies;}
};
struct Plan {
    static constexpr unsigned budget=8,recheck=31;
    Hint avoid[budget]{},choice{},best{};
    unsigned trials=0,rejected=0,score=0,view=0,retry=0,age=0;
    bool taken=false,qualified=false,halted=false;
    void Start(unsigned current) noexcept {
        view=current;
        if(choice.level && age && current-age>120) {choice={};qualified=false;}
        if(!choice.level && best.level && current>=retry && trials<budget && !halted) {
            choice=best;age=current;
        }
        best={};score=0;taken=false;
    }
    bool Select(Hint group) noexcept {
        if(!group.level || !group.copies || halted || !(choice==group))return false;
        age=view;
        if(taken || view<retry || (!qualified && trials==budget))return false;
        taken=true;
        if(!qualified)++trials;
        return true;
    }
    void Learn(Hint group,unsigned draws) noexcept {
        if(!group.level || !group.copies || choice.level || draws<=score || halted || trials==budget)return;
        for(unsigned i=0;i<rejected;++i)if(avoid[i]==group)return;
        best=group;score=draws;
    }
    void Complete(bool compatible,bool publishMode,bool different,bool busy,bool refresh=false) noexcept {
        if(different){halted=true;qualified=false;choice={};return;}
        if(compatible){qualified=true;halted=!publishMode;return;}
        // A changing set of visible map objects can retain its call
        // site. Require a new proof for its new geometry and bindings.
        if(refresh && qualified){qualified=false;retry=view+recheck;return;}
        if(busy) {
            if(!qualified && trials)--trials;
            retry=view+1;return;
        }
        if(rejected<budget)avoid[rejected++]=choice;
        qualified=false;choice={};retry=view+recheck;
    }
};
// The engine's visible group list changes when a single building moves
// into or out of view. Retaining only the entire list can permanently
// starve unrelated material runs. This is a *scheduling* key only: none
// of the addresses are dereferenced later and a match never authorizes
// a draw. Renderer::Capture checks every frozen resource and seal.
struct Mark {
    std::uintptr_t item=0,object=0;
    unsigned within=0,site=0,indices=0,copies=0;
    bool operator==(const Mark& b) const noexcept {
        return object==b.object && item==b.item && within==b.within && site==b.site &&
            indices==b.indices && copies==b.copies;
    }
};
// One immutable sampler table per distinct *ordered* vector. Its
// entries are owned by the proof packets until the renderer commits
// the corresponding seals. The fixed heap stays below 2048 slots.
inline constexpr unsigned kBatchLimit=1024;
struct SamplerTables {
    static constexpr unsigned slots=7,capacity=256;
    using Row=std::array<const void*,slots>;
    Row entries[capacity]{};
    unsigned used=0;
    bool Select(const Row& key,unsigned& index,bool& write) noexcept {
        write=false;
        for(unsigned i=0;i<used;++i)if(entries[i]==key) {
            index=i;return true;
        }
        if(used==capacity)return false;
        write=true;
        index=used;entries[used++]=key;return true;
    }
};
struct Range {
    Mark first;
    unsigned draws=0;
    bool Starts(const Mark& m) const noexcept {return draws && first==m;}
    // An unsupported terminal after a valid prefix is not a reason to
    // resubmit it. Shorten only the next *proof*, never the live list.
    bool Prefix(unsigned captured) noexcept {
        if(!captured || captured>=draws)return false;
        draws=captured;return true;
    }
};
// The old anchor may leave the frustum while most of its list remains.
// Wait until the next view so that another list at the same call site
// can still supply the original anchor before abandoning its seal.
struct Anchor {
    bool found=false;
    Range replacement{};
    void Observe(Hint location,const Plan& plan,Range stable) noexcept {
        if(!found && location==plan.choice && stable.draws>replacement.draws)replacement=stable;
    }
    void Advance(Plan& plan,Range& pending) noexcept {
        if(!found && replacement.draws && plan.choice.level && !plan.taken && !plan.halted) {
            const auto old=plan.choice;
            plan.qualified=false;plan.choice={};
            const auto score=plan.score;
            plan.Learn(old,replacement.draws);
            if(plan.score>score)pending=replacement;
        }
        *this={};
    }
};
struct MarkList {
    // Only scalar observations of the last list survive the callback.
    // Several thousand draws per camera would otherwise produce quadratic
    // searches when the object at the front of the list vanishes.
    static constexpr unsigned maximum=4096;
    // A failed capture must still split the list when the next proof
    // becomes eligible, including a turn for every other pass. A short
    // fixed lifetime here used to expire before the 31-view cooldown.
    static constexpr unsigned splitViews=Plan::recheck+Plan::budget;
    struct Record {
        Mark mark;
        unsigned excluded=0;
    };
    std::vector<Record> rows;
    bool full=false;
    void Clear() noexcept {rows.clear();full=false;}
    void Add(const Mark& m,bool exclude) noexcept {
        if(full || rows.size()>=maximum){full=true;return;}
        try {rows.push_back({m,exclude ? splitViews:0u});}
        catch(...) {full=true;}
    }
};
struct ListHistory {
    MarkList previous;
    Range Select(MarkList& current) noexcept {
        auto& before=previous.rows;
        auto& now=current.rows;
        Range best;
        unsigned cursor=0,streak=0;
        const auto available=static_cast<unsigned>(before.size());
        for(unsigned i=0;i<now.size();++i) {
            auto& item=now[i];
            // Find a local alignment, even if the surrounding geometry
            // has gained or lost objects. An unresolved gap breaks the
            // prospective span instead of collecting nonadjacent draws.
            unsigned match=cursor;
            while(match<available && match-cursor<32 && !(item.mark==before[match].mark))++match;
            if(match==available || match-cursor>=32) {
                streak=0;
                // Recover from a large disjoint prefix by trying the
                // same ordinal next; no speculative overlap is retained.
                if(i>cursor && i<available)cursor=i;
                continue;
            }
            if(match!=cursor)streak=0;
            cursor=match+1;
            if(!item.excluded && before[match].excluded)item.excluded=before[match].excluded-1;
            if(item.excluded || !item.mark.object || !item.mark.indices || !item.mark.copies) {
                streak=0;continue;
            }
            if(streak<kBatchLimit)++streak;
            if(streak>best.draws)best={now[i+1-streak].mark,streak};
        }
        previous.rows.swap(current.rows);
        previous.full=current.full;
        current.Clear();
        return best;
    }
};
} // namespace crew::instance12
