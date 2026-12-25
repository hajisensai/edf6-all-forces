// The plugin's online channels on a room of machines in one process (tests/netbus_fixture.h), no game: does every
// machine end up with the same world after a generation fault, a member's late handshake, lost state messages
// (docs/notes/support-network.md 「离线多端测试总线」)? One run of this executable = one scenario (its argument):
//   netbus_test bus          the bus's own model (relay, order, latest-wins, overflow, the room's shape)
//   netbus_test fault        (a) every link's generation ends while every channel's message is in flight
//   netbus_test late         (b) a member whose link first comes up seconds after the others' (the room already playing)
//   netbus_test loss         (c) half of every state message lost, the rest reordered
//   netbus_test link         the same fault as `fault` on one guest's link only (EDF6Coop ABI 3: that guest's alone)
//   netbus_test overflow     one guest's backlog stuck (its link READY) while the event goes: the host's outbox to it
//                            overflows (net_outbox.h), its session renewed, every channel's state sent again
//   netbus_test baseline     a 4-machine room's packets and bytes a second, by machine and channel (printed)
// Each channel is the production one: its registration row, its codec and its receive logic (the classes and pure
// functions its .cpp runs); only the few lines a .cpp has between those and the game (which object, which slot) are this
// file's, marked "glue". Channels not on the bus yet: kNotOnBus below, each with why.
//
// kKnownRed: the (channel, scenario) pairs that do NOT converge today. The replication layer's work list: a pair fixed
// must leave the list (this test fails while a listed pair converges), and a pair not listed must converge. Empty since
// 2026-12-15 (EDF6Coop ABI 3: the airdrop's and the arrival's joined resend, the carrier's resent request).
#include "netbus_fixture.h"
#include "net_object_ref.h"
#include "sub_support_state.h"
#include "carrier_drone_net.h"
#include "airdrop_protocol.h"
#include "support_arrival_logic.h"
#include "qmark_protocol.h"
#include "jet_lever_protocol.h"
#include "ammo_net.h"
#include "support_points_net.h"
#include "fortress_aa_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace crew {
// sub_support_net.cpp's and carrier_drone_net.cpp's own module glue is linked with them; its game hooks are not used here
// (each machine below has its own Protocol).
unsigned EnumerateSubSupportStates(SubSupportState*,unsigned) noexcept { return 0; }
bool ReadSubSupportState(const unsigned char*,SubSupportState*) noexcept { return false; }
bool ApplySubSupportState(const SubSupportState&) noexcept { return false; }
bool HandleCarrierDroneNetworkRequest(std::uint32_t,const char*,const unsigned char*,unsigned,unsigned,const float*) noexcept {
    return false;
}
}  // namespace crew

