// Offline room of src/terrain_destruct_net.h: a host and its guests in one process, their messages through queues (the
// game's plugin_net is a peer index and a payload; nothing else of it matters here). Each machine's pieces dig with the
// real terraindig::Dig on a flat ground, so a guest that applies the host's events in the host's order ends with the
// host's grid bit for bit. Covered: the host's broadcast (and a guest's own order out of any arrival order), a joining
// guest's catch-up (events or grid, whichever is fewer bytes; before its map loads or its piece is placed), the hash
// round's repair of a guest that differs, a new mission's run, a restart of the same map (a guest whole again with
// nothing dug in the new run, a guest that loads slower than the host, a guest that lost events, a guest that starts
// before the host: the run it left refused, not dug back), the roles (a guest
// never takes a guest's message, the host answers a piece's request once a round) and the wire's refusals.
#include "terrain_destruct_net.h"
#include "terrain_placement.h"

#include <cstdio>
#include <deque>
#include <iterator>
#include <map>
#include <vector>

using namespace terraindig;
using namespace terraindig::net;

static int g_fail=0;
#define CHECK(c) do{ if(!(c)){ std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++g_fail; } }while(0)

namespace {
constexpr std::uint64_t kData=0x1234ABCD5678EF01ull;
const Grid kGrid{0.0f,0.0f,1.0f,1.0f,96,96};

struct Wire { std::uint32_t from,to; Bytes bytes; };
std::deque<Wire> wires;

struct Spot { bool placed=true; Depths depths; Applied applied; };

class Machine final : public Env {
public:
    Machine(std::uint32_t id,bool host) : id_(id),host_(host),node_(*this) {}
    std::uint32_t id_;
    bool host_;
    std::uint32_t hostPeer=1;
    std::vector<std::uint32_t> peers;   // who a broadcast reaches
    std::uint64_t data=kData;
    std::map<std::uint32_t,Spot> pieces;
    Node node_;

    bool Host() const override { return host_; }
    std::uint32_t HostPeer() const override { return host_ ? 0u : hostPeer; }
    bool Online() const override { return true; }
    std::uint64_t Data() const override { return data; }
    bool Send(std::uint32_t peer,const Bytes& b) override { wires.push_back({id_,peer,b});return true; }
    void Broadcast(const Bytes& b) override { for(std::uint32_t p:peers)wires.push_back({id_,p,b}); }
    bool SendHost(const Bytes& b) override { wires.push_back({id_,hostPeer,b});return true; }
    bool Digest(std::uint32_t instance,Applied& a,std::uint64_t& hash) override {
        const auto it=pieces.find(instance);
        if(it==pieces.end() || !it->second.placed)return false;
        a=it->second.applied;hash=DepthsHash(it->second.depths);
        return true;
    }
    bool Snapshot(std::uint32_t instance,Applied& a,Depths& out) override {
        const auto it=pieces.find(instance);
        if(it==pieces.end() || !it->second.placed)return false;
        a=it->second.applied;out=it->second.depths;
        return true;
    }
    // The game's Apply: the real crater math on a flat ground (the event's centre in the piece's model space here).
    static bool Dig1(Spot& p,const Event& e) {
        const Blast b{{e.centre[0],e.centre[1],e.centre[2]},e.radius,e.damage};
        const Changed c=terraindig::Dig(p.depths,kGrid,b,e.depth,[](float,float,float* y){*y=0.0f;return true;},
                                        [](float,float){return false;});
        return c.points>0;
    }
    // The host's blast on one piece: numbered, applied, sent.
    bool Boom(std::uint32_t instance,float x,float z,float radius,float depth) {
        Spot& p=pieces[instance];
        const Event e{node_.NextSeq(instance),instance,{x,0.0f,z},radius,1000.0f,depth};
        if(!Dig1(p,e))return false;
        node_.Dug(e,p.applied);
        return true;
    }
    // The tick: every placed piece brought to the ledger.
    void Tick() {
        node_.RefreshData();
        for(auto& e:pieces) {
            Spot& p=e.second;
            if(!p.placed)continue;
            node_.Bring(e.first,p.applied,[&p](const Depths& d){ p.depths=d; },[&p](const Event& x){ Dig1(p,x); });
            node_.Book().Checkpoint(e.first,p.applied,p.depths);
        }
    }
    std::uint64_t Hash(std::uint32_t instance) { return DepthsHash(pieces[instance].depths); }
};

std::vector<Machine*> room;
Machine* ById(std::uint32_t id) { for(Machine* m:room)if(m->id_==id)return m; return nullptr; }
// Every queued message delivered (and whatever they make sent), each machine ticked between.
std::size_t Pump(std::size_t most=100000) {
    std::size_t n=0;
    while(!wires.empty() && n<most) {
        Wire w=wires.front();wires.pop_front();
        if(Machine* m=ById(w.to))m->node_.Receive(w.from,w.bytes.data(),w.bytes.size());
        ++n;
    }
    for(Machine* m:room)m->Tick();
    return n;
}
void Setup(std::vector<Machine*> machines) {
    room=machines;wires.clear();
    for(Machine* m:room) {
        m->peers.clear();
        for(std::uint32_t i=0;i<3;++i)m->pieces[i];   // the map's pieces, placed
        for(Machine* o:room)if(o!=m && (m->host_ || o->host_))m->peers.push_back(o->id_);
        m->node_.Mission(m->host_ ? 0x5151u : 0x9999u);
    }
}
}  // namespace

