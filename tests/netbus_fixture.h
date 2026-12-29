// A room of N machines in one process (1 host + N-1 guests), each running the plugin's production online stack over an
// in-process stand-in for the EDF6Coop extension transport (ABI 3). tests/netbus_test.cpp puts the channels on it and
// checks that the machines converge (docs/notes/support-network.md 「离线多端测试总线」).
//
// Production code on every machine: the channel stack (plugin_net_logic.h Stack: Registry, per-peer Peers, RoomWatch),
// the support session (support_protocol.cpp Session: its hello / welcome handshake, LinkDown, PeerHandshake), the
// WOULD_BLOCK outbox (net_outbox.h) and each peer's link, its overflow and its channel session (support_net_logic.h
// RefreshPeer / Overflowed / PeerSession). What is this file's own is support_net.cpp RunSupportNetTick's sequence around
// them (Run below, line for line) and the transport.
//
// The transport, after edf-coop-stable edf-coop-stable:docs/extension-transport.md and edf-coop-stable:docs/extension-abi-v3.md (coop_extension_api.h):
//  - Per peer. Each guest has one link to the host, with its own generation; a guest -> guest message is relayed by the
//    host (two hops, counted on the host's uplink too), its pair's generation both links' (either ending ends it: Coop's
//    HOST_LOST). A link's trouble is that link's alone: the room (rosterVersion) changes only with its members.
//  - Reliable messages (send) arrive in order per sender, unless their pair's generation ends (then dropped, never
//    returned). A sender's backlog to one peer over Config::pendingCap answers WOULD_BLOCK (nothing queued: backpressure).
//  - State messages (sendState) carry the sender's sequence under (sender, key): one older than the newest queued or taken
//    is dropped, a newer one overwrites the unread queued one in place; they may be lost (Config::stateLoss) and arrive out
//    of order (Config::stateJitterMs).
//  - An inbox holds at most Config::inboxCap messages: over it the wires wait in flight (backpressure, never a fault); a
//    frame takes at most Config::perFrameCap (support_net.cpp kMostMessages).
//  - Faults (Config::scope): one guest's link (FaultLink), or every link at once (FaultRoom: the host's hitch); the link
//    READY again Config::transportFrames later with a new generation. Reroster: the room's roster renewed with the same
//    machines (Coop's world change): every machine suspends and resumes, the host picks a new epoch. Leave / Join: the
//    room's machines changed: every running machine refuses to resume (support_net.cpp Start, blocked until the mission).
//  - Endpoint::lateMs: a member whose link first comes up that late (loading slowly): the room plays on without it.
//  - Endpoint::jammedFrom / jammedUntil: every reliable send to that machine answered WOULD_BLOCK between (its backlog not draining:
//    its acknowledgements not coming, its link still READY), so the senders' outboxes fill (Config::outboxPerPeer) and
//    overflow (net_outbox.h).
#pragma once
#include "plugin_net_logic.h"
#include "command_net.h"
#include "support_protocol.h"
#include "net_outbox.h"
#include "support_net_logic.h"
#include "coop_extension_api.h"
#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace netbus {
using crew::CommandNetworkContext;
namespace pn=crew::plugin_net;
namespace sn=crew::support_net;

enum class Scope { room, link };

struct Config {
    unsigned machines=4;              // 1 host + machines-1 guests
    std::uint64_t frameMs=16;         // a logic frame (60 fps)
    std::uint64_t latencyMs=40;       // one way, a host link
    double stateLoss=0;               // a state message lost on a hop
    std::uint64_t stateJitterMs=0;    // a state message's extra delay, 0..this (reorders them)
    unsigned perFrameCap=512;         // support_net.cpp kMostMessages
    std::size_t inboxCap=EDF6COOP_EXTENSION_INBOX_MESSAGES;   // over it: the wires wait in flight
    std::size_t pendingCap=EDF6COOP_EXTENSION_MAX_PENDING_MESSAGES;   // a sender's reliable backlog to one peer
    unsigned transportFrames=3;       // a link's new generation READY after this many frames (0: within the same frame)
    std::uint32_t outboxPerPeer=crew::net_outbox::kPerPeer;   // net_outbox.h: one peer's waiting messages
    Scope scope=Scope::room;          // FaultLink's reach: room (every link) or link (that guest's alone)
    std::uint32_t seed=1;
};

