// Offline room of src/streamworld_net.h: a host and its guests in one process, their messages through queues (the game's
// plugin_net is a peer index and a payload). Each machine's game table is a separate sw::Edits fed only by Env::Apply /
// Env::Replace, so "the room agrees" is every machine's game table hashing as the host's, and its final ground sampled
// alike. Covered: the host's digs broadcast; a guest's dig asked of the host and numbered there; a peer joining late
// (the whole table in parts); a lost event repaired by the hash round; a new run clearing the guests; a guest that
// starts before its host (the run it left refused); the roles and the wire's refusals; the TDIG version and the routing;
// the block state events (one sequence with the digs, a guest's report numbered by the host, a late peer, a lost one repaired
// by the hash round, a block's replay order, a new run clearing them, the wire's refusals).
#include "streamworld_net.h"
#include "streamworld_props_logic.h"

#include <cstdio>
#include <deque>
#include <map>
#include <vector>

using namespace crew::streamworld;
using namespace crew::streamworld::net;

static int g_fail=0;
#define CHECK(c) do{ if(!(c)){ std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++g_fail; } }while(0)

namespace {
constexpr std::uint64_t kData=0x5EED5EED12345678ull;

struct Wire { std::uint32_t from,to; Bytes bytes; };
std::deque<Wire> wires;
bool lose=false;   // the next wire dropped (a lost message)

class Machine final : public Env {
public:
    Machine(std::uint32_t id,bool host) : id_(id),host_(host),room(*this) {}
    std::uint32_t id_;
    bool host_;
    std::uint32_t hostPeer=1;
    std::vector<std::uint32_t> peers;
    std::uint64_t data=kData;
    Edits game;          // the game's table: what Apply / Replace made of it
    int replaced=0;
    Room room;

    bool Host() const override { return host_; }
    std::uint32_t HostPeer() const override { return host_ ? 0u : hostPeer; }
    bool Online() const override { return true; }
    std::uint64_t Data() const override { return data; }
    OriginEpoch origin{};
    unsigned moved=0,sendAttempts=0;
    std::uint32_t blockedPeer=0;
    void Origin(const OriginEpoch& o) override {origin=o;++moved;}
    bool Send(std::uint32_t peer,const Bytes& b) override {
        ++sendAttempts;
        if(peer==blockedPeer)return false;
        Put(peer,b);return true;
    }
    void Broadcast(const Bytes& b) override { for(std::uint32_t p:peers)Put(p,b); }
    bool SendHost(const Bytes& b) override { if(blockedPeer==hostPeer)return false;Put(hostPeer,b);return true; }
    void Apply(const Event& e) override { game.Apply(e); }
    void Replace(const Edits& all) override { game=all;++replaced; }
    std::map<std::uint32_t,State> states;   // the game's: what ApplyState / ClearStates made of it
    int cleared=0;
    void ApplyState(const State& st) override { states.emplace(st.seq,st); }
    void ClearStates() override { states.clear();++cleared; }
private:
    void Put(std::uint32_t to,const Bytes& b) {
        if(lose){lose=false;return;}
        wires.push_back({id_,to,b});
    }
};

std::vector<Machine*> machines;
void Deliver() {
    while(!wires.empty()) {
        Wire w=std::move(wires.front());
        wires.pop_front();
        for(Machine* m:machines)if(m->id_==w.to)m->room.Receive(w.from,w.bytes.data(),w.bytes.size());
    }
}
bool Agree(const Machine& a,const Machine& b) {
    if(a.game.Count()!=b.game.Count() || a.game.Hash()!=b.game.Hash())return false;
    for(double x=-500.0;x<=500.0;x+=37.0)
        for(double z=-500.0;z<=500.0;z+=41.0)
            if(a.game.Sample(x,z)!=b.game.Sample(x,z))return false;
    return true;
}
}  // namespace

