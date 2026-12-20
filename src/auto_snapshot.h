// Host-owned, reliable snapshots. One schema per magic. No object pointers on the wire.
// Schema supplies State, Magic, Version, Name, Read(), Valid(state), Apply(state), Clear().
// Use fixed-width fields and deterministic object representations (no implicit padding).
#pragma once
#include "plugin_net.h"
#include <cstring>
#include <bitset>
#include <type_traits>

namespace crew::plugin_net {
template<class Schema> struct AutoSnapshot {
    using State=typename Schema::State;
    struct Packet { std::uint32_t magic,version; State state; };
    static_assert(std::is_trivially_copyable_v<State> && std::has_unique_object_representations_v<State>);
    static_assert(sizeof(Packet)==8+sizeof(State) && sizeof(Packet)<=kMaxPayload);
    inline static Packet last{};
    inline static std::bitset<kMaxPeers+1> live,pending;
    static bool ReceiveSnapshot(std::uint32_t peer,const char*,const void* bytes,std::size_t size,std::uint64_t) noexcept {
        if(!Ready() || Host() || !peer || peer!=HostPeer() || size!=sizeof(Packet) || !bytes)return false;
        Packet p{};
        std::memcpy(&p,bytes,size);
        if(p.magic!=Schema::Magic || p.version!=Schema::Version || !Schema::Valid(p.state))return false;
        Schema::Apply(p.state);
        return true;
    }
    static void Publish(const CommandNetworkContext&,std::uint64_t) noexcept {
        if(!Ready() || !Host())return;
        const Packet p{Schema::Magic,Schema::Version,Schema::Read()};
        if(!Schema::Valid(p.state))return;
        if(std::memcmp(&p,&last,sizeof(p))){pending=live;last=p;}
        if(pending.none())return;
        for(std::uint32_t peer=1;peer<=PeerCount() && peer<=kMaxPeers;++peer)
            if(pending[peer] && Send(peer,&p,sizeof(p)))pending[peer]=false;
    }
    static Channel Describe(){
        Channel c{};
        c.name=Schema::Name;c.magic=Schema::Magic;c.version=Schema::Version;
        c.minSize=c.maxSize=sizeof(Packet);
        c.receive=&ReceiveSnapshot;c.update=&Publish;
        c.joined=[](std::uint32_t peer) noexcept {if(peer && peer<=kMaxPeers)pending[peer]=live[peer]=true;};
        c.left=[](std::uint32_t peer) noexcept {
            if(!peer || peer>kMaxPeers)return;
            pending[peer]=live[peer]=false;
            if(!Host() && peer==HostPeer())Schema::Clear();
        };
        c.reset=[]() noexcept {live.reset();pending.reset();last={};Schema::Clear();};
        return c;
    }
};
}
