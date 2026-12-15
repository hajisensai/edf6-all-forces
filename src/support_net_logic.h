// The transport side of support_net.cpp's frame, pure (tests/netbus_fixture.h runs the same functions on every machine of
// its room, tests/support_net_runtime_test.cpp through support_net.cpp): each peer's EDF6Coop link as this machine holds it
// (RefreshPeer), a peer whose messages could not wait any longer (Overflowed, net_outbox.h) and the plugin channels'
// per-peer session made of them (PeerSession, plugin_net_logic.h Peers). Game thread only.
#pragma once
#include <cstdint>

namespace crew::support_net_logic {

// One peer's link (EDF6Coop ABI 3 peer()): its generation while it has one (CONNECTING or READY), 0 while not; ready: READY
// (sends reach it); renewals: its sessions ended here with the link held (Overflowed), mixed into PeerSession.
struct Link {
    std::uint64_t generation=0;
    bool ready=false;
    std::uint32_t renewals=0;
};

// RefreshPeers for one peer, from EDF6Coop's peer() now: `generation` (0 unless CONNECTING / READY) and READY.
// down(peer, ended): the generation held ended (the caller drops its waiting messages and calls Session::LinkDown);
// up(peer): READY in a generation not READY here before (Session::LinkUp). A generation replaced by another within one
// read (READY G1 -> READY G2, EDF6Coop's reconnect faster than a frame) is down, then up: the new generation is not the one
// that was READY (#577 review, 2026-12-15: it was neither, the guest's hello waited for its second).
template<class Down,class Up>
inline void RefreshPeer(Link& l,std::uint32_t peer,std::uint64_t generation,bool ready,Down&& down,Up&& up) noexcept {
    if(l.generation && generation!=l.generation) {
        const std::uint64_t ended=l.generation;
        l.ready=false;
        down(peer,ended);
    }
    l.generation=generation;
    const bool now=generation && ready;
    const bool came=now && !l.ready;
    l.ready=now;
    if(came)up(peer);
}

// `peer`'s waiting messages overflowed (net_outbox.h Sent::overflowed: already dropped there) with its link held: its
// session ends here as a link's end would, without the transport's help. The renewal makes its channel session a new value
// (each channel's `left`, then `joined`: what it keeps is sent again), linkDown(peer) is Session::LinkDown (a host wants
// that guest's hello again, a guest says hello to its host at once). The other side sees no end of its own: what it
// missed comes in the resends after the messages EDF6Coop had already taken, in their order.
template<class LinkDown>
inline void Overflowed(Link& l,std::uint32_t peer,LinkDown&& linkDown) noexcept {
    ++l.renewals;
    linkDown(peer);
}

// The plugin channels' session with a peer (plugin_net_logic.h Room::peerSessions): non-zero while its link is READY and
// the support handshake with it done (`handshake`, Session::PeerHandshake), a new value for a new generation, a new
// handshake or a renewal.
inline std::uint64_t PeerSession(const Link& l,std::uint64_t handshake) noexcept {
    if(!l.ready || !handshake)return 0;
    return (l.generation*0x9E3779B97F4A7C15ull^handshake^static_cast<std::uint64_t>(l.renewals)*0xC2B2AE3D27D4EB4Full)|1u;
}

}  // namespace crew::support_net_logic
