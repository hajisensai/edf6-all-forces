// The streamed ground's edit table online, the pure part (src/streamworld.cpp drives it in the game; tests/streamworld_net_test.cpp
// runs a host and its guests offline). No game, no Windows, game thread only (every plugin_net callback is).
//
// The host numbers the room's digs: its table (streamworld_logic.h Edits, events keyed by world position, the blocks they
// touch derived from it) is the room's. Its messages ride the terrain destruction's channel (TDIG, terrain_destruct_net.h;
// its 24-byte Head first, version 9), kinds 6..14, routed here by IsStreamKind (terrain_destruct.cpp Receive):
//  - event (host -> all): one dig, its seq the host's;
//  - dig (guest -> host): a dig this guest made (the probe, a tool), not a blast's: blasts are heard on every machine and
//    the host digs them (a guest digging its own would dig each crater twice); the host numbers it, applies and broadcasts;
//  - table (host -> one): the whole table in parts of kTableRows events, to a peer that joins, says hello or asks;
//  - hash (host -> all: right after its mission's start, then every ini TerrainDestructHashSeconds): the table's count,
//    head (highest seq) and hash; a guest whose events up to that head hash otherwise asks for the table;
//  - hello (guest -> host, its mission's start; + u32 the run it left, 0: none): the table sent unless the host is still in
//    the run the guest left (it started first: the host's own start announces the next);
//  - ask (guest -> host): the table again (once a hash round a peer);
//  - state (host -> all): a block state event (below), its seq the host's;
//  - report (guest -> host): a block state event seen on this guest, for the host to number and broadcast;
//  - shift (host -> all): the room's origin moved (streamworld_origin.h): its epoch and place. Everything here is in world
//    coordinates, so no other kind depends on it; a peer that joins gets the current one before the table.
//
// Block state events: the streamed world's other per-place records (a building broken, a prop taken: anything that must look
// the same on every machine and outlive the block that shows it), numbered by the host in the same sequence as the digs (one
// counter: a dig and a state event are never given the same seq, their order is the room's order). Each is {seq, channel,
// world x / z (its block derived), up to kMostStateBytes of the channel's own data}. A channel is a module's (StateChannel);
// streamworld.cpp's StreamWorldRegisterState hands each its events, and StreamWorldStatesIn replays a block's when it is laid
// again. The host keeps them all (a late guest gets them with the table, a hash round covers them, a new run clears them).
// Head.data is the loaded STREAM file's hash, Head.run the host's run (a new random one each mission start). A guest takes
// the host's messages under (data, run): a new run clears its table first; the run its last mission left is refused (the
// one it took first after its previous mission start), as TDIG's ledger (terrain_destruct_net.h) does.
#pragma once
#include "streamworld_logic.h"
#include "streamworld_origin.h"
#include "terrain_destruct_net.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <vector>

