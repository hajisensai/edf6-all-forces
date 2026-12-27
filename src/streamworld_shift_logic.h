// The origin shift probe's pure part (src/streamworld_shift.cpp, docs/re/streamworld-re.md §9.1): the request the
// autopilot's `probe swshift ...` passes on, the run's schedule (which sample is due), the round trip's sign, and the
// pass thresholds the analyzer (tests/autopilot/streamworld_shift_analyze.py) applies as well. No game, no Windows:
// tools/streamworld_shift_check.cpp drives it.
#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace swshift {
// The three modes (docs/re/streamworld-re.md §9.1; each moves the game side with the worlds):
//   A pingpong: +d, then -d, ... (net 0); the worlds' bounds go along with the shift (shiftWorld's own finalize).
//   B recentre: as A, then the bounds (world +0x4F0 / +0x500) written back to what they were before the shift.
//   C recentre + rebuild: as B, then every moving body's collision caches dropped (write interface slot 47): the
//     world has no quantizer to rebuild (+0x540 is the solver's info, §3.1), the caches are the only state left that
//     was made against the old coordinates.
enum class Mode : std::uint8_t { kPingpong, kRecentre, kRebuild };
inline char ModeLetter(Mode m) noexcept { return m==Mode::kPingpong ? 'A' : m==Mode::kRecentre ? 'B' : 'C'; }
inline const char* ModeName(Mode m) noexcept {
    return m==Mode::kPingpong ? "pingpong" : m==Mode::kRecentre ? "recentre" : "recentre-rebuild";
}
inline bool RestoresBounds(Mode m) noexcept { return m!=Mode::kPingpong; }
inline bool RebuildsCaches(Mode m) noexcept { return m==Mode::kRebuild; }

constexpr int kMostModes=3;
constexpr int kMostShifts=200;
constexpr float kMostShift=100000.0f;
struct Request {
    Mode modes[kMostModes]{};
    int modeCount=0;
    float d=2000.0f;      // metres, along x and z alike (Offset)
    int n=6;              // shifts a mode (even: the last one brings the world back)
    int waitMs=10000;     // from one shift to the next (post600 is taken at its end)
};

// "mode=ABC d=2000 n=6 wait=10": tokens in any order, each optional but mode. False (and `why`) on anything else: an
// unknown key, a mode letter repeated or unknown, a number out of range. n odd is rounded up (the world comes back).
inline bool ParseRequest(const char* text,Request& out,const char** why) noexcept {
    Request r;
    *why="";
    if(!text){*why="no arguments";return false;}
    const char* p=text;
    bool sawMode=false;
    while(*p) {
        while(*p==' ' || *p=='\t')++p;
        if(!*p)break;
        const char* key=p;
        while(*p && *p!='=' && *p!=' ' && *p!='\t')++p;
        if(*p!='='){*why="a token without '='";return false;}
        const std::size_t keyLen=static_cast<std::size_t>(p-key);
        ++p;
        const char* value=p;
        while(*p && *p!=' ' && *p!='\t')++p;
        const std::size_t valueLen=static_cast<std::size_t>(p-value);
        if(!valueLen){*why="an empty value";return false;}
        char buf[32];
        if(valueLen>=sizeof(buf)){*why="a value too long";return false;}
        std::memcpy(buf,value,valueLen);
        buf[valueLen]=0;
        const auto is=[&](const char* k) noexcept { return std::strlen(k)==keyLen && std::memcmp(k,key,keyLen)==0; };
        if(is("mode")) {
            if(valueLen>static_cast<std::size_t>(kMostModes)){*why="more than three modes";return false;}
            r.modeCount=0;
            for(std::size_t i=0;i<valueLen;++i) {
                const char c=buf[i];
                Mode m;
                if(c=='A' || c=='a')m=Mode::kPingpong;
                else if(c=='B' || c=='b')m=Mode::kRecentre;
                else if(c=='C' || c=='c')m=Mode::kRebuild;
                else {*why="a mode other than A, B, C";return false;}
                for(int j=0;j<r.modeCount;++j)
                    if(r.modes[j]==m){*why="a mode named twice";return false;}
                r.modes[r.modeCount++]=m;
            }
            sawMode=true;
        } else if(is("d")) {
            char* end=nullptr;
            const float d=std::strtof(buf,&end);
            if(end==buf || *end || !std::isfinite(d) || !(std::fabs(d)>=1.0f) || std::fabs(d)>kMostShift){*why="d out of range (1..100000 m)";return false;}
            r.d=d;
        } else if(is("n") || is("wait")) {
            char* end=nullptr;
            const long v=std::strtol(buf,&end,10);
            if(end==buf || *end){*why="not a whole number";return false;}
            if(is("n")) {
                if(v<1 || v>kMostShifts){*why="n out of range (1..200)";return false;}
                r.n=static_cast<int>(v+(v&1));
            } else {
                if(v<1 || v>120){*why="wait out of range (1..120 s)";return false;}
                r.waitMs=static_cast<int>(v)*1000;
            }
        } else {*why="an unknown key (mode, d, n, wait)";return false;}
    }
    if(!sawMode || !r.modeCount){*why="no mode";return false;}
    out=r;
    return true;
}

