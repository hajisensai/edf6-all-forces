// Terrain destruction online, the pure part (src/terrain_destruct.cpp drives it in the game; tests/terrain_destruct_net_test.cpp
// runs a host and its guests offline). No game, no Windows, game thread only (every plugin_net callback is).
//
// The host alone turns blasts into dig events; a guest never digs from a blast of its own (each machine would dig its own
// craters, twice where both heard one), it applies the host's. An event is numbered per placed piece (its DESTRUCT
// instance): a piece's ground is f(the map's data, its events in their order), and the pieces do not touch each other.
// Everything rides one channel, magic TDIG version 10 (every message the 24-byte Head first); kinds 6..13 are the streamed
// ground's edit table (streamworld_net.h, routed there by sw::net::IsStreamKind):
//  - event (host -> all): one dig, as terraindig::Event (seq: the piece's running number);
//  - hashes (host -> all, right after its mission's start and then every ini TerrainDestructHashSeconds; to one guest
//    that says hello): the run (a round of no row when nothing is dug: a guest still learns the run is new) and each
//    dug piece's (instance, seq, DepthsHash);
//  - snapshot (host -> one): the removed layers and partial fracture of every touched voxel column at a seq;
//  - request (guest -> host): "my piece `instance` at seq hashes other than yours / lacks events up to yours": the host
//    answers with a snapshot;
//  - hello (guest -> host, the guest's mission start; + u32 the run it left, 0: none): the host sends it what a joining
//    peer gets and a hash round, unless the host is still in the run the guest left (the guest started first): then
//    nothing (the host's own mission start announces its next run to every guest).
// A peer that joins is sent, per dug piece, its events or its snapshot, whichever is fewer bytes (Joined).
// Head.data is the map's DESTRUCT hash and Head.run the host's mission (a new random one each mission start): a guest
// keeps what it is sent under (data, run) even before its own map is loaded, and starts over when either moves. At its
// own mission start a guest drops its ledger (every piece whole: a retry of the same map must not keep the last run's
// craters) and says hello, so whatever of the new run it heard while loading slower than the host is sent again.
// The run a guest left is the one it took first after its previous mission start (the host's run of that mission; a
// newer one heard while it loaded slower is not it), and from then on that run is refused: a guest that starts before
// its host would otherwise take the host's still running last run again (its events in flight, a hello answered, a
// join) and dig its craters back. Only a newer run is taken.
// The room protocol (mod_room.h) keeps builds with incompatible excavation rules out of the room.
#pragma once
#include "terrain_destruct_logic.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace terraindig::net {
constexpr std::uint32_t kMagic=0x47494454;   // 'TDIG'
constexpr std::uint32_t kVersion=10;  // 10: reusable openings (shape bit 8); 9: the streamed ground's edit table (kinds 6..13); 8: signed surface relief and collapsible mouths
constexpr std::size_t kMaxPayload=1024;      // plugin_net::kMaxPayload (EDF6COOP_EXTENSION_MAX_PAYLOAD)
enum class Kind : std::uint32_t { event=1, hashes=2, snapshot=3, request=4, hello=5 };
constexpr std::size_t kHead=24;              // magic, version, u64 data, u32 run, u32 kind
constexpr std::size_t kEventMessage=kHead+kEventBytes;
constexpr std::size_t kHashRow=16;           // u32 instance, u32 seq, u64 hash
constexpr std::size_t kHashRows=(kMaxPayload-kHead-4)/kHashRow;
constexpr std::size_t kSnapshotHead=kHead+20;   // + u32 instance, seq, total, first, count
constexpr std::size_t kSnapshotRow=8;           // u32 Key, u16 excavated layers, u8 fracture, u8 loose layers (intact ground: 0x80 | raised layers)
constexpr std::size_t kSnapshotRows=(kMaxPayload-kSnapshotHead)/kSnapshotRow;
constexpr std::size_t kRequestMessage=kHead+8;
constexpr std::size_t kHelloMessage=kHead+4;   // + u32 the run the guest left (0: none)
// The native height field stores its sample count in a signed 32-bit integer. Only received parts allocate memory.
constexpr std::uint32_t kMostSnapshotPoints=0x7fffffffu;
constexpr std::size_t kMinMessage=kHead,kMaxMessage=kMaxPayload;
static_assert(kEventMessage<=kMaxPayload && kHead+4+kHashRows*kHashRow<=kMaxPayload &&
              kSnapshotHead+kSnapshotRows*kSnapshotRow<=kMaxPayload,"TDIG messages fit one payload");