static void TestWire() {
    const RunKey k{kData,7};
    const Event e{3,2,{1,2,3},4,500,0.25f};
    Message m;
    Bytes b=EncodeEvent(k,e);
    CHECK(b.size()==kEventMessage && Decode(b.data(),b.size(),m) && m.kind==Kind::event && m.key==k && m.event.seq==3 &&
          m.event.instance==2 && m.event.depth==0.25f);
    CHECK(!Decode(b.data(),b.size()-1,m));
    {Bytes c=b;c[4]=2;CHECK(!Decode(c.data(),c.size(),m));}            // TDIG v2
    {Bytes c=b;c[4]=3;CHECK(!Decode(c.data(),c.size(),m));}            // TDIG v3 (its hello had no run left)
    {Bytes c=b;c[4]=4;CHECK(!Decode(c.data(),c.size(),m));}            // TDIG v4 exchanged continuous depths
    {Bytes c=b;c[4]=5;CHECK(!Decode(c.data(),c.size(),m));}            // v5 could dig across a protected edge
    {Bytes c=b;std::memset(c.data()+16,0,4);CHECK(!Decode(c.data(),c.size(),m));}   // no run
    {Bytes c=b;c[20]=9;CHECK(!Decode(c.data(),c.size(),m));}           // no such kind
    {Bytes c=b;c[4]=6;CHECK(!Decode(c.data(),c.size(),m));}
    Event mouth=e;mouth.damage=0;mouth.opening=true;
    const auto packet=EncodeEvent(k,mouth);
    CHECK(Decode(packet.data(),packet.size(),m) && m.event.opening);
    {Bytes c=packet;c[4]=9;CHECK(!Decode(c.data(),c.size(),m));}
    for(bool paving:{false,true}) {
        Event reused=mouth;reused.reuse=true;reused.paving=paving;
        const auto bytes=EncodeEvent(k,reused);
        CHECK(bytes.back()==(paving ? 13 : 9));
        CHECK(Decode(bytes.data(),bytes.size(),m) && m.event.opening && m.event.reuse &&
              !m.event.ridge && m.event.paving==paving);
    }
    for(int shape:{8,10,11,16}) {
        Bytes bad=packet;bad.back()=static_cast<unsigned char>(shape);
        CHECK(!Decode(bad.data(),bad.size(),m));
    }
    Event deeper=e;deeper.depth=16;deeper.radius=100;
    Bytes valid=EncodeEvent(k,deeper);
    CHECK(Decode(valid.data(),valid.size(),m));
    deeper.depth=201;
    Bytes invalid=EncodeEvent(k,deeper);
    CHECK(!Decode(invalid.data(),invalid.size(),m));
    // hashes: split at kHashRows
    std::vector<HashRow> rows;
    for(std::uint32_t i=0;i<kHashRows+5;++i)rows.push_back({i,i+1,0xABCDull*i});
    const std::vector<Bytes> hs=EncodeHashes(k,rows);
    CHECK(hs.size()==2);
    CHECK(Decode(hs[1].data(),hs[1].size(),m) && m.kind==Kind::hashes && m.hashes.size()==5 && m.hashes[4].instance==kHashRows+4);
    for(const Bytes& x:hs)CHECK(x.size()<=kMaxPayload);
    // a round of no row: one message, the run alone
    const std::vector<Bytes> empty=EncodeHashes(k,{});
    CHECK(empty.size()==1 && Decode(empty[0].data(),empty[0].size(),m) && m.kind==Kind::hashes && m.hashes.empty() && m.key==k);
    {Bytes c=empty[0];c.resize(c.size()+kHashRow);CHECK(!Decode(c.data(),c.size(),m));}   // a row the count does not hold
    const Bytes hello=EncodeHello(k,0x4545u);
    CHECK(hello.size()==kHelloMessage && Decode(hello.data(),hello.size(),m) && m.kind==Kind::hello && m.left==0x4545u);
    {Bytes c=hello;c.push_back(0);CHECK(!Decode(c.data(),c.size(),m));}
    {Bytes c=hello;c.resize(kHead);CHECK(!Decode(c.data(),c.size(),m));}   // a v3 hello's size
    // A sparse snapshot retains damage to the first layer, deep excavations and damage to their next layer.
    Depths d;
    for(std::uint32_t i=0;i<300;++i)
        d[i]={static_cast<std::uint16_t>(i%kColumnCapacity),static_cast<std::uint16_t>(i%255+1)};
    d[299]={kColumnCapacity,0};
    d[298].loose=12;
    d[175]={0,0,0,3};
    Event ridge=mouth;ridge.opening=false;ridge.ridge=true;ridge.depth=.5f;ridge.paving=true;
    const auto track=EncodeEvent(k,ridge);
    CHECK(Decode(track.data(),track.size(),m) && m.event.ridge && m.event.paving && !m.event.opening);
    auto invalidKind=track;invalidKind.back()=3;
    CHECK(!Decode(invalidKind.data(),invalidKind.size(),m));
    invalidKind.back()=4;
    CHECK(!Decode(invalidKind.data(),invalidKind.size(),m));
    const std::vector<Bytes> parts=EncodeSnapshot(k,4,9,d);
    CHECK(parts.size()==(300+kSnapshotRows-1)/kSnapshotRows);
    CHECK(Decode(parts[0].data(),parts[0].size(),m) && m.kind==Kind::snapshot && m.part.total==300 && m.part.rows.size()==kSnapshotRows);
    for(const VoxelColumn bad:std::vector<VoxelColumn>{{0,0},{kColumnCapacity,1},{0,256}}) {
        Bytes c=parts[0];
        std::memcpy(c.data()+kSnapshotHead+4,&bad.removed,2);
        std::memcpy(c.data()+kSnapshotHead+6,&bad.fracture,2);
        CHECK(!Decode(c.data(),c.size(),m));
    }
    Assembler assembly;
    Depths restored;
    for(auto it=parts.rbegin();it!=parts.rend();++it) {
        CHECK(it->size()<=kMaxPayload && Decode(it->data(),it->size(),m));
        const bool last=std::next(it)==parts.rend();
        CHECK(assembly.Take(m.part,restored)==last);
        if(!last) {
            CHECK(!assembly.Take(m.part,restored));   // duplicate and stale fragments can arrive between current parts
            --m.part.seq;
            CHECK(!assembly.Take(m.part,restored));
        }
    }
    CHECK(restored==d);
    // Large native fields can exceed 1024 x 1024 columns. One part costs only the received rows.
    Bytes large=parts.front();
    terraindig::net::detail::Put32(large,kHead+8,(1u<<20)+1);
    CHECK(Decode(large.data(),large.size(),m) && !assembly.Take(m.part,restored));
    assembly.Clear();
    const std::vector<Bytes> none=EncodeSnapshot(k,4,9,Depths{});
    CHECK(none.size()==1 && Decode(none[0].data(),none[0].size(),m) && m.part.total==0 && m.part.rows.empty());
    Bytes r=EncodeRequest(k,4,9);
    CHECK(Decode(r.data(),r.size(),m) && m.kind==Kind::request && m.instance==4 && m.seq==9);
    // the join's choice
    CHECK(SnapshotBytes(0)==kSnapshotHead && SnapshotBytes(kSnapshotRows+1)==2*kSnapshotHead+(kSnapshotRows+1)*kSnapshotRow);
    CHECK(EventsBytes(3)==3*kEventMessage);
}

