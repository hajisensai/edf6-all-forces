// The plugin's NPC AI, its pure part (docs/notes/npc-ai-design.md): the decisions a soldier, a squad and a ground vehicle
// make each frame, with no game and no Windows, so tools/npc_ai_check.cpp can run them offline. The game side
// (src/npcai.cpp) reads the world into these structs, calls these functions and writes the result into the stock
// AI's own outputs.
//  - Fire lanes (B1): the player's lane is the line from the player's eye along their aim, out to what it meets; an NPC
//    stays out of it (LaneEscape) and fires only when no friend stands on its own line or in its round's blast (ShotClear).
//  - Arms (B2, B3): every weapon the soldier carries scored for the target's range and kind; its true reach (the round's
//    speed x life, as the game's own 0x68DB1B keeps it) is the range it fights at (EngageRange).
//  - Crowding (B4, B5): enemies pressing in turn into a way out (Evade): back off, side-step or roll, never stand.
//  - The combat spot (B1, B7): a point on the ring round the target at the engage range, off the player's lane, on the
//    side nearer the NPC.
//  - Squads (B8, C): the next leader when the leader falls, or the squad joined to another; the dismiss cooldown.
//  - The mark (C): a marked enemy comes first when it is within the weapon's reach plus the unit's move radius.
//  - Ground vehicles (D): back to the post after a push (recoil, a ram): reverse when it is close behind, else turn and
//    drive.
#pragma once
#include <cmath>
#include <cstdint>
#include "npc_mobility.h"   // the soldiers' own dashes (Wing Diver dash, Fencer dash / boost / dash-jump)

namespace npc {
constexpr float kPi=3.14159265f;

// --- Vectors (x, y, z; y up) ---
inline float Dot(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
inline float Len(const float* a) noexcept { return std::sqrt(Dot(a,a)); }
inline float DistSquared(const float* a,const float* b) noexcept {
    const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
    return Dot(d,d);
}
inline float Dist(const float* a,const float* b) noexcept { return std::sqrt(DistSquared(a,b)); }
inline float Horiz(const float* a,const float* b) noexcept {
    const float dx=b[0]-a[0],dz=b[2]-a[2];
    return std::sqrt(dx*dx+dz*dz);
}
inline float Clamp(float v,float lo,float hi) noexcept { return v<lo ? lo : v>hi ? hi : v; }
// The angle into [-pi, pi]; no loop (an infinite or huge angle read from the game must not hang the game thread):
// not finite gives 0.
inline float Wrap(float a) noexcept {
    if(!std::isfinite(a))return 0.0f;
    return std::remainder(a,2.0f*kPi);
}
// The unit horizontal direction from a to b; false when they stand on one spot.
inline bool HorizDir(const float* a,const float* b,float* out) noexcept {
    const float dx=b[0]-a[0],dz=b[2]-a[2],l=std::sqrt(dx*dx+dz*dz);
    if(!(l>1e-4f))return false;
    out[0]=dx/l;out[1]=0.0f;out[2]=dz/l;
    return true;
}
// How far `p` is from the segment a-b, and where along it (0..1, clamped) the nearest point lies.
inline float SegmentDist(const float* a,const float* b,const float* p,float* along) noexcept {
    const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]},q[3]={p[0]-a[0],p[1]-a[1],p[2]-a[2]};
    const float dd=Dot(d,d);
    const float t=dd>1e-6f ? Clamp(Dot(q,d)/dd,0.0f,1.0f) : 0.0f;
    if(along)*along=t;
    const float c[3]={q[0]-d[0]*t,q[1]-d[1]*t,q[2]-d[2]*t};
    return Len(c);
}