static void TestHostHandoff() {
    Machine old(1,true),next(2,false),observer(3,false),late(4,false);
    machines={&old,&next,&observer};wires.clear();
    old.peers={2,3};old.room.Start(8521);next.room.Start(0);observer.room.Start(0);
    Deliver();
    const unsigned char state[]={5,6};
    CHECK(old.room.Dig(0,1,2,5,1)==1);
    CHECK(old.room.PostState(StateChannel::objects,2,3,state,sizeof state)==2);
    CHECK(old.room.Shift({1,-32768.,32768.}));
    Deliver();
    const auto key=old.room.Key();
    const auto origin=old.origin;
    CHECK(Agree(old,next) && Agree(old,observer));
    CHECK(next.states.count(2) && observer.origin==origin);
    // Discard peer-specific replay and partial tables on a transport
    // change, keeping the world that this mission is still playing.
    Edits pending;
    for(unsigned i=1;i<=kTableRows+1;++i) {
        Event event;event.seq=10+i;event.radius=5;event.depth=2;event.x=7*i;
        CHECK(pending.Apply(event));
    }
    const auto fragments=EncodeTable(key,pending);
    CHECK(fragments.size()==2);
    if(fragments.size()!=2)return;
    observer.room.Receive(1,fragments.front().data(),fragments.front().size());
    old.blockedPeer=3;old.room.Joined(3);
    CHECK(old.room.Pending()==1);
    for(auto* m:machines)m->room.RoomReset();
    old.host_=false;old.hostPeer=2;old.peers={2};old.blockedPeer=0;
    next.host_=true;next.peers={1,3};
    observer.hostPeer=2;observer.peers={2};
    CHECK(!old.room.Pending() && !old.room.RoundDue() && next.room.RoundDue());
    const auto droppedPart=observer.room.Counts().dropped;
    observer.room.Receive(2,fragments.back().data(),fragments.back().size());
    CHECK(observer.room.Counts().dropped==droppedPart+1 && Agree(observer,next));
    const Bytes stale=EncodeShift(key,{2,32768.,0.});
    for(auto* m:{&next,&observer}) {
        const auto dropped=m->room.Counts().dropped;
        m->room.Receive(1,stale.data(),stale.size());
        CHECK(m->room.Counts().dropped==dropped+1 && m->origin==origin);
    }
    // A new host sending live traffic before any replay must not erase
    // the previous digs, state or shifted origin on its peers.
    CHECK(next.room.Dig(1,40,20,9,2)==3);
    CHECK(next.room.Key()==key);
    Deliver();
    for(auto* m:machines) {
        CHECK(Agree(*m,next) && m->room.Key()==key && m->room.Table().Head()==3);
        CHECK(m->origin==origin && m->room.Where()==origin);
        CHECK(m->states.count(2) && m->room.StatesIn(BlockOf(2,3)).size()==1);
    }
    CHECK(old.room.PostState(StateChannel::objects,12,3,state,sizeof state)==0);
    Deliver();
    CHECK(next.states.count(4) && observer.states.count(4));
    late.hostPeer=2;machines.push_back(&late);
    late.room.Start(0);next.room.Joined(4);Deliver();
    CHECK(Agree(next,late) && late.origin==origin && late.room.Key()==key && late.states.size()==2);
    next.room.HashRound();Deliver();
    CHECK(!next.room.RoundDue() && observer.room.Key()==key && Agree(next,observer));
    // A different room starting a new mission on the same map.
    for(auto* m:machines)m->room.RoomReset();
    observer.room.Start(0);observer.origin={};
    observer.room.Receive(2,stale.data(),stale.size());
    CHECK(observer.room.Left()==key && !observer.room.Key().run && !observer.origin.epoch);
    CHECK(!observer.game.Count() && observer.states.empty() && !observer.room.Where().epoch);
    next.room.Start(key.run);
    CHECK(next.room.Key()!=key && !next.game.Count() && !next.room.Where().epoch && next.states.empty());
    CHECK(next.room.Dig(0,5,6,8,1)==1);
    wires.clear();
}

static void TestHostToGuestRestart() {
    Machine m(1,true);
    machines={&m};wires.clear();
    m.room.Start(567);CHECK(m.room.Dig(0,1,2,5,1)==1);
    const auto previous=m.room.Key();
    m.room.RoomReset();m.host_=false;m.hostPeer=2;
    m.room.Start(0);
    const auto old=EncodeShift(previous,{1,32768.,0.});
    m.room.Receive(2,old.data(),old.size());
    CHECK(m.room.Left()==previous && !m.room.Key().run && !m.origin.epoch);
    wires.clear();
}