static void TestLedger() {
    Ledger l;
    l.Start(RunKey{kData,1});
    Event e1{1,0,{10,0,10},4,1000,0.3f},e2{2,0,{12,0,10},4,1000,0.3f},e3{3,0,{14,0,10},4,1000,0.3f};
    CHECK(l.Take(e3) && l.Head(0)==0);
    CHECK(l.Take(e1) && l.Head(0)==1);
    CHECK(!l.Take(e1) && !l.Take(e3));
    CHECK(l.Take(e2) && l.Head(0)==3);
    // a snapshot inside the events: the ones after it kept
    Depths s;s[Key(10,10)]={2,13};
    CHECK(l.TakeSnapshot(0,2,Depths(s)) && l.Head(0)==3 && l.Logs().at(0).events.size()==1 && l.Logs().at(0).events[0].seq==3);
    CHECK(!l.TakeSnapshot(0,1,Depths{}));   // older than the one held
    // Bring: set the snapshot, then event 3
    Applied a;int sets=0,applies=0;
    l.Bring(0,a,[&](const Depths& d){ ++sets;CHECK(d.size()==1); },[&](const Event& x){ ++applies;CHECK(x.seq==3); });
    CHECK(sets==1 && applies==1 && a.seq==3);
    l.Bring(0,a,[&](const Depths&){ ++sets; },[&](const Event&){ ++applies; });
    CHECK(sets==1 && applies==1);
    // another run: the piece whole first
    l.Start(RunKey{kData,2});
    Depths got{{1,{4,0}}};
    l.Bring(0,a,[&](const Depths& d){ got=d; },[&](const Event&){ ++applies; });
    CHECK(got.empty() && a.seq==0 && a.epoch==l.Epoch());
}