// --- A soldier's intent block (docs/notes/npc-ai-design.md §3.1) ---
// The look a soldier is given towards world direction `dir` as the stock AI gives it (0x5A2B50 at 0x5A2FFB): 0x4E100
// turns the direction into (pitch = -atan2(dy, horizontal), yaw = atan2(dx, dz)); d60 = wrap(pitch - cur pitch) x gain,
// d64 = wrap(yaw - cur yaw) x gain, each clamped to `most` rad a frame. False for a zero direction.
inline bool AimDelta(float curPitch,float curYaw,const float* dir,float gain,float most,float* out) noexcept {
    const float h=std::sqrt(dir[0]*dir[0]+dir[2]*dir[2]);
    if(!(h>1e-6f) && !(std::fabs(dir[1])>1e-6f))return false;
    const float pitch=-std::atan2(dir[1],h),yaw=h>1e-6f ? std::atan2(dir[0],dir[2]) : curYaw;
    out[0]=Clamp(Wrap(pitch-curPitch)*gain,-most,most);
    out[1]=Clamp(Wrap(yaw-curYaw)*gain,-most,most);
    return true;
}
// The aim's error (rad) between the soldier's look (pitch, yaw) and world direction `dir`.
inline float AimError(float curPitch,float curYaw,const float* dir) noexcept {
    const float h=std::sqrt(dir[0]*dir[0]+dir[2]*dir[2]);
    const float pitch=-std::atan2(dir[1],h),yaw=std::atan2(dir[0],dir[2]);
    const float dp=Wrap(pitch-curPitch),dy=Wrap(yaw-curYaw)*std::cos(pitch);
    return std::sqrt(dp*dp+dy*dy);
}
// The local move stick (d50.x, d50.z) for world horizontal direction `dir` at `magnitude` (0..1), the soldier's yaw
// `yaw`: the inverse of 0x56D350's world = x (cos, 0, -sin) + z (sin, 0, cos).
inline void LocalMove(float yaw,const float* dir,float magnitude,float* x,float* z) noexcept {
    const float s=std::sin(yaw),c=std::cos(yaw);
    float lx=dir[0]*c-dir[2]*s,lz=dir[0]*s+dir[2]*c;
    const float l=std::sqrt(lx*lx+lz*lz);
    if(l>1e-6f){lx/=l;lz/=l;}
    *x=lx*magnitude;*z=lz*magnitude;
}
// The world direction of local stick (x, z) at yaw `yaw` (what 0x56D350 does with it).
inline void WorldMove(float yaw,float x,float z,float* out) noexcept {
    const float s=std::sin(yaw),c=std::cos(yaw);
    out[0]=x*c+z*s;out[1]=0.0f;out[2]=-x*s+z*c;
}
// A roll's stick: the stock roll needs |d50.x| over 0.35 (0x1790138); a way out straight back or ahead gets a side
// component of at least `side` towards the side it leans to (right when none).
inline void RollStick(float x,float z,float side,float* ox,float* oz) noexcept {
    const float s=x<0.0f ? -1.0f : 1.0f;
    float ax=std::fabs(x);
    if(ax<side)ax=side;
    const float rz=std::sqrt(1.0f-ax*ax>0.0f ? 1.0f-ax*ax : 0.0f)*(z<0.0f ? -1.0f : 1.0f);
    *ox=s*ax;*oz=std::fabs(z)>1e-6f ? rz : 0.0f;
}

// --- Script control (A, docs/notes/npc-ai-design.md §4.2) ---
// What the stock fields say of a unit: its route (+0x4A8), its root leader (up +0x548) the local player or an NPC with
// a route, its fixed position (+0x380 bit 15), a direction order's frames (+0x4E0), the explorer a Navigation one
// (an escort), it has an NPC leader at all.
struct ScriptFacts { bool route,rootPlayer,rootRouted,fixed,escort,npcLeader; int directionFrames; };
enum class Control : std::uint8_t { free, squad, recruited, script, hold, escort };
// Script control first (the unit's moves left to the stock AI while it lasts), then recruited, in an NPC squad, free.
inline Control Classify(const ScriptFacts& f) noexcept {
    if(f.route || f.rootRouted)return f.escort ? Control::escort : Control::script;
    if(f.fixed || f.directionFrames>0)return Control::hold;
    if(f.rootPlayer)return Control::recruited;
    return f.npcLeader ? Control::squad : Control::free;
}
inline bool Scripted(Control c) noexcept { return c==Control::script || c==Control::hold || c==Control::escort; }
// Who leads a squad: the plugin's own AI (free, or an NPC squad of any size), the player who recruited it, or the
// mission's script. A panel order (a guard point, an engage area) means something only under the lead it was given in:
// the stock changes the lead on its own (a player walking up recruits a squad, a script takes it), and an order kept
// across that change pins the squad to a point its new lead never asked for (§6.2).
enum class Lead : std::uint8_t { own, player, script };
inline Lead LeadOf(Control c) noexcept { return Scripted(c) ? Lead::script : c==Control::recruited ? Lead::player : Lead::own; }
// The end of a script's control (A3, §4.4): a unit the script controlled and no longer does, `settleMs` running (not
// the gap between two of the script's orders), is released once: Step is true that one time. Scripted again before or
// after: watched again from the start.
struct ScriptWatch { bool was,released; std::uint64_t endAt; };
inline bool Step(ScriptWatch& w,bool scripted,std::uint64_t now,std::uint64_t settleMs) noexcept {
    if(scripted){w.was=true;w.released=false;w.endAt=0;return false;}
    if(!w.was || w.released)return false;
    if(!w.endAt){w.endAt=now;return settleMs==0 ? (w.released=true) : false;}
    if(now-w.endAt<settleMs)return false;
    w.released=true;
    return true;
}