struct Counter { std::uint64_t packets=0,bytes=0; };

struct Wire {
    int from=0,to=0;
    std::vector<unsigned char> bytes;
    bool state=false;
    std::uint32_t key=0;
    std::uint64_t sequence=0,at=0,generation=0;   // generation: its pair's when sent
};

struct Endpoint {
    int id=0;
    bool present=true,host=false;
    pn::Stack stack;
    sn::Session session;
    crew::net_outbox::Outbox outbox;
    char puid[16]{};
    std::uint32_t linkGen=1;                   // a guest's link to the host: its generation
    std::uint64_t upFrame=0;                   // that link READY from this frame
    std::uint64_t lateMs=0;                    // its link first up at this ms (a member loading slowly)
    std::uint64_t jammedFrom=0,jammedUntil=0;  // reliable sends to it answered WOULD_BLOCK from / until these ms
    bool running=false,blocked=false;
    std::uint64_t roster=0;                    // the roster it runs in (Bus::roster_)
    std::vector<int> sealed;                   // the room's machines at its first start (Start's same-room check)
    crew::support_net_logic::Link links[9]{};  // support_net.cpp links / peerSessions, [1..peers]
    std::uint64_t peerSessions[9]{};
    unsigned linkDowns=0,linkUps=0;            // RefreshPeer's down / up seen (Session::LinkDown / LinkUp)
    std::deque<Wire> inbox;
    std::map<std::pair<int,std::uint32_t>,std::uint64_t> stateSeen;   // (sender, key): the newest queued or taken
    std::uint64_t stateSequence=0,nonce=0;
    std::map<std::uint32_t,Counter> sent,relayed,received;              // by the message's head word
    unsigned resets=0;                         // RoomWatch resets seen (every channel reset)
    unsigned updates=0;                        // the channels' updates run (Stack::Update)
    unsigned wouldBlock=0;                     // sends EDF6Coop answered WOULD_BLOCK
    bool told=false;                           // the room as the channels were last told it (support_net.cpp ContextKey)
    std::uint64_t toldKey[8]{};
};

class Bus;
inline Bus* bus=nullptr;
inline int current=-1;   // the machine being driven (CommandNetworkContext::send carries no context)

class Bus {
public:
    using World=void (*)(Bus&,Endpoint&,std::uint64_t now);
    explicit Bus(const Config& config,World world=nullptr) : config_(config),rng_(config.seed),world_(world) {
        for(unsigned i=0;i<config.machines;++i) {
            auto e=std::make_unique<Endpoint>();
            e->id=static_cast<int>(i);e->host=i==0;
            std::snprintf(e->puid,sizeof e->puid,"puid-%u",i);
            e->session.Configure({e.get(),&SessionSend,&Nonce,Hooks()});
            e->outbox=crew::net_outbox::Outbox(config.outboxPerPeer);
            ends_.push_back(std::move(e));
        }
        bus=this;
    }
    ~Bus() { if(bus==this)bus=nullptr; }
    Bus(const Bus&)=delete;
    Bus& operator=(const Bus&)=delete;

    Endpoint& At(int id) { return *ends_[static_cast<std::size_t>(id)]; }
    Endpoint& Current() { return At(current); }
    int Count() const { return static_cast<int>(ends_.size()); }
    std::uint64_t Now() const { return 1+frame_*config_.frameMs; }
    std::uint64_t Frame() const { return frame_; }
    const Config& Cfg() const { return config_; }
    Config& Settings() { return config_; }
    std::uint64_t Faults() const { return faults_; }

    // This machine's peer index of machine `id` (EDF6Coop: the others in their sorted order, 1-based); 0: not one.
    std::uint32_t PeerOf(const Endpoint& e,int id) const {
        std::uint32_t p=0;
        for(int o:e.sealed) {
            if(o==e.id)continue;
            ++p;
            if(o==id)return p;
        }
        return 0;
    }
    int IdOf(const Endpoint& e,std::uint32_t peer) const {
        std::uint32_t p=0;
        for(int o:e.sealed) {
            if(o==e.id)continue;
            if(++p==peer)return o;
        }
        return -1;
    }
    // The channels' context is up (support_net.cpp: running and the session holding the room's epoch).
    bool Ready(const Endpoint& e) const { return e.running && e.session.Up(); }

