// NANWATCH's pure rules (src/nan_watch.cpp; tests/nan_watch_test.cpp): which sample of an object's place or speed is the
// first one that is not a finite number, and which tracking slot an object has. No game access.
//  - A Channel is one thing watched on one object (its place at +0x90, its body's speed, its body's place). Observe feeds it
//    a sample (or "none this time": an unreadable body is not a NaN) and says true exactly once per channel: the first
//    sample with a NaN or an infinity in it. Whether it was ever finite before (hadPrev) and the last finite sample
//    (last) are kept for the report. A channel that comes back to finite and goes bad again is not reported again.
//  - A Table gives each object (its address, its control block) a Track: found while the object is seen every pass, reset
//    when the address now holds another object (another control block, or not seen for kStalePasses passes), full: null.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace crew::nanwatch {
inline bool Finite3(const float* v) noexcept { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

struct Channel {
    bool hadPrev=false;       // a finite sample seen (last holds it)
    bool reported=false;
    std::uint32_t firstStep=0;   // the scene step the bad sample came at
    float last[3]{};
};

// `now` null: nothing read this time (no change). True: the first non-finite sample of this channel.
inline bool Observe(Channel& c,const float* now,std::uint32_t step) noexcept {
    if(!now)return false;
    if(Finite3(now)) {
        c.hadPrev=true;
        c.last[0]=now[0];c.last[1]=now[1];c.last[2]=now[2];
        return false;
    }
    if(c.reported)return false;
    c.reported=true;
    c.firstStep=step;
    return true;
}

struct Track {
    std::uintptr_t key=0;     // the object's address (0: free)
    std::uintptr_t ctrl=0;    // its control block: another one at the same address is another object
    std::uint64_t pass=0;     // the last pass that saw it
    std::uint32_t lastStep=0; // the scene step of that pass
    std::uint32_t prevStep=0; // the scene step of the pass before (0: first seen now)
    Channel pos,vel,body;
};

constexpr std::uint64_t kStalePasses=8;
constexpr unsigned kProbe=16;

// A table of N (a power of two) tracks.
template<unsigned N> struct Table {
    static_assert((N&(N-1))==0,"N is a power of two");
    Track slots[N];
    static unsigned Hash(std::uintptr_t key) noexcept {
        return static_cast<unsigned>(((static_cast<std::uint64_t>(key)>>4)*0x9E3779B97F4A7C15ull)>>40)&(N-1);
    }
    // The track of (key, ctrl) at pass `pass` (a pass number rises by one each time every object was walked), or null when
    // the probe run is full of live tracks.
    Track* Touch(std::uintptr_t key,std::uintptr_t ctrl,std::uint64_t pass,std::uint32_t step) noexcept {
        Track* reuse=nullptr;
        const unsigned h=Hash(key);
        for(unsigned i=0;i<kProbe;++i) {
            Track& t=slots[(h+i)&(N-1)];
            const bool stale=t.key==0 || pass-t.pass>kStalePasses;
            if(t.key==key && key!=0) {
                if(stale || t.ctrl!=ctrl){t=Track{};t.key=key;t.ctrl=ctrl;}
                t.pass=pass;t.prevStep=t.lastStep;t.lastStep=step;
                return &t;
            }
            if(stale && !reuse)reuse=&t;
        }
        if(!reuse)return nullptr;
        *reuse=Track{};
        reuse->key=key;reuse->ctrl=ctrl;reuse->pass=pass;reuse->lastStep=step;
        return reuse;
    }
};

// ---- NANWRITE (nan_watch.h InstallNanWriter) ----
// The body place write (xgs body wrapper, float4 place: converts to double, world vt+0x90) and every EDF.dll site that
// reaches it by a rel32 E8 call, or the one E9 tail jump (0x6CE833).
constexpr unsigned kSetBodyPlace=0x11B1A00;
constexpr unsigned kTailJumpSite=0x6CE833;
constexpr unsigned kBodyPlaceSites[]{0x2CA3E4,0x42EED1,0x5715B2,0x654339,0x6544CC,0x66710F,0x6CE833,
                                     0x6DABF4,0x6DB04B,0x6DB0F0,0x6DB51C,0x6E4ECA,0x6ED7A5,0x6EE1E9};
constexpr unsigned kBodyPlaceSiteCount=sizeof(kBodyPlaceSites)/sizeof(kBodyPlaceSites[0]);
// xgs::havok::CharacterControl_Cling's own writers: teleport 0x6DAB90, from a matrix 0x6DAFA0, from a place 0x6DB060 and
// the landed ground probe of Update 0x6DB200. Their argument is the controller's place cache (+0x20); the body at +0x10.
inline bool ClingSite(unsigned rva) noexcept { return rva>=0x6DA000 && rva<0x6DC000; }
constexpr unsigned kClingPlace=0x20,kClingBody=0x10;
// Reports a run logs at most (a NaN body is written again every step after the first).
constexpr unsigned kMostWriteReports=12;
inline bool TakeWriteReport(unsigned& used) noexcept {
    if(used>=kMostWriteReports)return false;
    ++used;
    return true;
}
}  // namespace crew::nanwatch
