// The voxel buildings online (src/voxel_net.h; docs/plan-2026-12-22-voxel-buildings.md §8): a host and its three guests, each
// with its own grids changed by the real core (voxel_core.h), over
//  - a net that loses, doubles and reorders every message, reliable ones too (worse than any there is), and
//  - the room of tests/netbus_fixture.h: the plugin's own channel stack, links that end, origins that move.
// What decides is a comparison of the machines' grids cell by cell (Same), not of the hashes the ledger works with.
// One run, one case: voxel_net_test wire | state | loss <seed> | gap | join | run | bus
#include "voxel_net.h"
#include "voxel_core_fixture.h"
#include "netbus_fixture.h"
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <set>
#include <string>

using namespace voxeltest;
namespace net=crew::voxel::net;
namespace pn=crew::plugin_net;
using net::Bytes;

namespace {

// ---------------------------------------------------------------------------------------------------- a machine's buildings
// One event worked out, in the order voxel_core.h gives at Solve. `choose`: the host's, which says how each island leaves
// (written into the event as it goes); null: as the event says, islands past its room as chips.
using Choose=std::function<Leave(std::size_t island,std::size_t cells)>;
void Play(net::BuildingState& s,net::Event& e,const Choose& choose={}) {
    const Carve& c=e.carve;
    std::size_t island=0;
    const auto leave=[&](std::size_t cells) {
        const std::size_t i=island++;
        if(choose && i<32) {
            const auto l=static_cast<std::uint64_t>(choose(i,cells));
            e.leaves=(e.leaves&~(std::uint64_t{3}<<(2*i)))|l<<(2*i);
        }
        return net::LeaveOf(e.leaves,i);
    };
    const auto join=[&](Grid&& g,const net::BodyPose& at) {
        net::FallenBody b;
        b.at=at;b.at.body=static_cast<BodyId>(s.nextBody++);
        b.grid=std::make_shared<const Grid>(std::move(g));
        s.fallen.push_back(std::move(b));
    };
    auto standing=std::make_shared<Grid>(*s.standing);
    if(c.body!=kStanding) {
        const auto it=std::find_if(s.fallen.begin(),s.fallen.end(),[&](const net::FallenBody& b){return b.at.body==c.body;});
        if(it==s.fallen.end())return;
        if(c.kind==CarveKind::settle) {
            Apply(*standing,c,nullptr);
            it->at=e.at;
            if(c.rest==static_cast<std::uint8_t>(Rest::lie))it->lying=true;
            else {
                if(c.rest==static_cast<std::uint8_t>(Rest::heap))Settle(*standing,*it->grid,e.at.pose,s.lostGround,c.ground,nullptr);
                s.fallen.erase(it);
            }
        } else {
            Grid g=*it->grid;
            const net::BodyPose at=it->at;
            Apply(g,c,nullptr);
            const auto lots=Split(g);
            std::vector<Grid> pieces;
            for(std::size_t i=1;i<lots.size();++i) {
                Grid piece=Extract(g,lots[i],nullptr);
                if(leave(lots[i].size())==Leave::fall)pieces.push_back(std::move(piece));
            }
            if(lots.empty())s.fallen.erase(it);
            else it->grid=std::make_shared<const Grid>(std::move(g));
            for(Grid& piece:pieces)join(std::move(piece),at);
        }
    } else {
        Apply(*standing,c,nullptr);
        LoseGround(*standing,c,&s.lostGround);
    }
    for(;;) {
        const Solved solved=Solve(*standing,s.lostGround);
        if(solved.falling.empty())break;
        std::vector<const std::vector<std::uint32_t>*> drops;
        for(const auto& cells:solved.falling) {
            const Leave l=leave(cells.size());
            if(l==Leave::drop){drops.push_back(&cells);continue;}
            Grid body=Extract(*standing,cells,nullptr);
            if(l==Leave::fall)join(std::move(body),{});
        }
        for(const auto* cells:drops)Drop(*standing,*cells,s.lostGround,c.ground,nullptr);
    }
    s.standing=std::move(standing);
}

bool SameGrid(const Grid& a,const Grid& b) {
    return a.size==b.size && a.cell==b.cell && a.origin==b.origin && a.version==b.version && a.cells==b.cells && a.health==b.health;
}
bool Same(const net::BuildingState& a,const net::BuildingState& b) {
    if(a.nextBody!=b.nextBody || a.lostGround!=b.lostGround || !SameGrid(*a.standing,*b.standing) || a.fallen.size()!=b.fallen.size())return false;
    for(std::size_t i=0;i<a.fallen.size();++i)
        if(a.fallen[i].at.body!=b.fallen[i].at.body || a.fallen[i].lying!=b.fallen[i].lying || !SameGrid(*a.fallen[i].grid,*b.fallen[i].grid))return false;
    return true;
}

constexpr int kKeys=5;
const Grid& Source(BuildingKey key) {
    static const std::vector<Grid> all=[] {
        std::vector<Grid> v;
        for(int i=0;i<kKeys;++i)v.push_back(Office({20+4*i,20+6*(i%3),20},{128,136,128},{-256,-512,768*i}));
        return v;
    }();
    return all[static_cast<std::size_t>(key%kKeys)];
}
// Key(i) % kKeys is i: its source, its distance.
BuildingKey Key(int i) { return (i&1) ? (std::uint64_t{1}<<63)|static_cast<std::uint64_t>(i+kKeys*1000+2) : static_cast<std::uint64_t>(i+kKeys*7); }

struct House {
    net::BuildingState state;
    std::uint32_t seq=0;
    bool here=true;
    // The worker's: what it has not worked out yet.
    std::deque<net::Event> todo;
    bool replacing=false;std::uint32_t replaceSeq=0;std::vector<Bytes> replace;
    net::HashRow row{};
    std::deque<net::HashRow> rows;              // the last ones, this one too
    void Note(BuildingKey k) { row={k,seq,net::HashOfState(state)};rows.push_back(row);if(rows.size()>16)rows.pop_front(); }
    std::vector<net::BodyPose> heard;           // the last poses
};

// A machine: the ledger's Env over whichever net carries it.
class Machine : public net::Env {
public:
    int id=0;
    int perFrame=1000;                          // events the worker does a frame
    int behind=0;                               // its hashes tell of so many events ago
    std::map<BuildingKey,House> houses;
    std::function<bool(int from,std::uint32_t peer,const Bytes&)> send;
    std::function<void(int from,BuildingKey,const Bytes&)> state;
    std::set<BuildingKey> closed;               // by Env
    std::set<BuildingKey> pending;              // host: hit, and no event yet
    std::uint32_t parts=0;                      // the most a building's poses came in
    bool tooMuch=false;                         // its states fit no message
    std::function<std::uint32_t()> hostPeer=[]{return 1u;};
    std::uint32_t peers=0;
    std::function<bool()> host=[this]{return id==0;};
    net::Ledger ledger{*this};
    int wholes=0,replaces=0,poseCalls=0;
    bool ordered=true;                          // no event ever given out of its turn

    bool Host() const noexcept override { return host(); }
    std::uint32_t HostPeer() const noexcept override { return Host() ? 0 : hostPeer(); }
    bool Send(std::uint32_t peer,const Bytes& b) noexcept override { return send(id,peer,b); }
    void Broadcast(const Bytes& b) noexcept override { for(std::uint32_t p=1;p<=peers;++p)send(id,p,b); }
    void BroadcastState(BuildingKey k,std::uint32_t part,const Bytes& b) noexcept override { parts=std::max(parts,part+1);state(id,k,b); }
    void SendHost(const Bytes& b) noexcept override { if(HostPeer()!=0)send(id,HostPeer(),b); }
    House& Of(BuildingKey k) {
        House& h=houses[k];
        if(h.state.standing==nullptr)h.state.standing=std::make_shared<const Grid>(Source(k));
        return h;
    }
    bool Apply(const net::Event& e) override {
        House& h=Of(e.carve.building);
        if(!h.here)return false;
        const std::uint32_t last=!h.todo.empty() ? h.todo.back().carve.seq : h.replacing ? h.replaceSeq : h.seq;
        if(e.carve.seq!=last+1)ordered=false;
        h.todo.push_back(e);
        return true;
    }
    void Poses(BuildingKey k,const std::vector<net::BodyPose>& p) override { Of(k).heard=p;++poseCalls; }
    void Close(BuildingKey k) noexcept override { houses.erase(k);Check(closed.insert(k).second,"closed once"); }
    bool Known(BuildingKey k) const noexcept override { return unknown.count(k)==0; }
    bool Spare(BuildingKey k) const noexcept override { const auto it=houses.find(k);return pending.count(k)==0 && (it==houses.end() || it->second.seq==0); }
    void Raze(BuildingKey k) override { ++razed[k]; }
    bool Heard(std::uint32_t peer,BuildingKey k,const std::vector<Carve>& hits) override {
        if(nowhere.count(k)!=0)return false;
        for(const Carve& c:hits)heardHits.emplace_back(peer,c);
        return true;
    }
    std::map<BuildingKey,int> razed;            // host
    std::vector<std::pair<std::uint32_t,Carve>> heardHits;
    std::set<BuildingKey> nowhere,unknown;
    std::set<BuildingKey> over;                 // of another run, and not answered for yet
    std::map<BuildingKey,int> mended;
    void Over() noexcept override { closed.clear();++wholes;for(const auto& [k,h]:houses)if(h.seq!=0 || h.replacing || !h.todo.empty())over.insert(k); }
    void Whole(BuildingKey k) noexcept override { const bool here=Of(k).here;houses.erase(k);Of(k).here=here;over.erase(k);++mended[k]; }
    std::vector<net::Event> redo;               // host now: what it was given and had not worked out
    std::uint32_t Own(BuildingKey k,std::uint32_t seq,const std::vector<Bytes>& bodies,const std::vector<net::Event>& after) override {
        House& h=Of(k);
        over.erase(k);
        if(h.replacing && seq==0){seq=h.replaceSeq;Check(net::Unpack(h.replace,&h.state),"a state given to Env is good");}
        else if(seq!=0){Check(net::Unpack(bodies,&h.state),"a state given to Env is good");h.todo.clear();}
        if(seq!=0){h.seq=seq;h.replacing=false;h.Note(k);}
        redo.insert(redo.end(),h.todo.begin(),h.todo.end());redo.insert(redo.end(),after.begin(),after.end());
        h.todo.clear();
        return h.seq;
    }
    void Redo() { for(net::Event& e:redo)Check(ledger.Commit(&e),"numbered anew");redo.clear(); }
    bool Replace(BuildingKey k,std::uint32_t seq,const std::vector<Bytes>& bodies) override {
        House& h=Of(k);
        if(!h.here)return false;
        h.todo.clear();
        h.replacing=true;h.replaceSeq=seq;h.replace=bodies;over.erase(k);
        ++replaces;
        return true;
    }
    bool StateOf(BuildingKey k,std::uint32_t* seq,std::vector<Bytes>* bodies) const override {
        const auto it=houses.find(k);
        if(it==houses.end() || it->second.seq==0)return false;
        *seq=it->second.seq;
        if(tooMuch){bodies->clear();return true;}
        return net::Pack(it->second.state,bodies);
    }
    void Hashes(std::vector<net::HashRow>* rows) const override {
        for(const auto& [k,h]:houses)if(h.seq!=0 && !h.replacing && over.count(k)==0)rows->push_back(behind==0 ? h.row : h.rows[h.rows.size()-std::min<std::size_t>(h.rows.size(),static_cast<std::size_t>(behind)+1)]);
    }
    float Distance(std::uint32_t peer,BuildingKey k) const noexcept override { return static_cast<float>((k%kKeys+peer)%kKeys); }

