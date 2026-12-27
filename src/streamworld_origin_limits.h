// Exact last-tier bounds for battles where one inhabited end cannot
// follow the other. This uses the existing physics worlds, one origin
// and the same full-rate native simulation on both sides.
#pragma once
#include "streamworld_origin.h"

namespace crew::streamworld::limits {
constexpr double kHalf=bigworld::BattleHalf(bigworld::kBattleMax);
constexpr double kRoom=kHalf-kShiftRoom;
// KeepInside protects the low corner of a fixed tile. On each axis the
// allowed anchors in a centred 255-block world are [-253,+253]. Thus
// actor cells may occupy [-252,+252] including a neighbour on each side.
// An entire five-by-five player ring still fits in the terrain window.
constexpr int kAnchorCells=int(kRoom/kBlock);
constexpr int kActorCells=kAnchorCells-1;
constexpr double kGuaranteed=2.*kActorCells*kBlock;
constexpr double kAdvance=kMaxSafeReach-2.*kBlock;
static_assert(kAnchorCells==253 && kGuaranteed==516096. && ProbeRequest::kAxisMetres<=kGuaranteed);
static_assert((kActorCells+3)*kBlock<=kHalf-bigworld::kStreamMargin);
static_assert(kShiftStep==kBlock && kRoom<262144.);

inline bool Tier(const OriginEpoch& now,double half) noexcept {
    return now.battleBlocks==bigworld::kBattleMax && half==kHalf && ValidOrigin(now);
}
inline bool Needed(const OriginEpoch& now,double half,const Extent& players,const Extent& all) noexcept {
    return Tier(now,half) && players.any && all.any &&
        (players.Reach(now.x,now.z)>=kAdvance || all.Reach(now.x,now.z)>kMaxSafeReach);
}
inline bool CanStand(const OriginEpoch& now,double half,double x,double z) noexcept {
    if(!(std::isfinite(x) && std::isfinite(z)))return false;
    if(!Tier(now,half))return (std::max)(std::abs(x-now.x),std::abs(z-now.z))<=half-kContactMargin;
    return std::abs(std::floor(x/kBlock)*kBlock-now.x)<=kActorCells*kBlock &&
           std::abs(std::floor(z/kBlock)*kBlock-now.z)<=kActorCells*kBlock;
}

// Filled only when the authority is considering an actual translation.
// AABB coordinates and body origins are both in world metres. A broad
// phase may have a stale or empty box even for a registered body.
struct Bodies {
    Extent bounds;
    unsigned worlds=0,added=0,moving=0,boxes=0,attached=0;
    bool Include(const OriginEpoch& now,const float* centre,const float* residual,
                 const float* lo,const float* hi,bool worldBox,bool fixed=false) noexcept {
        for(int i=0;i<3;++i) {
            if(!std::isfinite(centre[i]) || !std::isfinite(residual[i]) ||
               !std::isfinite(lo[i]) || !std::isfinite(hi[i]))return false;
        }
        const bool empty=lo[0]>hi[0] || lo[1]>hi[1] || lo[2]>hi[2];
        if(!worldBox) {
            const double x=double(centre[0])+residual[0],z=double(centre[2])+residual[2];
            if(!std::isfinite(x+z))return false;
            bounds.Add(now.x+x,now.z+z);
            if(fixed)++attached;else ++moving;
        } else ++boxes;
        if(!empty) {
            bounds.Add(now.x+lo[0],now.z+lo[2]);
            bounds.Add(now.x+hi[0],now.z+hi[2]);
        }
        return true;
    }
};

struct Contacts {
    Extent anchors;
    void AddTile(BlockKey k,bool actor) noexcept {
        const double x=BlockOriginX(k),z=BlockOriginZ(k);
        const double halo=actor ? kBlock : 0.;
        anchors.Add(x-halo,z-halo);
        anchors.Add(x+halo,z+halo);
    }
    void AddActors(const Extent& actors) noexcept {
        if(!actors.any)return;
        // floor is monotone, including at negative and exact boundaries.
        // The two extreme cells therefore include the complete roster.
        AddTile(BlockOf(actors.lo[0],actors.lo[1]),true);
        AddTile(BlockOf(actors.hi[0],actors.hi[1]),true);
    }
    Extent Required(const Extent& bodies,const Extent& shots) const noexcept {
        Extent need=anchors;
        need.Include(bodies);need.Include(shots);
        return need;
    }
};

// No more than one destination is ever published. First try the
// actor constraints, then narrow the same lattice interval around
// every live body and the complete, unclipped projectile sweeps.
inline Shift Plan(const Extent& players,const Extent& required,const Field& field,
                  const OriginEpoch& now,double begin,OriginEpoch& next,const Extent& previous={}) noexcept {
    if(!players.any || !required.any || field.calls || !Tier(now,kHalf))return Shift::kStay;
    const double current[2]={now.x,now.z};
    double to[2]={now.x,now.z};
    for(int axis=0;axis<2;++axis) {
        const double lo=std::ceil((required.hi[axis]-kRoom)/kBlock)*kBlock;
        const double hi=std::floor((required.lo[axis]+kRoom)/kBlock)*kBlock;
        if(!(lo<=hi))return Shift::kNoRoom;
        const double centre=.5*(players.lo[axis]+players.hi[axis]);
        const double target=std::clamp(std::round(centre/kBlock)*kBlock,lo,hi);
        Field lane=field;
        lane.reach=players.Side(axis,current[axis]);
        const double gain=lane.reach-players.Side(axis,target);
        // Spend the last pitch only while actually advancing. A
        // stationary group occupying a valid neighbouring cell must
        // not trigger snap-back on the next tick. Mandatory bounds
        // below still apply to every tick, including the first one.
        const bool advancing=!previous.any || lane.reach>previous.Side(axis,current[axis]);
        if((advancing && lane.reach>=kAdvance && gain>=kBlock) ||
           (ShiftWanted(lane,begin) && gain>=(std::min)(kShiftGain,.5*begin)))to[axis]=target;
        else to[axis]=std::clamp(current[axis],lo,hi);
    }
    if(to[0]==now.x && to[1]==now.z)return Shift::kStay;
    const OriginEpoch candidate{now.epoch+1,to[0],to[1],now.battleBlocks};
    if(!ValidOrigin(candidate) || !KeepsIn(required,candidate.x,candidate.z,kHalf) ||
       !KeepsIn(players,candidate.x,candidate.z,kHalf))return Shift::kNoRoom;
    next=candidate;
    return Shift::kMove;
}

// Same opt-in observation as RoundObservation. Do not pick a closer
// position if no adjacent complete one exists on the current lattice.
inline bool Observe(const OriginEpoch& now,const Extent& required,const FlightBounds& flight,
                    const Extent& players,const Field& field,double begin,OriginEpoch& next) noexcept {
    if(!Tier(now,kHalf) || !required.any || !flight.inside || !flight.completeSweep.any)return false;
    double best=-1.;
    for(int axis=0;axis<2;++axis)for(int sign:{-1,1}) {
        const auto d=sign*kBlock;
        const OriginEpoch to{now.epoch+1,now.x+(axis ? 0. : d),now.z+(axis ? d : 0.),now.battleBlocks};
        const double margin=kRoom-(std::max)(required.Reach(to.x,to.z),flight.completeSweep.Reach(to.x,to.z));
        if(!ValidOrigin(to) || !(margin>=0. && margin>best))continue;
        // Even a legal neighbouring cell can cross the normal gain
        // threshold on the other axis. Do not choose an observation
        // that would cause an immediate corrective rebase.
        OriginEpoch correction;
        if(Plan(players,required,field,to,begin,correction,players)!=Shift::kStay)continue;
        next=to;best=margin;
    }
    return best>=0.;
}
} // namespace crew::streamworld::limits