// --- Fire lanes (B1) ---
// The player's lane: from their eye along their aim to `end` (the first wall or enemy, else their weapon's reach),
// `radius` m wide (the spread their rounds and an NPC's body take up).
struct Lane { float from[3],to[3],radius; };
// `p` stands in the lane (between its ends, within its radius).
inline bool InLane(const Lane& lane,const float* p) noexcept {
    float t;
    const float d=SegmentDist(lane.from,lane.to,p,&t);
    return t>0.0f && t<1.0f && d<lane.radius;
}
// The horizontal way out of the lane for `p` (unit, at a right angle to it, the side `p` is already on); false when `p`
// is not in it. Standing right on the line, the lane's right.
inline bool LaneEscape(const Lane& lane,const float* p,float* out) noexcept {
    if(!InLane(lane,p))return false;
    const float d[3]={lane.to[0]-lane.from[0],0.0f,lane.to[2]-lane.from[2]};
    const float l=std::sqrt(d[0]*d[0]+d[2]*d[2]);
    if(!(l>1e-3f))return false;
    const float right[3]={d[2]/l,0.0f,-d[0]/l};
    const float q[3]={p[0]-lane.from[0],0.0f,p[2]-lane.from[2]};
    const float side=Dot(q,right)>=0.0f ? 1.0f : -1.0f;
    for(int i=0;i<3;++i)out[i]=right[i]*side;
    return true;
}
// A friend (or the player) the shot must not touch: where they are and how wide they stand.
struct Friend { float pos[3],radius; };
// Precompute the shot geometry once, then test the line and landing area independently against each candidate.
struct Shot {
    Shot() noexcept=default;
    Shot(const float* start,const float* end,float spreadRadius,float blastRadius) noexcept:
        from(start),to(end),direction{end[0]-start[0],end[1]-start[1],end[2]-start[2]},
        lengthSquared(Dot(direction,direction)),spread(spreadRadius),blast(blastRadius) {}
    bool BlocksLine(const Friend& f) const noexcept {
        if(!(lengthSquared>1e-6f))return false;
        const float q[3]={f.pos[0]-from[0],f.pos[1]-from[1],f.pos[2]-from[2]};
        const float t=Clamp(Dot(q,direction)/lengthSquared,0.0f,1.0f);
        if(!(t>0.0f))return false;
        const float offset[3]={q[0]-direction[0]*t,q[1]-direction[1]*t,q[2]-direction[2]*t};
        return Len(offset)<f.radius+spread;
    }
    bool BlocksBlast(const Friend& f) const noexcept {
        return blast>0.0f && Dist(to,f.pos)<BlastMargin(f.radius);
    }
    float BlastMargin(float radius) const noexcept { return blast*1.25f+radius; }
    const float* from=nullptr;
    const float* to=nullptr;
    float direction[3]{},lengthSquared=0,spread=0,blast=0;
};

inline bool ShotClear(const float* from,const float* to,float spread,float blast,const Friend* friends,int n) noexcept {
    const Shot shot(from,to,spread,blast);
    for(int i=0;i<n;++i)
        if(shot.BlocksLine(friends[i]) || shot.BlocksBlast(friends[i]))return false;
    return true;
}

