// Automatic recovery when the local player or their ridden vehicle falls through the terrain into the void
// (src/crew.cpp UnderPlayer / UnderVehicle; ini UndergroundRecover=1). Pure state machine with no game or OS
// dependencies so tests/underground_recover_test.cpp exercises every edge case offline.
//
// False-positive invariant: legitimate caves, tunnels, basements, bridges, overpasses, and interiors ALWAYS have a
// fixed floor somewhere below the actor (even 30-80 m below a flying Wing Diver inside a cavern). Therefore recovery
// NEVER fires while `hasGroundBelow` is true; it requires BOTH no fixed ground below AND either:
//   (a) a fixed terrain surface overhead (`underTerrain`, sustained >= kUnderConfirmMs), or
//   (b) falling well below the map's measured lowest ground floor (`playFloorY - kBelowFloorMargin`, >= kVoidConfirmMs).
#pragma once
#include <cmath>
#include <cstdint>

namespace crew::underground {

constexpr float kUnderOverhead=2.5f;      // m: overhead terrain must be at least this far above actor
constexpr float kSafeClearanceMax=2.5f;   // m: max clearance above floor to record safePos
constexpr float kSafeClearanceMin=-0.5f;  // m: allow minor slope foot embed when recording safePos
constexpr float kBelowFloorMargin=40.0f;  // m: below measured PlayArea floor triggers void fallback
constexpr std::uint64_t kUnderConfirmMs=600;   // ms: sustained under-terrain void before recovering
constexpr std::uint64_t kVoidConfirmMs=250;    // ms: sustained deep-below-floor void before recovering
constexpr std::uint64_t kCooldownMs=2000;      // ms: minimum gap between consecutive recoveries

enum class Action : std::uint8_t {
    none,
    toSurface,   // recover directly up onto fixed terrain overhead at current (x, z)
    toSafePos,   // recover back to the last verified grounded position
};

struct Sample {
    const void* object=nullptr;
    float pos[3]{};
    bool valid=false;             // alive, locally controlled, finite position
    bool grounded=false;          // explicitly supported on floor (foot support==2 or vehicle resting near floor)
    bool hasGroundBelow=false;    // fixed map ray straight down hits any floor
    float groundClearance=0.0f;   // pos.y - belowHit.y (valid when hasGroundBelow)
    bool hasSurfaceAbove=false;   // fixed map ray down from overhead hits a surface above pos.y + kUnderOverhead
    float surfaceAboveY=0.0f;     // y of overhead fixed surface (valid when hasSurfaceAbove)
    bool hasPlayFloor=false;      // PlayArea has measured a ground floor
    float playFloorY=0.0f;        // lowest measured ground height on this map
    bool insidePlayArea=true;     // (x, z) lies inside PlayArea horizontal bounds
    std::uint64_t ms=0;           // monotonic GameMs()
};

struct State {
    const void* tracked=nullptr;
    float safePos[3]{};
    bool hasSafe=false;
    std::uint64_t underSince=0;
    std::uint64_t lastRecoverMs=0;
};

struct Decision {
    Action action=Action::none;
    float target[3]{};
};

inline void Reset(State& st) noexcept {
    st=State{};
}

inline void ShiftOrigin(State& st,const float* offset) noexcept {
    if(!st.hasSafe || !offset)return;
    st.safePos[0]+=offset[0];
    st.safePos[1]+=offset[1];
    st.safePos[2]+=offset[2];
}

inline bool Finite3(const float* p) noexcept {
    return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
}

inline bool Overhead(const Sample& in) noexcept {
    return in.hasSurfaceAbove && std::isfinite(in.surfaceAboveY) && in.surfaceAboveY>in.pos[1]+kUnderOverhead;
}

// Once below a fixed surface, falling beyond the upper probe's reach
// cannot prove a return. A lower floor can be arbitrarily far below a
// flying unit inside a cavern. Its mere presence rules out the void.
inline bool UnderTerrain(const Sample& in,bool wasUnder) noexcept {
    return in.valid && !in.hasGroundBelow && (wasUnder || Overhead(in));
}

inline Decision Step(State& st,const Sample& in,float liftMargin) noexcept {
    Decision out{};
    if(!in.valid || !in.object || !Finite3(in.pos)) {
        st.underSince=0;
        return out;
    }
    if(st.tracked!=in.object) {
        st=State{};
        st.tracked=in.object;
    }
    // Enforce cooldown immediately after a recovery so physics has time to settle on the new surface.
    if(st.lastRecoverMs!=0 && in.ms>=st.lastRecoverMs && in.ms-st.lastRecoverMs<kCooldownMs) {
        st.underSince=0;
        return out;
    }
    const bool underTerrain=Overhead(in);
    // Record safe standable ground whenever clearly supported and above/on fixed ground.
    if(in.grounded && !underTerrain && in.hasGroundBelow &&
       in.groundClearance>=kSafeClearanceMin && in.groundClearance<=kSafeClearanceMax) {
        st.safePos[0]=in.pos[0];
        st.safePos[1]=in.pos[1];
        st.safePos[2]=in.pos[2];
        st.hasSafe=true;
        st.underSince=0;
        return out;
    }
    // Never recover while any fixed ground exists below (protects caves, tunnels, bridges, indoors, and normal flight).
    if(in.grounded || in.hasGroundBelow) {
        st.underSince=0;
        return out;
    }
    const bool belowFloor=in.hasPlayFloor && std::isfinite(in.playFloorY) &&
                          (in.pos[1]<in.playFloorY-kBelowFloorMargin);
    if(!underTerrain && !belowFloor) {
        st.underSince=0;
        return out;
    }
    if(st.underSince==0 || in.ms<st.underSince) {
        st.underSince=in.ms ? in.ms : 1;
        return out;
    }
    const std::uint64_t elapsed=in.ms-st.underSince;
    const std::uint64_t need=(belowFloor && !underTerrain) ? kVoidConfirmMs
                            : belowFloor ? (kVoidConfirmMs<kUnderConfirmMs ? kVoidConfirmMs : kUnderConfirmMs)
                                         : kUnderConfirmMs;
    if(elapsed<need)return out;

    const float lift=liftMargin>0.0f ? liftMargin : 0.0f;
    // Prefer lifting straight back onto the fixed surface overhead when horizontally inside the PlayArea.
    if(in.hasSurfaceAbove && std::isfinite(in.surfaceAboveY) && in.insidePlayArea) {
        out.action=Action::toSurface;
        out.target[0]=in.pos[0];
        out.target[1]=in.surfaceAboveY+lift;
        out.target[2]=in.pos[2];
    } else if(st.hasSafe && Finite3(st.safePos)) {
        out.action=Action::toSafePos;
        out.target[0]=st.safePos[0];
        out.target[1]=st.safePos[1]+lift;
        out.target[2]=st.safePos[2];
    } else if(in.hasSurfaceAbove && std::isfinite(in.surfaceAboveY)) {
        // Fallback when no prior safe spot was recorded yet (e.g. spawned under terrain): surface overhead beats void.
        out.action=Action::toSurface;
        out.target[0]=in.pos[0];
        out.target[1]=in.surfaceAboveY+lift;
        out.target[2]=in.pos[2];
    } else {
        return out;
    }
    st.lastRecoverMs=in.ms ? in.ms : 1;
    st.underSince=0;
    return out;
}

}  // namespace crew::underground