namespace crew::streamworld::net {
namespace td=terraindig::net;
using Bytes=td::Bytes;
using RunKey=td::RunKey;
enum class Kind : std::uint32_t { event=6, dig=7, table=8, hash=9, hello=10, ask=11, state=12, report=13, shift=14 };
constexpr std::size_t kHead=td::kHead;
constexpr std::size_t kEventMessage=kHead+kEventBytes;
constexpr std::size_t kDigBytes=1+8*4;                 // shape u8, x z radius depth f64
constexpr std::size_t kDigMessage=kHead+kDigBytes;
constexpr std::size_t kTableHead=kHead+12;             // + u32 total, first, count
constexpr std::size_t kTableRows=(td::kMaxPayload-kTableHead)/kEventBytes;
constexpr std::size_t kHashMessage=kHead+32;           // + u32 count, u32 head, u64 hash; the states': u32 count, u32 head, u64 hash
constexpr std::size_t kHelloMessage=kHead+4;           // + u32 the run the guest left
constexpr std::size_t kAskMessage=kHead;
constexpr std::uint32_t kEnvelopeFormat=0x42540108u; // part of the room and per-map fingerprints
constexpr std::size_t kShiftMessage=kHead+4+8*2+4;   // + u32 epoch, f64 x,z, u32 battleBlocks
constexpr std::uint32_t kMostEvents=1u<<20;            // a table past it is refused (37 MB of messages)
// A block state event: u32 seq, u16 channel, f64 x, f64 z, u16 size, then its data.
constexpr std::size_t kStateFixed=4+2+8+8+2;
constexpr std::size_t kMostStateBytes=256;
constexpr std::size_t kStateMessageMost=kHead+kStateFixed+kMostStateBytes;
constexpr std::uint32_t kMostStates=1u<<18;            // more held than that: a new one is refused
static_assert(kEventMessage<=td::kMaxPayload && kTableHead+kTableRows*kEventBytes<=td::kMaxPayload && kTableRows>0,
              "stream messages fit one payload");
static_assert(kStateMessageMost<=td::kMaxPayload && kHashMessage<=td::kMaxPayload,"a state event fits one payload");

struct Part { std::uint32_t total=0,first=0; std::vector<Event> events; };
// The channels: one per module that records block states (their numbers never reused; 0 is none).
enum class StateChannel : std::uint16_t { none=0, objects=1 };
struct State {
    std::uint32_t seq=0;                 // the host's (0: a guest's report, not numbered yet)
    std::uint16_t channel=0;
    double x=0,z=0;                      // world
    std::vector<unsigned char> data;     // the channel's own, at most kMostStateBytes
    BlockKey Block() const noexcept { return BlockOf(x,z); }
};
inline bool ValidState(const State& st) noexcept {
    return st.channel!=0 && std::isfinite(st.x) && std::isfinite(st.z) && std::fabs(st.x)<1e9 && std::fabs(st.z)<1e9 &&
           st.data.size()<=kMostStateBytes;
}
inline bool operator==(const State& a,const State& b) noexcept {
    return a.seq==b.seq && a.channel==b.channel && a.x==b.x && a.z==b.z && a.data==b.data;
}
struct Message {
    Kind kind=Kind::event;
    RunKey key;
    Event event;                // event; dig (seq 0)
    Part part;                  // table
    std::uint32_t count=0,head=0;
    std::uint64_t hash=0;       // hash
    std::uint32_t stateCount=0,stateHead=0;
    std::uint64_t stateHash=0;  // hash: the states'
    std::uint32_t left=0;       // hello
    State state;                // state; report (seq 0)
    OriginEpoch origin;         // shift
};

namespace detail {
inline Bytes Head(const RunKey& k,Kind kind,std::size_t size) {
    Bytes b(size,0);
    const std::uint32_t m=td::kMagic,v=td::kVersion,kd=static_cast<std::uint32_t>(kind);
    std::memcpy(b.data(),&m,4);std::memcpy(b.data()+4,&v,4);std::memcpy(b.data()+8,&k.data,8);
    std::memcpy(b.data()+16,&k.run,4);std::memcpy(b.data()+20,&kd,4);
    return b;
}
inline void Put32(unsigned char* p,std::uint32_t v) noexcept { std::memcpy(p,&v,4); }
inline std::uint32_t Get32(const unsigned char* p) noexcept { std::uint32_t v;std::memcpy(&v,p,4);return v; }
inline void PutF(unsigned char* p,double d) noexcept { std::memcpy(p,&d,8); }
inline double GetF(const unsigned char* p) noexcept { double d;std::memcpy(&d,p,8);return d; }
// The dig's fields (shape, x, z, radius, depth) at p.
inline void PutDig(unsigned char* p,const Event& e) noexcept {
    p[0]=e.shape;PutF(p+1,e.x);PutF(p+9,e.z);PutF(p+17,e.radius);PutF(p+25,e.depth);
}
inline void GetDig(const unsigned char* p,Event& e) noexcept {
    e.shape=p[0];e.x=GetF(p+1);e.z=GetF(p+9);e.radius=GetF(p+17);e.depth=GetF(p+25);
}
inline void PutEvent(unsigned char* p,const Event& e) noexcept { Put32(p,e.seq);PutDig(p+4,e); }
inline void GetEvent(const unsigned char* p,Event& e) noexcept { e.seq=Get32(p);GetDig(p+4,e); }
inline std::size_t StateBytes(const State& st) noexcept { return kStateFixed+st.data.size(); }
inline void PutState(unsigned char* p,const State& st) noexcept {
    const std::uint16_t c=st.channel,n=static_cast<std::uint16_t>(st.data.size());
    Put32(p,st.seq);std::memcpy(p+4,&c,2);PutF(p+6,st.x);PutF(p+14,st.z);std::memcpy(p+22,&n,2);
    if(n)std::memcpy(p+kStateFixed,st.data.data(),n);
}
// False when `size` is not exactly the event's.
inline bool GetState(const unsigned char* p,std::size_t size,State& st) {
    if(size<kStateFixed)return false;
    std::uint16_t c=0,n=0;
    st.seq=Get32(p);std::memcpy(&c,p+4,2);st.x=GetF(p+6);st.z=GetF(p+14);std::memcpy(&n,p+22,2);
    st.channel=c;
    if(n>kMostStateBytes || size!=kStateFixed+n)return false;
    st.data.assign(p+kStateFixed,p+kStateFixed+n);
    return true;
}
}  // namespace detail

// A TDIG message of the streamed ground's (the channel's other kinds are terrain_destruct_net.h's).
inline bool IsStreamKind(const void* bytes,std::size_t size) noexcept {
    const auto* p=static_cast<const unsigned char*>(bytes);
    if(!p || size<kHead || detail::Get32(p)!=td::kMagic || detail::Get32(p+4)!=td::kVersion)return false;
    const std::uint32_t k=detail::Get32(p+20);
    return k>=static_cast<std::uint32_t>(Kind::event) && k<=static_cast<std::uint32_t>(Kind::shift);
}

inline Bytes EncodeEvent(const RunKey& k,const Event& e) {
    Bytes b=detail::Head(k,Kind::event,kEventMessage);
    detail::PutEvent(b.data()+kHead,e);
    return b;
}
inline Bytes EncodeDig(const RunKey& k,const Event& e) {
    Bytes b=detail::Head(k,Kind::dig,kDigMessage);
    detail::PutDig(b.data()+kHead,e);
    return b;
}
// The current run is append-only. A replay freezes the row count and
// advances by sequence, so later live edits can continue uninterrupted.
inline Bytes EncodePart(const RunKey& key,const Edits& t,std::uint32_t total,std::uint32_t first,
                        std::uint32_t after,std::uint32_t& last) {
    if(total>t.Count() || first>total)return {};
    const auto n=static_cast<std::uint32_t>(std::min<std::size_t>(kTableRows,total-first));
    Bytes b=detail::Head(key,Kind::table,kTableHead+n*kEventBytes);
    detail::Put32(b.data()+kHead,total);detail::Put32(b.data()+kHead+4,first);
    detail::Put32(b.data()+kHead+8,n);
    auto it=t.All().upper_bound(after);
    for(std::uint32_t i=0;i<n;++i,++it) {
        if(it==t.All().end())return {};
        detail::PutEvent(b.data()+kTableHead+i*kEventBytes,it->second);
        last=it->first;
    }
    return b;
}
// At least one message: an empty table is one part of no row.
inline std::vector<Bytes> EncodeTable(const RunKey& key,const Edits& t) {
    std::vector<Bytes> out;
    const auto total=static_cast<std::uint32_t>(t.Count());
    std::uint32_t last=0,first=0;
    do {
        out.push_back(EncodePart(key,t,total,first,last,last));
        first+=static_cast<std::uint32_t>(kTableRows);
    } while(first<total);
    return out;
}
// The states' count, head (highest seq) and hash: their bytes in seq order.
struct StateSum { std::uint32_t count=0,head=0; std::uint64_t hash=0; };
template<class Map> StateSum SumStates(const Map& states,std::uint32_t upTo=~0u) {
    unsigned char bytes[kStateFixed+kMostStateBytes];
    StateSum s;
    s.hash=terraindig::Fnv1a64(nullptr,0);
    for(const auto& kv:states) {
        if(kv.first>upTo)break;
        if(!ValidState(kv.second))return {};
        detail::PutState(bytes,kv.second);
        s.hash=terraindig::Fnv1a64(bytes,detail::StateBytes(kv.second),s.hash);
        ++s.count;s.head=kv.first;
    }
    return s;
}
inline Bytes EncodeHash(const RunKey& k,std::uint32_t count,std::uint32_t head,std::uint64_t hash,const StateSum& st=StateSum{}) {
    Bytes b=detail::Head(k,Kind::hash,kHashMessage);
    detail::Put32(b.data()+kHead,count);detail::Put32(b.data()+kHead+4,head);std::memcpy(b.data()+kHead+8,&hash,8);
    detail::Put32(b.data()+kHead+16,st.count);detail::Put32(b.data()+kHead+20,st.head);std::memcpy(b.data()+kHead+24,&st.hash,8);
    return b;
}
inline Bytes EncodeState(const RunKey& k,const State& st,Kind kind=Kind::state) {
    Bytes b=detail::Head(k,kind,kHead+detail::StateBytes(st));
    detail::PutState(b.data()+kHead,st);
    return b;
}
inline Bytes EncodeStreamHello(const RunKey& k,std::uint32_t left) {
    Bytes b=detail::Head(k,Kind::hello,kHelloMessage);
    detail::Put32(b.data()+kHead,left);
    return b;
}
inline Bytes EncodeShift(const RunKey& k,const OriginEpoch& o) {
    Bytes b=detail::Head(k,Kind::shift,kShiftMessage);
    detail::Put32(b.data()+kHead,o.epoch);detail::PutF(b.data()+kHead+4,o.x);detail::PutF(b.data()+kHead+12,o.z);
    detail::Put32(b.data()+kHead+20,o.battleBlocks);
    return b;
}
inline Bytes EncodeAsk(const RunKey& k) { return detail::Head(k,Kind::ask,kAskMessage); }

// Only complete messages with valid fields are accepted.
inline bool Decode(const void* bytes,std::size_t size,Message& m) {
    if(!IsStreamKind(bytes,size) || size>td::kMaxPayload)return false;
    const auto* p=static_cast<const unsigned char*>(bytes);
    std::memcpy(&m.key.data,p+8,8);
    m.key.run=detail::Get32(p+16);
    if(!m.key.run)return false;
    m.kind=static_cast<Kind>(detail::Get32(p+20));
    switch(m.kind) {
    case Kind::event:
        if(size!=kEventMessage)return false;
        detail::GetEvent(p+kHead,m.event);
        return ValidEvent(m.event);
    case Kind::dig: {
        if(size!=kDigMessage)return false;
        m.event=Event{};
        detail::GetDig(p+kHead,m.event);
        Event probe=m.event;probe.seq=1;
        return ValidEvent(probe);
    }
    case Kind::table: {
        if(size<kTableHead)return false;
        Part& t=m.part;
        t.total=detail::Get32(p+kHead);t.first=detail::Get32(p+kHead+4);
        const std::uint32_t n=detail::Get32(p+kHead+8);
        if(t.total>kMostEvents || t.first%kTableRows || t.first>t.total || (t.total && t.first==t.total) ||
           n!=std::min<std::size_t>(kTableRows,t.total-t.first) || size!=kTableHead+static_cast<std::size_t>(n)*kEventBytes)return false;
        t.events.resize(n);
        for(std::uint32_t i=0;i<n;++i) {
            detail::GetEvent(p+kTableHead+static_cast<std::size_t>(i)*kEventBytes,t.events[i]);
            if(!ValidEvent(t.events[i]) || (i && t.events[i-1].seq>=t.events[i].seq))return false;
        }
        return true;
    }
    case Kind::hash:
        if(size!=kHashMessage)return false;
        m.count=detail::Get32(p+kHead);m.head=detail::Get32(p+kHead+4);std::memcpy(&m.hash,p+kHead+8,8);
        m.stateCount=detail::Get32(p+kHead+16);m.stateHead=detail::Get32(p+kHead+20);std::memcpy(&m.stateHash,p+kHead+24,8);
        return m.count<=kMostEvents && (m.count==0)==(m.head==0) && m.stateCount<=kMostStates && (m.stateCount==0)==(m.stateHead==0);
    case Kind::state:
    case Kind::report:
        if(!detail::GetState(p+kHead,size-kHead,m.state) || !ValidState(m.state))return false;
        return m.kind==Kind::state ? m.state.seq!=0 : m.state.seq==0;
    case Kind::hello:
        if(size!=kHelloMessage)return false;
        m.left=detail::Get32(p+kHead);
        return true;
    case Kind::ask:
        return size==kAskMessage;
    case Kind::shift:
        if(size!=kShiftMessage)return false;
        m.origin.epoch=detail::Get32(p+kHead);m.origin.x=detail::GetF(p+kHead+4);m.origin.z=detail::GetF(p+kHead+12);
        m.origin.battleBlocks=detail::Get32(p+kHead+20);
        return m.origin.epoch!=0 && ValidOrigin(m.origin);
    }
    return false;
}

// The events of `t` up to seq `head`: their count and hash (what the host's hash message covers).
inline std::uint64_t HashUpTo(const Edits& t,std::uint32_t head,std::uint32_t* count=nullptr) {
    // Hash the identical wire representation without constructing a
    // second spatial block index for every guest on every hash round.
    const auto stop=t.All().upper_bound(head);
    auto n=static_cast<std::uint32_t>(t.Count());
    if(stop!=t.All().end()) {
        n=0;
        for(auto i=t.All().begin();i!=stop;++i)++n;
    }
    if(count)*count=n;
    unsigned char row[kEventBytes];
    std::memcpy(row,kEditMagic,4);
    detail::Put32(row+4,kEditVersion);detail::Put32(row+8,n);
    std::uint64_t hash=terraindig::Fnv1a64(row,12);
    for(auto i=t.All().begin();i!=stop;++i) {
        detail::PutEvent(row,i->second);
        hash=terraindig::Fnv1a64(row,kEventBytes,hash);
    }
    return hash;
}

// ---------------------------------------------------------------------------------------------------- one machine
class Env {
public:
    virtual ~Env()=default;
    virtual bool Host() const=0;                 // this machine hosts (offline too: it digs its own)
    virtual std::uint32_t HostPeer() const=0;    // a guest's host (0: this machine hosts, or offline)
    virtual bool Online() const=0;               // a room to send to
    virtual std::uint64_t Data() const=0;        // the loaded STREAM file's hash (0: none)
    virtual bool Send(std::uint32_t peer,const Bytes& b)=0;
    virtual void Broadcast(const Bytes& b)=0;
    virtual bool SendHost(const Bytes& b)=0;
    // The game's table: one event more (its blocks rebuilt), or the whole table replaced (every live block rebuilt).
    virtual void Apply(const Event& e)=0;
    virtual void Replace(const Edits& all)=0;
    // A block state event in the room's table (its channel's handler applies it), and every one of them dropped (a new run).
    virtual void ApplyState(const State&) {}
    virtual void ClearStates() {}
    // The room's origin is `o` from now on: the machine moves its game over to it (at its own next safe place in a frame).
    virtual void Origin(const OriginEpoch& o) { (void)o; }
};

struct Stats { std::uint32_t events=0,digs=0,tables=0,asks=0,mismatches=0,hellos=0,joined=0,early=0,stale=0,dropped=0,states=0,reports=0,full=0,shifts=0;
    std::uint32_t otherData=0,repeatedOrigins=0,busy=0,abandoned=0;
};

// 16 KiB at most per continuation, including all guests. Start with an
// eight-packet burst for a small room, then share the budget each tick.
constexpr unsigned kReplayBurst=8,kReplayPerTick=16;
struct Replay {
    std::uint32_t total=0,first=0,last=0,stateHead=0,lastState=0;
    bool origin=false,table=true;
    unsigned busy=0;
};

class Room {
public:
    explicit Room(Env& env) : env_(env) {}
    const Edits& Table() const noexcept { return table_; }
    const std::map<std::uint32_t,State>& States() const noexcept { return states_; }
    // A block's state events in the room's order (a block laid again replays them).
    std::vector<const State*> StatesIn(const BlockKey& k) const {
        std::vector<const State*> out;
        const auto it=byBlock_.find(k);
        if(it==byBlock_.end())return out;
        for(std::uint32_t seq:it->second)out.push_back(&states_.at(seq));
        return out;
    }
    const RunKey& Key() const noexcept { return key_; }
    const OriginEpoch& Where() const noexcept { return where_; }
    const RunKey& Left() const noexcept { return runs_.Left(); }
    Stats& Counts() noexcept { return stats_; }
    // The mission's start: the host's next run (never 0, never its last), announced by the next HashRound (RoundDue); a
    // guest's table cleared, the run it took first since its last start refused from now on, its host asked (hello).
    void Start(std::uint32_t run) {
        RoomReset();
        started_=true;
        data_=env_.Data();
        helloPending_=false;roundDue_=false;
        where_=OriginEpoch{};   // the mission begins at its own origin (the game's side with it)
        Clear();
        runs_.Start(run,key_);
        key_={};
        if(env_.Host()) {
            key_=runs_.Hosting(data_);
            roundDue_=true;
            return;
        }
        helloPending_=true;
        Hello();
    }
    bool RoundDue() const noexcept { return roundDue_ && data_ && env_.Online() && env_.Host(); }
    std::size_t Pending() const noexcept {return replies_.size();}
    // A peer/role change cancels only in-flight transfers. Start and
    // BindData own removal of the actual terrain, states and origin.
    void RoomReset() {
        staged_.Clear();assembling_=false;answered_.clear();
        replies_.clear();cursor_=0;
        if(key_.run)roundDue_=true;
    }
    // Start and map preload can occur in either order. Bind to the final
    // data on the game thread. The loader never calls the transport.
    void RefreshData() noexcept {
        if(!started_)return;
        try {
            BindData();
            if(!data_)return;
            if(!env_.Host()) {Hello();return;}
            if(replies_.empty() || !env_.Online())return;
            unsigned budget=kReplayPerTick;
            // One stalled peer gets one try and cannot freeze the others.
            for(auto remaining=replies_.size();remaining && budget;--remaining) {
                auto it=replies_.upper_bound(cursor_);
                if(it==replies_.end())it=replies_.begin();
                cursor_=it->first;
                const unsigned portion=remaining==1 ? budget : std::min(4u,budget);
                budget-=Advance(it,portion);
            }
        } catch(...) {++stats_.busy;} // retry the same cursor on the next tick
    }
    // A dig made here. The host (offline too): numbered, applied, sent to every peer; its seq. A guest: asked of the host
    // (0; the host's event digs it here too); 0 too when the guest has no run of its host's yet.
    std::uint32_t Dig(std::uint8_t shape,double x,double z,double radius,double depth) {
        Event e;e.shape=shape;e.x=x;e.z=z;e.radius=radius;e.depth=depth;
        BindData();
        if(!data_)return 0;
        if(env_.Host())return HostDig(e);
        e.seq=1;
        if(!ValidEvent(e) || !env_.Online() || !key_.run)return 0;
        env_.SendHost(EncodeDig(Mine(),e));
        return 0;
    }
    // A block state event made here (a channel's; `data` at most kMostStateBytes). The host (offline too): numbered in the
    // digs' sequence, applied (Env::ApplyState), sent to every peer; its seq. A guest: reported to the host (0; the host's
    // state event applies it here too); 0 too when the guest has no run of its host's yet, or the event is not valid.
    std::uint32_t PostState(StateChannel channel,double x,double z,const void* data,std::size_t size) {
        State st;st.channel=static_cast<std::uint16_t>(channel);st.x=x;st.z=z;
        if(size>kMostStateBytes || (size && !data))return 0;
        if(size)st.data.assign(static_cast<const unsigned char*>(data),static_cast<const unsigned char*>(data)+size);
        if(!ValidState(st))return 0;
        BindData();
        if(!data_)return 0;
        if(env_.Host())return HostState(std::move(st));
        if(!env_.Online() || !key_.run)return 0;
        env_.SendHost(EncodeState(Mine(),st,Kind::report));
        return 0;
    }
    // The host (offline too) moves the room's origin: every peer told, a later one with the table. False: not the next one.
    bool Shift(const OriginEpoch& o) {
        if(!env_.Host())return false;
        BindData();
        if(!data_ || !o.epoch || o.epoch!=where_.epoch+1 || !ValidOrigin(o) || o.battleBlocks<where_.battleBlocks)return false;
        HostKey();
        where_=o;++stats_.shifts;
        env_.Origin(o);
        if(env_.Online())env_.Broadcast(EncodeShift(key_,o));
        return true;
    }
    // The host, every hash period: the table's count, head and hash to every peer; the answered asks forgotten.
    void HashRound() {
        answered_.clear();
        if(!env_.Host() || !env_.Online())return;
        BindData();
        if(!data_)return;
        roundDue_=false;
        HostKey();
        // A missed shift is not reflected in either edit hash. Repeat the
        // current epoch first, so even a silent unchanged map recovers it.
        if(where_.epoch)env_.Broadcast(EncodeShift(key_,where_));
        env_.Broadcast(HashMessage());
    }
    // The host: a peer that joined gets the whole table and its hash.
    void Joined(std::uint32_t peer) {
        if(!env_.Host() || !started_ || !peer)return;
        BindData();
        if(!data_)return;
        HostKey();
        answered_.erase(peer);
        SendTable(peer);
        ++stats_.joined;
    }
    void Receive(std::uint32_t peer,const void* bytes,std::size_t size) {
        Message m;
        if(!peer || !Decode(bytes,size,m)){++stats_.dropped;return;}
        // Check the world before switching runs, touching a pending
        // assembly or moving the origin. Old-map packets are harmless even
        // during a transition in which the new map has not been read yet.
        if(!m.key.data || m.key.data!=env_.Data()){++stats_.otherData;++stats_.dropped;return;}
        if(!started_){++stats_.early;return;}
        BindData();
        if(env_.Host()) {
            HostKey();
            switch(m.kind) {
            case Kind::hello:
                ++stats_.hellos;
                if(m.left && m.left==key_.run){++stats_.early;return;}   // it started first: the host's start sends the next run
                SendTable(peer);
                return;
            case Kind::ask:
                if(m.key!=key_){++stats_.dropped;return;}
                if(!answered_.insert(peer).second)return;   // once a hash round a peer
                ++stats_.asks;
                if(!replies_.count(peer))SendTable(peer);
                return;
            case Kind::dig:
                if(m.key!=key_){++stats_.dropped;return;}   // asked under another run of this host's, or over other ground (a place's data hash)
                if(HostDig(m.event))++stats_.digs;
                return;
            case Kind::report:
                if(m.key!=key_){++stats_.dropped;return;}
                if(HostState(std::move(m.state)))++stats_.reports;
                return;
            default:
                ++stats_.dropped;
                return;
            }
        }
        if(peer!=env_.HostPeer() || m.kind==Kind::dig || m.kind==Kind::hello || m.kind==Kind::ask || m.kind==Kind::report) {
            ++stats_.dropped;
            return;
        }
        if(m.key!=key_) {
            if(Left().run && m.key==Left()){++stats_.stale;return;}   // the run its last mission left: never again
            key_=m.key;
            staged_.Clear();assembling_=false;
            Clear();
            if(where_.epoch){where_=OriginEpoch{};env_.Origin(where_);}   // another run begins at its own origin
        }
        // A live event can beat the first successful hello. It carries
        // the run but not its prefix; only a table starts that replay.
        if(m.kind==Kind::table && !m.part.first)helloPending_=false;
        runs_.Accepted(m.key);
        switch(m.kind) {
        case Kind::event:
            if(states_.count(m.event.seq)){++stats_.dropped;break;}
            if(table_.Count()>=kMostEvents){++stats_.full;break;}
            if(table_.Apply(m.event)){env_.Apply(m.event);++stats_.events;}
            break;
        case Kind::table:
            TakePart(m.part);
            break;
        case Kind::state:
            TakeState(std::move(m.state));
            break;
        case Kind::shift:
            if(m.origin.epoch<=where_.epoch) {
                if(m.origin==where_)++stats_.repeatedOrigins;
                ++stats_.stale;break;
            }
            if(m.origin.battleBlocks<where_.battleBlocks){++stats_.dropped;break;}
            where_=m.origin;++stats_.shifts;
            env_.Origin(where_);
            break;
        case Kind::hash: {
            std::uint32_t count=0;
            const std::uint64_t h=HashUpTo(table_,m.head,&count);
            const StateSum st=SumStates(states_,m.stateHead);
            if(count==m.count && h==m.hash && st.count==m.stateCount && (!st.count || st.hash==m.stateHash))break;
            ++stats_.mismatches;
            env_.SendHost(EncodeAsk(key_));
            break;
        }
        default:
            break;
        }
    }
private:
    void Hello() {
        if(helloPending_ && data_ && env_.Online() && !env_.Host()) {
            const auto left=Left().data==data_ ? Left().run : 0u;
            if(env_.SendHost(EncodeStreamHello(RunKey{data_,1},left)))helloPending_=false;
        }
    }
    void BindData() {
        const auto data=env_.Data();
        if(data_==data)return;
        RoomReset();Clear();
        if(where_.epoch){where_={};env_.Origin(where_);}
        data_=data;runs_.ForgetMap();
        if(env_.Host()) {key_=runs_.Hosting(data_);roundDue_=true;}
        else {key_={};helloPending_=true;}
    }
    // What a guest asks for is asked over the ground it has itself: the host refuses it when that is not the room's.
    RunKey Mine() const { return RunKey{env_.Data(),key_.run}; }
    void HostKey() { if(env_.Host())key_=runs_.Hosting(data_,key_); }
    void Clear() {
        if(!states_.empty()){states_.clear();byBlock_.clear();env_.ClearStates();}
        if(!table_.Count())return;
        table_.Clear();
        env_.Replace(table_);
    }
    // The next seq of the room's one sequence (digs and state events).
    std::uint32_t NextSeq() const noexcept {
        const std::uint32_t st=states_.empty() ? 0u : states_.rbegin()->first;
        return std::max(table_.Head(),st)+1;
    }
    bool Keep(State&& st) {
        if(states_.count(st.seq))return false;
        const std::uint32_t seq=st.seq;
        const BlockKey k=st.Block();
        auto& at=states_.emplace(seq,std::move(st)).first->second;
        auto& list=byBlock_[k];
        list.insert(std::upper_bound(list.begin(),list.end(),seq),seq);
        env_.ApplyState(at);
        return true;
    }
    std::uint32_t HostState(State st) {
        HostKey();
        if(states_.size()>=kMostStates){++stats_.full;return 0;}
        st.seq=NextSeq();
        const std::uint32_t seq=st.seq;
        const Bytes b=EncodeState(key_,st);
        if(!Keep(std::move(st)))return 0;
        if(env_.Online())env_.Broadcast(b);
        return seq;
    }
    void TakeState(State&& st) {
        if(table_.Has(st.seq) || (assembling_ && staged_.Has(st.seq))){++stats_.dropped;return;}
        if(states_.size()>=kMostStates){++stats_.full;return;}
        if(Keep(std::move(st)))++stats_.states;
    }
    std::uint32_t HostDig(Event e) {
        HostKey();
        if(table_.Count()>=kMostEvents){++stats_.full;return 0;}
        e.seq=NextSeq();
        if(!table_.Apply(e))return 0;
        env_.Apply(e);
        if(env_.Online())env_.Broadcast(EncodeEvent(key_,e));
        return e.seq;
    }
    Bytes HashMessage() const {
        return EncodeHash(key_,static_cast<std::uint32_t>(table_.Count()),table_.Head(),
                          HashUpTo(table_,table_.Head()),SumStates(states_));
    }
    using Replies=std::map<std::uint32_t,Replay>;
    unsigned Advance(typename Replies::iterator it,unsigned budget) {
        auto& r=it->second;
        unsigned used=0;
        while(used<budget) {
            ++used;
            std::uint32_t last=r.last;
            const auto state=states_.upper_bound(r.lastState);
            const bool haveState=state!=states_.end() && state->first<=r.stateHead;
            Bytes packet;
            if(r.origin)packet=EncodeShift(key_,where_);
            else if(r.table)packet=EncodePart(key_,table_,r.total,r.first,r.last,last);
            else if(haveState)packet=EncodeState(key_,state->second);
            else packet=HashMessage();
            if(packet.empty() || !env_.Send(it->first,packet)) {
                ++stats_.busy;
                // A disconnected peer may never accept another message.
                // Its next join, hello or hash request can restart.
                if(++r.busy>=256){++stats_.abandoned;replies_.erase(it);}
                break;
            }
            r.busy=0;
            if(r.origin)r.origin=false;
            else if(r.table) {
                r.first+=std::min(static_cast<std::uint32_t>(kTableRows),r.total-r.first);
                r.last=last;
                r.table=r.first<r.total;
            } else if(haveState)r.lastState=state->first;
            else {replies_.erase(it);break;}
        }
        return used;
    }
    void SendTable(std::uint32_t peer) {
        Replay replay;
        replay.total=static_cast<std::uint32_t>(table_.Count());
        replay.stateHead=states_.empty() ? 0u : states_.rbegin()->first;
        replay.origin=where_.epoch!=0;
        auto it=replies_.insert_or_assign(peer,replay).first;
        Advance(it,kReplayBurst);
    }
    // Reliable parts are ordered on the terrain lane. Build the replacement
    // index incrementally. No partial table can replace the current terrain.
    void TakePart(const Part& p) {
        if(!p.first){staged_.Clear();total_=p.total;assembling_=true;}
        if(!assembling_ || p.total!=total_ || p.first!=staged_.Count()) {
            assembling_=false;staged_.Clear();++stats_.dropped;return;
        }
        for(const auto& e:p.events) {
            if(e.seq<=staged_.Head() || states_.count(e.seq) || !staged_.Apply(e)) {
                assembling_=false;staged_.Clear();++stats_.dropped;return;
            }
        }
        if(staged_.Count()<total_)return;
        assembling_=false;
        // Live updates may be interleaved with a large catch-up transfer.
        const auto& live=table_.All();
        for(auto it=live.upper_bound(staged_.Head());it!=live.end();++it)staged_.Apply(it->second);
        ++stats_.tables;
        if(staged_.Count()==table_.Count() && HashUpTo(staged_,staged_.Head())==HashUpTo(table_,table_.Head())) {
            staged_.Clear();return;
        }
        table_=std::move(staged_);
        env_.Replace(table_);
    }
    Env& env_;
    Edits table_;
    std::map<std::uint32_t,State> states_;
    std::map<BlockKey,std::vector<std::uint32_t>> byBlock_;
    RunKey key_{};
    td::MissionRuns runs_;
    OriginEpoch where_{};
    bool roundDue_=false,assembling_=false,started_=false,helloPending_=false;
    std::uint64_t data_=0;
    Edits staged_;
    std::uint32_t total_=0,cursor_=0;
    Replies replies_;
    std::set<std::uint32_t> answered_;
    Stats stats_;
};
}  // namespace crew::streamworld::net
