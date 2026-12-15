// Reliable messages EDF6Coop answered WOULD_BLOCK (extension ABI 3: the backlog to that peer over the sender's limit, a
// backpressure, never a fault): kept here in order and sent again at the start of the next frames (Flush), before anything
// newer of the same peer and lane, so a lane's order holds. A peer's link ending drops its own (Drop: they were of the
// ended generation; that peer's channel session ends with it, support_net.cpp RefreshPeers).
// Bounded per peer (perPeer, at most kMost) and in all (kMost): a peer whose own waiting messages would pass its bound, or
// the one holding the most when every row is taken, overflows. Its waiting messages are dropped and Send names it
// (Sent::overflowed): the caller ends that peer's session though its link holds (support_net_logic.h: its support
// handshake again and a new channel session, so every channel with a `joined` resends the state it keeps). Never a
// message dropped while the peer's session goes on as if it had arrived (#577 review B1, 2026-12-15: until then a full
// outbox only counted a refusal, and a guest late to a busy room could lose a support prepare or an airdrop release for
// good). Pure: the transport is the caller's `post(peer, lane, bytes, size)` returning EDF6COOP_EXTENSION_SEND_*
// (support_net.cpp SendOn, tests/netbus_fixture.h). Game thread only.
#pragma once
#include "coop_extension_api.h"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::net_outbox {
constexpr std::uint32_t kMost=256;       // messages waiting, every peer and lane together
constexpr std::uint32_t kPerPeer=64;     // one peer's (EDF6Coop already holds MAX_PENDING_MESSAGES before it says WOULD_BLOCK)

// What Send did. taken: posted now or kept for the next frame. overflowed: the peer whose waiting messages were dropped
// (the caller ends its session), 0: none; `peer` itself when this message was not taken because of it.
struct Sent { bool taken=false;std::uint32_t overflowed=0; };

class Outbox {
public:
    explicit Outbox(std::uint32_t perPeer=kPerPeer) noexcept : perPeer_(perPeer && perPeer<kMost ? perPeer : kMost) {}
    // A reliable message to `peer` on `lane`. Not taken: refused (its link down, bad arguments) or its peer overflowed.
    template<class Post>
    Sent Send(std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t size,Post&& post) noexcept {
        if(!peer || !bytes || !size || size>EDF6COOP_EXTENSION_MAX_PAYLOAD || lane>=EDF6COOP_EXTENSION_LANES)return {};
        if(Waiting(peer,lane))return Keep(peer,lane,bytes,size);
        const std::uint32_t result=post(peer,lane,bytes,size);
        if(result==EDF6COOP_EXTENSION_SEND_WOULD_BLOCK)return Keep(peer,lane,bytes,size);
        return {result==EDF6COOP_EXTENSION_SEND_ACCEPTED,0};
    }
    // The waiting ones again, oldest first; one still blocked holds back the later ones of its peer and lane. A refused
    // one (its link ended without Drop yet) is dropped: `lost` is told it.
    template<class Post,class Lost>
    void Flush(Post&& post,Lost&& lost) noexcept {
        std::uint32_t kept=0;
        for(std::uint32_t i=0;i<count_;++i) {
            Item& m=items_[i];
            bool blocked=false;
            for(std::uint32_t j=0;j<kept && !blocked;++j)blocked=items_[j].peer==m.peer && items_[j].lane==m.lane;
            const std::uint32_t result=blocked ? EDF6COOP_EXTENSION_SEND_WOULD_BLOCK : post(m.peer,m.lane,m.bytes,m.size);
            if(result==EDF6COOP_EXTENSION_SEND_WOULD_BLOCK){if(kept!=i)items_[kept]=m;++kept;}
            else if(result!=EDF6COOP_EXTENSION_SEND_ACCEPTED)lost(m.peer,result);
        }
        count_=kept;
    }
    // `peer`'s waiting messages dropped (its link ended, or it overflowed); 0: every peer's.
    void Drop(std::uint32_t peer) noexcept {
        std::uint32_t kept=0;
        for(std::uint32_t i=0;i<count_;++i)if(peer && items_[i].peer!=peer)items_[kept++]=items_[i];
        count_=kept;
    }
    bool Waiting(std::uint32_t peer,std::uint8_t lane) const noexcept {
        for(std::uint32_t i=0;i<count_;++i)if(items_[i].peer==peer && items_[i].lane==lane)return true;
        return false;
    }
    std::uint32_t Count() const noexcept { return count_; }
    std::uint32_t CountOf(std::uint32_t peer) const noexcept {
        std::uint32_t n=0;
        for(std::uint32_t i=0;i<count_;++i)n+=items_[i].peer==peer ? 1u : 0u;
        return n;
    }
    std::uint64_t Overflows() const noexcept { return overflows_; }   // peers overflowed so far
private:
    struct Item { std::uint32_t peer=0;std::uint8_t lane=0;std::uint16_t size=0;unsigned char bytes[EDF6COOP_EXTENSION_MAX_PAYLOAD]; };
    void Put(std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t size) noexcept {
        Item& m=items_[count_++];
        m.peer=peer;m.lane=lane;m.size=static_cast<std::uint16_t>(size);std::memcpy(m.bytes,bytes,size);
    }
    Sent Keep(std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t size) noexcept {
        if(CountOf(peer)>=perPeer_){Drop(peer);++overflows_;return {false,peer};}
        if(count_<kMost){Put(peer,lane,bytes,size);return {true,0};}
        // Every row taken, this peer under its bound: the peer holding the most is the stuck one (its rows freed).
        std::uint32_t most=peer,mostCount=0;
        for(std::uint32_t i=0;i<count_;++i) {
            const std::uint32_t n=CountOf(items_[i].peer);
            if(n>mostCount){most=items_[i].peer;mostCount=n;}
        }
        Drop(most);++overflows_;
        if(most==peer)return {false,peer};
        Put(peer,lane,bytes,size);
        return {true,most};
    }
    Item items_[kMost];
    std::uint32_t count_=0,perPeer_=kPerPeer;
    std::uint64_t overflows_=0;
};
}  // namespace crew::net_outbox
