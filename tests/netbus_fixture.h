// A room of N machines in one process (1 host + N-1 guests), each running the plugin's production channel stack
// (plugin_net_logic.h Stack: Registry, Peers, RoomWatch) over an in-process stand-in for the EDF6Coop extension transport.
// tests/netbus_test.cpp puts the channels on it and checks that the machines converge (docs/support-network.md
// 「离线多端测试总线」).
//
// What is modelled, and from where (D:/APP/edf6_directnet docs/extension-transport.md, coop_extension_api.h; the plugin
// side src/support_net.cpp RunSupportNetTick):
//  - Every extension message travels a host link: host <-> guest directly, guest -> guest relayed by the host (two hops,
//    counted on both the sender's and the host's uplink).
//  - Reliable messages (api.send) arrive in order, per sender, unless the generation they were sent in ends.
//  - State messages (api.sendState) carry the sender's sequence under (sender, key): one older than the newest queued or
//    taken is dropped, a newer one overwrites the unread queued one in place; they may be lost (Config::stateLoss) and
//    arrive out of order (Config::stateJitterMs).
//  - A generation: any change of the room (membership, readiness) ends it and clears every queued and in-flight message;
//    the transport is ready again Config::transportFrames later. Config::scope says how far a fault reaches: the room
//    (today's EDF6Coop: one generation a session) or one guest's link (the per-member readiness being built in EDF6Coop;
//    its epoch kept, as the support session's re-handshake keeps it).
//  - An inbox holds at most Config::inboxCap messages (EDF6Coop: 4096; over it the session is invalidated: a generation
//    fault); a frame takes at most Config::perFrameCap (support_net.cpp kMostMessages).
//  - Each machine's frame is support_net.cpp RunSupportNetTick's: not ready -> suspended (the channels told the room is
//    gone); a new generation -> suspended this frame; else (re)started, its context told if it moved (ContextMoved), its
//    messages taken, its world's frame (Bus::world), its context told (the frame's one update when nothing moved). The support handshake (support_protocol.h Session, its own test
//    support_protocol_test) is its outcome only: Ready Config::handshakeFrames after the start (Endpoint::handshakeFrames
//    per machine), the room's epoch then (the host picks a new one for every start: Start's same-room resume), the room
//    ready (peersReady: the channels' joins) once every member is.
//  - A member who leaves or joins mid-mission changes the room's shape: every running machine refuses to resume
//    (support_net.cpp Start, "the room's machines changed": blocked until the next mission).
#pragma once
#include "plugin_net_logic.h"
#include "command_net.h"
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

enum class Scope { room, link };

struct Config {
    unsigned machines=4;              // 1 host + machines-1 guests
    std::uint64_t frameMs=16;         // a logic frame (60 fps)
    std::uint64_t latencyMs=40;       // one way, a host link
    double stateLoss=0;               // a state message lost on a hop
    std::uint64_t stateJitterMs=0;    // a state message's extra delay, 0..this (reorders them)
    unsigned perFrameCap=512;         // support_net.cpp kMostMessages
    std::size_t inboxCap=4096;        // EDF6Coop's inbox; over it: a generation fault
    unsigned transportFrames=3;       // a new generation's transport ready after this many frames
    unsigned handshakeFrames=4;       // then the support handshake done after this many
    Scope scope=Scope::room;
    std::uint32_t seed=1;
};

struct Counter { std::uint64_t packets=0,bytes=0; };

struct Wire {
    int from=0,to=0;
    std::vector<unsigned char> bytes;
    bool state=false;
    std::uint32_t key=0;
    std::uint64_t sequence=0,at=0;
    std::uint32_t fromGen=0,toGen=0;   // the sender's and the receiver's link generation when it was sent
};

struct Endpoint {
    int id=0;
    bool present=true,host=false;
    pn::Stack stack;
    char puid[16]{};
    std::uint32_t gen=1;                       // its link's generation (Scope::room: the room's)
    std::uint64_t upFrame=0;                   // the transport ready from this frame
    unsigned handshakeFrames=0;                // 0: Config::handshakeFrames
    bool running=false,blocked=false;
    std::uint32_t seenGen=0;
    std::uint64_t readyFrame=ULLONG_MAX;       // the support handshake done from this frame
    std::uint64_t epoch=0;                     // the session's epoch (0: none negotiated yet)
    std::vector<int> sealed;                   // the room's machines at its first start (Start's same-room check)
    std::deque<Wire> inbox;
    std::map<std::pair<int,std::uint32_t>,std::uint64_t> stateSeen;   // (sender, key): the newest queued or taken
    std::uint64_t stateSequence=0;
    std::map<std::uint32_t,Counter> sent,relayed,received;              // by the message's head word
    unsigned resets=0;                         // RoomWatch resets seen (every channel reset)
    unsigned updates=0;                        // the channels' updates run (Stack::Update)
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
    bool Ready(const Endpoint& e) const { return e.running && frame_>=e.readyFrame; }
    bool RoomReady(const Endpoint& e) const {
        if(!Ready(e))return false;
        for(int o:e.sealed)if(!ends_[static_cast<std::size_t>(o)]->present || !Ready(*ends_[static_cast<std::size_t>(o)]))return false;
        return true;
    }