using Bytes=std::vector<unsigned char>;
struct RunKey { std::uint64_t data=0; std::uint32_t run=0; };
inline bool operator==(const RunKey& a,const RunKey& b) noexcept { return a.data==b.data && a.run==b.run; }
inline bool operator!=(const RunKey& a,const RunKey& b) noexcept { return !(a==b); }

// Both terrain owners use the same mission boundary. The local nonce
// is only a fallback until this mission has accepted a key for this map.
// A transport reset can invalidate peer indices without starting a mission.
class MissionRuns {
public:
    void Start(std::uint32_t proposed,RunKey previous) noexcept {
        if(played_.run)left_=played_;
        played_={};
        local_=proposed ? proposed : 1u;
        while(local_==previous.run || local_==left_.run)local_=local_==UINT32_MAX ? 1u : local_+1;
    }
    void ForgetMap() noexcept {played_={};}
    void Accepted(RunKey k) noexcept {
        // The host may start its next mission before this peer does.
        // Remember the first run played, not a later preload's packets.
        if(!played_.run || played_.data!=k.data)played_=k;
    }
    RunKey Hosting(std::uint64_t data,RunKey active={}) noexcept {
        played_=active.run && active.data==data ? active : RunKey{data,local_};
        return played_;
    }
    const RunKey& Left() const noexcept {return left_;}
private:
    std::uint32_t local_=1;
    RunKey played_{},left_{};
};

struct HashRow { std::uint32_t instance=0,seq=0; std::uint64_t hash=0; };
using SnapshotRow=std::pair<std::uint32_t,VoxelColumn>;
struct Part { std::uint32_t instance=0,seq=0,total=0,first=0; std::vector<SnapshotRow> rows; };
struct Message {
    Kind kind=Kind::event;
    RunKey key;
    Event event;
    std::vector<HashRow> hashes;
    Part part;
    std::uint32_t instance=0,seq=0;   // request
    std::uint32_t left=0;             // hello: the run the guest left (0: none)
};

namespace detail {
inline Bytes Head(const RunKey& k,Kind kind,std::size_t size) {
    Bytes b(size,0);
    const std::uint32_t v=kVersion,kd=static_cast<std::uint32_t>(kind);
    std::memcpy(b.data(),&kMagic,4);std::memcpy(b.data()+4,&v,4);std::memcpy(b.data()+8,&k.data,8);
    std::memcpy(b.data()+16,&k.run,4);std::memcpy(b.data()+20,&kd,4);
    return b;
}
inline void Put32(Bytes& b,std::size_t at,std::uint32_t v) noexcept { std::memcpy(b.data()+at,&v,4); }
inline std::uint32_t Get32(const unsigned char* p,std::size_t at) noexcept { std::uint32_t v;std::memcpy(&v,p+at,4);return v; }
inline bool GoodColumn(const VoxelColumn& c) noexcept {
    return (c.removed || c.fracture || c.raised) && c.raised<=4 && !(c.removed && c.raised) && c.fracture<256 && c.loose<=c.removed &&
           (c.removed<kColumnCapacity || !c.fracture);
}
}  // namespace detail