int main() {
    TestHostHandoff();TestHostToGuestRestart();
    // the wire
    {
        static_assert(terraindig::net::kVersion==10,"TDIG v10");
        Event e;e.seq=7;e.shape=2;e.x=-1234.5;e.z=987.25;e.radius=12.0;e.depth=3.5;
        const Bytes b=EncodeEvent(RunKey{kData,42},e);
        CHECK(b.size()==kEventMessage && IsStreamKind(b.data(),b.size()));
        Message m;
        CHECK(Decode(b.data(),b.size(),m) && m.kind==Kind::event && m.key==(RunKey{kData,42}) && m.event.seq==7 && m.event.shape==2 &&
              m.event.x==-1234.5 && m.event.z==987.25 && m.event.radius==12.0 && m.event.depth==3.5);
        // the destruction's own kinds are not the stream's, nor is the stream's theirs
        terraindig::net::Message tm;
        CHECK(!terraindig::net::Decode(b.data(),b.size(),tm));
        const terraindig::net::Bytes hello=terraindig::net::EncodeHello(RunKey{kData,1},0);
        CHECK(!IsStreamKind(hello.data(),hello.size()));
        // refusals: short, run 0, a bad event, an old version
        Bytes c=b;c.pop_back();
        CHECK(!Decode(c.data(),c.size(),m));
        CHECK(!Decode(EncodeEvent(RunKey{kData,0},e).data(),kEventMessage,m));
        Event bad=e;bad.radius=-1.0;
        const Bytes d=EncodeEvent(RunKey{kData,1},bad);
        CHECK(!Decode(d.data(),d.size(),m));
        Bytes old=b;old[4]=8;
        CHECK(!IsStreamKind(old.data(),old.size()) && !Decode(old.data(),old.size(),m));
        old[4]=9;
        CHECK(!IsStreamKind(old.data(),old.size()) && !Decode(old.data(),old.size(),m));
        for(int shape:{8,9,10,11,13,16}) {
            Event cut=e;cut.shape=static_cast<std::uint8_t>(shape);
            const auto wire=EncodeEvent(RunKey{kData,42},cut);
            if(shape==9 || shape==13)CHECK(Decode(wire.data(),wire.size(),m) && m.event.shape==shape);
            else CHECK(!Decode(wire.data(),wire.size(),m));
        }
        // a table of 60 events: three parts, the last short; an empty one is one part
        Edits t;
        for(std::uint32_t i=1;i<=60;++i){Event x;x.seq=i;x.x=i*10.0;x.z=-5.0*i;x.radius=8.0;x.depth=2.0;t.Apply(x);}
        const std::vector<Bytes> parts=EncodeTable(RunKey{kData,3},t);
        CHECK(parts.size()==(60+kTableRows-1)/kTableRows);
        for(const Bytes& p:parts)CHECK(p.size()<=terraindig::net::kMaxPayload && Decode(p.data(),p.size(),m) && m.kind==Kind::table);
        CHECK(EncodeTable(RunKey{kData,3},Edits{}).size()==1);
    }
    Machine host(1,true),g1(2,false),g2(3,false);
    host.peers={2};
    machines={&host,&g1,&g2};
    host.room.Start(100);
    g1.room.Start(0);
    Deliver();
    host.room.HashRound();   // the start's round: the run
    Deliver();
    CHECK(g1.room.Key()==(RunKey{kData,100}));
    // the host's digs
    for(int i=0;i<5;++i)CHECK(host.room.Dig(0,100.0*i,-50.0*i,15.0,4.0)==static_cast<std::uint32_t>(i+1));
    Deliver();
    CHECK(Agree(host,g1) && g1.game.Count()==5);
    // a guest's dig: asked of the host, numbered there, back to every machine
    CHECK(g1.room.Dig(1,-300.0,250.0,10.0,2.0)==0 && g1.game.Count()==5);
    Deliver();
    CHECK(host.game.Count()==6 && host.game.Has(6) && Agree(host,g1) && host.room.Counts().digs==1);
    // a late peer: the whole table (40 more digs, past one part) and then the live ones
    for(int i=0;i<40;++i)host.room.Dig(0,7.0*i,3.0*i,6.0,1.5);
    Deliver();
    host.peers={2,3};
    g2.room.Start(0);   // its mission's start: hello, before the host knows it joined
    host.room.Joined(3);
    Deliver();
    CHECK(Agree(host,g2) && g2.room.Counts().tables>=1 && g2.game.Count()==46);
    host.room.Dig(0,-40.0,-40.0,9.0,3.0);
    Deliver();
    CHECK(Agree(host,g1) && Agree(host,g2));
    // Different cameras, the same replicated actors. Nobody is near the fight.
    // A late guest lays the cratered terrain at the same height, independent of
    // where their own soldier happened to be when the map became live.
    {
        Window window;window.half=6000;window.origin.y=kRangeOriginY;
        Occupancy occupied;
        occupied.Add(window,-4310,4200,true);
        occupied.Add(window,4190,-4150,true);
        occupied.Add(window,100,-50,false);
        const double expected=SurfaceY(host.game,kRangeOriginY,100,-50);
        for(auto* m:machines) {
            std::vector<Focus> f{{m==&host ? -4310.0 : 4190.0,m==&host ? 4200.0 : -4150.0,1536.0,kPlayer}};
            std::set<BlockKey> keep;
            std::vector<BlockKey> urgent;
            occupied.Append(f,keep,urgent);
            std::vector<Slot> slots(kPoolSlots);
            const auto plan=Plan(f,slots,keep,PlanParams{3,512.0},&window);
            ApplyOps(slots,plan.ops);
            CHECK(urgent.size()==3 && plan.ops.size()==3);
            for(const auto& key:urgent)CHECK(std::any_of(slots.begin(),slots.end(),[&](const Slot& s){return s.used && s.key==key;}));
            CHECK(SurfaceY(m->game,kRangeOriginY,100,-50)==expected);
        }
    }
    // a lost event: the guest behind until the hash round asks for the table
    lose=true;   // the broadcast to g1 is the first wire
    host.room.Dig(0,600.0,-600.0,20.0,5.0);
    Deliver();
    CHECK(!Agree(host,g1) && Agree(host,g2));
    host.room.HashRound();
    Deliver();
    CHECK(Agree(host,g1) && g1.room.Counts().mismatches==1 && host.room.Counts().asks==1);
    // an ask answered once a round
    const std::uint32_t asks=host.room.Counts().asks;
    g1.room.Receive(1,nullptr,0);   // unreadable: dropped
    host.room.Receive(2,EncodeAsk(host.room.Key()).data(),kAskMessage);
    host.room.Receive(2,EncodeAsk(host.room.Key()).data(),kAskMessage);
    CHECK(host.room.Counts().asks==asks);   // already answered this round (the mismatch's)
    Deliver();
    // the roles: a guest takes its host's alone; the host never takes an event
    {
        Event e;e.seq=999;e.x=1.0;e.z=1.0;e.radius=5.0;e.depth=1.0;
        const Bytes b=EncodeEvent(g1.room.Key(),e);
        const std::uint32_t dropped=g1.room.Counts().dropped;
        g1.room.Receive(3,b.data(),b.size());   // from the other guest
        CHECK(!g1.game.Has(999) && g1.room.Counts().dropped==dropped+1);
        host.room.Receive(2,b.data(),b.size());
        CHECK(!host.game.Has(999));
        // a dig asked under another run of the host's: refused
        const Bytes dig=EncodeDig(RunKey{kData,55},e);
        const std::size_t before=host.game.Count();
        host.room.Receive(2,dig.data(),dig.size());
        CHECK(host.game.Count()==before);
        // the host's run over other ground (another place, or its data of another build): refused, a block's report too
        const RunKey other{kData^1,host.room.Key().run};
        const Bytes far1=EncodeDig(other,e);
        State st;st.channel=1;st.x=1.0;st.z=1.0;
        const Bytes far2=EncodeState(other,st,Kind::report);
        const std::uint32_t refused=host.room.Counts().dropped;
        host.room.Receive(2,far1.data(),far1.size());
        host.room.Receive(2,far2.data(),far2.size());
        CHECK(host.game.Count()==before && host.states.empty() && host.room.Counts().dropped==refused+2);
    }
    // a new mission: the host's next run, the guests cleared
    host.room.Start(100);   // the same origin drawn: the next run, never the last
    CHECK(host.room.Key().run==101 && host.game.Count()==0);
    g1.room.Start(0);g2.room.Start(0);
    Deliver();
    host.room.HashRound();
    Deliver();
    CHECK(g1.game.Count()==0 && g2.game.Count()==0 && g1.room.Key().run==101 && g2.room.Key().run==101);
    host.room.Dig(0,10.0,10.0,10.0,2.0);
    Deliver();
    CHECK(Agree(host,g1) && Agree(host,g2) && host.game.Head()==1);
    // a guest that starts its next mission before its host: the run it left (101) is refused, the next taken
    g1.room.Start(0);
    Deliver();   // its hello: the host is still in 101, which g1 left: not answered
    CHECK(host.room.Counts().early==1 && g1.game.Count()==0);
    host.room.Dig(0,20.0,20.0,10.0,2.0);   // still 101: refused at g1
    Deliver();
    CHECK(g1.game.Count()==0 && g1.room.Counts().stale>=1);
    host.room.Start(7);g2.room.Start(0);
    host.room.HashRound();
    host.room.Dig(0,30.0,30.0,10.0,2.0);
    Deliver();
    CHECK(Agree(host,g1) && Agree(host,g2) && g1.room.Key().run==7 && host.game.Count()==1);
    // a hash of another stream loaded here: nothing compared, nothing asked
    g2.data=kData+1;
    const std::uint32_t mism=g2.room.Counts().mismatches;
    lose=true;host.room.Dig(0,40.0,40.0,10.0,2.0);   // lost to g1 (the first peer)
    host.room.HashRound();
    Deliver();
    CHECK(g2.room.Counts().mismatches==mism && Agree(host,g1));
    // block state events
    {
        State st;st.seq=5;st.channel=1;st.x=-2048.5;st.z=3000.25;st.data={1,2,3};
        const Bytes b=EncodeState(RunKey{kData,4},st);
        Message m;
        CHECK(IsStreamKind(b.data(),b.size()) && Decode(b.data(),b.size(),m) && m.kind==Kind::state && m.state==st);
        Bytes c=b;c.pop_back();
        CHECK(!Decode(c.data(),c.size(),m));   // its size says 3 bytes
        State none=st;none.channel=0;
        CHECK(!Decode(EncodeState(RunKey{kData,4},none).data(),kHead+kStateFixed+3,m));
        const Bytes unnumbered=EncodeState(RunKey{kData,4},State{0,1,1.0,1.0,{}});
        CHECK(!Decode(unnumbered.data(),unnumbered.size(),m));   // a state event without the host's seq
        const Bytes report=EncodeState(RunKey{kData,4},st,Kind::report);
        CHECK(!Decode(report.data(),report.size(),m));           // a report with one
        std::vector<unsigned char> big(kMostStateBytes+1,7);
        CHECK(host.room.PostState(StateChannel::objects,0.0,0.0,big.data(),big.size())==0);
    }
    g2.data=kData;
    host.room.Start(9);g1.room.Start(0);g2.room.Start(0);
    Deliver();
    host.room.HashRound();
    Deliver();
    {
        const unsigned char broken[]={9,8};
        CHECK(host.room.Dig(0,5.0,5.0,10.0,2.0)==1);
        CHECK(host.room.PostState(StateChannel::objects,100.0,100.0,broken,2)==2);   // one sequence with the digs
        CHECK(host.room.Dig(0,6.0,6.0,10.0,2.0)==3);
        Deliver();
        CHECK(g1.states.size()==1 && g1.states.count(2) && g1.states[2].data==std::vector<unsigned char>({9,8}) && Agree(host,g1));
        // a guest's report: numbered by the host, back to every machine (the guest applies it then, not before)
        CHECK(g2.room.PostState(StateChannel::objects,101.0,90.0,nullptr,0)==0 && g2.states.size()==1 && !g2.states.count(4));
        Deliver();
        CHECK(host.states.count(4) && g1.states.count(4) && g2.states.count(4) && host.room.Counts().reports==1);
        // a block's events in the room's order
        const std::vector<const State*> in=g1.room.StatesIn(BlockOf(100.0,100.0));
        CHECK(in.size()==2 && in[0]->seq==2 && in[1]->seq==4);
        CHECK(g1.room.StatesIn(BlockOf(5000.0,5000.0)).empty());
        // lost to g1: the hash round repairs it
        lose=true;
        CHECK(host.room.PostState(StateChannel::objects,-700.0,40.0,broken,1)==5);
        Deliver();
        CHECK(!g1.states.count(5) && g2.states.count(5));
        host.room.HashRound();
        Deliver();
        CHECK(g1.states.size()==3 && g1.states.count(5) && g1.room.States().size()==host.room.States().size());
        // a late peer gets them with the table
        Machine g3(4,false);
        machines.push_back(&g3);
        host.peers={2,3,4};
        g3.room.Start(0);
        Deliver();
        CHECK(g3.states.size()==3 && Agree(host,g3));
        // a new run clears them
        host.room.Start(9);
        CHECK(host.states.empty() && host.cleared>=1 && host.room.States().empty());
        machines.pop_back();
    }
    // A big-world mission (tools/bigworld_mission.py): the host's script makes its enemies at a site while the players are
    // spread over the place, one of them joining late, and a machine whose place data is another build's.
    {
        Machine h(11,true),a(12,false),b(13,false),other(14,false);
        a.hostPeer=b.hostPeer=other.hostPeer=11;
        other.data=kData^0xFF;
        machines={&h,&a,&b,&other};
        h.peers={12};
        h.room.Start(500);a.room.Start(0);
        h.room.HashRound();
        Deliver();
        // The players and the sites of a battle: the host at the start, a guest at site a, the other at site d.
        const double at[3][2]={{-8,32},{-60,-764},{1408,-896}},site[2]={-1148,356};
        // craters under the site and across a block seam, before the second guest is there
        for(int i=0;i<6;++i)h.room.Dig(0,site[0]+9.0*i,site[1]-7.0*i,8.0,2.0);
        a.room.Dig(1,-1024.0,356.0,12.0,3.0);   // a guest's, on a seam
        const unsigned char fell[]={1};
        h.room.PostState(StateChannel::objects,site[0],site[1],fell,1);   // a house of the site gone
        Deliver();
        h.peers={12,13,14};
        b.room.Start(0);other.room.Start(0);
        h.room.Joined(13);h.room.Joined(14);
        Deliver();
        CHECK(Agree(h,a) && Agree(h,b) && b.game.Count()==7 && b.states.size()==1 && a.states.size()==1);
        // During a preload race a peer may still be on different ground.
        // Even an unsolicited table cannot switch it to the host's run.
        CHECK(other.room.Counts().otherData && !other.room.Key().run && !other.game.Count() && other.states.empty());
        const std::uint32_t refused=h.room.Counts().dropped;
        CHECK(other.room.Dig(1,site[0],site[1],30.0,9.0)==0 && other.room.PostState(StateChannel::objects,site[0],site[1],fell,1)==0);
        Deliver();
        CHECK(h.room.Counts().dropped==refused); // no requests without a compatible host run
        // Older guests might still send both packets. Refuse either too.
        const RunKey oldKey{other.data,h.room.Key().run};
        const auto wrongDig=EncodeDig(oldKey,Event{0,1,site[0],site[1],30.,9.});
        const auto wrongState=EncodeState(oldKey,State{0,1,site[0],site[1],{1}},Kind::report);
        h.room.Receive(14,wrongDig.data(),wrongDig.size());
        h.room.Receive(14,wrongState.data(),wrongState.size());
        CHECK(h.room.Counts().dropped==refused+2 && h.game.Count()==7 && h.states.size()==1 && Agree(h,a) && Agree(h,b));
        // Every machine has the whole core laid at once, wherever its own player is, and keeps it: the enemies the host
        // makes at the far site have the same ground under them everywhere.
        const Machine* const three[3]={&h,&a,&b};
        for(int m=0;m<3;++m) {
            std::vector<Slot> slots(kPoolSlots);
            for(const int who:{m,(m+1)%3}) {   // at its place, and once it walked to another's
                std::vector<Focus> f{{at[who][0],at[who][1],1536.0,kPlayer}};
                std::set<BlockKey> keep;
                std::vector<BlockKey> urgent;
                AppendCore(f,keep,&urgent);
                Occupancy occupied;
                Window window;window.half=6000;
                occupied.Add(window,static_cast<float>(site[0]),static_cast<float>(site[1]),false);
                occupied.Append(f,keep,urgent);
                const std::size_t core=static_cast<std::size_t>((kCoreHi-kCoreLo+1)*(kCoreHi-kCoreLo+1));
                CHECK(urgent.size()==core);   // the site's block is one of them
                for(int frame=0;frame<3;++frame)   // the player's own ring goes first: the core is due until it is all laid
                    ApplyOps(slots,Plan(f,slots,keep,PlanParams{static_cast<int>(core),512.0},&window).ops);
                for(const BlockKey& k:urgent)CHECK(std::any_of(slots.begin(),slots.end(),[&k](const Slot& s){return s.used && s.key==k;}));
            }
            CHECK(SurfaceY(three[m]->game,kRangeOriginY,site[0],site[1])==SurfaceY(h.game,kRangeOriginY,site[0],site[1]));
            CHECK(three[m]->room.StatesIn(BlockOf(site[0],site[1])).size()==1);
        }
        machines.clear();
    }
    // One shot at each of 64 unresident districts. No actor stands
    // there and the local test pool has just one slot. Transfer all
    // terrain and building state, then force unloading on every visit.
    {
        namespace props=crew::swprops;
        Machine h(1,true),guest(2,false),late(3,false);
        machines={&h,&guest,&late};
        h.room.Start(531);
        h.peers={2};guest.room.Start(0);h.room.HashRound();Deliver();
        CHECK(h.room.Shift({1,36864.,0.,0}) && h.room.Shift({2,90112.,0.,92}) &&
              h.room.Shift({3,122880.,0.,124}));
        Deliver();
        constexpr int n=64;
        std::vector<FarShell> hits;
        for(int i=0;i<n;++i) {
            const double x=(3.+i%8*31)*kBlock+120.,z=(i/8*30.-108.)*kBlock+60.;
            FarShell shot{x,z,16.,3.,900,0.,35.f,terraindig::kBreakBuilding};
            hits.push_back(shot);
            CHECK(h.room.Dig(0,x,z,shot.radius,shot.depth)!=0);
            props::StateEvent building{};
            building.id=5000u+i;
            CHECK(props::BlastState(shot,{},100.f,building));
            unsigned char payload[props::kEventDataBytes];
            props::EncodeEventData(building,payload);
            CHECK(h.room.PostState(StateChannel::objects,x,z,payload,sizeof(payload))!=0);
        }
        Deliver();
        late.room.Start(0);h.peers={2,3};h.room.Joined(3);Deliver();
        for(int i=0;i<100 && h.room.Pending();++i){h.room.RefreshData();Deliver();}
        CHECK(!h.room.Pending() && Agree(h,guest) && Agree(h,late));
        CHECK(h.origin==guest.origin && h.origin==late.origin && h.origin.battleBlocks==124);
        for(Machine* party:machines) {
            props::States retained;
            std::vector<Slot> slot(1);
            const Window w{{party->origin.x,0.,party->origin.z},127076.,100.};
            for(int visit=0;visit<2*n;++visit) {
                const int i=visit%n;
                const auto& shot=hits[i];
                const auto key=BlockOf(shot.x,shot.z);
                const auto load=Plan({{shot.x,shot.z,0.,kFooting}},slot,{},PlanParams{1,512.},&w);
                ApplyOps(slot,load.ops);
                CHECK(load.ops.size()==1 && slot[0].key==key);
                CHECK(party->game.Dig(shot.x,shot.z)==3. &&
                      SurfaceY(party->game,0.,shot.x,shot.z)==SurfaceY(h.game,0.,shot.x,shot.z));
                const auto events=party->room.StatesIn(key);
                CHECK(events.size()==1);
                if(events.empty())continue;
                props::StateEvent decoded{};
                const auto* wire=events.front();
                CHECK(props::DecodeEventData(wire->seq,wire->data.data(),wire->data.size(),decoded));
                CHECK(retained.Apply(decoded)==(visit<n));
                CHECK(retained.Of(5000u+i).hp==65.f && !retained.Of(5000u+i).destroyed);
            }
            CHECK(retained.Count()==n);
        }
        CHECK(h.room.Shift({4,0.,0.,124}));Deliver();
        CHECK(h.origin==guest.origin && h.origin==late.origin && Agree(h,late));
        machines.clear();
    }
    // Raised earth also survives unloaded blocks and origin changes.
    {
        Machine h(1,true),g(2,false);
        machines={&h,&g};
        h.room.Start(8192);
        constexpr double x=-763904.125,z=532480.75;
        CHECK(h.room.Dig(2,x,z,12.,3.5)==1 && h.game.Dig(x,z)<0);
        CHECK(h.room.Shift({1,-764928.,531456.}));
        const auto saved=h.game.Serialize();
        Edits restored;
        CHECK(restored.Deserialize(saved.data(),saved.size()) && restored.Hash()==h.game.Hash());
        CHECK(restored.Dig(x,z)==h.game.Dig(x,z));
        h.peers={2};g.room.Start(0);h.room.Joined(2);Deliver();
        CHECK(Agree(h,g) && g.origin==h.origin && g.game.Dig(x,z)==h.game.Dig(x,z));
        CHECK(g.game.Sample(x,z)==h.game.Sample(x,z) && g.game.Dig(x,z)<0);
        const auto raised=g.game.Dig(x,z);
        h.room.Dig(2,x,z,12.,3.5);Deliver();
        CHECK(g.game.Dig(x,z)==raised && Agree(h,g));
        h.room.Dig(0,x,z,12.,3.5);Deliver();
        CHECK(g.game.Dig(x,z)>0 && Agree(h,g));
        h.room.Dig(2,x,z,12.,3.5);h.room.HashRound();Deliver();
        CHECK(g.game.Dig(x,z)>0 && Agree(h,g));
        machines.clear();
    }
    // Repeated ant breaches survive a guest request, host broadcast and late join with the same shape.
    {
        Machine h(1,true),g(2,false),late(3,false);
        h.peers={2};machines={&h,&g,&late};
        h.room.Start(83);g.room.Start(0);Deliver();
        CHECK(h.room.Dig(kOpening|kReuse,10.,20.,4.4,3.)==1);Deliver();
        g.room.Dig(5|kReuse,10.,20.,4.4,3.);Deliver();
        CHECK(Agree(h,g) && g.game.Count()==2 && g.game.Dig(10.,20.)==3.);
        h.peers={2,3};late.room.Start(0);h.room.Joined(3);Deliver();
        CHECK(Agree(h,late) && late.game.Dig(10.,20.)==3.);
        machines.clear();
    }
    // Host and guest change to a different mixed city. The same pool
    // does not make old digs, broken windows or a stale world shift valid.
    {
        Machine h(1,true),g(2,false);
        h.peers={2};machines={&h,&g};
        h.room.Start(777);g.room.Start(0);Deliver();
        const unsigned char piece[]={9,0,7};
        h.room.Dig(1,4095.5,-4096.5,10.,2.);
        h.room.PostState(StateChannel::objects,4096.,-4096.,piece,sizeof(piece));
        CHECK(h.room.Shift({1,40960.,-40960.}));Deliver();
        const RunKey old=h.room.Key();
        const auto oldTable=EncodeTable(old,h.room.Table());
        const auto oldState=EncodeState(old,h.states.begin()->second);
        const auto oldShift=EncodeShift(old,h.origin);
        const auto oldEvent=EncodeEvent(old,h.game.All().begin()->second);
        CHECK(g.origin==h.origin && g.moved==1 && g.game.Count()==1 && g.states.size()==1);
        // The host starts its next mission before loading the new map.
        // The guest has yet to preload it, even after its own Start.
        h.room.Start(778);g.room.Start(0);
        h.data=kData+433;
        h.room.RefreshData();h.room.HashRound();
        h.room.Dig(1,-75000.125,49530.0,25.,2.);
        CHECK(h.room.Shift({1,-74752.,49152.}));Deliver();
        CHECK(!g.room.Key().run && !g.game.Count() && g.states.empty());
        g.data=h.data;g.room.RefreshData();Deliver();
        CHECK(g.room.Key()==h.room.Key() && Agree(h,g) && g.origin==h.origin);
        const unsigned before=g.moved;
        for(const auto& b:{oldTable.front(),oldState,oldShift,oldEvent}) {
            const auto errors=g.room.Counts().otherData;
            g.room.Receive(1,b.data(),b.size());
            CHECK(g.room.Counts().otherData==errors+1 && Agree(g,h) && g.states.empty() &&
                  g.room.Key()==h.room.Key() && g.moved==before && g.origin==h.origin);
        }
        // A missed shift must heal even without edits on either machine.
        lose=true;
        CHECK(h.room.Shift({2,-75776.,48128.}));Deliver();
        CHECK(!(h.origin==g.origin));
        h.room.HashRound();Deliver();
        CHECK(g.origin==h.origin && g.moved==before+1);
        h.room.HashRound();Deliver();
        CHECK(g.origin==h.origin && g.moved==before+1 && g.room.Counts().repeatedOrigins);
        // Preloading after an empty (no STREAM) scene needs a fresh hello.
        g.data=0;g.room.Start(0);
        h.room.Start(779);h.room.Dig(0,600.,-600.,4.,1.);Deliver();
        CHECK(!g.game.Count());
        g.data=h.data;g.room.RefreshData();Deliver();
        CHECK(Agree(h,g) && g.room.Key()==h.room.Key());
        machines.clear();
    }
    // The guest cannot send its initial hello. A later live event
    // establishes the run but must not suppress the queued history request.
    {
        Machine h(1,true),g(2,false);
        machines={&h,&g};h.room.Start(911);
        h.room.Dig(0,-24640.,-48672.,10.,2.);
        g.blockedPeer=1;g.room.Start(0);
        h.peers={2};
        h.room.Dig(0,-24576.,-48672.,10.,3.);
        Deliver();
        CHECK(g.room.Key()==h.room.Key() && g.game.Count()==1);
        g.blockedPeer=0;g.room.RefreshData();Deliver();
        CHECK(Agree(h,g) && g.game.Count()==2 && h.room.Counts().hellos==1);
        machines.clear();
    }
    // A large late join. One peer stalls while another catches up, then
    // recovers. New broadcasts and a shift interleave with the frozen prefix.
    {
        Machine h(1,true),a(2,false),b(3,false);
        machines={&h,&a,&b};h.room.Start(910);
        for(int i=0;i<1280;++i) {
            const double x=-110000.5+127.0*i,z=42000.-72.*i;
            if(i%7==0)h.room.PostState(StateChannel::objects,x,z,&i,sizeof(i));
            else h.room.Dig(0,x,z,6.,1.);
        }
        const auto& edits=h.room.Table();
        for(const unsigned limit:{0u,7u,81u,540u,1280u,~0u}) {
            Edits prefix;
            for(const auto& kv:edits.All())if(kv.first<=limit)prefix.Apply(kv.second);
            std::uint32_t n=0;
            CHECK(HashUpTo(edits,limit,&n)==prefix.Hash() && n==prefix.Count());
            Bytes bytes;
            unsigned count=0;
            for(const auto& kv:h.states)if(kv.first<=limit) {
                const auto full=EncodeState(h.room.Key(),kv.second);
                bytes.insert(bytes.end(),full.begin()+kHead,full.end());++count;
            }
            const auto summary=SumStates(h.states,limit);
            CHECK(summary.count==count && summary.hash==terraindig::Fnv1a64(bytes.data(),bytes.size()));
        }
        CHECK(h.room.Shift({1,-32768.,32768.}));
        h.peers={2,3};h.blockedPeer=3;
        a.room.Start(0);b.room.Start(0);Deliver();
        CHECK(h.room.Pending()==2 && !a.game.Count() && !b.game.Count());
        CHECK(h.sendAttempts<=kReplayBurst+1 && a.origin==h.origin && !b.moved);
        const unsigned char changed[]={5};
        h.room.Dig(1,-18432.25,5120.125,13.,2.);
        h.room.PostState(StateChannel::objects,0.,0.,changed,sizeof(changed));
        CHECK(h.room.Shift({2,-40960.,31744.}));
        Deliver();
        CHECK(a.game.Count()==1 && a.states.size()==1 && a.origin==h.origin);
        unsigned ticks=0;
        while(h.room.Pending() && ticks<100) {
            ++ticks;
            if(ticks==6)h.blockedPeer=0;
            const auto prior=h.sendAttempts;
            h.room.RefreshData();
            CHECK(h.sendAttempts-prior<=kReplayPerTick);
            Deliver();
        }
        CHECK(ticks>6 && !h.room.Pending() && h.room.Counts().busy>=6);
        CHECK(Agree(h,a) && Agree(h,b) && h.states==a.states && h.states==b.states);
        CHECK(a.origin==h.origin && b.origin==h.origin);
        CHECK(a.replaced==1 && b.replaced==1);
        const auto before=h.room.Counts().asks;
        h.room.HashRound();Deliver();
        CHECK(h.room.Counts().asks==before);
        // A replay queued for another mission cannot continue after Start.
        h.room.Joined(3);Deliver();CHECK(h.room.Pending()==1);
        h.room.Start(911);a.room.Start(0);b.room.Start(0);Deliver();
        CHECK(!h.room.Pending() && !h.game.Count() && h.states.empty());
        h.room.RefreshData();Deliver();
        CHECK(Agree(h,a) && Agree(h,b) && a.states.empty() && b.states.empty());
        machines.clear();
    }
    std::printf("%s (%d failures)\n",g_fail ? "FAIL" : "ok",g_fail);
    return g_fail ? 1 : 0;
}