static void TestExpandedMapLedger() {
    Machine host(1,true),early(2,false),late(3,false);
    Setup({&host,&early});
    const auto route=Targets(true,true,true,true,false);
    CHECK(route.placed && route.streamed);
    PlacementFrame frame;
    const float off[]={-1024,0,4096},back[]={1024,0,-4096};
    frame.MoveOrigin(off);
    // A charge on the placed side of a seam. This message can arrive
    // either before or after the stream's origin change reaches a peer.
    float point[]={-1003,0,4138};
    frame.ToRoom(point,point);
    CHECK(host.Boom(0,point[0],point[2],8,.6f));
    Pump();
    CHECK(host.Hash(0)==early.Hash(0) && DepthOf(early.pieces[0].depths,21,42)>0.f);
    room.push_back(&late);host.peers.push_back(late.id_);late.peers={host.id_};
    late.node_.Mission(0x8888u);
    host.node_.Joined(late.id_);
    Pump();
    CHECK(late.pieces.empty()); // not attached yet, delivery is held by the ledger
    Spot& piece=late.pieces[0];piece.placed=true;
    // The remote block has arrived but the native field is still parked:
    // neither a checkpoint nor a replayed event can change its mesh yet.
    late.node_.Bring(0,piece.applied,[](const Depths&){},[](const Event&){});
    CHECK(piece.applied.seq==1 && piece.depths.empty());
    piece.applied={}; // the field moves back into the live physics window
    late.Tick();
    CHECK(host.Hash(0)==late.Hash(0) && late.pieces[0].applied.seq==1);
    frame.MoveOrigin(back);
    CHECK(frame.AtHome() && host.Boom(0,21.f,42.f,8,.6f));
    Pump();
    CHECK(host.Hash(0)==early.Hash(0) && host.Hash(0)==late.Hash(0));
    CHECK(early.pieces[0].applied.seq==2 && late.pieces[0].applied.seq==2);
}
static void TestBroadcast() {
    Machine host(1,true),a(2,false),b(3,false);
    Setup({&host,&a,&b});
    CHECK(host.Boom(0,20,20,8,0.6f));
    CHECK(host.Boom(0,24,22,6,0.5f));
    CHECK(host.Boom(1,50,50,10,0.8f));
    Pump();
    for(Machine* g:{&a,&b}) {
        CHECK(g->Hash(0)==host.Hash(0) && !host.pieces[0].depths.empty());
        CHECK(g->Hash(1)==host.Hash(1));
        CHECK(g->pieces[0].applied.seq==2 && g->pieces[1].applied.seq==1);
    }
    // a guest's arrival order does not matter: events of piece 0 delivered last-first
    CHECK(host.Boom(0,30,30,5,0.4f));
    CHECK(host.Boom(0,31,30,5,0.4f));
    std::deque<Wire> forA,rest;
    for(const Wire& w:wires)(w.to==a.id_ ? forA : rest).push_back(w);
    wires.clear();
    for(auto it=forA.rbegin();it!=forA.rend();++it)wires.push_back(*it);
    for(const Wire& w:rest)wires.push_back(w);
    Pump();
    CHECK(a.Hash(0)==host.Hash(0) && b.Hash(0)==host.Hash(0) && a.pieces[0].applied.seq==4);
    // a guest's own message to a guest is dropped; a guest never digs on its own
    const std::uint32_t dropped=b.node_.Counts().dropped;
    wires.push_back({a.id_,b.id_,EncodeEvent(host.node_.Book().Of(),Event{5,0,{60,0,60},5,1000,0.4f})});
    Pump();
    CHECK(b.node_.Counts().dropped==dropped+1 && b.Hash(0)==host.Hash(0));
}