inline Bytes EncodeEvent(const RunKey& k,const Event& e) {
    Bytes b=detail::Head(k,Kind::event,kEventMessage);
    PutEvent(e,b.data()+kHead);
    return b;
}
// At least one message: a round of no row still carries the run.
inline std::vector<Bytes> EncodeHashes(const RunKey& k,const std::vector<HashRow>& rows) {
    std::vector<Bytes> out;
    if(rows.empty()) {
        Bytes b=detail::Head(k,Kind::hashes,kHead+4);
        detail::Put32(b,kHead,0);
        out.push_back(std::move(b));
        return out;
    }
    for(std::size_t at=0;at<rows.size();at+=kHashRows) {
        const std::size_t n=std::min(kHashRows,rows.size()-at);
        Bytes b=detail::Head(k,Kind::hashes,kHead+4+n*kHashRow);
        detail::Put32(b,kHead,static_cast<std::uint32_t>(n));
        for(std::size_t i=0;i<n;++i) {
            unsigned char* r=b.data()+kHead+4+i*kHashRow;
            std::memcpy(r,&rows[at+i].instance,4);std::memcpy(r+4,&rows[at+i].seq,4);std::memcpy(r+8,&rows[at+i].hash,8);
        }
        out.push_back(std::move(b));
    }
    return out;
}
// A piece's whole grid in Key order (an empty grid is one part of no rows: the piece whole).
inline std::vector<Bytes> EncodeSnapshot(const RunKey& k,std::uint32_t instance,std::uint32_t seq,const Depths& depths) {
    std::vector<SnapshotRow> v(depths.begin(),depths.end());
    std::sort(v.begin(),v.end(),[](const auto& a,const auto& b){ return a.first<b.first; });
    std::vector<Bytes> out;
    std::size_t at=0;
    do {
        const std::size_t n=std::min(kSnapshotRows,v.size()-at);
        Bytes b=detail::Head(k,Kind::snapshot,kSnapshotHead+n*kSnapshotRow);
        detail::Put32(b,kHead,instance);detail::Put32(b,kHead+4,seq);detail::Put32(b,kHead+8,static_cast<std::uint32_t>(v.size()));
        detail::Put32(b,kHead+12,static_cast<std::uint32_t>(at));detail::Put32(b,kHead+16,static_cast<std::uint32_t>(n));
        for(std::size_t i=0;i<n;++i) {
            unsigned char* r=b.data()+kSnapshotHead+i*kSnapshotRow;
            const auto& row=v[at+i];
            std::memcpy(r,&row.first,4);
            std::memcpy(r+4,&row.second.removed,2);
            r[6]=static_cast<unsigned char>(row.second.fracture);r[7]=row.second.SurfaceByte();
        }
        out.push_back(std::move(b));
        at+=n;
    } while(at<v.size());
    return out;
}
inline Bytes EncodeRequest(const RunKey& k,std::uint32_t instance,std::uint32_t seq) {
    Bytes b=detail::Head(k,Kind::request,kRequestMessage);
    detail::Put32(b,kHead,instance);detail::Put32(b,kHead+4,seq);
    return b;
}
inline Bytes EncodeHello(const RunKey& k,std::uint32_t left) {
    Bytes b=detail::Head(k,Kind::hello,kHelloMessage);
    detail::Put32(b,kHead,left);
    return b;
}
// Bytes a piece costs to send a joining peer each way (the payloads; one message an event, a part a snapshot's rows).
inline std::size_t EventsBytes(std::size_t events) noexcept { return events*kEventMessage; }
inline std::size_t SnapshotBytes(std::size_t points) noexcept {
    const std::size_t parts=points ? (points+kSnapshotRows-1)/kSnapshotRows : 1;
    return parts*kSnapshotHead+points*kSnapshotRow;
}

