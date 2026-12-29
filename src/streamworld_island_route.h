// Scoped routing for a single already validated native candidate list.
// The generation word is part of the key. Keep every entry, including
// duplicates and unrelated shapes that happen to use the same slot.
#pragma once
#include "streamworld_logic.h"
#include <algorithm>
#include <cstdint>
#include <vector>

namespace crew::streamworld::route {
using Id=std::uint32_t;
struct Hit {
    Id id=kNoBodyId;
    float fraction=2.f;
    float at[3]{},normal[3]{};
    bool Present() const noexcept {return id!=kNoBodyId;}
};
struct Result {
    Hit closest;
    BlockKey destination{};
    unsigned domains=0,seen=0,contacts=0,foreign=0,ties=0;
    bool complete=false;
};
struct Member {
    BlockKey cell{};
    unsigned index=0;
};
struct Scratch {
    // Reused between queries, never retains pointers into a native array.
    std::vector<Member> members;
    std::vector<Id> ids;
};
template<class Resolve,class Query>
Result Closest(const Id* list,unsigned count,BlockKey source,Scratch& scratch,Resolve resolve,Query query) {
    Result out;
    if(!list || !count)return out;
    auto& members=scratch.members;
    members.clear();members.reserve(count);
    for(unsigned i=0;i<count;++i) {
        Member member{{},i};
        if((list[i]&0xFFFFFFu)==0xFFFFFFu || !resolve(list[i],member.cell))return out;
        members.push_back(member);
    }
    std::sort(members.begin(),members.end(),[source](const Member& a,const Member& b) {
        if(a.cell==b.cell)return a.index<b.index;
        if(a.cell==source || b.cell==source)return a.cell==source;
        return a.cell<b.cell;
    });
    auto& ids=scratch.ids;
    ids.reserve(count);
    unsigned first=0,winner=count;
    while(first<count) {
        ids.clear();
        const BlockKey cell=members[first].cell;
        unsigned last=first;
        do {ids.push_back(list[members[last++].index]);}while(last<count && members[last].cell==cell);
        Hit hit;
        if(!query(cell,ids.data(),last-first,hit))return out;
        out.seen+=last-first;
        ++out.domains;
        if(hit.Present()) {
            if(!(hit.fraction>=0.f && hit.fraction<=1.f))return out;
            unsigned position=first;
            while(position<last && list[members[position].index]!=hit.id)++position;
            if(position==last)return out;
            const unsigned index=members[position].index;
            ++out.contacts;
            out.foreign+=cell!=source;
            const bool equal=out.closest.Present() && hit.fraction==out.closest.fraction;
            out.ties+=equal;
            // 0xD93990 keeps the first hit on equal fraction. The
            // native list's order, not its cell order, breaks a tie.
            if(hit.fraction<out.closest.fraction || (equal && index<winner)) {
                winner=index;out.closest=hit;out.destination=cell;
            }
        }
        first=last;
    }
    out.complete=(out.seen==count);
    return out;
}
} // namespace crew::streamworld::route