namespace {
using namespace crew;
namespace pn=crew::plugin_net;
using netbus::Bus;
using netbus::Endpoint;

int failures=0;
bool ignoreOverflow=false;   // argv[2] "ignore-overflow": an overflow drops messages, the peer's session going on (pre-fix)
void Check(bool ok,const char* what) {
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}

constexpr int kMax=8;
constexpr std::uint64_t kSettleMs=3000;     // every machine ready, every channel joined
constexpr std::uint64_t kEventMs=kSettleMs; // each channel's event (one frame of the scenario)
constexpr std::uint64_t kRunMs=310000;      // past airdrop_net::kGuestWaitMs (a guest's own let-go)
constexpr std::uint64_t kHealMs=10000;      // the scenario's last stretch without state loss (Play)

void Native(unsigned n,unsigned char out[32]) {
    std::memset(out,0,32);
    out[0]=static_cast<unsigned char>(n);out[31]=static_cast<unsigned char>(n+100);
}
Endpoint& Me() { return netbus::bus->Current(); }
int MeId() { return netbus::current; }

enum class Scenario { fault,late,loss,link,overflow };
const char* Name(Scenario s) {
    switch(s) {
    case Scenario::fault: return "fault";
    case Scenario::late: return "late";
    case Scenario::loss: return "loss";
    case Scenario::link: return "link";
    case Scenario::overflow: return "overflow";
    }
    return "?";
}

// The channels on the bus. Each: its production registration row, its world on every machine, the event the scenario
// fires at kEventMs, and whether the room agrees at the end.
struct Probe {
    const char* name;
    pn::Channel (*channel)();
    void (*begin)(Bus&);
    void (*frame)(Bus&,Endpoint&,std::uint64_t now);   // a machine's world, each frame
    bool (*converged)(Bus&,std::string& why);
};

// ---- submarine drones (sub_support_net.cpp: sub_support::Protocol; the host's whole table every 100 ms) ----------------
namespace sub {
struct World { unsigned count=0;SubSupportState s[3]{}; };
World world[kMax];
sub_support::Protocol* proto[kMax]{};
SubSupportState State(unsigned id,float wear) {
    SubSupportState s{};Native(id,s.netId);
    s.flags=sub_support::kReady|sub_support::kSea;s.droneCount=3;
    for(unsigned k=0;k<4;++k)s.wear[k]=wear+static_cast<float>(k);
    return s;
}
unsigned Enumerate(void* u,SubSupportState* out,unsigned cap) noexcept {
    auto& w=*static_cast<World*>(u);
    unsigned n=0;
    for(;n<w.count && n<cap;++n)out[n]=w.s[n];
    return n;
}
SubSupportState* Find(World& w,const unsigned char* id) {
    for(unsigned i=0;i<w.count;++i)if(!std::memcmp(w.s[i].netId,id,32))return &w.s[i];
    return nullptr;
}
bool Read(void* u,const unsigned char* id,SubSupportState* out) noexcept {
    SubSupportState* s=Find(*static_cast<World*>(u),id);
    if(!s)return false;
    *out=*s;return true;
}
bool Apply(void* u,const SubSupportState& st) noexcept {
    SubSupportState* s=Find(*static_cast<World*>(u),st.netId);
    if(!s)return false;
    *s=st;return true;
}
// glue: sub_support_net.cpp ReceiveSubSupportNetwork / UpdateSubSupportNetwork / ResetSubSupportNetwork, per machine.
pn::Channel Channel() {
    pn::Channel c{};
    c.name="submarine drones";c.magic=sub_support::kMagic;c.takesState=&sub_support::Owned;
    c.receive=+[](std::uint32_t peer,const char* puid,const void* b,std::size_t n,std::uint64_t now) noexcept {
        if(!sub_support::Owned(b,n))return false;
        proto[MeId()]->Receive(peer,puid,b,n,now);return true;
    };
    c.update=+[](const CommandNetworkContext& ctx,std::uint64_t now) noexcept { proto[MeId()]->Update(ctx,now); };
    c.reset=+[]() noexcept { proto[MeId()]->Reset(); };
    c.lane=pn::laneSupport;
    return c;
}
void Begin(Bus& b) {
    for(int i=0;i<b.Count();++i) {
        delete proto[i];
        proto[i]=new sub_support::Protocol({&world[i],&Enumerate,&Read,&Apply});
        world[i]=World{};world[i].count=2;world[i].s[0]=State(1,100);world[i].s[1]=State(2,200);   // native replication made them
    }
}
void Frame(Bus& b,Endpoint& e,std::uint64_t now) {
    if(e.host && now>=kEventMs && now<kEventMs+b.Cfg().frameMs)world[0].s[0].wear[0]=555;   // the host's hull takes damage
}
bool Converged(Bus& b,std::string& why) {
    for(int i=1;i<b.Count();++i)
        for(unsigned k=0;k<2;++k)
            if(!sub_support::SameState(world[i].s[k],world[0].s[k])){why="machine "+std::to_string(i)+" hull "+std::to_string(k)+" differs";return false;}
    return true;
}
}  // namespace sub

// ---- carrier drones (carrier_drone_net.cpp: a guest's request to its host; resent on its host session anew) -----------
namespace carrier {
carrier_drone_net::Protocol* proto[kMax]{};
int handled[kMax]{};
bool submitted=false;
bool Handle(void* u,std::uint32_t,const char*,const unsigned char*,unsigned,unsigned,const float*) noexcept {
    ++*static_cast<int*>(u);return true;
}
pn::Channel Channel() {   // glue: support_net.cpp's row, carrier_drone_net.cpp's wrappers
    pn::Channel c{};
    c.name="carrier drones";c.magic=carrier_drone_net::kMagic;
    c.receive=+[](std::uint32_t peer,const char* puid,const void* b,std::size_t n,std::uint64_t) noexcept {
        if(!carrier_drone_net::Owned(b,n))return false;
        proto[MeId()]->Receive(peer,puid,b,n);return true;
    };
    c.update=+[](const CommandNetworkContext& ctx,std::uint64_t now) noexcept { proto[MeId()]->Update(ctx,now); };
    c.reset=+[]() noexcept { proto[MeId()]->Reset(); };
    c.joined=+[](std::uint32_t peer) noexcept { proto[MeId()]->Joined(peer); };
    c.lane=pn::laneSupport;
    return c;
}
void Begin(Bus& b) {
    submitted=false;
    for(int i=0;i<b.Count();++i){delete proto[i];handled[i]=0;proto[i]=new carrier_drone_net::Protocol({&handled[i],&Handle});}
}
void Frame(Bus& b,Endpoint& e,std::uint64_t now) {
    if(e.id!=1 || submitted || now<kEventMs || now>=kEventMs+b.Cfg().frameMs)return;
    unsigned char parent[32];Native(40,parent);
    const float anchor[3]={1,2,3};
    submitted=proto[1]->Submit(parent,0,1,anchor);   // guest 1's player launches a drone
}
bool Converged(Bus&,std::string& why) {
    if(!submitted){why="the request was not taken";return false;}
    if(handled[0]!=1){why="the host ran the request "+std::to_string(handled[0])+" times";return false;}
    return true;
}
}  // namespace carrier

// ---- airdrop (airdrop.cpp: the host's release, a guest's pending one; airdrop_protocol.h) ------------------------------
namespace airdrop {
struct Drop { bool made=false,carried=false;std::uint64_t since=0;float pos[3]{}; };
Drop drop[kMax];
airdrop_net::Pending pending[kMax][airdrop_net::kPending];
airdrop_net::Told told[kMax];   // the host's releases (airdrop.cpp told)
airdrop_net::Settled settled[kMax];   // a guest's drops let go (airdrop.cpp settled)
unsigned char heli[32];
const float kHostAt[3]={100,50,200};
// airdrop.cpp LetGo: a guest's drop let go remembered (Settled), so a release resent after it is dropped.
void LetGoAt(int me,const float* at,std::uint64_t now) {
    Drop& d=drop[me];d.carried=false;std::memcpy(d.pos,at,12);
    if(me)settled[me].Mark(heli,now);
}
pn::Channel Channel() {   // airdrop.cpp AirdropNetChannel's row; its receive's glue around airdrop_net::Hear
    pn::Channel c{};
    c.name="airdrop";c.magic=airdrop_net::kMagic;c.version=airdrop_net::kVersion;c.minSize=c.maxSize=airdrop_net::kWire;
    c.receive=+[](std::uint32_t peer,const char*,const void* b,std::size_t n,std::uint64_t now) noexcept {
        const int me=MeId();
        airdrop_net::Hear(peer,Me().stack.Host(),Me().stack.HostPeer(),b,n,pending[me],settled[me],now,
            [me,now](const airdrop_net::Msg& m) noexcept {
                const Drop& d=drop[me];
                if(!d.made || !d.carried || std::memcmp(m.carrier,heli,32))return false;
                LetGoAt(me,m.pos,now);return true;
            });
        return true;
    };
    c.reset=+[]() noexcept { for(auto& p:pending[MeId()])p=airdrop_net::Pending{};told[MeId()].Reset();settled[MeId()].Reset(); };
    c.joined=+[](std::uint32_t peer) noexcept {   // airdrop.cpp AirdropJoined
        if(!Me().stack.Host())return;
        told[MeId()].ResendTo(peer,netbus::bus->Now(),[](std::uint32_t p,const void* bytes,std::size_t size) noexcept {
            return Me().stack.Send(p,bytes,size);
        });
    };
    c.lane=pn::laneSupport;
    return c;
}
void Begin(Bus& b) {
    Native(60,heli);
    for(int i=0;i<b.Count();++i){drop[i]=Drop{};told[i].Reset();settled[i].Reset();for(auto& p:pending[i])p=airdrop_net::Pending{};}
}
void Frame(Bus& b,Endpoint& e,std::uint64_t now) {
    Drop& d=drop[e.id];
    // The support call's drop is made on every machine by the support transaction (its own test): here once the machine's
    // session is ready, a guest's heard release taken then (airdrop.cpp AirdropCarry's Take).
    if(!d.made && b.Ready(e) && now>=kSettleMs/2) {
        d.made=d.carried=true;d.since=now;
        airdrop_net::Msg heard{};
        if(!e.host && airdrop_net::Take(pending[e.id],heli,now,&heard))LetGoAt(e.id,heard.pos,now);
    }
    if(!d.made || !d.carried)return;
    if(e.host && now>=kEventMs) {   // airdrop.cpp TellRelease
        float box[16]{};box[0]=box[5]=box[10]=box[15]=1;std::memcpy(box+12,kHostAt,12);
        unsigned char bytes[airdrop_net::kWire];
        if(airdrop_net::EncodeRelease(heli,box,bytes,sizeof bytes)) {
            told[0].Keep(heli,bytes,sizeof bytes,now,airdrop_net::ToldTtl(d.since,now));
            e.stack.Broadcast(bytes,sizeof bytes);
        }
        LetGoAt(0,kHostAt,now);
        return;
    }
    if(!e.host && airdrop_net::GuestGivesUp(d.since,now)) {   // airdrop.cpp Frame: its own place
        const float own[3]={kHostAt[0]+7.0f*static_cast<float>(e.id),kHostAt[1],kHostAt[2]};
        LetGoAt(e.id,own,now);
    }
}
bool Converged(Bus& b,std::string& why) {
    for(int i=0;i<b.Count();++i) {
        const Drop& d=drop[i];
        if(!d.made || d.carried){why="machine "+std::to_string(i)+"'s container still carried";return false;}
        if(std::memcmp(d.pos,kHostAt,12)){why="machine "+std::to_string(i)+" let its container go elsewhere (its own give-up)";return false;}
    }
    return true;
}
}  // namespace airdrop

// ---- arrival (support_arrival.cpp: the host tells the guests a drill hull bores down; support_arrival_logic.h) ---------
namespace arrival {
bool sinking[kMax]{};
std::uint64_t upAt[kMax]{};   // when this machine's session with the host last came up (joined)
arrival_net::Told told[kMax];   // the host's sinking hulls (support_arrival.cpp told)
unsigned char hull[32];
bool begun=false;
std::uint64_t goneAt=0;   // the hull deleted on every machine (native replication) once it is under the ground
bool Alive(std::uint64_t now) { return !begun || now<goneAt; }
pn::Channel Channel() {   // support_arrival.cpp ArrivalNetChannel's row; ReceiveArrival's glue around DecodeSink
    pn::Channel c{};
    c.name="arrival";c.magic=arrival_net::kMagic;c.version=arrival_net::kVersion;c.minSize=c.maxSize=arrival_net::kSinkWire;
    c.receive=+[](std::uint32_t peer,const char*,const void* b,std::size_t n,std::uint64_t now) noexcept {
        unsigned char ref[32]{};
        if(arrival_net::DecodeSink(peer,Me().stack.Host(),Me().stack.HostPeer(),b,n,ref)==arrival_net::Heard::sink &&
           !std::memcmp(ref,hull,32) && Alive(now))sinking[MeId()]=true;   // the hull found here: ArrivalSinkBegin
        return true;
    };
    c.joined=+[](std::uint32_t peer) noexcept {   // support_arrival.cpp ArrivalJoined
        if(peer==Me().stack.HostPeer())upAt[MeId()]=netbus::bus->Now();
        if(!Me().stack.Host())return;
        told[MeId()].ResendTo(peer,netbus::bus->Now(),[](std::uint32_t p,const void* bytes,std::size_t size) noexcept {
            return Me().stack.Send(p,bytes,size);
        });
    };
    c.reset=+[]() noexcept { told[MeId()].Reset(); };
    c.lane=pn::laneSupport;
    return c;
}
void Begin(Bus& b) {
    Native(80,hull);begun=false;goneAt=0;
    for(int i=0;i<b.Count();++i){sinking[i]=false;upAt[i]=0;told[i].Reset();}
}
void Frame(Bus&,Endpoint& e,std::uint64_t now) {
    if(!e.host || begun || now<kEventMs)return;
    begun=true;goneAt=now+crew::arrival::kSinkMs;sinking[0]=true;   // ArrivalSinkBegin on the host: SendSink
    unsigned char bytes[arrival_net::kSinkWire];
    if(!arrival_net::EncodeSink(hull,bytes,sizeof bytes))return;
    told[0].Keep(hull,bytes,sizeof bytes,now,crew::arrival::kSinkMs);
    e.stack.Broadcast(bytes,sizeof bytes);
}
// Every machine whose session with the host was up while the hull bored down drew it (one that came up only after the
// hull was gone has nothing to draw: its delete came natively).
bool Converged(Bus& b,std::string& why) {
    for(int i=1;i<b.Count();++i)
        if(!sinking[i] && upAt[i]<goneAt){why="machine "+std::to_string(i)+" never saw the hull bore down";return false;}
    return true;
}
}  // namespace arrival

// ---- Q marks (qmark.cpp over qmark_net::Link: every machine's marks to every peer, a keepalive a second) ------------
namespace qmark {
qmark_net::Link link[kMax];
std::uint32_t origin[kMax]{};
float at[kMax][3]{};
// glue: qmark.cpp's own state (OwnState: a point mark per machine) and its ResetQMarkNetwork's origin; the rest is
// qmark.cpp UpdateQMarkNetwork / ReceiveQMarkNetwork line for line over the production Link.
void Reset(int me) { origin[me]=origin[me]*977u+static_cast<std::uint32_t>(me)+1u|1u;link[me].Reset(origin[me]); }
pn::Channel Channel() {
    pn::Channel c{};
    c.name="qmark";c.magic=qmark_net::kMagic;
    c.receive=+[](std::uint32_t peer,const char* puid,const void* b,std::size_t n,std::uint64_t now) noexcept {
        if(!qmark_net::Owned(b,n))return false;
        qmark_net::State s;qmark_net::Change change=qmark_net::Change::none;
        link[MeId()].In(peer,puid,b,n,now,&s,&change);
        return true;
    };
    c.update=+[](const CommandNetworkContext& ctx,std::uint64_t now) noexcept {   // QMarkUpdate: UpdateQMarkNetwork
        const int me=MeId();
        const std::uint32_t peers=ctx.peerCount;
        const bool on=ctx.linked && ctx.send && peers && peers<=qmark_net::kMaxPeers;
        if(link[me].Ready() ? !on || peers!=link[me].Peers() : on)Reset(me);
        if(!link[me].Room(on,peers,origin[me]))return;
        qmark_net::State s;
        netref::MakePlayer(me,s.marker);
        s.point=true;std::memcpy(s.pointAt,at[me],12);s.pointLeftMs=500000;
        unsigned char bytes[qmark_net::kWireSize];
        if(!link[me].Out(s,now,bytes))return;
        for(std::uint32_t p=1;p<=peers;++p)ctx.send(p,bytes,sizeof bytes);
    };
    c.reset=+[]() noexcept { Reset(MeId()); };
    c.lane=pn::laneCommand;
    return c;
}
void Begin(Bus& b) {
    for(int i=0;i<b.Count();++i){origin[i]=0;Reset(i);at[i][0]=10.0f*static_cast<float>(i);at[i][1]=0;at[i][2]=5;}
}
void Frame(Bus& b,Endpoint& e,std::uint64_t now) {
    if(e.id==2 && now>=kEventMs && now<kEventMs+b.Cfg().frameMs)at[2][2]=900;   // guest 2 moves its mark
}
bool Converged(Bus& b,std::string& why) {
    const std::uint64_t now=b.Now();
    for(int i=0;i<b.Count();++i)
        for(int j=0;j<b.Count();++j) {
            if(i==j)continue;
            const std::uint32_t p=b.PeerOf(b.At(i),j);
            const auto& in=link[i].Received();
            if(!in.Point(p,now) || std::memcmp(in.Peer(p).state.pointAt,at[j],12)) {
                why="machine "+std::to_string(i)+" does not show machine "+std::to_string(j)+"'s mark";return false;
            }
        }
    return true;
}
}  // namespace qmark

// ---- jet lever (jet_lever_net.cpp over jetlever::Book: the running machine's lever as a state message) -----------------
namespace jet {
struct Ref {   // a jet across frames (ObjRef in the game): here its id
    int id=0;
    static Ref Of(int v) noexcept { return Ref{v}; }
    bool Is(int v) const noexcept { return id && id==v; }
    explicit operator bool() const noexcept { return id!=0; }
};
constexpr int kJet=7;
jetlever::Book<Ref,int,4> book[kMax];
float lever=0.3f;
unsigned char ref[32];
// glue: jet_lever_net.cpp's Receive / Update / Reset / Joined over the production Book; what resolves the jet's
// reference and who runs it (ResolveNetRef, FromItsRunner: the host here) is the game's.
pn::Channel Channel() {
    pn::Channel c{};
    c.name="jet lever";c.magic=jetlever::kMagic;c.version=jetlever::kVersion;c.minSize=c.maxSize=jetlever::kWire;
    c.takesState=&jetlever::TakesState;
    c.receive=+[](std::uint32_t peer,const char*,const void* b,std::size_t n,std::uint64_t now) noexcept {
        jetlever::Msg m{};
        const int me=MeId();
        if(!jetlever::Decode(b,n,m) || !book[me].Ready() || std::memcmp(m.jet,ref,32))return true;
        if(peer==0 || peer!=Me().stack.HostPeer())return true;   // FromItsRunner: the host runs this NPC jet
        book[me].Heard(kJet,m,now);
        return true;
    };
    c.update=+[](const CommandNetworkContext& ctx,std::uint64_t) noexcept { book[MeId()].Room(ctx.ready && ctx.sendState); };
    c.reset=+[]() noexcept { book[MeId()].Reset(); };
    c.joined=+[](std::uint32_t) noexcept { book[MeId()].Joined(); };
    c.lane=pn::laneVehicle;
    return c;
}
void Begin(Bus& b) { Native(90,ref);lever=0.3f;for(int i=0;i<b.Count();++i)book[i].Reset(); }
void Frame(Bus& b,Endpoint& e,std::uint64_t now) {
    if(!e.host)return;
    if(now>=kEventMs && now<kEventMs+b.Cfg().frameMs)lever=0.9f;   // the NPC pilot opens the throttle
    if(b.Cfg().frameMs && now>kEventMs+5000 && now<kRunMs-20000)lever=0.5f+0.4f*static_cast<float>(std::sin(static_cast<double>(now)/700.0));
    if(now>=kRunMs-20000)lever=0.9f;
    // jet_lever_net.cpp Send, the host running the jet
    const std::uint8_t q=jetlever::Quantize(lever);
    std::uint32_t slot=0;
    if(!book[0].Due(kJet,now,q,0,&slot))return;
    jetlever::Msg m{};std::memcpy(m.jet,ref,32);m.lever=q;
    unsigned char bytes[jetlever::kWire];
    if(!jetlever::Encode(m,bytes,sizeof bytes))return;
    e.stack.BroadcastState(pn::StateKey(pn::StateStream::jetLever,slot),bytes,sizeof bytes);
    book[0].Sent(slot,q,0,now);
}
bool Converged(Bus& b,std::string& why) {
    const std::uint8_t q=jetlever::Quantize(lever);
    for(int i=1;i<b.Count();++i) {
        std::uint8_t heard=0,flags=0;
        if(!book[i].Lever(kJet,b.Now(),&heard,&flags) || heard!=q){why="machine "+std::to_string(i)+" hears another lever";return false;}
    }
    return true;
}
}  // namespace jet

namespace infantry {
object_net::BasicGate<4> heard[kMax];
std::uint8_t mode[kMax];
std::uint32_t sequence=0;
std::uint64_t sentAt=0;
pn::Channel Channel() {
    pn::Channel c{};
    c.name="infantry fuze";c.magic=ammo_net::kFootMagic;c.version=1;
    c.minSize=c.maxSize=sizeof(ammo_net::Foot);
    c.lane=pn::laneInput;
    c.receive=+[](std::uint32_t peer,const char*,const void* bytes,std::size_t n,std::uint64_t) noexcept {
        ammo_net::Foot m;
        int slot=-1;
        if(!ammo_net::DecodeFoot(bytes,n,m) || !netref::IsPlayer(m.player,&slot) || slot!=0 ||
           !peer || peer!=Me().stack.HostPeer() || m.weapon[2]!=ammo_net::WeaponKey(L"launcher",8))return false;
        const int me=MeId();
        if(heard[me].AdmitSequence(m.origin,m.sequence))mode[me]=m.mode[2];
        return true;
    };
    c.reset=+[]() noexcept {heard[MeId()]={};};
    return c;
}
void Begin(Bus& b) {
    sequence=0;sentAt=0;
    for(int i=0;i<b.Count();++i){heard[i]={};mode[i]=0;}
}
void Frame(Bus&,Endpoint& e,std::uint64_t now) {
    if(!e.host)return;
    const std::uint8_t next=now<kEventMs ? 0 : 2;
    if(!ammo_net::Due(next,sequence!=0,mode[0],now,sentAt))return;
    mode[0]=next;sentAt=now;
    ammo_net::Foot m;
    netref::MakePlayer(0,m.player);
    m.origin=1;m.sequence=++sequence;m.weapon[2]=ammo_net::WeaponKey(L"launcher",8);m.mode[2]=next;
    e.stack.Broadcast(&m,sizeof(m));
}
bool Converged(Bus& b,std::string& why) {
    for(int i=0;i<b.Count();++i)if(mode[i]!=2) {
        why="machine "+std::to_string(i)+" missed the launcher mode";return false;
    }
    return true;
}
}  // namespace infantry

namespace points {
using namespace crew::support_points;
constexpr Settings settings{};
constexpr int price=275;
Pools pool;
Peer ledger[kMax];
Mirror clients[kMax];
bool dirty=false,spent=false,ignoreDedup=false;
unsigned applied=0,attempts=0,acksLost=0;
std::uint64_t last=0;
void Publish(std::uint32_t peer) noexcept {
    auto& e=Me();
    const int guest=netbus::bus->IdOf(e,peer);
    if(!e.host || guest<=0 || guest>=kMax)return;
    const Msg m=StateFor(pool,settings,&ledger[guest]);
    // SPTS is reliable, so stateLoss alone would never exercise a lost
    // acknowledgment. Withhold the receipt past the first retry on this leg.
    if(guest==1 && m.serial && netbus::bus->Cfg().stateLoss>0 &&
       netbus::bus->Now()<kEventMs+kChangeAgainMs+500){++acksLost;return;}
    unsigned char bytes[kWire];
    if(Encode(m,bytes,sizeof bytes))e.stack.Send(peer,bytes,sizeof bytes);
}
void ChangeHost(const Msg& m) noexcept {
    ++attempts;
    unsigned char bytes[kWire];
    if(Encode(m,bytes,sizeof bytes))Me().stack.SendHost(bytes,sizeof bytes);
}
pn::Channel Channel() {
    pn::Channel c{};
    c.name="support pt";c.magic=kMagic;c.version=kVersion;c.minSize=c.maxSize=kWire;c.lane=pn::laneSupport;
    c.joined=&Publish;
    c.reset=+[]() noexcept {if(Me().host)dirty=true;};
    c.receive=+[](std::uint32_t peer,const char*,const void* bytes,std::size_t n,std::uint64_t) noexcept {
        Msg m;
        if(!Decode(bytes,n,m))return false;
        auto& e=Me();
        if(m.kind==Kind::state) {
            if(!e.host && peer && peer==e.stack.HostPeer())clients[e.id].Hear(m);
        } else if(e.host) {
            const int guest=netbus::bus->IdOf(e,peer);
            if(guest<=0 || guest>=kMax)return false;
            if((ledger[guest].Next(m) || ignoreDedup) && m.team==0){pool.Apply(0,m.pt,settings);++applied;}
            dirty=true;
        }
        return true;
    };
    return c;
}
void Begin(Bus& b) {
    pool.Start(settings);dirty=true;spent=false;applied=attempts=acksLost=0;last=0;
    for(int i=0;i<b.Count();++i){ledger[i]={};clients[i].Start(settings,101u+static_cast<unsigned>(i));}
}
void Frame(Bus&,Endpoint& e,std::uint64_t now) {
    if(e.host) {
        if(e.stack.PeerCount() && StateDue(dirty,now-last)) {
            for(std::uint32_t p=1;p<=e.stack.PeerCount();++p)Publish(p);
            dirty=false;last=now;
        }
        return;
    }
    auto& m=clients[e.id];
    if(e.id==1 && !spent && now>=kEventMs) {
        Msg change;
        spent=m.Hold(0,price) && m.Commit(now,&change);
        if(spent){ChangeHost(change);ChangeHost(change);} // even an identical retry charges once
    }
    Retry(m,now,&ChangeHost);
}
bool Converged(Bus& b,std::string& why) {
    if(acksLost && attempts<3){why="missing acknowledgment did not trigger retry";return false;}
    if(!spent || applied!=1 || pool.team[0].points!=settings.start-price || pool.team[1].points!=settings.start) {
        why="charge missing, duplicated, or applied to the wrong team";return false;
    }
    for(int i=1;i<b.Count();++i) {
        const auto& m=clients[i];
        if(!m.heard || m.count || m.heldPt || m.Shown(0)!=settings.start-price || m.Shown(1)!=settings.start) {
            why="stale balance or unconfirmed change on machine "+std::to_string(i);return false;
        }
    }
    return true;
}
}  // namespace points

namespace fortress {
// An active battery keeps observing aircraft. Each endpoint owns the decoded
// sky, including the observation age used by its airburst check.
struct Sample { fortaa::Sky sky{};std::uint64_t frame=0; };
Sample sky[kMax];
std::uint64_t sent=0;
void Begin(Bus& b) {
    sent=0;
    for(int i=0;i<b.Count();++i)sky[i]={};
}
pn::Channel Channel() {
    pn::Channel c{};
    c.name="fortress AA";c.magic=fortaa::kMagic;c.version=fortaa::kVersion;
    c.minSize=12;c.lane=pn::laneVehicle;
    c.takesState=+[](const void*,std::size_t) noexcept {return true;};
    c.reset=+[]() noexcept {sky[MeId()]={};if(Me().host)sent=0;};
    c.receive=+[](std::uint32_t peer,const char*,const void* data,std::size_t size,std::uint64_t) noexcept {
        auto& local=sky[MeId()];
        if(!Me().host && peer && peer==Me().stack.HostPeer() && fortaa::Decode(local.sky,data,size))
            local.frame=netbus::bus->Frame();
        return true;
    };
    return c;
}
void Frame(Bus& b,Endpoint& e,std::uint64_t now) {
    if(!e.host || !fortaa::Due(b.Frame(),sent))return;
    auto& current=sky[0];
    current.frame=b.Frame();
    current.sky.count=now<kEventMs ? 2u : 1u;
    current.sky.planes[0].pos[0]=now<kEventMs ? 500.f : 120.f;
    current.sky.planes[0].pos[1]=200.f;
    current.sky.planes[1].pos[0]=-300.f;
    unsigned char bytes[pn::kMaxPayload];
    const auto n=fortaa::Encode(current.sky,bytes,sizeof bytes);
    if(n)e.stack.BroadcastState(pn::StateKey(pn::StateStream::fortressAA,0),bytes,n);
    sent=b.Frame();
}
bool Converged(Bus& b,std::string& why) {
    const float target[]={120,200,0},gone[]={-300,0,0};
    for(int i=0;i<b.Count();++i) {
        const auto& s=sky[i];
        if(!s.frame || b.Frame()-s.frame>fortaa::kFreshSteps || s.sky.count!=1 ||
           !fortaa::Airburst(s.sky,target,6.6f) || fortaa::Airburst(s.sky,gone,6.6f)) {
            why="stale or incorrect anti-aircraft target on machine "+std::to_string(i);return false;
        }
    }
    return true;
}
}  // namespace fortress

const Probe kProbes[]={
    {"fortress AA",&fortress::Channel,&fortress::Begin,&fortress::Frame,&fortress::Converged},
    {"support pt",&points::Channel,&points::Begin,&points::Frame,&points::Converged},
    {"infantry fuze",&infantry::Channel,&infantry::Begin,&infantry::Frame,&infantry::Converged},
    {"submarine drones",&sub::Channel,&sub::Begin,&sub::Frame,&sub::Converged},
    {"carrier drones",&carrier::Channel,&carrier::Begin,&carrier::Frame,&carrier::Converged},
    {"airdrop",&airdrop::Channel,&airdrop::Begin,&airdrop::Frame,&airdrop::Converged},
    {"arrival",&arrival::Channel,&arrival::Begin,&arrival::Frame,&arrival::Converged},
    {"qmark",&qmark::Channel,&qmark::Begin,&qmark::Frame,&qmark::Converged},
    {"jet lever",&jet::Channel,&jet::Begin,&jet::Frame,&jet::Converged},
};

// The pairs that do not converge today (the replication layer's work list; docs/notes/support-network.md 「已知不收敛」).
struct KnownRed { const char* channel;Scenario scenario;const char* why; };
// Fixed 2026-12-15 (ABI 3) and off the list: carrier drones / fault (the request resent on the host session anew,
// carrier_drone_net.h kRetryMs), airdrop / fault and late, arrival / fault and late (the host's retained one-shots sent
// again on joined: plugin_net_logic.h Retained), submarine drones / link (a link's blip no longer retires the epoch).
const std::vector<KnownRed> kKnownRed={};

// Channels registered in support_net.cpp RegisterPluginChannels that are not on the bus yet, and why (their receive
// reads or writes the game's objects with no pure seam yet). Each one put on the bus leaves this list.
const char* const kNotOnBus[]={
    "command (mapcmd: the host's ways / goals; command_net Session needs mapcmd's world)",
    "pvp (pvp_protocol: a lease probe a second; its world is the players' teams)",
    "enemy control (enemy_control_protocol Protocol: 18 game hooks)",
    "gravity (gravity_net: holds and flights of game objects)",
    "floatgun", "ultimate", "blackhole", "barrage (one-shot: barrage.cpp:808 a failed send only logged)",
    "player vehicle", "aura", "vehicler logistics", "runeblade", "runeblade melee (events)",
    "zw ring gun (events: zw_ringgun.cpp:176)", "terrain destruct (its own two-node test: terrain_destruct_net_test)",
    "building", "combined arms", "disc",
};

bool Listed(const char* channel,Scenario s,const char** why=nullptr) {
    for(const auto& k:kKnownRed)if(!std::strcmp(k.channel,channel) && k.scenario==s){if(why)*why=k.why;return true;}
    return false;
}

// Every kKnownRed row names a probe on the bus and a scenario Judge decides (fault, late, loss, link, overflow), once: a row that
// names nothing real would never turn green and never leave the list.
void CheckKnownRed() {
    for(std::size_t i=0;i<kKnownRed.size();++i) {
        const auto& k=kKnownRed[i];
        bool probe=false;
        for(const auto& p:kProbes)probe=probe || !std::strcmp(p.name,k.channel);
        if(!probe)std::printf("FAIL kKnownRed %s / %s: no such probe on the bus\n",k.channel,Name(k.scenario)),++failures;
        for(std::size_t j=0;j<i;++j)
            if(!std::strcmp(kKnownRed[j].channel,k.channel) && kKnownRed[j].scenario==k.scenario)
                std::printf("FAIL kKnownRed %s / %s listed twice\n",k.channel,Name(k.scenario)),++failures;
    }
}

void World(Bus& b,Endpoint& e,std::uint64_t now) { for(const auto& p:kProbes)p.frame(b,e,now); }

std::unique_ptr<Bus> Room(const netbus::Config& config) {
    auto b=std::make_unique<Bus>(config,&World);
    for(int i=0;i<b->Count();++i)for(const auto& p:kProbes)Check(b->At(i).stack.Register(p.channel()),"channel registered");
    for(const auto& p:kProbes)p.begin(*b);
    return b;
}

// Runs a scenario; true for each probe that converged.
std::vector<bool> Play(Scenario s,const netbus::Config& base) {
    netbus::Config config=base;
    if(s==Scenario::loss){config.stateLoss=0.5;config.stateJitterMs=120;}
    if(s==Scenario::link)config.scope=netbus::Scope::link;
    if(s==Scenario::overflow)config.outboxPerPeer=2;   // one guest's few messages over its bound (net_outbox.h)
    auto b=Room(config);
    b->ignoreOverflow=ignoreOverflow;   // the mutation check (`netbus_test overflow ignore-overflow`: red)
    if(s==Scenario::late)b->At(3).lateMs=kEventMs+1500;   // its link up 1.5 s after the event, the room playing since 0
    // Guest 1's backlog stuck from before the event to 1.5 s after it (the hull still boring down: arrival::kSinkMs):
    // every reliable message to it WOULD_BLOCK, the senders' outboxes to it overflow, its link READY throughout.
    if(s==Scenario::overflow){b->At(1).jammedFrom=kSettleMs-1000;b->At(1).jammedUntil=kEventMs+1500;}
    b->Run(kEventMs-b->Now()+config.frameMs);   // the event frame
    if(s==Scenario::fault)b->FaultRoom();       // its messages in flight (latencyMs > frameMs): every link's
    if(s==Scenario::link)b->FaultLink(1);
    // Converging is agreeing once the trouble ends: the loss stops for the last kHealMs. While half of every state message
    // is lost a heartbeat channel is, at any one moment, silent a while by design (jet lever: three heartbeats lost in a
    // row, about 1 in 16, and the engine is not heard of: kSilentMs); judged then, the result is the seed's.
    b->Run(kRunMs-kHealMs-b->Now());
    if(s==Scenario::loss)Check(points::acksLost>0,"SPTS: actually lost a host receipt before the retry");
    b->Settings().stateLoss=0;b->Settings().stateJitterMs=0;
    b->Run(kRunMs-b->Now());
    if(s==Scenario::overflow)Check(b->At(0).outbox.Overflows()>0,"overflow: the host's outbox to guest 1 overflowed");
    std::vector<bool> ok;
    std::printf("%s: %llu frames, %llu generation faults\n",Name(s),static_cast<unsigned long long>(b->Frame()),
                static_cast<unsigned long long>(b->Faults()));
    for(const auto& p:kProbes) {
        std::string why;
        const bool good=p.converged(*b,why);
        ok.push_back(good);
        std::printf("  %-18s %s%s%s\n",p.name,good ? "converged" : "DIVERGED",good ? "" : ": ",why.c_str());
    }
    return ok;
}

void Judge(Scenario s) {
    const auto ok=Play(s,netbus::Config{});
    std::size_t i=0;
    for(const auto& p:kProbes) {
        const char* why=nullptr;
        const bool red=Listed(p.name,s,&why);
        if(red && ok[i])std::printf("FAIL %s/%s converges now: take it off kKnownRed\n",p.name,Name(s)),++failures;
        if(!red && !ok[i])std::printf("FAIL %s/%s does not converge (not in kKnownRed)\n",p.name,Name(s)),++failures;
        ++i;
    }
}

// The bus's own model, on two bare probe channels of its own (not production: they only count what arrives).
std::vector<std::pair<int,std::vector<unsigned char>>> heard[kMax];
pn::Channel Recorder() {
    pn::Channel c{};
    c.name="recorder";c.magic=0x52434552u;
    c.takesState=+[](const void*,std::size_t) noexcept { return true; };
    c.receive=+[](std::uint32_t peer,const char*,const void* b,std::size_t n,std::uint64_t) noexcept {
        const auto* p=static_cast<const unsigned char*>(b);
        heard[MeId()].push_back({static_cast<int>(peer),std::vector<unsigned char>(p,p+n)});
        return true;
    };
    return c;
}
void Message(unsigned char (&m)[8],unsigned char n) { const std::uint32_t magic=0x52434552u;std::memcpy(m,&magic,4);m[4]=n;m[5]=m[6]=m[7]=0; }
std::unique_ptr<Bus> Bare(netbus::Config config) {
    for(auto& h:heard)h.clear();
    auto b=std::make_unique<Bus>(config);
    for(int i=0;i<b->Count();++i)b->At(i).stack.Register(Recorder());
    b->Run(1500);   // a guest's first hello goes 1 s after its session starts (Session::Start: the bus's clock starts at 1)
    return b;
}
void Do(Bus& b,int id,void (*f)(Bus&,Endpoint&)) { netbus::current=id;f(b,b.At(id));netbus::current=-1; }

void BusModel() {
    netbus::Config config;
    {   // guest 1 -> guest 2: relayed by the host (two hops, the host's uplink counts it); reliable order kept
        auto b=Bare(config);
        Check(b->At(1).stack.Ready() && b->At(3).stack.Ready(),"every machine ready after the handshake");
        Do(*b,1,[](Bus& bb,Endpoint& e) {
            for(unsigned char n=0;n<20;++n){unsigned char m[8];Message(m,n);e.stack.Send(bb.PeerOf(e,2),m,sizeof m);}
        });
        b->Run(config.latencyMs+config.frameMs);
        Check(heard[2].empty(),"a guest's message to a guest takes two hops");
        b->Run(config.latencyMs+config.frameMs);
        Check(heard[2].size()==20,"relayed messages all arrive");
        bool order=true;
        for(unsigned i=0;i<heard[2].size();++i)order=order && heard[2][i].second[4]==i && heard[2][i].first==static_cast<int>(b->PeerOf(b->At(2),1));
        Check(order,"in the sender's order, from the sender's peer index");
        Check(b->At(0).relayed[0x52434552u].packets==20,"the host's uplink carries the relay");
    }
    {   // a steady room: one channel update a frame (support_net.cpp: the closing CommandContext; the first only if moved)
        auto b=Bare(config);
        const unsigned before=b->At(1).updates;
        for(int i=0;i<10;++i)b->Step();
        Check(b->At(1).updates==before+10,"a steady room's channels are updated once a frame");
    }
    {   // state: latest-wins, an unread one overwritten in place, an older one dropped
        auto b=Bare(config);
        Do(*b,0,[](Bus& bb,Endpoint& e) {
            for(unsigned char n=0;n<5;++n){unsigned char m[8];Message(m,n);e.stack.SendState(bb.PeerOf(e,1),7,m,sizeof m);}
        });
        b->Settings().perFrameCap=0;   // machine 1 reads nothing for a while
        b->Run(config.latencyMs+2*config.frameMs);
        Check(b->At(1).inbox.size()==1 && b->At(1).inbox.front().bytes[4]==4,"five states of one key: the newest queued, once");
        b->Settings().perFrameCap=512;b->Step();
        Check(heard[1].size()==1,"the queued state taken");
    }
    {   // the inbox's cap: over it the wires wait in flight (backpressure, never a fault), in order
        netbus::Config small=config;small.inboxCap=8;
        auto b=Bare(small);
        b->Settings().perFrameCap=0;
        Do(*b,0,[](Bus& bb,Endpoint& e) {
            for(unsigned char n=0;n<20;++n){unsigned char m[8];Message(m,n);e.stack.Send(bb.PeerOf(e,1),m,sizeof m);}
        });
        const auto faults=b->Faults();
        const unsigned resets=b->At(1).resets;
        b->Run(config.latencyMs+4*config.frameMs);
        Check(b->Faults()==faults && b->At(1).inbox.size()==8,"an inbox at its cap holds the rest back, no fault");
        b->Settings().perFrameCap=512;
        b->Run(500);
        bool order=heard[1].size()==20;
        for(unsigned k=0;order && k<20;++k)order=heard[1][k].second[4]==k;
        Check(order,"and every one arrives after, in order");
        Check(b->At(1).resets==resets && b->At(1).stack.Ready(),"no channel reset");
    }
    {   // WOULD_BLOCK: a sender's backlog to one peer over its limit waits in the outbox (net_outbox.h), in order
        netbus::Config tight=config;tight.pendingCap=4;
        auto b=Bare(tight);
        Do(*b,0,[](Bus& bb,Endpoint& e) {
            for(unsigned char n=0;n<12;++n){unsigned char m[8];Message(m,n);Check(e.stack.Send(bb.PeerOf(e,1),m,sizeof m),"taken");}
        });
        Check(b->At(0).wouldBlock>0 && b->At(0).outbox.Count()==8,"over the backlog: WOULD_BLOCK, kept in the outbox");
        b->Run(1000);
        bool order=heard[1].size()==12;
        for(unsigned k=0;order && k<12;++k)order=heard[1][k].second[4]==k;
        Check(order && !b->At(0).outbox.Count(),"sent on the next frames, every one in order");
    }
    {   // the per-frame cap
        auto b=Bare(config);
        b->Settings().perFrameCap=4;
        Do(*b,0,[](Bus& bb,Endpoint& e) {
            for(unsigned char n=0;n<10;++n){unsigned char m[8];Message(m,n);e.stack.Send(bb.PeerOf(e,1),m,sizeof m);}
        });
        b->Run(config.latencyMs+config.frameMs);   // delivered at the frame after the latency, the next frame takes them
        Check(heard[1].size()==4,"a frame takes at most perFrameCap");
        b->Step();
        Check(heard[1].size()==8,"and the rest waits for the next frames");
    }
    {   // a member leaves: the room's shape changed, nobody resumes (support_net.cpp Start)
        auto b=Bare(config);
        b->Leave(3);
        b->Run(1000);
        Check(b->At(0).blocked && b->At(1).blocked && b->At(2).blocked,"the others refuse to resume until the next mission");
        Check(!b->At(0).stack.Ready(),"and their channels are not ready");
    }
    {   // the same machines in a new roster (Coop's world change): every machine resumes, the host's new epoch resets once
        auto b=Bare(config);
        const unsigned resets=b->At(2).resets;
        const auto epoch=b->At(0).session.Epoch();
        b->Reroster();
        b->Run(1000);
        Check(b->At(0).session.Epoch()!=epoch && b->At(2).session.Epoch()==b->At(0).session.Epoch(),"resumed with the host's new epoch");
        Check(b->At(2).resets==resets+1 && b->At(2).stack.Ready(),"every channel reset once by it");
    }
    {   // a guest's link alone (Scope::link): that peer's session ends for the others and back; nothing else moves
        netbus::Config link=config;link.scope=netbus::Scope::link;
        auto b=Bare(link);
        const auto epoch=b->At(0).session.Epoch();
        unsigned resets[4];for(int i=0;i<4;++i)resets[i]=b->At(i).resets;
        b->FaultLink(2);
        b->Step();
        Check(!b->At(0).peerSessions[b->PeerOf(b->At(0),2)] && !b->At(2).peerSessions[b->PeerOf(b->At(2),0)],
              "the host's session with guest 2 and guest 2's with the host end");
        Check(b->At(0).peerSessions[b->PeerOf(b->At(0),1)] && b->At(1).peerSessions[b->PeerOf(b->At(1),3)],
              "the other pairs' stay");
        Check(b->At(0).stack.Ready() && b->At(1).stack.Ready() && b->At(2).stack.Ready(),"every machine's channels stay up");
        b->Run(1000);
        bool back=true;
        for(int i=0;i<4;++i)for(int j=0;j<4;++j)if(i!=j)back=back && b->At(i).peerSessions[b->PeerOf(b->At(i),j)];
        Check(back,"every pair's session back");
        bool same=b->At(0).session.Epoch()==epoch;
        for(int i=0;i<4;++i)same=same && b->At(i).resets==resets[i] && b->At(i).session.Epoch()==epoch;
        Check(same,"the same epoch, no channel reset anywhere");
    }
    {   // support_net_logic.h, the link of one peer as RefreshPeers reads it
        namespace snl=crew::support_net_logic;
        snl::Link l;unsigned downs=0,ups=0;
        const auto down=[&](std::uint32_t,std::uint64_t){++downs;};
        const auto up=[&](std::uint32_t){++ups;};
        snl::RefreshPeer(l,1,5,false,down,up);Check(!downs && !ups && !l.ready && !snl::PeerSession(l,77),"CONNECTING: neither up nor a session");
        snl::RefreshPeer(l,1,5,true,down,up);Check(ups==1 && l.ready,"READY: up");
        snl::RefreshPeer(l,1,5,true,down,up);Check(ups==1 && !downs,"the same READY generation: nothing");
        const std::uint64_t first=snl::PeerSession(l,77);
        Check(first && !snl::PeerSession(l,0),"a session only with the handshake done");
        snl::RefreshPeer(l,1,6,true,down,up);
        Check(downs==1 && ups==2 && l.ready,"READY G1 -> READY G2 within one read: down, then up (#577 review)");
        const std::uint64_t second=snl::PeerSession(l,77);
        Check(second && second!=first,"a new generation: a new session");
        snl::Overflowed(l,1,[&](std::uint32_t){++downs;});
        Check(downs==2 && l.ready && snl::PeerSession(l,77) && snl::PeerSession(l,77)!=second,
              "an overflow: Session::LinkDown, a new session, the link held");
        snl::RefreshPeer(l,1,0,false,down,up);Check(downs==3 && !l.ready && !snl::PeerSession(l,77),"the link gone: down, no session");
    }
    {   // EDF6Coop's new generation READY within the frame the old one ended (transportFrames 0): down and up both seen
        netbus::Config flip=config;flip.scope=netbus::Scope::link;flip.transportFrames=0;
        auto b=Bare(flip);
        const unsigned downs=b->At(0).linkDowns,ups=b->At(0).linkUps,guestUps=b->At(2).linkUps;
        const std::uint32_t peer=b->PeerOf(b->At(0),2);
        const std::uint64_t before=b->At(0).peerSessions[peer];
        b->FaultLink(2);
        b->Step();
        // Guest 2: its link to the host and the two pairs relayed over it (each pair's generation is both links').
        Check(b->At(0).linkDowns==downs+1 && b->At(0).linkUps==ups+1 && b->At(2).linkUps==guestUps+3,
              "READY G1 -> READY G2 in one frame: the host and the guest see the link down, then up");
        b->Run(1000);
        Check(b->At(0).peerSessions[peer] && b->At(0).peerSessions[peer]!=before,"the host's session with guest 2 anew");
    }
    {   // one guest's backlog stuck (its link READY): the host's outbox to it overflows (net_outbox.h); that guest's session
        // renewed (support_net_logic.h Overflowed), the others' untouched, the room's epoch kept
        netbus::Config jam=config;jam.outboxPerPeer=4;
        auto b=Bare(jam);
        const std::uint32_t g1=b->PeerOf(b->At(0),1),g2=b->PeerOf(b->At(0),2);
        const std::uint64_t s1=b->At(0).peerSessions[g1],s2=b->At(0).peerSessions[g2],epoch=b->At(0).session.Epoch();
        const unsigned resets=b->At(1).resets;
        b->At(1).jammedFrom=b->Now();b->At(1).jammedUntil=b->Now()+500;
        Do(*b,0,[](Bus& bb,Endpoint& e) {
            unsigned taken=0;
            for(unsigned char n=0;n<5;++n){unsigned char m[8];Message(m,n);taken+=e.stack.Send(bb.PeerOf(e,1),m,sizeof m) ? 1u : 0u;}
            Check(taken==4,"four kept, the fifth over the bound not taken");
        });
        Check(b->At(0).outbox.Overflows()==1 && !b->At(0).outbox.CountOf(g1),"the overflow drops that guest's waiting messages");
        b->Step();
        Check(!b->At(0).peerSessions[g1] && b->At(0).peerSessions[g2]==s2,"its session ended at once (its hello wanted again), the others' stay");
        b->Run(2000);
        Check(b->At(0).peerSessions[g1] && b->At(0).peerSessions[g1]!=s1,"its session anew once the backlog drains: every channel joined again");
        Check(b->At(0).session.Epoch()==epoch && b->At(1).resets==resets && b->At(1).stack.Ready(),"the same epoch, no channel reset");
    }
}

// Packets and bytes a second, by machine and channel: a 4-machine room playing every channel on the bus for 60 s.
void Baseline() {
    netbus::Config config;
    auto b=Room(config);
    b->Run(kEventMs+5000-b->Now());
    b->ClearCounters();
    const std::uint64_t from=b->Now();
    b->Run(60000);
    const double seconds=static_cast<double>(b->Now()-from)/1000.0;
    std::printf("baseline: %u machines, %.0f s, latency %llu ms, frame %llu ms\n",config.machines,seconds,
                static_cast<unsigned long long>(config.latencyMs),static_cast<unsigned long long>(config.frameMs));
    std::printf("| machine | channel | sent pkt/s | sent B/s | relayed pkt/s | relayed B/s | received pkt/s | received B/s |\n");
    std::printf("|---|---|---:|---:|---:|---:|---:|---:|\n");
    for(int i=0;i<b->Count();++i) {
        Endpoint& e=b->At(i);
        std::map<std::uint32_t,bool> heads;
        for(auto& kv:e.sent)heads[kv.first]=true;
        for(auto& kv:e.relayed)heads[kv.first]=true;
        for(auto& kv:e.received)heads[kv.first]=true;
        netbus::Counter total[3];
        for(auto& kv:heads) {
            const pn::Channel* c=e.stack.Channels().Find(&kv.first,4);
            const netbus::Counter s=e.sent[kv.first],r=e.relayed[kv.first],in=e.received[kv.first];
            total[0].packets+=s.packets;total[0].bytes+=s.bytes;total[1].packets+=r.packets;total[1].bytes+=r.bytes;
            total[2].packets+=in.packets;total[2].bytes+=in.bytes;
            std::printf("| %s %d | %s | %.1f | %.0f | %.1f | %.0f | %.1f | %.0f |\n",e.host ? "host" : "guest",i,
                        c ? c->name : kv.first==crew::support_net::kMagic ? "support session" : "?",
                s.packets/seconds,s.bytes/seconds,r.packets/seconds,r.bytes/seconds,in.packets/seconds,in.bytes/seconds);
        }
        std::printf("| %s %d | **total** | %.1f | %.0f | %.1f | %.0f | %.1f | %.0f |\n",e.host ? "host" : "guest",i,
            total[0].packets/seconds,total[0].bytes/seconds,total[1].packets/seconds,total[1].bytes/seconds,
            total[2].packets/seconds,total[2].bytes/seconds);
    }
}
}  // namespace