static void TestIncrementalDigest() {
    Depths columns;
    std::uint64_t cached=0;
    const auto ground=[](float,float,float* y){*y=0.0f;return true;};
    const auto keep=[](float,float){return false;};
    for(int k=0;k<320;++k) {
        const float x=20.0f+static_cast<float>(k%5);
        const Blast blast{{x,-DepthOf(columns,static_cast<int>(x),28),28},8,1000};
        const Changed change=Dig(columns,kGrid,blast,0.12f,ground,keep);
        cached^=change.digestDelta;
        CHECK(cached==DepthsHash(columns));
    }
    const Depths a{{1,{2,3}},{6,{3,4}}},b{{6,{2,3}},{1,{3,4}}};
    CHECK(DepthsHash(a)!=DepthsHash(b));
}

static void TestJoin() {
    Machine host(1,true),a(2,false);
    Setup({&host,&a});
    Pump();   // a's hello answered while nothing is dug: no join sent
    CHECK(host.node_.Counts().hellos==1 && host.node_.Counts().joinEvents==0 && host.node_.Counts().joinSnapshots==0);
    // piece 0: many small blasts on the same spot (its grid is cheaper); piece 1: one wide blast (its event is)
    for(int k=0;k<40;++k)CHECK(host.Boom(0,40.0f+0.05f*static_cast<float>(k),40,3,0.02f));
    CHECK(host.Boom(1,48,48,30,0.9f));
    Pump();
    CHECK(a.Hash(0)==host.Hash(0) && a.Hash(1)==host.Hash(1));
    // b joins now: its map not loaded yet and piece 1 not placed yet
    Machine b(3,false);
    b.data=0;
    b.pieces[0].placed=true;b.pieces[1].placed=false;
    room.push_back(&b);host.peers.push_back(b.id_);b.peers={host.id_};
    b.node_.Mission(0x7777u);
    host.node_.Joined(b.id_);
    CHECK(host.node_.Counts().joinSnapshots==1 && host.node_.Counts().joinEvents==1);
    Pump();
    CHECK(b.pieces[0].depths.empty());   // another map here: nothing applied
    b.data=kData;                        // its map loaded
    Pump();
    CHECK(b.Hash(0)==host.Hash(0) && b.pieces[0].applied.seq==40);
    CHECK(b.pieces[1].depths.empty());
    b.pieces[1].placed=true;             // its piece placed
    Pump();
    CHECK(b.Hash(1)==host.Hash(1) && b.pieces[1].applied.seq==1);
    // after the join, the next event reaches b on top of the grid
    CHECK(host.Boom(0,44,40,4,0.3f));
    Pump();
    CHECK(b.Hash(0)==host.Hash(0) && a.Hash(0)==host.Hash(0) && b.pieces[0].applied.seq==41);
}

