// A local soldier keeps the same object, controller and local slot from
// boarding through ejection. The camera's preferred player is unrelated.
#pragma once
#include "objref.h"
#include "soldier_identity.h"
#include "enemy_control_pad.h"

namespace crew {
struct LocalRider {
    static constexpr int kCount=4;   // local controller slots at 0x54ED40
    WeakRef soldier;
    const void* pad=nullptr;
    int index=-1;

    // For a reference freshly read from a seat, verify the seat's control
    // block too. Never take the new occupant of a recycled address.
    static int Slot(const ObjRef& who) noexcept {
        const auto* h=static_cast<const unsigned char*>(who.obj);
        if(!objref::Alive(who) || !LocalPlayerSoldier(h))return -1;
        const int i=edf::At<int>(h,enemy_control::kHumanLocalPad);
        return i>=0 && i<kCount ? i : -1;
    }
    bool Bind(const ObjRef& who) noexcept {
        const int i=Slot(who);
        if(i<0)return false;
        soldier=who;
        if(!soldier)return false;
        index=i;pad=edf::At<const void*>(who.obj,edf::kHumanPad);
        return true;
    }
    bool Matches(const ObjRef& who) const noexcept {
        return soldier && soldier.obj==who.obj && soldier.ctrl==who.ctrl;
    }
    unsigned char* Current() const noexcept {
        if(!soldier || Slot(soldier.Ref())!=index)return nullptr;
        auto* h=soldier.Obj();
        return edf::At<const void*>(h,edf::kHumanPad)==pad ? h : nullptr;
    }
    // The plugin's global keyboard and first XInput read belong only
    // to local pad 0. Other seats supply their own native button word.
    bool First() const noexcept {return enemy_control::FirstLocalPad(index);}
};
}  // namespace crew