// Only complete TDIG messages of this version with valid fields are accepted (the streamed ground's kinds are not).
inline bool Decode(const void* bytes,std::size_t size,Message& m) {
    const auto* p=static_cast<const unsigned char*>(bytes);
    if(!p || size<kHead || size>kMaxPayload || detail::Get32(p,0)!=kMagic || detail::Get32(p,4)!=kVersion)return false;
    std::memcpy(&m.key.data,p+8,8);
    m.key.run=detail::Get32(p,16);
    const std::uint32_t kind=detail::Get32(p,20);
    if(!m.key.run)return false;
    switch(kind) {
    case static_cast<std::uint32_t>(Kind::event):
        m.kind=Kind::event;
        return size==kEventMessage && GetEvent(p+kHead,size-kHead,m.event);
    case static_cast<std::uint32_t>(Kind::hashes): {
        m.kind=Kind::hashes;
        if(size<kHead+4)return false;
        const std::uint32_t n=detail::Get32(p,kHead);
        if(n>kHashRows || size!=kHead+4+static_cast<std::size_t>(n)*kHashRow)return false;
        m.hashes.resize(n);
        for(std::uint32_t i=0;i<n;++i) {
            const unsigned char* r=p+kHead+4+static_cast<std::size_t>(i)*kHashRow;
            std::memcpy(&m.hashes[i].instance,r,4);std::memcpy(&m.hashes[i].seq,r+4,4);std::memcpy(&m.hashes[i].hash,r+8,8);
            if(!m.hashes[i].seq)return false;
        }
        return true;
    }
    case static_cast<std::uint32_t>(Kind::snapshot): {
        m.kind=Kind::snapshot;
        if(size<kSnapshotHead)return false;
        Part& t=m.part;
        t.instance=detail::Get32(p,kHead);t.seq=detail::Get32(p,kHead+4);t.total=detail::Get32(p,kHead+8);
        t.first=detail::Get32(p,kHead+12);
        const std::uint32_t n=detail::Get32(p,kHead+16);
        if(!t.seq || t.total>kMostSnapshotPoints || t.first%kSnapshotRows || t.first>t.total ||
           (t.total && t.first==t.total) || n!=std::min<std::size_t>(kSnapshotRows,t.total-t.first) ||
           size!=kSnapshotHead+static_cast<std::size_t>(n)*kSnapshotRow)return false;
        t.rows.resize(n);
        for(std::uint32_t i=0;i<n;++i) {
            const unsigned char* r=p+kSnapshotHead+static_cast<std::size_t>(i)*kSnapshotRow;
            auto& row=t.rows[i];
            row.second={}; // resize can retain the prior fragment at this index
            std::memcpy(&row.first,r,4);
            std::memcpy(&row.second.removed,r+4,2);
            row.second.fracture=r[6];
            if(!row.second.removed && r[7]) {
                if(r[7]<=0x80)return false;
                row.second.raised=r[7]&0x7f;
            } else row.second.loose=r[7];
            if(!detail::GoodColumn(row.second) || (i && t.rows[i-1].first>=row.first))return false;
        }
        return true;
    }
    case static_cast<std::uint32_t>(Kind::request):
        m.kind=Kind::request;
        if(size!=kRequestMessage)return false;
        m.instance=detail::Get32(p,kHead);m.seq=detail::Get32(p,kHead+4);
        return true;
    case static_cast<std::uint32_t>(Kind::hello):
        m.kind=Kind::hello;
        if(size!=kHelloMessage)return false;
        m.left=detail::Get32(p,kHead);
        return true;
    default:
        return false;
    }
}

// ---------------------------------------------------------------------------------------------------- the ledger
// What a placed piece of this machine has applied of the ledger: the ledger's epoch (another (data, run): the piece is
// put back whole first), the snapshot it was set from (gen, this machine's count; 0: none) and its last event.
struct Applied { std::uint32_t epoch=0,gen=0,seq=0; };

