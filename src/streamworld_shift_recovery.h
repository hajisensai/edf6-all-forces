// Passive offline evidence of a natural knockdown. Neither the state
// machine nor its collector dispatches a hit or a physics command.
#pragma once
#include "streamworld_shift_reserve.h"
#include <cmath>
#include <cstdint>

namespace swshift::recovery {
constexpr unsigned kParts=reserve::count;
struct Reading {
    std::uint64_t ms=0;
    unsigned verified=0,standby=0,dynamic=0,joined=0,queued=0,instances=0,animated=0;
    bool fallen=false,support=false;
    double hp=0.,maximum=0.,speed=0.,movement=0.;
    bool Complete() const noexcept {
        return verified==kParts && standby+dynamic<=kParts && joined+queued<=kParts &&
               instances<=kParts && animated<=dynamic && hp>0. && maximum>0. &&
               std::isfinite(hp+maximum+speed+movement) && speed>=0. && movement>=0.;
    }
    bool Standing() const noexcept {
        return Complete() && !fallen && support && standby==kParts && instances==kParts &&
               !joined && !queued && !dynamic;
    }
    bool Simulating() const noexcept {
        return Complete() && fallen && dynamic==kParts && joined==kParts && !queued && !instances;
    }
};
enum class Event {None,Ready,Loss,Fallen,Motion,Rising,Recovered,Invalid};
struct Trace {
    std::uint64_t previous=0,hitAt=0,downAt=0,upAt=0;
    unsigned activeSteps=0,motionSteps=0,standingSteps=0;
    double oldHp=0.,maximum=0.,lastLoss=0.,peakSpeed=0.,peakMovement=0.;
    bool ready=false,wasDown=false,motion=false,done=false;
    Event Record(const Reading& r) noexcept {
        if(done || !r.Complete() || r.ms<previous || (ready && maximum!=r.maximum))return Event::Invalid;
        previous=r.ms;
        if(!ready) {
            if(!r.Standing())return Event::None;
            ready=true;oldHp=r.hp;maximum=r.maximum;
            return Event::Ready;
        }
        const bool hurt=r.hp<oldHp;
        if(hurt && !downAt){lastLoss=oldHp-r.hp;hitAt=r.ms;}
        oldHp=r.hp;
        if(r.Simulating()) {
            standingSteps=0;upAt=0;
            if(!downAt) {
                if(!hitAt || r.ms-hitAt>1000)return hurt ? Event::Loss : Event::None;
                downAt=r.ms;activeSteps=1;wasDown=true;
                return Event::Fallen;
            }
            ++activeSteps;
            if(wasDown && r.animated && r.movement>.005 && r.speed>.05) {
                ++motionSteps;
                peakSpeed=std::fmax(peakSpeed,r.speed);
                peakMovement=std::fmax(peakMovement,r.movement);
            }
            wasDown=true;
            if(!motion && activeSteps>=3 && motionSteps>=2 && r.ms>=downAt+16) {
                motion=true;return Event::Motion;
            }
            return Event::None;
        }
        wasDown=false;
        if(!downAt)return hurt ? Event::Loss : Event::None;
        if(!r.Standing()) {standingSteps=0;upAt=0;return Event::None;}
        // A partial fall cannot donate its first transitions to a
        // later unrelated incident.
        if(!motion)return Event::Invalid;
        ++standingSteps;
        if(!upAt){upAt=r.ms;return Event::Rising;}
        if(r.ms-upAt<250 || standingSteps<6)return Event::None;
        done=true;
        return Event::Recovered;
    }
};
} // namespace swshift::recovery