// --- Arms (B2, B3) ---
enum class TargetKind : std::uint8_t { light, large, air };   // (not "small": a Windows macro)
// One weapon the soldier carries: its true reach (m: speed x life), its blast radius (0: none), homing, its shots ready
// (ammo in the magazine and not reloading), its damage a second (any consistent measure), whether it is fit to hit
// flyers, and its own minimum range (a blast weapon: the blast must not reach the shooter).
struct Arm { float reach,blast,dps; bool homing,ready,antiAir; };
// The generated Air Raider carries the Limpet in slot 0 and the stock gunship marker in slot 1.
// The marker's hit calls fire down onto it. Keep it away from the squad and inside the marker's own reach.
constexpr int RaiderArm(const Arm& marker,float distance,bool airAllowed,bool friendNearby) noexcept {
    return airAllowed && marker.ready && !friendNearby && distance>=20.0f && distance<=marker.reach ? 1 : 0;
}
inline float MinRange(const Arm& a) noexcept { return a.blast>0.0f ? a.blast*1.5f+2.0f : 0.0f; }
// How good arm `a` is against a target `dist` m off of `kind`; below 0: unusable now. A friend near the target rules out
// a blast weapon.
inline float ArmScore(const Arm& a,float dist,TargetKind kind,bool friendNearTarget) noexcept {
    if(!a.ready || !(a.reach>0.0f) || dist>a.reach || dist<MinRange(a))return -1.0f;
    if(friendNearTarget && a.blast>0.0f)return -1.0f;
    float s=a.dps>0.0f ? a.dps : 1.0f;
    if(kind==TargetKind::air)s*=a.homing || a.antiAir ? 3.0f : 0.5f;
    if(kind==TargetKind::large && a.blast>0.0f)s*=1.5f;
    if(kind==TargetKind::light && a.blast>0.0f)s*=1.2f;   // a crowd of small ones: the blast takes several
    // The far end of a reach is where rounds miss most: a little credit for the target well inside it.
    return s*(1.2f-0.4f*dist/a.reach);
}
// The arm to fire at a target `dist` m off (index), -1 when none can. `current` is kept unless another scores a
// quarter better (no switching back and forth every frame).
inline int PickArm(const Arm* arms,int n,int current,float dist,TargetKind kind,bool friendNearTarget) noexcept {
    int best=-1;float bestScore=0.0f;
    for(int i=0;i<n;++i) {
        const float s=ArmScore(arms[i],dist,kind,friendNearTarget);
        if(s>bestScore){best=i;bestScore=s;}
    }
    if(current>=0 && current<n && best!=current) {
        const float keep=ArmScore(arms[current],dist,kind,friendNearTarget);
        if(keep>0.0f && keep*1.25f>=bestScore)return current;
    }
    return best;
}
// The range it fights at: `share` of its longest ready reach (ready or reloading: it closes for the gun it will
// have), no nearer than its blast weapons allow; 0 with no arm.
inline float EngageRange(const Arm* arms,int n,float share) noexcept {
    float reach=0.0f,floor=0.0f;
    for(int i=0;i<n;++i) {
        if(arms[i].reach>reach)reach=arms[i].reach;
        if(MinRange(arms[i])>floor && arms[i].reach>MinRange(arms[i]))floor=MinRange(arms[i]);
    }
    const float r=reach*share;
    return r>floor ? r : (reach>floor ? floor : reach);
}

// The target (npcai.cpp PickTarget): among the enemies in its scope, the nearest (from its eye, in three dimensions),
// the current one kKeepTarget m nearer; but one out of every weapon's reach (`reach`: its longest, 0 unknown) only with
// none in reach (kOutOfReach). Until 2026-10-10 the nearest only: with the enemies near it gone a soldier stared at a
// flying one 1 km up over its scope's ground (the 2026-10-10 log: reach 150 m, 268 looks, never a shot) while a nearer
// one in reach was there for the next soldier along.
constexpr float kKeepTarget=20.0f,kOutOfReach=100000.0f;
inline float TargetScore(float dist,float reach,bool current) noexcept {
    return dist-(current ? kKeepTarget : 0.0f)+(reach>0.0f && dist>reach ? kOutOfReach : 0.0f);
}
// The index of the target among `n` (aimOf(i): its lock point; isCurrent(i): it is the one held; usable(i): its fire at
// it not wasted, wasted_fire.h), -1 with none in scope: within `scope` m of `anchor` over the ground (Horiz), ranked by
// TargetScore from `eye`. usable is asked last, only of one that would become the best: it is the costly test (a
// stress mission's 600 soldiers over 1000 enemies spent half the game thread in it), and an unusable one is skipped
// either way, so the pick is the same.
// pull(i): metres off its score (the side's weight for it: tactical_team.h PullMetres; within +-maxPull, the grid's
// bound takes it so).
template<class AimOf,class IsCurrent,class Usable,class Pull>
int PickTarget(int n,AimOf aimOf,IsCurrent isCurrent,Usable usable,const float* eye,const float* anchor,float scope,
               float reach,Pull pull) noexcept {
    int best=-1;float bestScore=0.0f;
    for(int i=0;i<n;++i) {
        const float* aim=aimOf(i);
        if(Horiz(anchor,aim)>scope)continue;
        const float score=TargetScore(Dist(eye,aim),reach,isCurrent(i))-pull(i);
        if(!(best<0 || score<bestScore) || !usable(i))continue;
        best=i;bestScore=score;
    }
    return best;
}
template<class AimOf,class IsCurrent,class Usable>
int PickTarget(int n,AimOf aimOf,IsCurrent isCurrent,Usable usable,const float* eye,const float* anchor,float scope,
               float reach) noexcept {
    return PickTarget(n,aimOf,isCurrent,usable,eye,anchor,scope,reach,[](int) noexcept { return 0.0f; });
}