// Every piece's events of one (data, run), in each piece's order. The host appends; a guest takes the host's messages
// in any order (a later one waits for the ones before it, a repeat is dropped) and a snapshot, which stands for every
// event up to its seq.
class Ledger {
public:
    struct Log {
        std::uint32_t baseSeq=0,baseGen=0;   // the snapshot's (0: none)
        Depths base;
        std::vector<Event> events;           // seq baseSeq+1, +2, ... with no gap
        std::map<std::uint32_t,Event> waiting;
        std::uint32_t Head() const noexcept { return baseSeq+static_cast<std::uint32_t>(events.size()); }
    };
    const RunKey& Of() const noexcept { return key_; }
    std::uint32_t Epoch() const noexcept { return epoch_; }
    // Another (data, run): everything before it dropped, the epoch moved (each piece put back whole, then brought on).
    void Start(const RunKey& k) {
        if(k==key_)return;
        key_=k;logs_.clear();++epoch_;
    }
    // The room changed: what waited on a message of the old room's is dropped (the new host sends what it has).
    void ForgetWaiting() noexcept { for(auto& e:logs_)e.second.waiting.clear(); }
    const std::map<std::uint32_t,Log>& Logs() const noexcept { return logs_; }
    std::uint32_t Head(std::uint32_t instance) const noexcept {
        const auto it=logs_.find(instance);
        return it==logs_.end() ? 0u : it->second.Head();
    }
    // The host: the piece's next event (its seq Head + 1).
    void Append(const Event& e) {
        Log& l=logs_[e.instance];
        if(e.seq==l.Head()+1)l.events.push_back(e);
    }
    // A long firefight on the same ground needs only a sparse checkpoint and subsequent events. Amortize
    // copying a large field over enough new events; a cold piece keeps its cheaper event history.
    void Checkpoint(std::uint32_t instance,Applied& a,const Depths& depths) {
        constexpr std::size_t minEvents=256;
        if(a.epoch!=epoch_ || a.seq<minEvents)return;
        auto it=logs_.find(instance);
        if(it==logs_.end())return;
        Log& l=it->second;
        if(a.seq!=l.Head() || l.events.size()<std::max(minEvents,depths.size()/2))return;
        l.base=depths;
        l.baseSeq=a.seq;
        a.gen=l.baseGen=++gens_;
        std::vector<Event>{}.swap(l.events);
    }
    // A guest: false for a repeat (already in, or covered by a snapshot).
    bool Take(const Event& e) {
        Log& l=logs_[e.instance];
        if(e.seq<=l.Head() || l.waiting.count(e.seq))return false;
        l.waiting.emplace(e.seq,e);
        Drain(l);
        return true;
    }
    // A guest: the piece's grid at seq (the host's). One older than the snapshot held already is dropped (false).
    bool TakeSnapshot(std::uint32_t instance,std::uint32_t seq,Depths&& depths) {
        Log& l=logs_[instance];
        if(seq<l.baseSeq)return false;
        if(seq<l.Head())l.events.erase(l.events.begin(),l.events.begin()+(seq-l.baseSeq));
        else l.events.clear();
        for(auto it=l.waiting.begin();it!=l.waiting.end();)it=it->first<=seq ? l.waiting.erase(it) : std::next(it);
        l.baseSeq=seq;l.base=std::move(depths);l.baseGen=++gens_;
        Drain(l);
        return true;
    }
    // A placed piece brought to the ledger's head: set(depths) puts its whole grid (empty: whole again), apply(event)
    // digs one event. Anything of another epoch is put back whole first.
    template<class Set,class ApplyFn>
    void Bring(std::uint32_t instance,Applied& a,Set set,ApplyFn apply) const {
        if(a.epoch!=epoch_) {
            if(a.seq || a.gen)set(Depths{});
            a=Applied{epoch_,0,0};
        }
        const auto it=logs_.find(instance);
        if(it==logs_.end())return;
        const Log& l=it->second;
        if(l.baseGen && a.gen!=l.baseGen){set(l.base);a.gen=l.baseGen;a.seq=l.baseSeq;}
        // Called every frame, including after a long firefight. Visit only the unplayed suffix.
        while(a.seq<l.Head()) {
            const Event& e=l.events[a.seq-l.baseSeq];
            apply(e);
            a.seq=e.seq;
        }
    }
private:
    static void Drain(Log& l) {
        for(auto it=l.waiting.find(l.Head()+1);it!=l.waiting.end();it=l.waiting.find(l.Head()+1)) {
            l.events.push_back(it->second);
            l.waiting.erase(it);
        }
    }
    RunKey key_{};
    std::uint32_t epoch_=1,gens_=0;
    std::map<std::uint32_t,Log> logs_;
};

// A guest's snapshots in parts: one complete piece out.
class Assembler {
public:
    void Clear() noexcept { open_.clear(); }
    // True with `out` filled when this part completes its piece's snapshot.
    bool Take(const Part& p,Depths& out) {
        Open& o=open_[p.instance];
        if(p.seq<o.seq)return false;   // a late fragment must not discard a newer in-flight snapshot
        if(o.seq!=p.seq){o=Open{};o.seq=p.seq;o.total=p.total;}
        if(o.total!=p.total || !o.received.insert(p.first).second)return false;
        for(const SnapshotRow& row:p.rows) {
            if(!o.depths.emplace(row).second){open_.erase(p.instance);return false;}
        }
        if(o.depths.size()!=o.total)return false;
        out=std::move(o.depths);
        open_.erase(p.instance);
        return true;
    }
private:
    struct Open { std::uint32_t seq=0,total=0; std::set<std::uint32_t> received; Depths depths; };
    std::map<std::uint32_t,Open> open_;
};