static void TestWorldSwitch() {
    Machine host(1,true),guest(2,false);
    Setup({&host,&guest});
    Pump();
    CHECK(host.Boom(0,30,30,6,.45f));Pump();
    CHECK(host.Hash(0)==guest.Hash(0));
    const auto initial=host.node_.Book().Of();
    const auto epoch=guest.node_.Book().Epoch();
    const RunKey wrong{initial.data+7,initial.run+1};
    const auto event=EncodeEvent(wrong,Event{1,0,{48,0,48},6,1000,.45f});
    const auto snapshot=EncodeSnapshot(wrong,0,8,host.pieces[0].depths);
    const auto hashes=EncodeHashes(wrong,{{0,5,123}});
    const auto oldErrors=guest.node_.Counts().otherData;
    host.Send(2,event);
    for(const auto& packet:snapshot)host.Send(2,packet);
    host.Send(2,hashes[0]);
    Pump();
    CHECK(guest.node_.Counts().otherData==oldErrors+2+snapshot.size() && wires.empty());
    CHECK(guest.node_.Book().Epoch()==epoch && guest.node_.Book().Of()==initial &&
          guest.Hash(0)==host.Hash(0) && guest.pieces[0].applied.seq==1);
    // A pending map load can receive a snapshot even before it knows its
    // own data. Other maps cannot overwrite it. A compatible load keeps it.
    Machine waiting(3,false);waiting.data=0;
    waiting.pieces[0];room.push_back(&waiting);
    waiting.node_.Mission(0);
    host.node_.Joined(3);
    Pump();
    CHECK(waiting.node_.Book().Head(0)==1 && waiting.pieces[0].depths.empty());
    host.Send(3,event);Pump();
    CHECK(waiting.node_.Book().Of()==initial && waiting.node_.Counts().otherData==1);
    waiting.data=initial.data;Pump();
    CHECK(waiting.Hash(0)==host.Hash(0));
    // The host changes maps first. Guests still loading the old layout
    // drop those messages, then ask again on the first tick of the new map.
    host.data=wrong.data;host.pieces[0]=Spot{};host.node_.Mission(123456);
    guest.node_.Mission(0);waiting.node_.Mission(0);
    host.node_.HashRound();CHECK(host.Boom(0,54,54,6,.4f));Pump();
    CHECK(guest.node_.Book().Of().run==0 && guest.pieces[0].depths.empty());
    CHECK(host.node_.Counts().otherData>=2);
    guest.data=waiting.data=wrong.data;
    Pump(); // requests sent outside the placement lock
    CHECK(!wires.empty());
    Pump();
    CHECK(guest.node_.Book().Of()==host.node_.Book().Of() && waiting.node_.Book().Of()==guest.node_.Book().Of());
    CHECK(guest.Hash(0)==host.Hash(0) && waiting.Hash(0)==host.Hash(0) && wires.empty());
    // No repeated requests. Switching back does not replay the old ledger.
    const auto hellos=host.node_.Counts().hellos;
    for(int i=0;i<20;++i)Pump();
    CHECK(hellos==host.node_.Counts().hellos);
    host.data=initial.data;host.pieces[0]=Spot{};
    guest.data=initial.data;guest.pieces[0]=Spot{};
    host.Tick();guest.Tick();Pump();
    CHECK(guest.node_.Book().Of()==host.node_.Book().Of() && !guest.node_.Book().Head(0));
    CHECK(guest.pieces[0].depths.empty() && wires.empty());
}

static void TestRepair() {
    Machine host(1,true),a(2,false),b(3,false);
    Setup({&host,&a,&b});
    for(int k=0;k<6;++k)CHECK(host.Boom(2,10.0f+6.0f*static_cast<float>(k),30,12,0.7f));   // > kSnapshotRows points
    Pump();
    CHECK(host.pieces[2].depths.size()>kSnapshotRows);
    CHECK(a.Hash(2)==host.Hash(2));
    // a's grid goes astray (a refused rebuild, a missed write: anything)
    // Even if the visible surface is identical, a disagreement in the next layer's fracture needs repair.
    auto& damaged=a.pieces[2].depths[Key(10,30)];
    CHECK(damaged.removed<kColumnCapacity);
    damaged.fracture^=1;
    CHECK(a.Hash(2)!=host.Hash(2));
    CHECK(host.node_.HashRound()==1);
    // the snapshot's parts reach a out of order
    std::size_t n=Pump(2);   // the two hash broadcasts
    CHECK(n==2 && a.node_.Counts().mismatches==1 && b.node_.Counts().mismatches==0);
    Pump(1);                 // a's request
    CHECK(host.node_.Counts().requests==1);
    std::vector<Wire> parts(wires.begin(),wires.end());
    CHECK(parts.size()>1);
    wires.clear();
    for(auto it=parts.rbegin();it!=parts.rend();++it)wires.push_back(*it);
    Pump();
    CHECK(a.node_.Counts().snapshots==1 && a.Hash(2)==host.Hash(2) && b.Hash(2)==host.Hash(2));
    // a second request in the same round is not answered again; the next round finds nothing to repair
    a.SendHost(EncodeRequest(host.node_.Book().Of(),2,6));
    Pump();
    CHECK(host.node_.Counts().requests==1);
    host.node_.HashRound();
    Pump();
    CHECK(a.node_.Counts().mismatches==1 && b.node_.Counts().mismatches==0 && wires.empty());
    // and events go on after the repair
    CHECK(host.Boom(2,15,35,6,0.4f));
    Pump();
    CHECK(a.Hash(2)==host.Hash(2) && a.pieces[2].applied.seq==7);
}

