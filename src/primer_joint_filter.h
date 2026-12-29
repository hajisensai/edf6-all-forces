#pragma once
#include "collision_group_logic.h"

namespace crew::primerfilter {
constexpr unsigned kBodies=8;
constexpr unsigned kParent[kBodies]={0,0,0,2,2,2,2,0};
constexpr unsigned kExclude=0x1Fu<<10;
struct Part {
    unsigned id=0,filter=0,parent=0;
};
struct Plan {
    unsigned before[kBodies]{},after[kBodies]{};
};
enum class Result {ready,already,foreign,applied,restored,failed};

// The V506 uses distinct parent bones. The single-bone creature loses
// that ancestry in 0x6E8280, then 0x6EB980 builds all eight exclusions
// as zero. Accept only this observed pattern or a complete prior repair.
inline Result Build(const Part (&parts)[kBodies],unsigned group,Plan& out) noexcept {
    using namespace collisiongroup;
    if(!group || group>0xffffu)return Result::foreign;
    Plan plan{};
    bool flat=true,fixed=true;
    for(unsigned i=0;i<kBodies;++i) {
        const auto& p=parts[i];
        if(!p.id || (p.id&0xFFFFFFu)==0xFFFFFFu || p.parent!=kParent[i] ||
           Group(p.filter)!=group || Layer(p.filter)!=6 || Sub(p.filter)!=i+1)return Result::foreign;
        for(unsigned j=0;j<i;++j)if(((parts[j].id^p.id)&0xFFFFFFu)==0)return Result::foreign;
        const auto parent=i ? Sub(parts[p.parent].filter) : 0u;
        plan.before[i]=p.filter;
        plan.after[i]=(p.filter&~kExclude)|(parent<<10);
        flat=flat && !Dont(p.filter);
        fixed=fixed && Dont(p.filter)==parent;
    }
    if(fixed)return Result::already;
    if(!flat)return Result::foreign;
    out=plan;
    return Result::ready;
}

// Testable two-phase write. The live callbacks also check generation,
// world and wrapper identity before touching any body. A native failure
// attempts to undo only this call's writes, never a third party's change.
template<class Match,class Set>
Result Commit(const Plan& p,Match matches,Set set) noexcept {
    for(unsigned i=0;i<kBodies;++i)if(!matches(i,p.before[i]))return Result::foreign;
    unsigned attempted=0;
    bool ok=true;
    for(unsigned i=1;i<kBodies;++i) {
        if(!matches(i,p.before[i])){ok=false;break;}
        attempted=i;
        if(!set(i,p.after[i]) || !matches(i,p.after[i])){ok=false;break;}
    }
    if(ok) {
        for(unsigned i=0;i<kBodies;++i)if(!matches(i,p.after[i])){ok=false;break;}
        if(ok)return Result::applied;
    }
    for(unsigned i=attempted;i>0;--i)if(matches(i,p.after[i]))set(i,p.before[i]);
    for(unsigned i=0;i<kBodies;++i)if(!matches(i,p.before[i]))return Result::failed;
    return Result::restored;
}
} // namespace crew::primerfilter
