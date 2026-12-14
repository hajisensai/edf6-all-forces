// The streamed ground's edit table online, the pure part (src/streamworld.cpp drives it in the game; tests/streamworld_net_test.cpp
// runs a host and its guests offline). No game, no Windows, game thread only (every plugin_net callback is).
//
// The host numbers the room's digs: its table (streamworld_logic.h Edits, events keyed by world position, the blocks they
// touch derived from it) is the room's. Its messages ride the terrain destruction's channel (TDIG, terrain_destruct_net.h;
// its 24-byte Head first, version 9), kinds 6..11, routed here by IsStreamKind (terrain_destruct.cpp Receive):
//  - event (host -> all): one dig, its seq the host's;
//  - dig (guest -> host): a dig this guest made (the probe, a tool), not a blast's: blasts are heard on every machine and
//    the host digs them (a guest digging its own would dig each crater twice); the host numbers it, applies and broadcasts;
//  - table (host -> one): the whole table in parts of kTableRows events, to a peer that joins, says hello or asks;
//  - hash (host -> all: right after its mission's start, then every ini TerrainDestructHashSeconds): the table's count,
//    head (highest seq) and hash; a guest whose events up to that head hash otherwise asks for the table;
//  - hello (guest -> host, its mission's start; + u32 the run it left, 0: none): the table sent unless the host is still in
//    the run the guest left (it started first: the host's own start announces the next);
//  - ask (guest -> host): the table again (once a hash round a peer).
// Head.data is the loaded STREAM file's hash, Head.run the host's run (a new random one each mission start). A guest takes
// the host's messages under (data, run): a new run clears its table first; the run its last mission left is refused (the
// one it took first after its previous mission start), as TDIG's ledger (terrain_destruct_net.h) does.
#pragma once
#include "streamworld_logic.h"
#include "terrain_destruct_net.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <set>
#include <vector>

