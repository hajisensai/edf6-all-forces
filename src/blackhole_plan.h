// The black hole call (src/blackhole.cpp plays it; tests/blackhole_plan_test.cpp runs this): its show as a pure function
// of its frame and seed, no game. The look is the one described for Small Magic's 「Singularity」 (a black core over the
// target, a tilted spinning accretion disc, streaks drawn into it, a summoning circle round it, a collapse and a fling at
// the end); none of that mod's code or files is used.
// Timeline, in logic frames (60 a second):
//   open     0 .. kOpenEnd       the circle draws itself, the core grows over the point (kHover m over the ground)
//   pull     kOpenEnd .. kPullEnd every kPullGap frames everything within kReach (kPulls: the caller's enemies, any
//                                corpse, any vehicle no friend rides; nothing past gravity_logic.h kMostLiftKg) is pulled toward
//                                the core (gravity::net::Radial, speed PullSpeed: negative); every kCrushGap frames what is
//                                in the core (kCore) is crushed (a blast, its share of the damage: CrushDamage)
//   collapse kPullEnd .. kBurstAt the core shrinks to a point, the pull at its strongest
//   burst    kBurstAt             the fling (Radial outward, kFlingSpeed over kFlingReach) and the big blast (BurstDamage)
//   after    kBurstAt .. kAfterEnd the flash fades, the circle closes
// Every machine plays the frames itself (blackhole_net_protocol.h); the pulls, crushes and the burst's damage are the
// caller's machine's alone (the pull goes to every peer's copies through gravity::net::Radial, the damage is the caller's).
// Several shows at once: Table (each its key {origin, serial}), and PlanTick / StartFrame / Behind / EndSeek for the frames
// a tick plays (a hitch played out, a late join sought to: the one-off events of the frames between dropped).
#pragma once
#include "gravity_logic.h"
#include <cmath>
#include <cstdint>