// --- Crowding (B4, B5) ---
struct Threat { float pos[3],radius; };   // radius: how big it is (its reach to bite or grab)
enum class Move : std::uint8_t { hold, back, sidestep, roll };
struct Evade { Move move; float dir[3]; float pressure; int close; };
// What to do with `threats` round `pos`: each within `danger` m (past its own radius) presses with (1 - gap/danger);
// the way out is away from their weighted centre. A pressure of `crowd` or more, or one within `grab` m: back off;
// one within `grab` with the roll ready: roll (out, along the way out); else side-step across the nearest's line
// when it comes straight on.
inline Evade CrowdResponse(const float* pos,const Threat* threats,int n,float danger,float crowd,float grab,
                           bool rollReady) noexcept {
    Evade e{Move::hold,{0.0f,0.0f,0.0f},0.0f,0};
    float push[3]={0.0f,0.0f,0.0f},nearest=1e30f;int ni=-1;
    for(int i=0;i<n;++i) {
        const float gap=Horiz(pos,threats[i].pos)-threats[i].radius;
        if(gap>=danger)continue;
        const float w=1.0f-Clamp(gap,0.0f,danger)/danger;
        float d[3];
        if(!HorizDir(threats[i].pos,pos,d)){d[0]=1.0f;d[2]=0.0f;}
        for(int k=0;k<3;k+=2)push[k]+=d[k]*w;
        e.pressure+=w;++e.close;
        if(gap<nearest){nearest=gap;ni=i;}
    }
    if(ni<0)return e;
    const float l=std::sqrt(push[0]*push[0]+push[2]*push[2]);
    if(l>1e-4f){e.dir[0]=push[0]/l;e.dir[2]=push[2]/l;}
    else HorizDir(threats[ni].pos,pos,e.dir);   // surrounded evenly: straight away from the nearest
    if(nearest<grab && rollReady){e.move=Move::roll;return e;}
    if(nearest<grab || e.pressure>=crowd){e.move=Move::back;return e;}
    if(e.close==1) {   // one coming on: step across its line
        const float right[3]={e.dir[2],0.0f,-e.dir[0]};
        for(int k=0;k<3;++k)e.dir[k]=right[k];
        e.move=Move::sidestep;
    }
    return e;
}

// --- The combat spot (B1, B7) ---
// Clamp `target` horizontally to within `leash` m of `anchor` (preserving target's y for 3D navmesh).
inline void ClampToLeash(const float* anchor,const float* target,float leash,float* out) noexcept {
    out[0]=target[0];out[1]=target[1];out[2]=target[2];
    if(!(leash>0.0f))return;
    const float off=Horiz(anchor,target);
    if(off>leash) {
        const float k=leash/off;
        out[0]=anchor[0]+(target[0]-anchor[0])*k;
        out[2]=anchor[2]+(target[2]-anchor[2])*k;
    }
}
// Minimum stop distance when advancing toward an occluded target to gain line of sight.
constexpr float kAdvanceStopMin=4.0f,kPeekStep=5.0f,kPeekStop=1.5f;
inline float AdvanceStop(float minRange) noexcept {
    return minRange>kAdvanceStopMin ? minRange : kAdvanceStopMin;
}
// Where to fight `target` from: on the ring `range` m round it, at the bearing nearer `pos` of the two `flank` rad either
// side of the player's own bearing from the target (beside the player, never between them and it); with no player,
// straight back from the target towards `pos`.
inline void CombatSpot(const float* pos,const float* target,const float* playerAt,float range,float flank,float* out) noexcept {
    float base[3];
    const float* from=playerAt ? playerAt : pos;
    if(!HorizDir(target,from,base)){base[0]=1.0f;base[2]=0.0f;}
    float a=std::atan2(base[0],base[2]);
    if(playerAt) {
        float mine[3];
        const float me=HorizDir(target,pos,mine) ? std::atan2(mine[0],mine[2]) : a;
        const float l=a-flank,r=a+flank;
        a=std::fabs(Wrap(me-l))<=std::fabs(Wrap(me-r)) ? l : r;
    }
    out[0]=target[0]+std::sin(a)*range;out[1]=pos[1];out[2]=target[2]+std::cos(a)*range;
}
// The opposite flank of CombatSpot when `playerAt` is set (the other of +-flank round the player's bearing).
inline bool CombatSpotAlt(const float* pos,const float* target,const float* playerAt,float range,float flank,float* out) noexcept {
    if(!playerAt || !(flank>1e-3f))return false;
    float base[3];
    if(!HorizDir(target,playerAt,base)){base[0]=1.0f;base[2]=0.0f;}
    const float a0=std::atan2(base[0],base[2]);
    float mine[3];
    const float me=HorizDir(target,pos,mine) ? std::atan2(mine[0],mine[2]) : a0;
    const float l=a0-flank,r=a0+flank;
    const float a=std::fabs(Wrap(me-l))<=std::fabs(Wrap(me-r)) ? r : l;
    out[0]=target[0]+std::sin(a)*range;out[1]=pos[1];out[2]=target[2]+std::cos(a)*range;
    return true;
}

