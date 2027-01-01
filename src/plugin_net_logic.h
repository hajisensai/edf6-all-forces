// The plugin's online message channels, the pure part (plugin_net.h the game's; tests/plugin_net_test.cpp runs this).
// Every plugin-to-plugin message rides the one EDF6Coop extension poll support_net.cpp owns. Before 2026-10-20 each
// feature kept its own magic check, codec helpers, broadcast loop, sender check and roster reset, and support_net.cpp
// called them in a chain; an unknown message ended in the support parser, which logged it malformed every time.
// Now a channel is a row of this registry:
//  - its magic (the message's first little-endian word; every channel has one, the PvP one too since 2026-11-27: before,
//    it was found by an `owns` test sniffing 'AFPV' after the magics);
//  - its version (the second word; 0: the channel checks its own). A message of another version is the channel's and
//    dropped here;
//  - its size bounds (outside: dropped);
//  - its receive, update (each frame, the transport's context), reset (the room changed: the peer indexes mean other
//    machines now), joined (a peer's session up, its handshake done: the channel sends that peer its whole state) and
//    left (that peer's session ended: what was in flight to and from it is gone, EDF6Coop ABI 3 per-peer generations);
//  - its lane (EDF6Coop ABI 3: reliable messages are ordered per sender and lane; a lost one holds back only its lane).
// Every machine of a room runs the same build's protocols (mod_room.h kAllForcesRoomProtocol: an older or newer build
// neither finds nor joins the room), so a channel sends to every peer and reads every peer's messages: no per-feature
// bits, no roster of who has what (net-6, 2026-11-24). `joined` waits for that peer's session (Room::peerSessions: its
// EDF6Coop generation READY and the support handshake with it done); a new session of the same peer is `left` then
// `joined` again, so a channel resends its whole state to a peer that lost messages (2026-12-15, ABI 3).
#pragma once
#include "command_net.h"
#include "wire.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

