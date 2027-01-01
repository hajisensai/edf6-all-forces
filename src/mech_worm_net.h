#pragma once
#include "combined_arms_logic.h"
#include "mech_worm_logic.h"
#include <array>
#include <limits>

namespace crew::worm::net {
constexpr unsigned kKind=static_cast<unsigned>(combined_arms::MsgKind::worm),kMiniCount=4;
constexpr unsigned kBodySteps=static_cast<unsigned>(tailJoint/3.f)+2;
constexpr unsigned kPayload=1004; // allow the origin envelope on a 1024-byte lane
constexpr unsigned kParts=(1u<<segments)-1u;
constexpr unsigned kNoPlayer=0xffff;
enum class Ride : unsigned char { idle, held, released, cancelled };
struct Passenger {
    std::uint32_t serial=0;
    unsigned slot=kNoPlayer,pulse=0;
    unsigned char vehicle[32]{};
    V position{};
    Ride phase=Ride::idle;
};
struct Mini {
    Spine spine{};
    float phase=0,bite=0;
    bool live=false,flash=false;
    std::uint32_t shot=0;
    unsigned victim=kNoPlayer;
    V direction{1,0,0};
};
struct Pose {
    std::uint32_t origin=0,seq=0,broken=0,cores=0,flash=0;
    bool live=false,gate=false,stagger=false;
    float spin=0,jaw=0;
    Spine spine{};
    Mini mini[kMiniCount]{};
    Passenger ride{};
    void Shift(V delta) noexcept {
        spine.shift(delta);
        for(auto& m:mini)if(m.live)m.spine.shift(delta);
        if(ride.phase!=Ride::idle)ride.position=ride.position+delta;
    }
};
inline bool Packet(const void* data,std::size_t size) noexcept {
    return size>=9 && size<=kPayload && combined_arms::OwnedPacket(data,size) &&
           static_cast<const unsigned char*>(data)[8]==kKind;
}
inline bool Newer(std::uint32_t n,std::uint32_t old) noexcept {
    return n && (!old || (n!=old && n-old<0x80000000u));
}
// Cumulative intervals: a lost state may cover several crush points;
// replays and late arrivals must never charge the same point twice.
inline float ConsumePulse(Transit& t,unsigned observed,float& hp,bool& lethal) noexcept {
    if(!t.held || observed>crushCount || t.pulse<0 || static_cast<unsigned>(t.pulse)>=observed)return 0;
    float amount=t.startingMax*float(crushPercent[t.pulse++])/100.f;
    if(!std::isfinite(hp) || hp<=amount) {
        lethal=true;
        amount=std::isfinite(hp) ? (std::max)(0.f,hp-1.f) : 0.f;
    }
    hp-=amount;
    return amount;
}
inline bool AcceptPose(std::uint32_t currentRun,std::uint32_t sequence,const Pose& p) noexcept {
    return p.origin && (!currentRun || currentRun==p.origin) && Newer(p.seq,sequence);
}
inline bool Valid(const Passenger& p) noexcept {
    if(p.phase==Ride::idle)return !p.serial && p.slot==kNoPlayer && !p.pulse && netref::IsNone(p.vehicle);
    return p.phase<=Ride::cancelled && p.serial && p.slot<netref::kPlayerSlots &&
           p.pulse<=crushCount && (p.phase!=Ride::released || p.pulse==crushCount) &&
           (netref::IsNone(p.vehicle) || netref::IsNative(p.vehicle));
}
inline void Put(wire::Writer& w,V v) noexcept {w.F(v.x).F(v.y).F(v.z);}
inline V Get(wire::Reader& r) noexcept {return {r.F(),r.F(),r.F()};}
// Independent samples relative to the head. Never integrate received
// directions: dropped snapshots must not accumulate position error.
inline bool PutSpine(wire::Writer& w,const Spine& s,unsigned count,unsigned step) noexcept {
    Put(w,s.head);
    for(unsigned i=1;i<=count;++i) {
        const auto d=s.at(float(i*step))-s.head;
        if(!std::isfinite(d.x+d.y+d.z) || d.len()>float(i*step)+1.f)return false;
        for(float a:{d.x,d.y,d.z})w.U16(static_cast<std::uint16_t>(32768+std::lround(a*64.f)));
    }
    return w.Ok();
}
inline bool GetSpine(wire::Reader& r,Spine& s,unsigned count,unsigned step) noexcept {
    s.head=Get(r);s.index=0;s.trail[0]=s.head;
    V prev{};
    for(unsigned i=1;i<=count;++i) {
        const auto axis=[&](){return (int(r.U16())-32768)/64.f;};
        const V d{axis(),axis(),axis()};
        if(!r.Ok() || (d-prev).len()>float(step)+.25f)return false;
        for(unsigned j=1;j<=step;++j)
            s.trail[(i-1)*step+j]=s.head+(prev+(d-prev)*(float(j)/float(step)));
        prev=d;
    }
    return true;
}
static_assert(kBodySteps*3<512 && kBodySteps*3>tailJoint+4);
inline std::size_t Encode(const Pose& p,void* data,std::size_t cap) noexcept {
    if(!p.origin || !p.seq || !Valid(p.ride) || (!p.live && p.ride.phase==Ride::held) || p.jaw<0 || p.jaw>1 ||
       ((p.broken|p.cores|p.flash)&~kParts) || (p.cores&~p.broken))return 0;
    wire::Writer w(data,cap);
    w.U32(combined_arms::kNetMagic).U32(combined_arms::kNetVersion).U8(kKind)
     .U32(p.origin).U32(p.seq).U8((p.live?1:0)|(p.gate?2:0)|(p.stagger?4:0));
    const auto& a=p.ride;
    w.U32(a.serial).U16(static_cast<std::uint16_t>(a.slot)).U8(static_cast<unsigned char>(a.phase))
     .U8(static_cast<unsigned char>(a.pulse)).Ref(a.vehicle);
    Put(w,a.position);
    w.U32(p.broken).U32(p.cores).U32(p.flash).F(p.spin).F(p.jaw);
    if(!PutSpine(w,p.spine,kBodySteps,3))return 0;
    for(const auto& m:p.mini) {
        w.U8(m.live ? (m.flash ? 3 : 1) : 0);
        if(!m.live)continue;
        if((m.victim!=kNoPlayer && (m.victim>=netref::kPlayerSlots || !m.shot)) || m.phase<0 || m.bite<0 || m.bite>3 ||
           !std::isfinite(m.direction.len()) || std::abs(m.direction.len()-1.f)>.002f)return 0;
        w.U32(m.shot).U16(static_cast<std::uint16_t>(m.victim));
        for(float axis:{m.direction.x,m.direction.y,m.direction.z})
            w.U16(static_cast<std::uint16_t>(32768+std::lround(axis*32000.f)));
        w.F(m.phase).F(m.bite);
        if(!PutSpine(w,m.spine,7,2))return 0;
    }
    return w.Ok() && w.Used()<=kPayload ? w.Used() : 0;
}
inline bool Decode(const void* data,std::size_t size,Pose& p) noexcept {
    if(!Packet(data,size))return false;
    wire::Reader r(data,size);
    r.U32();r.U32();r.U8();
    p.origin=r.U32();p.seq=r.U32();
    const unsigned flags=r.U8();
    if(flags>7 || !p.origin || !p.seq)return false;
    p.live=(flags&1)!=0;p.gate=(flags&2)!=0;p.stagger=(flags&4)!=0;
    auto& a=p.ride;
    a.serial=r.U32();a.slot=r.U16();a.phase=static_cast<Ride>(r.U8());a.pulse=r.U8();
    r.Ref(a.vehicle);a.position=Get(r);
    p.broken=r.U32();p.cores=r.U32();p.flash=r.U32();p.spin=r.F();p.jaw=r.F(1.f);
    if(!Valid(a) || (!p.live && a.phase==Ride::held) || p.jaw<0 ||
       ((p.broken|p.cores|p.flash)&~kParts) || (p.cores&~p.broken) ||
       !GetSpine(r,p.spine,kBodySteps,3))return false;
    for(auto& m:p.mini) {
        const unsigned b=r.U8();
        if(b==2 || b>3)return false;
        m.live=b!=0;m.flash=b==3;
        if(!m.live)continue;
        m.shot=r.U32();m.victim=r.U16();
        const auto axis=[&](){return (int(r.U16())-32768)/32000.f;};
        m.direction={axis(),axis(),axis()};
        if((m.victim!=kNoPlayer && (m.victim>=netref::kPlayerSlots || !m.shot)) ||
           std::abs(m.direction.len()-1.f)>.003f)return false;
        m.phase=r.F();m.bite=r.F(3.f);
        if(m.phase<0 || m.bite<0 || !GetSpine(r,m.spine,7,2))return false;
    }
    return r.Ok() && r.Used()==size;
}
} // namespace crew::worm::net
