// The container airdrop online (airdrop.cpp, docs/re/airdrop-vehicle-re.md section 2.4; the user's rule, 2026-10-20: 「所有功能都要
// 支持联机」): pure, no game, no transport (tests/airdrop_net_test.cpp runs it).
// How the stock game does it (docs/re/online-re.md section 2.3): every machine runs the same delivery chain on its own copy of
// the carrier (Transporter508), makes its own container under it, and binds the copies by an identity derived from the
// carrier's (0x776790 of the carrier's network entry and a counter, registered with 0x781950); the container, once let
// go, makes the vehicle on every machine and registers it by an identity derived from its own (0x5E92B8). The plugin's
// transport helicopter is registered on every machine by the support transaction (support_dispatch.cpp BoardAirborne),
// so each machine makes the container under its copy the same way (support_soldier.h DeriveChildNetId). Only the host
// flies the helicopter (heli.cpp HeliFerry) and decides where it lets go: it tells every guest here, and a guest lets its
// own container go at that place (its helicopter copy, moved by native replication, is where the host's is, but a frame
// apart, so its own decision would be another place).
// Wire (plugin_net.h channel AFAD, version 1): a reliable message from the host to every peer, kWire bytes: magic, version,
// the kind (release), the carrier's reference (net_object_ref.h: its NetId), the container's position and level heading
// where it is let go. A guest whose drop is not made yet (the message came before its transaction's Assign) keeps it
// kPendingMs for the drop that comes.
#pragma once
#include "airdrop_logic.h"
#include "plugin_net_logic.h"
#include "net_object_ref.h"
#include "wire.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::airdrop_net {
constexpr std::uint32_t kMagic=0x44414641u;   // "AFAD"
constexpr std::uint32_t kVersion=1;
constexpr std::size_t kWire=64;
constexpr std::uint8_t kRelease=1;
// A release heard before its drop is made here is kept this long (the host carries the container at most kCarryMs).
constexpr std::uint64_t kPendingMs=airdrop::kCarryMs;
// A guest lets go on its own only after the host's longest carry and a margin for the host's own clock to get there and its
// message to arrive (the guest's drop made at its Assign, not at the host's): the host's release is the one that counts.
constexpr std::uint64_t kGuestWaitMs=airdrop::kCarryMs+30000;
constexpr int kPending=8;   // airdrop.cpp kDrops: one a drop
// A guest's drop is made at its own Assign of the transaction that made the host's (the support session's prepare /
// commit), each machine's carry starting there (airdrop.cpp AirdropBegin `since`): this far apart at most, a guest late in
// its frame or its messages behind.
constexpr std::uint64_t kAssignSkewMs=30000;
// How long the host keeps a release for a peer whose session is new (ToldTtl), and a guest remembers a drop it let go
// (Settled): from the host's carry start, past the latest any guest of the same transaction can still be waiting for it
// (its own carry start, up to kAssignSkewMs after the host's, and kGuestWaitMs after that). Both count from the carry
// start as the guest's give-up does (GuestGivesUp), not from the release (#577 review, 2026-12-15: the host's TTL ran
// from its release, the guest's wait from its Assign).
constexpr std::uint64_t kToldMs=kGuestWaitMs+kAssignSkewMs;
inline std::uint64_t ToldTtl(std::uint64_t carriedSince,std::uint64_t now) noexcept {
    const std::uint64_t until=carriedSince+kToldMs;
    return now<until ? until-now : 0;
}

struct Msg {
    std::uint8_t kind=kRelease;
    unsigned char carrier[32]{};   // the helicopter's reference (net_object_ref.h): a NetId
    float pos[3]{};                // where the container is let go (its origin)
    float heading[2]{};            // its forward on the level (x, z), unit
};

namespace detail {
constexpr std::size_t kUsed=4+4+1+32+12+8;
static_assert(kUsed<=kWire,"the message fits");
inline bool Unit(const float* h) noexcept {
    const float len=h[0]*h[0]+h[1]*h[1];
    return std::isfinite(len) && std::fabs(len-1.0f)<1e-3f;
}
}  // namespace detail