// ---------------------------------------------------------------------------------------------------- one machine
// The machine's side of the room: what it sends and what it does with what it hears. The game (or a test) is its Env.
class Env {
public:
    virtual ~Env()=default;
    virtual bool Host() const=0;                 // this machine hosts (offline too: it digs its own)
    virtual std::uint32_t HostPeer() const=0;    // a guest's host (0: this machine hosts, or offline)
    virtual bool Online() const=0;               // a room to send to
    virtual std::uint64_t Data() const=0;        // the loaded map's DESTRUCT hash (0: none)
    virtual bool Send(std::uint32_t peer,const Bytes& b)=0;
    virtual void Broadcast(const Bytes& b)=0;
    virtual bool SendHost(const Bytes& b)=0;
    // The piece placed and dug here: what it applied and its grid's hash / its whole grid. False: not placed or not
    // usable here (nothing to compare, nothing to send).
    virtual bool Digest(std::uint32_t instance,Applied& a,std::uint64_t& hash)=0;
    virtual bool Snapshot(std::uint32_t instance,Applied& a,Depths& out)=0;
};

struct Stats { std::uint32_t events=0,snapshots=0,requests=0,mismatches=0,dropped=0,joinEvents=0,joinSnapshots=0,hellos=0,
                       behind=0,otherData=0,
                       early=0,   // the host: hellos of a guest that left the host's current run (not answered)
                       stale=0;   // a guest: the host's messages of the run it left (refused)
};

class Node {
public:
    explicit Node(Env& env) : env_(env) {}
    Ledger& Book() noexcept { return ledger_; }
    const Ledger& Book() const noexcept { return ledger_; }
    Stats& Counts() noexcept { return stats_; }
    // The mission's start: the host's next run (never 0, never its last), announced by the next HashRound (RoundDue). A
    // guest drops its ledger (its pieces whole: the next run starts from the map), refuses from now on the run it took
    // first since its last mission start (that mission's) and asks its host for the next run (hello).
    void Mission(std::uint32_t run) {
        assembler_.Clear();answered_.clear();
        loaded_=env_.Data();helloPending_=false;roundDue_=false;
        runs_.Start(run,ledger_.Of());
        if(env_.Host()) {
            ledger_.Start(runs_.Hosting(loaded_));
            roundDue_=true;
            return;
        }
        ledger_.Start(RunKey{});
        helloPending_=true;
        Hello();
    }
    // Preload and mission reset are independent. Receive can stage a
    // catch-up before the map is present. Keep that ledger only if the
    // loaded data agrees. Otherwise request the correct map once more.
    // Call outside the placement lock, on the transport's game thread.
    void RefreshData() noexcept {
        const std::uint64_t data=env_.Data();
        if(!data){loaded_=0;return;}
        if(loaded_!=data) {
            if(env_.Host()) {
                ledger_.Start(runs_.Hosting(data,ledger_.Of()));answered_.clear();roundDue_=true;
            } else if(ledger_.Of().data!=data) {
                ledger_.Start({});assembler_.Clear();runs_.ForgetMap();helloPending_=true;
            } else runs_.Accepted(ledger_.Of());
            loaded_=data;
        }
        if(helloPending_ && !env_.Host()) {
            try {Hello();} catch(...) {}  // leave it pending for a later tick
        }
    }
    // A guest: the run it refuses (the one its last mission left; run 0: none).
    const RunKey& Left() const noexcept { return runs_.Left(); }
    // Announce the run when the map and link are ready. A transport
    // reset drops partial transfers; only a mission or map change can
    // start a different ledger.
    bool RoundDue() const noexcept { return roundDue_ && loaded_ && env_.Online() && env_.Host(); }
    void RoomReset() {
        ledger_.ForgetWaiting();assembler_.Clear();answered_.clear();
        if(ledger_.Of().run)roundDue_=true;
    }

