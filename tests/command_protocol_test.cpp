#include "../src/net_object_ref.h"
#include "../src/command_protocol.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <vector>
#include <limits>
namespace crew { void Log(const char*,...) noexcept {} }   // lazy_rows.h (Session's peers): its MEMORY line
using namespace crew;
using namespace crew::command_net;
namespace {
int checks=0;
void Check(bool ok,const char* why){++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}}
struct Room;
struct Node {Room* room;unsigned index;std::unique_ptr<Session> session=std::make_unique<Session>();unsigned executed=0;const char* sender=nullptr;
    std::uint32_t lastFlags=0,lastParam=0;mapcmd::Order lastOrder=mapcmd::Order::none;};
struct Packet {unsigned from,to;Message message;};
struct Room {
    std::vector<std::unique_ptr<Node>> nodes;std::deque<Packet> queue;std::vector<Packet> sent;
    std::uint64_t now=10000,epoch=77;unsigned drop=99;Kind dropKind=Kind::result;
    explicit Room(unsigned count=3,bool capable=true);
    unsigned Peer(unsigned here,unsigned global)const{return global<here ? global+1 : global;}
    unsigned Global(unsigned here,unsigned peer)const{return peer<=here ? peer-1 : peer;}
    const char* Name(unsigned n)const{return n==0 ? "host" : n==1 ? "client-one" : "client-two";}
    void Deliver(const Packet& p){nodes[p.to]->session->Receive(Peer(p.to,p.from),Name(p.from),p.message,now);}
    void Pump(){while(!queue.empty()){auto p=queue.front();queue.pop_front();if(p.to==drop && p.message.kind==dropKind)continue;Deliver(p);}}
    void Step(unsigned ms=300){now+=ms;for(unsigned i=0;i<nodes.size();++i)nodes[i]->session->Update(true,i==0,epoch,i ? Peer(i,0) : 0,static_cast<unsigned>(nodes.size()-1),now);Pump();}
};
bool Send(void* ptr,std::uint32_t peer,const Message& m) noexcept {
    auto& n=*static_cast<Node*>(ptr);auto& r=*n.room;
    unsigned char bytes[kWireSize];Message decoded;
    if(!Encode(m,bytes,sizeof(bytes)) || !Decode(bytes,sizeof(bytes),decoded))return false;
    Packet p{n.index,r.Global(n.index,peer),decoded};r.queue.push_back(p);r.sent.push_back(p);return true;
}
void Execute(void* ptr,const char* sender,const Request& r,Message::Result* out) noexcept {
    auto& n=*static_cast<Node*>(ptr);++n.executed;n.sender=sender;n.lastFlags=r.flags;n.lastParam=r.command.param;n.lastOrder=r.command.order;
    for(unsigned i=0;i<r.count;++i)out[i]={static_cast<unsigned>(i==1 ? NpcCommandReason::notOwner : NpcCommandReason::none),i==1 ? 0u : 4u};
}
Room::Room(unsigned count,bool capable) {
    for(unsigned i=0;i<count;++i){
        auto n=std::make_unique<Node>();n->room=this;n->index=i;n->session->Configure({n.get(),&Send,(i==0 && !capable) ? nullptr : &Execute});
        nodes.push_back(std::move(n));
    }
    Step();
}
Request Make(unsigned count=1,mapcmd::Order order=mapcmd::Order::guard) {
    // The requester: a player's reference (net_object_ref.h: slot 2); the units and the focus: NetIds.
    Request r;r.count=count;r.command={order,{20,0,30}};crew::netref::MakePlayer(2,r.requester);
    if(order==mapcmd::Order::focus)r.focus[0]=100;
    for(unsigned i=0;i<count && i<kCommandNetUnits;++i)r.units[i][0]=static_cast<unsigned char>(i+1);
    return r;
}
Packet Find(const Room& r,Kind kind,unsigned from){for(const auto& p:r.sent)if(p.from==from && p.message.kind==kind)return p;Check(false,"packet recorded");return {};}
void Codec() {
    Message m;m.kind=Kind::request;m.epoch=7;m.sequence=4;m.request=Make(16,mapcmd::Order::focus);
    unsigned char bytes[kWireSize];std::memset(bytes,0xCD,sizeof(bytes));Message copy;
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.count==16,"full canonical command packet round trip");
    Check(Owned(bytes,sizeof(bytes)),"separate magic can route without a second poll");
    for(unsigned i=0;i<sizeof(bytes);++i)Check(!Decode(bytes,i,copy),"truncated packet rejected");
    bytes[4]=static_cast<unsigned char>(kVersion+1);Check(Owned(bytes,sizeof(bytes)) && !Decode(bytes,sizeof(bytes),copy),"newer command version consumed but never executed");
    m.request.units[0][20]=1;Check(!Encode(m,bytes,sizeof(bytes)),"dirty native identity padding rejected");m.request.units[0][20]=0;
    std::memcpy(m.request.units[1],m.request.units[0],32);Check(!Encode(m,bytes,sizeof(bytes)),"duplicate unit cannot execute twice");
    m.request=Make(1);m.request.command.at[1]=std::numeric_limits<float>::infinity();Check(!Encode(m,bytes,sizeof(bytes)),"nonfinite guard point refused");
    m.request=Make(1,mapcmd::Order::focus);std::memset(m.request.focus,0,32);Check(!Encode(m,bytes,sizeof(bytes)),"focus needs explicit registered enemy identity");
    m.request=Make(2);m.request.formationTotal=5;m.request.formationSlots[0]=1;m.request.formationSlots[1]=4;
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.formationSlots[1]==4,"mixed-selection global formation indices round trip");
    m.request.formationSlots[1]=1;Check(!Encode(m,bytes,sizeof(bytes)),"duplicate formation slot rejected");
    m.request.formationTotal=97;Check(!Encode(m,bytes,sizeof(bytes)),"formation total bounded to map selection capacity");
    // Version 3: the RTS orders carry their formation slots as guard does; nothing past the last order decodes.
    // Version 4: WITHDRAW (a squad's transport sent off) is an order with no point and no slots.
    m.request=Make(1,mapcmd::Order::withdraw);
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.command.order==mapcmd::Order::withdraw,
          "WITHDRAW round trips");
    // Version 5: DISMOUNT ALL (DISMOUNT now leaves the driver and the gunners aboard) and the noPassengers refusal.
    m.request=Make(1,mapcmd::Order::dismountAll);
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.command.order==mapcmd::Order::dismountAll,
          "DISMOUNT ALL round trips");
    Check(static_cast<int>(mapcmd::Order::dismountAll)==12,"DISMOUNT ALL is appended (12): the older orders keep their wire values");
    // Version 6: HOLD (13), no point and no formation slots (the authority reads where its unit stands).
    m.request=Make(1,mapcmd::Order::hold);
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.command.order==mapcmd::Order::hold,
          "HOLD round trips");
    m.request.formationTotal=1;
    Check(!Encode(m,bytes,sizeof(bytes)),"HOLD carries no formation slots");
    Check(static_cast<int>(mapcmd::Order::hold)==13 && static_cast<int>(mapcmd::Order::formation)==14 &&
          static_cast<int>(mapcmd::Order::fastMove)==15 && mapcmd::kLastOrder==mapcmd::Order::decoy,
          "HOLD is appended (13), the formation order after it (14), the Broken Arrow orders after that (15..22)");
    Check(kVersion==14,"the wire is version 14 (the squad numbers with the goals), the one spoken (net-6: no negotiation)");
    {   // The requester only a player's reference, a unit only a NetId, the focus either (an enemy player in PvP).
        Request r=Make(2,mapcmd::Order::focus);
        Check(ValidRequest(r),"a focus by its NetId");
        crew::netref::MakePlayer(4,r.focus);Check(ValidRequest(r),"a focus that is a player, by its slot");
        std::memcpy(r.focus,r.requester,32);Check(!ValidRequest(r),"the requester as its own focus refused");
        r=Make(2,mapcmd::Order::focus);std::memset(r.requester,0,32);r.requester[0]=200;
        Check(!ValidRequest(r),"a requester by a NetId refused");
        r=Make(2,mapcmd::Order::focus);crew::netref::MakePlayer(4,r.units[1]);Check(!ValidRequest(r),"a player as a unit refused");
        r=Make(2,mapcmd::Order::focus);r.focus[21]=3;Check(!ValidRequest(r),"a focus neither a NetId nor a player's refused");
    }
    for(auto order:{mapcmd::Order::move,mapcmd::Order::attackMove}) {
        m.request=Make(2,order);m.request.formationTotal=3;m.request.formationSlots[0]=0;m.request.formationSlots[1]=2;
        Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.command.order==order &&
              copy.request.formationSlots[1]==2,"a move / attack-move with its global formation slots round trips");
    }
    m.request=Make(2,mapcmd::Order::follow);m.request.formationTotal=3;m.request.formationSlots[1]=2;
    Check(!Encode(m,bytes,sizeof(bytes)),"formation slots only on point orders");
    m.request=Make(1);Check(Encode(m,bytes,sizeof(bytes)),"a guard encodes");
    {   // The order is the ninth word (magic, version, kind, reserved, epoch x2, sequence, count, order).
        constexpr std::size_t kOrderAt=32;Message out;
        const std::uint32_t last=static_cast<std::uint32_t>(mapcmd::kLastOrder),past=last+1;
        unsigned char edit[kWireSize];std::memcpy(edit,bytes,sizeof(edit));
        std::uint32_t was;std::memcpy(&was,edit+kOrderAt,4);
        Check(was==static_cast<std::uint32_t>(mapcmd::Order::guard),"the order word where the codec writes it");
        std::memcpy(edit+kOrderAt,&last,4);
        const std::uint32_t param=0;std::memcpy(edit+52,&param,4);   // DECOY (the last) takes no parameter
        Check(Decode(edit,sizeof(edit),out) && out.request.command.order==mapcmd::kLastOrder,"the last order decodes");
        std::memcpy(edit+kOrderAt,&past,4);
        Check(!Decode(edit,sizeof(edit),out),"an order past the last one is not decoded");
    }
}
// The Shift queue's flag and the formation order, in the word after `kind` and the one after the point. A build before
// version 8 (its requester a NetId, which a stock mission numbers per machine) is neither read nor written to.
void Version8() {
    Message m;m.kind=Kind::request;m.epoch=7;m.sequence=4;m.request=Make(2,mapcmd::Order::move);m.request.flags=kQueued;
    m.request.formationTotal=2;m.request.formationSlots[0]=0;m.request.formationSlots[1]=1;
    unsigned char bytes[kWireSize];Message copy;
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && bytes[4]==kVersion && copy.request.flags==kQueued,
          "a queued move round trips");
    {std::uint32_t flags;std::memcpy(&flags,bytes+12,4);Check(flags==kQueued,"the queue's flag is the word after kind");}
    m.request.flags=kQueued|2u;Check(!Encode(m,bytes,sizeof(bytes)),"an unknown flag refused");
    m.request=Make(1,mapcmd::Order::follow);m.request.flags=kQueued;Check(!Encode(m,bytes,sizeof(bytes)),"only a point order is queued");
    m.request=Make(2,mapcmd::Order::formation);m.request.command.param=mapcmd::FormationParam(-2,4);
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.command.order==mapcmd::Order::formation &&
          copy.request.command.param==m.request.command.param,"the formation order and its parameter round trip");
    {std::uint32_t param;std::memcpy(&param,bytes+52,4);Check(param==m.request.command.param,"the parameter is the word after the point");}
    m.request.command.param=0;Check(!Encode(m,bytes,sizeof(bytes)),"a formation order saying nothing refused");
    m.request=Make(1,mapcmd::Order::guard);m.request.command.param=3;Check(!Encode(m,bytes,sizeof(bytes)),"a parameter on another order refused");
    // Version 10: DISMOUNT ALL's choice (all but the driver, some classes' riders) in the same word; DISMOUNT takes none.
    m.request=Make(1,mapcmd::Order::dismountAll);m.request.command.param=mapcmd::kDismountKeepDriver|mapcmd::kDismountWingDiver;
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.command.param==m.request.command.param,
          "DISMOUNT ALL's choice round trips");
    m.request.command.param=mapcmd::kDismountKeepDriver;Check(Encode(m,bytes,sizeof(bytes)),"all but the driver");
    m.request.command.param=mapcmd::kDismountWingDiver;Check(!Encode(m,bytes,sizeof(bytes)),"a class without keeping the driver refused");
    m.request.command.param=mapcmd::kDismountKeepDriver|0x10u;Check(!Encode(m,bytes,sizeof(bytes)),"an unknown class bit refused");
    m.request=Make(1,mapcmd::Order::dismount);m.request.command.param=mapcmd::kDismountKeepDriver;
    Check(!Encode(m,bytes,sizeof(bytes)),"DISMOUNT (the passengers) takes no choice");
    m.request=Make(1,mapcmd::Order::formation);m.request.command.param=mapcmd::FormationParam(2,-1);m.request.formationTotal=1;
    Check(!Encode(m,bytes,sizeof(bytes)),"no formation slots on the formation order");
    m=Message{};m.kind=Kind::request;m.epoch=7;m.sequence=5;m.request=Make(1,mapcmd::Order::hold);
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy),"a HOLD round trips");
    for(std::uint32_t old:{6u,7u}) {
        unsigned char edit[kWireSize];std::memcpy(edit,bytes,sizeof(edit));std::memcpy(edit+4,&old,4);
        Check(Owned(edit,sizeof(edit)) && !Decode(edit,sizeof(edit),copy),"an older build's request is consumed, never read");
    }
    Check(Encode(m,bytes,sizeof(bytes)) && bytes[4]==kVersion && !bytes[5] && !bytes[6] && !bytes[7],"everything goes out at version 14");
    for(std::uint32_t old:{12u,13u}) {   // A build before the goals, or before the squad numbers, is not spoken to either way.
        unsigned char edit[kWireSize];std::memcpy(edit,bytes,sizeof(edit));std::memcpy(edit+4,&old,4);
        Check(Owned(edit,sizeof(edit)) && !Decode(edit,sizeof(edit),copy),"a version-12 / 13 message is consumed, never read");
    }
}
// Version 11: the Broken Arrow orders, a point order's line (a right drag) in its parameter, the switches' params, and
// the pings (Kind::ping), relayed by the host to every other member when the sender speaks for its player.
bool Speaks(void*,const char* puid,const unsigned char* requester) noexcept {
    return puid && !std::strcmp(puid,"client-one") && crew::netref::IsPlayer(requester);
}
void Version11() {
    Message m;m.kind=Kind::request;m.epoch=7;m.sequence=9;
    unsigned char bytes[kWireSize];Message copy;
    for(auto order:{mapcmd::Order::reverseMove,mapcmd::Order::unloadAt}) {
        m.request=Make(1,order);
        Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.command.order==order,
              "REVERSE / UNLOAD AT round trip");
        m.request.flags=kQueued;Check(Encode(m,bytes,sizeof(bytes)),"and are queued as the point orders they are");
        m.request.flags=0;m.request.command.param=mapcmd::LineParam(0.5f,30.0f);
        Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.command.param==m.request.command.param,
              "a right drag's line rides on a point order");
    }
    m.request=Make(2,mapcmd::Order::move);m.request.command.param=0x1234u;
    Check(!Encode(m,bytes,sizeof(bytes)),"a move's parameter that is no line refused");
    m.request=Make(1,mapcmd::Order::holdFire);m.request.command.param=1;
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.command.param==1,"HOLD FIRE on round trips");
    m.request.command.param=0;Check(Encode(m,bytes,sizeof(bytes)),"HOLD FIRE off");
    m.request.command.param=2;Check(!Encode(m,bytes,sizeof(bytes)),"HOLD FIRE's switch is 0 / 1");
    m.request.command.param=mapcmd::LineParam(0.5f,30.0f);Check(!Encode(m,bytes,sizeof(bytes)),"no line on a switch");
    m.request=Make(1,mapcmd::Order::altitude);m.request.command.param=mapcmd::kAltitudeHigh;
    Check(Encode(m,bytes,sizeof(bytes)),"ALTITUDE high");
    m.request.flags=kQueued;Check(!Encode(m,bytes,sizeof(bytes)),"a switch is not queued");
    for(auto order:{mapcmd::Order::sprint,mapcmd::Order::decoy}) {
        m.request=Make(1,order);
        Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.command.order==order,
              "SPRINT / DECOY round trip");
        m.request.command.param=1;Check(!Encode(m,bytes,sizeof(bytes)),"with no parameter");
    }
    {   // The ping's codec: a player's point and its kind, nothing else.
        Message p;p.kind=Kind::ping;p.epoch=7;p.sequence=1;crew::netref::MakePlayer(2,p.request.requester);
        p.request.command.at[0]=5;p.request.command.at[2]=-8;p.request.command.param=kPingKinds-1;
        Check(Encode(p,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.kind==Kind::ping &&
              copy.request.command.param==kPingKinds-1 && copy.request.command.at[2]==-8.0f,"a ping round trips");
        Message bad=p;bad.request.command.param=kPingKinds;Check(!Encode(bad,bytes,sizeof(bytes)),"a ping's kind past the last refused");
        bad=p;bad.request.count=1;bad.request.units[0][0]=1;Check(!Encode(bad,bytes,sizeof(bytes)),"a ping names no unit");
        bad=p;std::memset(bad.request.requester,0,32);bad.request.requester[0]=9;Check(!Encode(bad,bytes,sizeof(bytes)),"a ping's sender a player");
        bad=p;bad.request.command.order=mapcmd::Order::move;Check(!Encode(bad,bytes,sizeof(bytes)),"a ping carries no order");
        bad=p;bad.sequence=0;Check(!Encode(bad,bytes,sizeof(bytes)),"a ping is counted");
    }
    {   // The ping through the room: a client's to the host, shown there and relayed to the other client.
        Room r;r.nodes[0]->session->Configure({r.nodes[0].get(),&Send,&Execute,&Speaks});
        Ping p;crew::netref::MakePlayer(2,p.requester);p.at[0]=11;p.kind=2;
        Check(r.nodes[1]->session->SendPing(p,r.now),"the client sends its ping");
        Check(!r.nodes[1]->session->SendPing(p,r.now+1),"a second within kPingGapMs is not sent");
        r.Pump();
        Ping heard;
        Check(r.nodes[0]->session->TakePing(&heard) && heard.kind==2 && heard.at[0]==11.0f,"the host hears it");
        Check(r.nodes[2]->session->TakePing(&heard) && heard.kind==2 && !std::memcmp(heard.requester,p.requester,32),"the other client hears it from the host");
        Check(!r.nodes[1]->session->TakePing(&heard),"not sent back to its sender");
        Check(!r.nodes[0]->session->TakePing(&heard),"heard once");
        // A ping from a member who does not speak for that player (client-two): dropped by the host.
        r.Step();Check(r.nodes[2]->session->SendPing(p,r.now),"client-two sends one in another's name");r.Pump();
        Check(!r.nodes[0]->session->TakePing(&heard) && !r.nodes[1]->session->TakePing(&heard),"the host drops it, no one hears it");
        // The host's own: to every member.
        r.Step();Check(r.nodes[0]->session->SendPing(p,r.now),"the host sends its own");r.Pump();
        Check(r.nodes[1]->session->TakePing(&heard) && r.nodes[2]->session->TakePing(&heard),"every member hears the host's");
        Ping bad=p;bad.kind=kPingKinds;Check(!r.nodes[0]->session->SendPing(bad,r.now+1000),"a kind past the last is not sent");
    }
}
// One version, no negotiation (net-6): a hello carries nothing but its epoch; a message of another version is never read.
// Version 12 (the card trimmed, 2026-11-27): FAST MOVE and SMOKE retired (refused both ways), BOARD names its vehicle in
// `focus` (a NetId, or none: the nearest with room).
void Version12() {
    Message m;m.kind=Kind::request;m.epoch=7;m.sequence=9;
    unsigned char bytes[kWireSize];Message copy;
    for(auto order:{mapcmd::Order::fastMove,mapcmd::Order::smoke}) {
        m.request=Make(1,order);
        Check(!ValidRequest(m.request) && !Encode(m,bytes,sizeof(bytes)),"a retired order (FAST MOVE / SMOKE) refused");
    }
    m.request=Make(1,mapcmd::Order::board);
    Check(ValidRequest(m.request) && Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy),"BOARD with no vehicle named");
    m.request.focus[0]=42;
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.focus[0]==42 &&
          copy.request.command.order==mapcmd::Order::board,"BOARD naming its vehicle round trips");
    std::memcpy(m.request.focus,m.request.requester,32);
    Check(!ValidRequest(m.request),"BOARD into the requester refused");
    m.request=Make(1,mapcmd::Order::move);m.request.focus[0]=42;
    Check(!ValidRequest(m.request),"a move names no focus");
}
void Negotiation() {
    {   // queued and formation orders reach the executor with their flag and parameter
        Room r;Check(r.nodes[1]->session->Ready(),"the client heard its host's capability");
        Request q=Make(1,mapcmd::Order::attackMove);q.flags=kQueued;
        Check(r.nodes[1]->session->Submit(q,r.Name(1),r.now)!=0,"a queued attack-move submitted");r.Pump();
        Check(r.nodes[0]->executed==1 && r.nodes[0]->lastFlags==kQueued && r.nodes[0]->lastOrder==mapcmd::Order::attackMove,
              "the host's executor gets the queued flag (its authority keeps the point)");
        r.Step();Request f=Make(1,mapcmd::Order::formation);f.command.param=mapcmd::FormationParam(-2,3);
        Check(r.nodes[1]->session->Submit(f,r.Name(1),r.now)!=0,"a formation order submitted");r.Pump();
        Check(r.nodes[0]->executed==2 && r.nodes[0]->lastParam==f.command.param,"the host's executor gets the formation parameter");
        for(const auto& p:r.sent)if(p.message.kind==Kind::hello)Check(!p.message.request.formationTotal,"a hello carries no version");
    }
    {   // an older build's hello (version 9: the room protocol keeps it out; were it sent, it would not decode)
        Message hello;hello.kind=Kind::hello;hello.epoch=7;unsigned char bytes[kWireSize];Message copy;
        Check(Encode(hello,bytes,sizeof(bytes)),"a hello encodes");
        bytes[4]=9;Check(Owned(bytes,sizeof(bytes)) && !Decode(bytes,sizeof(bytes),copy),"a version 9 hello: consumed, never read");
        hello.request.formationTotal=10;Check(!Encode(hello,bytes,sizeof(bytes)),"a hello carrying a version (the old negotiation) refused");
    }
}
// Kind::ways: the host's Shift queues for the clients' maps -- sent to every capable peer when they change, all of them
// again to a peer saying hello, cleared when gone; newest revision wins.
void WaysMessages() {
    Message m;m.kind=Kind::ways;m.epoch=7;m.sequence=3;m.request.count=1;m.request.units[0][0]=9;m.ways.n=2;
    m.ways.order=static_cast<std::uint32_t>(mapcmd::Order::move);m.ways.current[0]=7;m.ways.current[2]=-2;
    m.ways.at[0][0]=1;m.ways.at[1][2]=-4;
    unsigned char bytes[kWireSize];Message copy;
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.kind==Kind::ways && copy.ways.n==2 &&
          copy.ways.at[1][2]==-4 && !copy.request.formationTotal,"a unit's queue round trips");
    Check(copy.ways.order==m.ways.order && copy.ways.current[0]==7 && copy.ways.current[2]==-2,"with its current order and point");
    m.ways.order=static_cast<std::uint32_t>(mapcmd::Order::follow);Check(!Encode(m,bytes,sizeof(bytes)),"its current order is a point order");
    m.ways.order=static_cast<std::uint32_t>(mapcmd::Order::move);
    {Message clear=m;clear.ways=command_net::Ways{};Check(Encode(clear,bytes,sizeof(bytes)),"a clearing: no order, no point");
     clear.ways.current[0]=1;Check(!Encode(clear,bytes,sizeof(bytes)),"a clearing carries no current point");}
    m.ways.n=9;Check(!Encode(m,bytes,sizeof(bytes)),"at most eight points");m.ways.n=1;
    Check(!Encode(m,bytes,sizeof(bytes)),"a point past the count must be zero");m.ways.n=2;
    m.ways.at[0][1]=std::numeric_limits<float>::quiet_NaN();Check(!Encode(m,bytes,sizeof(bytes)),"no NaN point");m.ways.at[0][1]=0;
    m.sequence=0;Check(!Encode(m,bytes,sizeof(bytes)),"a revision is required");

    Room r(3);
    const unsigned char unit[32]={5};const float pts[2][3]={{10,0,1},{20,0,2}};
    const mapcmd::Command now{mapcmd::Order::attackMove,{3,0,4}},moved{mapcmd::Order::move,{3,0,4}};
    const auto waysTo=[&](unsigned to){unsigned n=0;for(const auto& p:r.sent)if(p.to==to && p.message.kind==Kind::ways)++n;return n;};
    r.nodes[0]->session->PublishWays(unit,now,pts,2);r.Pump();
    command_net::Ways got;
    Check(r.nodes[1]->session->WaysOf(unit,&got) && got.n==2 && got.at[1][0]==20,"a client gets the host's queue");
    Check(got.order==static_cast<std::uint32_t>(mapcmd::Order::attackMove) && got.current[2]==4,"...and the unit's current order and point");
    Check(waysTo(2)==1 && r.nodes[2]->session->WaysOf(unit,&got),"so does every other client");
    const auto sent=r.sent.size();r.nodes[0]->session->PublishWays(unit,now,pts,2);r.Pump();
    Check(r.sent.size()==sent,"unchanged: not sent again");
    r.nodes[0]->session->PublishWays(unit,moved,pts,2);r.Pump();
    Check(r.sent.size()>sent && r.nodes[1]->session->WaysOf(unit,&got) && got.order==static_cast<std::uint32_t>(mapcmd::Order::move),
          "only its current order changed: sent");
    {const auto before=r.sent.size();r.nodes[0]->session->PublishWays(unit,mapcmd::Command{mapcmd::Order::follow,{}},pts,2);r.Pump();
     Check(r.sent.size()==before,"a queue whose current order is no point order: not published");}
    // A peer saying hello again (a reconnect, a new member) is sent every queue out now.
    const auto before=waysTo(1);
    Message hello;hello.epoch=r.epoch;
    r.nodes[0]->session->Receive(1,r.Name(1),hello,r.now);r.Pump();
    Check(waysTo(1)==before+1,"hello: the queues out sent to it again");
    unsigned char out[4][32];Check(r.nodes[0]->session->PublishedWays(out,4)==1,"the host lists what is out");
    r.nodes[0]->session->PublishWays(unit,mapcmd::Command{},nullptr,0);r.Pump();
    Check(!r.nodes[1]->session->WaysOf(unit,&got) && !r.nodes[0]->session->PublishedWays(out,4),"cleared on both sides");
    // An older revision arriving late does not undo a newer one.
    r.nodes[0]->session->PublishWays(unit,now,pts,1);r.Pump();
    Message late;for(const auto& p:r.sent)if(p.to==1 && p.message.kind==Kind::ways && p.message.ways.n==2)late=p.message;
    r.nodes[1]->session->Receive(1,r.Name(0),late,r.now);
    Check(r.nodes[1]->session->WaysOf(unit,&got) && got.n==1,"an older revision is ignored");
    // A client cannot publish; another client cannot forge the host's.
    r.nodes[1]->session->PublishWays(unit,now,pts,2);r.Pump();
    Check(r.nodes[1]->session->WaysOf(unit,&got) && got.n==1,"a client publishes nothing");
    ++r.epoch;r.Step();
    Check(!r.nodes[1]->session->WaysOf(unit,&got),"a new mission forgets them");
}
// A client's short drop in the same epoch (2026-10-20 review): the host clears a queue while the client is away (the
// clearing is never heard), the client comes back: the host's capability forgets what it kept, the queues still out are
// sent again, the cleared one is drawn no more.
void WaysReconnect() {
    Room r(2);
    const unsigned char gone[32]={7},kept[32]={8};const float pts[2][3]={{10,0,1},{20,0,2}};
    const mapcmd::Command now{mapcmd::Order::move,{3,0,4}};
    r.nodes[0]->session->PublishWays(gone,now,pts,2);r.nodes[0]->session->PublishWays(kept,now,pts,1);r.Pump();
    command_net::Ways got;
    Check(r.nodes[1]->session->WaysOf(gone,&got) && r.nodes[1]->session->WaysOf(kept,&got),"both queues drawn on the client");
    // The client drops: not ready (its transport down), the epoch the same.
    r.now+=300;r.nodes[1]->session->Update(false,false,r.epoch,1,1,r.now);
    r.nodes[0]->session->PublishWays(gone,mapcmd::Command{},nullptr,0);r.Pump();   // cleared while it is away: unheard
    Check(r.nodes[1]->session->WaysOf(gone,&got),"the clearing was not heard (the client was down)");
    r.Step(1100);   // back: hello, the host's capability, then every queue out
    Check(r.nodes[1]->session->Ready(),"the client is ready again");
    Check(!r.nodes[1]->session->WaysOf(gone,&got),"the queue the host cleared while it was away is gone");
    Check(r.nodes[1]->session->WaysOf(kept,&got) && got.n==1,"the queue still out is drawn again, from the resend");
    // A later change still applies (the revisions the host keeps go on from the resend).
    r.nodes[0]->session->PublishWays(kept,now,pts,2);r.Pump();
    Check(r.nodes[1]->session->WaysOf(kept,&got) && got.n==2,"a later change after the reconnect applies");
}
// Kind::goal (version 13): the host's units' own goals for the clients' maps, kept as the ways are.
void GoalMessages() {
    Message m;m.kind=Kind::goal;m.epoch=7;m.sequence=4;m.request.count=1;m.request.units[0][0]=9;
    m.request.command.param=5u|kGoalDrives;m.request.command.at[0]=12;m.request.command.at[2]=-3;
    unsigned char bytes[kWireSize];Message copy;
    Check(Encode(m,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.kind==Kind::goal &&
          copy.request.command.param==(5u|kGoalDrives) && copy.request.command.at[0]==12 && copy.request.command.at[2]==-3,
          "a unit's goal round trips (its kind, whether it drives, its point)");
    {Message bad=m;bad.request.command.param=kGoalKinds+1;Check(!Encode(bad,bytes,sizeof(bytes)),"a kind past the last refused");}
    {Message bad=m;bad.request.command.param=kGoalDrives;Check(!Encode(bad,bytes,sizeof(bytes)),"a clearing does not drive");}
    {Message bad=m;bad.request.command.param=0x200u|1u;Check(!Encode(bad,bytes,sizeof(bytes)),"no other bit in its parameter");}
    {Message bad=m;bad.request.command.order=mapcmd::Order::guard;Check(!Encode(bad,bytes,sizeof(bytes)),"it carries no order");}
    {Message bad=m;bad.request.units[1][0]=3;Check(!Encode(bad,bytes,sizeof(bytes)),"one unit only");}
    {Message bad=m;bad.request.command.at[1]=std::numeric_limits<float>::infinity();Check(!Encode(bad,bytes,sizeof(bytes)),"no infinite point");}
    {Message bad=m;bad.sequence=0;Check(!Encode(bad,bytes,sizeof(bytes)),"a revision is required");}
    {Message bad=m;bad.request.focus[0]=1;Check(!Encode(bad,bytes,sizeof(bytes)),"no focus");}
    {Message clear=m;clear.request.command.param=0;clear.request.command.at[0]=clear.request.command.at[2]=0;
     Check(Encode(clear,bytes,sizeof(bytes)),"a clearing: no kind, no point");
     clear.request.command.at[0]=1;Check(!Encode(clear,bytes,sizeof(bytes)),"a clearing carries no point");}
    // The squad's number (version 14), with a goal or alone.
    {Message n=m;n.request.formationTotal=12;
     Check(Encode(n,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.formationTotal==12,"a goal's squad number round trips");
     n.request.command.param=0;n.request.command.at[0]=n.request.command.at[2]=0;
     Check(Encode(n,bytes,sizeof(bytes)) && Decode(bytes,sizeof(bytes),copy) && copy.request.formationTotal==12,"a number with no goal round trips");
     n.request.formationTotal=kSquadNumberMost+1;Check(!Encode(n,bytes,sizeof(bytes)),"a number past the most refused");}

    Room r(3);
    const unsigned char unit[32]={6};
    command_net::Goal g;g.kind=3;g.drives=true;g.at[0]=40;g.at[2]=8;
    const auto goalsTo=[&](unsigned to){unsigned n=0;for(const auto& p:r.sent)if(p.to==to && p.message.kind==Kind::goal)++n;return n;};
    r.nodes[0]->session->PublishGoal(unit,g);r.Pump();
    command_net::Goal got;
    Check(r.nodes[1]->session->GoalOf(unit,&got) && got.kind==3 && got.drives && got.at[0]==40 && got.at[2]==8,"a client gets the host's goal");
    Check(goalsTo(2)==1 && r.nodes[2]->session->GoalOf(unit,&got),"so does every other client");
    const auto sent=r.sent.size();r.nodes[0]->session->PublishGoal(unit,g);r.Pump();
    Check(r.sent.size()==sent,"unchanged: not sent again");
    g.drives=false;r.nodes[0]->session->PublishGoal(unit,g);r.Pump();
    Check(r.nodes[1]->session->GoalOf(unit,&got) && !got.drives,"under a player's order now: sent (the goal kept, not driving)");
    const auto before=goalsTo(1);
    Message hello;hello.epoch=r.epoch;
    r.nodes[0]->session->Receive(1,r.Name(1),hello,r.now);r.Pump();
    Check(goalsTo(1)==before+1,"hello: the goals out sent to it again");
    // An older revision arriving late does not undo a newer one.
    Message late;for(const auto& p:r.sent)if(p.to==1 && p.message.kind==Kind::goal && (p.message.request.command.param&kGoalDrives))late=p.message;
    r.nodes[1]->session->Receive(1,r.Name(0),late,r.now);
    Check(r.nodes[1]->session->GoalOf(unit,&got) && !got.drives,"an older revision is ignored");
    r.nodes[1]->session->PublishGoal(unit,command_net::Goal{});r.Pump();
    Check(r.nodes[1]->session->GoalOf(unit,&got),"a client publishes nothing");
    unsigned char out[4][32];Check(r.nodes[0]->session->PublishedGoals(out,4)==1,"the host lists what is out");
    r.nodes[0]->session->PublishGoal(unit,command_net::Goal{});r.Pump();
    Check(!r.nodes[1]->session->GoalOf(unit,&got) && !r.nodes[0]->session->PublishedGoals(out,4),"cleared on both sides");
    // The squad's number: published without a goal, kept as its goal comes and goes, the same on every client.
    {
        command_net::Goal n;n.number=12;
        r.nodes[0]->session->PublishGoal(unit,n);r.Pump();
        Check(r.nodes[1]->session->NumberOf(unit)==12 && r.nodes[2]->session->NumberOf(unit)==12 && !r.nodes[1]->session->GoalOf(unit,&got),
              "every client gets the host's number for a squad with no goal");
        Check(!r.nodes[0]->session->NumberOf(unit),"the host asks its own count, not the table");
        const auto quiet=r.sent.size();r.nodes[0]->session->PublishGoal(unit,n);r.Pump();
        Check(r.sent.size()==quiet,"an unchanged number is not sent again");
        n.kind=3;n.at[0]=5;r.nodes[0]->session->PublishGoal(unit,n);r.Pump();
        Check(r.nodes[1]->session->GoalOf(unit,&got) && got.kind==3 && r.nodes[1]->session->NumberOf(unit)==12,"a goal taken up keeps the number");
        n.kind=0;r.nodes[0]->session->PublishGoal(unit,n);r.Pump();
        Check(!r.nodes[1]->session->GoalOf(unit,&got) && r.nodes[1]->session->NumberOf(unit)==12,"the goal gone, the number stays");
        const auto numbered=goalsTo(1);
        r.nodes[0]->session->Receive(1,r.Name(1),hello,r.now);r.Pump();
        Check(goalsTo(1)==numbered+1 && r.nodes[1]->session->NumberOf(unit)==12,"hello: the number sent to it again");
        n.number=kSquadNumberMost+1;Check(!r.nodes[0]->session->PublishGoal(unit,n),"a number past the most: refused");
        r.nodes[0]->session->PublishGoal(unit,command_net::Goal{});r.Pump();
        Check(!r.nodes[1]->session->NumberOf(unit) && !r.nodes[0]->session->PublishedGoals(out,4),"the squad gone: cleared on both sides");
    }
    // The table full (review 2026-12-14): one more is refused out loud (false, the caller logs it), never dropped silently;
    // a clearing frees its slot for it; a clearing of one never published is done.
    {
        Room full(1);
        unsigned char ids[Session::kGoalUnits+1][32]{};
        bool all=true;
        for(unsigned i=0;i<=Session::kGoalUnits;++i){ids[i][0]=static_cast<unsigned char>(1+i%200);ids[i][1]=static_cast<unsigned char>(1+i/200);}
        for(unsigned i=0;i<Session::kGoalUnits;++i)all=full.nodes[0]->session->PublishGoal(ids[i],g) && all;
        Check(all,"every unit up to the table's size published");
        Check(!full.nodes[0]->session->PublishGoal(ids[Session::kGoalUnits],g),"one past it: refused (false), not silently dropped");
        Check(full.nodes[0]->session->PublishGoal(ids[0],command_net::Goal{}),"a clearing taken");
        Check(full.nodes[0]->session->PublishGoal(ids[Session::kGoalUnits],g),"its slot freed: the refused one published");
        Check(full.nodes[0]->session->PublishGoal(ids[0],command_net::Goal{}),"a clearing of one not out: done");
        unsigned char listed[Session::kGoalUnits][32];
        Check(full.nodes[0]->session->PublishedGoals(listed,Session::kGoalUnits)==Session::kGoalUnits,"the table full again, the new one in it");
    }
    Check(!r.nodes[1]->session->PublishGoal(unit,g),"a client's publish: refused");
    r.nodes[0]->session->PublishGoal(unit,g);r.Pump();
    ++r.epoch;r.Step();
    Check(!r.nodes[1]->session->GoalOf(unit,&got),"a new mission forgets them");
}
void Protocol() {
    Room r;Check(r.nodes[1]->session->Ready(),"host command capability negotiated on current support epoch");
    Check(r.nodes[1]->session->Submit(Make(2),r.Name(1),r.now)==1,"request queues without pretending to execute");
    Check(r.nodes[1]->session->Result().state==CommandNetworkState::pending && !r.nodes[0]->executed,"local client never writes authority objects");
    r.Pump();const auto& out=r.nodes[1]->session->Result();
    Check(r.nodes[0]->executed==1 && !std::strcmp(r.nodes[0]->sender,"client-one"),"authenticated transport sender reaches executor");
    Check(out.state==CommandNetworkState::completed && out.count==2 && out.units[0].Accepted() && out.units[1].reason==NpcCommandReason::notOwner,
        "per-unit actual acceptance and ownership refusal returned");
    const auto req=Find(r,Kind::request,1);r.Deliver(req);r.Pump();Check(r.nodes[0]->executed==1,"duplicate retry returns cache without re-execution");
    auto altered=req;altered.message.request.command.order=mapcmd::Order::follow;r.Deliver(altered);r.Pump();
    Check(r.nodes[0]->executed==1,"sequence reuse with changed command cannot execute");
    r.Step(20);r.nodes[1]->session->Submit(Make(),r.Name(1),r.now);r.Pump();
    Check(r.nodes[1]->session->Result().state==CommandNetworkState::rateLimited && r.nodes[0]->executed==1,"new request is rate limited explicitly");
    r.Step();r.drop=1;r.nodes[1]->session->Submit(Make(),r.Name(1),r.now);r.Pump();
    Check(r.nodes[0]->executed==2,"authority executes while first result is lost");
    r.Step(1100);Check(r.nodes[0]->executed==2,"application retry deduplicates after lost result");
    r.drop=99;r.Step(1100);Check(r.nodes[1]->session->Result().state==CommandNetworkState::completed,"cached result recovers over reliable route");

    r.Step();r.drop=1;r.nodes[1]->session->Submit(Make(),r.Name(1),r.now);r.Pump();
    auto spoof=Find(r,Kind::result,0);spoof.from=2;spoof.to=1;spoof.message.sequence=r.nodes[1]->session->Result().request;
    spoof.message.request.count=r.nodes[1]->session->Result().count;
    r.Deliver(spoof);Check(r.nodes[1]->session->Result().state==CommandNetworkState::pending,"other client cannot forge host result");
    r.Step(10001);Check(r.nodes[1]->session->Result().state==CommandNetworkState::timedOut,"missing acknowledgement has a real bounded RPC deadline");
    r.drop=99;r.Pump();Check(r.nodes[1]->session->Result().state==CommandNetworkState::timedOut,"late result cannot reopen a completed UI deadline");
    const auto count=r.nodes[0]->executed;++r.epoch;r.Step();r.Deliver(req);r.Pump();Check(r.nodes[0]->executed==count,"old mission request ignored even if id reused");
    Room old(2,false);Check(!old.nodes[1]->session->Ready() && !old.nodes[1]->session->Submit(Make(),old.Name(1),old.now),
        "old or disabled host capability cannot silently accept a command");
    Room rebound(2);rebound.nodes[1]->session->Submit(Make(),rebound.Name(1),rebound.now);rebound.Pump();rebound.Step();
    auto impostor=Find(rebound,Kind::request,1);++impostor.message.sequence;
    const auto packets=rebound.sent.size();
    rebound.nodes[0]->session->Receive(1,"different-authenticated-user",impostor.message,rebound.now);
    Check(rebound.nodes[0]->executed==1 && rebound.sent.size()==packets,"peer index cannot inherit another PUID's capability or result cache");
}
}
int main(){Codec();Version8();Version11();Version12();Negotiation();WaysMessages();WaysReconnect();GoalMessages();Protocol();std::printf("command protocol: %d checks passed\n",checks);}