// Shift k (0-based) of a mode: +d on even k, -d on odd, so an even count ends where it began. Along x and z alike: a
// shift the player makes on a voyage is horizontal, and both axes' bounds are exercised.
inline float Sign(int k) noexcept { return (k&1) ? -1.0f : 1.0f; }
inline void Offset(float d,int k,float* out) noexcept {
    const float s=Sign(k)*d;
    out[0]=s;out[1]=0.0f;out[2]=s;out[3]=0.0f;
}

// The samples after a shift, by the game time since it (ms): post0 in the shift's own tick, post1 the next tick, post60
// one second on, post600 at the end of the wait (the next shift's pre follows at once).
enum class Tag : std::uint8_t { kPre, kPost0, kPost1, kPost60, kPost600, kCount };
inline const char* TagName(Tag t) noexcept {
    switch(t) {
    case Tag::kPre: return "pre";
    case Tag::kPost0: return "post0";
    case Tag::kPost1: return "post1";
    case Tag::kPost60: return "post60";
    case Tag::kPost600: return "post600";
    default: return "?";
    }
}
// The next sample due after `taken` (the last one taken since the shift), `ticks` ticks and `ms` game ms after it; kCount
// when none is due yet.
inline Tag DueAfter(Tag taken,unsigned ticks,unsigned ms,unsigned waitMs) noexcept {
    switch(taken) {
    case Tag::kPost0: return ticks>=1 ? Tag::kPost1 : Tag::kCount;
    case Tag::kPost1: return ms>=1000u ? Tag::kPost60 : Tag::kCount;
    case Tag::kPost60: return ms>=waitMs ? Tag::kPost600 : Tag::kCount;
    default: return Tag::kCount;
    }
}

// The pass thresholds (docs/re/streamworld-re.md §9.1; the analyzer has the same numbers).
constexpr float kMostHeightChange=0.05f;   // the tank's height over the ground against its first pre (m)
constexpr float kMostReturnMiss=0.01f;     // pingpong: the tank's position after an even count against the first pre (m)
constexpr float kMostRestSpeed=0.05f;      // |vy| at post600 (m/s)
constexpr double kMostP99Us=4000.0;        // a shift's cost, both worlds and the game side
// body +0x58 bit 0x10 is NOT "out of bounds" (the first probe run, 2026-12-14: set on 400-630 bodies before any shift).
// 0xE53330 sets it (0xE53ABD) when it rewrites a body's expanded AABB and the new one overlaps the world's bounds, and
// 0xDB1066 just before the broadphase call (+0x4E0 slot 7): the AABB changed, the broadphase is to take it. Logged as a
// count only (`w0f10`), never judged.
constexpr std::uint16_t kAabbRewritten=0x10;

// The body's expanded AABB, as 0xE53330 reads and writes it (0xE53A54..0xE53AD7): six floats from +0x60, the max
// x, y, z at +0x60 / +0x64 / +0x68, the min z at +0x6C, the min x, y at +0x70 / +0x74 (+0x78 is the shape pointer).
inline void AabbOf(const float* raw,float* lo,float* hi) noexcept {
    hi[0]=raw[0];hi[1]=raw[1];hi[2]=raw[2];
    lo[0]=raw[4];lo[1]=raw[5];lo[2]=raw[3];
}
// A body without a shape has the empty AABB (min > max: FLT_MAX..-FLT_MAX): it is nowhere, not out of the world.
inline bool Empty(const float* lo,const float* hi) noexcept { return lo[0]>hi[0] || lo[1]>hi[1] || lo[2]>hi[2]; }
// In the world: the AABB overlaps the bounds (+0x4F0 / +0x500) on every axis, the test 0xE53A97..0xE53ABB makes before it marks
// the body for the broadphase (one that fails it is not marked: its broadphase entry is left as it was).
inline bool Inside(const float* lo,const float* hi,const float* boundLo,const float* boundHi) noexcept {
    for(int i=0;i<3;++i)
        if(!(lo[i]<=boundHi[i]) || !(boundLo[i]<=hi[i]))return false;
    return true;
}