    // One frame: every machine's (host first), then the wires.
    void Step() {
        ++frame_;
        for(auto& e:ends_)Run(*e);
        current=-1;
        Deliver();
    }
    void Run(std::uint64_t ms) { const std::uint64_t until=Now()+ms;while(Now()<until)Step(); }

    // Faults ----------------------------------------------------------------------------------------------------------
    // Every guest's link ends at once (the host's hitch): every in-flight message of every pair dropped.
    void FaultRoom() {
        ++faults_;
        for(auto& e:ends_)if(!e->host && e->present)Renew(*e);
    }
    // One guest's link: Scope::room makes it every link's, Scope::link only its own (and its relayed pairs).
    void FaultLink(int id) {
        if(config_.scope==Scope::room){FaultRoom();return;}
        ++faults_;
        Renew(At(id));
    }
    // The room's roster renewed with the same machines (Coop: the world changed): every machine suspends and resumes.
    void Reroster() {
        ++roster_;++faults_;
        for(auto& e:ends_)if(!e->host)++e->linkGen;   // Coop: every generation ends with the roster (reason ROOM)
    }
    // A member leaves (or a new one joins) mid-mission: the roster renewed with its machines changed.
    void Leave(int id) { At(id).present=false;At(id).running=false;Reroster(); }
    void Join(int id) { At(id).present=true;Reroster(); }

    // Statistics -------------------------------------------------------------------------------------------------------
    void ClearCounters() { for(auto& e:ends_){e->sent.clear();e->relayed.clear();e->received.clear();} }

    // Transport (CommandNetworkContext's send and sendState, the current machine's) -----------------------------------
    // support_net.cpp SendCommand: on its channel's lane, through the outbox.
    static bool Send(std::uint32_t peer,const void* bytes,std::size_t size) noexcept {
        if(!bus || current<0)return false;
        Endpoint& e=bus->Current();
        const pn::Channel* c=e.stack.Of(bytes,size);
        return bus->SendFramed(e,peer,c ? c->lane : static_cast<std::uint8_t>(pn::laneSupport),bytes,size);
    }
    // support_net.cpp SendStateCommand.
    static bool SendState(std::uint32_t peer,std::uint32_t key,const void* bytes,std::size_t size) noexcept {
        if(!bus || current<0 || !key)return false;
        Endpoint& e=bus->Current();
        unsigned char framed[pn::kMaxPayload];
        bool fits=true;
        if(const std::size_t n=e.stack.Frame(bytes,size,framed,&fits)){bytes=framed;size=n;}
        return fits && bus->Post(e,peer,0,bytes,size,true,key)==EDF6COOP_EXTENSION_STATE_SENT;
    }

private:
    static sn::Hooks Hooks() {
        // The session's game hooks: none of its transactions run on the bus (support_protocol_test has them); these make
        // it Ready (RoomReady: the channels' room), as support_net.cpp ConfigureSupportNet's do.
        sn::Hooks h;
        h.plan=+[](std::uint32_t,const float*,std::uint64_t,sn::Plan*) noexcept { return sn::PlanResult::refused; };
        h.validate=+[](const sn::Plan&) noexcept { return false; };
        h.spawn=+[](std::uint64_t,const sn::Plan&,bool) noexcept { return false; };
        h.destroy=+[](std::uint64_t) noexcept {};
        h.deriveId=+[](std::uint32_t,unsigned char*) noexcept { return false; };
        return h;
    }
    static std::uint64_t Nonce(void* ctx) noexcept {
        auto& e=*static_cast<Endpoint*>(ctx);
        return (++e.nonce)*0x9E3779B97F4A7C15ull+static_cast<std::uint64_t>(e.id)+1;
    }
    // support_net.cpp Send (the session's): encoded, on the support lane.
    static bool SessionSend(void* ctx,std::uint32_t peer,const sn::Message& m) noexcept {
        auto& e=*static_cast<Endpoint*>(ctx);
        unsigned char bytes[sn::kWireSize]{};
        return bus && sn::Encode(m,bytes,sizeof bytes) && bus->SendFramed(e,peer,pn::laneSupport,bytes,sizeof bytes);
    }
    // support_net.cpp SendFramed: under this machine's origin once the room's was moved.
    bool SendFramed(Endpoint& e,std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t size) {
        unsigned char framed[pn::kMaxPayload];
        bool fits=true;
        if(const std::size_t n=e.stack.Frame(bytes,size,framed,&fits))return SendOn(e,peer,lane,framed,n);
        return fits && SendOn(e,peer,lane,bytes,size);
    }
    // support_net.cpp SendOn: an overflowed peer's session renewed (support_net_logic.h Overflowed).
    bool SendOn(Endpoint& e,std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t size) {
        if(!e.running || !peer || peer>=9 || !e.links[peer].ready)return false;
        const crew::net_outbox::Sent sent=e.outbox.Send(peer,lane,bytes,size,
            [this,&e](std::uint32_t p,std::uint8_t l,const void* b,std::size_t n) {return Post(e,p,l,b,n,false,0);});
        if(sent.overflowed && sent.overflowed<9 && !ignoreOverflow)
            crew::support_net_logic::Overflowed(e.links[sent.overflowed],sent.overflowed,
                [&e](std::uint32_t p) noexcept {e.session.LinkDown(p);});
        return sent.taken;
    }
public:
    bool ignoreOverflow=false;   // a mutation check only: an overflow's messages dropped with the peer's session going on
private:

