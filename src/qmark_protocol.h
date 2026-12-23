// The Q mark's online sharing (qmark.cpp; the user, 2026-10-10: "这个q会在队友那边显示"): pure, no game, no transport.
// Every machine sends each peer its own player's marks as one state (an enemy and a point on the ground), whenever it
// changes and again every kKeepMs (kEnemyKeepMs while an enemy is marked: the enemy moves); the receiver keeps each
// peer's last state and drops it kSilentMs after the peer goes quiet (it left, its plugin stopped). A state, not events:
// a lost or late message is mended by the next one, a peer that joins late gets the marks with the next keepalive.
// Wire: kWireSize bytes, little-endian, over the EDF6Coop extension transport the support and command messages use
// (support_net.cpp routes it by its magic before theirs). Version 1. Capability bits in `caps`: kCapEnemy (it sends and
// shows enemy marks), kCapPoint (point marks); a receiver masks off bits it does not know, a newer version is owned and
// ignored. A peer without this plugin version (no QMRK) drops the bytes: its support parser rejects the magic.
// The enemy goes by its native network ID (support_soldier.h ReadNativeObjectId, the one the map commands' focus uses:
// the same object on every machine); an all-zero ID: one without it, shown at the position sent. The marker is the
// sending player's own requester ID (net_object_ref.h: its mission slot, the same on every machine; a stock mission numbers the players' NetIds per machine),
// resolved and checked against the authenticated sender on the receiving machine. Version 2 (2026-10-31): that ID.
// Version 3 (2026-10-31): the marker and the target are object references (net_object_ref.h: a player by its slot with
// its tag at bytes 20..23, anything else by its NetId), so a marked player (an enemy player in PvP) is found on every
// machine; a machine whose player fell sends its marks cleared (the marker by its slot still) instead of going quiet.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace crew::qmark_net {
constexpr std::uint32_t kMagic=0x4B524D51u;   // "QMRK"
constexpr std::uint32_t kVersion=3;
// kCapLetGo: `letGo` counts the marks its player let go (the key again on the same enemy), so the receiver tells a let-go
// (its cue) from a mark gone with its enemy (silent).
constexpr std::uint32_t kCapEnemy=1u,kCapPoint=2u,kCapLetGo=4u,kCapabilities=kCapEnemy|kCapPoint|kCapLetGo;
constexpr std::size_t kWireSize=128;
constexpr std::uint32_t kMaxPeers=1024;
constexpr std::uint64_t kKeepMs=1000,kEnemyKeepMs=250,kMinGapMs=50,kSilentMs=3500;
constexpr std::uint32_t kMaxPointMs=600000;   // QMarkPointSec's top

struct State {
    std::uint32_t origin=0;          // the sender's run (a new one: its sequence starts over)
    std::uint32_t sequence=0;
    std::uint32_t caps=kCapabilities;
    unsigned char marker[32]{};      // the marking player's reference (net_object_ref.h; zero: not known)
    bool enemy=false;
    unsigned char target[32]{};      // the marked object's reference (zero: none, shown at enemyAt)
    float enemyAt[3]{};
    bool point=false;
    float pointAt[3]{};
    std::uint32_t pointLeftMs=0;     // how long the point mark stays from now
    std::uint32_t letGo=0;           // how many marks its player has let go this run (kCapLetGo)
};
bool Owned(const void* bytes,std::size_t size) noexcept;           // the QMRK magic (any version)
bool Encode(const State&,void* bytes,std::size_t size) noexcept;
// False: not QMRK, the wrong size, another version, a marker that is no player's reference, a target not a reference, a coordinate not finite, a point past kMaxPointMs.
bool Decode(const void* bytes,std::size_t size,State& out) noexcept;
bool SameMarks(const State& a,const State& b) noexcept;            // the same enemy and the same point (not positions)

// What came of a state for its sender's marks, for the HUD's and the sound's sake: a new mark; one let go by its
// player; one gone otherwise (its enemy dead or removed, its point's time up).
enum class Change { none, marked, letGo, cleared };

// The sender: when this machine's state goes out.
class Outbox {
public:
    explicit Outbox(std::uint32_t origin=1) noexcept : origin_(origin) {}
    // Due: the marks (or the let-go count) changed since the last sent, or the keepalive is due; never twice within kMinGapMs.
    bool Due(const State& now,std::uint64_t at) const noexcept;
    // The state as sent (origin, sequence filled in), remembered.
    State Stamp(const State& now,std::uint64_t at) noexcept;
    void Reset(std::uint32_t origin) noexcept { *this=Outbox(origin); }
private:
    std::uint32_t origin_=1,sequence_=0;
    bool sent_=false;
    std::uint64_t sentAt_=0;
    State last_{};
};