static void TestCheckpoints() {
    Machine host(1,true),a(2,false),joiner(3,false);
    Setup({&host,&a});
    Pump();
    // Work at ten patches repeatedly; the number of touched columns stays small even after 256 successful hits.
    for(int k=0;k<256;++k)CHECK(host.Boom(0,8.0f+6.0f*(k%10),20,2,0.02f));
    Pump();
    const auto& hostLog=host.node_.Book().Logs().at(0);
    CHECK(hostLog.baseSeq==256 && hostLog.events.empty() && hostLog.base==host.pieces[0].depths);
    CHECK(a.node_.Book().Logs().at(0).baseSeq==256 && a.Hash(0)==host.Hash(0));
    CHECK(host.Boom(0,75,20,2,0.05f));
    Pump();
    CHECK(hostLog.events.size()==1 && host.node_.NextSeq(0)==258);
    const auto expected=a.Hash(0);
    host.pieces[0]=Spot{};host.pieces[0].placed=false;
    joiner.pieces[0];room.push_back(&joiner);host.peers.push_back(3);
    host.node_.Joined(3);  // host piece streamed out: send the retained checkpoint plus suffix, even out of order
    std::reverse(wires.begin(),wires.end());
    Pump();
    CHECK(joiner.Hash(0)==expected && joiner.pieces[0].applied.seq==257);
    host.pieces[0].placed=true;
    Pump();
    CHECK(host.Hash(0)==expected && host.pieces[0].applied.seq==257);
}

static void TestNewRun() {
    Machine host(1,true),a(2,false);
    Setup({&host,&a});
    CHECK(host.Boom(0,20,20,8,0.6f));
    Pump();
    CHECK(!a.pieces[0].depths.empty());
    // the next mission on the same map with the pieces still standing: every machine whole again, numbering from 1
    host.pieces[0]=Spot{};
    host.node_.Mission(0x6262u);
    a.node_.Mission(0x1111u);
    CHECK(host.node_.NextSeq(0)==1);
    CHECK(host.Boom(0,60,60,5,0.3f));
    Pump();
    CHECK(a.Hash(0)==host.Hash(0) && a.pieces[0].applied.seq==1);
    CHECK(a.pieces[0].depths.count(Key(20,20))==0);
}