    void Renew(Endpoint& e) {
        ++e.linkGen;
        e.upFrame=frame_+config_.transportFrames;
    }
    bool LinkUp(const Endpoint& e) const {
        return e.present && (e.host || (frame_>=e.upFrame && Now()>=e.lateMs));
    }
    // The generation of the pair (a, b): a guest's link to the host, or both guests' links (relayed); 0 while not READY.
    std::uint64_t PairGeneration(int a,int b) const {
        const Endpoint& x=*ends_[static_cast<std::size_t>(a)];
        const Endpoint& y=*ends_[static_cast<std::size_t>(b)];
        if(!LinkUp(x) || !LinkUp(y) || x.roster!=roster_ || y.roster!=roster_ || !x.running || !y.running)return 0;
        if(x.host)return y.linkGen;
        if(y.host)return x.linkGen;
        const Endpoint& lo=a<b ? x : y;
        const Endpoint& hi=a<b ? y : x;
        return (static_cast<std::uint64_t>(lo.linkGen)<<32)|hi.linkGen;
    }

    // api.send / api.sendState of `from` to its peer `peer`.
    std::uint32_t Post(Endpoint& from,std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t size,bool state,std::uint32_t key) {
        (void)lane;   // one ordered stream a pair here: a lane only orders less (the bus never reorders reliable messages)
        if(!from.running || !bytes || !size || size>EDF6COOP_EXTENSION_MAX_PAYLOAD || !peer || peer>=9)return 0;
        const int to=IdOf(from,peer);
        if(to<0 || !from.links[peer].ready)return 0;
        const std::uint64_t gen=PairGeneration(from.id,to);
        if(!gen || gen!=from.links[peer].generation)return state ? EDF6COOP_EXTENSION_STATE_STALE : EDF6COOP_EXTENSION_SEND_STALE;
        if(!state) {
            const Endpoint& jam=At(to);
            if(Now()>=jam.jammedFrom && Now()<jam.jammedUntil){++from.wouldBlock;return EDF6COOP_EXTENSION_SEND_WOULD_BLOCK;}
            std::size_t backlog=0;
            for(const auto& w:wires_)backlog+=!w.state && w.from==from.id && w.to==to;
            if(backlog>=config_.pendingCap){++from.wouldBlock;return EDF6COOP_EXTENSION_SEND_WOULD_BLOCK;}
        }
        Endpoint& dst=At(to);
        const bool relay=!from.host && !dst.host;
        Wire w;
        w.from=from.id;w.to=to;w.state=state;w.key=key;w.generation=gen;
        w.bytes.assign(static_cast<const unsigned char*>(bytes),static_cast<const unsigned char*>(bytes)+size);
        w.at=Now()+config_.latencyMs*(relay ? 2 : 1);
        if(state) {
            w.sequence=++from.stateSequence;
            if(config_.stateJitterMs)w.at+=std::uniform_int_distribution<std::uint64_t>(0,config_.stateJitterMs)(rng_);
        }
        const std::uint32_t head=crew::wire::HeadWord(bytes,size,0);
        Counter& c=from.sent[head];++c.packets;c.bytes+=size;
        if(relay){Counter& r=At(0).relayed[head];++r.packets;r.bytes+=size;}
        if(state) {   // each hop may lose it
            std::bernoulli_distribution lost(config_.stateLoss);
            if(lost(rng_) || (relay && lost(rng_)))return EDF6COOP_EXTENSION_STATE_SENT;   // taken, then lost
            wires_.push_back(std::move(w));
            return EDF6COOP_EXTENSION_STATE_SENT;
        }
        wires_.push_back(std::move(w));
        return EDF6COOP_EXTENSION_SEND_ACCEPTED;
    }

