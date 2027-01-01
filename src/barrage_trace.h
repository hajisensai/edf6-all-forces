// Barrage delivery accounting. An IFC that was set up successfully
// may never create an observable projectile. A contact is a native
// hit-list observation, not proof of damage.
#pragma once
#include "barrage_plan.h"
#include <cstddef>
#include <cstring>

namespace crew::barrage {
// The missile ctor scales AmmoHitSizeAdjust by 0.1f (EDF+268AB2 ->
// 234FA0). Undo that factor for identification only. Reject the gaps
// between scaled codes, even if rounding would map them to a valid slot.
constexpr std::uint32_t kMarkBase=0x3F801000u,kMarkMask=0xFFFFF000u;
inline int FlightSlot(std::uint32_t bits,bool missile) noexcept {
    if(missile) {
        if((bits & 0xFFFF0000u)!=0x3DCC0000u)return -1;
        float scaled;
        std::memcpy(&scaled,&bits,sizeof(scaled));
        const float original=scaled/0.1f;
        if(original*0.1f!=scaled)return -1;
        std::memcpy(&bits,&original,sizeof(bits));
    }
    return (bits&kMarkMask)==kMarkBase ? static_cast<int>(bits&~kMarkMask) : -1;
}

struct LaunchLog {
    enum class Stage : std::uint8_t { waiting, prepared, observed };
    Stage round[kMaxRounds]{};
    int prepared=0,observed=0;

    void Prepare(int index) noexcept {
        if(round[index]==Stage::waiting){round[index]=Stage::prepared;++prepared;}
    }
    void Observe(int index) noexcept {
        if(round[index]==Stage::prepared){round[index]=Stage::observed;++observed;}
    }
};

enum class FlightEvent { unseen,motion,contact,ageLimit,dead,deadline };
inline const char* FlightName(FlightEvent event) noexcept {
    switch(event) {
    case FlightEvent::motion:   return "motion";
    case FlightEvent::contact:  return "hit-list";
    case FlightEvent::ageLimit: return "age-limit";
    case FlightEvent::dead:     return "dead";
    case FlightEvent::deadline: return "route-timeout";
    default:                    return "unseen";
    }
}

// One cruise missile per call. Never retain a live object or coordinates
// across updates. The final sample survives even if the bullet vanishes
// without ever returning to its native update.
struct CruiseTrace {
    FlightEvent last=FlightEvent::unseen;
    std::uint64_t tick=0,printed=0;
    float remaining=-1.0f;   // no position observed

    bool Note(std::uint64_t step,float distance,FlightEvent event) noexcept {
        if(last!=FlightEvent::unseen && last!=FlightEvent::motion)return false;
        const bool due=event!=FlightEvent::motion || last==FlightEvent::unseen || step>=printed+kFps;
        tick=step;remaining=distance;last=event;
        if(due)printed=step;
        return due;
    }
};

inline FlightEvent Terminal(std::size_t hits,bool dead,int age,int life) noexcept {
    if(hits)return FlightEvent::contact;
    if(!dead)return FlightEvent::unseen;
    return life>0 && age>=life ? FlightEvent::ageLimit : FlightEvent::dead;
}
} // namespace crew::barrage