inline bool Owned(const void* bytes,std::size_t size) noexcept { return wire::HeadWord(bytes,size,0)==kMagic; }

// The level heading of a container matrix (airdrop::CarryMatrix: row 2 its forward, level): false when it is not level.
inline bool HeadingOf(const float* m,float* out) noexcept {
    const float x=m[8],z=m[10];
    const float len=std::sqrt(x*x+z*z);
    if(!(len>1e-4f) || !std::isfinite(len))return false;
    out[0]=x/len;out[1]=z/len;
    return true;
}
// The container's matrix let go at `pos`, facing `heading` on the level: the rows CarryMatrix writes.
inline void ReleaseMatrix(const float* pos,const float* heading,float* out) noexcept {
    const float x=heading[0],z=heading[1];
    const float m[16]={z,0,-x,0, 0,1,0,0, x,0,z,0, pos[0],pos[1],pos[2],1};
    for(int i=0;i<16;++i)out[i]=m[i];
}

// False: not a release, no NetId named, a position or heading that is not finite / not unit.
inline bool Encode(const Msg& m,void* bytes,std::size_t size) noexcept {
    if(!bytes || size!=kWire || m.kind!=kRelease || !netref::IsNative(m.carrier) || !detail::Unit(m.heading))return false;
    wire::Writer w(bytes,size);
    w.U32(kMagic).U32(kVersion).U8(m.kind).Ref(m.carrier,false).V3(m.pos).F(m.heading[0]).F(m.heading[1]);
    return w.Ok() && w.Used()==detail::kUsed;
}
// False: not AFAD, the wrong size or version, not a release, no NetId, a position out of the world, a heading not unit.
inline bool Decode(const void* bytes,std::size_t size,Msg& out) noexcept {
    if(!Owned(bytes,size) || size!=kWire)return false;
    wire::Reader r(bytes,size);
    Msg m{};
    r.Skip(4);
    if(r.U32()!=kVersion)return false;
    m.kind=r.U8();
    r.Ref(m.carrier,false);r.V3(m.pos);m.heading[0]=r.F(2.0f);m.heading[1]=r.F(2.0f);
    if(!r.Ok() || m.kind!=kRelease || !netref::IsNative(m.carrier) || !detail::Unit(m.heading))return false;
    out=m;
    return true;
}

// The host's releases (TellRelease), by carrier (one row a release: a resend of the same one replaces it), kept ToldTtl:
// a peer whose session is new is sent them again (airdrop.cpp AirdropJoined, Retained::ResendTo). A guest whose release
// was lost lets its drop go at the host's place, not its own after kGuestWaitMs; one that let it go already drops the
// resend (Settled).
using Told=plugin_net::Retained<kPending,kWire>;

// The drops a guest let go (at its host's place or its own), by carrier, kToldMs: a release of one of them (the host's
// resend after a new session, or one that came after this machine gave up waiting) is dropped (Hear: settled), not kept
// as pending for a drop that never comes (#577 review, 2026-12-15: each such resend took a pending row).
class Settled {
public:
    void Mark(const unsigned char* carrier,std::uint64_t now) noexcept {
        if(!carrier)return;
        Row* pick=nullptr;
        for(auto& r:rows_)if(r.used && !std::memcmp(r.carrier,carrier,32)){pick=&r;break;}
        if(!pick)for(auto& r:rows_)if(!Live(r,now)){pick=&r;break;}
        if(!pick){pick=&rows_[0];for(auto& r:rows_)if(r.at<pick->at)pick=&r;}   // the oldest makes room
        pick->used=true;pick->at=now;std::memcpy(pick->carrier,carrier,32);
    }
    bool Has(const unsigned char* carrier,std::uint64_t now) const noexcept {
        for(const auto& r:rows_)if(Live(r,now) && carrier && !std::memcmp(r.carrier,carrier,32))return true;
        return false;
    }
    void Reset() noexcept { for(auto& r:rows_)r=Row{}; }
private:
    struct Row { bool used=false;std::uint64_t at=0;unsigned char carrier[32]{}; };
    static bool Live(const Row& r,std::uint64_t now) noexcept { return r.used && now>=r.at && now-r.at<kToldMs; }
    Row rows_[kPending*2]{};
};