int main(int argc,char** argv) {
    const std::string what=argc>1 ? argv[1] : "";
    ignoreOverflow=argc>2 && std::string(argv[2])=="ignore-overflow";
    points::ignoreDedup=argc>2 && std::string(argv[2])=="ignore-dedup";
    CheckKnownRed();
    if(what=="bus")BusModel();
    else if(what=="fault")Judge(Scenario::fault);
    else if(what=="late")Judge(Scenario::late);
    else if(what=="loss")Judge(Scenario::loss);
    else if(what=="link")Judge(Scenario::link);
    else if(what=="overflow")Judge(Scenario::overflow);
    else if(what=="baseline")Baseline();
    else if(what=="list") {
        std::printf("known red (the replication layer's work list):\n");
        for(const auto& k:kKnownRed)std::printf("  %s / %s: %s\n",k.channel,Name(k.scenario),k.why);
        std::printf("not on the bus yet:\n");
        for(const char* n:kNotOnBus)std::printf("  %s\n",n);
    } else {
        std::printf("usage: netbus_test bus|fault|late|loss|link|overflow|baseline|list [ignore-overflow|ignore-dedup]\n");
        return 2;
    }
    if(failures){std::printf("%d failure(s)\n",failures);return 1;}
    std::printf("ok\n");
    return 0;
}
