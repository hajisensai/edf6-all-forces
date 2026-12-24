// Offline room of src/streamworld_net.h: a host and its guests in one process, their messages through queues (the game's
// plugin_net is a peer index and a payload). Each machine's game table is a separate sw::Edits fed only by Env::Apply /
// Env::Replace, so "the room agrees" is every machine's game table hashing as the host's, and its final ground sampled
// alike. Covered: the host's digs broadcast; a guest's dig asked of the host and numbered there; a peer joining late
// (the whole table in parts); a lost event repaired by the hash round; a new run clearing the guests; a guest that
// starts before its host (the run it left refused); the roles and the wire's refusals; the TDIG version and the routing;
// the block state events (one sequence with the digs, a guest's report numbered by the host, a late peer, a lost one repaired
// by the hash round, a block's replay order, a new run clearing them, the wire's refusals).
#include "streamworld_net.h"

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
    bool Send(std::uint32_t peer,const Bytes& b) override { Put(peer,b);return true; }
    void Broadcast(const Bytes& b) override { for(std::uint32_t p:peers)Put(p,b); }
    bool SendHost(const Bytes& b) override { Put(hostPeer,b);return true; }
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

std::vector<Machine*> all;
void Deliver() {
    while(!wires.empty()) {
        Wire w=std::move(wires.front());
        wires.pop_front();
        for(Machine* m:all)if(m->id_==w.to)m->room.Receive(w.from,w.bytes.data(),w.bytes.size());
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

int main() {
    // the wire
    {
        static_assert(terraindig::net::kVersion==9,"TDIG v9");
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
    all={&host,&g1,&g2};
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
        for(auto* m:all) {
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
        all.push_back(&g3);
        host.peers={2,3,4};
        g3.room.Start(0);
        Deliver();
        CHECK(g3.states.size()==3 && Agree(host,g3));
        // a new run clears them
        host.room.Start(9);
        CHECK(host.states.empty() && host.cleared>=1 && host.room.States().empty());
        all.pop_back();
    }
    // A big-world mission (tools/bigworld_mission.py): the host's script makes its enemies at a site while the players are
    // spread over the place, one of them joining late, and a machine whose place data is another build's.
    {
        Machine h(11,true),a(12,false),b(13,false),other(14,false);
        a.hostPeer=b.hostPeer=other.hostPeer=11;
        other.data=kData^0xFF;
        all={&h,&a,&b,&other};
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
        // A machine with other data never gets this far (mod_room.h refuses it at the door, tests/mod_room_test.cpp);
        // what it asks for all the same is over its own ground, and refused.
        const std::uint32_t refused=h.room.Counts().dropped;
        CHECK(other.room.Dig(1,site[0],site[1],30.0,9.0)==0 && other.room.PostState(StateChannel::objects,site[0],site[1],fell,1)==0);
        Deliver();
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
        all.clear();
    }
    std::printf("%s (%d failures)\n",g_fail ? "FAIL" : "ok",g_fail);
    return g_fail ? 1 : 0;
}