// Releases heard before their drop is made here (a guest's), by carrier.
struct Pending {
    bool used=false;
    std::uint64_t at=0;
    Msg msg{};
};
inline bool Fresh(const Pending& p,std::uint64_t now) noexcept { return p.used && now>=p.at && now-p.at<kPendingMs; }
// Keeps `m` heard at `now`: in place of one of the same carrier, else a free or stale row, else the oldest.
inline void Keep(Pending (&rows)[kPending],const Msg& m,std::uint64_t now) noexcept {
    Pending* pick=nullptr;
    for(auto& p:rows)if(p.used && std::memcmp(p.msg.carrier,m.carrier,32)==0){pick=&p;break;}
    if(!pick)for(auto& p:rows)if(!Fresh(p,now)){pick=&p;break;}
    if(!pick){pick=&rows[0];for(auto& p:rows)if(p.at<pick->at)pick=&p;}
    pick->used=true;pick->at=now;pick->msg=m;
}
// The release kept for `carrier`, taken out (true), or none still fresh (false; a stale one is let go).
inline bool Take(Pending (&rows)[kPending],const unsigned char* carrier,std::uint64_t now,Msg* out) noexcept {
    for(auto& p:rows) {
        if(!p.used || std::memcmp(p.msg.carrier,carrier,32)!=0)continue;
        const bool fresh=Fresh(p,now);
        if(fresh && out)*out=p.msg;
        p=Pending{};
        return fresh;
    }
    return false;
}

// The host's release of the container let go under `carrier` (its matrix `box`, airdrop.cpp TellRelease). False: no
// NetId named, or the container not level.
inline bool EncodeRelease(const unsigned char* carrier,const float* box,void* bytes,std::size_t size) noexcept {
    if(!carrier || !box)return false;
    Msg m{};
    std::memcpy(m.carrier,carrier,32);
    std::memcpy(m.pos,box+12,12);
    return HeadingOf(box,m.heading) && Encode(m,bytes,size);
}
// What a guest does with a message of this channel (airdrop.cpp ReceiveRelease; tests/netbus_test.cpp runs it on a room).
enum class Heard : std::uint8_t { unreadable,notHost,letGo,kept,settled };
// letGo(msg): this machine's carried drop of msg.carrier that waits for its host let go there (true), or none such made
// here yet (false: the release kept kPendingMs for the drop that comes, Take). A drop this machine let go already
// (`settled`): dropped.
template<class LetGo>
inline Heard Hear(std::uint32_t peer,bool hosting,std::uint32_t hostPeer,const void* bytes,std::size_t size,
                  Pending (&pending)[kPending],const Settled& settled,std::uint64_t now,LetGo&& letGo) noexcept {
    Msg m{};
    if(!Decode(bytes,size,m))return Heard::unreadable;
    if(hosting || peer==0 || peer!=hostPeer)return Heard::notHost;
    if(settled.Has(m.carrier,now))return Heard::settled;
    if(letGo(m))return Heard::letGo;
    Keep(pending,m,now);
    return Heard::kept;
}
// A guest's drop not told its host's release lets go on its own once the host's longest carry and a margin are past
// (airdrop.cpp Frame): its own place, which is not the host's. A clock behind `since` lets go at once, as the unsigned
// `now-since>kGuestWaitMs` it replaces did (its difference wraps past the wait).
inline bool GuestGivesUp(std::uint64_t since,std::uint64_t now) noexcept { return now<since || now-since>kGuestWaitMs; }
}  // namespace crew::airdrop_net
