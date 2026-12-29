// An empty-range journey records every game root before departure.
// Holding only a weak reference prevents identity reuse without keeping
// the underlying native object alive. No actors are created or removed.
#pragma once
#include "streamworld_origin_limits.h"
#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>

namespace crew::streamworld::journey {
struct Snapshot {
    unsigned roots=0,original=0,retained=0,outside=0,players=0;
    int others=0;
    bool complete=false,traveller=false;
    unsigned Gone() const noexcept {return original>=retained ? original-retained : original;}
    bool Valid() const noexcept {
        return complete && traveller && players==1 && !others && original && roots>=original &&
               retained==original && !outside;
    }
};

template<class Reference> class Roster {
    struct Held {Reference identity;std::uint64_t seen;};
    std::map<const void*,Held> original_;
    std::uint64_t pass_=0;
public:
    void Clear() noexcept {original_.clear();pass_=0;}
    void Begin() noexcept {++pass_;}
    void Record(Snapshot& s,const void* object,Reference current,bool human,bool inside) {
        ++s.roots;
        s.outside+=!inside;
        if(!object || !current || !pass_){s.complete=false;return;}
        auto i=original_.find(object);
        if(i==original_.end()) {
            if(pass_!=1)return;
            i=original_.emplace(object,Held{std::move(current),0}).first;
        } else if(i->second.identity.Ctrl()!=current.Ctrl())return;
        if(i->second.seen==pass_){s.complete=false;return;}
        i->second.seen=pass_;
        ++s.retained;
        s.traveller=s.traveller || human;
    }
    unsigned Size() const noexcept {return static_cast<unsigned>(original_.size());}
};

struct Coverage {
    double terrain=0.,motion=0.,shots=0.;
    double Minimum() const noexcept {return (std::min)(terrain,(std::min)(motion,shots));}
    bool Valid() const noexcept {
        return terrain>=kShiftRoom && motion>=kShiftRoom && shots>=kShiftRoom;
    }
};
inline Coverage Measure(const OriginEpoch& to,double half,const limits::Contacts& ground,
                        const limits::Bodies& bodies,const FlightBounds& rounds) noexcept {
    if(!ValidOrigin(to) || to.battleBlocks || !ground.anchors.any || bodies.worlds!=2 ||
       !bodies.moving || !bodies.bounds.any || bodies.moving+bodies.attached+bodies.boxes>bodies.added ||
       (rounds.seen && !rounds.completeSweep.any))return {};
    return {half-ground.anchors.Reach(to.x,to.z),half-bodies.bounds.Reach(to.x,to.z),
            half-rounds.completeSweep.Reach(to.x,to.z)};
}
}  // namespace crew::streamworld::journey