namespace crew::blackhole {
constexpr int kFps=60;
constexpr int kOpenEnd=90;          // 1.5 s
constexpr int kPullEnd=kOpenEnd+540;   // 9 s of pull
constexpr int kBurstAt=kPullEnd+36;    // 0.6 s of collapse
constexpr int kAfterEnd=kBurstAt+120;  // 2 s of after
constexpr float kHover=16.0f;       // m: the core over the ground under the target
constexpr float kReach=70.0f;       // m: the pull's reach round the core (gravity_net_protocol.h kMostRadial 200)
// What the pulls and the fling move (gravity_logic.h kRadial*): everything in range as Small Magic's singularity does, the
// caller's enemies, the corpses and the vehicles no friend rides (the maintainer, 2026-11-28); never a live friend on foot.
constexpr unsigned char kPulls=::gravmath::kRadialEnemies|::gravmath::kRadialCorpses|::gravmath::kRadialVehicles;
constexpr float kCore=18.0f;        // m: what is crushed round the core (its sphere reaches the ground under it: buildings there too)
constexpr float kCoreLook=7.0f;     // m: the black core's drawn radius at its full
constexpr float kDiskOuter=26.0f;   // m: the accretion disc's outer edge at its full
constexpr float kCircleRadius=42.0f;   // m: the summoning circle on the ground
constexpr int kPullGap=6;           // a pull every 0.1 s
constexpr float kPullMost=-28.0f;   // m/s inflow a pull sets at the core at the strongest (RadialVelocity: 0.3 of it at the edge)
constexpr int kCrushGap=30;         // a crush every 0.5 s
constexpr float kCrushShare=0.6f;   // of the call's damage the crushes deal together; the burst the rest
constexpr float kFlingSpeed=60.0f;  // m/s outward at the core (gravity_net_protocol.h kMostRadialSpeed 200)
constexpr float kFlingReach=55.0f;
constexpr float kBurstRadius=40.0f; // m: the burst's blast
constexpr int kStreaks=6;           // streaks born a frame (drawn into the core) while it pulls
constexpr int kStreakLife=40;       // frames a streak flies

enum class Phase : std::uint8_t { open, pull, collapse, after, over };
constexpr Phase PhaseAt(int f) noexcept {
    return f<kOpenEnd ? Phase::open : f<kPullEnd ? Phase::pull : f<kBurstAt ? Phase::collapse : f<kAfterEnd ? Phase::after : Phase::over;
}
constexpr float Clamp01(float x) noexcept { return x<0.0f ? 0.0f : x>1.0f ? 1.0f : x; }
constexpr float Smooth(float x) noexcept { return Clamp01(x)*Clamp01(x)*(3.0f-2.0f*Clamp01(x)); }

// The core's size (0 none, 1 full) at frame `f`: grows in the open, a slow breath while it pulls, shrinks to a speck in
// the collapse, none after.
inline float CoreScale(int f) noexcept {
    if(f<0)return 0.0f;
    if(f<kOpenEnd)return Smooth(static_cast<float>(f)/kOpenEnd);
    if(f<kPullEnd)return 1.0f+0.06f*std::sin(static_cast<float>(f-kOpenEnd)*0.105f);
    if(f<kBurstAt)return 1.0f-0.92f*Smooth(static_cast<float>(f-kPullEnd)/(kBurstAt-kPullEnd));
    return 0.0f;
}
// The summoning circle's reveal (0..1) and fade (1 shown, 0 gone).
inline float CircleShown(int f) noexcept {
    if(f<0 || f>=kAfterEnd)return 0.0f;
    if(f<kBurstAt)return 1.0f;
    return 1.0f-Smooth(static_cast<float>(f-kBurstAt)/(kAfterEnd-kBurstAt));
}
// The pull a pulse at frame `f` adds at the core (m/s, negative toward it): 0 before the last third of the open, then up
// to kPullMost in the first two seconds of the pull, at it until the collapse, 1.5 times it in the collapse.
inline float PullSpeed(int f) noexcept {
    constexpr int from=kOpenEnd-30,full=kOpenEnd+120;
    if(f<from || f>=kBurstAt)return 0.0f;
    if(f>=kPullEnd)return kPullMost*1.5f;
    return kPullMost*Smooth(static_cast<float>(f-from)/(full-from));
}
constexpr bool PulseAt(int f) noexcept { return f>=kOpenEnd-30 && f<kBurstAt && (f-(kOpenEnd-30))%kPullGap==0; }
constexpr bool CrushAt(int f) noexcept { return f>=kOpenEnd && f<kBurstAt && (f-kOpenEnd)%kCrushGap==0; }
constexpr int CrushCount() noexcept { return (kBurstAt-1-kOpenEnd)/kCrushGap+1; }
inline float CrushDamage(float damage) noexcept {
    return damage>0.0f && std::isfinite(damage) ? damage*kCrushShare/static_cast<float>(CrushCount()) : 0.0f;
}
inline float BurstDamage(float damage) noexcept {
    return damage>0.0f && std::isfinite(damage) ? damage*(1.0f-kCrushShare) : 0.0f;
}
// Whether streaks are born at frame `f` (from the open's half to the collapse).
constexpr bool StreaksAt(int f) noexcept { return f>=kOpenEnd/2 && f<kBurstAt; }

// The seeded stream (splitmix64), and a frame's own: a frame's events never depend on how many frames before it were
// played (a late joiner, a seek).
struct Rng {
    std::uint64_t s;
    std::uint64_t Next() noexcept {
        std::uint64_t z=(s+=0x9E3779B97F4A7C15ull);
        z=(z^(z>>30))*0xBF58476D1CE4E5B9ull;
        z=(z^(z>>27))*0x94D049BB133111EBull;
        return z^(z>>31);
    }
    float Unit() noexcept { return static_cast<float>(Next()>>40)*(1.0f/16777216.0f); }   // [0, 1)
};
inline Rng FrameRng(std::uint64_t seed,int frame) noexcept {
    Rng r{seed^(0xD1B54A32D192ED03ull*static_cast<std::uint64_t>(frame+1))};
    r.Next();
    return r;
}
// The disc's tilt at seed `seed` (a unit normal 15..35 degrees off straight up, its heading the seed's).
inline void DiskNormal(std::uint64_t seed,float* n) noexcept {
    Rng r{seed^0x5DEECE66Dull};
    const float tilt=(15.0f+20.0f*r.Unit())*0.0174533f,head=6.2831853f*r.Unit();
    n[0]=std::sin(tilt)*std::cos(head);n[1]=std::cos(tilt);n[2]=std::sin(tilt)*std::sin(head);
}
// Streak `j` born at frame `f`: where it starts round the core (a direction and a distance, kCore..kReach*0.8 off it),
// relative to the core. It flies into the core over kStreakLife frames (StreakAt).
struct Streak { float from[3]; float width; };
inline Streak StreakBorn(std::uint64_t seed,int f,int j) noexcept {
    Rng r=FrameRng(seed,f*kStreaks+j);
    const float u=2.0f*r.Unit()-1.0f,a=6.2831853f*r.Unit(),s=std::sqrt(1.0f-u*u);
    const float d=kCore+(kReach*0.8f-kCore)*r.Unit();
    Streak k{};
    k.from[0]=s*std::cos(a)*d;k.from[1]=u*0.6f*d;k.from[2]=s*std::sin(a)*d;   // flattened toward the disc
    k.width=0.25f+0.5f*r.Unit();
    return k;
}
// How far along its flight a streak born `age` frames ago is (0 at its start, 1 in the core): faster as it nears.
inline float StreakAlong(int age) noexcept { const float t=Clamp01(static_cast<float>(age)/kStreakLife); return t*t; }

// ---- several shows at once ----
constexpr int kMaxShows=4;
struct Key {
    std::uint32_t origin=0,serial=0;
    bool operator==(const Key& o) const noexcept { return origin==o.origin && serial==o.serial; }
    explicit operator bool() const noexcept { return origin!=0 && serial!=0; }
};
enum class Act : std::uint8_t { none, begin, follow, stop };
class Table {
public:
    struct Head { bool on=false; bool remote=false; Key key{}; };
    int Find(const Key& k) const noexcept {
        if(!k)return -1;
        for(int i=0;i<kMaxShows;++i)if(head_[i].on && head_[i].key==k)return i;
        return -1;
    }
    int Claim(const Key& k,bool remote) noexcept {
        if(!k)return -1;
        int i=Find(k);
        if(i<0)for(int j=0;j<kMaxShows && i<0;++j)if(!head_[j].on)i=j;
        if(i<0)return -1;
        head_[i]=Head{true,remote,k};
        return i;
    }
    void Release(int i) noexcept {
        if(i<0 || i>=kMaxShows || !head_[i].on)return;
        Ended(head_[i].key);
        head_[i]=Head{};
    }
    void Ended(const Key& k) noexcept {
        if(!k || WasEnded(k))return;
        ended_[endedNext_]=k;endedNext_=(endedNext_+1)%kEnded;
    }
    bool WasEnded(const Key& k) const noexcept {
        for(const Key& e:ended_)if(e && e==k)return true;
        return false;
    }
    // A start / keep (`end` false) or an end of show `k`: what it does here.
    Act Receive(const Key& k,bool end) const noexcept {
        if(!k)return Act::none;
        if(Find(k)>=0)return end ? Act::stop : Act::follow;
        return end || WasEnded(k) ? Act::none : Act::begin;
    }
    int Count() const noexcept { int n=0; for(const Head& h:head_)n+=h.on ? 1 : 0; return n; }
    void Reset() noexcept { for(Head& h:head_)h=Head{}; for(Key& e:ended_)e=Key{}; endedNext_=0; }
private:
    static constexpr int kEnded=32;
    Head head_[kMaxShows]{};
    Key ended_[kEnded]{};
    int endedNext_=0;
};

// The frames a tick plays: `from`..`to`; `seek`: `from` sought to, the frames before it dropped.
constexpr int kMostCatchUp=60;
struct TickPlan { bool seek; int from,to; };
inline TickPlan PlanTick(int done,int frame) noexcept {
    if(frame>kAfterEnd)frame=kAfterEnd;
    if(frame<=done)return TickPlan{false,done+1,done};
    if(frame-done>kMostCatchUp)return TickPlan{true,frame,frame};
    return TickPlan{false,done+1,frame};
}
// A peer's show: where it starts here (its caller's frame plus the message's way, an estimate: 推测, not measured),
// whether one played here is too far behind (it seeks forward; a show never goes back), and an end's seek (to just after
// the burst: the after plays out; -1 play on: the caller's ran to its end, or this one is past the burst already).
constexpr int kLeadFrames=6;
constexpr int kResync=30;
inline int StartFrame(int sent) noexcept {
    const int f=sent+kLeadFrames;
    return f<0 ? 0 : f>kAfterEnd ? kAfterEnd : f;
}
inline bool Behind(int done,int sent) noexcept { return StartFrame(sent)-done>kResync; }
inline int EndSeek(int done,int sent) noexcept {
    if(sent>=kAfterEnd || done>=kBurstAt)return -1;
    return kBurstAt+1;
}
}  // namespace crew::blackhole
