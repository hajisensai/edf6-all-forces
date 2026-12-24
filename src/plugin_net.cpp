// The plugin's online message channels (plugin_net.h; the rules plugin_net_logic.h). Game thread only: support_net.cpp's one
// extension poll calls Update and Receive.
#define _CRT_RAND_S
#include <cstdlib>
#include "plugin_net.h"
#include "net_counters.h"
#include "edf_layout.h"
#include "plugin_log.h"

namespace crew::plugin_net {
namespace {
// Counted only (PERF NET CHANNELS, net_counters.h).
void Meter(bool out,std::uint32_t head,std::size_t size) noexcept {
    if(out)netcount::Out(head,size);
    else netcount::In(head,size);
}
Stack stack(&Meter);
}  // namespace

bool RegisterChannel(const Channel& channel) noexcept {
    const bool ok=stack.Register(channel);
    if(!ok)Log("PLUGIN NET channel %s not registered (full, or its magic taken)",channel.name ? channel.name : "?");
    return ok;
}

void Update(const Room& next,std::uint64_t now) noexcept {
    const CommandNetworkContext& c=next.context;
    if(stack.Update(next,now).resetChannels)
        Log("PLUGIN NET the room changed (epoch %llu, %u peers, host peer %u%s): every channel reset",
            static_cast<unsigned long long>(c.epoch),c.peerCount,c.hostPeer,c.host ? ", hosting" : "");
}

bool Receive(std::uint32_t peer,const char* puid,const void* bytes,std::size_t size,std::uint64_t now,bool state) noexcept {
    return stack.Receive(peer,puid,bytes,size,now,state);
}

void Reset() noexcept { stack.Reset(); }
void SetOrigin(const OriginTag& origin) noexcept { stack.SetOrigin(origin); }
const OriginTag& CurrentOrigin() noexcept { return stack.Origin(); }
std::size_t Frame(const void* bytes,std::size_t size,unsigned char (&out)[kMaxPayload],bool* fits) noexcept {
    return stack.Frame(bytes,size,out,fits);
}
std::uint64_t StaleOrigin() noexcept { return stack.StaleOrigin(); }

bool Ready() noexcept { return stack.Ready(); }
std::uint32_t RoomGeneration() noexcept { return stack.RoomGeneration(); }
bool Host() noexcept { return stack.Host(); }
std::uint32_t HostPeer() noexcept { return stack.HostPeer(); }
std::uint32_t PeerCount() noexcept { return stack.PeerCount(); }
std::uint8_t LaneOf(const void* bytes,std::size_t size) noexcept {
    const Channel* c=stack.Of(bytes,size);
    return c ? c->lane : static_cast<std::uint8_t>(laneSupport);   // the support protocol's own
}
bool Send(std::uint32_t peer,const void* bytes,std::size_t size) noexcept { return stack.Send(peer,bytes,size); }
std::uint32_t Broadcast(const void* bytes,std::size_t size) noexcept { return stack.Broadcast(bytes,size); }
bool SendHost(const void* bytes,std::size_t size) noexcept { return stack.SendHost(bytes,size); }
bool SendState(std::uint32_t peer,std::uint32_t key,const void* bytes,std::size_t size) noexcept {
    return stack.SendState(peer,key,bytes,size);
}
std::uint32_t BroadcastState(std::uint32_t key,const void* bytes,std::size_t size) noexcept {
    return stack.BroadcastState(key,bytes,size);
}
std::uint32_t NewOrigin() noexcept {
    unsigned r=0;
    if(rand_s(&r))r=0;
    return Origin(r,GetTickCount64());
}
}  // namespace crew::plugin_net