// 0x231ED7 initializes both coordinates. 0x235E64 refreshes the
// previous endpoint only after a collision step. It can differ from
// the integrator position for several steps. Translate each as a point,
// never the velocity, acceleration, W components or per-type data.
constexpr bool SweepMode(std::uint32_t mode) noexcept {return mode<=2u;}
struct RoundMove {
    double currentError=0.,historyError=0.,spanError=0.;
    bool history=false;
};
inline RoundMove MoveRound(float* current,float* previous,std::uint32_t mode,const float* by) noexcept {
    RoundMove result;
    result.history=previous && previous!=current && SweepMode(mode);
    for(int i=0;i<3;++i) {
        const double before=current[i];
        current[i]+=by[i];
        result.currentError=std::fmax(result.currentError,std::abs(before+by[i]-current[i]));
        if(!result.history)continue;
        const double from=previous[i];
        previous[i]+=by[i];
        result.historyError=std::fmax(result.historyError,std::abs(from+by[i]-previous[i]));
        const double shift=(double(current[i])-previous[i])-(before-from);
        result.spanError=std::fmax(result.spanError,std::abs(shift));
    }
    return result;
}
// A list node is not an identity. Move a repeated core address once
// even when distinct nodes in the same registration list refer to it.
template<typename Cores>
inline void UniqueCores(Cores& cores) {
    std::sort(cores.begin(),cores.end(),std::less<typename Cores::value_type>{});
    cores.erase(std::unique(cores.begin(),cores.end()),cores.end());
}

// Diagnostic-only attribution for the streamed battle. Native property
// slot 29 uses only the low 24 bits of id. Require the same generation
// and owning world on the wrapper before relating it to a root.
enum class MotionLink : unsigned { Listed, Unlisted, NoOwner, NoWrapper, Stale, Unknown, Count };
inline MotionLink BodyLink(const void* world,std::uint32_t id,const void* wrapperWorld,std::uint32_t wrapperId,
                           std::uint32_t currentId,const void* object,bool listed) noexcept {
    if(!world || !wrapperWorld || (id&0xFFFFFFu)==0xFFFFFFu ||
       world!=wrapperWorld || id!=wrapperId || id!=currentId)return MotionLink::Stale;
    if(!object)return MotionLink::NoOwner;
    return listed ? MotionLink::Listed : MotionLink::Unlisted;
}

struct Coverage {
    bool before=false,after=false;
    double room=0.,residual=0.,boxRoom=0.;
};
// Compare the complete translated centre with the translated expanded
// AABB. The physics step tests AABB overlap in float, but shiftWorld
// adds the position and its residual in double. The two are distinct.
inline bool MotionCoverage(const float* high,const float* residual,const float* raw,const float* by,
                           const float* lower,const float* upper,Coverage& result) noexcept {
    float lo[3],hi[3];
    AabbOf(raw,lo,hi);
    if(Empty(lo,hi))return false;
    Coverage next;
    next.before=Inside(lo,hi,lower,upper);
    for(int i=0;i<3;++i) {
        const double centre=double(high[i])+residual[i]+by[i];
        lo[i]+=by[i];hi[i]+=by[i];
        if(!std::isfinite(centre) || !std::isfinite(lo[i]) || !std::isfinite(hi[i]) ||
           !std::isfinite(lower[i]) || !std::isfinite(upper[i]) || !(lower[i]<upper[i]))return false;
        if(i==1)continue;
        const double r=std::fmin(centre-lower[i],upper[i]-centre);
        const double box=std::fmin(double(lo[i])-lower[i],double(upper[i])-hi[i]);
        if(i==0 || next.room>r)next.room=r;
        if(i==0 || next.boxRoom>box)next.boxRoom=box;
        next.residual=std::fmax(next.residual,std::fabs(double(residual[i])));
    }
    next.after=Inside(lo,hi,lower,upper);
    result=next;
    return true;
}

// The bodies whose shape is a box in world coordinates (docs/re/streamworld-re.md §3.1): an xgs InstanceGroup's (a vehicle's, a
// soldier's, an enemy's: the broadphase box of its parts that are not in the world) stays at the origin, and the game writes
// the parts' world box into the shape every update (0x109B80 -> 0xDA08E0). shiftWorld adds the offset to the body, the next
// update to the box as well: twice, and once more each shift. So such a body goes back to where it was, its box moved instead.
// False: the box was never written (the made one's, all 0) and is nowhere.
inline bool ShiftWorldBox(const float* box,const float* off,float* out) noexcept {
    bool written=false;
    for(int i=0;i<8;++i)written=written || (i%4!=3 && box[i]!=0.0f);
    for(int i=0;i<8;++i)out[i]=written && i%4!=3 ? box[i]+off[i%4] : box[i];
    return written;
}

inline bool HeightOk(float pre,float now) noexcept {
    return std::isfinite(pre) && std::isfinite(now) && std::fabs(now-pre)<=kMostHeightChange;
}
}  // namespace swshift