// The same map again (a retry): the pieces stay placed, every machine's mission starts over.
static void TestRestartSameMap() {
    Machine host(1,true),a(2,false);
    Setup({&host,&a});
    Pump();   // a's hello
    CHECK(host.node_.Counts().hellos==1);
    CHECK(host.Boom(0,20,20,8,0.6f));
    CHECK(host.Boom(1,50,50,6,0.5f));
    Pump();
    CHECK(!a.pieces[0].depths.empty() && a.Hash(1)==host.Hash(1));
    // 1. nothing dug in the new run: the guest's pieces whole at its own mission start, no host event needed
    host.pieces[0]=Spot{};host.pieces[1]=Spot{};   // the game's RestoreAll on the host
    host.node_.Mission(0x6363u);
    CHECK(host.node_.RoundDue());
    a.node_.Mission(0x1111u);
    a.Tick();
    CHECK(a.pieces[0].depths.empty() && a.pieces[1].depths.empty() && a.pieces[0].applied.seq==0);
    CHECK(host.node_.HashRound()==0 && !host.node_.RoundDue());   // a round of no row: it carries the run
    Pump();
    CHECK(a.node_.Book().Of()==host.node_.Book().Of());
    CHECK(a.pieces[0].depths.empty() && a.pieces[1].depths.empty());
    // and the new run digs from the map on both
    CHECK(host.Boom(0,70,70,5,0.3f));
    Pump();
    CHECK(a.Hash(0)==host.Hash(0) && a.pieces[0].applied.seq==1 && a.pieces[0].depths.count(Key(20,20))==0);

    // 2. the guest loads slower: the host's new run digs (and the guest hears it) before the guest's mission starts
    host.pieces[0]=Spot{};host.pieces[1]=Spot{};
    host.node_.Mission(0x6464u);
    host.node_.HashRound();
    CHECK(host.Boom(1,40,40,7,0.4f));
    CHECK(host.Boom(1,42,40,7,0.4f));
    Pump();
    CHECK(a.Hash(1)==host.Hash(1) && a.pieces[0].depths.empty());   // the old run's crater on piece 0 gone with the run
    a.node_.Mission(0x2222u);   // its ledger dropped, every piece whole, hello sent
    a.Tick();
    CHECK(a.pieces[1].depths.empty());
    Pump();                     // the host answers the hello with the run's craters
    CHECK(a.Hash(1)==host.Hash(1) && a.pieces[1].applied.seq==2 && a.Hash(0)==host.Hash(0));

    // 3. events lost on the way: the next round finds the guest behind and its grid is sent
    CHECK(host.Boom(1,30,30,6,0.5f));
    CHECK(host.Boom(2,60,20,6,0.5f));
    wires.clear();
    a.Tick();
    CHECK(a.Hash(1)!=host.Hash(1) && a.pieces[2].depths.empty());
    host.node_.HashRound();
    Pump();
    CHECK(a.node_.Counts().behind==2);
    Pump();
    CHECK(a.Hash(1)==host.Hash(1) && a.Hash(2)==host.Hash(2) && a.pieces[1].applied.seq==3 && a.pieces[2].applied.seq==1);

    // 4. the guest starts before the host: the host is still in the last run (its pieces dug, still digging) when the
    // guest's mission starts and says hello. Nothing of that run may reach the guest again: not the hello's answer,
    // not the host's events in flight, not a join; the host's own mission start then brings the guest the new run.
    const RunKey last=host.node_.Book().Of();
    CHECK(!host.pieces[1].depths.empty() && !host.pieces[2].depths.empty());
    a.node_.Mission(0x3333u);   // its ledger dropped, every piece whole, hello naming the run it left
    CHECK(a.node_.Left()==last);
    a.Tick();
    CHECK(a.pieces[1].depths.empty() && a.pieces[2].depths.empty());
    const std::uint32_t hellos=host.node_.Counts().hellos,joins=host.node_.Counts().joinEvents+host.node_.Counts().joinSnapshots;
    Pump();                     // the hello: the guest left the host's run, so nothing is sent
    CHECK(host.node_.Counts().hellos==hellos+1 && host.node_.Counts().early==1 && wires.empty());
    CHECK(host.node_.Counts().joinEvents+host.node_.Counts().joinSnapshots==joins);
    CHECK(a.pieces[1].depths.empty() && a.pieces[2].depths.empty());
    CHECK(host.Boom(1,36,36,6,0.5f));   // the host still plays the last run: its event reaches the guest, refused
    host.node_.HashRound();             // and so is its round
    host.node_.Joined(a.id_);           // and a join (a guest's events of that run sent again whatever the reason)
    CHECK(!wires.empty());
    Pump();
    CHECK(a.node_.Counts().stale>=3 && a.node_.Counts().behind==2);
    CHECK(a.pieces[0].depths.empty() && a.pieces[1].depths.empty() && a.pieces[2].depths.empty());
    CHECK(a.node_.Book().Of()!=last);
    // the host's mission starts: its next run reaches the guest (the round first, then what it digs)
    host.pieces[0]=Spot{};host.pieces[1]=Spot{};host.pieces[2]=Spot{};
    host.node_.Mission(last.run);   // even a run number the same as its last: never the same run again
    CHECK(host.node_.Book().Of()!=last && host.node_.Book().Of().run);
    host.node_.HashRound();
    Pump();
    CHECK(a.node_.Book().Of()==host.node_.Book().Of());
    CHECK(a.pieces[1].depths.empty() && a.pieces[2].depths.empty());
    CHECK(host.Boom(2,50,50,6,0.4f));
    Pump();
    CHECK(a.Hash(2)==host.Hash(2) && a.pieces[2].applied.seq==1 && a.pieces[1].depths.empty());
    // and the next retry with the guest slower again still takes the run it heard while loading (it is not the one left)
    host.pieces[0]=Spot{};host.pieces[1]=Spot{};host.pieces[2]=Spot{};
    host.node_.Mission(0x6666u);
    host.node_.HashRound();
    CHECK(host.Boom(0,30,30,6,0.4f));
    Pump();
    a.node_.Mission(0x4444u);
    CHECK(a.node_.Left()!=host.node_.Book().Of());
    Pump();
    CHECK(a.Hash(0)==host.Hash(0) && a.pieces[0].applied.seq==1 && a.pieces[2].depths.empty());
}

int main() {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    std::puts("wire");TestWire();
    std::puts("ledger");TestLedger();
    std::puts("broadcast");TestBroadcast();
    std::puts("expanded map");TestExpandedMapLedger();
    std::puts("cross-map ledger");TestWorldSwitch();
    std::puts("incremental digest");TestIncrementalDigest();
    std::puts("join");TestJoin();
    std::puts("repair");TestRepair();
    std::puts("checkpoints");TestCheckpoints();
    std::puts("new run");TestNewRun();
    std::puts("restart same map");TestRestartSameMap();
    if(g_fail){std::printf("%d failed\n",g_fail);return 1;}
    std::printf("terrain_destruct_net: all passed\n");
    return 0;
}
