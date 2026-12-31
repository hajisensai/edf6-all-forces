#pragma once
#include "edf/enemy_points.h"
#include "edf/step_objects.h"
#include "edf/weapon.h"
#include "npc_logic.h"
#include "tactical_target.h"

namespace crew::seatpick {
constexpr int kMostGuns=8;
constexpr float kStraight=0.05f;
struct Gun { const unsigned char* w;float muzzle[3],dir[3],pivot[3];double speed,drop;tactic::Mount mount;int rounds;float yawAngle,heading,blast;bool hurts; };
struct Guns { int n;Gun g[kMostGuns];float right[3],up[3],ahead[3]; };
inline float Dot(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }

// What seat 0's guns make of a point `p` of `enemy`: the turn (rad) of the gun nearest to laid among those that can take
// it (none: false), and whether every gun was kept off it by its mount (not by friends): a help call's case. A gun out
// of rounds is not asked while another has some. `gun`: the one taken (its index), `straight`: its round flies the line
// (the friend line is judged for it), `drop`: how far the point is under its muzzle.
struct Verdict { bool ok;bool mountBlocked;float turn;int gun;bool straight;float drop; };
// A passenger search needs the classification only. The driver also
// needs the winning row, turn, drop and straightness for ranking.
template<bool Rank=true,class Friends> Verdict Judge(const Guns& guns,const float* p,Friends&& friends) noexcept {
    if(guns.n==0)return Verdict{true,false,0.0f,-1,false,0.0f};   // no gun read: the stock check alone, as before
    Verdict out{false,true,1e30f,-1,false,0.0f};
    bool loaded=false;
    for(int i=0;i<guns.n && !loaded;++i)loaded=tactic::GunLoaded(guns.g[i].rounds);
    for(int i=0;i<guns.n;++i) {
        const Gun& g=guns.g[i];
        if(loaded && !tactic::GunLoaded(g.rounds))continue;
        const float d[3]={p[0]-g.muzzle[0],p[1]-g.muzzle[1],p[2]-g.muzzle[2]};
        const float across=Dot(d,guns.right),up=Dot(d,guns.up),ahead=Dot(d,guns.ahead);
        if constexpr(Rank)if(i==0 || -up>out.drop)out.drop=-up;
        // The point's distance from the pivot across the ground: within the barrel's length the gun cannot be laid on it.
        const float q[3]={p[0]-g.pivot[0],p[1]-g.pivot[1],p[2]-g.pivot[2]};
        const float qa=Dot(q,guns.right),qb=Dot(q,guns.ahead);
        const float fromPivot=std::sqrt(qa*qa+qb*qb);
        const bool limited=g.mount.yawKnown && !tactic::FullTurn(g.mount.yawLo,g.mount.yawHi);
        const float azimuth=limited ? tactic::AxisFor(g.yawAngle,g.heading,std::atan2(across,ahead)) : 0.0f;
        if(tactic::HorizontalReach(g.mount,fromPivot,azimuth)!=tactic::Reach::ok)continue;
        const float flat=std::sqrt(across*across+ahead*ahead);
        const float elevation=[&]() noexcept {
            if constexpr(!Rank)if(!g.mount.pitchKnown)return 0.0f;
            float e=0.0f,frames=0.0f;
            if(g.speed>0.0 && edf::BallisticArc(flat,up,g.speed,g.drop,false,e,frames))return e;
            return tactic::LineElevation(up,flat);
        }();
        if(tactic::PitchReach(g.mount,elevation)!=tactic::Reach::ok)continue;
        out.mountBlocked=false;
        if(friends(g,p))continue;
        if constexpr(!Rank) {out.ok=true;return out;}
        const float len=std::sqrt(Dot(d,d));
        const float c=len>0.01f ? Dot(d,g.dir)/len : 1.0f;
        const float turn=std::acos(c<-1.0f ? -1.0f : c>1.0f ? 1.0f : c);
        out.ok=true;
        if(turn<out.turn) {
            out.turn=turn;out.gun=i;
            out.straight=std::fabs(elevation-tactic::LineElevation(up,flat))<kStraight;
        }
    }
    return out;
}

constexpr int kAsked=24;
enum class Lay : unsigned char { wasted,ok,friends,mounts };
struct Asked { const void* object; float at[3]; Lay lay; };
// Main thread only, after the worker batch has joined.
inline bool LivePick(const void* obj) noexcept {
    return stepobj::Has(obj) && !static_cast<const unsigned char*>(obj)[edf::kDead];
}
template<class Position>
bool NeedsHelp(const Asked& a,const unsigned char* v,Position pos) noexcept {
    return a.lay==Lay::mounts && LivePick(a.object) &&
           npc::Dist(pos(v),pos(static_cast<const unsigned char*>(a.object)))<=tactic::kHelpNear;
}
struct Query {
    const unsigned char* vehicle; const void* ctrl; unsigned seat;
    std::int32_t team;
    float from[3],reach;
    Guns guns;
};
struct Reply { const void* best; float dist; int asked; bool known; Asked list[kAsked]; };

template<class Peek,class AimOf,class Friends>
void Pick(const Query& q,const std::vector<enemypoints::Point>& points,const std::vector<enemypoints::Four>& blocks,
          Peek&& wasted,AimOf&& aim,Friends&& friends,Reply& reply) noexcept {
    reply.asked=0;reply.known=true;
    const auto best=enemypoints::NearestPacked(points,blocks,q.vehicle,q.from,q.reach,[&](const void* object) noexcept {
        if(!reply.known || reply.asked==kAsked){reply.known=false;return false;}
        const int w=wasted(object);
        if(w<0){reply.known=false;return false;}
        auto& asked=reply.list[reply.asked];
        if(w>0){asked={object,{},Lay::wasted};++reply.asked;return false;}
        const float* p=aim(object);
        if(!p){reply.known=false;return false;}
        const auto v=Judge<false>(q.guns,p,friends);
        asked={object,{p[0],p[1],p[2]},v.ok ? Lay::ok : v.mountBlocked ? Lay::mounts : Lay::friends};
        ++reply.asked;
        return v.ok;
    });
    reply.best=best.object;reply.dist=best.dist;
}

constexpr std::uint64_t kGunnerRepickSteps=3;
template<class Slot>
bool SeatKeeps(const Slot& slot,const void* v,unsigned i,std::uint64_t curStep) noexcept {
    const auto phase=((reinterpret_cast<std::uintptr_t>(v)>>4)+i)%kGunnerRepickSteps;
    return slot.vehicle.Is(v) && slot.seat==i && slot.target.obj &&
           (curStep%kGunnerRepickSteps)!=phase && curStep>slot.step && (curStep-slot.step)<kGunnerRepickSteps;
}
} // namespace crew::seatpick