    // One frame: every machine's (host first), then the wires.
    void Step() {
        ++frame_;
        for(auto& e:ends_)Run(*e);
        current=-1;
        Deliver();
    }
    void Run(std::uint64_t ms) { const std::uint64_t until=Now()+ms;while(Now()<until)Step(); }

    // Faults ----------------------------------------------------------------------------------------------------------
    // The room's generation ends: every queued and in-flight message cleared, the transport back after transportFrames.
    void FaultRoom() {
        ++faults_;
        for(auto& e:ends_)if(e->present)Renew(*e);
        wires_.clear();
    }
    // One guest's link: Scope::room makes it the room's (today's EDF6Coop), Scope::link only its own.
    void FaultLink(int id) {
        if(config_.scope==Scope::room){FaultRoom();return;}
        ++faults_;
        Renew(At(id));
        wires_.erase(std::remove_if(wires_.begin(),wires_.end(),[id](const Wire& w){return w.from==id || w.to==id;}),wires_.end());
    }
    // A member leaves (or a new one joins) mid-mission: the room's generation ends with its shape changed.
    void Leave(int id) { At(id).present=false;At(id).running=false;FaultRoom(); }
    void Join(int id) { At(id).present=true;FaultRoom(); }

    // Statistics -------------------------------------------------------------------------------------------------------
    void ClearCounters() { for(auto& e:ends_){e->sent.clear();e->relayed.clear();e->received.clear();} }

    // Transport (CommandNetworkContext's send and sendState, the current machine's) -----------------------------------
    static bool Send(std::uint32_t peer,const void* bytes,std::size_t size) noexcept {
        return bus && current>=0 && bus->Post(bus->Current(),peer,bytes,size,false,0);
    }
    static bool SendState(std::uint32_t peer,std::uint32_t key,const void* bytes,std::size_t size) noexcept {
        return bus && current>=0 && key && bus->Post(bus->Current(),peer,bytes,size,true,key);
    }

private:
    void Renew(Endpoint& e) {
        ++e.gen;
        e.upFrame=frame_+config_.transportFrames;
        e.inbox.clear();e.stateSeen.clear();
    }
    bool LinkUp(const Endpoint& e) const { return e.present && frame_>=e.upFrame; }