// LOS-aware combat movement decision:
//  - When current LOS is blocked (!hasLos): try a short unobstructed side-step (pillar/cover peek) inside `leash`,
//    then check if the preferred CombatSpot itself has LOS; if all are occluded (a street/corridor corner), advance
//    toward `aim` (clamped to `leash`) so navmesh / grid routing walks round the corner until LOS opens.
//  - When current LOS is clear (hasLos): prefer CombatSpot (or its opposite flank) only if it also has LOS; never
//    walk back behind cover into an occluded CombatSpot (preventing corner ping-pong). If already in [minRange, reach],
//    hold here and fire; if out of reach, close toward `aim` inside `leash`; if closer than `minRange`, back out to spot.
struct CombatMove {
    bool advance;
    bool holdHere;
    float goal[3];
    float stop;
};
template<class HasSight,class StepClear>
inline CombatMove PlanCombatMove(const float* pos,const float* aim,const float* anchor,const float* playerAt,
                                 float engage,float reach,float minRange,float leash,float flank,float spotStop,
                                 bool hasLos,HasSight hasSight,StepClear stepClear) noexcept {
    CombatMove m{false,false,{pos[0],pos[1],pos[2]},spotStop};
    float spot[3];
    CombatSpot(pos,aim,playerAt,engage,flank,spot);
    ClampToLeash(anchor,spot,leash,spot);
    if(!hasLos) {
        float toTarget[3];
        if(HorizDir(pos,aim,toTarget)) {
            const float right[3]={toTarget[2],0.0f,-toTarget[0]};
            // Try stepping out right or left of local cover (e.g. pillar) if directly walkable and clear to target.
            for(int k=0;k<2;++k) {
                const float side=k==0 ? 1.0f : -1.0f;
                float cand[3]={pos[0]+right[0]*(side*kPeekStep),pos[1],pos[2]+right[2]*(side*kPeekStep)};
                ClampToLeash(anchor,cand,leash,cand);
                if(Horiz(pos,cand)>=1.0f && stepClear(cand) && hasSight(cand)) {
                    m.advance=true;m.stop=kPeekStop;
                    m.goal[0]=cand[0];m.goal[1]=cand[1];m.goal[2]=cand[2];
                    return m;
                }
            }
        }
        if(hasSight(spot)) {
            m.goal[0]=spot[0];m.goal[1]=spot[1];m.goal[2]=spot[2];
            return m;
        }
        ClampToLeash(anchor,aim,leash,m.goal);
        m.advance=true;
        m.stop=AdvanceStop(minRange);
        return m;
    }
    if(hasSight(spot)) {
        m.goal[0]=spot[0];m.goal[1]=spot[1];m.goal[2]=spot[2];
        return m;
    }
    float alt[3];
    if(CombatSpotAlt(pos,aim,playerAt,engage,flank,alt)) {
        ClampToLeash(anchor,alt,leash,alt);
        if(hasSight(alt)) {
            m.goal[0]=alt[0];m.goal[1]=alt[1];m.goal[2]=alt[2];
            return m;
        }
    }
    const float dist=Dist(pos,aim);
    if(dist<minRange) {
        m.goal[0]=spot[0];m.goal[1]=spot[1];m.goal[2]=spot[2];
        return m;
    }
    if(reach>0.0f && dist>reach) {
        ClampToLeash(anchor,aim,leash,m.goal);
        m.advance=true;
        m.stop=AdvanceStop(minRange);
        return m;
    }
    m.holdHere=true;
    return m;
}