    void Deliver() {
        const std::uint64_t now=Now();
        std::vector<Wire> later;
        // Wires in send order; a reliable one never passes an earlier reliable one of its sender to the same machine (the
        // same latency), a state one may (its jitter).
        std::stable_sort(wires_.begin(),wires_.end(),[](const Wire& a,const Wire& b){return a.at<b.at;});
        std::map<std::pair<int,int>,bool> held;   // a pair whose reliable wire waits: its later ones wait behind it
        for(auto& w:wires_) {
            if(PairGeneration(w.from,w.to)!=w.generation)continue;   // its pair's generation ended: dropped
            Endpoint& dst=At(w.to);
            const bool hold=!w.state && held[{w.from,w.to}];
            if(w.at>now || hold || dst.inbox.size()>=config_.inboxCap) {   // not yet, or Coop's inbox full: in flight
                if(!w.state)held[{w.from,w.to}]=true;
                later.push_back(std::move(w));
                continue;
            }
            if(w.state) {
                auto& seen=dst.stateSeen[{w.from,w.key}];
                if(w.sequence<=seen)continue;   // older than one queued or taken
                seen=w.sequence;
                auto queued=std::find_if(dst.inbox.begin(),dst.inbox.end(),
                    [&](const Wire& q){return q.state && q.from==w.from && q.key==w.key;});
                if(queued!=dst.inbox.end()){*queued=std::move(w);continue;}   // the unread one overwritten in place
            }
            dst.inbox.push_back(std::move(w));
        }
        wires_=std::move(later);
    }

    // support_net.cpp UpdatePeerSessions / CurrentContext / CommandContext.
    pn::Room RoomOf(Endpoint& e) {
        const std::uint32_t peers=e.sealed.empty() ? 0 : static_cast<std::uint32_t>(e.sealed.size()-1);
        for(std::uint32_t p=1;p<=peers && p<9;++p) {
            const std::uint64_t handshake=e.running ? e.session.PeerHandshake(p) : 0;
            e.peerSessions[p]=crew::support_net_logic::PeerSession(e.links[p],handshake);
        }
        pn::Room room;
        CommandNetworkContext& c=room.context;
        c.ready=e.running && e.session.Up();c.host=e.host;c.epoch=e.session.Epoch();
        c.hostPeer=e.host ? 0 : PeerOf(e,0);
        c.peerCount=peers;
        c.localPuid=e.puid;c.send=&Send;c.linked=e.running;c.sendState=&SendState;
        room.peerSessions=e.peerSessions;
        room.peersReady=e.running && e.session.RoomReady();
        return room;
    }
    void Key(Endpoint& e,const pn::Room& room,std::uint64_t (&key)[8]) {
        const CommandNetworkContext& c=room.context;
        std::uint64_t sessions=0;
        for(std::uint32_t p=1;p<=c.peerCount && p<9;++p)sessions=sessions*1099511628211ull^e.peerSessions[p];
        const std::uint64_t k[8]={c.ready,c.host,c.linked,room.peersReady,c.epoch,c.hostPeer,c.peerCount,sessions};
        std::memcpy(key,k,sizeof k);
    }
    void Tell(Endpoint& e) {
        const pn::Room room=RoomOf(e);
        Key(e,room,e.toldKey);e.told=true;++e.updates;
        if(e.stack.Update(room,Now()).resetChannels)++e.resets;
    }
    bool Moved(Endpoint& e) {
        const pn::Room room=RoomOf(e);
        std::uint64_t key[8];Key(e,room,key);
        return !e.told || std::memcmp(key,e.toldKey,sizeof key)!=0;
    }