    // The host: the seq the piece's next event takes.
    std::uint32_t NextSeq(std::uint32_t instance) {
        return HostKey() ? ledger_.Head(instance)+1 : 0;
    }
    // Apply any accepted but unplayed checkpoint and events before the
    // first local crater. Advancing a.seq prematurely would skip them.
    template<class Set,class ApplyFn>
    bool HostDig(Event e,Applied& a,Set set,ApplyFn apply) {
        e.seq=NextSeq(e.instance);
        if(!e.seq)return false;
        ledger_.Bring(e.instance,a,set,apply);
        if(!apply(e))return false;
        ledger_.Append(e);
        a.seq=e.seq;
        if(env_.Online())env_.Broadcast(EncodeEvent(ledger_.Of(),e));
        return true;
    }
    // The host, every hash period: each dug piece's (seq, hash) to every peer; the answered requests forgotten.
    // The round goes out with no row too: it carries the run.
    std::size_t HashRound() {
        answered_.clear();
        if(!env_.Online() || !HostKey())return 0;
        roundDue_=false;
        const std::vector<HashRow> rows=Rows();
        for(const Bytes& b:EncodeHashes(ledger_.Of(),rows))env_.Broadcast(b);
        return rows.size();
    }
    // The host: a peer that joined gets every dug piece, each the cheaper way.
    void Joined(std::uint32_t peer) {
        if(!HostKey())return;
        for(const auto& e:ledger_.Logs()) {
            const Ledger::Log& log=e.second;
            if(!log.Head())continue;
            const std::size_t n=log.events.size();
            const std::size_t replayBytes=(log.baseSeq ? SnapshotBytes(log.base.size()) : 0)+EventsBytes(n);
            Applied a;Depths d;
            if(n && env_.Snapshot(e.first,a,d) && a.epoch==ledger_.Epoch() && a.seq==log.Head() &&
               SnapshotBytes(d.size())<replayBytes) {
                for(const Bytes& b:EncodeSnapshot(ledger_.Of(),e.first,a.seq,d))env_.Send(peer,b);
                ++stats_.joinSnapshots;
            } else {
                if(log.baseSeq) {
                    for(const Bytes& b:EncodeSnapshot(ledger_.Of(),e.first,log.baseSeq,log.base))env_.Send(peer,b);
                    ++stats_.joinSnapshots;
                }
                for(const Event& x:log.events)env_.Send(peer,EncodeEvent(ledger_.Of(),x));
                stats_.joinEvents+=static_cast<std::uint32_t>(n);
            }
        }
    }
    // Any machine: one TDIG message from `peer`. A guest takes its host's alone; the host, its guests' requests.
    void Receive(std::uint32_t peer,const void* bytes,std::size_t size) {
        Message m;
        if(!peer || !Decode(bytes,size,m)){++stats_.dropped;return;}
        const auto data=env_.Data();
        // The empty data id in a guest's hello means "still loading".
        // No other foreign map can replace the ledger or shift its epoch.
        if(data && data!=m.key.data && !(m.kind==Kind::hello && !m.key.data)) {
            ++stats_.otherData;return;
        }
        if(env_.Host()) {
            if(!data){++stats_.dropped;return;}
            if(m.kind==Kind::hello) {   // a guest's mission started: what a joining peer gets, then the run's round
                if(!HostKey()){++stats_.dropped;return;}
                ++stats_.hellos;
                // The guest started before this machine: it left the run still going here, which it refuses; the
                // host's own mission start sends it the next run (RoundDue's round, then the events).
                if(m.left && m.left==ledger_.Of().run){++stats_.early;return;}
                Joined(peer);
                for(const Bytes& b:EncodeHashes(ledger_.Of(),Rows()))env_.Send(peer,b);
                return;
            }
            if(m.kind!=Kind::request || m.key!=ledger_.Of()){++stats_.dropped;return;}
            if(!answered_.insert({peer,m.instance}).second)return;   // once a hash round a piece a peer
            Applied a;Depths d;
            if(!env_.Snapshot(m.instance,a,d) || a.epoch!=ledger_.Epoch() || !a.seq)return;
            for(const Bytes& b:EncodeSnapshot(ledger_.Of(),m.instance,a.seq,d))env_.Send(peer,b);
            ++stats_.requests;
            return;
        }
        if(peer!=env_.HostPeer() || m.kind==Kind::request || m.kind==Kind::hello){++stats_.dropped;return;}
        if(!data && ledger_.Of().data && m.key.data!=ledger_.Of().data) {
            ++stats_.otherData;return; // do not overwrite a staged preload
        }
        if(m.key!=ledger_.Of()) {
            if(Left().run && m.key==Left()){++stats_.stale;return;}   // the run its last mission left: never again
            ledger_.Start(m.key);assembler_.Clear();
        }
        runs_.Accepted(m.key);
        switch(m.kind) {
        case Kind::event:
            if(ledger_.Take(m.event))++stats_.events;
            break;
        case Kind::snapshot: {
            Depths d;
            if(assembler_.Take(m.part,d) && ledger_.TakeSnapshot(m.part.instance,m.part.seq,std::move(d)))++stats_.snapshots;
            break;
        }
        case Kind::hashes:
            // A piece whose events up to the host's seq are not all here (dropped with the last run while this machine
            // loaded slower, or lost): its grid asked for.
            for(const HashRow& r:m.hashes) {
                if(ledger_.Head(r.instance)>=r.seq)continue;
                ++stats_.behind;
                env_.SendHost(EncodeRequest(ledger_.Of(),r.instance,ledger_.Head(r.instance)));
            }
            if(m.key.data!=env_.Data())break;   // another map loaded here yet: nothing to compare
            for(const HashRow& r:m.hashes) {
                Applied a;std::uint64_t h=0;
                if(!env_.Digest(r.instance,a,h) || a.epoch!=ledger_.Epoch() || a.seq!=r.seq || h==r.hash)continue;
                ++stats_.mismatches;
                env_.SendHost(EncodeRequest(ledger_.Of(),r.instance,a.seq));
            }
            break;
        case Kind::request:
        case Kind::hello:
            break;
        }
    }
    // A placed piece brought to the ledger (a guest every frame; the host's own are there already). The ledger's data
    // must be the loaded map's.
    template<class Set,class ApplyFn>
    bool Bring(std::uint32_t instance,Applied& a,Set set,ApplyFn apply) const {
        const auto data=env_.Data();
        if(!data)return false; // no map can own a deferred grid yet
        if(ledger_.Of().data!=data && a.epoch==ledger_.Epoch())return false;
        if(ledger_.Of().data!=data) {
            if(a.seq || a.gen)set(Depths{});
            a=Applied{ledger_.Epoch(),0,0};
            return false;
        }
        ledger_.Bring(instance,a,set,apply);
        return true;
    }
private:
    void Hello() {
        if(helloPending_ && env_.Online()) {
            const auto left=!loaded_ || loaded_==Left().data ? Left().run : 0u;
            if(env_.SendHost(EncodeHello(RunKey{loaded_,1},left)))helloPending_=false;
        }
    }
    bool HostKey() {
        if(!env_.Host())return false;
        const auto data=env_.Data();
        if(!data)return false;  // never discard or advertise an unverified preload
        ledger_.Start(runs_.Hosting(data,ledger_.Of()));
        return true;
    }
    // The host's dug pieces at their head here: (instance, seq, hash).
    std::vector<HashRow> Rows() {
        std::vector<HashRow> rows;
        for(const auto& e:ledger_.Logs()) {
            Applied a;std::uint64_t h=0;
            if(e.second.Head() && env_.Digest(e.first,a,h) && a.epoch==ledger_.Epoch() && a.seq==e.second.Head())
                rows.push_back({e.first,a.seq,h});
        }
        return rows;
    }
    bool roundDue_=false,helloPending_=false;
    std::uint64_t loaded_=0;
    Env& env_;
    Ledger ledger_;
    Assembler assembler_;
    std::set<std::pair<std::uint32_t,std::uint32_t>> answered_;
    MissionRuns runs_;
    Stats stats_;
};
}  // namespace terraindig::net