    void Work() {
        for(auto& [k,h]:houses) {
            bool changed=false;
            if(h.replacing) {
                Check(net::Unpack(h.replace,&h.state),"a state given to Env is good");
                h.seq=h.replaceSeq;h.replacing=false;changed=true;
            }
            for(int n=0;n<perFrame && !h.todo.empty();++n) {
                Play(h.state,h.todo.front());
                h.seq=h.todo.front().carve.seq;
                h.todo.pop_front();
                changed=true;
            }
            if(changed)h.Note(k);
        }
    }
    void Here(BuildingKey k,bool here) { Of(k).here=here;if(here)ledger.Here(k); }

    // The host's: a hit worked out on a copy first (its worker), so that the event goes out with its leaves.
    bool Fire(BuildingKey k,Rng& rng,int bias=0) {
        House& h=Of(k);
        while(!h.todo.empty()){Play(h.state,h.todo.front());h.seq=h.todo.front().carve.seq;h.todo.pop_front();h.Note(k);}
        net::Event e;
        const Grid& g=*h.state.standing;
        const int pick=rng.Below(10);
        if(pick<4 && h.state.fallen.size()>(pick==0 ? 0u : 2u)) {     // hit one that fell; a few gather before one settles
            const net::FallenBody& b=h.state.fallen[static_cast<std::size_t>(rng.Below(static_cast<std::int32_t>(h.state.fallen.size())))];
            if(pick==0) {
                do e.carve=RandomEvent(*b.grid,rng);while(e.carve.kind==CarveKind::settle);
                e.carve.body=b.at.body;
            } else {
                e.carve.kind=CarveKind::settle;
                e.carve.body=b.at.body;
                e.carve.rest=static_cast<std::uint8_t>(pick==3 && b.lying ? 1 : pick-1);
                e.at=b.at;
                e.at.pose.position={rng.Below(200)-100,-rng.Below(6)*g.cell.y,rng.Below(200)-100};
            }
        } else if(pick==9) {
            e.carve=Event(CarveKind::undermine,Centre(g,{rng.Below(g.size.x),0,rng.Below(g.size.z)}),static_cast<std::uint16_t>(rng.Below(24)),0,0);
        } else do e.carve=RandomEvent(g,rng);while(e.carve.kind==CarveKind::settle);
        e.carve.building=k;
        e.carve.ground=static_cast<std::int16_t>(rng.Below(3)-1);
        net::BuildingState copy=h.state;
        Play(copy,e,[&](std::size_t,std::size_t cells){return cells<3 ? Leave::chips : static_cast<Leave>((std::max(rng.Below(5)-2,0)+bias)%3);});
        return ledger.Commit(&e);
    }
};

// ---------------------------------------------------------------------------------------------------- the bad net
struct Sent { double at=0;int from=0;std::uint32_t peer=0;std::size_t size=0;std::uint32_t kind=0;BuildingKey building=0;std::uint32_t seq=0; };
class Room {
public:
    std::vector<std::unique_ptr<Machine>> all;
    double now=100,loss=0,twice=0,jitter=0,latency=0.04;
    int hosts=0;
    // Another machine hosts the room from now on. Its peers' numbers: their own, and its own for the first one's.
    void Hosts(int i) {
        hosts=i;
        for(auto& m:all){m->peers=m->id==i ? static_cast<std::uint32_t>(all.size()-1) : 1;m->ledger.RoomChanged();m->ledger.Turned(now);}
        all[static_cast<std::size_t>(i)]->Redo();
    }
    std::vector<Sent> sent;                     // the host's
    std::function<bool(int from,int to,const Bytes&)> lose;    // this one is lost
    explicit Room(int machines,std::uint64_t seed) : rng_{seed} {
        for(int i=0;i<machines;++i) {
            auto m=std::make_unique<Machine>();
            m->id=i;m->peers=i==0 ? static_cast<std::uint32_t>(machines-1) : 1;
            m->send=[this](int from,std::uint32_t peer,const Bytes& b){return Post(from,from!=hosts ? hosts : static_cast<int>(peer)==hosts ? 0 : static_cast<int>(peer),b);};
            m->state=[this](int from,BuildingKey,const Bytes& b){for(int to=0;to<static_cast<int>(all.size());++to)if(to!=hosts)Post(from,to,b);};
            m->host=[this,i]{return i==hosts;};
            all.push_back(std::move(m));
        }
    }
    Machine& operator[](int i) { return *all[static_cast<std::size_t>(i)]; }
    int Count() const { return static_cast<int>(all.size()); }
    bool Post(int from,int to,const Bytes& b) {
        Check(!b.empty() && b.size()<=1024,"every message has bytes and fits a payload");
        if(from==0) {
            Sent s;
            s.at=now;s.peer=static_cast<std::uint32_t>(to);s.size=b.size();
            std::memcpy(&s.kind,b.data()+20,4);
            if(s.kind==1 || s.kind==5){std::memcpy(&s.building,b.data()+24,8);std::memcpy(&s.seq,b.data()+32,4);}
            sent.push_back(s);
        }
        for(int copy=0;copy<(Chance(twice) ? 2 : 1);++copy) {
            if(Chance(loss) || (lose && lose(from,to,b)))continue;
            flying_.push_back({now+latency+jitter*rng_.Below(1000)/1000.0,from,to,b});
        }
        return true;
    }
    void Step() {
        now+=0.016;
        for(auto& m:all)m->Work();
        std::vector<Flying> later,due;
        for(Flying& f:flying_)(f.at<=now ? due : later).push_back(std::move(f));
        flying_=std::move(later);
        std::stable_sort(due.begin(),due.end(),[](const Flying& a,const Flying& b){return a.at<b.at;});
        for(const Flying& f:due)(*this)[f.to].ledger.Receive(f.to!=hosts || f.from==hosts ? 1 : f.from==0 ? static_cast<std::uint32_t>(hosts) : static_cast<std::uint32_t>(f.from),f.bytes.data(),f.bytes.size(),now);
        for(auto& m:all)m->ledger.Tick(now);
    }
    void Run(double seconds) { for(const double until=now+seconds;now<until;)Step(); }
    void Begin(std::uint32_t run) { for(auto& m:all){m->ledger.Begin({7,m->id==0 ? run : 0},now);m->houses.clear();m->over.clear();} }
    bool Agree(int guest) {
        if(guest==hosts)return true;
        for(const auto& [k,h]:(*this)[hosts].houses)if(h.seq!=0) {
            House& o=(*this)[guest].Of(k);
            if((*this)[guest].over.count(k)!=0 || o.seq!=h.seq || !o.todo.empty() || o.replacing || !Same(h.state,o.state))return false;
        }
        for(const auto& [k,o]:(*this)[guest].houses)if(o.seq!=0 && (*this)[hosts].houses.count(k)==0)return false;
        return true;
    }
    bool Agree() { for(int i=0;i<Count();++i)if(!Agree(i))return false;return true; }
    // Seconds until every guest agrees; 1e9: not within `most`.
    double Until(double most) { const double from=now;while(now-from<most){Step();if(Agree())return now-from;}return 1e9; }
    void CheckOrder() { for(auto& m:all)Check(m->ordered,"events are given in their order, none twice"); }
private:
    struct Flying { double at;int from,to;Bytes bytes; };
    bool Chance(double p) { return p>0 && rng_.Below(100000)<p*100000; }
    Rng rng_;
    std::vector<Flying> flying_;
};

// ---------------------------------------------------------------------------------------------------- wire
struct Raw {                                    // bytes written by hand, so the layout is not Encode's word for itself
    Bytes b;
    Raw& N(std::uint64_t v,int n) { for(int i=0;i<n;++i)b.push_back(static_cast<unsigned char>(v>>(8*i)));return *this; }
    Raw& Head(std::uint32_t kind,std::uint32_t run=9,std::uint64_t data=0x1122334455667788ull) { return N(0x42584F56u,4).N(1,4).N(data,8).N(run,4).N(kind,4); }
    Raw& Pose(int body=3) {
        N(static_cast<std::uint64_t>(body),2).N(77,2).N(static_cast<std::uint64_t>(-300),4).N(400,4).N(500,4);
        return N(0,2).N(0,2).N(0,2).N(32767,2).N(static_cast<std::uint64_t>(-150),2).N(0,2).N(4000,2).N(0,2).N(250,2).N(0,2);
    }
    Raw& Carve(int kind,int body=0,int rest=0,std::uint64_t building=42,std::uint32_t seq=5,std::int32_t x=-1000,int ground=2,std::uint64_t leaves=0x9) {
        N(building,8).N(seq,4).N(static_cast<std::uint64_t>(body),2).N(static_cast<std::uint64_t>(kind),1).N(static_cast<std::uint64_t>(rest),1);
        N(static_cast<std::uint64_t>(x),4).N(20,4).N(30,4);
        for(std::size_t i=0;i<kMaterials;++i)N(i+1,2);
        return N(600,2).N(0xAABBCCDDu,4).N(static_cast<std::uint64_t>(ground),2).N(leaves,8);
    }
};
bool Takes(const Raw& r) {
    net::Message m;
    const bool ok=net::Decode(r.b.data(),r.b.size(),&m);
    if(ok)Check(net::Encode(m)==r.b,"what decodes encodes to the same bytes");
    return ok;
}
Raw Part(std::uint32_t total,std::uint32_t first,std::size_t bytes,int body=0,int bodies=1,std::uint32_t seq=5) {
    Raw r;
    r.Head(5).N(42,8).N(seq,4).N(static_cast<std::uint64_t>(body),2).N(static_cast<std::uint64_t>(bodies),2).N(total,4).N(first,4);
    r.b.resize(r.b.size()+bytes,0x5A);
    return r;
}
int Wire() {
    net::Message m;
    Raw carve;carve.Head(1).Carve(1);
    Check(carve.b.size()==84 && Takes(carve) && net::Decode(carve.b.data(),carve.b.size(),&m),"a blast");
    const Carve& c=m.event.carve;
    Check(m.key.data==0x1122334455667788ull && m.key.run==9 && c.building==42 && c.seq==5 && c.kind==CarveKind::blast && c.centre==Int3{-1000,20,30} &&
          c.reach[0]==1 && c.reach[kMaterials-1]==kMaterials && c.damage==600 && c.seed==0xAABBCCDDu && c.ground==2 && m.event.leaves==9,"a blast's fields");
    Raw settle;settle.Head(1).Carve(5,3,1).Pose(3);
    Check(settle.b.size()==120 && Takes(settle) && net::Decode(settle.b.data(),settle.b.size(),&m) && m.event.at.pose.position==Int3{-300,400,500} &&
          m.event.at.motion.linear[0]==-1.5f && m.event.at.motion.angular[1]==0.25f && m.event.at.frame==77,"a settle with its pose");
    Check(Takes(Raw{}.Head(1).Carve(6)) && Takes(Raw{}.Head(1).Carve(1,0,0,42,5,-1000,-1)) && Takes(Raw{}.Head(2).N(42,8).N(5,4).N(1,4).Pose()) &&
          Takes(Raw{}.Head(3).N(0,4)) && Takes(Raw{}.Head(3).N(1,4).N(42,8).N(5,4).N(99,8)) && Takes(Raw{}.Head(4).N(42,8).N(0,4)) &&
          Takes(Raw{}.Head(6).N(8,4)) && Takes(Raw{}.Head(7).N(2,4).N(42,8).N(43,8)) && Takes(Raw{}.Head(8).N(42,8)) && Takes(Raw{}.Head(6,0).N(0,4)) && Takes(Part(976,0,976)) && Takes(Part(977,976,1)),"one of each kind");
    // What there cannot be, each its own way.
    const std::pair<const char*,Raw> bad[]{
        {"run 0",Raw{}.Head(1,0).Carve(1)},{"kind 0",Raw{}.Head(0).N(0,4)},{"kind 9",Raw{}.Head(9).N(0,4)},{"nothing closed",Raw{}.Head(7).N(0,4)},{"closed said to be more",Raw{}.Head(7).N(2,4).N(42,8)},{"building 0 closed",Raw{}.Head(7).N(1,4).N(0,8)},{"building 0 refused",Raw{}.Head(8).N(0,8)},
        {"carve kind 0",Raw{}.Head(1).Carve(0)},{"carve kind 7",Raw{}.Head(1).Carve(7)},{"no building",Raw{}.Head(1).Carve(1,0,0,0)},
        {"seq 0",Raw{}.Head(1).Carve(1,0,0,42,0)},{"centre far off",Raw{}.Head(1).Carve(1,0,0,42,5,0x7FFFFFFF)},{"centre far off, low",Raw{}.Head(1).Carve(1,0,0,42,5,-0x7FFFFFFF)},
        {"ground -2",Raw{}.Head(1).Carve(1,0,0,42,5,0,-2)},{"ground 4096",Raw{}.Head(1).Carve(1,0,0,42,5,0,4096)},
        {"a leave of 3",Raw{}.Head(1).Carve(1,0,0,42,5,0,0,0xCull)},{"the last leave of 3",Raw{}.Head(1).Carve(1,0,0,42,5,0,0,0xC000000000000000ull)},
        {"a blast with a rest",Raw{}.Head(1).Carve(1,0,1)},{"a blast with a pose",Raw{}.Head(1).Carve(1).Pose()},{"a settle without",Raw{}.Head(1).Carve(5,3,1)},
        {"a settle of the standing",Raw{}.Head(1).Carve(5,0,1).Pose(0)},{"a settle with another's pose",Raw{}.Head(1).Carve(5,3,1).Pose(4)},
        {"a rest of 3",Raw{}.Head(1).Carve(5,3,3).Pose(3)},{"a fallen body undermined",Raw{}.Head(1).Carve(6,3)},
        {"no poses",Raw{}.Head(2).N(42,8).N(5,4).N(0,4)},{"poses said to be more",Raw{}.Head(2).N(42,8).N(5,4).N(2,4).Pose()},
        {"poses said to be 2^32-1",Raw{}.Head(2).N(42,8).N(5,4).N(0xFFFFFFFFu,4).Pose()},{"the standing body's pose",Raw{}.Head(2).N(42,8).N(5,4).N(1,4).Pose(0)},
        {"hashes said to be more",Raw{}.Head(3).N(2,4).N(42,8).N(5,4).N(99,8)},{"a hash at seq 0",Raw{}.Head(3).N(1,4).N(42,8).N(0,4).N(99,8)},
        {"ask for no building",Raw{}.Head(4).N(0,8).N(0,4)},{"a hello cut short",Raw{}.Head(6).N(0,3)},
        {"a part of nothing",Part(0,0,0)},{"a part past the end",Part(976,976,1)},{"a part too short",Part(1952,0,975)},{"a part between parts",Part(1952,1,976)},
        {"a last part too long",Part(977,976,2)},{"a state too big",Part((4u<<20)+1,0,976)},{"body past the bodies",Part(976,0,976,1,1)},{"no bodies",Part(976,0,976,0,0)},
        {"too many bodies",Part(976,0,976,0,257)},{"a state at seq 0",Part(976,0,976,0,1,0)}};
    for(const auto& [what,raw]:bad)Check(!Takes(raw),what);
    Raw still;still.Head(2).N(42,8).N(5,4).N(1,4).Pose();
    std::memset(still.b.data()+40+16,0,8);
    Check(!Takes(still),"a pose without a rotation");
    for(const Raw* r:{&carve,&settle})for(std::size_t n=0;n<=r->b.size()+1;++n)if(n!=r->b.size()) {
        Raw cut=*r;cut.b.resize(n);
        Check(!Takes(cut),"cut short or too long");
    }
    for(const std::size_t at:{0,4}){Raw r=carve;r.b[at]^=1;Check(!Takes(r),"another magic or version");}
    Check(!net::Decode(nullptr,100,&m) && !net::Decode(carve.b.data(),carve.b.size(),nullptr),"no bytes");
    Check(net::StateKind(Raw{}.Head(2).N(42,8).N(5,4).N(1,4).Pose().b.data(),76) && !net::StateKind(carve.b.data(),carve.b.size()) && !net::StateKind(carve.b.data(),3),"only poses come as state");
    // What Encode will not send.
    net::Message p;
    p.kind=net::Kind::poses;p.key={7,9};p.building=42;p.seq=5;p.poses.resize(24);
    for(auto& b:p.poses)b.body=1;
    Check(net::Encode(p).size()==40+24*36,"every moving body of the room in one message");
    p.poses[3].motion.linear[1]=std::numeric_limits<float>::quiet_NaN();
    Check(net::Encode(p).empty(),"no number");
    p.poses[3].motion.linear[1]=1e30f;
    Check(!net::Encode(p).empty() && net::Decode(net::Encode(p).data(),net::Encode(p).size(),&m) && m.poses[3].motion.linear[1]==327.67f,"too fast: as fast as it says");
    p.poses.resize(28,p.poses[0]);
    Check(net::Encode(p).empty(),"too many poses");
    // Bytes turned at random: none crashes, and whatever is taken is what its bytes say.
    Rng rng{11};
    const Raw from[]{carve,settle,Raw{}.Head(2).N(42,8).N(5,4).N(2,4).Pose().Pose(4),Raw{}.Head(3).N(1,4).N(42,8).N(5,4).N(99,8),Part(977,976,1)};
    int taken=0;
    for(int i=0;i<400000;++i) {
        Raw r=from[rng.Below(5)];
        for(int k=rng.Below(4);k>=0;--k)r.b[static_cast<std::size_t>(rng.Below(static_cast<std::int32_t>(r.b.size())))]=static_cast<unsigned char>(rng.Next());
        if(rng.Below(8)==0)r.b.resize(static_cast<std::size_t>(rng.Below(130)));
        taken+=Takes(r);
    }
    Check(taken>10000 && taken<390000,"the turned bytes are taken now and refused then");
    return Done("voxel_net wire");
}

// ---------------------------------------------------------------------------------------------------- state
void Put32At(Bytes& b,std::size_t at,std::uint32_t v) { for(int i=0;i<4;++i)b[at+static_cast<std::size_t>(i)]=static_cast<unsigned char>(v>>(8*i)); }
int State() {
    // A building shot at until it has all there is: lost ground, fallen bodies, one lying, a highest number that is gone.
    net::BuildingState s;
    s.standing=std::make_shared<const Grid>(Source(1));
    s.lostGround={3,40,41};
    for(const BodyId id:{BodyId{2},BodyId{5}}) {
        net::FallenBody b;
        b.at.body=id;b.at.pose.position={10,-20,30};b.lying=id==5;
        Grid g=Blank({4,4,4});
        Fill(g,{1,1,1},{3,3,3},Solid(Material::slab));
        b.grid=std::make_shared<const Grid>(g);
        s.fallen.push_back(b);
    }
    s.nextBody=9;
    std::vector<Bytes> bodies;
    net::BuildingState back;
    Check(net::Pack(s,&bodies) && bodies.size()==3 && net::Unpack(bodies,&back) && Same(s,back) && back.nextBody==9 && back.fallen[1].lying,"a state there and back");
    const Bytes own=Encode(*s.standing);
    Check(bodies[0].size()==8+12+own.size() && std::equal(own.begin(),own.end(),bodies[0].begin()+20) && bodies[0][0]==9 && bodies[0][4]==3 && bodies[0][8]==3 && bodies[0][12]==40,
          "the standing one: the next number, the lost columns, the grid's own bytes");
    // Every part of it is in the hash.
    const std::uint64_t hash=net::HashOfState(s);
    Check(hash==net::HashOfState(back),"the same state, the same hash");
    const auto other=[&](auto change,const char* what){net::BuildingState t=s;change(t);Check(net::HashOfState(t)!=hash,what);};
    other([](auto& t){t.nextBody=10;},"the next number is in the hash");
    other([](auto& t){t.lostGround.pop_back();},"the lost ground is in the hash");
    other([](auto& t){t.fallen[1].lying=false;},"a body at rest is in the hash");
    other([](auto& t){t.fallen.pop_back();},"a body gone is in the hash");
    other([](auto& t){t.fallen[1].at.body=6;},"a body's number is in the hash");
    other([](auto& t){Grid g=*t.fallen[0].grid;g.health[21]=7;t.fallen[0].grid=std::make_shared<const Grid>(g);},"a fallen body's cells are in the hash");
    // What Pack refuses, and Unpack.
    const auto no=[&](auto change,const char* what){net::BuildingState t=s;change(t);std::vector<Bytes> b;Check(!net::Pack(t,&b) && b.empty(),what);};
    no([](auto& t){t.standing.reset();},"nothing standing");
    no([](auto& t){t.lostGround={41,40};},"columns out of order");
    no([](auto& t){t.lostGround={1u<<20};},"a column outside");
    no([](auto& t){t.nextBody=5;},"a number past the next");
    no([](auto& t){std::swap(t.fallen[0],t.fallen[1]);},"bodies out of order");
    no([](auto& t){t.fallen[0].grid.reset();},"a body of nothing");
    no([](auto& t){Grid g=*t.fallen[0].grid;g.cells[21]|=kAnchored;t.fallen[0].grid=std::make_shared<const Grid>(g);},"an anchor in a fallen body");
    no([](auto& t){t.fallen.resize(300,t.fallen[0]);},"too many bodies");
    const auto bad=[&](auto change,const char* what){std::vector<Bytes> b=bodies;change(b);net::BuildingState t;Check(!net::Unpack(b,&t) && t.standing==nullptr,what);};
    bad([](auto& b){b.clear();},"no body");
    bad([](auto& b){Put32At(b[0],0,0);},"next number 0");
    bad([](auto& b){Put32At(b[0],0,5);},"next number given already");
    bad([](auto& b){Put32At(b[0],0,65537);},"next number past the last");
    bad([](auto& b){Put32At(b[0],4,0xFFFFFFFFu);},"more columns than bytes");
    bad([](auto& b){Put32At(b[0],4,2);},"a column too few");
    bad([](auto& b){Put32At(b[0],12,3);},"a column twice");
    bad([](auto& b){Put32At(b[0],16,1u<<20);},"a column that is none");
    bad([](auto& b){b[0].push_back(0);},"trailing bytes");
    bad([](auto& b){b[1].resize(20);},"a pose cut short");
    bad([](auto& b){b[1][36]=2;},"lying that is no yes or no");
    bad([](auto& b){std::swap(b[1],b[2]);},"bodies out of order, read");
    Rng rng{5};
    for(int i=0;i<20000;++i) {
        std::vector<Bytes> b=bodies;
        Bytes& one=b[static_cast<std::size_t>(rng.Below(3))];
        one[static_cast<std::size_t>(rng.Below(std::min<std::int32_t>(90,static_cast<std::int32_t>(one.size()))))]=static_cast<unsigned char>(rng.Next());
        net::BuildingState t;
        std::vector<Bytes> again;
        if(net::Unpack(b,&t))Check(net::Pack(t,&again) && again==b,"a state that is read is written the same");
    }
    return Done("voxel_net state");
}

// ---------------------------------------------------------------------------------------------------- loss
int Loss(std::uint64_t seed) {
    // A fifth of everything lost, a tenth doubled, all of it out of order, for as long as it lasts; the workers behind; one
    // guest walks away from its buildings and back.
    Room room(4,seed);
    room.loss=0.2;room.twice=0.1;room.jitter=0.3;
    room[0].perFrame=2;room[1].perFrame=1;room[3].perFrame=2;
    room.Begin(1000);
    Rng rng{seed*977+3};
    std::uint32_t events=0;
    std::size_t bodies=0,lost=0,rubble=0;       // the most there were
    bool gone=false;
    for(int frame=0;frame<2500;++frame) {
        if(rng.Below(5)==0)events+=room[0].Fire(Key(rng.Below(kKeys)),rng,static_cast<int>(seed%4==3));
        if(rng.Below(40)==0)room[2].Here(Key(rng.Below(kKeys)),rng.Below(2)==0);
        std::vector<net::BodyPose> poses(1);
        poses[0].body=1;
        room[0].ledger.Poses(Key(0),poses,room.now);
        room.Step();
        if(frame%100==0)for(const auto& [k,h]:room[0].houses) {
            bodies=std::max(bodies,h.state.fallen.size());lost=std::max(lost,h.state.lostGround.size());
            gone=gone || h.state.nextBody-1>h.state.fallen.size();
            for(const Cell c:h.state.standing->cells)rubble+=MaterialOf(c)==Material::rubble;
        }
    }
    Check(events>300 && bodies>0 && gone && lost>0 && rubble>0,"all there is happened: bodies that fell and went, lost ground, rubble");
    for(int i=0;i<kKeys;++i)room[2].Here(Key(i),true);
    const double took=room.Until(120);
    Check(took<1e9,"every guest has the host's grids, cell by cell");
    room.CheckOrder();
    for(int i=1;i<4;++i)Check(room[i].ledger.Counted().repeated>0 && room[i].ledger.Counted().states>0,"the net was as bad as it should be");
    // Of the room, not of each: a pose is taken by who has that very body just then, which is the seed's luck.
    Check(room[1].poseCalls+room[2].poseCalls+room[3].poseCalls>0,"and places of what falls came through it");
    // And it stays so: nothing is asked for once all agree and nothing is lost.
    room.loss=room.twice=0;room.jitter=0;
    room.Run(12);
    const std::uint32_t asks=room[1].ledger.Counted().asks+room[2].ledger.Counted().asks+room[3].ledger.Counted().asks;
    room.Run(25);
    Check(room.Agree() && asks==room[1].ledger.Counted().asks+room[2].ledger.Counted().asks+room[3].ledger.Counted().asks,"quiet when all agree");
    for(int i=1;i<4;++i)Check(room[i].ledger.Counted().mismatches==0,"the same integers made the same grids: no hash ever differed");
    std::printf("loss %llu: %u events, agreed %.1f s after the last\n",static_cast<unsigned long long>(seed),events,took);
    std::printf("  at most %zu bodies and %zu columns of lost ground of a building, %zu cells of rubble seen\n",bodies,lost,rubble);
    return Done("voxel_net loss");
}

// ---------------------------------------------------------------------------------------------------- gap
bool IsCarve(const Bytes& b,std::uint32_t* seq) {
    std::uint32_t kind=0;
    std::memcpy(&kind,b.data()+20,4);
    if(kind!=1)return false;
    std::memcpy(seq,b.data()+32,4);
    return true;
}
int Gap() {
    const BuildingKey k=Key(0);
    std::uint32_t seq=0;
    Rng rng{21};
    {   // One event lost: later ones wait, are not applied, and the building is asked for after a second, not before.
        Room room(4,1);room.Begin(5);room.Run(0.2);
        room.lose=[&](int,int to,const Bytes& b){return to==2 && IsCarve(b,&seq) && seq==3;};
        for(int i=0;i<6;++i){room[0].Fire(k,rng);room.Run(0.1);}
        room.Run(0.1);
        Check(room.Agree(1) && room.Agree(3) && !room.Agree(2) && room[2].houses[k].seq==2 && room[2].ledger.Counted().asks==0,"nothing goes past the missing one");
        const double took=room.Until(3);
        Check(took<1.2 && room[2].ledger.Counted().asks==1 && room[2].replaces==1,"asked once, after a second");
        room.CheckOrder();
    }
    {   // The last one lost: nothing comes after it to tell, the hashes do.
        Room room(4,2);room.Begin(5);room.Run(0.2);
        room[0].Fire(k,rng);room.Run(0.2);
        room.lose=[&](int,int to,const Bytes& b){return to==1 && IsCarve(b,&seq) && seq==2;};
        room[0].Fire(k,rng);room.Run(1.5);
        Check(!room.Agree(1) && room[1].ledger.Counted().asks==0,"nobody knows yet");
        Check(room.Until(11)<11,"the next hashes tell");
    }
    {   // One late by less than a second: no state, only the order put right.
        Room room(2,3);room.Begin(5);room.Run(0.2);
        Bytes held;
        room.lose=[&](int,int,const Bytes& b){if(!IsCarve(b,&seq) || seq!=1 || !held.empty())return false;held=b;return true;};
        for(int i=0;i<3;++i)room[0].Fire(k,rng);
        room.Run(0.5);
        Check(room[1].Of(k).seq==0,"the second and third wait");
        room[1].ledger.Receive(1,held.data(),held.size(),room.now);
        room.Run(0.1);
        Check(room.Agree() && room[1].ledger.Counted().asks==0 && room[1].replaces==0,"late, in order, without a state");
        room[1].ledger.Receive(1,held.data(),held.size(),room.now);
        room.Run(2);
        Check(room.Agree() && room[1].ledger.Counted().repeated==1 && room[1].ordered,"heard again: dropped");
    }
    {   // More wait than there is room for: asked at once, and what was let go comes after the state.
        Room room(2,4);room.Begin(5);room.Run(0.2);
        room.lose=[&](int,int,const Bytes& b){return IsCarve(b,&seq) && seq==1;};
        for(int i=0;i<60;++i)room[0].Fire(k,rng);
        room.Run(0.3);
        Check(room[1].ledger.Counted().asks==1,"asked before the second is over");
        Check(room.Until(2)<2,"all of the sixty are there");
        room.CheckOrder();
    }
    {   // The same, and the first comes after all before the state: those let go are not forgotten.
        Room room(2,14);room.Begin(5);room.Run(0.2);
        Bytes held;
        room.lose=[&](int,int,const Bytes& b){if(b[20]==5)return true;if(!IsCarve(b,&seq) || seq!=1)return false;held=b;return true;};
        for(int i=0;i<60;++i)room[0].Fire(k,rng);
        room.Run(0.1);
        room[1].ledger.Receive(1,held.data(),held.size(),room.now);
        Check(room[1].ledger.Counted().applied==33,"the nearest thirty-two were kept");
        room.lose=nullptr;
        Check(room.Until(5)<5,"the sixty without waiting for the next hashes");
        room.CheckOrder();
    }
    {   // A state, and what waited for it: used at once, though the host's own events after the state never come.
        Room room(2,15);room.Begin(5);room.Run(0.2);
        room.lose=[&](int,int,const Bytes& b){return b[20]==5 || (IsCarve(b,&seq) && seq==1);};
        room[0].Fire(k,rng);room[0].Work();
        std::vector<Bytes> bodies;
        Check(room[0].houses[k].seq==1 && net::Pack(room[0].houses[k].state,&bodies),"the state after the first");
        for(int i=0;i<3;++i)room[0].Fire(k,rng);
        room.Run(1.3);
        Check(room[1].Of(k).seq==0 && room[1].ledger.Counted().asks==1,"three wait, asked");
        room.lose=[](int,int,const Bytes&){return true;};
        net::Message m;
        m.kind=net::Kind::state;m.key={7,5};m.part.building=k;m.part.seq=1;m.part.bodies=static_cast<std::uint16_t>(bodies.size());
        for(std::size_t i=0;i<bodies.size();++i)for(std::size_t at=0;at<bodies[i].size();at+=net::kPartBytes) {
            m.part.body=static_cast<BodyId>(i);m.part.total=static_cast<std::uint32_t>(bodies[i].size());m.part.first=static_cast<std::uint32_t>(at);
            const std::size_t end=std::min(bodies[i].size(),at+net::kPartBytes);
            m.part.bytes.assign(bodies[i].begin()+static_cast<std::ptrdiff_t>(at),bodies[i].begin()+static_cast<std::ptrdiff_t>(end));
            const Bytes b=net::Encode(m);
            room[1].ledger.Receive(1,b.data(),b.size(),room.now);
        }
        room[1].Work();
        Check(room[1].replaces==1 && room.Agree(),"the state and the three");
        room.CheckOrder();
    }
    {   // A grid that went another way, at the same seq: found by the hash, put right, and only there.
        Room room(4,5);room.Begin(5);room.Run(0.2);
        for(int i=0;i<4;++i)room[0].Fire(k,rng);
        room.Run(0.5);
        House& h=room[3].houses[k];
        Grid g=*h.state.standing;
        g.health[g.Index(5,0,5)]^=1;
        h.state.standing=std::make_shared<const Grid>(g);
        h.row.hash=net::HashOfState(h.state);
        Check(!room.Agree(3) && room.Until(11)<11,"a grid that differs is replaced");
        Check(room[3].ledger.Counted().mismatches==1 && room[3].replaces==1 && room[1].replaces==0 && room[2].replaces==0,"once, and nobody else's");
        // And with fire that never stops: the guest's own hashes along the way are kept to compare.
        g=*h.state.standing;
        g.health[g.Index(5,0,5)]^=1;
        h.state.standing=std::make_shared<const Grid>(g);
        h.row.hash=net::HashOfState(h.state);
        room[0].behind=5;                       // the host's worker behind: its hashes are of a seq the guest is long past
        bool still=true;                        // away from the cell that differs, or it is shot away and all is well again
        for(int i=0;i<700;++i) {
            net::Event e;
            e.carve=Event(CarveKind::blast,Centre(g,{g.size.x-1,g.size.y-1,g.size.z-1}),1,1,static_cast<std::uint32_t>(i));
            e.carve.building=k;
            Check(room[0].ledger.Commit(&e),"a hit at the far corner");
            still=still && (room[3].replaces==2 || !SameGrid(*room[3].houses[k].state.standing,*room[0].houses[k].state.standing));
            room.Step();
        }
        Check(still,"it differed until it was replaced");
        room[0].behind=0;
        Check(room[3].ledger.Counted().mismatches==2 && room[3].replaces==2,"found while the shooting goes on");
        Check(room.Until(2)<2,"and right after it");
    }
    {   // A building not here keeps its events, and a state; both are applied when it comes.
        Room room(3,6);room.Begin(5);room.Run(0.2);
        room[0].Fire(k,rng);room.Run(0.2);
        room[1].Here(k,false);room[2].Here(k,false);
        room.lose=[&](int,int to,const Bytes& b){return to==2 && IsCarve(b,&seq) && seq==4;};
        for(int i=0;i<9;++i){room[0].Fire(k,rng);room.Run(0.05);}
        room.Run(3);
        Check(room[1].houses[k].seq==1 && room[2].houses[k].seq==1 && room[2].ledger.Counted().states==1,"away: nothing changes");
        room[1].Here(k,true);room[2].Here(k,true);
        room.Run(0.05);
        Check(room.Agree() && room[1].replaces==0 && room[2].replaces==1,"back: all of it at once");
        room.CheckOrder();
    }
    {   // Poses: only of the seq the guest is at; one ahead waits for its events; ten a second.
        Room room(2,7);room.Begin(5);room.Run(0.2);
        room[0].Fire(k,rng);room.Run(0.2);
        std::vector<net::BodyPose> one(1);
        one[0].body=1;one[0].frame=1;
        Bytes early;
        room.lose=[&](int,int,const Bytes& b){if(IsCarve(b,&seq) && seq==2 && early.empty()){early=b;return true;}return false;};
        room[0].Fire(k,rng);
        one[0].frame=2;room[0].ledger.Poses(k,one,room.now);
        room.Run(0.2);
        Check(room[1].poseCalls==0,"poses ahead of their event wait");
        room[1].ledger.Receive(1,early.data(),early.size(),room.now);
        Check(room[1].poseCalls==1 && room[1].houses[k].heard[0].frame==2,"and come with it");
        net::Message old;
        old.kind=net::Kind::poses;old.key={7,5};old.building=k;old.seq=1;old.poses=one;
        const Bytes late=net::Encode(old);
        room[1].ledger.Receive(1,late.data(),late.size(),room.now);
        Check(room[1].poseCalls==1,"poses from before an event are none any more");
        const std::size_t was=room.sent.size();
        for(int i=0;i<625;++i){room[0].ledger.Poses(k,one,room.now);room.Step();}
        const auto count=std::count_if(room.sent.begin()+static_cast<std::ptrdiff_t>(was),room.sent.end(),[](const Sent& s){return s.kind==2;});
        Check(count>=99 && count<=102,"ten a second");
    }
    {   // States that cannot be, from the host itself: refused, and the building is asked for again.
        Room room(2,9);room.Begin(5);room.Run(0.2);
        bool states=false;
        room.lose=[&](int,int,const Bytes& b){return (IsCarve(b,&seq) && seq==1) || (!states && b[20]==5);};
        room[0].Fire(k,rng);room[0].Fire(k,rng);
        room.Run(1.3);
        Check(room[1].ledger.Counted().asks==1,"asked");
        net::Message m;
        m.kind=net::Kind::state;m.key={7,5};m.part.building=k;m.part.seq=2;m.part.bodies=256;m.part.total=net::kMostStateBytes;
        m.part.bytes.resize(net::kPartBytes);
        const auto give=[&] {const Bytes b=net::Encode(m);Check(!b.empty(),"a part");room[1].ledger.Receive(1,b.data(),b.size(),room.now);};
        give();
        Check(room[1].ledger.Counted().refused==0,"as much as a state may be");
        m.part.body=1;m.part.total=net::kPartBytes;give();
        Check(room[1].ledger.Counted().refused==1,"all bodies together too much");
        m.part.body=0;m.part.bodies=1;give();
        Check(room[1].ledger.Counted().refused==2 && room[1].replaces==0,"whole, and no state");
        states=true;
        Check(room.Until(5)<5 && room[1].replaces==1,"the good one after it");
    }
    {   // Not the sender's to send.
        Room room(3,8);room.Begin(5);room.Run(0.2);
        room[0].Fire(k,rng);room.Run(0.2);
        net::Message m;
        m.kind=net::Kind::carve;m.key={7,5};
        m.event.carve=Event(CarveKind::blast,Centre(Source(k),{5,5,5}),80,0,1);
        m.event.carve.building=k;m.event.carve.seq=2;
        const Bytes b=net::Encode(m);
        room[1].ledger.Receive(2,b.data(),b.size(),room.now);
        room[0].ledger.Receive(2,b.data(),b.size(),room.now);
        room.Run(0.1);
        Check(!b.empty() && room.Agree() && room[1].houses[k].seq==1 && room[1].ledger.Counted().refused==1 && room[0].ledger.Counted().refused==1,"another guest's event");
        m.key.data=8;
        const Bytes map=net::Encode(m);
        room[1].ledger.Receive(1,map.data(),map.size(),room.now);
        Check(room[1].houses[k].seq==1 && room[1].ledger.Counted().elsewhere==1,"another map's event");
        net::Event mine;
        mine.carve=m.event.carve;
        Check(!room[1].ledger.Commit(&mine) && mine.carve.seq==2,"a guest commits nothing");
        mine.carve.ground=9999;
        const std::size_t was=room.sent.size();
        Check(!room[0].ledger.Commit(&mine) && room[0].houses[k].todo.empty() && room.sent.size()==was,"an event no message can hold is not applied either");
    }
    return Done("voxel_net gap");
}

// ---------------------------------------------------------------------------------------------------- closed
// A building that one machine cannot have is nobody's: the stock's on all of them, said till everybody has heard.
int Closed() {
    const BuildingKey k=Key(0),o=Key(1);
    Rng rng{61};
    std::uint32_t seq=0;
    {   // The host's word, one guest's lost: the next round has it. What comes of the building after that is nothing.
        Room room(4,61);room.Begin(5);room.Run(0.2);
        for(int i=0;i<4;++i){room[0].Fire(k,rng);room[0].Fire(o,rng);}
        room.Run(0.3);
        room.lose=[](int,int to,const Bytes& b){return to==2 && b[20]==7;};
        room[0].ledger.Close(k);room[0].houses.erase(k);
        room.Run(0.2);
        Check(room[1].closed.count(k)==1 && room[3].closed.count(k)==1 && room[2].closed.empty(),"heard at once, but for one");
        net::Event e;
        e.carve=Event(CarveKind::blast,{},16,0,1);e.carve.building=k;
        Check(!room[0].ledger.Commit(&e),"nothing more is said of it");
        net::Message late;
        late.kind=net::Kind::carve;late.key={7,5};late.event=e;late.event.carve.seq=5;
        const Bytes b=net::Encode(late);
        room[1].ledger.Receive(1,b.data(),b.size(),room.now);
        room.Run(0.1);
        Check(!b.empty() && room[1].houses.count(k)==0,"nor heard");
        room.lose=nullptr;
        room.Run(11);
        Check(room[2].closed.count(k)==1 && room.Agree() && room[2].Of(o).seq==4,"the next round, and the other building as it was");
        // Who comes later knows before anything else; a new run knows nothing of it.
        room[3].ledger.Begin({7,0},room.now);room[3].houses.clear();room[3].closed.clear();
        room.Run(12);
        Check(room[3].closed.count(k)==0,"it left that run");
        room[0].ledger.Begin({7,6},room.now);room[0].houses.clear();
        room[0].Fire(k,rng);
        Check(room.Until(12)<12 && room[1].wholes==1 && room[3].Of(k).seq==1,"another run, another building");
        room[0].ledger.Close(k);room[0].houses.erase(k);
        room.lose=nullptr;
        room[2].ledger.RoomChanged();room[0].ledger.Joined(2);
        room.Run(0.5);
        Check(room[2].closed.count(k)==1,"told again to who comes");
    }
    for(const bool late:{false,true}) {     // The whole of a building asked for that nothing is broken of: so it is, whole again, and not asked for on and on.
        Room room(3,63);room.Begin(5);room.Run(0.2);
        int asked=0;
        room.lose=[&](int from,int,const Bytes& b){asked+=from==2 && b[20]==4;return false;};
        room[2].ledger.Refetch(k);
        if(late)room[0].Fire(k,rng);        // broken this very moment
        room.Run(0.5);
        Check(late || room[2].mended[k]==1,"whole, by the host's word");
        const int was=asked;
        room.Run(12);
        Check(was>=1 && asked==was,"and that was all there was to ask");
        room[0].Fire(k,rng);
        Check(room.Until(3)<3 && room[2].Of(k).seq==(late ? 2u : 1u),"what is broken of it after that is heard");
    }
    {   // A guest that is to fell a building it knows nothing of asks whose it is; its word lost twice.
        Room room(4,62);room.Begin(5);room.Run(0.2);
        for(int i=0;i<4;++i)room[0].Fire(k,rng);
        room.Run(0.3);
        room[2].ledger.Refetch(k);
        room[0].Fire(k,rng);
        room.Run(0.5);
        Check(room.Until(3)<3 && room[2].replaces==1 && room[2].closed.empty() && room[1].replaces==0,"its state, once");
        room[2].ledger.Fate(k);
        room.Run(4);
        Check(room[2].closed.empty() && room[0].closed.empty() && room[0].razed[k]>=2,"one it has events of comes down by the host's, who is asked for them");
        room[2].ledger.Fated(k);
        room.Run(1);
        const int razed=room[0].razed[k];
        room.Run(7);
        Check(room[0].razed[k]==razed,"till they are there");
        // Hit on the host, and nothing said yet: no answer but the event.
        int asked=0;
        room[0].pending.insert(o);
        room.lose=[&](int from,int,const Bytes& b){asked+=from==2 && b[20]==8;return from==2 && b[20]==8 && asked<=2;};
        room[2].ledger.Fate(o);
        room.Run(10);
        Check(asked>=3 && room[2].closed.empty() && room[0].closed.empty(),"asked again, and not the stock's");
        room[0].Fire(o,rng);
        room.Run(0.5);
        room[2].ledger.Fated(o);
        const int was=asked;
        room.Run(7);
        Check(asked==was && room[2].Of(o).seq==1,"the event was the answer");
        const BuildingKey n=Key(2);
        room[2].ledger.Fate(n);
        room.Run(1);
        for(int i=0;i<4;++i)Check(room[i].closed.count(n)==1,"the stock's to fell, on every machine");
    }
    {   // What a guest says of a building this map has not is not kept, nor passed on; its hellos are answered once a second.
        Room room(3,63);room.Begin(5);room.Run(0.2);
        for(int i=0;i<4;++i)room[0].Fire(k,rng);
        room.Run(1.5);
        room[0].unknown={9001,9002};
        std::vector<Carve> one(1);
        one[0].building=9002;one[0].kind=CarveKind::round;one[0].damage=5;one[0].reach[0]=4;
        room[2].ledger.Fate(9001);
        Check(room[2].ledger.Hits(9002,one),"told");
        room.Run(1);
        Check(room[0].closed.empty() && room[1].closed.empty(),"a building nobody has is nobody's to close");
        Check(room[0].heardHits.empty(),"nor heard");
        Check(room[2].closed==std::set<BuildingKey>{9001,9002},"who asked is told it is the stock's");
        room[0].ledger.Joined(1);room.Run(0.5);
        Check(room[1].closed.empty(),"and it is not among what a newcomer is told");
        int sent=0;
        room.lose=[&](int from,int to,const Bytes&){sent+=from==0 && to==2;return false;};
        net::Message m;m.kind=net::Kind::hello;m.key={7,0};
        const Bytes hello=net::Encode(m);
        for(int i=0;i<500;++i)room[0].ledger.Receive(2,hello.data(),hello.size(),room.now);
        const int at=sent;
        Check(at>=1 && at<=4,"one answer to five hundred");
        room.Run(1.2);
        const int was=sent;
        room[0].ledger.Receive(2,hello.data(),hello.size(),room.now);
        Check(sent>was,"and one to the next mission start");
    }
    {   // What hit a building at a guest's: to the host, whole, and to nobody else; nothing but that kind of thing.
        Room room(3,64);room.Begin(5);room.Run(0.2);
        std::vector<Carve> hits(net::kHitsMost);
        for(std::size_t i=0;i<hits.size();++i) {
            Carve& c=hits[i];
            c.building=k;c.kind=i%2 ? CarveKind::round : CarveKind::blast;c.body=static_cast<BodyId>(i%3);
            c.centre={static_cast<std::int32_t>(i)*100-900,77,-5};c.damage=static_cast<std::uint16_t>(i);c.seed=static_cast<std::uint32_t>(i)*2654435761u;
            for(std::size_t m=0;m<kMaterials;++m)c.reach[m]=static_cast<std::uint16_t>(i+m);
        }
        Check(room[1].ledger.Hits(k,hits),"told");
        room.Run(0.5);
        bool same=room[0].heardHits.size()==hits.size() && room[2].heardHits.empty();
        for(std::size_t i=0;same && i<hits.size();++i) {
            const auto& [peer,c]=room[0].heardHits[i];
            same=peer==1 && c.building==k && c.kind==hits[i].kind && c.body==hits[i].body && c.centre==hits[i].centre && c.damage==hits[i].damage && c.seed==hits[i].seed;
            for(std::size_t m=0;m<kMaterials;++m)same=same && c.reach[m]==hits[i].reach[m];
        }
        Check(same,"as they were");
        net::Message m;m.kind=net::Kind::hits;m.key={7,5};m.building=k;m.hits={hits[0]};
        const Bytes good=net::Encode(m);
        net::Message back;
        Check(!good.empty() && net::Decode(good.data(),good.size(),&back) && !net::Decode(good.data(),good.size()-1,&back),"of its size alone");
        for(const CarveKind bad:{CarveKind::settle,CarveKind::crush}){m.hits[0].kind=bad;Check(net::Encode(m).empty(),"no guest settles or crushes");}
        m.hits[0]=hits[1];m.hits[0].kind=CarveKind::undermine;m.hits[0].body=3;
        Check(net::Encode(m).empty(),"nor digs under a block");
        room[0].nowhere.insert(o);
        Check(room[1].ledger.Hits(o,{hits[0]}),"told of one that is none");
        room.Run(0.5);
        for(int i=0;i<3;++i)Check(room[i].closed.count(o)==1,"the stock's, on every machine");
        Check(room[1].ledger.Hits(o,{hits[0]}) && !room[0].ledger.Hits(k,hits),"and no more is said of it; a host says nothing");
    }
    {   // A state no message holds: whoever came later could never have it.
        Room room(3,63);room.Begin(5);room.Run(0.2);
        room.lose=[&](int,int to,const Bytes& b){return to==1 && IsCarve(b,&seq) && seq==1;};
        room[0].Fire(k,rng);room[0].Fire(k,rng);
        room[0].tooMuch=true;
        room.Run(4);
        for(int i=0;i<3;++i)Check(room[i].closed.count(k)==1,"closed rather than asked for without end");
    }
    {   // More closed than one message holds.
        Room room(2,64);room.Begin(5);
        room.lose=[](int,int,const Bytes&){return true;};
        for(int i=0;i<300;++i)room[0].ledger.Close(static_cast<BuildingKey>(1000+i));
        room.lose=nullptr;
        room.Run(11);
        Check(room[1].closed.size()==300,"all of them");
    }
    {   // More moving blocks of a building than one message holds; the next event's poses in parts too.
        Room room(2,65);room.Begin(5);room.Run(0.2);
        room[0].Fire(k,rng);room.Run(0.2);
        std::vector<net::BodyPose> many(60);
        for(std::size_t i=0;i<many.size();++i)many[i].body=static_cast<BodyId>(i+1);
        Bytes held;
        room.lose=[&](int,int,const Bytes& b){if(!IsCarve(b,&seq) || seq!=2 || !held.empty())return false;held=b;return true;};
        room[0].Fire(k,rng);
        room[0].ledger.Poses(k,many,room.now);
        room.Run(0.2);
        Check(room[0].parts==3 && room[1].poseCalls==0,"in three, ahead of their event");
        room[1].ledger.Receive(1,held.data(),held.size(),room.now);
        Check(room[1].houses[k].heard.size()==60,"none left out");
    }
    net::PoseKeys keys;
    std::map<std::uint32_t,int> used;
    for(BuildingKey b=1;b<=3000;++b) {
        const std::uint32_t mine=keys.Of(b,0),twin=keys.Of(b,1);
        Check(mine>=1 && mine<=net::PoseKeys::kMost && mine!=twin && keys.Of(b,0)==mine,"a key of its own");
        for(BuildingKey c=b>40 ? b-40 : 1;c<b;++c)Check(keys.Of(c,0)!=mine && keys.Of(c,0)!=twin,"nor that of one still moving");
    }
    return Done("voxel_net closed");
}

// ---------------------------------------------------------------------------------------------------- join
int Join() {
    Room room(4,31);
    // The fourth is not there: nothing reaches it, nothing comes from it.
    bool there=false;
    room.lose=[&](int from,int to,const Bytes&){return !there && (from==3 || to==3);};
    room.Begin(5);room.Run(0.2);
    Rng rng{31};
    for(int i=0;i<200;++i){room[0].Fire(Key(i%kKeys),rng);room.Step();}
    // One building whose highest body is gone: the numbers go on from there.
    {
        House& h=room[0].houses[Key(1)];
        while(h.state.fallen.empty() || h.state.fallen.back().at.body+1u!=h.state.nextBody)room[0].Fire(Key(1),rng),room[0].Work();
        net::Event gone;
        gone.carve.building=Key(1);gone.carve.kind=CarveKind::settle;gone.carve.body=h.state.fallen.back().at.body;gone.carve.rest=2;
        gone.at.body=gone.carve.body;
        Check(room[0].ledger.Commit(&gone),"the last body goes");
        room[0].Work();
        Check(h.state.fallen.empty() || h.state.fallen.back().at.body+1u<h.state.nextBody,"no body tells the next number");
    }
    // One big enough to be long on its way: every cell worn differently, so its runs are short.
    {
        House& h=room[0].houses[Key(0)];
        Grid g=Blank({64,60,48});
        for(std::size_t i=0;i<g.cells.size();++i){g.cells[i]=Solid(Material::column,i<64u*48u);g.health[i]=static_cast<std::uint8_t>(1+i%254);}
        h.state.standing=std::make_shared<const Grid>(g);
        h.row.hash=net::HashOfState(h.state);
        room[1].houses[Key(0)].state=room[2].houses[Key(0)].state=h.state;
        room[1].houses[Key(0)].row=room[2].houses[Key(0)].row=h.row;
    }
    room.Run(0.5);
    Check(room.Agree(1) && room.Agree(2),"the two that were there");
    room.sent.clear();
    there=true;
    const double from=room.now;
    room[0].ledger.Joined(3);
    // The shooting goes on all the while, on the big one too.
    double done=0;
    std::uint32_t during=0;
    while(room.now-from<30 && !(done>0 && room.now-done>1)) {
        if(room.now-from<9)during+=room[0].Fire(Key(rng.Below(kKeys)),rng);
        room.Step();
        if(done==0 && room.now-from>=9 && room.Agree())done=room.now;
    }
    Check(done>0 && during>300,"the one that came has everything, though it went on changing");
    room.CheckOrder();
    Check(room[1].replaces==0 && room[2].replaces==0,"nobody else was sent a state");
    Check(room[3].replaces==kKeys,"each building once");
    // The states: the nearest first, one after the other, their share of the lane, sent only to who asked.
    std::vector<BuildingKey> order;
    std::vector<Sent> states;
    for(const Sent& s:room.sent)if(s.kind==5) {
        Check(s.peer==3,"a state goes to who asked");
        if(order.empty() || order.back()!=s.building)order.push_back(s.building);
        states.push_back(s);
    }
    Check(order.size()==kKeys,"one building after the other");
    for(std::size_t i=1;i<order.size();++i)Check(room[0].Distance(3,order[i-1])<room[0].Distance(3,order[i]),"the nearest first");
    std::size_t all=0,most=0,window=0,low=0;
    for(std::size_t i=0;i<states.size();++i) {
        all+=states[i].size;window+=states[i].size;
        while(states[i].at-states[low].at>=1.0)window-=states[low++].size;
        most=std::max(most,window);
    }
    const double lasted=states.back().at-states.front().at;
    std::printf("join: %zu bytes of states in %.2f s, at most %zu in a second; %u events meanwhile\n",all,lasted,most,during);
    Check(all>300*1024 && most<=net::kStateBytesSecond,"never more than its share in any second");
    Check(static_cast<double>(all)/lasted>0.8*static_cast<double>(net::kStateBytesSecond),"and not much less");
    // Its link renewed when it has everything: hashes, and nothing else.
    room.sent.clear();
    room[3].ledger.Left(1);room[0].ledger.Left(3);room[0].ledger.Joined(3);
    room.Run(2);
    Check(std::none_of(room.sent.begin(),room.sent.end(),[](const Sent& s){return s.kind==5;}) && room.Agree(),"what it has is not sent again");
    // Its link ends in the middle of a state: begun again.
    room[3].ledger.RoomChanged();
    room[3].houses[Key(0)].state=room[3].houses[Key(2)].state;
    room[3].houses[Key(0)].row.hash=1;
    for(int i=0;i<700 && room[3].ledger.Counted().mismatches==0;++i)room.Step();
    room.Run(3);
    Check(!room.Agree(3) && room[3].ledger.Counted().mismatches==1 && room[3].replaces==kKeys,"half of the big one is there");
    there=false;
    room[3].hostPeer=[&]{return there ? 1u : 0u;};
    room[3].ledger.Left(1);room[0].ledger.Left(3);
    const std::uint32_t asks=room[3].ledger.Counted().asks;
    room.Run(1);
    Check(room[3].ledger.Counted().asks==asks,"nothing is asked of nobody");
    there=true;room[0].ledger.Joined(3);
    room.sent.clear();
    room.Run(0.3);
    Check(std::any_of(room.sent.begin(),room.sent.end(),[](const Sent& s){return s.kind==5;}),"asked and answered as soon as the link is back");
    Check(room.Until(14)<14,"whole after the link came back");
    // All three at once share one second's bytes.
    Room many(4,32);
    bool cut=true;
    many.lose=[&](int,int,const Bytes&){return cut;};
    many.Begin(5);
    for(int i=0;i<200;++i){many[0].Fire(Key(i%kKeys),rng);many.Step();}
    many.sent.clear();
    cut=false;
    for(std::uint32_t i=1;i<4;++i)many[0].ledger.Joined(i);
    Check(many.Until(60)<60,"three at once");
    most=window=low=0;
    std::vector<Sent> three;
    for(const Sent& s:many.sent)if(s.kind==5 || s.kind==1)three.push_back(s);
    std::set<std::uint32_t> early;
    for(std::size_t i=0;i<three.size();++i) {
        window+=three[i].size;
        while(three[i].at-three[low].at>=1.0)window-=three[low++].size;
        most=std::max(most,window);
        if(three[i].at-three[0].at<1)early.insert(three[i].peer);
    }
    Check(most<=net::kStateBytesSecond && early.size()==3,"together no more than one, and none waits for another");
    return Done("voxel_net join");
}

// ---------------------------------------------------------------------------------------------------- run
int Runs() {
    const BuildingKey k=Key(0);
    Rng rng{41};
    const auto start=[](Room& room,int i,std::uint32_t run){room[i].ledger.Begin({7,run},room.now);room[i].houses.clear();};
    {   // A retry of the same map, a guest first: the last run's craters never come back.
        Room room(3,1);room.Begin(5);room.Run(0.2);
        for(int i=0;i<10;++i)room[0].Fire(k,rng);
        room.Run(0.5);
        Check(room.Agree() && room[1].houses[k].seq==10,"the first run");
        room[0].Fire(k,rng);                    // on its way while the guest starts over
        start(room,1,0);
        room.Run(11);
        room[0].Fire(k,rng);
        room.Run(1);
        Check(room[1].Of(k).seq==0 && room[1].ledger.Counted().elsewhere>0 && room[0].ledger.Counted().elsewhere==1,"the run it left is refused");
        start(room,0,6);room.Run(0.2);start(room,2,0);
        room[0].Fire(k,rng);
        Check(room.Until(3)<3 && room[0].houses[k].seq==1,"the next run is the room's");
        Check(room[1].wholes==0,"nothing to put back");
        room.CheckOrder();
    }
    {   // The host first, and at it already when the guest comes.
        Room room(3,2);room.Begin(5);room.Run(0.2);
        for(int i=0;i<10;++i)room[0].Fire(k,rng);
        room.Run(0.5);
        start(room,0,6);
        for(int i=0;i<4;++i)room[0].Fire(k,rng);
        room.Run(0.5);
        Check(room[1].wholes==1,"a guest that hears of another run starts over");
        start(room,1,0);start(room,2,0);
        Check(room.Until(3)<3 && room[1].houses[k].seq==4,"and has the new run's after its own start");
    }
    {   // A guest new to the room, faster than the host: it takes the old run for its own, then the new one.
        Room room(2,3);
        room[0].ledger.Begin({7,5},room.now);
        for(int i=0;i<5;++i)room[0].Fire(k,rng);
        room.Run(1);
        start(room,1,0);room.Run(1);
        Check(room.Agree() && room[1].houses[k].seq==5,"it cannot know better");
        start(room,0,6);
        room[0].Fire(Key(1),rng);
        Check(room.Until(3)<3 && room[1].wholes==1 && room[1].Of(k).seq==0 && room[1].houses[Key(1)].seq==1,"whole again, and in the new run");
    }
    {   // The same run number twice is another run; none is one; nothing is heard once the mission is over.
        Room room(2,4);room.Begin(5);room.Run(0.2);
        room[0].Fire(k,rng);room.Run(0.2);
        start(room,1,0);room.Run(0.2);start(room,0,5);
        room[0].Fire(k,rng);room[0].Fire(k,rng);
        Check(room.Until(3)<3 && room[1].houses[k].seq==2,"the same number again");
        start(room,1,0);start(room,0,0);
        room[0].Fire(k,rng);
        Check(room.Until(3)<3 && room[1].houses[k].seq==1,"run 0");
        room[1].ledger.Reset();
        room[0].Fire(k,rng);room.Run(12);
        Check(room[1].houses[k].seq==1,"over: nothing is heard");
        room[0].ledger.Reset();
        const std::size_t was=room.sent.size();
        net::Event e;
        e.carve=Event(CarveKind::blast,{},16,0,1);e.carve.building=k;
        Check(!room[0].ledger.Commit(&e),"over: nothing is committed");
        room.Run(12);
        Check(room.sent.size()==was,"over: nothing is said");
        start(room,1,0);room.Run(1);start(room,0,9);
        room[0].Fire(k,rng);
        Check(room.Until(3)<3 && room[1].houses[k].seq==1,"and the next mission is as any");
    }
    return Done("voxel_net run");
}

// ---------------------------------------------------------------------------------------------------- roles
int Roles() {
    const BuildingKey k=Key(0),o=Key(1);
    // A guest hosts, the host is a guest: whatever the new one had of it is the room's, and every hash round after it finds its log.
    enum { all,gap,state,behind,wrong,kinds };
    for(int what=0;what<kinds;++what) {
        Room room(3,static_cast<std::uint64_t>(70+what));room.Begin(5);room.Run(0.2);
        Rng rng{static_cast<std::uint64_t>(17+what)};
        const auto some=[&](int n) { for(int i=0;i<n;++i){room[room.hosts].Fire(k,rng);room[room.hosts].Fire(o,rng);} };
        some(6);room.Run(0.5);
        Check(room.Agree(),"as one");
        if(what==gap) {                             // one of its events lost: those after it wait
            int n=0;
            room.lose=[&n](int from,int to,const Bytes& b){return from==0 && to==1 && b[20]==1 && n++==0;};
            some(3);room.Run(0.3);room.lose=nullptr;
        }
        if(what==state) {                           // half of a whole state here
            room[1].ledger.Refetch(k);
            room.lose=[](int from,int to,const Bytes& b){return from==0 && to==1 && b[20]==5 && b[32]!=0;};
            room.Run(1);room.lose=nullptr;
        }
        if(what==behind){room[1].perFrame=0;some(5);room.Run(0.3);}
        if(what==wrong){room[1].houses[k].row.hash^=1;room[1].houses[k].rows.back().hash^=1;room.lose=[](int from,int,const Bytes&){return from==1;};room.Run(6);room.lose=nullptr;}
        const std::uint32_t had=room[1].houses[k].seq;
        room[1].perFrame=1000;
        room.Hosts(1);
        room.Run(12);
        const bool same=room.Until(20)<20;
        const std::uint32_t now=room[1].houses[k].seq;
        some(4);
        std::printf("voxel_net roles %d: %u events here, %u once it hosts, %s, wholes %d %d\n",what,had,now,same ? "agreed" : "apart",room[0].wholes,room[2].wholes);
        Check(same && room[0].wholes==1 && room[2].wholes==1 && now>=had && now>0,"the new host's is the room's");
        Check(what!=behind || now==11,"what it had been given is not lost");
        Check(room.Until(3)<3 && room[1].houses[k].seq==now+4,"and it goes on");
        // And back again, to who has just been a guest.
        room.Hosts(0);room.Run(12);
        some(2);
        Check(room.Until(20)<20 && room[0].houses[k].seq==now+6,"back to the first");
    }
    {   // The others keep what they have till the new host says what it is, the building at hand never whole in between; one that is broken nowhere
        // but on them is whole again by its word. What it does meanwhile waits for that.
        Room room(3,84);room.Begin(5);room.Run(0.2);
        Rng rng{8};
        room.lose=[o](int,int to,const Bytes& b){BuildingKey of=0;if(b[20]==1)std::memcpy(&of,b.data()+24,8);return to==1 && (b[20]==3 || of==o);};
        for(int i=0;i<6;++i){room[0].Fire(k,rng);room[0].Fire(o,rng);}
        room.Run(0.5);
        Check(room[1].houses[k].seq==6 && room[1].Of(o).seq==0 && room[2].houses[o].seq==6,"the second building is news to the next host");
        room.lose=[](int,int,const Bytes& b){return b[20]==5;};        // no state comes yet
        room.Hosts(1);
        bool kept=true;
        for(int i=0;i<200;++i){if(i==20)room[1].Fire(k,rng);room.Step();for(const int m:{0,2})kept=kept && room[m].Of(k).seq==6;}
        Check(kept && room[2].wholes==1 && room[2].over.count(k)==1,"it stays as it is till then");
        Check(room[2].mended[o]==1 && room[0].mended[o]==1 && room[2].Of(o).seq==0,"nothing is broken of the other: whole, once");
        room.lose=nullptr;
        room[1].Fire(o,rng);
        Check(room.Until(20)<20 && room[2].houses[k].seq==7 && room[2].houses[o].seq==1 && room[2].mended.count(k)==0,"and then as the host has them");
    }
    {   // The host goes and the guest is on its own, with a building it has not got all of.
        Room room(2,81);room.Begin(5);room.Run(0.2);
        Rng rng{5};
        for(int i=0;i<6;++i)room[0].Fire(k,rng);
        room.Run(0.3);
        room.lose=[](int,int,const Bytes& b){return b[20]==1;};
        room[0].Fire(k,rng);room.lose=nullptr;room[0].Fire(k,rng);room.Run(0.1);
        room.lose=[](int,int,const Bytes&){return true;};
        room.Hosts(1);room.Run(12);
        const std::uint32_t had=room[1].houses[k].seq;
        for(int i=0;i<3;++i)room[1].Fire(k,rng);
        room.Run(12);
        Check(had==6 && room[1].houses[k].seq==9,"alone it goes on from what it has");
    }
    {   // A host in the middle of sending a guest a state is a guest: it sends no more, and takes the other's.
        Room room(3,82);room.Begin(5);room.Run(0.2);
        Rng rng{6};
        for(int i=0;i<20;++i)room[0].Fire(k,rng);
        room.Run(0.3);
        for(int i=1;i<3;++i)room[i].ledger.Refetch(k);
        for(int i=0;i<200 && room[1].replaces==0;++i)room.Step();
        room.Hosts(1);
        room[1].Fire(k,rng);
        Check(room.Until(30)<30 && room[0].wholes==1,"it is a guest like any");
    }
    {   // Mission after mission in one room, and a host that was started anew: no run comes twice, none is refused for an old one's number.
        Room room(2,83);
        Rng rng{7};
        for(std::uint32_t n=1;n<=6;++n) {
            room.Begin(n*1000003u);room.Run(0.2);
            room[0].Fire(k,rng);
            Check(room.Until(3)<3,"heard in every mission");
        }
    }
    return Done("voxel_net roles");
}

// ---------------------------------------------------------------------------------------------------- bus
// The production channel stack (netbus_fixture.h). The registration row is the one voxel_runtime.cpp's channel needs.
Machine* bus[4]{};
Machine& Me() { return *bus[netbus::current]; }
double Seconds(std::uint64_t ms) { return static_cast<double>(ms)/1000.0; }
pn::Channel Row() {
    pn::Channel c;
    c.name="voxel buildings";c.magic=net::kMagic;c.version=net::kVersion;c.minSize=net::kHead;c.maxSize=net::kMaxPayload;
    c.receive=+[](std::uint32_t peer,const char*,const void* b,std::size_t n,std::uint64_t now) noexcept {Me().ledger.Receive(peer,b,n,Seconds(now));return true;};
    c.reset=+[]() noexcept {Me().ledger.RoomChanged();};
    c.joined=+[](std::uint32_t peer) noexcept {Me().ledger.Joined(peer);};
    c.left=+[](std::uint32_t peer) noexcept {Me().ledger.Left(peer);};
    c.takesState=&net::StateKind;
    c.lane=pn::laneBulk;
    return c;
}
int Bus() {
    netbus::Config config;
    config.stateLoss=0.3;config.stateJitterMs=120;config.scope=netbus::Scope::link;
    std::vector<std::unique_ptr<Machine>> all;
    netbus::Bus room(config,+[](netbus::Bus&,netbus::Endpoint&,std::uint64_t now) {
        Me().Work();
        Me().ledger.Tick(Seconds(now));
    });
    for(int i=0;i<4;++i) {
        all.push_back(std::make_unique<Machine>());
        Machine& m=*all.back();
        bus[i]=&m;m.id=i;
        netbus::Endpoint* end=&room.At(i);
        m.hostPeer=[end]{return end->stack.HostPeer();};
        m.send=[end](int,std::uint32_t peer,const Bytes& b){return end->stack.Send(peer,b.data(),b.size());};
        m.peers=3;
        m.state=[end](int,BuildingKey k,const Bytes& b){
            const bool sent=end->stack.BroadcastState(12u*pn::kStateObjects+static_cast<std::uint32_t>(k%kKeys),b.data(),b.size())!=0;
            (void)sent;
        };
        Check(end->stack.Register(Row()),"the channel is registered");
    }
    room.At(3).lateMs=9000;
    for(int i=0;i<4;++i){netbus::current=i;bus[i]->ledger.Begin({7,i==0 ? 5u : 0u},0);}
    netbus::current=-1;
    Rng rng{51};
    std::uint32_t events=0;
    const auto agree=[&](int guest) {
        for(const auto& [k,h]:bus[0]->houses)if(h.seq!=0) {
            House& o=bus[guest]->Of(k);
            if(o.seq!=h.seq || !Same(h.state,o.state))return false;
        }
        return true;
    };
    const auto shoot=[&](int frames) {
        for(int i=0;i<frames;++i) {
            netbus::current=0;
            if(i%4==0)events+=bus[0]->Fire(Key(rng.Below(kKeys)),rng);
            std::vector<net::BodyPose> poses(1);
            poses[0].body=1;
            bus[0]->ledger.Poses(Key(0),poses,Seconds(room.Now()));
            netbus::current=-1;
            room.Step();
        }
    };
    room.Run(3000);
    shoot(300);room.Run(600);
    Check(agree(1) && agree(2) && !agree(3),"the two that are there");
    room.Run(5000);                             // the third comes
    shoot(100);room.Run(4000);
    Check(room.Ready(room.At(3)) && agree(1) && agree(2) && agree(3),"the late one too");
    // Links that end with events on their way: one guest's, then everybody's, then the whole room's roster.
    for(int round=0;round<6;++round) {
        shoot(20);
        if(round%3==0)room.FaultLink(1+round%2);else if(round%3==1)room.FaultRoom();else room.Reroster();
        shoot(60);
        room.Run(5000);
        for(int i=1;i<4;++i)Check(agree(i),"after links ended");
    }
    // The origin moves, for every machine at its own moment, with events and states on their way: positions are the
    // building's own, so nothing is held back, dropped or framed.
    const auto refused=bus[1]->ledger.Counted().refused;
    for(std::uint32_t epoch=1;epoch<=5;++epoch) {
        if(epoch==3)room.FaultLink(2);
        for(const int i:{0,2,1,3}) {
            room.At(i).stack.SetOrigin({77,epoch,static_cast<std::int32_t>(epoch)*3,-static_cast<std::int32_t>(epoch)});
            shoot(15);
        }
    }
    room.Run(4000);
    for(int i=1;i<4;++i)Check(agree(i) && room.At(i).stack.HeldForOrigin()==0,"the origin moved");
    Check(bus[1]->ledger.Counted().refused==refused,"and every message was read");
    for(int i=1;i<4;++i)Check(bus[i]->ordered && bus[i]->ledger.Counted().mismatches==0 && bus[i]->poseCalls>0,"in order, no hash differed, poses came");
    Check(events>200,"shot at");
    // The hashes the ledgers compare agree as well.
    for(const auto& [k,h]:bus[0]->houses)for(int i=1;i<4;++i)if(h.seq!=0)Check(bus[i]->houses[k].row.hash==h.row.hash,"all four hashes are one");
    std::printf("bus: %u events\n",events);
    return Done("voxel_net bus");
}

}  // namespace

int main(int argc,char** argv) {
    const std::string what=argc>1 ? argv[1] : "";
    if(what=="wire")return Wire();
    if(what=="state")return State();
    if(what=="roles")return Roles();
    if(what=="loss" && argc>2)return Loss(std::strtoull(argv[2],nullptr,10));
    if(what=="gap")return Gap();
    if(what=="closed")return Closed();
    if(what=="join")return Join();
    if(what=="run")return Runs();
    if(what=="bus")return Bus();
    std::printf("voxel_net_test wire | state | loss <seed> | gap | closed | join | run | bus\n");
    return 2;
}
