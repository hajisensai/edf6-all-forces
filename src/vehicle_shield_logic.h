// Vehicle shields (docs/plans/feature-vehicle-shield.md; the table pylib/vehicle_shields.py -> src/vehicle_shields.inc): the
// rules, pure. A hit spends the shield first and the hull only with what the shield could not take (Absorb, called from
// inside the stock damage sum: vehicle_shield.cpp); a repair passes through untouched. After `delayMs` without a hit the
// shield comes back, `regen` points a second, up to full (Regen). Online the vehicle's damage owner (the machine where the
// stock damage path settles its hits) counts it and sends the count (VSHD, object_net.h tag 15); the other copies show
// what they hear. Tests: tests/vehicle_shield_logic_test.cpp.
#pragma once
#include "object_net.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>

namespace crew::vshield {
struct Spec {
    const wchar_t* sgo;   // the body SGO's file name (upper case)
    float shield;         // full
    std::uint32_t delayMs;   // without a hit before it comes back
    float regen;          // points a second while it comes back
    float domeRadius=0.0f;   // m: the dome over the friends round it (aura.cpp, the Tortuga's), 0 none
    float domePool=0.0f;     // the dome's durability, shared by all inside
};
inline constexpr Spec kSpecs[]={
#include "vehicle_shields.inc"
};
inline constexpr int kSpecCount=static_cast<int>(sizeof(kSpecs)/sizeof(kSpecs[0]));

inline wchar_t Upper(wchar_t c) noexcept { return c>=L'a' && c<=L'z' ? static_cast<wchar_t>(c-L'a'+L'A') : c; }
// The row of a body SGO's file name (`n` characters, any case), -1 for a vehicle without a shield.
inline int SpecOf(const wchar_t* file,std::size_t n) noexcept {
    if(!file || !n)return -1;
    for(int i=0;i<kSpecCount;++i) {
        const wchar_t* s=kSpecs[i].sgo;
        std::size_t k=0;
        while(k<n && s[k] && Upper(file[k])==s[k])++k;
        if(k==n && !s[k])return i;
    }
    return -1;
}

// Negative lookups carry no state. Replacing one only makes the
// next frame read the resource key again. Positive rows and sequence
// gates are kept separately and are never evicted by this cache.
struct NoShieldBucket {
    struct Key { const void* object; const void* control; };
    Key recent{},previous{};
    bool Has(const void* object,const void* control) const noexcept {
        return object && control && ((recent.object==object && recent.control==control) ||
                                    (previous.object==object && previous.control==control));
    }
    void Remember(const void* object,const void* control) noexcept {
        previous=recent;
        recent={object,control};
    }
};

struct State {
    float shield=0.0f;              // now
    unsigned long long hitMs=0;     // the game ms of the last hit it took (shield or hull)
    bool hit=false;                 // a hit was ever taken (hitMs means something)
};
inline State Full(const Spec& s) noexcept { return State{s.shield,0,false}; }

// A change `change` (the stock sum's: negative a hit, positive a repair) at game ms `ms`: what the shield takes off a hit,
// the rest returned for the hull. A repair, a zero, or a non-finite change pass through untouched.
inline float Absorb(State& st,float change,unsigned long long ms) noexcept {
    if(!std::isfinite(change) || change>=0.0f)return change;
    st.hit=true;st.hitMs=ms;
    if(!(st.shield>0.0f))return change;
    const float take=-change<st.shield ? -change : st.shield;
    st.shield-=take;
    if(st.shield<0.0f)st.shield=0.0f;
    return change+take;
}
// The shield's comeback over `dtMs` ending at game ms `ms`: nothing until `delayMs` after the last hit, then `regen` a
// second (only the part of the step after the delay ran out), never past full.
inline void Regen(State& st,const Spec& s,unsigned long long ms,unsigned long long dtMs) noexcept {
    if(!(st.shield<s.shield) || !(s.regen>0.0f) || !dtMs)return;
    unsigned long long run=dtMs;
    if(st.hit) {
        const unsigned long long ready=st.hitMs+s.delayMs;
        if(ms<=ready)return;
        if(ms-ready<run)run=ms-ready;
    }
    st.shield+=s.regen*static_cast<float>(run)/1000.0f;
    if(st.shield>s.shield)st.shield=s.shield;
}
// Milliseconds since the last hit (a large number when there was none): the quiet a count carries over the wire.
inline std::uint32_t QuietMs(const State& st,unsigned long long ms) noexcept {
    if(!st.hit || ms<st.hitMs)return st.hit ? 0u : 0xFFFFFFFFu;
    const unsigned long long q=ms-st.hitMs;
    return q>=0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<std::uint32_t>(q);
}
// A received count's state at game ms `ms` (the receiver's clock): its quiet laid back from now.
inline State FromWire(float shield,std::uint32_t quietMs,unsigned long long ms) noexcept {
    State st{};
    st.shield=shield;
    if(quietMs!=0xFFFFFFFFu){st.hit=true;st.hitMs=ms>quietMs ? ms-quietMs : 0;}
    return st;
}

// --- The wire: the damage owner's count, to every copy (object_net.h tag 15). ---
constexpr std::uint32_t kMagic=0x44485356u;   // 'VSHD'
constexpr std::uint32_t kVersion=1;
constexpr unsigned long long kSendMinMs=100,kHeartbeatMs=500;
struct Wire {
    object_net::Head head{kMagic,kVersion,0,0,-1};
    std::int32_t spec=-1;         // the row (the same table on every machine: one room, one version)
    float shield=0.0f;
    std::uint32_t quietMs=0;      // since its last hit, 0xFFFFFFFF never hit
    std::uint32_t tail=0;         // written 0
};
static_assert(sizeof(Wire)==24+16,"the wire block");
inline bool Valid(const Wire& w) noexcept {
    if(!object_net::HeadValid(w.head,kMagic,kVersion) || w.tail || w.spec<0 || w.spec>=kSpecCount)return false;
    return std::isfinite(w.shield) && w.shield>=0.0f && w.shield<=kSpecs[w.spec].shield;
}
inline bool Decode(const void* bytes,std::size_t size,Wire& out) noexcept {
    if(!bytes || size!=sizeof(Wire))return false;
    Wire w;
    std::memcpy(&w,bytes,sizeof(Wire));
    if(!Valid(w))return false;
    out=w;
    return true;
}
// Whether the owner sends now: a changed count at most every kSendMinMs, else a heartbeat every kHeartbeatMs.
inline bool SendDue(float shield,float sent,bool everSent,unsigned long long ms,unsigned long long sentMs) noexcept {
    if(!everSent || ms<sentMs)return true;
    const unsigned long long since=ms-sentMs;
    return since>=kHeartbeatMs || (shield!=sent && since>=kSendMinMs);
}
// --- The Tortuga's dome (aura.cpp; docs/plans/feature-vehicle-shield.md "dome"): one pool of durability over the friends
// inside its radius. A hit on a friend inside is settled on the friend's damage owner, so every machine takes from the
// pool what its own hits take and tells the others its running total (DOME, object_net.h tag 15, to the Tortuga's
// copies); the pool left is the full pool less every machine's total. A machine's total only grows (a message is
// the total, so a lost or repeated one is harmless), and the pool never returns once it is gone, as the original's.
constexpr int kDomePeers=8;
struct Dome {
    float own=0.0f;                 // what this machine's hits took
    struct Peer { std::uint64_t sender=0; float taken=0.0f; } peers[kDomePeers]{};
    float sentTotal=0.0f;           // the total last sent
    unsigned long long sentAt=0;
    bool everSent=false,broken=false;   // broken: logged once (aura.cpp)
};
inline float DomeTaken(const Dome& d) noexcept {
    float t=d.own;
    for(const auto& p:d.peers)t+=p.taken;
    return t;
}
inline float DomeLeft(const Dome& d,float pool) noexcept {
    const float left=pool-DomeTaken(d);
    return left>0.0f ? left : 0.0f;
}
// A hit `change` (negative) on a friend inside: what the dome takes comes off the pool, the rest returned for the hull.
// A repair, a zero or a non-finite change pass through.
inline float DomeAbsorb(Dome& d,float pool,float change) noexcept {
    if(!std::isfinite(change) || change>=0.0f)return change;
    const float left=DomeLeft(d,pool);
    if(!(left>0.0f))return change;
    const float take=-change<left ? -change : left;
    d.own+=take;
    return change+take;
}
// A peer's total (a sender's count only grows: a late older message is ignored). False: not taken (no room for another
// sender, a total out of range).
inline bool DomeHear(Dome& d,std::uint64_t sender,float taken,float pool) noexcept {
    if(!sender || !std::isfinite(taken) || taken<0.0f || taken>pool*static_cast<float>(kDomePeers+1))return false;
    Dome::Peer* empty=nullptr;
    for(auto& p:d.peers) {
        if(p.sender==sender){if(taken>p.taken)p.taken=taken;return true;}
        if(!p.sender && !empty)empty=&p;
    }
    if(!empty)return false;
    empty->sender=sender;empty->taken=taken;
    return true;
}
// The Tortuga's own dome's friend test: `pos` of a friend within `radius` of the dome's centre `at`.
// What the HUD shows of the dome over the player (aura.cpp Publish): its pool left in whole percent, 0..100 (a sliver
// left shows 1, not 0: 0 is the dome gone).
inline int DomePercent(float left,float pool) noexcept {
    if(!(pool>0.0f) || !(left>0.0f))return 0;
    if(!(left<pool))return 100;
    const int p=static_cast<int>(left*100.0f/pool);
    return p<1 ? 1 : p>99 ? 99 : p;
}
inline bool DomeCovers(const float* at,float radius,const float* pos) noexcept {
    if(!at || !pos || !(radius>0.0f))return false;
    const float d[3]={at[0]-pos[0],at[1]-pos[1],at[2]-pos[2]};
    return d[0]*d[0]+d[1]*d[1]+d[2]*d[2]<=radius*radius;
}
constexpr std::uint32_t kDomeMagic=0x454D4F44u;   // 'DOME'
constexpr std::uint32_t kDomeVersion=1;
struct DomeWire {
    object_net::Head head{kDomeMagic,kDomeVersion,0,0,-1};
    float taken=0.0f;             // the sender's running total
    std::uint32_t tail=0;         // written 0
};
static_assert(sizeof(DomeWire)==24+8,"the dome wire block");
inline bool DomeValid(const DomeWire& w,float pool) noexcept {
    return object_net::HeadValid(w.head,kDomeMagic,kDomeVersion) && !w.tail && std::isfinite(w.taken) && w.taken>=0.0f &&
           w.taken<=pool*static_cast<float>(kDomePeers+1);
}
inline bool DomeDecode(const void* bytes,std::size_t size,float pool,DomeWire& out) noexcept {
    if(!bytes || size!=sizeof(DomeWire))return false;
    DomeWire w;
    std::memcpy(&w,bytes,sizeof(w));
    if(!DomeValid(w,pool))return false;
    out=w;
    return true;
}
// Whether this machine sends its total now: only once its hits took something, then a changed total at most every
// kSendMinMs, else a heartbeat (a member who joined, a lost message).
inline bool DomeSendDue(const Dome& d,unsigned long long ms) noexcept {
    return d.own>0.0f && SendDue(d.own,d.sentTotal,d.everSent,ms,d.sentAt);
}
}  // namespace crew::vshield