// --- Squads (B8, C) ---
struct Member { std::uint32_t id; bool alive,player; float hp; int rank; float pos[3]; };
// The next leader: the live non-player member of the highest rank, then the most HP, then the lowest id; -1: none left.
inline int PickLeader(const Member* m,int n) noexcept {
    int best=-1;
    for(int i=0;i<n;++i) {
        if(!m[i].alive || m[i].player)continue;
        if(best<0)best=i;
        else if(m[i].rank!=m[best].rank){if(m[i].rank>m[best].rank)best=i;}
        else if(m[i].hp!=m[best].hp){if(m[i].hp>m[best].hp)best=i;}
        else if(m[i].id<m[best].id)best=i;
    }
    return best;
}
// A squad down to `alive` members: join another (the nearest within `joinRange`, of `others` squads' leader points)
// when fewer than `minSize` are left; the index of that squad, -1 to keep going alone.
inline int JoinSquad(int alive,int minSize,const float* at,const float (*others)[3],const int* sizes,int n,int maxSize,
                     float joinRange) noexcept {
    if(alive<=0 || alive>=minSize)return -1;
    int best=-1;float bestD=joinRange;
    for(int i=0;i<n;++i) {
        if(sizes[i]+alive>maxSize)continue;
        const float d=Horiz(at,others[i]);
        if(d<=bestD){bestD=d;best=i;}
    }
    return best;
}
// Dismissed squads wait `cooldownMs` before they may be recruited again (C).
struct Cooldown { std::uint32_t squad; std::uint64_t until; };
template<int N> struct Cooldowns {
    Cooldown list[N]{};
    void Start(std::uint32_t squad,std::uint64_t now,std::uint64_t ms) noexcept {
        Cooldown* slot=&list[0];
        for(auto& c:list) {
            if(c.squad==squad){slot=&c;break;}
            if(c.until<slot->until)slot=&c;   // a free (0) or the soonest done
        }
        slot->squad=squad;slot->until=now+ms;
    }
    bool Ready(std::uint32_t squad,std::uint64_t now) const noexcept {
        for(const auto& c:list)if(c.squad==squad && c.until>now)return false;
        return true;
    }
    std::uint64_t Left(std::uint32_t squad,std::uint64_t now) const noexcept {
        for(const auto& c:list)if(c.squad==squad && c.until>now)return c.until-now;
        return 0;
    }
};

// --- The mark (C) ---
// A marked enemy is taken first by a unit at `pos` when it is within the unit's weapon reach plus how far the unit may
// move from where it stands under its order (`moveRadius`).
inline bool MarkInReach(const float* pos,const float* mark,float reach,float moveRadius) noexcept {
    return Dist(pos,mark)<=reach+moveRadius;
}

