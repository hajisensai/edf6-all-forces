#pragma once
#include <cstdint>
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
    static constexpr unsigned budget=8;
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
        if(refresh && qualified){qualified=false;retry=view+31;return;}
        if(busy) {
            if(!qualified && trials)--trials;
            retry=view+1;return;
        }
        if(rejected<budget)avoid[rejected++]=choice;
        qualified=false;choice={};retry=view+31;
    }
};
} // namespace crew::instance12