    bool Post(Endpoint& from,std::uint32_t peer,const void* bytes,std::size_t size,bool state,std::uint32_t key) {
        if(!from.running || !LinkUp(from) || !bytes || !size || size>1024)return false;
        const int to=IdOf(from,peer);
        if(to<0)return false;
        Endpoint& dst=At(to);
        if(!LinkUp(dst))return false;   // its link is not up: EDF6Coop refuses the send
        const bool relay=!from.host && !dst.host;
        Wire w;
        w.from=from.id;w.to=to;w.state=state;w.key=key;
        w.bytes.assign(static_cast<const unsigned char*>(bytes),static_cast<const unsigned char*>(bytes)+size);
        w.fromGen=from.gen;w.toGen=dst.gen;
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
            if(lost(rng_) || (relay && lost(rng_)))return true;   // taken by the transport, then lost
        }
        wires_.push_back(std::move(w));
        return true;
    }

    void Deliver() {
        const std::uint64_t now=Now();
        std::vector<Wire> later;
        // Wires in send order; a reliable one never passes an earlier reliable one of its sender to the same machine (the
        // same latency), a state one may (its jitter).
        std::stable_sort(wires_.begin(),wires_.end(),[](const Wire& a,const Wire& b){return a.at<b.at;});
        for(auto& w:wires_) {
            if(w.at>now){later.push_back(std::move(w));continue;}
            Endpoint& dst=At(w.to);
            if(!dst.present || w.fromGen!=At(w.from).gen || w.toGen!=dst.gen)continue;   // its generation ended
            if(w.state) {
                auto& seen=dst.stateSeen[{w.from,w.key}];
                if(w.sequence<=seen)continue;   // older than one queued or taken
                seen=w.sequence;
                auto queued=std::find_if(dst.inbox.begin(),dst.inbox.end(),
                    [&](const Wire& q){return q.state && q.from==w.from && q.key==w.key;});
                if(queued!=dst.inbox.end()){*queued=std::move(w);continue;}   // the unread one overwritten in place
            }
            dst.inbox.push_back(std::move(w));
            if(dst.inbox.size()>config_.inboxCap){FaultRoom();return;}   // EDF6Coop invalidates the session
        }
        wires_=std::move(later);
    }

    pn::Room RoomOf(Endpoint& e) {
        pn::Room room;
        CommandNetworkContext& c=room.context;
        c.ready=Ready(e);c.host=e.host;c.epoch=e.epoch;
        c.hostPeer=e.host ? 0 : PeerOf(e,0);
        c.peerCount=e.sealed.empty() ? 0 : static_cast<std::uint32_t>(e.sealed.size()-1);
        c.localPuid=e.puid;c.send=&Send;c.linked=e.running;c.sendState=&SendState;
        room.peersReady=e.running && RoomReady(e);
        return room;
    }
    // support_net.cpp CommandContext: the channels told the room (every channel's update).
    void Tell(Endpoint& e) {
        const pn::Room room=RoomOf(e);
        const CommandNetworkContext& c=room.context;
        const std::uint64_t key[8]={c.ready,c.host,c.linked,room.peersReady,c.epoch,c.hostPeer,c.peerCount,e.gen};
        std::memcpy(e.toldKey,key,sizeof key);e.told=true;++e.updates;
        if(e.stack.Update(room,Now()).resetChannels)++e.resets;
    }
    // support_net.cpp ContextMoved: the frame's first update only when the room moved since it was last told.
    bool Moved(Endpoint& e) {
        const pn::Room room=RoomOf(e);
        const CommandNetworkContext& c=room.context;
        const std::uint64_t key[8]={c.ready,c.host,c.linked,room.peersReady,c.epoch,c.hostPeer,c.peerCount,e.gen};
        return !e.told || std::memcmp(key,e.toldKey,sizeof key)!=0;
    }

    void Suspend(Endpoint& e) { e.running=false;e.readyFrame=ULLONG_MAX;Tell(e); }
    bool Start(Endpoint& e) {
        std::vector<int> room;
        for(auto& o:ends_)if(o->present)room.push_back(o->id);
        if(!e.sealed.empty() && e.sealed!=room) {   // support_net.cpp Start: "the room's machines changed"
            e.blocked=true;
            return false;
        }
        e.sealed=room;e.running=true;e.seenGen=e.gen;
        const unsigned hs=e.handshakeFrames ? e.handshakeFrames : config_.handshakeFrames;
        e.readyFrame=frame_+hs;
        if(e.host)hostEpoch_=++epochs_*1000+7;   // the host's new epoch for this start (Start's same-room resume)
        return true;
    }

    void Run(Endpoint& e) {
        current=e.id;
        if(e.blocked || !e.present)return;
        if(!LinkUp(e)){if(e.running)Suspend(e);return;}
        if(e.running && e.seenGen!=e.gen){Suspend(e);return;}
        if(!e.running && !Start(e))return;
        // The handshake's outcome: the host's epoch, once this machine's and the host's handshakes are done.
        if(frame_>=e.readyFrame) {
            Endpoint& h=At(0);
            if(e.host || (h.running && frame_>=h.readyFrame))e.epoch=hostEpoch_;
            else e.readyFrame=frame_+1;
        }
        if(Moved(e))Tell(e);   // RunSupportNetTick: a moved room before its messages, else last frame's stands
        const std::uint64_t now=Now();
        for(unsigned taken=0;taken<config_.perFrameCap && !e.inbox.empty();++taken) {
            Wire w=std::move(e.inbox.front());e.inbox.pop_front();
            const std::uint32_t peer=PeerOf(e,w.from);
            if(!peer)continue;
            const std::uint32_t head=crew::wire::HeadWord(w.bytes.data(),w.bytes.size(),0);
            Counter& c=e.received[head];++c.packets;c.bytes+=w.bytes.size();
            e.stack.Receive(peer,At(w.from).puid,w.bytes.data(),w.bytes.size(),now,w.state);
        }
        if(world_)world_(*this,e,now);
        Tell(e);               // RunSupportNetTick's closing CommandContext: every frame
    }

    Config config_;
    std::mt19937 rng_;
    World world_=nullptr;
    std::vector<std::unique_ptr<Endpoint>> ends_;
    std::vector<Wire> wires_;
    std::uint64_t frame_=0,faults_=0,epochs_=0,hostEpoch_=0;
};

}  // namespace netbus