// --- Ground vehicles (D) ---
// The way back to `post` for a vehicle at `pos` with matrix rows `right` (+0x60) and `forward` (+0x80), in the stock
// driver's own terms (0x661020): the bearing = atan2(d . right, d . forward) of the post (d its horizontal offset),
// the seat-0 steering the stock writes from it -clamp(bearing x 10, +-1) (+0x2C0) and the throttle -throttle (+0x2C4).
// Within `hold` m: none (`active` false). More than `backAngle` off the nose and nearer than `reverseMax` m: it reverses
// onto it as the stock reverses (bearing + pi, throttle -1); else it drives at it, turning on the spot while more than
// `turnOnSpot` off (the stock's 0.314). The throttle ramps down over the last 10 m.
struct Steer { bool active,reverse; float bearing,throttle,dist; };
inline Steer ReturnToPost(const float* pos,const float* right,const float* forward,const float* post,float hold,
                          float reverseMax,float backAngle,float turnOnSpot) noexcept {
    Steer s{false,false,0.0f,0.0f,Horiz(pos,post)};
    if(s.dist<=hold)return s;
    const float d[3]={post[0]-pos[0],0.0f,post[2]-pos[2]};
    const float x=d[0]*right[0]+d[2]*right[2],z=d[0]*forward[0]+d[2]*forward[2];
    if(!(std::fabs(x)+std::fabs(z)>1e-4f))return s;
    s.bearing=std::atan2(x,z);
    s.active=true;
    const float ramp=Clamp((s.dist-hold)/10.0f,0.25f,1.0f);
    if(std::fabs(s.bearing)>backAngle && s.dist<reverseMax) {
        s.reverse=true;
        s.bearing=Wrap(s.bearing+kPi);   // the tail onto the post
        s.throttle=-ramp;
        return s;
    }
    s.throttle=std::fabs(s.bearing)>turnOnSpot ? 0.0f : ramp;
    return s;
}
// --- Boarding (npcai.cpp Board) ---
// The native trigger is a sphere of `reach` round the seat's riding point; the soldier walks to the floor `drop` m under
// that point and the walk ends once it stands within the returned horizontal distance of the floor point. The old fixed
// 0.5 m stop ignored the drop: with the riding point high over its floor (drop > sqrt(reach^2 - 0.25)) a walk that had
// "arrived" 0.3-0.5 m off stood outside the sphere, the soldier waited there and the order lapsed after kBoardMs (the
// user, 2026-10-12: "有些npc派他上车的时候有几率被卡住导致上不了车" -- the chance being where in the stop circle it
// arrived). The stop is now the room the sphere actually leaves at that height (its feet up to kBoardFeet over the floor
// point), kBoardShare of it: anywhere within it is inside the sphere. 0: less room than kBoardStopLeast (the floor out of
// the sphere, or at its very rim), no stand to walk to.
constexpr float kBoardStopMost=0.5f,kBoardStopLeast=0.1f,kBoardFeet=0.05f,kBoardShare=0.9f;
// The room itself (kBoardShare of it, unclamped): the horizontal radius round the floor point within which a soldier
// standing on that floor is inside the sphere and boards. 0: none. The route there (crew::Hull) need not go round the
// vehicle within it: the soldier is seated as it steps in.
inline float BoardRoom(float drop,float reach) noexcept {
    if(!std::isfinite(drop) || !std::isfinite(reach))return 0.0f;
    const float up=std::fabs(drop)+kBoardFeet,room=reach*reach-up*up;
    return room>0.0f ? std::sqrt(room)*kBoardShare : 0.0f;
}
inline float BoardStop(float drop,float reach) noexcept {
    const float side=BoardRoom(drop,reach);
    return side<kBoardStopLeast ? 0.0f : side<kBoardStopMost ? side : kBoardStopMost;
}

// A doorway may be centred on a kerb or a gap. Probe the centre first,
// then the adjacent floor inside the same spherical boarding trigger.
// Subtract the offset from BOTH the stop and the hull exemption.
template<class Ray>
inline float BoardingFloor(const float* at,float reach,float* point,Ray ray) noexcept {
    if(!std::isfinite(reach) || reach<=0 || !std::isfinite(at[0]+at[1]+at[2]))return 0;
    constexpr float directions[][2]={{0,0},{1,0},{-1,0},{0,1},{0,-1}};
    const float shift=reach<2.f ? .35f*reach : .7f;
    for(const auto& direction:directions) {
        const float x=at[0]+shift*direction[0],z=at[2]+shift*direction[1];
        const float above[]={x,at[1]+.3f,z},below[]={x,at[1]-reach,z};
        float hit[3]{};
        if(!(ray(above,below,hit)>=0.f) || !std::isfinite(hit[0]+hit[1]+hit[2]))continue;
        const float dx=hit[0]-at[0],dz=hit[2]-at[2];
        const float room=BoardRoom(at[1]-hit[1],reach)-std::sqrt(dx*dx+dz*dz);
        if(!(room>=kBoardStopLeast))continue;
        for(int k=0;k<3;++k)point[k]=hit[k];
        return room;
    }
    return 0;
}

// A board order's walk (npcai.cpp Board): `best` the nearest the soldier has been to its seat's riding point, `since`
// when it last got `step` m nearer than that. Each frame at `off` m: a new best renews the order. Dropped (false) once
// `window` ms passed with no such step: a soldier still walking to a seat 150 m off keeps the order however long the walk
// takes, one held up (blocked, pulled away, fighting) gives it up.
struct BoardWalk { float best; std::uint64_t since; };
inline bool BoardWalking(BoardWalk& w,float off,std::uint64_t now,std::uint64_t window,float step) noexcept {
    if(off<w.best-step){w.best=off;w.since=now;}
    return now-w.since<=window;
}
// The seat-0 stick block's values for it, as 0x661020 writes them.
inline float SteerStick(const Steer& s) noexcept { return -Clamp(s.bearing*10.0f,-1.0f,1.0f); }
inline float ThrottleStick(const Steer& s) noexcept { return -s.throttle; }
}  // namespace npc