namespace crew::streamworld::net {
namespace td=terraindig::net;
using Bytes=td::Bytes;
using RunKey=td::RunKey;
enum class Kind : std::uint32_t { event=6, dig=7, table=8, hash=9, hello=10, ask=11 };
constexpr std::size_t kHead=td::kHead;
constexpr std::size_t kEventMessage=kHead+kEventBytes;
constexpr std::size_t kDigBytes=1+8*4;                 // shape u8, x z radius depth f64
constexpr std::size_t kDigMessage=kHead+kDigBytes;
constexpr std::size_t kTableHead=kHead+12;             // + u32 total, first, count
constexpr std::size_t kTableRows=(td::kMaxPayload-kTableHead)/kEventBytes;
constexpr std::size_t kHashMessage=kHead+16;           // + u32 count, u32 head, u64 hash
constexpr std::size_t kHelloMessage=kHead+4;           // + u32 the run the guest left
constexpr std::size_t kAskMessage=kHead;
constexpr std::uint32_t kMostEvents=1u<<20;            // a table past it is refused (37 MB of messages)
static_assert(kEventMessage<=td::kMaxPayload && kTableHead+kTableRows*kEventBytes<=td::kMaxPayload && kTableRows>0,
              "stream messages fit one payload");

struct Part { std::uint32_t total=0,first=0; std::vector<Event> events; };
struct Message {
    Kind kind=Kind::event;
    RunKey key;
    Event event;                // event; dig (seq 0)
    Part part;                  // table
    std::uint32_t count=0,head=0;
    std::uint64_t hash=0;       // hash
    std::uint32_t left=0;       // hello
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
}  // namespace detail

// A TDIG message of the streamed ground's (the channel's other kinds are terrain_destruct_net.h's).
inline bool IsStreamKind(const void* bytes,std::size_t size) noexcept {
    const auto* p=static_cast<const unsigned char*>(bytes);
    if(!p || size<kHead || detail::Get32(p)!=td::kMagic || detail::Get32(p+4)!=td::kVersion)return false;
    const std::uint32_t k=detail::Get32(p+20);
    return k>=static_cast<std::uint32_t>(Kind::event) && k<=static_cast<std::uint32_t>(Kind::ask);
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
// At least one message: an empty table is one part of no row.
inline std::vector<Bytes> EncodeTable(const RunKey& k,const Edits& t) {
    std::vector<Event> all;
    all.reserve(t.Count());
    for(const auto& kv:t.All())all.push_back(kv.second);
    std::vector<Bytes> out;
    const std::uint32_t total=static_cast<std::uint32_t>(all.size());
    std::size_t at=0;
    do {
        const std::size_t n=std::min(kTableRows,all.size()-at);
        Bytes b=detail::Head(k,Kind::table,kTableHead+n*kEventBytes);
        detail::Put32(b.data()+kHead,total);detail::Put32(b.data()+kHead+4,static_cast<std::uint32_t>(at));
        detail::Put32(b.data()+kHead+8,static_cast<std::uint32_t>(n));
        for(std::size_t i=0;i<n;++i)detail::PutEvent(b.data()+kTableHead+i*kEventBytes,all[at+i]);
        out.push_back(std::move(b));
        at+=n;
    } while(at<all.size());
    return out;
}
inline Bytes EncodeHash(const RunKey& k,std::uint32_t count,std::uint32_t head,std::uint64_t hash) {
    Bytes b=detail::Head(k,Kind::hash,kHashMessage);
    detail::Put32(b.data()+kHead,count);detail::Put32(b.data()+kHead+4,head);std::memcpy(b.data()+kHead+8,&hash,8);
    return b;
}
inline Bytes EncodeStreamHello(const RunKey& k,std::uint32_t left) {
    Bytes b=detail::Head(k,Kind::hello,kHelloMessage);
    detail::Put32(b.data()+kHead,left);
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
        return m.count<=kMostEvents && (m.count==0)==(m.head==0);
    case Kind::hello:
        if(size!=kHelloMessage)return false;
        m.left=detail::Get32(p+kHead);
        return true;
    case Kind::ask:
        return size==kAskMessage;
    }
    return false;
}

// The events of `t` up to seq `head`: their count and hash (what the host's hash message covers).
inline std::uint64_t HashUpTo(const Edits& t,std::uint32_t head,std::uint32_t* count=nullptr) {
    Edits sub;
    for(const auto& kv:t.All())if(kv.first<=head)sub.Apply(kv.second);
    if(count)*count=static_cast<std::uint32_t>(sub.Count());
    return sub.Hash();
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
};

struct Stats { std::uint32_t events=0,digs=0,tables=0,asks=0,mismatches=0,hellos=0,joined=0,early=0,stale=0,dropped=0; };

class Room {
public:
    explicit Room(Env& env) : env_(env) {}
    const Edits& Table() const noexcept { return table_; }
    const RunKey& Key() const noexcept { return key_; }
    const RunKey& Left() const noexcept { return left_; }
    Stats& Counts() noexcept { return stats_; }
    // The mission's start: the host's next run (never 0, never its last), announced by the next HashRound (RoundDue); a
    // guest's table cleared, the run it took first since its last start refused from now on, its host asked (hello).
    void Start(std::uint32_t run) {
        assembler_=Part{};assembling_=false;answered_.clear();
        Clear();
        if(env_.Host()) {
            const std::uint32_t last=key_.run;
            run_=run ? run : 1;
            if(run_==last)run_=run_+1 ? run_+1 : 1;
            key_=RunKey{env_.Data(),run_};
            roundDue_=true;
            return;
        }
        if(played_.run)left_=played_;
        played_=RunKey{};key_=RunKey{};
        if(env_.Online())env_.SendHost(EncodeStreamHello(RunKey{env_.Data(),1},left_.run));
    }
    bool RoundDue() const noexcept { return roundDue_ && env_.Host(); }
    void RoomReset() { assembler_=Part{};assembling_=false;answered_.clear(); }
    // A dig made here. The host (offline too): numbered, applied, sent to every peer; its seq. A guest: asked of the host
    // (0; the host's event digs it here too); 0 too when the guest has no run of its host's yet.
    std::uint32_t Dig(std::uint8_t shape,double x,double z,double radius,double depth) {
        Event e;e.shape=shape;e.x=x;e.z=z;e.radius=radius;e.depth=depth;
        if(env_.Host())return HostDig(e);
        e.seq=1;
        if(!ValidEvent(e) || !env_.Online() || !key_.run)return 0;
        env_.SendHost(EncodeDig(key_,e));
        return 0;
    }
    // The host, every hash period: the table's count, head and hash to every peer; the answered asks forgotten.
    void HashRound() {
        answered_.clear();
        if(!env_.Host() || !env_.Online())return;
        roundDue_=false;
        HostKey();
        env_.Broadcast(EncodeHash(key_,static_cast<std::uint32_t>(table_.Count()),table_.Head(),table_.Hash()));
    }
    // The host: a peer that joined gets the whole table and its hash.
    void Joined(std::uint32_t peer) {
        if(!env_.Host())return;
        HostKey();
        SendTable(peer);
        ++stats_.joined;
    }
    void Receive(std::uint32_t peer,const void* bytes,std::size_t size) {
        Message m;
        if(!peer || !Decode(bytes,size,m)){++stats_.dropped;return;}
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
                SendTable(peer);
                return;
            case Kind::dig:
                if(m.key.run!=key_.run){++stats_.dropped;return;}   // asked under another run of this host's
                if(HostDig(m.event))++stats_.digs;
                return;
            default:
                ++stats_.dropped;
                return;
            }
        }
        if(peer!=env_.HostPeer() || m.kind==Kind::dig || m.kind==Kind::hello || m.kind==Kind::ask){++stats_.dropped;return;}
        if(m.key!=key_) {
            if(left_.run && m.key==left_){++stats_.stale;return;}   // the run its last mission left: never again
            key_=m.key;
            assembler_=Part{};assembling_=false;
            Clear();
        }
        if(!played_.run)played_=m.key;
        switch(m.kind) {
        case Kind::event:
            if(table_.Apply(m.event)){env_.Apply(m.event);++stats_.events;}
            break;
        case Kind::table:
            TakePart(m.part);
            break;
        case Kind::hash: {
            if(m.key.data!=env_.Data())break;   // another stream loaded here yet: nothing to compare
            std::uint32_t count=0;
            const std::uint64_t h=HashUpTo(table_,m.head,&count);
            if(count==m.count && h==m.hash)break;
            ++stats_.mismatches;
            env_.SendHost(EncodeAsk(key_));
            break;
        }
        default:
            break;
        }
    }