    // support_net.cpp SuspendSupportNet.
    void Suspend(Endpoint& e) {
        e.session.Suspend();e.running=false;e.outbox.Drop(0);
        Tell(e);
    }
    // support_net.cpp Start.
    bool Start(Endpoint& e) {
        std::vector<int> room;
        for(auto& o:ends_)if(o->present)room.push_back(o->id);
        if(e.session.Suspended() && e.sealed!=room) {   // "the room's machines changed"
            e.blocked=true;
            return false;
        }
        e.sealed=room;e.roster=roster_;
        for(auto& l:e.links)l=crew::support_net_logic::Link{};
        std::memset(e.peerSessions,0,sizeof e.peerSessions);e.outbox.Drop(0);
        e.running=true;
        const std::uint32_t peers=static_cast<std::uint32_t>(room.size()-1);
        e.session.Start(e.host,peers,e.host ? 0 : PeerOf(e,0),Now());
        if(e.session.Suspended()){e.running=false;e.blocked=true;return false;}
        return true;
    }
    // support_net.cpp RefreshPeers.
    void RefreshPeers(Endpoint& e) {
        const std::uint32_t peers=static_cast<std::uint32_t>(e.sealed.size()-1);
        for(std::uint32_t p=1;p<=peers && p<9;++p) {
            const std::uint64_t generation=PairGeneration(e.id,IdOf(e,p));
            crew::support_net_logic::RefreshPeer(e.links[p],p,generation,generation!=0,
                [&e](std::uint32_t q,std::uint64_t) {e.outbox.Drop(q);e.session.LinkDown(q);++e.linkDowns;},
                [&e](std::uint32_t q) {e.session.LinkUp(q);++e.linkUps;});
        }
    }

    // support_net.cpp RunSupportNetTick, one machine's frame.
    void Run(Endpoint& e) {
        current=e.id;
        if(e.blocked || !e.present)return;
        if(!LinkUp(e) && !e.running && !e.host)return;   // never reached the room yet (loading): Coop's room not ready
        if(e.running && e.roster!=roster_)Suspend(e);    // another roster: suspended, Start resumes the same machines
        if(!e.running && !Start(e))return;
        const std::uint64_t now=Now();
        RefreshPeers(e);
        e.outbox.Flush([this,&e](std::uint32_t p,std::uint8_t l,const void* b,std::size_t n){return Post(e,p,l,b,n,false,0);},
                       [](std::uint32_t,std::uint32_t){});
        if(Moved(e))Tell(e);   // the channels see a moved room before its messages; else last frame's stands
        for(unsigned taken=0;taken<config_.perFrameCap && !e.inbox.empty();++taken) {
            Wire w=std::move(e.inbox.front());e.inbox.pop_front();
            const std::uint32_t peer=PeerOf(e,w.from);
            if(!peer || peer>=9 || w.generation!=e.links[peer].generation)continue;   // a generation not held: dropped
            const std::uint32_t head=crew::wire::HeadWord(w.bytes.data(),w.bytes.size(),0);
            Counter& c=e.received[head];++c.packets;c.bytes+=w.bytes.size();
            if(e.stack.Receive(peer,At(w.from).puid,w.bytes.data(),w.bytes.size(),now,w.state) || w.state)continue;
            sn::Message m;
            const void* inner=w.bytes.data();
            std::size_t innerSize=w.bytes.size();
            pn::OriginTag from{e.stack.Origin().run,0,0,0};
            if(!pn::Unframe(inner,innerSize,&from) || !sn::Decode(inner,innerSize,m))continue;
            sn::MovePositions(m,static_cast<float>((from.x-e.stack.Origin().x)*1024),static_cast<float>((from.z-e.stack.Origin().z)*1024));
            const bool wasReady=e.session.Ready(),wasRoom=e.session.RoomReady();
            const std::uint64_t epoch=e.session.Epoch();
            e.session.Receive(peer,m,now);
            if(e.session.Ready()!=wasReady || e.session.RoomReady()!=wasRoom || e.session.Epoch()!=epoch)Tell(e);
        }
        if(world_)world_(*this,e,now);
        e.session.Tick(now);
        Tell(e);               // the closing CommandContext: every frame
        if(e.session.Suspended())Suspend(e);
    }

    Config config_;
    std::mt19937 rng_;
    World world_=nullptr;
    std::vector<std::unique_ptr<Endpoint>> ends_;
    std::vector<Wire> wires_;
    std::uint64_t frame_=0,faults_=0,roster_=1;
};

}  // namespace netbus