// The receiver: each peer's last state.
struct Remote {
    bool heard=false;
    std::uint64_t heardAt=0,pointUntil=0;
    State state{};
};
class Inbox {
public:
    // A peer's state: taken unless it is older than the last one of the same run (a late message). `change`: marked when a
    // new enemy or a new point came, letGo when its player let one go, cleared when one went otherwise. False: not taken.
    bool Receive(std::uint32_t peer,const State& s,std::uint64_t now,Change* change=nullptr) noexcept;
    // The peer's marks as of `now`: nothing once it is silent kSilentMs; its point only until its time.
    bool Enemy(std::uint32_t peer,std::uint64_t now) const noexcept;
    bool Point(std::uint32_t peer,std::uint64_t now) const noexcept;
    bool Capable(std::uint32_t peer,std::uint64_t now,std::uint32_t caps) const noexcept;
    const Remote& Peer(std::uint32_t peer) const noexcept { return peer_[peer<=kMaxPeers ? peer : 0]; }
    void Forget(std::uint32_t peer) noexcept { if(peer<=kMaxPeers)peer_[peer]=Remote{}; }
    void Reset() noexcept { peer_.fill(Remote{}); }
    // The room's origin moved by `off` (origin_shift.h): the marks kept with it.
    void MoveOrigin(const float* off) noexcept {
        for(auto& r:peer_) {
            if(!r.heard)continue;
            for(int i=0;i<3;++i) {
                if(r.state.enemy)r.state.enemyAt[i]+=off[i];
                if(r.state.point)r.state.pointAt[i]+=off[i];
            }
        }
    }
private:
    std::array<Remote,kMaxPeers+1> peer_{};
};

// A machine's link to its room (qmark.cpp UpdateQMarkNetwork / ReceiveQMarkNetwork / ResetQMarkNetwork; the offline
// room tests/netbus_test.cpp runs this same class): its sender, its receiver and the room they hold for.
class Link {
public:
    // The room this frame: false (and every peer forgotten) while it is not one to send to. A new room or roster resets
    // both sides first (the peer indexes mean other machines now); `origin` is the new run's (Outbox::Reset).
    bool Room(bool ready,std::uint32_t peers,std::uint32_t origin) noexcept {
        if(!ready || !peers || peers>kMaxPeers) {
            if(ready_)Reset(origin);
            return false;
        }
        if(!ready_ || peers!=peers_){Reset(origin);ready_=true;peers_=peers;}
        return true;
    }
    // This machine's state at `now`, encoded into `bytes` when it is due (to go to every peer 1..Peers()).
    bool Out(const State& own,std::uint64_t now,unsigned char (&bytes)[kWireSize]) noexcept {
        if(!ready_ || !outbox_.Due(own,now))return false;
        return Encode(outbox_.Stamp(own,now),bytes,sizeof(bytes));
    }
    // A message owned by this channel: its state taken into the inbox (`out`, `change` as Inbox::Receive), false when it
    // is not one to take now (malformed, newer, the room not up, not one of the room's peers).
    bool In(std::uint32_t peer,const char* puid,const void* bytes,std::size_t size,std::uint64_t now,State* out,
            Change* change) noexcept {
        State s;
        if(!ready_ || !peer || peer>peers_ || !puid || !Terminated(puid) || !Decode(bytes,size,s))return false;
        if(!inbox_.Receive(peer,s,now,change))return false;
        if(out)*out=s;
        return true;
    }
    void Reset(std::uint32_t origin) noexcept { inbox_.Reset();outbox_.Reset(origin);ready_=false;peers_=0; }
    bool Ready() const noexcept { return ready_; }
    std::uint32_t Peers() const noexcept { return peers_; }
    const Inbox& Received() const noexcept { return inbox_; }
    void MoveOrigin(const float* off) noexcept { inbox_.MoveOrigin(off); }   // the outbox compares no position (SameMarks)
private:
    static bool Terminated(const char* puid) noexcept {
        for(int i=0;i<65;++i)if(!puid[i])return true;
        return false;
    }
    Inbox inbox_;
    Outbox outbox_;
    std::uint32_t peers_=0;
    bool ready_=false;
};

}  // namespace crew::qmark_net