private:
    void HostKey() { if(env_.Host())key_=RunKey{env_.Data(),run_}; }
    void Clear() {
        if(!table_.Count())return;
        table_.Clear();
        env_.Replace(table_);
    }
    std::uint32_t HostDig(Event e) {
        HostKey();
        e.seq=table_.Head()+1;
        if(!table_.Apply(e))return 0;
        env_.Apply(e);
        if(env_.Online())env_.Broadcast(EncodeEvent(key_,e));
        return e.seq;
    }
    void SendTable(std::uint32_t peer) {
        for(const Bytes& b:EncodeTable(key_,table_))env_.Send(peer,b);
        env_.Send(peer,EncodeHash(key_,static_cast<std::uint32_t>(table_.Count()),table_.Head(),table_.Hash()));
    }
    // A table's parts arrive in order (one peer's reliable stream); a part out of order drops the assembly (the next hash
    // round asks again). Complete: the table, with the events heard since past its head kept.
    void TakePart(const Part& p) {
        if(p.first==0){assembler_=Part{p.total,0,{}};assembling_=true;}
        if(!assembling_ || p.total!=assembler_.total || p.first!=assembler_.events.size()){assembling_=false;++stats_.dropped;return;}
        assembler_.events.insert(assembler_.events.end(),p.events.begin(),p.events.end());
        if(assembler_.events.size()<assembler_.total)return;
        assembling_=false;
        Edits next;
        for(const Event& e:assembler_.events)next.Apply(e);
        const std::uint32_t head=next.Head();
        for(const auto& kv:table_.All())if(kv.first>head)next.Apply(kv.second);
        ++stats_.tables;
        if(next.Count()==table_.Count() && next.Hash()==table_.Hash())return;
        table_=std::move(next);
        env_.Replace(table_);
    }
    Env& env_;
    Edits table_;
    RunKey key_{},played_{},left_{};
    std::uint32_t run_=1;
    bool roundDue_=false,assembling_=false;
    Part assembler_;
    std::set<std::uint32_t> answered_;
    Stats stats_;
};
}  // namespace crew::streamworld::net