namespace crew::plugin_net {
constexpr std::uint32_t kMaxPeers=1024;
constexpr std::size_t kMaxChannels=32;
constexpr std::size_t kMaxPayload=1024;   // EDF6COOP_EXTENSION_MAX_PAYLOAD

struct Channel {
    const char* name="";
    std::uint32_t magic=0;                                    // first word, never 0
    std::uint32_t version=0;                                  // second word; 0: the channel checks its own
    std::size_t minSize=4,maxSize=kMaxPayload;
    bool (*receive)(std::uint32_t peer,const char* puid,const void* bytes,std::size_t size,std::uint64_t now) noexcept=nullptr;
    void (*update)(const CommandNetworkContext& context,std::uint64_t now) noexcept=nullptr;
    void (*reset)() noexcept=nullptr;
    void (*joined)(std::uint32_t peer) noexcept=nullptr;
    void (*left)(std::uint32_t peer) noexcept=nullptr;
    // Its reliable messages' EDF6Coop lane (Lane below): one channel's backlog never holds back another lane's.
    std::uint8_t lane=0;
    // A state message (EDF6Coop sendState; plugin_net.h SendState) of this channel's that it takes: true for the kinds it
    // sends as state. nullptr: the channel sends none, and every state message of its magic is dropped.
    bool (*takesState)(const void* bytes,std::size_t size) noexcept=nullptr;
    // Its messages carry positions of the game (local to the room's origin, OriginTag below): they are sent under the origin
    // they were read in, and one of another origin is never taken as it stands.
    bool local=false;
};

// The room's origin (streamworld_origin.h: a streamed map's, moved for the whole room at once) as a message carries it: a
// machine takes the host's shift when it hears it, so for one way across the net two machines read the same position
// differently. Once an origin was moved (epoch), every message of a `local` channel, and the support protocol's, goes with its
// sender's in front (kOriginHead bytes: magic, run, epoch, x and z in blocks). A receiver:
//  - of the same origin takes it;
//  - behind the sender (the shift not heard yet) keeps it until it has moved (Stack::SetOrigin): a table sent to a peer that
//    just joined is not lost;
//  - ahead of it (or of another run) drops it: its positions are of a world that is gone. A message without one is of epoch 0.
// The support protocol's are never dropped (a transaction would never end): it moves their positions (support_net.cpp).
constexpr std::uint32_t kOriginMagic=0x474F4641u;   // "AFOG"
constexpr std::size_t kOriginHead=20;
constexpr std::size_t kHeldMost=512;                // messages kept for a shift not heard yet (a join's tables)
struct OriginTag {
    std::uint32_t run=0,epoch=0;
    std::int32_t x=0,z=0;       // blocks of 1024 m
};
inline bool operator==(const OriginTag& a,const OriginTag& b) noexcept { return a.run==b.run && a.epoch==b.epoch && a.x==b.x && a.z==b.z; }
// The message's own bytes, with the origin it came under (none in front: `tag` untouched). False: a head cut short.
inline bool Unframe(const void*& bytes,std::size_t& size,OriginTag* tag) noexcept {
    if(wire::HeadWord(bytes,size,0)!=kOriginMagic)return true;
    if(size<=kOriginHead)return false;
    tag->run=wire::HeadWord(bytes,size,1);tag->epoch=wire::HeadWord(bytes,size,2);
    tag->x=static_cast<std::int32_t>(wire::HeadWord(bytes,size,3));tag->z=static_cast<std::int32_t>(wire::HeadWord(bytes,size,4));
    bytes=static_cast<const unsigned char*>(bytes)+kOriginHead;size-=kOriginHead;
    return tag->run!=0 && tag->epoch!=0;
}

// State messages (EDF6Coop ABI 2 sendState, net-5 2026-11-24): "the latest replaces the previous" under a key the sender
// picks; never retransmitted, a receiver drops one not newer than the last it took of (sender, key). Their payload is the
// channel's own message, the same bytes a reliable one would carry (EDF6Coop's [key][sequence] header is its own and
// stripped before delivery), routed by its magic like any other; the channel's takesState says which kinds may come so.
// The key: one stream of one sender, StateKey(stream, object):
//  - stream: a kind of state of one channel (StateStream below; a fixed number, never a registry index, so a key does not
//    move when a channel is added);
//  - object: which one of them on the sending machine, a slot it keeps for the object's life (an enemy-control lease's
//    slot, a show's slot; 0 for a machine's one hold). A slot used again for the next object is the same stream: its
//    sequence goes on, and the receiver tells the objects apart by the payload (a lease, a grab serial, a show key).
// stream*kStateObjects+object < 64*1024 = EDF6COOP_EXTENSION_MAX_STATE_KEYS; key 0 is no key.
enum class StateStream : std::uint32_t {
    enemyPose=1,       // enemy control: the host's pose of a lease (object: its lease slot, < enemy_control_protocol::kMaxLeases)
    gravityHold=2,     // gravity: this machine's hold (object 0)
    gravityFlight=3,   // gravity: this machine's thrown thing's flight (object 0)
    ultimateKeep=4,    // ultimate strike: a playing show's keep (object: its show slot, < ultimate::kMaxShows)
    jetLever=5,        // a registered jet's engine lever (object: its slot on the machine that runs it, jet_lever_net.cpp)
    auraVehicles=6,    // the aura trucks' standing auras, the host's (object 0, aura.cpp)
    runeBlade=7,       // a Rune Blade's ether gauge, its own machine's (object: its player slot, runeblade.cpp)
    fortressAA=10,    // latest aircraft samples from the host
    disc=9,            // AFCD: offer, accept and disc_wire::kSoundKeys interleaved audio packet keys
    blackholeKeep=8,   // the black hole call: a playing show's keep (object: its show slot, < blackhole::kMaxShows)
    subSnapshot=11,    // the submarine drones: the host's whole table (object 0, sub_support_net.cpp)
    wormPose=13,      // host-owned AFCA worm snapshot, object 0
    voxelPose=12,      // the voxel buildings: the moving blocks of one (object 1..1023, voxel_world.cpp), the host's switch (0)
};
constexpr std::uint32_t kStateObjects=1024,kStateStreams=64;
// 0: no key (an object out of range, a stream not one).
constexpr std::uint32_t StateKey(StateStream stream,std::uint32_t object) noexcept {
    const auto s=static_cast<std::uint32_t>(stream);
    return s && s<kStateStreams && object<kStateObjects ? s*kStateObjects+object : 0u;
}
static_assert(kStateStreams*kStateObjects<=65536u,"every key under EDF6COOP_EXTENSION_MAX_STATE_KEYS");

// EDF6Coop ABI 3 lanes (EDF6COOP_EXTENSION_LANES 8; edf-coop-stable edf-coop-stable:docs/extension-abi-v3.md suggests the split): a lost
// message waits for its repair only behind the ones of its own lane.
enum Lane : std::uint8_t {
    laneInput=0,      // a player's held input and its quick events (enemy control, gravity, runeblade melee)
    laneVehicle=1,    // vehicle and crew events (player vehicle, jet lever, combined arms, fortress AA)
    laneSupport=2,    // the support protocol's transactions and the calls' own channels (airdrop, arrival, drones)
    laneCommand=3,    // the map's commands (command, qmark, PvP)
    laneBulk=4,       // big snapshots (building, terrain destruct)
    laneOther=5,      // everything else
};
constexpr std::uint32_t kLanes=8;

enum class Route : std::uint8_t {
    none,        // no channel's: the caller tries its own parser (support_net's v2 messages)
    delivered,   // given to the channel
    dropped,     // the channel's, but not taken: another version, a size out of bounds
};

class Registry {
public:
    // False: full, no receive, no magic, a magic taken already, bounds that make no sense.
    bool Register(const Channel& c) noexcept {
        if(count_>=kMaxChannels || !c.receive || !c.magic || c.minSize<4 || c.minSize>c.maxSize ||
           c.maxSize>kMaxPayload)return false;
        for(std::size_t i=0;i<count_;++i)if(rows_[i].magic==c.magic)return false;
        rows_[count_++]=c;
        return true;
    }
    std::size_t Count() const noexcept { return count_; }
    const Channel& At(std::size_t i) const noexcept { return rows_[i<count_ ? i : 0]; }
    // The channel a message is for: its magic.
    const Channel* Find(const void* bytes,std::size_t size,std::size_t* index=nullptr) const noexcept {
        if(!bytes || size<4)return nullptr;
        const std::uint32_t magic=wire::HeadWord(bytes,size,0);
        for(std::size_t i=0;i<count_;++i)if(rows_[i].magic==magic){if(index)*index=i;return &rows_[i];}
        return nullptr;
    }
    // Every channel's reset (the room changed: RoomWatch; or the transport reset whole).
    void ResetAll() const noexcept { for(std::size_t i=0;i<count_;++i)if(rows_[i].reset)rows_[i].reset(); }
    // state: a state message (EDF6Coop sendState); none of a channel's: dropped, never the support parser's.
    Route Dispatch(std::uint32_t peer,const char* puid,const void* bytes,std::size_t size,std::uint64_t now,
                   bool state=false) const noexcept {
        const Channel* c=Find(bytes,size);
        if(!c)return state ? Route::dropped : Route::none;
        if(size<c->minSize || size>c->maxSize)return Route::dropped;
        if(state && (!c->takesState || !c->takesState(bytes,size)))return Route::dropped;
        if(c->version && wire::HeadWord(bytes,size,1)!=c->version)return Route::dropped;
        // A channel's receive returning false would hand its bytes to another parser: it never may (they are its).
        c->receive(peer,puid,bytes,size,now);
        return Route::delivered;
    }
private:
    Channel rows_[kMaxChannels]{};
    std::size_t count_=0;
};

// Each peer's session as the channels were told it (Stack::Update): a new one is `joined` (each channel once), an ended or
// replaced one `left` first. A session is any non-zero value that changes when the peer's messages before it are gone
// (support_net.cpp: its EDF6Coop generation with the support handshake's challenge); 0: not up.
class Peers {
public:
    // Forgets every peer without telling the channels (a reset: they forget their peers themselves).
    void Reset() noexcept { std::memset(told_,0,sizeof(told_));std::memset(session_,0,sizeof(session_)); }
    // Sessions ended or replaced since the last call: `left(channel index, peer)` for each channel told it joined.
    template<class SessionOf,class Left>
    void Downs(const Registry& reg,SessionOf sessionOf,Left left) noexcept {
        for(std::uint32_t p=1;p<=kMaxPeers;++p) {
            if(!session_[p] || sessionOf(p)==session_[p])continue;
            for(std::size_t i=0;i<reg.Count() && i<32;++i)if(told_[p]&(1u<<i))left(i,p);
            told_[p]=0;session_[p]=0;
        }
    }
    // Each peer 1..peers whose session is up: `joined(channel index, peer)` for each channel with a joined callback not told
    // yet this session.
    template<class SessionOf,class Joined>
    void Joins(const Registry& reg,std::uint32_t peers,SessionOf sessionOf,Joined joined) noexcept {
        if(peers>kMaxPeers)peers=kMaxPeers;
        for(std::uint32_t p=1;p<=peers;++p) {
            const std::uint64_t id=sessionOf(p);
            if(!id)continue;
            session_[p]=id;
            for(std::size_t i=0;i<reg.Count() && i<32;++i) {
                const Channel& c=reg.At(i);
                const std::uint32_t mask=1u<<i;
                if(told_[p]&mask)continue;
                told_[p]|=mask;   // left is told to every channel told joined, with or without a joined callback
                if(c.joined)joined(i,p);
            }
        }
    }
    std::uint64_t Session(std::uint32_t p) const noexcept { return p<=kMaxPeers ? session_[p] : 0; }
private:
    std::uint32_t told_[kMaxPeers+1]{};
    std::uint64_t session_[kMaxPeers+1]{};
};
static_assert(kMaxChannels<=32,"Peers::told_ keeps one bit a channel");

constexpr std::size_t kPuidChars=64;   // a PUID is at most 64 printable characters
inline bool ValidPuid(const char* p) noexcept {
    if(!p || !p[0])return false;
    std::size_t n=0;
    while(n<=kPuidChars && p[n])++n;
    if(n>kPuidChars)return false;
    for(std::size_t i=0;i<n;++i)if(static_cast<unsigned char>(p[i])<0x21 || static_cast<unsigned char>(p[i])>0x7E)return false;
    return true;
}

// Which room the channels' per-peer state is of (plugin_net.cpp Update, every frame). The room is
// its epoch, roster size, host peer, whether this machine hosts and this machine's PUID: another of any of them and the
// peer indexes mean other machines now. Before 2026-10-20 only the peer table was forgotten then; the channels'
// reset (the contract above) was called by the transport's whole reset alone, so a member joining or leaving kept each
// channel's state of the old indexes (2026-10-20 review).
//  - forgetPeers: another room: every peer forgotten (a peer not up is `left` by its session, Peers::Downs);
//  - resetChannels: every channel's reset, once a change, never each frame. Only a room that is up is compared: a drop
//    (this machine's link to its host down, ABI 3; the support session suspended) and its return to the same epoch and
//    roster is none: each peer is `left`, then `joined` again with its new session, and each channel's own update sees
//    that it was not ready (an update must recover from frames it was not ready in). Another epoch or roster is a reset;
//    the first room is not (no channel holds a peer's state yet). Offline, the mission's reset resets the stack whole.
struct RoomStep { bool forgetPeers=false,resetChannels=false; };
class RoomWatch {
public:
    RoomStep See(const CommandNetworkContext& c,bool up) noexcept {
        RoomStep step;
        if(!up)return step;
        const char* local=ValidPuid(c.localPuid) ? c.localPuid : "";
        const bool same=c.epoch==epoch_ && c.peerCount==peers_ && c.hostPeer==hostPeer_ && c.host==host_ && !std::strcmp(local,local_);
        step.forgetPeers=!same;
        if(!same) {
            step.resetChannels=epoch_!=0 || peers_!=0;   // there was a room
            epoch_=c.epoch;peers_=c.peerCount;hostPeer_=c.hostPeer;host_=c.host;
            std::memcpy(local_,local,std::strlen(local)+1);
        }
        return step;
    }
    void Reset() noexcept { epoch_=0;peers_=0;hostPeer_=0;host_=false;local_[0]=0; }
private:
    std::uint64_t epoch_=0;
    std::uint32_t peers_=0,hostPeer_=0;
    bool host_=false;
    char local_[kPuidChars+1]{};
};

// The transport's state as support_net.cpp sees it, each frame (Stack::Update) and for each message (Stack::Receive).
// The host's one-shot messages that leave a lasting state in the world (a container let go where the host's was, a hull
// boring down): kept while that state lasts and sent again to each peer whose session is new (Channel::joined: a guest
// whose link ended lost what was in flight, a guest late to the room never had it). Without it a lost or missed one left
// that guest's world apart for good (2026-12-15, tests/netbus_test.cpp fault / late). A channel's receive must take the
// same message twice (it does: the state it names is set, not stepped). Pure; game thread only.
template<int N,std::size_t Size>
class Retained {
public:
    // `bytes` kept under `key` (32 bytes: the object's reference) until `now`+`ttl`; one of the same key replaced.
    void Keep(const unsigned char* key,const void* bytes,std::size_t size,std::uint64_t now,std::uint64_t ttl) noexcept {
        if(!key || !bytes || size!=Size)return;
        Row* pick=nullptr;
        for(auto& r:rows_)if(r.used && !std::memcmp(r.key,key,32)){pick=&r;break;}
        if(!pick)for(auto& r:rows_)if(!r.used || now>=r.until){pick=&r;break;}
        if(!pick){pick=&rows_[0];for(auto& r:rows_)if(r.until<pick->until)pick=&r;}   // the soonest to end makes room
        pick->used=true;pick->until=now+ttl;std::memcpy(pick->key,key,32);std::memcpy(pick->bytes,bytes,Size);
    }
    void Forget(const unsigned char* key) noexcept {
        for(auto& r:rows_)if(r.used && key && !std::memcmp(r.key,key,32))r=Row{};
    }
    void Reset() noexcept { for(auto& r:rows_)r=Row{}; }
    // Each message still kept at `now`: send(bytes, size).
    template<class Send>
    void Each(std::uint64_t now,Send&& send) const noexcept {
        for(const auto& r:rows_)if(r.used && now<r.until)send(r.bytes,Size);
    }
    // A channel's `joined(peer)`: each message still kept sent to that peer, send(peer, bytes, size) (plugin_net::Send in
    // the game, the bus machine's in tests/netbus_test.cpp). Returns how many went.
    template<class Send>
    unsigned ResendTo(std::uint32_t peer,std::uint64_t now,Send&& send) const noexcept {
        unsigned n=0;
        if(peer)Each(now,[&](const void* bytes,std::size_t size) noexcept {n+=send(peer,bytes,size) ? 1u : 0u;});
        return n;
    }
    unsigned Count(std::uint64_t now) const noexcept {
        unsigned n=0;
        for(const auto& r:rows_)n+=r.used && now<r.until ? 1u : 0u;
        return n;
    }
private:
    struct Row { bool used=false;std::uint64_t until=0;unsigned char key[32]{};unsigned char bytes[Size]{}; };
    Row rows_[N]{};
};

struct Room {
    CommandNetworkContext context{};
    // Each peer's session (Peers above), [1..context.peerCount]; nullptr: every peer's is peersReady's (1 or 0).
    const std::uint64_t* peerSessions=nullptr;
    // Every member finished the support handshake (support_protocol.h Session::RoomReady); with peerSessions unset, the
    // channels' `joined` waits for it, so a peer is sent its state only once it reads its messages.
    bool peersReady=false;
};

// One machine's channel stack: the registry, the joins, the room watch and the gates every send passes (plugin_net.cpp
// keeps the game's one and its free functions are this one's; tests/netbus_fixture.h runs one for each simulated machine
// of a room). Game thread only.
class Stack {
public:
    // Each message counted (out: sent and taken by the transport; in: received), by its head word.
    using Meter=void (*)(bool out,std::uint32_t head,std::size_t size) noexcept;
    explicit Stack(Meter meter=nullptr) noexcept : meter_(meter) {}
    bool Register(const Channel& c) noexcept { return registry_.Register(c); }
    const Registry& Channels() const noexcept { return registry_; }
    // Each frame and before each message: the room (RoomWatch: a change forgets the joins and resets every channel), every
    // channel's update, then the joins once the room's handshake is done. The step taken (the caller logs a reset).
    RoomStep Update(const Room& next,std::uint64_t now) noexcept {
        room_=next;
        const CommandNetworkContext& c=room_.context;
        const bool up=c.ready && c.send && c.peerCount && c.peerCount<=kMaxPeers;
        const RoomStep step=watch_.See(c,up);
        if(step.forgetPeers)peers_.Reset();
        if(step.resetChannels) {
            ++generation_;
            ready_=false;              // a reset sends nothing: the indexes are the new room's already
            registry_.ResetAll();      // before any channel's update of the new room
        }
        ready_=up;
        if(step.forgetPeers)held_.clear();
        const auto sessionOf=[this,up](std::uint32_t p) noexcept -> std::uint64_t {
            if(!up || !p || p>room_.context.peerCount)return 0;
            return room_.peerSessions ? room_.peerSessions[p] : room_.peersReady ? 1u : 0u;
        };
        peers_.Downs(registry_,sessionOf,[this](std::size_t i,std::uint32_t p) noexcept {
            if(registry_.At(i).left)registry_.At(i).left(p);
        });
        for(auto h=held_.begin();h!=held_.end();)h=sessionOf(h->peer) ? h+1 : held_.erase(h);   // a peer gone: its messages too
        Replay(now);
        for(std::size_t i=0;i<registry_.Count();++i)if(registry_.At(i).update)registry_.At(i).update(c,now);
        peers_.Joins(registry_,up ? c.peerCount : 0,sessionOf,[this](std::size_t i,std::uint32_t p) noexcept {registry_.At(i).joined(p);});
        return step;
    }
    // True: a channel's message (delivered or dropped, never the support parser's); false: none of theirs.
    // state: an EDF6Coop state message (any of a channel's not in its takesState, and any not a channel's, is dropped: true).
    bool Receive(std::uint32_t peer,const char* puid,const void* bytes,std::size_t size,std::uint64_t now,bool state=false) noexcept {
        if(!bytes || size<4)return false;
        if(meter_)meter_(false,wire::HeadWord(bytes,size,0),size);
        const void* inner=bytes;
        std::size_t length=size;
        OriginTag tag{origin_.run,0,0,0};
        if(!Unframe(inner,length,&tag))return true;
        const Channel* c=registry_.Find(inner,length);
        if(!c)return registry_.Dispatch(peer,puid,inner,length,now,state)!=Route::none;   // the support protocol's: its own
        if(!c->local || tag==origin_ || (!tag.epoch && !origin_.epoch))return registry_.Dispatch(peer,puid,inner,length,now,state)!=Route::none;
        const bool ahead=tag.epoch>origin_.epoch && (tag.run==origin_.run || !origin_.run);
        if(!ahead || state || held_.size()>=kHeldMost){++staleOrigin_;return true;}
        Held h;
        h.peer=peer;h.tag=tag;
        std::size_t n=0;
        while(puid && n<kPuidChars && puid[n]){h.puid[n]=puid[n];++n;}
        h.bytes.assign(static_cast<const unsigned char*>(inner),static_cast<const unsigned char*>(inner)+length);
        held_.push_back(static_cast<Held&&>(h));
        return true;
    }
    // This machine's game is in origin `o` from now on (streamworld: a run begun, a shift taken). What was kept for it is
    // given to its channels at the next Update, what was kept for another is dropped then.
    void SetOrigin(const OriginTag& o) noexcept { origin_=o; }
    const OriginTag& Origin() const noexcept { return origin_; }
    // Messages dropped: read in an origin that is not this machine's any more.
    std::uint64_t StaleOrigin() const noexcept { return staleOrigin_; }
    std::size_t HeldForOrigin() const noexcept { return held_.size(); }
    // `bytes` under this machine's origin, for the transport: the size in `out`; 0: as it is (no shift yet, or a channel's
    // that names no position). kMaxPayload cut short: 0 with *fits false (never sent as another origin's).
    std::size_t Frame(const void* bytes,std::size_t size,unsigned char (&out)[kMaxPayload],bool* fits) const noexcept {
        *fits=true;
        if(!origin_.epoch || !bytes)return 0;
        const Channel* c=registry_.Find(bytes,size);
        if(c && !c->local)return 0;
        if(size+kOriginHead>kMaxPayload){*fits=false;return 0;}
        wire::Writer w(out,kOriginHead);
        w.U32(kOriginMagic).U32(origin_.run).U32(origin_.epoch).U32(static_cast<std::uint32_t>(origin_.x)).U32(static_cast<std::uint32_t>(origin_.z));
        std::memcpy(out+kOriginHead,bytes,size);
        return size+kOriginHead;
    }
    // Every channel's reset (the room gone, a new mission's transport).
    void Reset() noexcept {
        ++generation_;
        ready_=false;
        registry_.ResetAll();
        peers_.Reset();
        watch_.Reset();
        held_.clear();
    }
    bool Ready() const noexcept { return ready_; }
    bool Host() const noexcept { return ready_ && room_.context.host; }
    std::uint32_t HostPeer() const noexcept { return ready_ && !room_.context.host ? room_.context.hostPeer : 0u; }
    std::uint32_t PeerCount() const noexcept { return ready_ ? room_.context.peerCount : 0u; }
    // The channel `bytes` are of (its lane: support_net.cpp's send), nullptr: none.
    const Channel* Of(const void* bytes,std::size_t size) const noexcept { return registry_.Find(bytes,size); }
    std::uint32_t RoomGeneration() const noexcept { return generation_; }
    bool Send(std::uint32_t peer,const void* bytes,std::size_t size) const noexcept {
        if(!(ready_ && peer && peer<=room_.context.peerCount && bytes && size && size<=kMaxPayload &&
             room_.context.send(peer,bytes,size)))return false;
        if(meter_)meter_(true,wire::HeadWord(bytes,size,0),size);
        return true;
    }
    std::uint32_t Broadcast(const void* bytes,std::size_t size) const noexcept {
        std::uint32_t sent=0;
        for(std::uint32_t p=1;ready_ && p<=room_.context.peerCount;++p)if(Send(p,bytes,size))++sent;
        return sent;
    }
    bool SendHost(const void* bytes,std::size_t size) const noexcept {
        const std::uint32_t host=HostPeer();
        return host && Send(host,bytes,size);
    }
    bool SendState(std::uint32_t peer,std::uint32_t key,const void* bytes,std::size_t size) const noexcept {
        if(!(ready_ && key && peer && peer<=room_.context.peerCount && bytes && size && size<=kMaxPayload &&
             room_.context.sendState && room_.context.sendState(peer,key,bytes,size)))return false;
        if(meter_)meter_(true,wire::HeadWord(bytes,size,0),size);
        return true;
    }
    std::uint32_t BroadcastState(std::uint32_t key,const void* bytes,std::size_t size) const noexcept {
        std::uint32_t sent=0;
        for(std::uint32_t p=1;ready_ && p<=room_.context.peerCount;++p)if(SendState(p,key,bytes,size))++sent;
        return sent;
    }
private:
    struct Held { std::uint32_t peer=0;OriginTag tag{};char puid[kPuidChars+1]{};std::vector<unsigned char> bytes; };
    // The kept ones whose origin this machine has now, in the order they came; older ones dropped.
    void Replay(std::uint64_t now) noexcept {
        for(std::size_t left=held_.size();left;--left) {
            Held h=static_cast<Held&&>(held_.front());
            held_.pop_front();
            if(h.tag==origin_)registry_.Dispatch(h.peer,h.puid,h.bytes.data(),h.bytes.size(),now,false);
            else if(h.tag.epoch>origin_.epoch && (h.tag.run==origin_.run || !origin_.run))held_.push_back(static_cast<Held&&>(h));
            else ++staleOrigin_;
        }
    }
    Registry registry_;
    Peers peers_;
    OriginTag origin_{};
    std::deque<Held> held_;
    std::uint64_t staleOrigin_=0;
    Room room_{};
    bool ready_=false;
    // The room the joins and the channels' state are of (RoomWatch): a change (another epoch, host, roster size, this
    // machine) forgets the joins and resets every channel.
    RoomWatch watch_;
    std::uint32_t generation_=0;   // RoomGeneration: each change and each whole reset
    Meter meter_=nullptr;
};

// A sender's run (a channel's `origin`: a new one tells receivers its state starts over): random, never zero.
constexpr std::uint32_t Origin(std::uint32_t random,std::uint64_t fallback) noexcept {
    return (random ? random : static_cast<std::uint32_t>(fallback ^ (fallback>>32)))|1u;
}
}  // namespace crew::plugin_net
